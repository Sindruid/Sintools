// Share window (see share.hpp; the helper's side is helper/main.cpp, what they share proto.hpp).
#include "share.hpp"
#include "proto.hpp"

#include "feed.hpp"
#include "util.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <graphics/graphics.h>
#include <graphics/vec4.h>
#include <media-io/audio-io.h>
#include <util/config-file.h>
#include <util/dstr.h>
#include <util/platform.h>

#include <QAction>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSignalBlocker>
#include <QStringList>
#include <QTimer>

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <vector>

namespace share {
namespace {

const char *FILE_NAME = "share-window.json";
const char *HELPER = "sintools-share.exe";
const int FPS_CHOICES[] = {60, 30, 20, 15};
const int MAX_TRACKS = 6;

// ------------------------------------------------------------------ settings (UI thread)

struct Cfg {
	bool on = false;
	std::string title = "Sintools Share";
	std::string show = "program"; // program | preview | source
	std::string source;           // its name ("source")
	int fps = 30;
	bool topmost = false, borderless = false, hide_cursor = false, keep_shape = true;
	bool audio = true;
	std::vector<int> mix; // tracks: +n adds track n, -n takes it away; empty: not set up yet
	int volume = 100;     // %
	std::string device;   // endpoint id; "" = Auto (a device nobody listens to)
	bool sync = true;     // the picture waits for the sound
	int extra_delay = 0;  // ms, added to the picture's delay (may be negative with sync)
	int x = 0, y = 0, w = 0, h = 0; // its picture area on screen (w 0: centred)
};
Cfg g_cfg;
bool g_loaded = false;
obs_hotkey_id g_hk = OBS_INVALID_HOTKEY_ID;
obs_data_array_t *g_hk_data = nullptr;
QPointer<QAction> g_menu_action;
std::string g_notice; // for the settings page, once
std::string g_error;  // why it isn't on (stays until it's turned on again)
bool g_dirty = false;
uint64_t g_saved_at = 0;

// ------------------------------------------------------------------ the session (UI thread)

struct Session {
	HANDLE map = nullptr, frame_ev = nullptr, proc = nullptr;
	Shared *sh = nullptr;
	uint32_t menu_seen = 0;
	uint32_t size_seq = 0, raise_seq = 0;
	int size_w = 0, size_h = 0;
	double up_at = 0; // when it started (s)
};
Session S;
QTimer *g_timer = nullptr;

// ------------------------------------------------------------------ what it shows (UI → graphics)

std::mutex g_vmu;
obs_source_t *g_view = nullptr; // (g_vmu) a scene or source to draw; null: Program
bool g_view_showing = false;    // (UI) g_view was made to show (obs_source_inc_showing)

// ------------------------------------------------------------------ the graphics side

struct Gfx {
	gs_texrender_t *tr = nullptr;
	gs_texture_t *shared = nullptr;
	uint32_t sw = 0, sh = 0;
	std::vector<gs_texture_t *> ring; // the picture's delay: the newest frames
	uint32_t rw = 0, rh = 0;
	size_t pos = 0, filled = 0;
	uint64_t last_ns = 0, last_frame = 0;
};
Gfx G;
Shared *g_gsh = nullptr; // the session's block while the callbacks run (set only while they're off)
bool g_cb_on = false;
std::atomic<int> g_fps{30};
std::atomic<int> g_delay_frames{0};
std::atomic<uint32_t> g_content_w{0}, g_content_h{0}; // what it draws, its own size (for the shape)

void ring_free()
{
	for (gs_texture_t *t : G.ring)
		gs_texture_destroy(t);
	G.ring.clear();
	G.pos = G.filled = 0;
}

// The picture, fitted into w × h, into G.tr. -> false if there's nothing to draw.
bool draw(uint32_t w, uint32_t h)
{
	std::lock_guard<std::mutex> lk(g_vmu);
	uint32_t cw = 0, ch = 0;
	obs_video_info ovi;
	if (g_view) {
		cw = obs_source_get_width(g_view);
		ch = obs_source_get_height(g_view);
	} else if (obs_get_video_info(&ovi)) {
		cw = ovi.base_width;
		ch = ovi.base_height;
	}
	g_content_w = cw;
	g_content_h = ch;
	if (!G.tr)
		G.tr = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
	if (!G.tr)
		return false;
	gs_texrender_reset(G.tr);
	if (!gs_texrender_begin(G.tr, w, h))
		return false;
	vec4 black;
	vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
	gs_clear(GS_CLEAR_COLOR, &black, 0.0f, 0);
	if (cw && ch) {
		const float sc = std::min((float)w / cw, (float)h / ch); // fitted, centred
		const int fw = std::max(1, (int)std::lround(cw * sc)), fh = std::max(1, (int)std::lround(ch * sc));
		gs_set_viewport(((int)w - fw) / 2, ((int)h - fh) / 2, fw, fh);
		gs_ortho(0.0f, (float)cw, 0.0f, (float)ch, -100.0f, 100.0f);
		if (g_view) {
			gs_blend_state_push();
			gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
			obs_source_video_render(g_view);
			gs_blend_state_pop();
		} else {
			obs_render_main_texture_src_color_only();
		}
	}
	gs_texrender_end(G.tr);
	return true;
}

// OBS's graphics thread, after it has drawn its canvas (once for each video mix: the frame time
// keeps it to once a frame)
void rendered_cb(void *)
{
	Shared *sh = g_gsh;
	if (!sh || sh->state.load() != HS_UP)
		return;
	const uint64_t frame = obs_get_video_frame_time();
	if (frame == G.last_frame)
		return;
	obs_video_info ovi;
	const uint64_t half = obs_get_video_info(&ovi) && ovi.fps_num ? 500'000'000ULL * ovi.fps_den / ovi.fps_num : 8'000'000;
	const uint64_t now = os_gettime_ns();
	if (now - G.last_ns + half < 1'000'000'000ULL / (uint64_t)std::max(1, g_fps.load()))
		return;
	const uint32_t w = std::min<uint32_t>(sh->client_w.load(), MAX_SIDE), h = std::min<uint32_t>(sh->client_h.load(), MAX_SIDE);
	if (w < 16 || h < 16)
		return; // (minimized)
	G.last_frame = frame;
	G.last_ns = now;
	if (!draw(w, h))
		return;
	gs_texture_t *out = gs_texrender_get_texture(G.tr);

	// the picture's delay: a ring of the newest frames, the oldest one goes out
	const size_t d = (size_t)std::max(0, g_delay_frames.load());
	if (d) {
		const size_t n = d + 1;
		if (G.ring.size() != n || G.rw != w || G.rh != h) {
			ring_free();
			for (size_t i = 0; i < n; i++) {
				gs_texture_t *t = gs_texture_create(w, h, GS_BGRA, 1, nullptr, GS_RENDER_TARGET);
				if (!t)
					break;
				G.ring.push_back(t);
			}
			G.rw = w;
			G.rh = h;
			if (G.ring.size() != n)
				ring_free(); // (out of video memory: no delay)
		}
		if (!G.ring.empty()) {
			gs_copy_texture(G.ring[G.pos], out);
			G.filled = std::min(G.filled + 1, n);
			out = G.ring[(G.pos + n - (G.filled - 1)) % n];
			G.pos = (G.pos + 1) % n;
		}
	} else if (!G.ring.empty()) {
		ring_free();
	}

	// into the texture the helper shows
	if (!G.shared || G.sw != w || G.sh != h) {
		gs_texture_destroy(G.shared);
		G.shared = gs_texture_create(w, h, GS_BGRA, 1, nullptr, GS_SHARED_KM_TEX); // (made holding key 0)
		G.sw = w;
		G.sh = h;
		const uint32_t handle = G.shared ? gs_texture_get_shared_handle(G.shared) : GS_INVALID_HANDLE;
		if (handle == GS_INVALID_HANDLE) {
			gs_texture_destroy(G.shared);
			G.shared = nullptr;
			return;
		}
		sh->tex_handle = handle;
		sh->tex_w = w;
		sh->tex_h = h;
		sh->tex_seq.fetch_add(1, std::memory_order_release);
	} else if (gs_texture_acquire_sync(G.shared, 0, 0) != 0) {
		return; // (the helper hasn't taken the last one yet)
	}
	gs_copy_texture(G.shared, out);
	gs_texture_release_sync(G.shared, 1);
	if (S.frame_ev)
		SetEvent(S.frame_ev);
}

void gfx_start()
{
	if (g_cb_on)
		return;
	g_gsh = S.sh;
	obs_add_main_rendered_callback(rendered_cb, nullptr);
	g_cb_on = true;
}

void gfx_stop()
{
	if (!g_cb_on)
		return;
	obs_remove_main_rendered_callback(rendered_cb, nullptr); // (waits for a frame being drawn)
	g_cb_on = false;
	g_gsh = nullptr;
	obs_enter_graphics();
	gs_texrender_destroy(G.tr);
	gs_texture_destroy(G.shared);
	ring_free();
	obs_leave_graphics();
	G = Gfx{};
}

// ------------------------------------------------------------------ the sound (OBS's audio thread)

// OBS hands each track's mix over one after another for the same moment (its audio thread), so
// the tracks are added up per timestamp and written once all of them have come.
struct Mixer {
	std::mutex mu;
	int sign[MAX_AUDIO_MIXES] = {};
	int count = 0;
	uint64_t ts = 0;
	int got = 0;
	uint32_t frames = 0;
	std::vector<float> acc;
};
Mixer M;
Shared *g_ash = nullptr; // the session's block while connected
std::atomic<int64_t> g_lag_ns{0}; // how far OBS's sound runs behind its picture

void flush_mix()
{
	Shared *sh = g_ash;
	if (!sh || !M.got)
		return;
	uint64_t w = sh->audio_write.load(std::memory_order_relaxed);
	for (uint32_t i = 0; i < M.frames; i++) {
		float *d = &sh->ring[((w + i) % RING_FRAMES) * 2];
		d[0] = std::clamp(M.acc[i * 2], -1.0f, 1.0f);
		d[1] = std::clamp(M.acc[i * 2 + 1], -1.0f, 1.0f);
	}
	sh->audio_write.store(w + M.frames, std::memory_order_release);
	M.got = 0;
}

void audio_cb(void *, size_t mix, audio_data *data)
{
	std::lock_guard<std::mutex> lk(M.mu);
	if (mix >= MAX_AUDIO_MIXES || !M.sign[mix] || !data->frames)
		return;
	if (data->timestamp != M.ts || M.got == 0) {
		flush_mix(); // (an earlier moment still waiting for a track: out as it is)
		M.ts = data->timestamp;
		M.frames = data->frames;
		M.acc.assign((size_t)M.frames * 2, 0.0f);
		g_lag_ns = (int64_t)(os_gettime_ns() - data->timestamp);
	}
	const float s = (float)M.sign[mix];
	const float *l = reinterpret_cast<const float *>(data->data[0]);
	const float *r = data->data[1] ? reinterpret_cast<const float *>(data->data[1]) : l;
	const uint32_t n = std::min(M.frames, data->frames);
	for (uint32_t i = 0; i < n; i++) {
		M.acc[i * 2] += s * l[i];
		M.acc[i * 2 + 1] += s * r[i];
	}
	if (++M.got >= M.count)
		flush_mix();
}

audio_convert_info g_conv = {};
std::vector<int> g_connected; // mix indexes connected

void audio_stop()
{
	for (int i : g_connected)
		audio_output_disconnect(obs_get_audio(), (size_t)i, audio_cb, nullptr);
	g_connected.clear();
	std::lock_guard<std::mutex> lk(M.mu);
	g_ash = nullptr;
	std::fill(std::begin(M.sign), std::end(M.sign), 0);
	M.count = M.got = 0;
}

void audio_start()
{
	audio_stop();
	if (!S.sh || !g_cfg.audio)
		return;
	obs_audio_info oai;
	if (!obs_get_audio_info(&oai))
		return;
	S.sh->rate = oai.samples_per_sec;
	{
		std::lock_guard<std::mutex> lk(M.mu);
		g_ash = S.sh;
		for (int t : g_cfg.mix) {
			const int i = std::abs(t) - 1;
			if (i >= 0 && i < MAX_TRACKS && !M.sign[i]) {
				M.sign[i] = t > 0 ? 1 : -1;
				M.count++;
			}
		}
	}
	// unclamped (allow_clipping): a track taken away cancels exactly, even where the mix clips
	g_conv = {oai.samples_per_sec, AUDIO_FORMAT_FLOAT_PLANAR, SPEAKERS_STEREO, true};
	for (int i = 0; i < MAX_TRACKS; i++) {
		if (M.sign[i] && audio_output_connect(obs_get_audio(), (size_t)i, &g_conv, audio_cb, nullptr))
			g_connected.push_back(i);
	}
}

// ------------------------------------------------------------------ OBS's tracks and devices (UI)

config_t *profile()
{
	return obs_frontend_get_profile_config();
}

int stream_track()
{
	config_t *c = profile();
	if (c && astrcmpi(config_get_string(c, "Output", "Mode"), "Advanced") == 0) {
		int t = (int)config_get_int(c, "AdvOut", "TrackIndex");
		return t >= 1 && t <= MAX_TRACKS ? t : 1;
	}
	return 1;
}

std::string track_name(int t)
{
	config_t *c = profile();
	char key[32];
	snprintf(key, sizeof key, "Track%dName", t);
	const char *n = c ? config_get_string(c, "AdvOut", key) : nullptr;
	return n && *n ? std::string(n) : std::string();
}

struct AudioSrc {
	std::string name;
	uint32_t mixers;
	bool mic;
};

bool looks_like_mic(obs_source_t *s)
{
	const char *id = obs_source_get_unversioned_id(s);
	if (id && !strcmp(id, "sintools_direct_mic"))
		return true;
	std::string n = st::lower(obs_source_get_name(s) ? obs_source_get_name(s) : "");
	return n.find("mic") != std::string::npos;
}

// the sound sources live now (in Program, or OBS's global audio), and their tracks
std::vector<AudioSrc> audio_sources()
{
	std::vector<AudioSrc> out;
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			if ((obs_source_get_output_flags(s) & OBS_SOURCE_AUDIO) && obs_source_active(s) &&
			    !obs_source_muted(s)) {
				const char *n = obs_source_get_name(s);
				static_cast<std::vector<AudioSrc> *>(p)->push_back(
					{n ? n : "", obs_source_get_audio_mixers(s), looks_like_mic(s)});
			}
			return true;
		},
		&out);
	std::sort(out.begin(), out.end(), [](const AudioSrc &a, const AudioSrc &b) { return a.name < b.name; });
	return out;
}

// The first time: the stream's track, minus a track that has only your mic on it (so Discord
// doesn't hear you twice), if there's one
std::vector<int> default_mix()
{
	const int st_t = stream_track();
	std::vector<int> mix = {st_t};
	const auto srcs = audio_sources();
	for (int t = 1; t <= MAX_TRACKS; t++) {
		if (t == st_t)
			continue;
		const uint32_t bit = 1u << (t - 1), sbit = 1u << (st_t - 1);
		int on = 0;
		bool all_mic = true, subset = true;
		for (const auto &a : srcs) {
			if (!(a.mixers & bit))
				continue;
			on++;
			all_mic = all_mic && a.mic;
			subset = subset && (a.mixers & sbit);
		}
		const bool named = st::lower(track_name(t)).find("mic") != std::string::npos;
		if (on && subset && (all_mic || named)) {
			mix.push_back(-t);
			break;
		}
	}
	return mix;
}

struct Device {
	std::string id, name;
};

std::vector<Device> devices()
{
	std::vector<Device> out;
	obs_enum_audio_monitoring_devices(
		[](void *p, const char *name, const char *id) {
			static_cast<std::vector<Device> *>(p)->push_back({id ? id : "", name ? name : ""});
			return true;
		},
		&out);
	return out;
}

std::string monitor_device_id()
{
	const char *name = nullptr, *id = nullptr;
	obs_get_audio_monitoring_device(&name, &id);
	return id ? id : "";
}

// Auto: a device made for apps to play to that nobody hears (by its name), never OBS's monitoring one
Device auto_device(const std::vector<Device> &list)
{
	const std::string mon = monitor_device_id();
	const char *likes[] = {"steam streaming speakers", "cable input", "vb-audio virtual cable", "cable in 16ch"};
	for (const char *like : likes)
		for (const Device &d : list)
			if (d.id != mon && st::lower(d.name).find(like) != std::string::npos)
				return d;
	return {};
}

// the device it plays to now: {id, name}; id "" when there's none. (The list is read again at most
// every 3 s: the poll asks 4 times a second.)
std::vector<Device> g_dev_cache;
double g_dev_at = -100;

Device used_device(bool fresh = false)
{
	if (fresh || st::now_s() - g_dev_at > 3.0) {
		g_dev_cache = devices();
		g_dev_at = st::now_s();
	}
	const auto &list = g_dev_cache;
	if (g_cfg.device.empty())
		return auto_device(list);
	if (g_cfg.device == "default")
		return {"default", "Windows' default device"};
	for (const Device &d : list)
		if (d.id == g_cfg.device)
			return d;
	return {}; // (unplugged)
}

// ------------------------------------------------------------------ saving (UI)

void save()
{
	st::Data d(obs_data_create());
	obs_data_set_bool(d.get(), "on", g_cfg.on);
	obs_data_set_string(d.get(), "title", g_cfg.title.c_str());
	obs_data_set_string(d.get(), "show", g_cfg.show.c_str());
	obs_data_set_string(d.get(), "show_source", g_cfg.source.c_str());
	obs_data_set_int(d.get(), "fps", g_cfg.fps);
	obs_data_set_bool(d.get(), "topmost", g_cfg.topmost);
	obs_data_set_bool(d.get(), "borderless", g_cfg.borderless);
	obs_data_set_bool(d.get(), "hide_cursor", g_cfg.hide_cursor);
	obs_data_set_bool(d.get(), "keep_shape", g_cfg.keep_shape);
	obs_data_set_bool(d.get(), "audio", g_cfg.audio);
	std::string mix;
	for (int t : g_cfg.mix)
		mix += (mix.empty() ? "" : ",") + std::to_string(t);
	obs_data_set_string(d.get(), "mix", mix.c_str());
	obs_data_set_int(d.get(), "volume", g_cfg.volume);
	obs_data_set_string(d.get(), "device", g_cfg.device.c_str());
	obs_data_set_bool(d.get(), "sync", g_cfg.sync);
	obs_data_set_int(d.get(), "extra_delay", g_cfg.extra_delay);
	if (g_cfg.w > 0) {
		obs_data_set_int(d.get(), "x", g_cfg.x);
		obs_data_set_int(d.get(), "y", g_cfg.y);
		obs_data_set_int(d.get(), "w", g_cfg.w);
		obs_data_set_int(d.get(), "h", g_cfg.h);
	}
	if (g_hk != OBS_INVALID_HOTKEY_ID) {
		obs_data_array_t *a = obs_hotkey_save(g_hk);
		obs_data_set_array(d.get(), "hotkey_toggle", a);
		obs_data_array_release(a);
	}
	std::string path = st::config_path(FILE_NAME);
	if (!obs_data_save_json_safe(d.get(), path.c_str(), "tmp", "bak"))
		st::warn("share window: couldn't save %s", path.c_str());
	g_dirty = false;
	g_saved_at = os_gettime_ns();
}

int fps_or(long long v, int def)
{
	for (int c : FPS_CHOICES)
		if (v == c)
			return c;
	return def;
}

std::vector<int> parse_mix(const std::string &s)
{
	std::vector<int> out;
	std::set<int> seen;
	for (const std::string &p : st::split(s, ',')) {
		int t = std::atoi(st::trim(p).c_str());
		if (t && std::abs(t) <= MAX_TRACKS && seen.insert(std::abs(t)).second)
			out.push_back(t);
	}
	return out;
}

void read_settings()
{
	std::string path = st::config_path(FILE_NAME);
	st::Data d(st::file_exists(path) ? obs_data_create_from_json_file_safe(path.c_str(), "bak") : nullptr);
	if (!d)
		return;
	obs_data_set_default_string(d.get(), "title", "Sintools Share");
	obs_data_set_default_int(d.get(), "fps", 30);
	obs_data_set_default_bool(d.get(), "keep_shape", true);
	obs_data_set_default_bool(d.get(), "audio", true);
	obs_data_set_default_int(d.get(), "volume", 100);
	obs_data_set_default_bool(d.get(), "sync", true);
	g_cfg.on = obs_data_get_bool(d.get(), "on");
	g_cfg.title = obs_data_get_string(d.get(), "title");
	std::string show = obs_data_get_string(d.get(), "show");
	g_cfg.show = show == "preview" || show == "source" ? show : "program";
	g_cfg.source = obs_data_get_string(d.get(), "show_source");
	g_cfg.fps = fps_or(obs_data_get_int(d.get(), "fps"), 30);
	g_cfg.topmost = obs_data_get_bool(d.get(), "topmost");
	g_cfg.borderless = obs_data_get_bool(d.get(), "borderless");
	g_cfg.hide_cursor = obs_data_get_bool(d.get(), "hide_cursor");
	g_cfg.keep_shape = obs_data_get_bool(d.get(), "keep_shape");
	g_cfg.audio = obs_data_get_bool(d.get(), "audio");
	g_cfg.mix = parse_mix(obs_data_get_string(d.get(), "mix"));
	g_cfg.volume = (int)std::clamp<long long>(obs_data_get_int(d.get(), "volume"), 0, 200);
	g_cfg.device = obs_data_get_string(d.get(), "device");
	g_cfg.sync = obs_data_get_bool(d.get(), "sync");
	g_cfg.extra_delay = (int)std::clamp<long long>(obs_data_get_int(d.get(), "extra_delay"), -500, 1000);
	if (obs_data_has_user_value(d.get(), "w")) {
		g_cfg.x = (int)obs_data_get_int(d.get(), "x");
		g_cfg.y = (int)obs_data_get_int(d.get(), "y");
		g_cfg.w = (int)obs_data_get_int(d.get(), "w");
		g_cfg.h = (int)obs_data_get_int(d.get(), "h");
	}
	g_hk_data = obs_data_get_array(d.get(), "hotkey_toggle");
	g_fps = g_cfg.fps;
}

// ------------------------------------------------------------------ what it shows (UI)

void set_view(obs_source_t *src, bool make_showing)
{
	obs_source_t *old = nullptr;
	bool old_showing = g_view_showing;
	{
		std::lock_guard<std::mutex> lk(g_vmu);
		if (src == g_view) {
			obs_source_release(src); // (the caller's reference: we have one)
			return;
		}
		old = g_view;
		g_view = src;
	}
	g_view_showing = src && make_showing;
	if (g_view_showing)
		obs_source_inc_showing(src);
	if (old) {
		if (old_showing)
			obs_source_dec_showing(old);
		obs_source_release(old);
	}
}

// what it should show now: Program, the Preview (in Studio Mode), or the source by name
void resolve_view()
{
	if (!S.sh || !g_loaded) {
		set_view(nullptr, false);
		return;
	}
	if (g_cfg.show == "source") {
		obs_source_t *s = g_cfg.source.empty() ? nullptr : obs_get_source_by_name(g_cfg.source.c_str());
		if (s && obs_source_removed(s)) {
			obs_source_release(s);
			s = nullptr;
		}
		if (s) {
			set_view(s, true);
			return;
		}
		set_view(nullptr, false); // (not there: Program meanwhile)
		return;
	}
	if (g_cfg.show == "preview" && obs_frontend_preview_program_mode_active()) {
		if (obs_source_t *s = obs_frontend_get_current_preview_scene()) {
			set_view(s, false);
			return;
		}
	}
	set_view(nullptr, false);
}

bool source_found()
{
	std::lock_guard<std::mutex> lk(g_vmu);
	return g_view != nullptr;
}

// ------------------------------------------------------------------ the helper's settings (UI)

uint64_t gpu_luid(bool &d3d11)
{
	uint64_t out = 0;
	obs_enter_graphics();
	d3d11 = gs_get_device_type() == GS_DEVICE_DIRECT3D_11;
	if (d3d11) {
		auto *dev = static_cast<ID3D11Device *>(gs_get_device_obj());
		IDXGIDevice *dx = nullptr;
		if (dev && SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&dx))) {
			IDXGIAdapter *ad = nullptr;
			if (SUCCEEDED(dx->GetAdapter(&ad))) {
				DXGI_ADAPTER_DESC desc;
				if (SUCCEEDED(ad->GetDesc(&desc)))
					out = (uint64_t)(uint32_t)desc.AdapterLuid.HighPart << 32 | desc.AdapterLuid.LowPart;
				ad->Release();
			}
			dx->Release();
		}
	}
	obs_leave_graphics();
	return out;
}

