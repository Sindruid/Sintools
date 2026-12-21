// Screen overlay (see screen.hpp).
#include "screen.hpp"
#include "mod.hpp"

#include "engine.hpp"
#include "look.hpp"
#include "feed.hpp"
#include "pet-link.hpp"
#include "util.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <graphics/graphics.h>
#include <graphics/vec4.h>
#include <util/dstr.h>
#include <util/platform.h>

#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCursor>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QAction>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QScreen>
#include <QStyle>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QRhiWidget>
#include <QWidget>
#include <QWindow>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace scr {
namespace {

const char *FILE_NAME = "screen-overlay.json";
const char *SOURCE_NAME = "Sintools Screen overlay";
const char *WEB_NAME = "Sintools Screen overlay (web page)";
const int FPS_CHOICES[] = {60, 30, 20, 15, 10}; // its frame rate (OBS's own is the most it gets)
const int FPS = 30;

// ------------------------------------------------------------------ settings (UI thread)

struct Cfg {
	bool on = false;
	bool hide = true;   // left out of captures
	bool locked = true; // clicks go through
	int opacity = 100;  // %
	QRect geo;          // logical px; empty: the default place
	// what it shows: "chat" (its own Sintools Chat), "url" (its own browser source, of `url`) or
	// "source" (one of your OBS sources or scenes, by name, as it is: the overlay doesn't change it)
	std::string show = "chat";
	std::string url, source;
	int fps = FPS;
};
Cfg g_cfg;
std::atomic<int> g_fps{FPS}; // g_cfg.fps, for the graphics thread

// one of FPS_CHOICES; else `def`
int fps_or(long long v, int def)
{
	for (int c : FPS_CHOICES)
		if (v == c)
			return c;
	return def;
}
st::Data g_src_settings; // the private source's settings (follow, test, its own look...)
obs_data_array_t *g_hk_toggle_data = nullptr, *g_hk_move_data = nullptr, *g_hk_mod_data = nullptr;
obs_hotkey_id g_hk_toggle = OBS_INVALID_HOTKEY_ID, g_hk_move = OBS_INVALID_HOTKEY_ID, g_hk_mod = OBS_INVALID_HOTKEY_ID;
bool g_loaded = false;
obs_source_t *g_src = nullptr; // its own chat ("chat")
obs_source_t *g_web = nullptr; // its own browser source ("url")
obs_source_t *g_ext = nullptr; // your source ("source"): a reference, shown (obs_source_inc_showing)
QPointer<QAction> g_menu_action; // Tools → Sintools: Screen overlay
bool g_place_test = false;       // made-up chat turned on to place it the first time: off once locked
std::string g_capture = "off"; // hidden | shown | failed | off
// You turned moderating on and haven't turned it off (Done, the hotkey, the settings page, moving it).
// The idle stop only pauses it: this stays, so showing the overlay again moderates again. Not saved.
bool g_want_moderating = false;
// On, but its window put away (the show-or-hide hotkey): its source stays, so its chat keeps every
// message (to moderate when it's back) and nothing is drawn meanwhile. Saved.
bool g_hidden = false;
unsigned long g_capture_err = 0; // why it failed: SetWindowDisplayAffinity's error (8 on Windows 10: an UpdateLayeredWindow window)
std::string g_notice;            // for the settings page, once: a patch it couldn't take

// ------------------------------------------------------------------ the graphics side

// G.src changes only while the render callback is off, so the graphics thread needs no lock for it.
struct Gfx {
	obs_source_t *src = nullptr;
	gs_texrender_t *tr = nullptr;
	gs_stagesurf_t *stage = nullptr;
	bool pending = false; // stage holds a frame not read yet
	uint32_t sw = 0, sh = 0;
	uint64_t last_ns = 0;
	uint64_t staged_frame = 0; // the video frame (its time) the stage was filled in
	std::vector<uint8_t> prev, buf; // the last frame handed over, and the one being read
};
Gfx G;
bool g_cb_on = false; // (UI thread)
// Every source keeps its own size and is drawn fitted into the window's (physical) px: resizing
// the window scales it (the window keeps the source's shape)
std::atomic<uint32_t> g_fit_w{0}, g_fit_h{0};

std::mutex g_fmu;
QImage g_front; // (g_fmu) the newest frame, premultiplied BGRA
std::atomic<bool> g_posted{false};

class Win;
QPointer<Win> g_win;
void take_frame_ui(void *);

void read_back()
{
	if (!G.pending || !G.stage)
		return;
	G.pending = false;
	uint8_t *data = nullptr;
	uint32_t ls = 0;
	if (!gs_stagesurface_map(G.stage, &data, &ls))
		return;
	const size_t row = (size_t)G.sw * 4;
	G.buf.resize(row * G.sh);
	for (uint32_t y = 0; y < G.sh; y++)
		memcpy(G.buf.data() + row * y, data + (size_t)ls * y, row);
	gs_stagesurface_unmap(G.stage);
	if (G.buf == G.prev)
		return; // (quiet chat: nothing new for the window)
	G.prev.swap(G.buf);
	QImage img(G.prev.data(), (int)G.sw, (int)G.sh, (qsizetype)row, QImage::Format_ARGB32_Premultiplied);
	{
		std::lock_guard<std::mutex> g(g_fmu);
		g_front = img.copy();
	}
	if (!g_posted.exchange(true))
		obs_queue_task(OBS_TASK_UI, take_frame_ui, nullptr, false);
}

// OBS's graphics thread, inside its graphics context: once a frame for each video mix (Multitrack
// video and extra canvases add mixes), so it reads back and draws at most once a frame.
void render_cb(void *, uint32_t, uint32_t)
{
	obs_source_t *s = G.src;
	if (!s)
		return;
	const uint64_t frame = obs_get_video_frame_time();
	if (G.pending && frame == G.staged_frame)
		return; // (staged this frame, by an earlier mix: reading it now would stall for the GPU)
	read_back(); // (an earlier frame's copy: the GPU has finished it by now)
	// at its frame rate, to within half of one of OBS's frames (they come a frame time apart, give or
	// take: 30 at OBS's 60 is every other one)
	obs_video_info ovi;
	const uint64_t half = obs_get_video_info(&ovi) && ovi.fps_num ? 500'000'000ULL * ovi.fps_den / ovi.fps_num : 8'000'000;
	const uint64_t now = os_gettime_ns();
	if (now - G.last_ns + half < 1'000'000'000ULL / (uint64_t)std::max(1, g_fps.load()))
		return;
	G.last_ns = now;
	const uint32_t sw = obs_source_get_width(s), sh = obs_source_get_height(s);
	if (!sw || !sh)
		return;
	uint32_t w = sw, h = sh;
	float vw = (float)sw, vh = (float)sh, ox = 0.0f, oy = 0.0f; // the view, in the source's px
	{
		w = g_fit_w;
		h = g_fit_h;
		if (!w || !h || w > 16384 || h > 16384)
			return;
		const float sc = std::min((float)w / sw, (float)h / sh); // fitted, centred
		vw = w / sc;
		vh = h / sc;
		ox = (vw - sw) / 2.0f;
		oy = (vh - sh) / 2.0f;
	}
	if (!G.tr)
		G.tr = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
	if (!G.tr)
		return;
	gs_texrender_reset(G.tr);
	if (!gs_texrender_begin(G.tr, w, h))
		return;
	vec4 clear;
	vec4_zero(&clear);
	gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
	gs_ortho(-ox, vw - ox, -oy, vh - oy, -100.0f, 100.0f);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA); // premultiplied, onto clear: stays premultiplied
	obs_source_video_render(s);
	gs_blend_state_pop();
	gs_texrender_end(G.tr);
	if (!G.stage || G.sw != w || G.sh != h) {
		gs_stagesurface_destroy(G.stage);
		G.stage = gs_stagesurface_create(w, h, GS_BGRA);
		G.sw = w;
		G.sh = h;
		G.prev.clear();
	}
	if (G.stage) {
		gs_stage_texture(G.stage, gs_texrender_get_texture(G.tr));
		G.pending = true;
		G.staged_frame = frame;
	}
}

void gfx_start(obs_source_t *s)
{
	if (g_cb_on)
		return;
	G.src = s;
	obs_add_main_render_callback(render_cb, nullptr);
	g_cb_on = true;
}

void gfx_stop()
{
	if (!g_cb_on)
		return;
	obs_remove_main_render_callback(render_cb, nullptr); // (waits for a frame being drawn)
	g_cb_on = false;
	obs_enter_graphics();
	gs_texrender_destroy(G.tr);
	gs_stagesurface_destroy(G.stage);
	obs_leave_graphics();
	G = Gfx{};
	std::lock_guard<std::mutex> g(g_fmu);
	g_front = QImage();
}

// ------------------------------------------------------------------ saving

void save()
{
	st::Data d(obs_data_create());
	obs_data_set_bool(d.get(), "on", g_cfg.on);
	obs_data_set_bool(d.get(), "hidden", g_cfg.on && g_hidden);
	obs_data_set_bool(d.get(), "hide_capture", g_cfg.hide);
	obs_data_set_bool(d.get(), "locked", g_cfg.locked);
	obs_data_set_int(d.get(), "opacity", g_cfg.opacity);
	obs_data_set_bool(d.get(), "place_test", g_place_test);
	obs_data_set_string(d.get(), "show", g_cfg.show.c_str());
	obs_data_set_string(d.get(), "url", g_cfg.url.c_str());
	obs_data_set_string(d.get(), "show_source", g_cfg.source.c_str());
	obs_data_set_int(d.get(), "fps", g_cfg.fps);
	if (g_cfg.geo.isValid()) {
		obs_data_set_int(d.get(), "x", g_cfg.geo.x());
		obs_data_set_int(d.get(), "y", g_cfg.geo.y());
		obs_data_set_int(d.get(), "w", g_cfg.geo.width());
		obs_data_set_int(d.get(), "h", g_cfg.geo.height());
	}
	if (g_src)
		g_src_settings.reset(obs_source_get_settings(g_src));
	if (g_src_settings)
		obs_data_set_obj(d.get(), "source", g_src_settings.get());
	if (g_hk_toggle != OBS_INVALID_HOTKEY_ID) {
		obs_data_array_t *a = obs_hotkey_save(g_hk_toggle);
		obs_data_set_array(d.get(), "hotkey_toggle", a);
		obs_data_array_release(a);
	}
	if (g_hk_move != OBS_INVALID_HOTKEY_ID) {
		obs_data_array_t *a = obs_hotkey_save(g_hk_move);
		obs_data_set_array(d.get(), "hotkey_move", a);
		obs_data_array_release(a);
	}
	if (g_hk_mod != OBS_INVALID_HOTKEY_ID) {
		obs_data_array_t *a = obs_hotkey_save(g_hk_mod);
		obs_data_set_array(d.get(), "hotkey_moderate", a);
		obs_data_array_release(a);
	}
	std::string path = st::config_path(FILE_NAME);
	if (!obs_data_save_json_safe(d.get(), path.c_str(), "tmp", "bak"))
		st::warn("screen overlay: couldn't save %s", path.c_str());
}

void read_settings()
{
	std::string path = st::config_path(FILE_NAME);
	st::Data d(st::file_exists(path) ? obs_data_create_from_json_file_safe(path.c_str(), "bak") : nullptr);
	if (!d)
		return;
	obs_data_set_default_bool(d.get(), "hide_capture", true);
	obs_data_set_default_bool(d.get(), "locked", true);
	obs_data_set_default_int(d.get(), "opacity", 100);
	g_cfg.on = obs_data_get_bool(d.get(), "on");
	g_hidden = g_cfg.on && obs_data_get_bool(d.get(), "hidden");
	g_cfg.hide = obs_data_get_bool(d.get(), "hide_capture");
	g_cfg.locked = obs_data_get_bool(d.get(), "locked");
	g_cfg.opacity = (int)std::clamp<long long>(obs_data_get_int(d.get(), "opacity"), 20, 100);
	g_place_test = obs_data_get_bool(d.get(), "place_test");
	std::string show = obs_data_get_string(d.get(), "show");
	g_cfg.show = show == "url" || show == "source" ? show : "chat";
	g_cfg.url = obs_data_get_string(d.get(), "url");
	g_cfg.source = obs_data_get_string(d.get(), "show_source");
	obs_data_set_default_int(d.get(), "fps", FPS);
	g_cfg.fps = fps_or(obs_data_get_int(d.get(), "fps"), FPS);
	g_fps = g_cfg.fps;
	if (obs_data_has_user_value(d.get(), "w"))
		g_cfg.geo = QRect((int)obs_data_get_int(d.get(), "x"), (int)obs_data_get_int(d.get(), "y"),
				  (int)obs_data_get_int(d.get(), "w"), (int)obs_data_get_int(d.get(), "h"));
	g_src_settings.reset(obs_data_get_obj(d.get(), "source"));
	g_hk_toggle_data = obs_data_get_array(d.get(), "hotkey_toggle");
	g_hk_move_data = obs_data_get_array(d.get(), "hotkey_move");
	g_hk_mod_data = obs_data_get_array(d.get(), "hotkey_moderate");
}

// enough of it on some screen to see and grab
bool on_screen(const QRect &r)
{
	if (!r.isValid())
		return false;
	QRect core = r.adjusted(40, 40, -40, -40);
	if (!core.isValid())
		core = r;
	for (QScreen *s : QGuiApplication::screens())
		if (s->availableGeometry().intersects(core))
			return true;
	return false;
}

// where the window goes: where it was, if that's still on a screen; else the right of the main one
QRect place()
{
	if (g_cfg.geo.isValid() && g_cfg.geo.width() >= 120 && g_cfg.geo.height() >= 80 && on_screen(g_cfg.geo))
		return g_cfg.geo;
	QScreen *s = QGuiApplication::primaryScreen();
	QRect a = s ? s->availableGeometry() : QRect(0, 0, 1920, 1080);
	int w = 420, h = std::min(600, a.height() - 80);
	return QRect(a.right() - w - 40, a.top() + (a.height() - h) / 2, w, h);
}

// ------------------------------------------------------------------ the private source

bool src_bool(const char *key, bool def)
{
	obs_data_t *s = g_src ? obs_source_get_settings(g_src) : nullptr;
	obs_data_t *d = s ? s : g_src_settings.get();
	bool v = def;
	if (d && obs_data_has_user_value(d, key))
		v = obs_data_get_bool(d, key);
	obs_data_release(s);
	return v;
}

void src_set(const char *key, bool v)
{
	if (!g_src_settings)
		g_src_settings.reset(obs_data_create());
	obs_data_set_bool(g_src_settings.get(), key, v);
	if (g_src) {
		st::Data d(obs_data_create());
		obs_data_set_bool(d.get(), key, v);
		obs_source_update(g_src, d.get());
	}
}

// its chat's size keys (width, height, chat_scale): 0 when it has none yet
long long src_int(const char *key)
{
	obs_data_t *s = g_src ? obs_source_get_settings(g_src) : nullptr;
	obs_data_t *d = s ? s : g_src_settings.get();
	long long v = d && obs_data_has_user_value(d, key) ? obs_data_get_int(d, key) : 0;
	obs_data_release(s);
	return v;
}

void src_set_int(const char *key, long long v)
{
	if (!g_src_settings)
		g_src_settings.reset(obs_data_create());
	obs_data_set_int(g_src_settings.get(), key, v);
	if (g_src) {
		st::Data d(obs_data_create());
		obs_data_set_int(d.get(), key, v);
		obs_source_update(g_src, d.get());
	}
}

// its own source (chat or web page): made at the window's size, then it keeps its own (the window
// scales it)
obs_source_t *owned()
{
	return g_src ? g_src : g_web;
}

// what the window draws
obs_source_t *shown()
{
	return g_cfg.show == "source" ? g_ext : owned();
}

bool has_browser()
{
	return obs_source_get_display_name("browser_source") != nullptr;
}

// A link as typed: a web address (https:// added when it has none) or a file on this PC.
// Empty: not one it can show.
std::string clean_url(const std::string &in, bool *local = nullptr)
{
	QString u = QString::fromStdString(in).trimmed();
	if (local)
		*local = false;
	if (u.isEmpty())
		return {};
	if (QRegularExpression("^[A-Za-z]:[\\\\/]").match(u).hasMatch() || u.startsWith("\\\\")) { // C:\... or \\server\...
		if (local)
			*local = true;
		return u.toStdString();
	}
	if (u.startsWith("file:", Qt::CaseInsensitive)) {
		QUrl f(u);
		if (local)
			*local = true;
		return f.isLocalFile() ? f.toLocalFile().toStdString() : std::string();
	}
	if (!u.contains("://"))
		u = "https://" + u;
	QUrl q(u, QUrl::StrictMode);
	if (!q.isValid() || q.host().isEmpty() || (q.scheme() != "https" && q.scheme() != "http"))
		return {};
	return q.toString().toStdString();
}

// the window's size in physical px (for its own source, the first time it's made)
QSize window_px();

void make_chat()
{
	if (g_src)
		return;
	st::Data s(obs_data_create());
	if (g_src_settings)
		obs_data_apply(s.get(), g_src_settings.get());
	if (!obs_data_has_user_value(s.get(), "width")) { // (the first time: the window's size)
		QSize px = window_px();
		obs_data_set_int(s.get(), "width", std::max(50, px.width()));
		obs_data_set_int(s.get(), "height", std::max(50, px.height()));
	}
	g_src = obs_source_create_private(ov::CHAT_ID, SOURCE_NAME, s.get());
	if (!g_src) {
		st::warn("screen overlay: couldn't make its chat (is the Sintools Chat source registered?)");
		return;
	}
	obs_source_inc_showing(g_src);
}

// Its own browser source. Its sound is Monitor only: OBS's monitoring device, not its stream mix.
void make_web(int w_px, int h_px)
{
	if (g_web || g_cfg.url.empty())
		return;
	if (!has_browser()) {
		st::warn("screen overlay: OBS has no Browser source, so it can't show a web page");
		return;
	}
	bool local = false;
	std::string u = clean_url(g_cfg.url, &local);
	if (u.empty())
		return;
	st::Data s(obs_data_create());
	obs_data_set_bool(s.get(), "is_local_file", local);
	obs_data_set_string(s.get(), local ? "local_file" : "url", u.c_str());
	obs_data_set_int(s.get(), "width", std::max(50, w_px));
	obs_data_set_int(s.get(), "height", std::max(50, h_px));
	obs_data_set_bool(s.get(), "reroute_audio", true); // (its sound through OBS, so it can stay off stream)
	g_web = obs_source_create_private("browser_source", WEB_NAME, s.get());
	if (!g_web) {
		st::warn("screen overlay: couldn't make its browser source");
		return;
	}
	obs_source_set_monitoring_type(g_web, OBS_MONITORING_TYPE_MONITOR_ONLY);
	obs_source_inc_showing(g_web);
}

// Your source, by name. Shown (as a projector shows it), never changed or made active.
void find_ext()
{
	if (g_ext || g_cfg.source.empty())
		return;
	obs_source_t *s = obs_get_source_by_name(g_cfg.source.c_str());
	if (!s)
		return;
	if (!(obs_source_get_output_flags(s) & OBS_SOURCE_VIDEO) || obs_source_removed(s)) {
		obs_source_release(s);
		return;
	}
	g_ext = s;
	obs_source_inc_showing(g_ext);
}

void drop_ext()
{
	if (!g_ext)
		return;
	obs_source_dec_showing(g_ext);
	obs_source_release(g_ext);
	g_ext = nullptr;
}

void make_source()
{
	if (g_cfg.show == "url") {
		QSize px = window_px();
		make_web(px.width(), px.height());
	} else if (g_cfg.show == "source") {
		find_ext();
	} else {
		make_chat();
	}
}

void free_source()
{
	gfx_stop();
	if (g_src) {
		g_src_settings.reset(obs_source_get_settings(g_src));
		obs_source_dec_showing(g_src);
		obs_source_release(g_src);
		g_src = nullptr;
	}
	if (g_web) {
		obs_source_dec_showing(g_web);
		obs_source_release(g_web);
		g_web = nullptr;
	}
	drop_ext();
}

void set_on(bool on);
void set_locked(bool locked);
void set_hide(bool hide);
void set_moderating(bool on);

// Windows 10 2004 (build 19041) or newer: before it, WDA_EXCLUDEFROMCAPTURE acts as WDA_MONITOR
bool exclude_supported()
{
	static const bool ok = [] {
		using Fn = LONG(WINAPI *)(OSVERSIONINFOW *);
		auto fn = (Fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
		OSVERSIONINFOW v = {sizeof(v)};
		if (!fn || fn(&v) != 0)
			return true; // (can't tell: try it, and check it took)
		return v.dwMajorVersion > 10 || (v.dwMajorVersion == 10 && v.dwBuildNumber >= 19041);
	}();
	return ok;
}

// OBS sets the capture setting of each of its Tool/Window/Dialog windows as it shows (from its
// "Hide OBS windows from screen capture", off by default: WDA_NONE, so it undid ours), and of every
// window when that setting changes. It leaves projectors alone, by this mark: ours carry it too.
void keep_obs_off(QWidget *w)
{
	if (QWindow *h = w->windowHandle())
		if (h->property("isOBSProjectorWindow") != true)
			h->setProperty("isOBSProjectorWindow", true);
}

// Sets a window's capture setting and checks it took: "hidden" (left out), "black" (WDA_MONITOR:
// captures get a black box, on Windows older than 10 2004), "failed", or "shown" (hide off).
// `err`: GetLastError of the last set that failed.
std::string apply_affinity(HWND h, bool hide, DWORD *err = nullptr)
{
	DWORD cur = 0;
	auto is = [&](DWORD want) { return GetWindowDisplayAffinity(h, &cur) && cur == want; };
	auto set = [&](DWORD want) {
		if (!SetWindowDisplayAffinity(h, want) && err)
			*err = GetLastError();
		return is(want);
	};
	if (!hide) {
		if (!is(WDA_NONE))
			set(WDA_NONE);
		return "shown";
	}
	if (exclude_supported() && (is(WDA_EXCLUDEFROMCAPTURE) || set(WDA_EXCLUDEFROMCAPTURE)))
		return "hidden";
	if (is(WDA_MONITOR) || set(WDA_MONITOR))
		return "black";
	return "failed";
}

// A top-level window of ours (a menu) left out of captures too, as the overlay is: now (it makes
// its native window) and once it's up (in case it was made again as it showed)
void hide_from_capture(QWidget *w)
{
	if (!g_cfg.hide)
		return;
	apply_affinity((HWND)w->winId(), true);
	keep_obs_off(w);
	QTimer::singleShot(0, w, [w] {
		if (g_cfg.hide && w->isVisible())
			apply_affinity((HWND)w->winId(), true);
	});
}

// ------------------------------------------------------------------ the viewer card (UI thread)

// Chat+'s viewer card, in the overlay: a child of its window, so it's left out of captures with it
// (a window of its own wouldn't be). No tooltips (they're windows of their own too) and no typing
// (the overlay never takes the game's keyboard): a warning's reason is picked from a few.
const char *CARD_STYLE = R"(
#soCard { background: #1f1f23; border: 1px solid #3a3a42; border-radius: 6px; }
#soCard QLabel { color: #efeff1; font-size: 12px; }
#soCard QLabel#who { font-size: 13px; font-weight: bold; }
#soCard QLabel#quote { color: #adadb8; }
#soCard QLabel#say { color: #adadb8; }
#soCard QLabel#say[bad="true"] { color: #ff8080; }
#soCard QPushButton { color: #efeff1; background: #2f2f35; border: 0; border-radius: 4px; min-height: 24px;
  max-height: 24px; padding: 0 7px; font-size: 12px; }
#soCard QPushButton:hover:!disabled { background: #3a3a42; }
#soCard QPushButton:disabled { color: #6e6e78; }
#soCard QPushButton[armed="true"] { background: #eb0400; }
#soCard QPushButton#x { background: transparent; color: #adadb8; font-size: 15px; min-width: 24px; max-width: 24px; padding: 0; }
#soCard QPushButton#warnr { background: #4a3200; }
#soCard QPushButton#warnr:hover { background: #8a5600; }
)";

