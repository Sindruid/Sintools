// Your stream's pets and chat on your own screen too (see mirror.hpp).
#include "mirror.hpp"
#include "engine.hpp"
#include "util.hpp"

#include <obs-module.h>
#include <callback/calldata.h>
#include <callback/proc.h>
#include <graphics/matrix4.h>
#include <graphics/vec3.h>
#include <util/platform.h>

#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPaintEvent>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QWidget>
#include <QWindow>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace ov::mirror {
namespace {

const char *FILE_NAME = "screen-mirror.json";
const char *PROC_OWNER = "void sintools_mirror_owner(out string plugin)";
const char *PROC_STATE = "void sintools_mirror_state(out string state)";
const char *PROC_PATCH = "void sintools_mirror_patch(in string json, out string state)";
// Frame rates to pick from, each for pets and chat (they're drawn apart, so each keeps its own)
const int FPS_CHOICES[] = {60, 30, 20, 15, 10};
const int PETS_FPS = 60, CHAT_FPS = 30, ALERTS_FPS = 60; // (pets and alerts move all the time; chat mostly sits still)
const char *PET_ID = "obspet";        // OBSPETS' source (pet-source.cpp's PET_SOURCE_ID)
// Sintools Alerts (overlay/alert-source.cpp), and its 0.3.0 id as Sindruid Tools
const char *ALERT_IDS[] = {"sintools_alerts", "sindruid_alerts"};
// what an item is: each kind is drawn at its own rate
enum Kind { PETS, CHAT, ALERTS, KINDS };
const int MAX_DEPTH = 8;              // scenes in scenes, groups in them

// ------------------------------------------------------------------ settings (UI thread)

struct Cfg {
	bool on = true; // the hotkey's switch: off hides both, keeping which ones you picked
	bool pets = false;
	bool chat = false;
	bool alerts = false; // Sintools Alerts (only with Sintools: OBSPETS has none)
	std::string screen; // QScreen::name(); empty: the main screen
	int pets_fps = PETS_FPS, chat_fps = CHAT_FPS, alerts_fps = ALERTS_FPS;
};
Cfg g_cfg;

// one of FPS_CHOICES; else `def`
int fps_or(long long v, int def)
{
	for (int c : FPS_CHOICES)
		if (v == c)
			return c;
	return def;
}
std::string g_plugin;          // this plugin: "sintools" | "obspet"
bool g_runs = false;           // this plugin runs it
std::atomic<bool> g_alive{false}; // (its procs outlive nothing: OBS calls them only while loaded)
bool g_loaded = false, g_closing = false;
std::string g_capture = "off"; // on | failed | off
unsigned long g_capture_err = 0; // why it failed: SetWindowDisplayAffinity's error (8 on Windows 10: an UpdateLayeredWindow window)

// Windows 10 2004 (build 19041) or newer: older ones can't leave a window out of captures at all
bool old_windows()
{
	static const bool old = [] {
		using Fn = LONG(WINAPI *)(OSVERSIONINFOW *);
		auto fn = (Fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
		OSVERSIONINFOW v = {sizeof(v)};
		if (!fn || fn(&v) != 0)
			return false; // (can't tell)
		return v.dwMajorVersion < 10 || (v.dwMajorVersion == 10 && v.dwBuildNumber < 19041);
	}();
	return old;
}
obs_hotkey_id g_hk = OBS_INVALID_HOTKEY_ID;
obs_data_array_t *g_hk_data = nullptr;

// ------------------------------------------------------------------ what the graphics side is told

struct Params {
	bool on[KINDS] = {};
	int mw = 0, mh = 0; // the monitor, in physical px (0: off)
	int fps[KINDS] = {PETS_FPS, CHAT_FPS, ALERTS_FPS};
};
std::mutex g_pmu;
Params g_params; // (g_pmu)
std::atomic<int> g_found[KINDS] = {}; // in the program scene
std::atomic<int> g_drawn[KINDS] = {}; // times each was drawn (for the test dump's rates)

// a frame for the window: `u` is the texture's place on the monitor (physical px; empty: nothing to
// show), `r` the part of it that holds anything (in the texture's px), `img` those pixels
struct Frame {
	QRect u, r;
	QImage img;
};
std::mutex g_fmu;
Frame g_front; // (g_fmu)
std::atomic<bool> g_posted{false};

// ------------------------------------------------------------------ the graphics side

struct Item {
	obs_source_t *src = nullptr; // a reference
	matrix4 m;                   // the item's px (cropped) to the canvas
	uint32_t cx = 0, cy = 0;     // its size after the crop
	obs_sceneitem_crop crop{};
	bool cropped = false;
	int kind = PETS;
};

struct Walk {
	const bool *want = nullptr; // [KINDS]
	matrix4 parent;
	int depth = 0;
	std::vector<Item> *out = nullptr;
	int *found = nullptr; // [KINDS]
};

bool walk_cb(obs_scene_t *, obs_sceneitem_t *it, void *p)
{
	Walk &wk = *static_cast<Walk *>(p);
	if (!obs_sceneitem_visible(it))
		return true;
	obs_source_t *s = obs_sceneitem_get_source(it);
	if (!s)
		return true;
	matrix4 d, m;
	obs_sceneitem_get_draw_transform(it, &d);
	matrix4_mul(&m, &d, &wk.parent); // (as OBS draws it: the item's transform, then its scene's)
	if (wk.depth < MAX_DEPTH) {
		if (obs_sceneitem_is_group(it)) {
			Walk in = wk;
			in.parent = m;
			in.depth++;
			obs_sceneitem_group_enum_items(it, walk_cb, &in);
			return true;
		}
		if (obs_scene_t *sc = obs_scene_from_source(s)) {
			Walk in = wk;
			in.parent = m;
			in.depth++;
			obs_scene_enum_items(sc, walk_cb, &in);
			return true;
		}
	}
	const char *id = obs_source_get_unversioned_id(s);
	if (!id)
		return true;
	int kind = -1;
	if (strcmp(id, PET_ID) == 0)
		kind = PETS;
	else if (ov::is_chat(id))
		kind = CHAT;
	else if (strcmp(id, ALERT_IDS[0]) == 0 || strcmp(id, ALERT_IDS[1]) == 0)
		kind = ALERTS;
	if (kind < 0)
		return true;
	++wk.found[kind];
	if (!wk.want[kind])
		return true;
	const uint32_t w = obs_source_get_width(s), h = obs_source_get_height(s);
	if (!w || !h)
		return true;
	Item item;
	obs_sceneitem_get_crop(it, &item.crop);
	const long long cx = (long long)w - item.crop.left - item.crop.right;
	const long long cy = (long long)h - item.crop.top - item.crop.bottom;
	if (cx <= 0 || cy <= 0)
		return true;
	item.cx = (uint32_t)cx;
	item.cy = (uint32_t)cy;
	item.cropped = item.crop.left || item.crop.right || item.crop.top || item.crop.bottom;
	item.m = m;
	item.kind = kind;
	item.src = obs_source_get_ref(s);
	if (item.src)
		wk.out->push_back(item);
	return true;
}

// G changes only on the graphics thread, or while the render callback is off.
// Items of one kind next to each other in the scene's order: drawn together, at that kind's rate,
// into a picture of their own that's kept until they're drawn again
struct Layer {
	gs_texrender_t *tr = nullptr;
	int kind = PETS;
	bool drawn = false;
};

struct Gfx {
	gs_texrender_t *tr = nullptr;
	std::vector<Layer> layers; // (only when both kinds are in the scene)
	std::vector<gs_texrender_t *> crops; // one for each cropped item
	gs_stagesurf_t *stage = nullptr;
	uint32_t tw = 0, th = 0;    // the texture (and the stage)
	QRect u;                    // the texture's place on the monitor
	bool pending = false;       // the stage holds a frame not read yet
	uint64_t staged_frame = 0;  // the video frame (its time) the stage was filled in
	QRect scan;                 // where to look in the staged frame
	bool scan_full = true;
	QRect content;              // what the last look found (texture px; empty: nothing)
	bool force_full = true;
	int frames = 0;
	uint64_t last_ns[KINDS] = {}; // when each was last drawn
	bool sent_empty = false;    // the window was told there's nothing (so it isn't told again)
	bool logged = false;        // the log said what it found (once each time it starts)
	QRect prev_r, prev_u;       // the last frame handed over
	// the last frame handed over (shared with the window's picture of it: both only read it), and the
	// one being read
	std::shared_ptr<std::vector<uint8_t>> prev, buf;
	std::vector<std::shared_ptr<std::vector<uint8_t>>> spare; // buffers to fill again (once the window let go)
};
Gfx G;
bool g_cb_on = false; // (UI thread)

class Win;
Win *g_win = nullptr; // (UI thread)
void take_frame_ui(void *);

void post(Frame f)
{
	{
		std::lock_guard<std::mutex> g(g_fmu);
		g_front = std::move(f);
	}
	if (!g_posted.exchange(true))
		obs_queue_task(OBS_TASK_UI, take_frame_ui, nullptr, false);
}

// Where anything is drawn in `r` of a mapped BGRA frame (empty: nothing): the box of the pixels
// with any alpha, looking at every STEP-th row and column (it's OBS's graphics thread: a quarter of
// the reads). So the box can be up to STEP - 1 px short on each side; the caller widens it.
const int STEP = 2;
QRect find_drawn(const uint8_t *data, uint32_t line, const QRect &r)
{
	int x0 = INT_MAX, x1 = -1, y0 = -1, y1 = -1;
	for (int y = r.top(); y <= r.bottom(); y += STEP) {
		const uint32_t *row = reinterpret_cast<const uint32_t *>(data + (size_t)line * y);
		int a = -1;
		for (int x = r.left(); x <= r.right(); x += STEP)
			if (row[x] >> 24) {
				a = x;
				break;
			}
		if (a < 0)
			continue;
		int b = a;
		for (int x = r.left() + (r.width() - 1) / STEP * STEP; x > a; x -= STEP)
			if (row[x] >> 24) {
				b = x;
				break;
			}
		if (y0 < 0)
			y0 = y;
		y1 = y;
		x0 = std::min(x0, a);
		x1 = std::max(x1, b);
	}
	if (y0 < 0)
		return {};
	return QRect(QPoint(x0, y0), QPoint(x1, y1));
}

void read_back()
{
	if (!G.pending || !G.stage)
		return;
	G.pending = false;
	uint8_t *data = nullptr;
	uint32_t line = 0;
	if (!gs_stagesurface_map(G.stage, &data, &line))
		return;
	const QRect all(0, 0, (int)G.tw, (int)G.th);
	const QRect look = G.scan_full ? all : (G.scan & all);
	QRect b = look.isEmpty() ? QRect() : find_drawn(data, line, look);
	// something reaching the edge of a partial look may go on past it: look everywhere next time
	const int E = STEP;
	if (!G.scan_full && !b.isEmpty())
		G.force_full = (b.left() < look.left() + E && look.left() > 0) || (b.top() < look.top() + E && look.top() > 0) ||
			       (b.right() > look.right() - E && look.right() < all.right()) ||
			       (b.bottom() > look.bottom() - E && look.bottom() < all.bottom());
	if (!b.isEmpty())
		b = b.adjusted(-(STEP - 1), -(STEP - 1), STEP - 1, STEP - 1) & all; // (the rows and columns it skipped)
	G.content = b;
	if (b.isEmpty()) {
		gs_stagesurface_unmap(G.stage);
		if (G.prev_r.isEmpty() && G.prev_u == G.u)
			return; // (still nothing)
		G.prev_r = QRect();
		G.prev_u = G.u;
		G.prev.reset();
		post(Frame{G.u, QRect(), QImage()});
		return;
	}
	// a buffer nothing else holds (the window lets go of a frame once it has drawn a newer one)
	if (!G.buf) {
		for (auto &sp : G.spare)
			if (sp && sp.use_count() == 1) {
				G.buf.swap(sp);
				break;
			}
		if (!G.buf)
			G.buf = std::make_shared<std::vector<uint8_t>>();
	}
	std::vector<uint8_t> &buf = *G.buf;
	const size_t row = (size_t)b.width() * 4, need = row * b.height();
	if (buf.size() < need)
		buf.resize(need);
	for (int y = 0; y < b.height(); y++)
		memcpy(buf.data() + row * y, data + (size_t)line * (b.top() + y) + (size_t)b.left() * 4, row);
	gs_stagesurface_unmap(G.stage);
	if (b == G.prev_r && G.u == G.prev_u && G.prev && memcmp(buf.data(), G.prev->data(), need) == 0)
		return; // (nothing moved)
	// handed over as it is, not copied: the picture keeps the pixels alive, and nothing writes them
	if (G.prev) {
		G.spare.erase(std::remove_if(G.spare.begin(), G.spare.end(), [](auto &sp) { return !sp; }), G.spare.end());
		if (G.spare.size() < 4)
			G.spare.push_back(std::move(G.prev));
	}
	G.prev = std::move(G.buf);
	G.prev_r = b;
	G.prev_u = G.u;
	auto *keep = new std::shared_ptr<std::vector<uint8_t>>(G.prev);
	QImage img((*keep)->data(), b.width(), b.height(), (qsizetype)row, QImage::Format_ARGB32_Premultiplied,
		   [](void *k) { delete static_cast<std::shared_ptr<std::vector<uint8_t>> *>(k); }, keep);
	post(Frame{G.u, b, img});
}

void draw_item(const Item &it, size_t &crop_i)
{
	gs_matrix_push();
	gs_matrix_mul(&it.m);
	if (!it.cropped) {
		obs_source_video_render(it.src);
	} else {
		// as OBS draws a cropped item: the source into a picture of the cropped size, then that
		if (crop_i >= G.crops.size())
			G.crops.push_back(gs_texrender_create(GS_BGRA, GS_ZS_NONE));
		gs_texrender_t *tr = G.crops[crop_i++];
		if (tr) {
			gs_texrender_reset(tr);
			if (gs_texrender_begin(tr, it.cx, it.cy)) {
				vec4 clear;
				vec4_zero(&clear);
				gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
				gs_ortho(0.0f, (float)it.cx, 0.0f, (float)it.cy, -100.0f, 100.0f);
				gs_matrix_translate3f(-(float)it.crop.left, -(float)it.crop.top, 0.0f);
				obs_source_video_render(it.src);
				gs_texrender_end(tr);
			}
			if (gs_texture_t *tex = gs_texrender_get_texture(tr)) {
				gs_blend_state_push();
				gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA); // (the picture is premultiplied)
				gs_effect_t *e = obs_get_base_effect(OBS_EFFECT_DEFAULT);
				gs_effect_set_texture(gs_effect_get_param_by_name(e, "image"), tex);
				while (gs_effect_loop(e, "Draw"))
					gs_draw_sprite(tex, 0, it.cx, it.cy);
				gs_blend_state_pop();
			}
		}
	}
	gs_matrix_pop();
}

// Into the texrender begun: items [from, to), as OBS draws a scene's items but blended in the
// window's own (non-linear) space, since the window is composited that way (straight alpha onto
// clear: premultiplied, as Windows wants). `view`: the texture's px back to the canvas's.
void draw_items(const std::vector<Item> &items, size_t from, size_t to, const float view[4], size_t &crop_i)
{
	vec4 clear;
	vec4_zero(&clear);
	gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
	gs_ortho(view[0], view[1], view[2], view[3], -100.0f, 100.0f);
	const bool lin = gs_set_linear_srgb(false);
	gs_blend_state_push();
	gs_reset_blend_state();
	for (size_t i = from; i < to; i++)
		draw_item(items[i], crop_i);
	gs_blend_state_pop();
	gs_set_linear_srgb(lin);
}

void free_layers()
{
	for (auto &l : G.layers)
		gs_texrender_destroy(l.tr);
	G.layers.clear();
}

// OBS's graphics thread, inside its graphics context: once a frame for each video mix, so it reads
// back and draws at most once a frame.
void render_cb(void *, uint32_t, uint32_t)
{
	const uint64_t frame = obs_get_video_frame_time();
	if (G.pending && frame == G.staged_frame)
		return; // (staged this frame, by an earlier mix: reading it now would stall for the GPU)
	read_back(); // (an earlier frame's copy: the GPU has finished it by now)

	Params p;
	{
		std::lock_guard<std::mutex> g(g_pmu);
		p = g_params;
	}
	obs_video_info ovi;
	if (!p.mw || !p.mh || (!p.on[PETS] && !p.on[CHAT] && !p.on[ALERTS]) || !obs_get_video_info(&ovi) || !ovi.base_width ||
	    !ovi.base_height)
		return;
	// Which are due: each at its own rate. OBS's frames come a frame time apart give or take, so a
	// rate is met to within half a frame (60 at OBS's 60 is every frame, 30 every other one).
	const uint64_t now = os_gettime_ns();
	const uint64_t half = ovi.fps_num ? 500'000'000ULL * ovi.fps_den / ovi.fps_num : 8'000'000;
	auto due = [&](uint64_t last, int fps) { return now - last + half >= 1'000'000'000ULL / (uint64_t)std::max(1, fps); };
	bool is_due[KINDS], any_due = false;
	for (int k = 0; k < KINDS; k++) {
		is_due[k] = p.on[k] && due(G.last_ns[k], p.fps[k]);
		any_due = any_due || is_due[k];
	}
	if (!any_due)
		return;
	for (int k = 0; k < KINDS; k++)
		if (is_due[k])
			G.last_ns[k] = now;

	// what's on stream: the program (the transition's scene, while one runs: where it's going)
	std::vector<Item> items;
	int found[KINDS] = {};
	if (obs_source_t *out = obs_get_output_source(0)) {
		obs_source_t *scene_src = out;
		if (obs_source_get_type(out) == OBS_SOURCE_TYPE_TRANSITION) {
			scene_src = obs_transition_get_active_source(out);
			obs_source_release(out);
		}
		if (obs_scene_t *scene = obs_scene_from_source(scene_src)) {
			Walk wk;
			wk.want = p.on;
			matrix4_identity(&wk.parent);
			wk.out = &items;
			wk.found = found;
			obs_scene_enum_items(scene, walk_cb, &wk);
		}
		obs_source_release(scene_src);
	}
	for (int k = 0; k < KINDS; k++)
		g_found[k] = found[k];
	if (!G.logged) { // (so a log from someone it doesn't work for says how far it got)
		G.logged = true;
		st::info("on-screen pets, chat and alerts: drawing (canvas %ux%u, monitor %dx%d): %d pet, %d chat and %d alert "
			 "sources in the program scene, %d to draw",
			 ovi.base_width, ovi.base_height, p.mw, p.mh, found[PETS], found[CHAT], found[ALERTS], (int)items.size());
	}

	// the canvas fitted to the monitor, centred; the items' boxes there
	const double cw = ovi.base_width, ch = ovi.base_height;
	const double s = std::min(p.mw / cw, p.mh / ch), ox = (p.mw - cw * s) / 2, oy = (p.mh - ch * s) / 2;
	double bx0 = 1e18, by0 = 1e18, bx1 = -1e18, by1 = -1e18;
	for (auto &it : items) {
		const float cs[4][2] = {{0, 0}, {(float)it.cx, 0}, {0, (float)it.cy}, {(float)it.cx, (float)it.cy}};
		for (auto &c : cs) {
			vec3 v, o;
			vec3_set(&v, c[0], c[1], 0);
			vec3_transform(&o, &v, &it.m);
			bx0 = std::min(bx0, (double)o.x);
			bx1 = std::max(bx1, (double)o.x);
			by0 = std::min(by0, (double)o.y);
			by1 = std::max(by1, (double)o.y);
		}
	}
	QRect u;
	if (!items.empty()) {
		const int x0 = std::max(0, (int)std::floor(ox + bx0 * s)), y0 = std::max(0, (int)std::floor(oy + by0 * s));
		const int x1 = std::min(p.mw, (int)std::ceil(ox + bx1 * s)), y1 = std::min(p.mh, (int)std::ceil(oy + by1 * s));
		if (x1 > x0 && y1 > y0 && (x1 - x0) <= 16384 && (y1 - y0) <= 16384)
			u = QRect(x0, y0, x1 - x0, y1 - y0);
		// A window over the whole monitor is a fullscreen app to Windows: it keeps the taskbar down
		// (an auto-hidden one won't come up) and holds notifications back. So it never covers the top
		// 2 px (1 px or more in the window's logical px, at any scale up to 400%).
		if (u.top() < 2 && u.left() <= 0 && u.right() >= p.mw - 1 && u.bottom() >= p.mh - 1)
			u.setTop(2);
	}
	if (u.isEmpty()) {
		for (auto &it : items)
			obs_source_release(it.src);
		G.u = QRect();
		G.content = QRect();
		G.force_full = true;
		free_layers();
		if (!G.prev_u.isEmpty() || !G.sent_empty) {
			G.sent_empty = true;
			G.prev_u = G.prev_r = QRect();
			G.prev.reset();
			post(Frame{});
		}
		return;
	}
	G.sent_empty = false;

	const uint32_t tw = (uint32_t)u.width(), th = (uint32_t)u.height();
	if (!G.tr)
		G.tr = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
	bool redo = false; // everything drawn again, whatever's due (a new place or size, or new layers)
	if (!G.stage || G.tw != tw || G.th != th) {
		gs_stagesurface_destroy(G.stage);
		G.stage = gs_stagesurface_create(tw, th, GS_BGRA);
		G.tw = tw;
		G.th = th;
		G.force_full = true;
		redo = true;
	}
	if (u != G.u) {
		G.force_full = true;
		redo = true;
	}
	G.u = u;

	// Its layers: runs of one kind in the scene's order (so a pet over the chat stays over it). One
	// kind alone draws straight into the picture; both, each into its own layer at its own rate,
	// and the picture is put together from them.
	struct Run {
		int kind;
		size_t from, to;
	};
	std::vector<Run> runs;
	for (size_t i = 0; i < items.size(); i++)
		if (runs.empty() || runs.back().kind != items[i].kind)
			runs.push_back({items[i].kind, i, i + 1});
		else
			runs.back().to = i + 1;
	const bool layered = runs.size() > 1;
	if (!layered) {
		free_layers();
	} else {
		bool same = G.layers.size() == runs.size();
		for (size_t i = 0; same && i < runs.size(); i++)
			same = G.layers[i].kind == runs[i].kind;
		if (!same) {
			free_layers();
			for (auto &r : runs)
				G.layers.push_back({gs_texrender_create(GS_BGRA, GS_ZS_NONE), r.kind, false});
		}
		for (auto &l : G.layers)
			redo = redo || !l.drawn || !l.tr;
	}
	auto kind_due = [&](int kind) { return redo || is_due[kind]; };
	bool any = false;
	for (auto &r : runs)
		any = any || kind_due(r.kind);
	if (!any) { // (only the other kind is due, and it isn't in the scene)
		for (auto &it : items)
			obs_source_release(it.src);
		return;
	}

	// where to look in what it draws: everywhere now and then (always, when it's small anyway), else
	// near what was there last time. Nothing there last time: everywhere, but on a big texture only
	// every 4th frame, and in between it doesn't draw at all.
	++G.frames;
	const bool little = (uint64_t)tw * th <= 600'000;
	const bool full = G.force_full || little || G.frames % 8 == 0 || (G.content.isEmpty() && G.frames % 4 == 0);
	bool ok = G.tr && G.stage && (full || !G.content.isEmpty());
	const float view[4] = {(float)((u.left() - ox) / s), (float)((u.left() + u.width() - ox) / s), (float)((u.top() - oy) / s),
			       (float)((u.top() + u.height() - oy) / s)};
	size_t crop_i = 0;
	if (ok && layered) {
		for (size_t i = 0; i < runs.size(); i++) {
			Layer &l = G.layers[i];
			if (!l.tr || !kind_due(l.kind))
				continue;
			gs_texrender_reset(l.tr);
			l.drawn = gs_texrender_begin(l.tr, tw, th);
			if (!l.drawn)
				continue;
			draw_items(items, runs[i].from, runs[i].to, view, crop_i);
			gs_texrender_end(l.tr);
		}
	}
	if (ok) {
		gs_texrender_reset(G.tr);
		ok = gs_texrender_begin(G.tr, tw, th);
	}
	if (ok) {
		bool drew[KINDS] = {}; // (once a frame for each kind: a kind may have more than one run)
		for (auto &r : runs)
			if (kind_due(r.kind))
				drew[r.kind] = true;
		for (int k = 0; k < KINDS; k++)
			g_drawn[k] += drew[k];
		if (!layered) {
			draw_items(items, 0, items.size(), view, crop_i);
		} else {
			// the layers, in order, each over the ones before (they're premultiplied)
			vec4 clear;
			vec4_zero(&clear);
			gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
			gs_ortho(0.0f, (float)tw, 0.0f, (float)th, -100.0f, 100.0f);
			const bool lin = gs_set_linear_srgb(false);
			gs_blend_state_push();
			gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
			gs_effect_t *e = obs_get_base_effect(OBS_EFFECT_DEFAULT);
			gs_eparam_t *img = gs_effect_get_param_by_name(e, "image");
			for (auto &l : G.layers) {
				gs_texture_t *tex = l.drawn && l.tr ? gs_texrender_get_texture(l.tr) : nullptr;
				if (!tex)
					continue;
				gs_effect_set_texture(img, tex);
				while (gs_effect_loop(e, "Draw"))
					gs_draw_sprite(tex, 0, tw, th);
			}
			gs_blend_state_pop();
			gs_set_linear_srgb(lin);
		}
		gs_texrender_end(G.tr);

		G.scan_full = full;
		if (!full) {
			const int m = std::max(48, (int)th / 12);
			G.scan = G.content.adjusted(-m, -m, m, m) & QRect(0, 0, (int)tw, (int)th);
		}
		G.force_full = false;
		gs_stage_texture(G.stage, gs_texrender_get_texture(G.tr));
		G.pending = true;
		G.staged_frame = frame;
	}
	for (auto &it : items)
		obs_source_release(it.src);
}

void gfx_free()
{
	obs_enter_graphics();
	gs_texrender_destroy(G.tr);
	free_layers();
	for (auto *t : G.crops)
		gs_texrender_destroy(t);
	gs_stagesurface_destroy(G.stage);
	obs_leave_graphics();
	G = Gfx();
}

void gfx_start()
{
	if (g_cb_on)
		return;
	G = Gfx();
	g_cb_on = true;
	obs_add_main_render_callback(render_cb, nullptr);
}

void gfx_stop()
{
	if (!g_cb_on)
		return;
	obs_remove_main_render_callback(render_cb, nullptr); // (after this, it isn't inside render_cb)
	g_cb_on = false;
	gfx_free();
	for (auto &f : g_found)
		f = 0;
}

// ------------------------------------------------------------------ the window (UI thread)

// A screen's id: its name (the monitor's model, on Windows) and where it is, since two of one model
// share a name
std::string screen_id(QScreen *s)
{
	return s->name().toStdString() + "@" + std::to_string(s->geometry().x()) + "," + std::to_string(s->geometry().y());
}

// the one picked; moved since, the one of that name; unplugged, the main one
QScreen *picked_screen()
{
	if (!g_cfg.screen.empty()) {
		const std::string name = g_cfg.screen.substr(0, g_cfg.screen.rfind('@'));
		QScreen *by_name = nullptr;
		for (QScreen *s : QGuiApplication::screens()) {
			if (screen_id(s) == g_cfg.screen)
				return s;
			if (!by_name && s->name().toStdString() == name)
				by_name = s;
		}
		if (by_name) {
			g_cfg.screen = screen_id(by_name); // (where it is now)
			return by_name;
		}
	}
	return QGuiApplication::primaryScreen();
}

// The window over your screen: a plain Windows window, not a Qt one. Qt draws a see-through window
// with UpdateLayeredWindow, and Windows 10 won't leave such a window out of captures
// (SetWindowDisplayAffinity: error 8; Windows 11 will). So it's drawn the way both do: layered with
// one alpha for the whole window (SetLayeredWindowAttributes: clicks go through, with
// WS_EX_TRANSPARENT), and see-through per pixel by DWM (DwmExtendFrameIntoClientArea), the pixels
// premultiplied, put on with BitBlt. (OBS's own capture-setting pass skips it too: it's no Qt window.)
class Win {
public:
	Win()
	{
		static const wchar_t *cls = register_class();
		const std::wstring title = g_plugin == "obspet" ? L"OBSPETS: on your screen" : L"Sintools: on your screen";
		hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, cls,
				       title.c_str(), WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, module(), nullptr);
		if (!hwnd)
			return;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)this);
		SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
		MARGINS m = {-1, -1, -1, -1};
		DwmExtendFrameIntoClientArea(hwnd, &m);
		// Games put themselves on top too (a borderless one is often topmost, and comes up over every
		// other topmost window when it's clicked or alt-tabbed to). The window is only put on top when
		// it shows or moves, and pets never move it, so it's put back on top when another window comes
		// to the front, and every second anyway (a game can raise itself without that).
		SetTimer(hwnd, TOP_TIMER, 1000, nullptr);
		if (!fg_hook)
			fg_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, on_foreground, 0, 0,
						  WINEVENT_OUTOFCONTEXT); // (OBS's own windows count too: it can be always on top)
	}
	~Win()
	{
		if (fg_hook) {
			UnhookWinEvent(fg_hook);
			fg_hook = nullptr;
		}
		if (hwnd) {
			KillTimer(hwnd, TOP_TIMER);
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			DestroyWindow(hwnd);
		}
		free_dib();
	}
	Win(const Win &) = delete;
	Win &operator=(const Win &) = delete;

	bool isVisible() const { return hwnd && IsWindowVisible(hwnd); }
	void hide()
	{
		if (isVisible())
			ShowWindow(hwnd, SW_HIDE);
	}

	// the monitor it's on: its top-left in physical px (Qt keeps a screen's native top-left)
	void place(QScreen *s)
	{
		origin = s->geometry().topLeft();
		u = QRect(); // (moved there with the next frame)
	}

	void take(Frame f)
	{
		if (!hwnd)
			return;
		if (f.u.isEmpty()) {
			hide();
			u = QRect();
			shown = QRect();
			return;
		}
		const bool visible = isVisible();
		if (!visible) {
			// (after a refusal, Windows is asked again every 2 s, not every frame: no log spam)
			const uint64_t now = os_gettime_ns();
			if (g_capture == "failed" && now - failed_ns < 2'000'000'000ULL)
				return;
			// left out of captures before anything of it is ever shown
			if (!exclude()) {
				fail();
				return;
			}
		}
		QRect dirty = shown | f.r;
		if (f.u != u || !dib) {
			u = f.u;
			if (!make_dib(u.size()))
				return;
			SetWindowPos(hwnd, HWND_TOPMOST, origin.x() + u.x(), origin.y() + u.y(), u.width(), u.height(),
				     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
			dirty = QRect(QPoint(0, 0), u.size());
		} else {
			clear(shown);
		}
		put(f.img, f.r);
		shown = f.r;
		if (!visible) {
			ShowWindow(hwnd, SW_SHOWNOACTIVATE);
			SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
			if (!exclude()) { // (still left out, now that it's up)
				hide();
				fail();
				return;
			}
			if (!logged_up) {
				logged_up = true;
				st::info("on-screen pets and chat: the window is up, left out of captures");
			}
			g_capture = "on";
			dirty = QRect(QPoint(0, 0), u.size());
		}
		const QRect d = dirty & QRect(QPoint(0, 0), u.size());
		if (!d.isEmpty()) {
			RECT rc = {d.left(), d.top(), d.right() + 1, d.bottom() + 1};
			InvalidateRect(hwnd, &rc, FALSE);
		}
	}

	// back on top of every other topmost window (a game's), and still left out of captures
	void keep_on_top()
	{
		if (!isVisible())
			return;
		SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
			     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOSENDCHANGING);
		if (!exclude()) {
			hide();
			fail();
		}
	}

private:
	static const UINT_PTR TOP_TIMER = 1;
	static inline HWINEVENTHOOK fg_hook = nullptr;

	// (on the UI thread: out-of-context hooks come through its message loop)
	static void CALLBACK on_foreground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
	{
		if (g_win)
			g_win->keep_on_top();
	}

	static HINSTANCE module()
	{
		HMODULE m = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				   (LPCWSTR)(void *)&Win::module, &m);
		return m;
	}
	static const wchar_t *register_class()
	{
		// (each plugin has its own copy of this code: its own class, in its own module)
		static const std::wstring name = L"SintoolsMirror_" + std::wstring(g_plugin.begin(), g_plugin.end());
		WNDCLASSEXW wc = {sizeof(wc)};
		wc.lpfnWndProc = proc;
		wc.hInstance = module();
		wc.lpszClassName = name.c_str();
		RegisterClassExW(&wc);
		return name.c_str();
	}
	static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
	{
		auto *self = reinterpret_cast<Win *>(GetWindowLongPtrW(h, GWLP_USERDATA));
		switch (m) {
		case WM_PAINT: {
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(h, &ps);
			if (self && self->dib) {
				HDC mdc = CreateCompatibleDC(dc);
				HGDIOBJ old = SelectObject(mdc, self->dib);
				const RECT &r = ps.rcPaint;
				BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, mdc, r.left, r.top, SRCCOPY);
				SelectObject(mdc, old);
				DeleteDC(mdc);
			}
			EndPaint(h, &ps);
			return 0;
		}
		case WM_ERASEBKGND:
			return 1;
		case WM_TIMER:
			if (self && w == TOP_TIMER) {
				self->keep_on_top();
				return 0;
			}
			return DefWindowProcW(h, m, w, l);
		// never the active window, never the keyboard's; clicks go through (WS_EX_TRANSPARENT)
		case WM_MOUSEACTIVATE:
			return MA_NOACTIVATE;
		case WM_NCHITTEST:
			return HTTRANSPARENT;
		// On and off are the settings page's and the hotkey's: a WM_CLOSE from elsewhere would hide it
		// while the plugin still thinks it's on. (And it stays where it's put on a DPI change.)
		case WM_CLOSE:
		case WM_DPICHANGED:
			return 0;
		default:
			return DefWindowProcW(h, m, w, l);
		}
	}

	bool exclude()
	{
		DWORD cur = 0;
		if (GetWindowDisplayAffinity(hwnd, &cur) && cur == WDA_EXCLUDEFROMCAPTURE)
			return true;
		if (SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE))
			return true;
		last_err = GetLastError();
		return false;
	}

	void fail()
	{
		if (g_capture != "failed") {
			if (old_windows())
				st::warn("on-screen pets and chat: Windows wouldn't leave the window out of captures (error %lu; it "
					 "needs Windows 10 version 2004 or newer), so it stays hidden",
					 last_err);
			else
				st::warn("on-screen pets and chat: Windows wouldn't leave the window out of captures (error %lu), "
					 "so it stays hidden",
					 last_err);
		}
		g_capture = "failed";
		g_capture_err = last_err;
		failed_ns = os_gettime_ns();
		u = QRect();
	}

	// the pixels: a top-down 32-bit DIB as big as the window, premultiplied BGRA (as QImage's
	// Format_ARGB32_Premultiplied is laid out), see-through where nothing is
	bool make_dib(QSize sz)
	{
		free_dib();
		BITMAPINFO bi = {};
		bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bi.bmiHeader.biWidth = sz.width();
		bi.bmiHeader.biHeight = -sz.height();
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		bi.bmiHeader.biCompression = BI_RGB;
		dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void **)&bits, nullptr, 0);
		if (!dib) {
			bits = nullptr;
			return false;
		}
		dsz = sz;
		GdiFlush();
		memset(bits, 0, (size_t)sz.width() * sz.height() * 4);
		return true;
	}
	void free_dib()
	{
		if (dib)
			DeleteObject(dib);
		dib = nullptr;
		bits = nullptr;
		dsz = QSize();
	}
	void clear(const QRect &r0)
	{
		const QRect r = r0 & QRect(QPoint(0, 0), dsz);
		if (r.isEmpty() || !bits)
			return;
		GdiFlush();
		for (int y = r.top(); y <= r.bottom(); y++)
			memset(bits + (size_t)y * dsz.width() + r.left(), 0, (size_t)r.width() * 4);
	}
	void put(const QImage &img0, const QRect &r)
	{
		if (img0.isNull() || r.isEmpty() || !bits)
			return;
		const QImage img = img0.format() == QImage::Format_ARGB32_Premultiplied
					   ? img0
					   : img0.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		const QRect t = r & QRect(QPoint(0, 0), dsz);
		if (t.isEmpty())
			return;
		GdiFlush();
		const int w = std::min(t.width(), img.width() - (t.left() - r.left()));
		for (int y = t.top(); y <= t.bottom(); y++) {
			const int sy = y - r.top();
			if (sy >= img.height())
				break;
			memcpy(bits + (size_t)y * dsz.width() + t.left(),
			       reinterpret_cast<const uint32_t *>(img.constScanLine(sy)) + (t.left() - r.left()), (size_t)w * 4);
		}
	}

	HWND hwnd = nullptr;
	HBITMAP dib = nullptr;
	uint32_t *bits = nullptr;
	QSize dsz;
	uint64_t failed_ns = 0; // when Windows last wouldn't leave it out
	DWORD last_err = 0;     // why (SetWindowDisplayAffinity's error)
	bool logged_up = false; // the log said it's up (once a window)
	QPoint origin;          // the monitor's top-left (physical px)
	QRect u;                // its place on the monitor (physical px)
	QRect shown;            // the part of it the picture covers (physical px, in the window)
};