void copy_str(char *dst, size_t n, const std::string &s)
{
	size_t k = std::min(n - 1, s.size());
	// (not in the middle of a UTF-8 character)
	while (k > 0 && k < s.size() && ((unsigned char)s[k] & 0xC0) == 0x80)
		k--;
	memcpy(dst, s.data(), k);
	dst[k] = 0;
}

void push_cfg()
{
	Shared *sh = S.sh;
	if (!sh)
		return;
	Config c = {};
	copy_str(c.title, sizeof c.title, g_cfg.title.empty() ? "Sintools Share" : g_cfg.title);
	copy_str(c.device, sizeof c.device, g_cfg.audio ? used_device().id : std::string());
	c.audio = g_cfg.audio;
	c.volume = g_cfg.volume;
	c.topmost = g_cfg.topmost;
	c.borderless = g_cfg.borderless;
	c.hide_cursor = g_cfg.hide_cursor;
	c.aspect_w = g_cfg.keep_shape ? (int32_t)g_content_w.load() : 0;
	c.aspect_h = g_cfg.keep_shape ? (int32_t)g_content_h.load() : 0;
	c.size_w = S.size_w;
	c.size_h = S.size_h;
	c.size_seq = S.size_seq;
	c.raise_seq = S.raise_seq;
	c.x = g_cfg.x;
	c.y = g_cfg.y;
	c.w = g_cfg.w;
	c.h = g_cfg.h;
	if (!memcmp(&c, (const void *)&sh->cfg, sizeof c))
		return;
	sh->cfg_seq.fetch_add(1, std::memory_order_acq_rel); // odd: being written
	std::atomic_thread_fence(std::memory_order_release);
	memcpy((void *)&sh->cfg, &c, sizeof c);
	sh->cfg_seq.fetch_add(1, std::memory_order_release); // even again
	SetEvent(S.frame_ev);                                // (wakes it to read them)
}