const char *WARN_REASONS[] = {"Please follow the chat rules.", "No spam, please.", "Keep it kind.",
			      "No self-promotion, please."};

class Card : public QFrame {
public:
	explicit Card(QWidget *parent) : QFrame(parent)
	{
		setObjectName("soCard");
		setAttribute(Qt::WA_StyledBackground);
		setStyleSheet(CARD_STYLE);
		setCursor(Qt::ArrowCursor);
		auto *v = new QVBoxLayout(this);
		v->setContentsMargins(10, 8, 8, 9);
		v->setSpacing(5);
		auto *top = new QHBoxLayout;
		top->setSpacing(6);
		who = new QLabel(this);
		who->setObjectName("who");
		who->setTextFormat(Qt::PlainText);
		x = button("✕", "x");
		top->addWidget(who, 1);
		top->addWidget(x);
		v->addLayout(top);
		quote = new QLabel(this);
		quote->setObjectName("quote");
		quote->setTextFormat(Qt::PlainText);
		quote->setWordWrap(true);
		v->addWidget(quote);
		auto *r1 = new QHBoxLayout;
		r1->setSpacing(4);
		del = button("Delete");
		r1->addWidget(del);
		const char *tl[4] = {"1m", "10m", "1h", "24h"};
		for (int i = 0; i < 4; i++)
			r1->addWidget(t[i] = button(tl[i]));
		r1->addStretch();
		v->addLayout(r1);
		auto *r2 = new QHBoxLayout;
		r2->setSpacing(4);
		r2->addWidget(warn = button("Warn"));
		r2->addWidget(ban = button("Ban"));
		r2->addWidget(unban = button("Unban"));
		r2->addWidget(pop = button("Pop out ↗"));
		r2->addStretch();
		v->addLayout(r2);
		warns = new QWidget(this);
		auto *wv = new QVBoxLayout(warns);
		wv->setContentsMargins(0, 2, 0, 0);
		wv->setSpacing(3);
		for (const char *r : WARN_REASONS) {
			QPushButton *b = button(r, "warnr");
			wv->addWidget(b);
			QObject::connect(b, &QPushButton::clicked, this, [this, r] { act("warn", 0, r); });
		}
		warns->hide();
		v->addWidget(warns);
		say = new QLabel(this);
		say->setObjectName("say");
		say->setTextFormat(Qt::PlainText);
		say->setWordWrap(true);
		v->addWidget(say);

		arm_t = new QTimer(this);
		arm_t->setSingleShot(true);
		QObject::connect(arm_t, &QTimer::timeout, this, [this] { disarm(); });
		QObject::connect(x, &QPushButton::clicked, this, [this] { close_card(); });
		QObject::connect(del, &QPushButton::clicked, this, [this] { act("del", 0); });
		const int ts[4] = {60, 600, 3600, 86400};
		for (int i = 0; i < 4; i++)
			QObject::connect(t[i], &QPushButton::clicked, this, [this, s = ts[i]] { act("t", s); });
		QObject::connect(warn, &QPushButton::clicked, this, [this] {
			warns->setVisible(!warns->isVisible());
			fit();
		});
		QObject::connect(ban, &QPushButton::clicked, this, [this] {
			if (!armed) {
				armed = true;
				ban->setProperty("armed", true);
				ban->setText("Click again to ban");
				restyle(ban);
				arm_t->start(3000);
				return;
			}
			disarm();
			act("ban", 0);
		});
		QObject::connect(unban, &QPushButton::clicked, this, [this] { act("unban", 0); });
		QObject::connect(pop, &QPushButton::clicked, this, [this] { act("pop", 0); });
		hide();
	}