// Testing only: SINTOOLS_MIRROR_DUMP=<folder> saves what the window shows, as the window builds it
// up frame by frame (mirror.png, and where it is in mirror.txt), at most once a second. The window
// itself is left out of screenshots, so this is how a test can see it.
void dump(const Frame &f)
{
	static const QString dir = qEnvironmentVariable("SINTOOLS_MIRROR_DUMP");
	static QImage comp;
	static QRect shown;
	static uint64_t last = 0;
	static int taken = 0;
	if (dir.isEmpty())
		return;
	++taken;
	if (f.u.isEmpty()) {
		comp = QImage();
	} else {
		if (comp.size() != f.u.size()) {
			comp = QImage(f.u.size(), QImage::Format_ARGB32_Premultiplied);
			comp.fill(Qt::transparent);
		}
		QPainter p(&comp);
		p.setCompositionMode(QPainter::CompositionMode_Source);
		p.fillRect(shown, Qt::transparent);
		if (!f.img.isNull())
			p.drawImage(f.r.topLeft(), f.img);
	}
	shown = f.r;
	const uint64_t now = os_gettime_ns();
	if (now - last < 1'000'000'000ULL)
		return;
	const double secs = last ? (now - last) / 1e9 : 1.0;
	last = now;
	// per second since the last write: pets and chat drawn, frames the window took
	const QString rates = QString("pets_fps %1 chat_fps %2 alerts_fps %3 window_fps %4\n")
				      .arg(g_drawn[PETS].exchange(0) / secs, 0, 'f', 1)
				      .arg(g_drawn[CHAT].exchange(0) / secs, 0, 'f', 1)
				      .arg(g_drawn[ALERTS].exchange(0) / secs, 0, 'f', 1)
				      .arg(taken / secs, 0, 'f', 1);
	taken = 0;
	if (!comp.isNull())
		comp.save(dir + "/mirror.png");
	QFile t(dir + "/mirror.txt");
	if (t.open(QIODevice::WriteOnly | QIODevice::Truncate))
		t.write(QString("u %1 %2 %3 %4 r %5 %6 %7 %8 capture %9\n")
				.arg(f.u.x()).arg(f.u.y()).arg(f.u.width()).arg(f.u.height())
				.arg(f.r.x()).arg(f.r.y()).arg(f.r.width()).arg(f.r.height())
				.arg(QString::fromStdString(g_capture))
				.toUtf8() +
			rates.toUtf8());
}

void take_frame_ui(void *)
{
	g_posted = false;
	Frame f;
	{
		std::lock_guard<std::mutex> g(g_fmu);
		f = std::move(g_front);
		g_front = Frame();
	}
	if (!g_win || !g_cb_on)
		return;
	dump(f);
	g_win->take(std::move(f));
}

QRect g_geo;      // the monitor the window is on (logical px), and its scale
double g_dpr = 0;

bool active()
{
	return g_runs && g_loaded && !g_closing && g_cfg.on && (g_cfg.pets || g_cfg.chat || g_cfg.alerts);
}

// what it should be doing now: on or off, which ones, where
void apply()
{
	if (!active()) {
		gfx_stop();
		{
			std::lock_guard<std::mutex> g(g_pmu);
			g_params = Params();
		}
		delete g_win;
		g_win = nullptr;
		g_capture = "off";
		return;
	}
	QScreen *sc = picked_screen();
	if (!sc)
		return;
	const QRect geo = sc->geometry();
	const double dpr = sc->devicePixelRatio();
	const int mw = (int)std::lround(geo.width() * dpr), mh = (int)std::lround(geo.height() * dpr);
	// a new monitor, or the monitor changed: from the start there (only which ones it draws changed:
	// the next frame has it)
	const bool moved = !g_win || !g_cb_on || geo != g_geo || dpr != g_dpr;
	if (!g_win)
		g_win = new Win();
	if (moved) {
		gfx_stop();
		g_win->hide();
		g_win->place(sc);
		g_geo = geo;
		g_dpr = dpr;
	}
	{
		std::lock_guard<std::mutex> g(g_pmu);
		g_params.on[PETS] = g_cfg.pets;
		g_params.on[CHAT] = g_cfg.chat;
		g_params.on[ALERTS] = g_cfg.alerts;
		g_params.mw = mw;
		g_params.mh = mh;
		g_params.fps[PETS] = g_cfg.pets_fps;
		g_params.fps[CHAT] = g_cfg.chat_fps;
		g_params.fps[ALERTS] = g_cfg.alerts_fps;
	}
	gfx_start();
	if (g_capture == "off")
		g_capture = "on";
}

// ------------------------------------------------------------------ saving (UI thread)

std::string file_path()
{
	return st::shared_config_path("sintools-chat", FILE_NAME);
}

void load_cfg()
{
	std::string path = file_path();
	st::Data d(path.empty() ? nullptr : obs_data_create_from_json_file_safe(path.c_str(), "bak"));
	if (!d)
		return;
	obs_data_set_default_bool(d.get(), "on", true);
	g_cfg.on = obs_data_get_bool(d.get(), "on");
	g_cfg.pets = obs_data_get_bool(d.get(), "pets");
	g_cfg.chat = obs_data_get_bool(d.get(), "chat");
	g_cfg.alerts = obs_data_get_bool(d.get(), "alerts");
	g_cfg.screen = st::str(d.get(), "screen");
	obs_data_set_default_int(d.get(), "pets_fps", PETS_FPS);
	obs_data_set_default_int(d.get(), "chat_fps", CHAT_FPS);
	obs_data_set_default_int(d.get(), "alerts_fps", ALERTS_FPS);
	g_cfg.pets_fps = fps_or(obs_data_get_int(d.get(), "pets_fps"), PETS_FPS);
	g_cfg.chat_fps = fps_or(obs_data_get_int(d.get(), "chat_fps"), CHAT_FPS);
	g_cfg.alerts_fps = fps_or(obs_data_get_int(d.get(), "alerts_fps"), ALERTS_FPS);
	obs_data_array_release(g_hk_data);
	g_hk_data = obs_data_get_array(d.get(), "hotkey");
}

void save_cfg()
{
	std::string path = file_path();
	if (path.empty())
		return;
	st::Data d(obs_data_create());
	obs_data_set_bool(d.get(), "on", g_cfg.on);
	obs_data_set_bool(d.get(), "pets", g_cfg.pets);
	obs_data_set_bool(d.get(), "chat", g_cfg.chat);
	obs_data_set_bool(d.get(), "alerts", g_cfg.alerts);
	obs_data_set_string(d.get(), "screen", g_cfg.screen.c_str());
	obs_data_set_int(d.get(), "pets_fps", g_cfg.pets_fps);
	obs_data_set_int(d.get(), "chat_fps", g_cfg.chat_fps);
	obs_data_set_int(d.get(), "alerts_fps", g_cfg.alerts_fps);
	if (g_hk != OBS_INVALID_HOTKEY_ID) {
		obs_data_array_t *a = obs_hotkey_save(g_hk);
		obs_data_set_array(d.get(), "hotkey", a);
		obs_data_array_release(a);
	} else if (g_hk_data) {
		obs_data_set_array(d.get(), "hotkey", g_hk_data);
	}
	obs_data_save_json_safe(d.get(), path.c_str(), "tmp", "bak");
}

// ------------------------------------------------------------------ the settings pages (UI thread)

std::string state_ui()
{
	std::string screens = "[";
	const QList<QScreen *> all = QGuiApplication::screens();
	QScreen *main = QGuiApplication::primaryScreen();
	for (int i = 0; i < all.size(); i++) {
		QScreen *s = all[i];
		const double dpr = s->devicePixelRatio();
		std::string label = "Screen " + std::to_string(i + 1) + " · " +
				    std::to_string((int)std::lround(s->geometry().width() * dpr)) + "×" +
				    std::to_string((int)std::lround(s->geometry().height() * dpr)) + (s == main ? " · main" : "");
		if (i)
			screens += ",";
		screens += "{\"id\":" + st::jstr(screen_id(s)) + ",\"label\":" + st::jstr(label) + "}";
	}
	screens += "]";
	std::string status = !active() ? "off" : g_capture == "failed" ? "failed" : "on";
	if (status == "on" && g_win && !g_win->isVisible())
		status = "empty"; // (on, but the live scene has none of them, or they draw nothing)
	auto b = [](bool v) { return std::string(v ? "true" : "false"); };
	std::string choices = "[";
	for (int c : FPS_CHOICES)
		choices += (choices.size() > 1 ? "," : "") + std::to_string(c);
	choices += "]";
	obs_video_info ovi;
	const int obs_fps = obs_get_video_info(&ovi) && ovi.fps_den ? (int)std::lround((double)ovi.fps_num / ovi.fps_den) : 0;
	return "{\"runs\":" + st::jstr(g_plugin) + ",\"on\":" + b(g_cfg.on) + ",\"pets\":" + b(g_cfg.pets) +
	       ",\"chat\":" + b(g_cfg.chat) + ",\"alerts\":" + b(g_cfg.alerts) + ",\"petsFps\":" + std::to_string(g_cfg.pets_fps) +
	       ",\"chatFps\":" + std::to_string(g_cfg.chat_fps) + ",\"alertsFps\":" + std::to_string(g_cfg.alerts_fps) +
	       ",\"hasAlerts\":" + b(obs_get_source_output_flags(ALERT_IDS[0]) != 0) + ",\"fpsChoices\":" + choices +
	       ",\"obsFps\":" + std::to_string(obs_fps) + ",\"screen\":" + st::jstr(g_cfg.screen) + ",\"screens\":" + screens +
	       ",\"status\":" + st::jstr(status) + ",\"error\":" + std::to_string(g_capture_err) +
	       ",\"oldWindows\":" + b(old_windows()) + ",\"found\":{\"pets\":" + std::to_string(g_found[PETS].load()) +
	       ",\"chat\":" + std::to_string(g_found[CHAT].load()) + ",\"alerts\":" + std::to_string(g_found[ALERTS].load()) + "}}";
}

std::string patch_ui(const std::string &json)
{
	st::Data d = st::data_json(json);
	if (d) {
		if (obs_data_has_user_value(d.get(), "on"))
			g_cfg.on = obs_data_get_bool(d.get(), "on");
		if (obs_data_has_user_value(d.get(), "pets"))
			g_cfg.pets = obs_data_get_bool(d.get(), "pets");
		if (obs_data_has_user_value(d.get(), "chat"))
			g_cfg.chat = obs_data_get_bool(d.get(), "chat");
		if (obs_data_has_user_value(d.get(), "alerts"))
			g_cfg.alerts = obs_data_get_bool(d.get(), "alerts");
		if (obs_data_has_user_value(d.get(), "screen"))
			g_cfg.screen = st::str(d.get(), "screen");
		if (obs_data_has_user_value(d.get(), "petsFps"))
			g_cfg.pets_fps = fps_or(obs_data_get_int(d.get(), "petsFps"), g_cfg.pets_fps);
		if (obs_data_has_user_value(d.get(), "chatFps"))
			g_cfg.chat_fps = fps_or(obs_data_get_int(d.get(), "chatFps"), g_cfg.chat_fps);
		if (obs_data_has_user_value(d.get(), "alertsFps"))
			g_cfg.alerts_fps = fps_or(obs_data_get_int(d.get(), "alertsFps"), g_cfg.alerts_fps);
		// turning one of them on means you want to see it
		if (obs_data_get_bool(d.get(), "pets") || obs_data_get_bool(d.get(), "chat") || obs_data_get_bool(d.get(), "alerts"))
			if (!obs_data_has_user_value(d.get(), "on"))
				g_cfg.on = true;
		save_cfg();
		apply();
	}
	return state_ui();
}

// fn on the UI thread, waited for (3 s at most); right here if this is the UI thread
template<typename F> std::optional<std::string> on_ui_wait(F fn)
{
	if (obs_in_task_thread(OBS_TASK_UI))
		return fn();
	auto pr = std::make_shared<std::promise<std::string>>();
	auto fut = pr->get_future();
	auto *heap = new std::function<void()>([pr, fn] { pr->set_value(fn()); });
	obs_queue_task(
		OBS_TASK_UI,
		[](void *p) {
			std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()> *>(p));
			(*f)();
		},
		heap, false);
	try {
		if (fut.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
			return std::nullopt;
		return fut.get();
	} catch (...) {
		return std::nullopt;
	}
}

const char *BUSY = "{\"runs\":\"\",\"status\":\"busy\"}";

std::string own_state()
{
	if (!g_alive)
		return BUSY;
	auto r = on_ui_wait([] { return state_ui(); });
	return r ? *r : BUSY;
}

std::string own_patch(const std::string &json)
{
	if (!g_alive)
		return BUSY;
	auto r = on_ui_wait([json] { return patch_ui(json); });
	return r ? *r : BUSY;
}

// through the other plugin's procs
std::optional<std::string> call_other(const char *name, const std::string *in)
{
	proc_handler_t *ph = obs_get_proc_handler();
	if (!ph)
		return std::nullopt;
	calldata_t cd;
	calldata_init(&cd);
	if (in)
		calldata_set_string(&cd, "json", in->c_str());
	std::optional<std::string> out;
	if (proc_handler_call(ph, name, &cd)) {
		const char *s = nullptr;
		if (calldata_get_string(&cd, strcmp(name, "sintools_mirror_owner") == 0 ? "plugin" : "state", &s) && s)
			out = s;
	}
	calldata_free(&cd);
	return out;
}

void on_hotkey(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	obs_queue_task(
		OBS_TASK_UI,
		[](void *) {
			if (!g_alive || g_closing)
				return;
			g_cfg.on = !g_cfg.on;
			save_cfg();
			apply();
		},
		nullptr, false);
}

// this plugin runs it from now on: its procs, its hotkey, its settings
void take_over()
{
	g_runs = true;
	proc_handler_t *ph = obs_get_proc_handler();
	proc_handler_add(
		ph, PROC_OWNER,
		[](void *, calldata_t *cd) { calldata_set_string(cd, "plugin", g_alive ? g_plugin.c_str() : ""); },
		nullptr);
	proc_handler_add(
		ph, PROC_STATE, [](void *, calldata_t *cd) { calldata_set_string(cd, "state", own_state().c_str()); }, nullptr);
	proc_handler_add(
		ph, PROC_PATCH,
		[](void *, calldata_t *cd) {
			const char *in = nullptr;
			calldata_get_string(cd, "json", &in);
			calldata_set_string(cd, "state", own_patch(in ? in : "").c_str());
		},
		nullptr);
	load_cfg();
	g_hk = obs_hotkey_register_frontend("sintools.mirror.toggle",
					    g_plugin == "obspet" ? "OBSPETS: show or hide your pets and chat on your screen"
								 : "Sintools: show or hide your pets, chat and alerts on your screen",
					    on_hotkey, nullptr);
	if (g_hk_data)
		obs_hotkey_load(g_hk, g_hk_data);
	QObject::connect(qApp, &QGuiApplication::screenAdded, qApp, [] { if (g_alive) apply(); });
	QObject::connect(qApp, &QGuiApplication::screenRemoved, qApp, [] { if (g_alive) apply(); });
	QObject::connect(qApp, &QGuiApplication::primaryScreenChanged, qApp, [] { if (g_alive) apply(); });
	st::info("on-screen pets and chat: %s runs them", g_plugin.c_str());
}

} // namespace