void canvas_size(int &w, int &h)
{
	obs_video_info ovi;
	w = 1920;
	h = 1080;
	if (obs_get_video_info(&ovi)) {
		w = (int)ovi.base_width;
		h = (int)ovi.base_height;
	}
}

void ask_size(int w, int h)
{
	S.size_w = w;
	S.size_h = h;
	S.size_seq++;
	push_cfg();
}

// ------------------------------------------------------------------ on and off (UI)

void set_on(bool on);

std::string helper_path()
{
	const char *bin = obs_get_module_binary_path(obs_current_module());
	std::string p = bin ? bin : "";
	size_t cut = p.find_last_of("/\\");
	return cut == std::string::npos ? std::string() : p.substr(0, cut + 1) + HELPER;
}

void stop_session()
{
	if (g_timer)
		g_timer->stop();
	gfx_stop();
	audio_stop();
	set_view(nullptr, false);
	if (S.sh) {
		S.sh->quit = 1;
		SetEvent(S.frame_ev);
	}
	if (S.proc) {
		if (WaitForSingleObject(S.proc, 2000) == WAIT_TIMEOUT) {
			st::warn("share window: its window didn't close, so it was stopped");
			TerminateProcess(S.proc, 1);
		}
		CloseHandle(S.proc);
	}
	if (S.sh)
		UnmapViewOfFile(S.sh);
	if (S.map)
		CloseHandle(S.map);
	if (S.frame_ev)
		CloseHandle(S.frame_ev);
	S = Session{};
}