	// the line clicked, `line` its box in the window's (logical) px
	void open(const mod::Target &tg, QRectF line)
	{
		target = tg;
		serial++;
		disarm();
		warns->hide();
		QString pf = tg.platform == "kick" ? "Kick" : tg.platform == "youtube" ? "YouTube" : tg.platform == "test" ? "test chat" : "Twitch";
		who->setText((tg.name.isEmpty() ? tg.login : tg.name) + "  ·  " + pf);
		QString q = tg.text.simplified();
		quote->setText(q.size() > 140 ? q.left(139) + "…" : q);
		quote->setVisible(!q.isEmpty());
		buttons();
		QString no = mod::why_not(tg, "ban");
		said(no == "Your own message." ? no : QString());
		if (tg.platform == "youtube")
			said(no, true);
		anchor = line;
		show();
		raise();
		fit();
	}

	void close_card()
	{
		serial++;
		disarm();
		hide();
	}

	mod::Target target;

private:
	QPushButton *button(const QString &text, const char *name = nullptr)
	{
		auto *b = new QPushButton(text, this);
		if (name)
			b->setObjectName(name);
		b->setCursor(Qt::PointingHandCursor);
		b->setFocusPolicy(Qt::NoFocus);
		return b;
	}

	static void restyle(QWidget *w)
	{
		w->style()->unpolish(w);
		w->style()->polish(w);
	}