// ------------------------------------------------------------------ the plugin's side

void load(const char *plugin)
{
	g_plugin = plugin ? plugin : "";
	g_alive = true;
	if (g_plugin == "sintools")
		take_over();
}

void post_load()
{
	if (g_runs)
		return;
	auto who = call_other("sintools_mirror_owner", nullptr);
	if (who && !who->empty()) {
		st::info("on-screen pets and chat: %s runs them", who->c_str());
		return;
	}
	take_over();
}

void loaded()
{
	g_loaded = true;
	if (g_runs)
		apply();
}

void exit()
{
	if (!g_runs || g_closing)
		return;
	save_cfg();
	g_closing = true;
	apply();
}

void unload()
{
	if (g_runs && !g_closing) {
		g_closing = true;
		gfx_stop();
		delete g_win;
		g_win = nullptr;
	}
	g_alive = false;
	if (g_hk != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(g_hk);
		g_hk = OBS_INVALID_HOTKEY_ID;
	}
	obs_data_array_release(g_hk_data);
	g_hk_data = nullptr;
}

bool runs_here()
{
	return g_runs;
}

std::string state_json()
{
	if (g_runs)
		return own_state();
	auto r = call_other("sintools_mirror_state", nullptr);
	return r ? *r : BUSY;
}

std::string patch(const std::string &json)
{
	if (g_runs)
		return own_patch(json);
	auto r = call_other("sintools_mirror_patch", &json);
	return r ? *r : BUSY;
}

} // namespace ov::mirror