void poll();

bool start_session()
{
	const std::string exe = helper_path();
	if (exe.empty() || !st::file_exists(exe)) {
		g_error = "sintools-share.exe is missing from the Sintools folder. Install Sintools again.";
		return false;
	}
	bool d3d11 = false;
	const uint64_t luid = gpu_luid(d3d11);
	if (!d3d11) {
		g_error = "It needs OBS's Direct3D 11 renderer (Settings → Advanced → Renderer).";
		return false;
	}
	static uint32_t n = 0;
	const std::wstring name = L"Local\\SintoolsShare-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
				  std::to_wstring(GetTickCount()) + L"-" + std::to_wstring(++n);
	S.map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD)sizeof(Shared), name.c_str());
	S.sh = S.map ? static_cast<Shared *>(MapViewOfFile(S.map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr;
	S.frame_ev = CreateEventW(nullptr, FALSE, FALSE, (name + L"-f").c_str());
	if (!S.sh || !S.frame_ev) {
		g_error = "Windows couldn't set it up (shared memory).";
		stop_session();
		return false;
	}
	new (S.sh) Shared(); // (fresh mapping: zeroed; this makes the atomics proper)
	S.sh->magic = MAGIC;
	S.sh->version = VERSION;
	S.sh->luid = luid;
	obs_audio_info oai;
	S.sh->rate = obs_get_audio_info(&oai) ? oai.samples_per_sec : 48000;
	{
		obs_video_info ovi;
		if (obs_get_video_info(&ovi)) {
			g_content_w = ovi.base_width;
			g_content_h = ovi.base_height;
		}
	}
	push_cfg();

	std::wstring cmd = L"\"" + st::widen(exe) + L"\" --map \"" + name + L"\" --parent " +
			   std::to_wstring(GetCurrentProcessId());
	STARTUPINFOW si = {sizeof si};
	PROCESS_INFORMATION pi = {};
	if (!CreateProcessW(st::widen(exe).c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
		g_error = "Couldn't start sintools-share.exe (error " + std::to_string(GetLastError()) + ").";
		stop_session();
		return false;
	}
	CloseHandle(pi.hThread);
	S.proc = pi.hProcess;
	S.up_at = st::now_s();
	resolve_view();
	gfx_start();
	audio_start();
	if (!g_timer) {
		g_timer = new QTimer();
		QObject::connect(g_timer, &QTimer::timeout, [] { poll(); });
	}
	g_timer->start(250);
	return true;
}

void set_on(bool on)
{
	if (on)
		g_error.clear();
	g_cfg.on = on;
	if (g_loaded) {
		if (on && !S.sh) {
			if (g_cfg.mix.empty())
				g_cfg.mix = default_mix();
			if (!start_session())
				g_cfg.on = false;
		} else if (!on && S.sh) {
			stop_session();
		}
	}
	if (g_menu_action) {
		QSignalBlocker b(g_menu_action.data());
		g_menu_action->setChecked(g_cfg.on);
	}
	save();
}

// the share's sound changed (on, tracks)
void reaudio()
{
	if (S.sh)
		audio_start();
	push_cfg();
}

// UI thread, 4 times a second while it's on
void poll()
{
	if (!S.sh)
		return;
	Shared *sh = S.sh;
	// closed: by its own X, or it went away
	if (sh->state.load() == HS_CLOSED || WaitForSingleObject(S.proc, 0) == WAIT_OBJECT_0) {
		const bool by_user = sh->state.load() == HS_CLOSED;
		DWORD code = 0;
		GetExitCodeProcess(S.proc, &code);
		if (!by_user) {
			g_error = sh->state.load() == HS_FAILED
					  ? "The window couldn't use your GPU (error " + std::to_string(sh->error.load()) + ")."
					  : "The window closed unexpectedly (exit " + std::to_string(code) + ").";
			st::warn("share window: %s", g_error.c_str());
		}
		set_on(false);
		return;
	}
	if (sh->state.load() == HS_STARTING && st::now_s() - S.up_at > 10.0) {
		g_error = "The window didn't open.";
		set_on(false);
		return;
	}
	// its own menu
	const uint32_t ms = sh->menu_seq.load();
	if (ms != S.menu_seen) {
		S.menu_seen = ms;
		g_cfg.topmost = sh->menu_topmost.load() != 0;
		g_cfg.borderless = sh->menu_borderless.load() != 0;
		g_cfg.hide_cursor = sh->menu_hide_cursor.load() != 0;
		const int sz = sh->menu_size.load();
		if (sz == SZ_CANVAS) {
			int w, h;
			canvas_size(w, h);
			ask_size(w, h);
		}
		g_dirty = true;
	}
	// its place, kept for next time
	const int x = sh->win_x, y = sh->win_y, w = sh->win_w, h = sh->win_h;
	if (w > 0 && h > 0 && (x != g_cfg.x || y != g_cfg.y || w != g_cfg.w || h != g_cfg.h)) {
		g_cfg.x = x;
		g_cfg.y = y;
		g_cfg.w = w;
		g_cfg.h = h;
		g_dirty = true;
	}
	resolve_view();
	// the picture's delay, in frames at its rate
	obs_video_info ovi;
	const double obs_fps = obs_get_video_info(&ovi) && ovi.fps_den ? (double)ovi.fps_num / ovi.fps_den : 60.0;
	const double fps = std::min<double>(g_cfg.fps, obs_fps);
	double delay_ms = g_cfg.extra_delay;
	if (g_cfg.sync && g_cfg.audio && !g_connected.empty() && sh->audio_state.load() == AS_PLAYING)
		delay_ms += g_lag_ns.load() / 1e6 + sh->audio_latency_ms.load();
	int frames = (int)std::lround(std::max(0.0, delay_ms) * fps / 1000.0);
	// (at most 60 frames, and 384 MB of video memory)
	const double frame_mb = (double)sh->client_w.load() * sh->client_h.load() * 4 / 1048576.0;
	if (frame_mb > 0)
		frames = std::min(frames, (int)(384.0 / frame_mb));
	g_delay_frames = std::clamp(frames, 0, 60);
	push_cfg(); // (the shape follows what it shows; the device follows Auto)
	if (g_dirty && os_gettime_ns() - g_saved_at > 2'000'000'000ULL)
		save();
}

// ------------------------------------------------------------------ the settings page (UI)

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

void set_hotkey(const QJsonObject &v)
{
	if (g_hk == OBS_INVALID_HOTKEY_ID)
		return;
	obs_data_array_t *a = obs_data_array_create();
	if (!v.value("clear").toBool()) {
		const std::string key = v.value("key").toString().toStdString();
		if (obs_key_from_name(key.c_str()) == OBS_KEY_NONE) {
			g_notice = "That key can't be a hotkey.";
			obs_data_array_release(a);
			return;
		}
		obs_data_t *b = obs_data_create();
		obs_data_set_string(b, "key", key.c_str());
		for (const char *m : {"control", "alt", "shift", "command"})
			obs_data_set_bool(b, m, v.value(m).toBool());
		obs_data_array_push_back(a, b);
		obs_data_release(b);
	}
	obs_hotkey_load(g_hk, a);
	obs_data_array_release(a);
}

QJsonArray sources_list()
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
	return out;
}

std::string state_ui()
{
	QJsonObject o;
	Shared *sh = S.sh;
	obs_video_info ovi = {};
	const bool up = sh && sh->state.load() == HS_UP;
	o["on"] = g_cfg.on;
	o["ready"] = g_loaded;
	o["status"] = !g_cfg.on ? (g_error.empty() ? "off" : "failed") : up ? "on" : "starting";
	if (!g_error.empty())
		o["error"] = QString::fromStdString(g_error);
	o["helper"] = st::file_exists(helper_path());
	o["title"] = QString::fromStdString(g_cfg.title);
	o["show"] = QString::fromStdString(g_cfg.show);
	o["source"] = QString::fromStdString(g_cfg.source);
	o["sourceFound"] = g_cfg.show != "source" || !sh || source_found();
	o["sources"] = sources_list();
	o["studio"] = obs_frontend_preview_program_mode_active();
	o["fps"] = g_cfg.fps;
	QJsonArray fc;
	for (int f : FPS_CHOICES)
		fc.append(f);
	o["fpsChoices"] = fc;
	if (obs_get_video_info(&ovi)) {
		o["obsFps"] = ovi.fps_den ? (int)std::lround((double)ovi.fps_num / ovi.fps_den) : 0;
		o["canvas"] = QJsonArray{(int)ovi.base_width, (int)ovi.base_height};
	}
	if (up)
		o["size"] = QJsonArray{(int)sh->client_w.load(), (int)sh->client_h.load()};
	o["topmost"] = g_cfg.topmost;
	o["borderless"] = g_cfg.borderless;
	o["hideCursor"] = g_cfg.hide_cursor;
	o["keepShape"] = g_cfg.keep_shape;

	// sound
	o["audio"] = g_cfg.audio;
	o["volume"] = g_cfg.volume;
	const std::vector<int> mix = g_cfg.mix.empty() ? default_mix() : g_cfg.mix;
	QJsonArray mj;
	for (int t : mix)
		mj.append(t);
	o["mix"] = mj;
	const int st_t = stream_track();
	const auto srcs = audio_sources();
	QJsonArray tracks;
	for (int t = 1; t <= MAX_TRACKS; t++) {
		QJsonArray names, mics; // mics: the ones that look like a mic (the page marks them)
		for (const auto &a : srcs)
			if (a.mixers & (1u << (t - 1))) {
				names.append(QString::fromStdString(a.name));
				if (a.mic)
					mics.append(QString::fromStdString(a.name));
			}
		tracks.append(QJsonObject{{"n", t},
					  {"name", QString::fromStdString(track_name(t))},
					  {"stream", t == st_t},
					  {"sources", names},
					  {"mics", mics}});
	}
	o["tracks"] = tracks;
	// what Discord hears: each live source's tracks added up (+1 heard, 0 cancelled, -1 heard upside down)
	QJsonArray heard;
	for (const auto &a : srcs) {
		int n = 0;
		for (int t : mix)
			if (a.mixers & (1u << (std::abs(t) - 1)))
				n += t > 0 ? 1 : -1;
		if (n)
			heard.append(QJsonObject{{"name", QString::fromStdString(a.name)}, {"times", n}, {"mic", a.mic}});
	}
	o["heard"] = heard;
	o["device"] = QString::fromStdString(g_cfg.device);
	const Device used = used_device(true);
	o["deviceUsed"] = QJsonObject{{"id", QString::fromStdString(used.id)}, {"name", QString::fromStdString(used.name)}};
	const std::string mon = monitor_device_id();
	QJsonArray dl;
	for (const Device &d : devices())
		dl.append(QJsonObject{{"id", QString::fromStdString(d.id)},
				      {"name", QString::fromStdString(d.name)},
				      {"monitor", d.id == mon}});
	o["devices"] = dl;
	o["monitorDefault"] = mon == "default";
	if (sh) {
		const int as = sh->audio_state.load();
		o["audioState"] = as == AS_PLAYING ? "playing" : as == AS_NO_DEVICE ? "nodevice" : as == AS_FAILED ? "failed" : "off";
		o["soundDelay"] = (int)std::lround(g_lag_ns.load() / 1e6 + sh->audio_latency_ms.load());
	}
	o["sync"] = g_cfg.sync;
	o["extraDelay"] = g_cfg.extra_delay;
	{
		const double obs_fps = ovi.fps_den ? (double)ovi.fps_num / ovi.fps_den : 60.0;
		o["delay"] = (int)std::lround(g_delay_frames.load() * 1000.0 / std::min<double>(g_cfg.fps, obs_fps));
	}
	o["hotkey"] = QJsonDocument::fromJson(QByteArray::fromStdString(hotkey_json(g_hk))).array();
	if (!g_notice.empty())
		o["notice"] = QString::fromStdString(g_notice);
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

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
		return std::nullopt;
	}
}

std::string patch_ui(const std::string &json)
{
	const QJsonObject p = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
	auto has = [&p](const char *k) { return p.contains(k); };
	bool sound = false, view = false;
	if (has("title")) {
		std::string t = st::trim(p["title"].toString().toStdString());
		g_cfg.title = t.empty() ? "Sintools Share" : t.substr(0, 120);
	}
	if (has("show")) {
		const std::string s = p["show"].toString().toStdString();
		if (s == "program" || s == "preview" || s == "source") {
			g_cfg.show = s;
			view = true;
		}
	}
	if (has("source")) {
		g_cfg.source = p["source"].toString().toStdString();
		view = true;
	}
	if (has("fps")) {
		g_cfg.fps = fps_or(p["fps"].toInt(), g_cfg.fps);
		g_fps = g_cfg.fps;
	}
	if (has("topmost"))
		g_cfg.topmost = p["topmost"].toBool();
	if (has("borderless"))
		g_cfg.borderless = p["borderless"].toBool();
	if (has("hideCursor"))
		g_cfg.hide_cursor = p["hideCursor"].toBool();
	if (has("keepShape"))
		g_cfg.keep_shape = p["keepShape"].toBool();
	if (has("audio")) {
		g_cfg.audio = p["audio"].toBool();
		sound = true;
	}
	if (has("volume"))
		g_cfg.volume = std::clamp(p["volume"].toInt(), 0, 200);
	if (has("mix") && p["mix"].isArray()) {
		std::vector<int> mix;
		std::set<int> seen;
		for (const QJsonValue &v : p["mix"].toArray()) {
			const int t = v.toInt();
			if (t && std::abs(t) <= MAX_TRACKS && seen.insert(std::abs(t)).second)
				mix.push_back(t);
		}
		if (std::none_of(mix.begin(), mix.end(), [](int t) { return t > 0; }) && !mix.empty())
			g_notice = "Include at least one track before subtracting another.";
		else
			g_cfg.mix = mix;
		sound = true;
	}
	if (has("device")) {
		g_cfg.device = p["device"].toString().toStdString();
		g_dev_at = -100;
		if (!g_cfg.device.empty() && g_cfg.device == monitor_device_id())
			g_notice = "This is OBS's monitoring device — you will hear the shared audio locally.";
	}
	if (has("sync"))
		g_cfg.sync = p["sync"].toBool();
	if (has("extraDelay"))
		g_cfg.extra_delay = std::clamp(p["extraDelay"].toInt(), -500, 1000);
	if (has("hotkey") && p["hotkey"].isObject())
		set_hotkey(p["hotkey"].toObject());
	if (view)
		resolve_view();
	if (sound)
		reaudio();
	else
		push_cfg();
	if (has("on") && p["on"].toBool() != g_cfg.on)
		set_on(p["on"].toBool());
	else
		save();
	std::string out = state_ui();
	g_notice.clear();
	return out;
}

void on_hotkey(bool pressed)
{
	if (!pressed)
		return;
	obs_queue_task(OBS_TASK_UI, [](void *) { show(!g_cfg.on); }, nullptr, false);
}

void on_frontend(enum obs_frontend_event ev, void *)
{
	switch (ev) {
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		set_view(nullptr, false); // (a source it shows: let go before OBS checks every source is gone)
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
	case OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED:
		if (S.sh)
			resolve_view();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		if (S.sh)
			reaudio();
		break;
	default:
		break;
	}
}

} // namespace