	void disarm()
	{
		armed = false;
		arm_t->stop();
		ban->setProperty("armed", false);
		ban->setText("Ban");
		restyle(ban);
	}

	void said(const QString &text, bool bad = false)
	{
		say->setText(text);
		say->setVisible(!text.isEmpty());
		say->setProperty("bad", bad);
		restyle(say);
		fit();
	}

	void buttons()
	{
		auto ok = [this](const char *what) { return mod::why_not(target, what).isEmpty(); };
		del->setEnabled(ok("del"));
		for (QPushButton *b : t)
			b->setEnabled(ok("t"));
		ban->setEnabled(ok("ban"));
		unban->setEnabled(ok("unban"));
		warn->setEnabled(ok("warn"));
		pop->setEnabled(ok("pop"));
	}

	// a size for its contents, beside the line: under it if there's room, else over it
	void fit()
	{
		QWidget *p = parentWidget();
		if (!p || isHidden())
			return;
		int w = std::min(320, p->width() - 12);
		setFixedWidth(std::max(150, w));
		layout()->activate();
		int h = std::max(heightForWidth(width()), sizeHint().height());
		resize(width(), h);
		int x = std::clamp((int)anchor.left(), 6, std::max(6, p->width() - width() - 6));
		int y = (int)anchor.bottom() + 4;
		if (y + h > p->height() - 6)
			y = (int)anchor.top() - h - 4;
		y = std::clamp(y, 6, std::max(6, p->height() - h - 6));
		move(x, y);
	}

	void act(const QString &what, int seconds, const QString &reason = {})
	{
		for (QPushButton *b : findChildren<QPushButton *>())
			if (b != x)
				b->setEnabled(false);
		said("…");
		const int at = serial;
		QPointer<Card> self(this);
		mod::Target tg = target;
		mod::run(tg, what, seconds, reason, [self, at, what, tg](const QString &err, const QString &done) {
			if (!self || self->serial != at)
				return;
			self->buttons();
			for (QPushButton *b : self->warns->findChildren<QPushButton *>())
				b->setEnabled(true);
			if (!err.isEmpty())
				return self->said(err, true);
			self->said(done);
			self->warns->hide();
			self->fit();
			// made-up chat: show it happened on the line itself
			if (tg.platform == "test" && (what == "del" || what == "t" || what == "ban") && g_src)
				ov::pet_link::call(g_src, "strike",
						   QJsonDocument(QJsonObject{{"id", tg.id}, {"hide", what != "del"}})
							   .toJson(QJsonDocument::Compact)
							   .toStdString());
			if (what != "unban" && what != "warn" && what != "pop")
				QTimer::singleShot(700, self, [self, at] {
					if (self && self->serial == at)
						self->close_card();
				});
		});
	}

	QLabel *who, *quote, *say;
	QPushButton *x, *del, *t[4], *warn, *ban, *unban, *pop;
	QWidget *warns;
	QTimer *arm_t;
	bool armed = false;
	int serial = 0;
	QRectF anchor;
};

// ------------------------------------------------------------------ the window (UI thread)

class Win : public QWidget {
public:
	Win()
		: QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
					   Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint)
	{
		setAttribute(Qt::WA_TranslucentBackground);
		setAttribute(Qt::WA_NoSystemBackground);
		setAttribute(Qt::WA_ShowWithoutActivating);
		setAttribute(Qt::WA_DeleteOnClose, false);
		setWindowTitle(SOURCE_NAME);
		setMouseTracking(true);
		setMinimumSize(MIN, MIN);
		// Drawn on the GPU: a QRhiWidget in it makes Qt compose the whole window with Direct3D, and
		// a see-through GPU window is layered with one alpha (SetLayeredWindowAttributes) and
		// see-through per pixel by DWM. Qt draws a see-through window that isn't on the GPU with
		// UpdateLayeredWindow, and Windows 10 won't leave such a window out of captures
		// (SetWindowDisplayAffinity: error 8; Windows 11 will). It draws nothing itself: hidden.
		gpu = new QRhiWidget(this);
		gpu->setGeometry(0, 0, 1, 1);
		gpu->hide();
		card = new Card(this);
		bar = new QFrame(this);
		bar->setObjectName("soBar");
		bar->setAttribute(Qt::WA_StyledBackground);
		bar->setStyleSheet("#soBar { background: rgba(31, 31, 35, 235); border-radius: 5px; }"
				   "#soBar QLabel { color: #efeff1; font-size: 12px; }"
				   "#soBar QPushButton { color: #000; background: #e8c478; border: 0; border-radius: 4px;"
				   " min-height: 22px; max-height: 22px; padding: 0 9px; font-size: 12px; font-weight: bold; }");
		auto *bl = new QHBoxLayout(bar);
		bl->setContentsMargins(9, 4, 4, 4);
		auto *bt = new QLabel("Moderating: click a message", bar);
		auto *done = new QPushButton("Done", bar);
		done->setCursor(Qt::PointingHandCursor);
		done->setFocusPolicy(Qt::NoFocus);
		bl->addWidget(bt, 1);
		bl->addWidget(done);
		QObject::connect(done, &QPushButton::clicked, this, [] { scr::set_moderating(false); });
		bar->hide();
		// Moderating catches clicks over the game: it pauses by itself after a minute without the
		// mouse on it (until the hotkey, or hiding and showing the overlay), or with the mouse parked on it (a game that holds the cursor in one spot).
		idle = new QTimer(this);
		idle->setInterval(60000);
		QObject::connect(idle, &QTimer::timeout, this, [this] {
			QPoint at = QCursor::pos();
			if (geometry().contains(at) && at != idle_at) {
				idle_at = at;
				return; // (still being used)
			}
			set_moderating(false); // (the window's own: g_want_moderating stays)
		});
		// Games and other overlays push themselves on top too, and Windows can drop a window's
		// capture setting when it's made again: both are checked every 2 s, and so is its place.
		auto *t = new QTimer(this);
		t->setInterval(2000);
		QObject::connect(t, &QTimer::timeout, this, [this] {
			native();
			follow_source();
			keep_place();
			watch_ext();
		});
		t->start();
		// its native window now, marked before it first shows so OBS never resets its capture setting
		winId();
		keep_obs_off(this);
	}

	void take_frame()
	{
		std::lock_guard<std::mutex> g(g_fmu);
		frame = g_front;
		update();
	}

	void set_locked(bool l)
	{
		locked = l;
		dragging = false;
		native();
		unsetCursor();
		update();
	}

	void set_moderating(bool on)
	{
		moderating = on;
		card->close_card();
		bar->setVisible(on);
		place_bar();
		idle_at = QPoint(-99999, -99999);
		if (on)
			idle->start();
		else
			idle->stop();
		native();
		unsetCursor();
		update();
	}

	bool is_moderating() const { return moderating; }

	static constexpr int MIN = 60; // its smallest side (logical px)

	// the size the source is drawn into: the window in physical pixels
	QSize px() const
	{
		qreal r = devicePixelRatioF();
		return QSize((int)std::lround(width() * r), (int)std::lround(height() * r));
	}

	void push()
	{
		QSize p = px();
		g_fit_w = (uint32_t)std::max(0, p.width());
		g_fit_h = (uint32_t)std::max(0, p.height());
	}

	// the shown source's own size (its px); empty until it has one
	static QSize src_px()
	{
		obs_source_t *s = shown();
		return s ? QSize((int)obs_source_get_width(s), (int)obs_source_get_height(s)) : QSize();
	}

	// where the source sits in the window: logical px per source px, and its top-left (fitted, centred)
	bool mapping(qreal &sc, QPointF &off) const
	{
		QSize s = src_px();
		if (s.isEmpty())
			return false;
		sc = std::min((qreal)width() / s.width(), (qreal)height() / s.height());
		off = QPointF((width() - s.width() * sc) / 2, (height() - s.height() * sc) / 2);
		return true;
	}

	// The window takes the shown source's shape, at the same width (or less, to fit the screen):
	// a new pick, or a new size in the source's Properties.
	void fit_shape()
	{
		QSize s = src_px();
		if (s.isEmpty())
			return;
		const double a = (double)s.width() / s.height();
		int w = width(), h = (int)std::lround(w / a);
		if (std::abs(h - height()) <= 2)
			return;
		QScreen *scr = screen() ? screen() : QGuiApplication::primaryScreen();
		int max_h = scr ? scr->availableGeometry().height() - 40 : 1040;
		if (h > max_h) {
			h = max_h;
			w = (int)std::lround(h * a);
		}
		card->close_card();
		resize(std::max(MIN, w), std::max(MIN, h));
		if (g_cfg.geo.isValid())
			g_cfg.geo.setSize(size()); // (its size only: where it is may be where Windows moved it)
		else
			g_cfg.geo = geometry();
		push();
	}

	// Its opacity: none while it's to be left out of captures and Windows won't (blanked)
	double opacity() const { return blanked ? 0.0 : g_cfg.opacity / 100.0; }

	// Windows' side of it: click-through, never focused, on top, left out of captures
	void native()
	{
		if (!isVisible())
			return;
		// (first: Qt rewrites the layered style for it)
		if (std::abs(windowOpacity() - opacity()) > 0.001)
			setWindowOpacity(opacity());
		HWND h = (HWND)winId();
		LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
		LONG_PTR want = ex | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
		if (blanked || (locked && !moderating)) // (blanked: unseen, so never in the way of a click)
			want |= WS_EX_TRANSPARENT | WS_EX_LAYERED;
		else
			want &= ~(LONG_PTR)WS_EX_TRANSPARENT;
		if (want != ex)
			SetWindowLongPtrW(h, GWL_EXSTYLE, want);
		if (!dragging)
			SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0,
				     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOSENDCHANGING);
		keep_obs_off(this);
		DWORD cur = 0, err = 0;
		if (g_cfg.hide && g_capture == "hidden" && GetWindowDisplayAffinity(h, &cur) && cur != WDA_EXCLUDEFROMCAPTURE)
			st::warn("screen overlay: its capture setting was reset (to %lu): set again", cur);
		std::string was = g_capture, now = apply_affinity(h, g_cfg.hide, &err);
		g_capture = now;
		if (now == "failed")
			g_capture_err = err;
		if (now != was && now == "black")
			st::warn("screen overlay: Windows can't leave it out of captures (error %lu; that needs Windows 10 "
				 "version 2004 or newer), so captures show a black box there instead",
				 err);
		else if (now != was && now == "failed")
			st::warn("screen overlay: Windows wouldn't keep it out of captures (error %lu), so it's see-through "
				 "until it does (or disable Hide from Capture)",
				 err);
		else if (now != was && was == "failed" && now == "hidden")
			st::info("screen overlay: left out of captures now");
		// Hide it from your stream, and Windows won't: nothing to see, on screen or on stream, rather
		// than on stream. Asked again every 5 s (it stays up, see-through: no flash on stream).
		const bool blank = now == "failed";
		if (blank && !retrying) {
			retrying = true;
			QTimer::singleShot(5000, this, [this] {
				retrying = false;
				native();
			});
		}
		if (blank != blanked) {
			blanked = blank;
			QTimer::singleShot(0, this, [this] { native(); }); // (its opacity and click-through, now)
		}
	}

	// Its capture setting again once it's really up, in case anything (OBS, Qt, Windows) set it as it showed
	void native_soon()
	{
		for (int ms : {0, 300})
			QTimer::singleShot(ms, this, [this] { native(); }); // (dropped if it's gone by then)
	}