// ------------------------------------------------------------------ the module's side

bool is_on()
{
	return g_cfg.on;
}

void show(bool on)
{
	set_on(on);
}

void set_menu_action(void *action)
{
	g_menu_action = static_cast<QAction *>(action);
	if (!g_menu_action)
		return;
	g_menu_action->setCheckable(true);
	g_menu_action->setChecked(g_cfg.on);
	QObject::connect(g_menu_action.data(), &QAction::triggered, [](bool on) { show(on); });
}

void load()
{
	read_settings();
	g_hk = obs_hotkey_register_frontend("sintools.share_window.toggle", "Sintools: open or close the Share Window",
					    [](void *, obs_hotkey_id, obs_hotkey_t *, bool pressed) { on_hotkey(pressed); },
					    nullptr);
	if (g_hk_data)
		obs_hotkey_load(g_hk, g_hk_data);
	obs_data_array_release(g_hk_data);
	g_hk_data = nullptr;
	obs_frontend_add_event_callback(on_frontend, nullptr);
}

void loaded()
{
	g_loaded = true;
	if (g_cfg.on)
		set_on(true);
}

void exit()
{
	const bool was_on = g_cfg.on;
	stop_session();
	g_cfg.on = was_on; // (comes back next time)
	save();
	delete g_timer;
	g_timer = nullptr;
	g_loaded = false;
}

void unload()
{
	obs_frontend_remove_event_callback(on_frontend, nullptr);
	if (g_hk != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hk);
	g_hk = OBS_INVALID_HOTKEY_ID;
	if (S.sh) // (OBS didn't say it was closing)
		stop_session();
}

std::string state_json()
{
	auto r = on_ui_wait([] { return state_ui(); });
	return r ? *r : "{\"error\":\"OBS is busy. Try again.\"}";
}

std::string patch(const std::string &json)
{
	auto r = on_ui_wait([json] { return patch_ui(json); });
	return r ? *r : "{\"error\":\"OBS is busy. Try again.\"}";
}

bool action(const std::string &what)
{
	auto run = [what]() -> std::string {
		if (!S.sh)
			return "no";
		if (what == "raise") {
			S.raise_seq++;
			push_cfg();
			return "ok";
		}
		int w = 0, h = 0;
		if (what == "canvas")
			canvas_size(w, h);
		else if (what == "1080")
			w = 1920, h = 1080;
		else if (what == "720")
			w = 1280, h = 720;
		else
			return "no";
		ask_size(w, h);
		return "ok";
	};
	auto r = on_ui_wait(run);
	return r && *r == "ok";
}

} // namespace share