protected:
	void showEvent(QShowEvent *) override
	{
		native();
		native_soon();
		push();
	}

	// a new native window (Qt makes one again for some changes): its marks and settings again
	bool event(QEvent *e) override
	{
		bool r = QWidget::event(e);
		if (e->type() == QEvent::WinIdChange && isVisible()) {
			native();
			native_soon();
		}
		return r;
	}

	// A click never activates it (the game keeps the keyboard, and OBS's hotkeys keep working). Only
	// WM_MOUSEACTIVATE is answered here: no key message is ever taken.
	bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
	{
		MSG *m = static_cast<MSG *>(message);
		if (type == "windows_generic_MSG" && m && m->message == WM_MOUSEACTIVATE && result) {
			*result = MA_NOACTIVATE;
			return true;
		}
		return QWidget::nativeEvent(type, message, result);
	}

	// On and off are Sintools' (the settings page, the hotkey, its menu): a WM_CLOSE from elsewhere
	// would hide it while Sintools still thinks it's on.
	void closeEvent(QCloseEvent *e) override { e->ignore(); }

	void resizeEvent(QResizeEvent *) override
	{
		push();
		place_bar();
		if (card->isVisible())
			card->close_card();
	}

	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setCompositionMode(QPainter::CompositionMode_Source);
		p.fillRect(rect(), Qt::transparent);
		p.setCompositionMode(QPainter::CompositionMode_SourceOver);
		if (moderating && locked) {
			// a pixel with no alpha lets clicks through: a faint tint catches them all
			p.fillRect(rect(), QColor(14, 11, 11, 40));
			p.setPen(QPen(QColor(232, 196, 120, 200), 2));
			p.drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
		}
		if (!locked) {
			// grabbable: a pixel with no alpha lets clicks through, so the whole box gets a tint
			p.setRenderHint(QPainter::Antialiasing);
			p.fillRect(rect(), QColor(14, 11, 11, 120));
			QPen pen(QColor(232, 196, 120, 230), 2, Qt::DashLine);
			p.setPen(pen);
			p.drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
			QPolygonF grip;
			grip << QPointF(width() - 2, height() - 22) << QPointF(width() - 2, height() - 2)
			     << QPointF(width() - 22, height() - 2);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(232, 196, 120, 230));
			p.drawPolygon(grip);
			QFont f = font();
			f.setPixelSize(13);
			f.setBold(true);
			p.setFont(f);
			p.setPen(QColor(240, 232, 220));
			QRect tr = rect().adjusted(12, 10, -12, -10);
			p.drawText(tr, Qt::AlignTop | Qt::AlignHCenter | Qt::TextWordWrap,
				   "Custom Overlay Window\nDrag to move, drag the corner to scale.\nRight-click when it's in place.");
		}
		if (!frame.isNull()) {
			// Fitted, centred. A new size shows here at once, but the frame drawn at that size comes
			// a few frames later: until then the last one is scaled to it.
			const qreal fw = frame.width(), fh = frame.height();
			const qreal k = std::min(width() / fw, height() / fh);
			QRectF to((width() - fw * k) / 2, (height() - fh * k) / 2, fw * k, fh * k);
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			p.drawImage(to, frame);
		}
	}

	bool in_grip(QPointF pt) const { return pt.x() > width() - 24 && pt.y() > height() - 24; }

	void mousePressEvent(QMouseEvent *e) override
	{
		if (moderating && locked) {
			idle->start();
			idle_at = QPoint(-99999, -99999);
			if (e->button() == Qt::LeftButton)
				pick(e->position());
			return;
		}
		if (locked || e->button() != Qt::LeftButton)
			return;
		dragging = true;
		resizing = in_grip(e->position());
		press = e->globalPosition().toPoint();
		start = geometry();
	}

	void mouseMoveEvent(QMouseEvent *e) override
	{
		if (moderating && locked) {
			setCursor(line_at(e->position()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
			return;
		}
		if (locked)
			return;
		if (!dragging) {
			setCursor(in_grip(e->position()) ? Qt::SizeFDiagCursor : Qt::SizeAllCursor);
			return;
		}
		QPoint d = e->globalPosition().toPoint() - press;
		if (resizing) {
			// scaled: it keeps the source's shape, and follows whichever way the corner went further
			QSize s = src_px();
			double a = s.isEmpty() ? (double)start.width() / std::max(1, start.height()) : (double)s.width() / s.height();
			double k = std::max((double)(start.width() + d.x()) / std::max(1, start.width()),
					    (double)(start.height() + d.y()) / std::max(1, start.height()));
			double w = std::max(1.0, start.width() * k), h = w / a;
			const double up = std::max({1.0, MIN / w, MIN / h});
			resize((int)std::lround(w * up), (int)std::lround(h * up));
		} else
			move(start.topLeft() + d);
	}

	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (e->button() != Qt::LeftButton || !dragging)
			return;
		dragging = false;
		g_cfg.geo = geometry();
		push();
		save();
	}

	void contextMenuEvent(QContextMenuEvent *e) override
	{
		if (locked)
			return;
		QMenu m(this);
		m.setWindowFlag(Qt::NoDropShadowWindowHint); // (Windows draws the shadow as a window of its own)
		hide_from_capture(&m);
		m.addAction("Lock Position", [] { scr::set_locked(true); });
		QAction *hide = m.addAction("Hide from Capture", [](bool on) { scr::set_hide(on); });
		hide->setCheckable(true);
		hide->setChecked(g_cfg.hide);
		if (g_cfg.show == "chat") {
			QAction *test = m.addAction("Show Test Messages", [](bool on) { src_set("test", on); });
			test->setCheckable(true);
			test->setChecked(src_bool("test", false));
		}
		QAction *look = m.addAction(g_cfg.show == "url" ? "Page Settings…"
					    : g_cfg.show == "source" ? "Source Settings…"
								     : "Edit Style…",
					    [] { scr::action("look"); });
		look->setEnabled(shown() != nullptr);
		m.addSeparator();
		m.addAction("Close Overlay Window", [] { scr::set_on(false); });
		m.exec(e->globalPos());
	}

private:
	void place_bar()
	{
		bar->adjustSize();
		bar->setGeometry(6, 6, width() - 12, bar->sizeHint().height());
		bar->raise();
	}

	// the line at a point in the window (logical px): asks the chat source, in its own px
	std::optional<QJsonObject> line_at(QPointF pt) const
	{
		if (!g_src || bar->geometry().contains(pt.toPoint()))
			return std::nullopt;
		qreal sc = 1;
		QPointF off;
		if (!mapping(sc, off))
			return std::nullopt;
		// (QJson, not std::to_string: that writes "12,5" under a locale with a decimal comma)
		std::string a = QJsonDocument(QJsonObject{{"x", (pt.x() - off.x()) / sc}, {"y", (pt.y() - off.y()) / sc}})
					.toJson(QJsonDocument::Compact)
					.toStdString();
		QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(ov::pet_link::call(g_src, "hit", a))).object();
		if (!o.value("found").toBool())
			return std::nullopt;
		return o;
	}

	void pick(QPointF pt)
	{
		auto o = line_at(pt);
		if (!o) {
			card->close_card();
			return;
		}
		mod::Target t;
		t.platform = o->value("platform").toString();
		t.room = o->value("room").toString();
		t.user = o->value("user").toString();
		t.login = o->value("login").toString();
		t.name = o->value("name").toString();
		t.id = o->value("id").toString();
		t.text = o->value("text").toString();
		if (card->isVisible() && card->target.id == t.id && card->target.user == t.user) {
			card->close_card(); // (the same line again: closes it, as in the dock)
			return;
		}
		qreal sc = 1;
		QPointF off;
		mapping(sc, off);
		QRectF box(off.x() + o->value("x").toDouble() * sc, off.y() + o->value("y").toDouble() * sc,
			   o->value("w").toDouble() * sc, o->value("h").toDouble() * sc);
		card->open(t, box);
	}

	// the source's shape changed (its Properties, or a source shown as it is): the window follows
	void follow_source()
	{
		if (!dragging)
			fit_shape();
	}

	// Its place is where it was put (dragged there, or "Back to the middle"). Unplugging a screen,
	// or a game that changes the desktop's resolution, can leave it off every screen (then it waits
	// at the default place) or make Windows move it. Once its place is on a screen again, it goes back.
	void keep_place()
	{
		if (dragging || !isVisible())
			return;
		const QRect want = place(), g = geometry();
		const bool home = g_cfg.geo.isValid() && want == g_cfg.geo; // its place is on a screen
		if (!home && on_screen(g))
			return; // (its place is gone, but it can be seen where it is)
		if (std::abs(g.x() - want.x()) <= 2 && std::abs(g.y() - want.y()) <= 2 &&
		    std::abs(g.width() - want.width()) <= 2 && std::abs(g.height() - want.height()) <= 2)
			return;
		card->close_card();
		setGeometry(want);
		push();
	}

	// "source": your source deleted (dropped, so OBS can free it), renamed (followed), or back (a
	// source of that name made again, another scene collection with one)
	void watch_ext()
	{
		if (g_cfg.show != "source")
			return;
		if (g_ext && obs_source_removed(g_ext)) {
			gfx_stop();
			drop_ext();
			frame = QImage();
			update();
		}
		if (g_ext) {
			const char *n = obs_source_get_name(g_ext);
			if (n && *n && g_cfg.source != n) {
				g_cfg.source = n;
				save();
			}
			return;
		}
		find_ext();
		if (g_ext && !g_hidden)
			gfx_start(g_ext);
	}

public:
	void clear_frame()
	{
		frame = QImage();
		update();
	}

private:
	QImage frame;
	Card *card = nullptr;
	QFrame *bar = nullptr;
	QTimer *idle = nullptr;
	QPoint idle_at;            // where the cursor was when `idle` last fired
	bool locked = true, dragging = false, resizing = false, moderating = false;
	QRhiWidget *gpu = nullptr; // (see the constructor)
	bool blanked = false, retrying = false; // see-through: Windows won't leave it out of captures
	QPoint press;
	QRect start;
};

QSize window_px()
{
	if (g_win)
		return g_win->px();
	QRect g = place();
	QScreen *s = QGuiApplication::screenAt(g.center());
	qreal r = s ? s->devicePixelRatio() : 1.0;
	return QSize((int)std::lround(g.width() * r), (int)std::lround(g.height() * r));
}

void take_frame_ui(void *)
{
	g_posted = false;
	if (g_win)
		g_win->take_frame();
}

// ------------------------------------------------------------------ switches (UI thread)

void menu_tick()
{
	if (g_menu_action) {
		QSignalBlocker b(g_menu_action.data());
		g_menu_action->setChecked(g_cfg.on && !g_hidden);
	}
}

// The overlay is shown again: moderating as it was left, even if it had paused meanwhile
void resume_moderating()
{
	if (g_win && g_want_moderating && !g_win->is_moderating() && g_cfg.locked && g_cfg.show == "chat")
		g_win->set_moderating(true);
}

void set_on(bool on)
{
	g_cfg.on = on;
	if (!on)
		g_hidden = false;
	if (g_loaded) {
		if (on) {
			make_source();
			// (a web page or source not there yet still gets its window, to place: it shows once it is)
			if (g_cfg.show != "chat" || g_src) {
				if (!g_win) {
					g_win = new Win();
					g_win->setGeometry(place());
				}
				g_win->setWindowOpacity(g_win->opacity());
				g_win->set_locked(g_cfg.locked);
				if (!g_cfg.locked)
					g_want_moderating = false; // (one or the other)
				if (!g_hidden) { // (put away when OBS closed: its chat is collected, the window waits)
					g_win->show();
					if (obs_source_t *s = shown())
						gfx_start(s);
					resume_moderating();
				}
			} else {
				g_cfg.on = false; // (no chat to draw: the settings page shouldn't say it's on)
			}
		} else {
			// (g_cfg.geo is kept up to date by the moves it makes itself, so where Windows may
			// have pushed it isn't saved as its place)
			if (Win *w = g_win.data()) { // (later: this may come from the window's own menu)
				g_win = nullptr;
				w->hide();
				w->deleteLater();
			}
			free_source();
			g_capture = "off";
		}
	}
	menu_tick();
	save();
}

// The hotkey's hide: the window goes and stops drawing; its source stays, still taking in chat
void set_hidden(bool hidden)
{
	if (!g_cfg.on)
		hidden = false;
	if (hidden == g_hidden)
		return;
	g_hidden = hidden;
	if (Win *w = g_win.data()) {
		if (hidden) {
			if (w->is_moderating())
				w->set_moderating(false); // (g_want_moderating stays)
			w->hide();
			gfx_stop();
		} else {
			w->show();
			if (obs_source_t *s = shown())
				gfx_start(s);
			resume_moderating();
		}
	}
	st::info("screen overlay: %s", hidden ? "hidden (its chat is kept)" : "shown again");
	menu_tick();
	save();
}

void set_locked(bool locked)
{
	g_cfg.locked = locked;
	if (locked) {
		if (!g_cfg.geo.isValid() && g_win)
			g_cfg.geo = g_win->geometry(); // (locked where it came up: that's its place now)
		if (g_place_test) {
			g_place_test = false;
			src_set("test", false);
		}
	}
	if (!locked)
		g_want_moderating = false;
	if (!locked && g_win && g_win->is_moderating())
		g_win->set_moderating(false); // (one or the other)
	if (g_win)
		g_win->set_locked(locked);
	save();
}

// Moderating: clicks on the overlay land on it (not the game) until it's stopped. Not saved.
void set_moderating(bool on)
{
	if (on && g_cfg.show != "chat")
		return; // (only chat has messages to click)
	g_want_moderating = on;
	if (on && !g_cfg.on)
		set_on(true);
	if (on && g_hidden)
		set_hidden(false);
	if (!g_win)
		return;
	if (on && !g_cfg.locked)
		set_locked(true);
	g_want_moderating = on; // (unlocked until now: coming up cleared it)
	g_win->set_moderating(on);
}

void set_hide(bool hide)
{
	g_cfg.hide = hide;
	if (g_win)
		g_win->native();
	save();
}

// What it shows changed (show, url or source): the window, if it's on, shows the new one
void reshow(bool shape)
{
	if (!g_cfg.on || !g_loaded)
		return;
	free_source();
	g_want_moderating = false;
	if (g_win) {
		g_win->set_moderating(false);
		g_win->clear_frame();
	}
	make_source();
	if (g_cfg.show == "chat" && !g_src) {
		set_on(false); // (no chat to draw)
		return;
	}
	if (g_win) {
		if (shape)
			g_win->fit_shape();
		g_win->push();
	}
	if (obs_source_t *s = g_hidden ? nullptr : shown())
		gfx_start(s);
}

void set_opacity(int pct)
{
	g_cfg.opacity = std::clamp(pct, 20, 100);
	if (g_win)
		g_win->native(); // (sets it, then its layered style: Qt rewrites that for it)
	save();
}

// the sources and scenes it can show: scenes first, then sources, each by name
std::string sources_json()
{
	struct L {
		QJsonArray scenes, inputs;
	} l;
	auto add = [](void *p, obs_source_t *s) {
		auto *l = static_cast<L *>(p);
		const char *n = obs_source_get_name(s);
		if (!n || !*n || !(obs_source_get_output_flags(s) & OBS_SOURCE_VIDEO))
			return true;
		bool scene = obs_source_is_scene(s);
		(scene ? l->scenes : l->inputs).append(QJsonObject{{"name", QString::fromUtf8(n)}, {"scene", scene}});
		return true;
	};
	obs_enum_scenes(add, &l);
	obs_enum_sources(add, &l);
	auto by_name = [](const QJsonArray &a) {
		QList<QJsonValue> v(a.begin(), a.end());
		std::sort(v.begin(), v.end(), [](const QJsonValue &x, const QJsonValue &y) {
			return QString::localeAwareCompare(x["name"].toString(), y["name"].toString()) < 0;
		});
		return v;
	};
	QJsonArray out;
	for (auto *a : {&l.scenes, &l.inputs})
		for (const QJsonValue &v : by_name(*a))
			out.append(v);
	return QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString();
}

// a hotkey's keys, for the settings page: ["Ctrl+F8", ...]
std::string hotkey_json(obs_hotkey_id id)
{
	QJsonArray out;
	obs_data_array_t *a = id != OBS_INVALID_HOTKEY_ID ? obs_hotkey_save(id) : nullptr;
	for (size_t i = 0, n = a ? obs_data_array_count(a) : 0; i < n; i++) {
		obs_data_t *b = obs_data_array_item(a, i);
		QStringList parts;
		if (obs_data_get_bool(b, "control"))
			parts << "Ctrl";
		if (obs_data_get_bool(b, "alt"))
			parts << "Alt";
		if (obs_data_get_bool(b, "shift"))
			parts << "Shift";
		if (obs_data_get_bool(b, "command"))
			parts << "Win";
		dstr k = {};
		obs_key_to_str(obs_key_from_name(obs_data_get_string(b, "key")), &k);
		parts << QString::fromUtf8(k.array ? k.array : "?");
		dstr_free(&k);
		out.append(parts.join("+"));
		obs_data_release(b);
	}
	obs_data_array_release(a);
	return QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString();
}

// the settings page sets a hotkey: {key: "OBS_KEY_F8", control, alt, shift, command} (its only
// keys from now on) or {clear: true}
void set_hotkey(obs_hotkey_id id, obs_data_t *v)
{
	if (id == OBS_INVALID_HOTKEY_ID || !v)
		return;
	obs_data_array_t *a = obs_data_array_create();
	if (!obs_data_get_bool(v, "clear")) {
		const char *key = obs_data_get_string(v, "key");
		if (obs_key_from_name(key) == OBS_KEY_NONE) {
			g_notice = "That key can't be a hotkey.";
			obs_data_array_release(a);
			return;
		}
		obs_data_t *b = obs_data_create();
		obs_data_set_string(b, "key", key);
		for (const char *m : {"control", "alt", "shift", "command"})
			obs_data_set_bool(b, m, obs_data_get_bool(v, m));
		obs_data_array_push_back(a, b);
		obs_data_release(b);
	}
	obs_hotkey_load(id, a);
	obs_data_array_release(a);
}

std::string state_ui()
{
	auto b = [](bool v) { return v ? std::string("true") : std::string("false"); };
	return "{\"on\":" + b(g_cfg.on) + ",\"hidden\":" + b(g_cfg.on && g_hidden) + ",\"hideCapture\":" + b(g_cfg.hide) + ",\"locked\":" + b(g_cfg.locked) +
	       ",\"moderating\":" + b(g_win && g_win->is_moderating()) +
	       ",\"opacity\":" + std::to_string(g_cfg.opacity) + ",\"fps\":" + std::to_string(g_cfg.fps) + ",\"follow\":" + b(src_bool("follow", true)) +
	       ",\"test\":" + b(src_bool("test", false)) + ",\"chatWidth\":" + std::to_string(src_int("width")) +
	       ",\"chatHeight\":" + std::to_string(src_int("height")) +
	       ",\"scale\":" + std::to_string(src_int("chat_scale") > 0 ? src_int("chat_scale") : 100) + ",\"capture\":" + st::jstr(g_cfg.on ? g_capture : "off") + ",\"captureError\":" + std::to_string(g_capture_err) +
	       ",\"ready\":" + b(g_loaded) + ",\"show\":" + st::jstr(g_cfg.show) + ",\"url\":" + st::jstr(g_cfg.url) +
	       ",\"urlOk\":" + b(!clean_url(g_cfg.url).empty()) + ",\"browser\":" + b(has_browser()) +
	       ",\"source\":" + st::jstr(g_cfg.source) + ",\"sourceFound\":" + b(g_ext != nullptr) +
	       ",\"sources\":" + sources_json() + ",\"hotkeys\":{\"toggle\":" + hotkey_json(g_hk_toggle) + ",\"move\":" + hotkey_json(g_hk_move) +
	       ",\"moderate\":" + hotkey_json(g_hk_mod) + "}" + (g_notice.empty() ? "" : ",\"notice\":" + st::jstr(g_notice)) + "}";
}

// runs fn on the UI thread and waits for it (the settings page's thread), 3 s at most
template<typename F> std::optional<std::string> on_ui_wait(F fn)
{
	auto pr = std::make_shared<std::promise<std::string>>();
	auto fut = pr->get_future();
	ov::on_ui([pr, fn] { pr->set_value(fn()); });
	try {
		if (fut.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
			return std::nullopt;
		return fut.get();
	} catch (...) {
		return std::nullopt; // (OBS is closing: it never ran)
	}
}

void on_hotkey(void (*fn)(), bool pressed)
{
	if (!pressed)
		return;
	obs_queue_task(OBS_TASK_UI, [](void *p) { reinterpret_cast<void (*)()>(p)(); }, reinterpret_cast<void *>(fn),
		       false);
}

// Off: on. On: put away or back, its chat kept (turning it off is the menu's or the settings page's)
void toggle_ui()
{
	if (!g_cfg.on)
		show(true);
	else
		set_hidden(!g_hidden);
}

void move_ui()
{
	if (!g_cfg.on) { // the hotkey to place it brings it up, ready to move
		g_cfg.locked = false;
		set_on(true);
		return;
	}
	if (g_hidden) { // put away: back, ready to move
		set_hidden(false);
		set_locked(false);
		return;
	}
	set_locked(!g_cfg.locked);
}

void moderate_ui()
{
	set_moderating(!(g_win && g_win->is_moderating()));
}

} // namespace

// ------------------------------------------------------------------ the easy ways in (UI thread)

bool is_on()
{
	return g_cfg.on && !g_hidden; // (seen on screen)
}

void show(bool on)
{
	if (on && g_cfg.on && g_hidden) { // put away: back, with the chat it kept
		set_hidden(false);
		return;
	}
	if (on && !g_cfg.on && !g_cfg.geo.isValid()) { // never placed: ready to drag, with chat to see
		g_cfg.locked = false;
		if (g_cfg.show == "chat" && !src_bool("test", false)) {
			src_set("test", true);
			g_place_test = true;
		}
	}
	set_on(on);
}

void start_moving()
{
	if (!g_cfg.on) {
		g_cfg.locked = false;
		show(true);
	} else {
		set_locked(false);
	}
}

void set_menu_action(void *action)
{
	g_menu_action = static_cast<QAction *>(action);
	if (!g_menu_action)
		return;
	g_menu_action->setCheckable(true);
	g_menu_action->setChecked(g_cfg.on && !g_hidden);
	QObject::connect(g_menu_action.data(), &QAction::triggered, [](bool on) { show(on); });
}

// ------------------------------------------------------------------ the module's life

void load()
{
	read_settings();
	g_hk_toggle = obs_hotkey_register_frontend(
		"sintools.screen_overlay.toggle", "Sintools: show or hide the Custom Overlay Window",
		[](void *, obs_hotkey_id, obs_hotkey_t *, bool pressed) { on_hotkey(toggle_ui, pressed); }, nullptr);
	g_hk_move = obs_hotkey_register_frontend(
		"sintools.screen_overlay.move", "Sintools: move or resize the Custom Overlay Window (press again to lock it)",
		[](void *, obs_hotkey_id, obs_hotkey_t *, bool pressed) { on_hotkey(move_ui, pressed); }, nullptr);
	g_hk_mod = obs_hotkey_register_frontend(
		"sintools.screen_overlay.moderate",
		"Sintools: moderate from the Custom Overlay Window (click a message; press again to stop)",
		[](void *, obs_hotkey_id, obs_hotkey_t *, bool pressed) { on_hotkey(moderate_ui, pressed); }, nullptr);
	if (g_hk_toggle_data)
		obs_hotkey_load(g_hk_toggle, g_hk_toggle_data);
	if (g_hk_move_data)
		obs_hotkey_load(g_hk_move, g_hk_move_data);
	if (g_hk_mod_data)
		obs_hotkey_load(g_hk_mod, g_hk_mod_data);
	obs_data_array_release(g_hk_toggle_data);
	obs_data_array_release(g_hk_move_data);
	obs_data_array_release(g_hk_mod_data);
	g_hk_toggle_data = g_hk_move_data = g_hk_mod_data = nullptr;
}

void loaded()
{
	g_loaded = true;
	if (g_cfg.on)
		set_on(true);
}

void exit()
{
	save(); // (and the hotkeys' bindings)
	mod::exit();
	delete g_win.data();
	free_source();
	g_loaded = false;
}

void scene_cleanup()
{
	if (!g_ext)
		return;
	gfx_stop();
	drop_ext();
	if (g_win)
		g_win->clear_frame();
}

void unload()
{
	if (g_hk_toggle != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hk_toggle);
	if (g_hk_move != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hk_move);
	if (g_hk_mod != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hk_mod);
	g_hk_toggle = g_hk_move = g_hk_mod = OBS_INVALID_HOTKEY_ID;
	g_src_settings.reset();
}

std::string state_json()
{
	auto r = on_ui_wait([] { return state_ui(); });
	return r ? *r : "{\"error\":\"OBS is busy. Try again.\"}";
}

std::string patch(const std::string &json)
{
	auto r = on_ui_wait([json] {
		st::Data d = st::data_json(json);
		if (!d)
			return state_ui();
		obs_data_t *p = d.get();
		auto has = [p](const char *k) { return obs_data_has_user_value(p, k); };
		if (has("hideCapture"))
			set_hide(obs_data_get_bool(p, "hideCapture"));
		if (has("locked"))
			set_locked(obs_data_get_bool(p, "locked"));
		if (has("opacity"))
			set_opacity((int)obs_data_get_int(p, "opacity"));
		if (has("fps")) {
			g_cfg.fps = fps_or(obs_data_get_int(p, "fps"), g_cfg.fps);
			g_fps = g_cfg.fps;
			save();
		}
		if (has("follow"))
			src_set("follow", obs_data_get_bool(p, "follow"));
		if (has("hotkeys")) {
			st::Data hk(obs_data_get_obj(p, "hotkeys"));
			if (hk) {
				st::Data tg(obs_data_get_obj(hk.get(), "toggle"));
				st::Data mv(obs_data_get_obj(hk.get(), "move")), md(obs_data_get_obj(hk.get(), "moderate"));
				set_hotkey(g_hk_toggle, tg.get());
				set_hotkey(g_hk_move, mv.get());
				set_hotkey(g_hk_mod, md.get());
			}
		}
		if (has("test"))
			src_set("test", obs_data_get_bool(p, "test"));
		// its chat's size (the settings page's Size section): the window keeps the text as big as it
		// was, so a wider chat makes a wider window, and the window takes the chat's new shape
		if (has("scale"))
			src_set_int("chat_scale", std::clamp<long long>(obs_data_get_int(p, "scale"), 25, 400));
		if (has("width") || has("height")) {
			long long ow = src_int("width");
			if (ow <= 0)
				ow = 440; // (the chat engine's default width)
			long long nw = has("width") ? std::clamp<long long>(obs_data_get_int(p, "width"), 100, 8192) : ow;
			if (has("width"))
				src_set_int("width", nw);
			if (has("height"))
				src_set_int("height", std::clamp<long long>(obs_data_get_int(p, "height"), 50, 8192));
			if (g_win && g_cfg.show == "chat") {
				if (ow > 0 && nw != ow) {
					QScreen *scr = g_win->screen() ? g_win->screen() : QGuiApplication::primaryScreen();
					int max_w = scr ? scr->availableGeometry().width() - 40 : 1880;
					g_win->resize(std::clamp((int)std::lround(g_win->width() * (double)nw / ow), 60, std::max(60, max_w)),
						      g_win->height());
					if (g_cfg.geo.isValid())
						g_cfg.geo.setSize(g_win->size());
				}
				g_win->fit_shape();
				g_win->push();
			}
		}
		// what it shows
		bool changed = false, shape = false;
		if (has("url")) {
			std::string u = obs_data_get_string(p, "url");
			std::string c = clean_url(u);
			if (!c.empty() || u.empty()) {
				if (c != g_cfg.url)
					changed = changed || g_cfg.show == "url";
				g_cfg.url = c;
			} else {
				g_notice = "That isn't a link it can show. Paste a web address (https://...) or a file on this PC.";
			}
		}
		if (has("source")) {
			std::string n = obs_data_get_string(p, "source");
			if (n != g_cfg.source) {
				changed = changed || g_cfg.show == "source";
				shape = true;
			}
			g_cfg.source = n;
		}
		if (has("show")) {
			std::string w = obs_data_get_string(p, "show");
			if ((w == "chat" || w == "url" || w == "source") && w != g_cfg.show) {
				g_cfg.show = w;
				changed = true;
				shape = shape || w == "source";
			}
		}
		if (changed)
			reshow(shape);
		if (has("show") && g_cfg.show == "url" && !has_browser())
			g_notice = "OBS has no Browser source here, so it can't show a web page.";
		if (has("moderating"))
			set_moderating(obs_data_get_bool(p, "moderating"));
		if (has("on") && obs_data_get_bool(p, "on") != g_cfg.on)
			show(obs_data_get_bool(p, "on"));
		else
			save();
		std::string out = state_ui();
		g_notice.clear();
		return out;
	});
	return r ? *r : "{\"error\":\"OBS is busy. Try again.\"}";
}

bool action(const std::string &what)
{
	auto run = [what]() -> std::string {
		if (what == "look") {
			obs_source_t *s = shown();
			if (!s)
				return "no";
			obs_frontend_open_source_properties(s);
			return "ok";
		}
		if (what == "center") {
			g_cfg.geo = QRect();
			if (g_win) {
				g_win->setGeometry(place());
				g_cfg.geo = g_win->geometry();
				g_win->push();
			}
			save();
			return "ok";
		}
		return "no";
	};
	// (from the context menu: already on the UI thread)
	if (obs_in_task_thread(OBS_TASK_UI))
		return run() == "ok";
	auto r = on_ui_wait(run);
	return r && *r == "ok";
}

} // namespace scr
