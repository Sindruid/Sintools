// The Hex Wave transition, native: the port of transitions/hex-wave.shader (drawn by data/hex/wave.effect)
// with the handoff that scripts/onyx-hex.lua used to drive built in (that script still drives Tar Flood).
//
// A "menu scene" is any scene holding a Sintools Hex Backdrop (or the source named in the settings).
// Its UI is every item stacked above the backdrop, except what stays on screen untouched: alerts
// (Sintools Alerts, OBSPETS' and the old Sindruid ones), sources with no picture (music, sounds), the
// sound sources and the overlays named in the settings.
//
//   plain -> menu   cover cells pop in edge-first already showing the live backdrop, then the UI fades in.
//   menu  -> plain  the UI fades out, then the backdrop's own cells shrink and spin away centre-first.
//   menu  -> menu   no hexes: the UI fades out, the scene cuts (the shared backdrop keeps running), the
//                   new UI fades in.
//   plain -> plain  the cover wave comes in, then the reveal wave goes out.
//
// Switching mid-transition carries the animation over instead of restarting it. The UI fades use a
// private Color Correction filter ("Onyx UI Fade") on each UI source, or a source's Sintools Ink Reveal
// filter (or obs-shaderfilter's "Ink Reveal", filters/ink-text.shader) when it has one. The sounds are
// its own (themes/: two private media sources on data/sounds/hex-*.wav), or two media sources of yours,
// restarted on the beats. Its length is fixed (themes::WAVE_MS): OBS hides the duration box.
// Carrying over relies on OBS 32.1 and newer, where a new start first cuts a running transition to its
// destination, so A is what was on screen.
//
// Only a run on program (the transition is OBS's output, channel 0) drives the handoff. Any other
// copy, such as the preview in the transition's Properties or a scene item's show or hide transition,
// only draws: its A and B aren't the program's scenes, and the sounds it would play are on stream.
//
// Threads: the transition_start signal comes on whichever thread switched scenes (OBS's window);
// tick() runs on the graphics thread, outside its graphics context; the transition_stop signal can come
// from inside render or from the audio thread. The handoff's state is guarded by `cm`, which neither the render nor the stop
// signal takes: a thread holding `cm` may wait for the graphics context (a filter's update), so the
// graphics thread must never wait for `cm` while it holds the context.
#include "hex.hpp"

#include "settings.hpp"
#include "themes/themes.hpp"

#include <obs-frontend-api.h>

#include <graphics/vec2.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <util/platform.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace hex {

void register_backdrop();

namespace {

constexpr const char *ID = "sintools_hex_wave";
constexpr const char *BACKDROP_ID = "sintools_hex_backdrop";
constexpr const char *FILTER = "Onyx UI Fade";
constexpr const char *INK_FILTER = "Ink Reveal";
constexpr double WAVE = 1.22, REVEAL_AT = 1.38;
constexpr double INK_IN = 1.1; // inking in reads best slower and even, so ink sources get at least this

int64_t now_ns()
{
	return (int64_t)os_gettime_ns();
}

enum Sounds { SOUNDS_BUILTIN, SOUNDS_SOURCES, SOUNDS_OFF };

struct Cfg {
	std::string backdrop; // empty: any Sintools Hex Backdrop
	int sounds = SOUNDS_BUILTIN;
	int volume = 80;      // % (its own sounds)
	bool monitor = true;  // its own sounds in your headphones too
	std::string sfx_cover, sfx_reveal; // SOUNDS_SOURCES: your media sources
	double ui_out = 0.3, ui_in = 0.45;
	std::set<std::string> overlays;
	bool crimson = false;
	double glow = 1;
};

// What the render needs, copied under `tlm` (never held across an OBS call).
struct Timeline {
	int mode = 0;
	double offset = 0;
	int64_t start_ns = 0;
	double ui_out = 0.3;
	bool crimson = false;
	double glow = 1;
};

struct After {
	double to;
	int64_t t0;
	double dur;
};
struct Fade {
	double from, to;
	int64_t t0;
	double dur;
	bool even;
	std::optional<After> after;
};
struct Event {
	int64_t at;
	int which; // 0 the cover sound, 1 the reveal
};

// ---------------------------------------------------------------- scenes

struct Item {
	std::string name;
	bool backdrop;
	bool keep; // never faded: an alert overlay, or a source with no picture
};

// Overlays that stay on screen through the handoff, by kind.
bool kept_kind(obs_source_t *s)
{
	const char *id = obs_source_get_unversioned_id(s);
	if (!(obs_source_get_output_flags(s) & OBS_SOURCE_VIDEO))
		return true;
	for (const char *k : {"sintools_alerts", "sindruid_alerts", "obspet_alerts"})
		if (strcmp(id, k) == 0)
			return true;
	return false;
}

// A scene's items, bottom to top.
std::vector<Item> items_of(obs_source_t *scene_src)
{
	std::vector<Item> out;
	obs_scene_t *scene = scene_src ? obs_scene_from_source(scene_src) : nullptr;
	if (!scene)
		return out;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *it, void *p) {
			obs_source_t *s = obs_sceneitem_get_source(it);
			const char *n = obs_source_get_name(s);
			static_cast<std::vector<Item> *>(p)->push_back(
				{n ? n : "", strcmp(obs_source_get_unversioned_id(s), BACKDROP_ID) == 0, kept_kind(s)});
			return true;
		},
		&out);
	return out;
}

std::vector<Item> items_named(const std::string &scene)
{
	if (scene.empty())
		return {};
	obs_source_t *s = obs_get_source_by_name(scene.c_str());
	std::vector<Item> out = items_of(s);
	obs_source_release(s);
	return out;
}

std::set<std::string> name_set(const std::vector<Item> &items)
{
	std::set<std::string> out;
	for (const Item &i : items)
		out.insert(i.name);
	return out;
}

// ---------------------------------------------------------------- the transition

// In OBS's transition list (not the copy its Properties preview makes). UI thread.
bool listed(obs_source_t *src)
{
	obs_frontend_source_list list = {};
	obs_frontend_get_transitions(&list);
	bool found = false;
	for (size_t i = 0; i < list.sources.num; i++)
		found = found || list.sources.array[i] == src;
	obs_frontend_source_list_free(&list);
	return found;
}

struct Wave {
	obs_source_t *source;
	gs_effect_t *effect = nullptr;

	std::mutex tlm;
	Timeline tl;

	std::recursive_mutex cm; // the handoff (see the top)
	Cfg cfg;
	struct {
		bool active = false;
		bool drive = false; // on program: this run fades the UI and plays the sounds (see the top)
		int mode = -1;
		std::string a, b;
		int64_t start_ns = 0;
		double offset = 0;
	} st;
	std::map<std::string, Fade> fades;
	std::map<std::string, double> opacity; // last value written
	std::vector<Event> events;

	std::atomic<bool> busy{false}; // tick() has work: a handoff runs, a fade or sound is due, a stop came
	std::atomic<bool> stop_pending{false};
	std::atomic<int64_t> stop_at{0};

	Wave(obs_source_t *s, obs_data_t *settings) : source(s)
	{
		update(settings);
		char *file = obs_module_file("hex/wave.effect");
		obs_enter_graphics();
		char *err = nullptr;
		if (file)
			effect = gs_effect_create_from_file(file, &err);
		if (!effect)
			blog(LOG_WARNING, "[sintools] Hex Wave: couldn't load hex/wave.effect%s%s", err ? ": " : "",
			     err ? err : "");
		bfree(err);
		obs_leave_graphics();
		bfree(file);

		// One length, always: OBS hides its duration box for a fixed transition.
		obs_transition_enable_fixed(source, true, themes::WAVE_MS);

		signal_handler_t *sh = obs_source_get_signal_handler(source);
		signal_handler_connect(sh, "transition_start", on_start_cb, this);
		signal_handler_connect(sh, "transition_stop", on_stop_cb, this);
		quiet_sfx_hook(true);

		// Once the scene collection has loaded: every menu scene's UI at full opacity, idle fade filters
		// off, the sounds monitored. (Not for the copy the Properties preview makes when it opens.)
		obs_weak_source_t *weak = obs_source_get_weak_source(source);
		obs_queue_task(
			OBS_TASK_UI,
			[](void *p) {
				obs_weak_source_t *w = static_cast<obs_weak_source_t *>(p);
				obs_source_t *src = obs_weak_source_get_source(w);
				obs_weak_source_release(w);
				if (!src)
					return;
				auto *self = static_cast<Wave *>(obs_obj_get_data(src));
				if (self && listed(src))
					self->reset_all();
				obs_source_release(src);
			},
			weak, false);
	}

	~Wave()
	{
		signal_handler_t *sh = obs_source_get_signal_handler(source);
		signal_handler_disconnect(sh, "transition_start", on_start_cb, this);
		signal_handler_disconnect(sh, "transition_stop", on_stop_cb, this);
		quiet_sfx_hook(false);
	}

	void update(obs_data_t *s)
	{
		Cfg n;
		n.backdrop = obs_data_get_string(s, "backdrop");
		n.sfx_cover = obs_data_get_string(s, "sfx_cover");
		n.sfx_reveal = obs_data_get_string(s, "sfx_reveal");
		const std::string snd = obs_data_get_string(s, "sounds");
		n.sounds = snd == "off" ? SOUNDS_OFF : snd == "sources" ? SOUNDS_SOURCES : SOUNDS_BUILTIN;
		// (before 0.14 the sounds were always media sources: a Hex Wave set up with yours keeps them)
		if (!obs_data_has_user_value(s, "sounds") && !n.sfx_cover.empty() && obs_data_has_user_value(s, "sfx_cover")) {
			n.sounds = SOUNDS_SOURCES;
			obs_data_set_string(s, "sounds", "sources");
		}
		n.volume = (int)obs_data_get_int(s, "volume");
		n.monitor = obs_data_get_bool(s, "monitor");
		n.ui_out = obs_data_get_double(s, "ui_out");
		n.ui_in = obs_data_get_double(s, "ui_in");
		std::string ov = obs_data_get_string(s, "overlays");
		size_t i = 0;
		while (i <= ov.size()) {
			size_t j = ov.find(',', i);
			if (j == std::string::npos)
				j = ov.size();
			std::string one = ov.substr(i, j - i);
			size_t a = one.find_first_not_of(" \t"), b = one.find_last_not_of(" \t");
			if (a != std::string::npos)
				n.overlays.insert(one.substr(a, b - a + 1));
			i = j + 1;
		}
		n.crimson = strcmp(obs_data_get_string(s, "palette"), "crimson") == 0;
		n.glow = obs_data_get_double(s, "glow");
		{
			std::lock_guard<std::recursive_mutex> l(cm);
			cfg = n;
		}
		std::lock_guard<std::mutex> l(tlm);
		tl.crimson = n.crimson;
		tl.glow = n.glow;
	}

	// ------------------------------------------------------------ menu scenes

	bool is_backdrop(const Item &i) const
	{
		return cfg.backdrop.empty() ? i.backdrop : i.name == cfg.backdrop;
	}

	// nullopt if not a menu scene, else its UI's source names.
	std::optional<std::vector<std::string>> menu_ui(const std::vector<Item> &items) const
	{
		std::vector<std::string> ui;
		bool found = false;
		for (const Item &i : items) {
			if (found) {
				if (!i.keep && i.name != cfg.sfx_cover && i.name != cfg.sfx_reveal && !cfg.overlays.count(i.name) &&
				    !is_backdrop(i))
					ui.push_back(i.name);
			} else if (is_backdrop(i)) {
				found = true;
			}
		}
		if (!found)
			return std::nullopt;
		return ui;
	}

	// ------------------------------------------------------------ UI opacity

	// At full opacity the fade filter changes nothing, but it still costs a pass every frame (OBS draws
	// the source into a texture first). So it's off whenever the source is fully shown.
	static void fade_filter_on(obs_source_t *f, double v)
	{
		bool on = v < 0.999;
		if (obs_source_enabled(f) != on)
			obs_source_set_enabled(f, on);
	}

	void write_opacity(const std::string &name, double v)
	{
		auto it = opacity.find(name);
		if (it != opacity.end() &&
		    (it->second == v || (std::fabs(it->second - v) < 0.002 && v != 0 && v != 1)))
			return;
		opacity[name] = v;
		obs_source_t *src = obs_get_source_by_name(name.c_str());
		if (!src)
			return;
		obs_data_t *d = obs_data_create();
		if (obs_source_t *ink = ink_filter(src)) {
			obs_data_set_double(d, "reveal", v);
			obs_source_update(ink, d);
			obs_source_release(ink);
		} else {
			obs_data_set_double(d, "opacity", v);
			obs_source_t *f = obs_source_get_filter_by_name(src, FILTER);
			if (!f) {
				f = obs_source_create_private("color_filter_v2", FILTER, d);
				obs_source_filter_add(src, f);
			} else {
				obs_source_update(f, d);
			}
			fade_filter_on(f, v);
			obs_source_release(f);
		}
		obs_data_release(d);
		obs_source_release(src);
	}

	double current_opacity(const std::string &name) const
	{
		auto it = opacity.find(name);
		return it == opacity.end() ? 1.0 : it->second;
	}

	// The source's ink filter (referenced): a Sintools Ink Reveal that's on, else obs-shaderfilter's
	// filter named "Ink Reveal".
	static obs_source_t *ink_filter(obs_source_t *src)
	{
		obs_source_t *out = nullptr;
		obs_source_enum_filters(
			src,
			[](obs_source_t *, obs_source_t *f, void *p) {
				auto **o = static_cast<obs_source_t **>(p);
				if (!*o && obs_source_enabled(f) && strcmp(obs_source_get_unversioned_id(f), themes::INK_ID) == 0)
					*o = obs_source_get_ref(f);
			},
			&out);
		return out ? out : obs_source_get_filter_by_name(src, INK_FILTER);
	}

	static bool has_ink(const std::string &name)
	{
		obs_source_t *src = obs_get_source_by_name(name.c_str());
		if (!src)
			return false;
		obs_source_t *f = ink_filter(src);
		obs_source_release(f);
		obs_source_release(src);
		return f != nullptr;
	}

	// Fade `name` to `to`, from t0 (ns), over dur s; then `after`, if given.
	void fade(const std::string &name, double to, int64_t t0, double dur, std::optional<After> after = {})
	{
		double from = current_opacity(name);
		bool ink = to > from && has_ink(name);
		if (ink)
			dur = std::max(dur, INK_IN);
		fades[name] = {from, to, t0, std::max(dur, 0.001), ink, after};
	}
	// Out now, then back in: for a source that is in both A and B.
	void dip(const std::string &name, double out_dur, int64_t in_t0, double in_dur)
	{
		fade(name, 0, now_ns(), out_dur, After{1, in_t0, in_dur});
	}
	void set_now(const std::string &name, double v)
	{
		fades.erase(name);
		write_opacity(name, v);
	}

	// ------------------------------------------------------------ sounds

	void sound(int which, int64_t at)
	{
		if (cfg.sounds == SOUNDS_OFF)
			return;
		if (cfg.sounds == SOUNDS_SOURCES && (which ? cfg.sfx_reveal : cfg.sfx_cover).empty())
			return;
		events.push_back({at, which});
	}

	void play_due(int which, double late)
	{
		if (cfg.sounds == SOUNDS_BUILTIN)
			themes::sound_play(which, late, cfg.volume, cfg.monitor);
		else if (cfg.sounds == SOUNDS_SOURCES)
			play(which ? cfg.sfx_reveal : cfg.sfx_cover, late);
	}

	// Restart a sound source. If the wave was entered part-way (or the tick came late), seek into the
	// file instead, and skip it once the file would already have finished.
	static void play(const std::string &name, double late)
	{
		obs_source_t *src = obs_get_source_by_name(name.c_str());
		if (!src)
			return;
		double len = (double)obs_source_media_get_duration(src) / 1000;
		if (!(len > 0 && late > len - 0.1)) {
			obs_source_media_restart(src);
			if (late > 0.03)
				obs_source_media_set_time(src, (int64_t)(late * 1000));
		}
		obs_source_release(src);
	}

	void stop_sounds()
	{
		if (cfg.sounds == SOUNDS_BUILTIN) {
			themes::sounds_stop();
			return;
		}
		for (const std::string *n : {&cfg.sfx_cover, &cfg.sfx_reveal}) {
			obs_source_t *src = obs_get_source_by_name(n->c_str());
			if (src)
				obs_source_media_stop(src);
			obs_source_release(src);
		}
	}

	// Always hear the transition sounds locally too (the stream and recording get them either way).
	void ensure_monitoring()
	{
		if (cfg.sounds != SOUNDS_SOURCES)
			return;
		for (const std::string *n : {&cfg.sfx_cover, &cfg.sfx_reveal}) {
			obs_source_t *src = obs_get_source_by_name(n->c_str());
			if (src && obs_source_get_monitoring_type(src) != OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT)
				obs_source_set_monitoring_type(src, OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT);
			obs_source_release(src);
		}
	}

	// ------------------------------------------------------------ the timeline

	static int mode_for(bool a_menu, bool b_menu)
	{
		if (a_menu && b_menu)
			return 3;
		if (a_menu)
			return 2;
		if (b_menu)
			return 1;
		return 0;
	}

	// OBS cuts a running transition when you switch mid-way and starts a new one (A = the old
	// destination, clock at 0). To hide that cut, express what was on screen as a cover progress c
	// (0 = no hex cells, WAVE = fully covered by menu cells) and start the new timeline at the equivalent
	// point; reveal coverage at time r ~ cover coverage at WAVE - r.
	double coverage(int prev, double e) const
	{
		if (prev == 0) {
			if (e < REVEAL_AT)
				return std::min(e, WAVE);
			return std::max(0.0, WAVE - (e - REVEAL_AT));
		}
		if (prev == 1)
			return std::min(e, WAVE);
		if (prev == 2) {
			if (e < cfg.ui_out)
				return WAVE;
			return std::max(0.0, WAVE - (e - cfg.ui_out));
		}
		return WAVE;
	}

	double continue_at(int prev, int mode, double e) const
	{
		double c = coverage(prev, e);
		if (mode == 0 || mode == 1)
			return c;
		if (mode == 2)
			return c >= WAVE ? 0 : cfg.ui_out + (WAVE - c);
		return 0;
	}

	// When each mode has fully shown B: the handoff ends the transition there, so a later click starts
	// a fresh transition instead of interrupting a finished-looking one.
	double mode_end(int mode) const
	{
		if (mode == 0)
			return REVEAL_AT + WAVE;
		if (mode == 1)
			return WAVE;
		if (mode == 2)
			return cfg.ui_out + WAVE;
		return cfg.ui_out;
	}

	int64_t at(double t_eff) const { return st.start_ns + (int64_t)((t_eff - st.offset) * 1e9); }

	// ------------------------------------------------------------ signals

	static void on_start_cb(void *p, calldata_t *) { static_cast<Wave *>(p)->on_start(); }
	static void on_stop_cb(void *p, calldata_t *)
	{
		// (may come from inside render: atomics only, handled in tick)
		auto *self = static_cast<Wave *>(p);
		self->stop_at = now_ns();
		self->stop_pending = true;
		self->busy = true;
	}

	void on_start()
	{
		std::lock_guard<std::recursive_mutex> l(cm);
		const int64_t now = now_ns();
		obs_source_t *out = obs_get_output_source(0);
		const bool drive = out == source;
		obs_source_release(out);
		obs_source_t *sa = obs_transition_get_source(source, OBS_TRANSITION_SOURCE_A);
		obs_source_t *sb = obs_transition_get_source(source, OBS_TRANSITION_SOURCE_B);
		std::string an = sa ? obs_source_get_name(sa) : "", bn = sb ? obs_source_get_name(sb) : "";
		std::vector<Item> a_items = items_of(sa), b_items = items_of(sb);
		obs_source_release(sa);
		obs_source_release(sb);
		stop_pending = false;

		auto a_ui = menu_ui(a_items), b_ui = menu_ui(b_items);
		std::set<std::string> a_names = name_set(a_items), b_names = name_set(b_items);
		const int mode = mode_for(a_ui.has_value(), b_ui.has_value());
		const int prev_mode = st.mode;
		const bool was_active = st.active;
		const double e_prev = was_active ? st.offset + (double)(now - st.start_ns) / 1e9 : 0;

		// The same destination clicked again: libobs keeps going, nothing to change.
		if (was_active && bn == st.b)
			return;
		events.clear();

		st.offset = was_active ? continue_at(prev_mode, mode, e_prev) : 0;
		blog(LOG_DEBUG, "[sintools] Hex Wave: %s -> %s mode %d (prev %d, active %d, e_prev %.3f) offset %.3f",
		     an.c_str(), bn.c_str(), mode, prev_mode, was_active, e_prev, st.offset);
		st.active = true;
		st.drive = drive;
		st.mode = mode;
		st.a = an;
		st.b = bn;
		st.start_ns = now;
		{
			std::lock_guard<std::mutex> t(tlm);
			tl.mode = mode;
			tl.offset = st.offset;
			tl.start_ns = now;
			tl.ui_out = cfg.ui_out;
		}
		if (!drive) {
			busy = true; // (only to end the run in tick)
			return;
		}
		if (cfg.sounds == SOUNDS_BUILTIN)
			themes::sounds_prepare(); // (on its channel: a scene collection switch clears them)
		const bool cover_continues = was_active && (mode == 0 || mode == 1) &&
					     (prev_mode == 1 || (prev_mode == 0 && e_prev < REVEAL_AT));
		if (was_active && !cover_continues)
			stop_sounds();

		const double e0 = st.offset;
		if (mode == 0) {
			if (!cover_continues && e0 < WAVE)
				sound(0, at(0));
			sound(1, at(REVEAL_AT));
		} else if (mode == 1) {
			if (!cover_continues && e0 < WAVE)
				sound(0, at(0));
			for (const std::string &n : *b_ui) {
				if (e0 >= WAVE) {
					fade(n, 1, at(WAVE), cfg.ui_in);
				} else if (a_names.count(n)) {
					dip(n, std::min(cfg.ui_out, WAVE - e0), at(WAVE), cfg.ui_in);
				} else {
					set_now(n, 0);
					fade(n, 1, at(WAVE), cfg.ui_in);
				}
			}
		} else if (mode == 2) {
			// Shared sources fade back in once B's reveal has finished, not with a snap at the end.
			for (const std::string &n : *a_ui) {
				double out = std::max(cfg.ui_out - e0, 0.001);
				if (b_names.count(n))
					dip(n, out, at(cfg.ui_out + WAVE), cfg.ui_in);
				else
					fade(n, 0, now, out);
			}
			sound(1, at(cfg.ui_out));
		} else {
			double out = std::max(cfg.ui_out - e0, 0.001);
			std::set<std::string> b_set(b_ui->begin(), b_ui->end());
			for (const std::string &n : *a_ui)
				if (!b_set.count(n))
					fade(n, 0, now, out);
			for (const std::string &n : *b_ui) {
				if (a_names.count(n)) {
					dip(n, out, at(cfg.ui_out), cfg.ui_in);
				} else {
					if (e0 < cfg.ui_out)
						set_now(n, 0);
					fade(n, 1, at(cfg.ui_out), cfg.ui_in);
				}
			}
		}
		busy = true;
	}

	// After a transition: every menu scene that isn't on program gets its UI back to full opacity, so
	// cuts, other transitions and studio mode's preview show it normally.
	void settle()
	{
		st.active = false;
		if (!st.drive)
			return;
		obs_source_t *cur = obs_transition_get_active_source(source);
		std::string cur_name = cur ? obs_source_get_name(cur) : "";
		std::set<std::string> live = name_set(items_of(cur));
		obs_source_release(cur);
		std::vector<std::string> scenes;
		obs_enum_scenes(
			[](void *p, obs_source_t *s) {
				if (!obs_source_is_group(s))
					static_cast<std::vector<std::string> *>(p)->push_back(obs_source_get_name(s));
				return true;
			},
			&scenes);
		for (const std::string &name : scenes) {
			if (name == cur_name)
				continue;
			auto ui = menu_ui(items_named(name));
			if (!ui)
				continue;
			// (sources also on program keep any fade still running: it ends at 1)
			for (const std::string &n : *ui)
				if (!(live.count(n) && fades.count(n)))
					set_now(n, 1);
		}
	}

	void reset_all()
	{
		std::lock_guard<std::recursive_mutex> l(cm);
		ensure_monitoring();
		fades.clear();
		events.clear();
		opacity.clear();
		st = {};
		std::vector<std::string> scenes;
		obs_enum_scenes(
			[](void *p, obs_source_t *s) {
				if (!obs_source_is_group(s))
					static_cast<std::vector<std::string> *>(p)->push_back(obs_source_get_name(s));
				return true;
			},
			&scenes);
		for (const std::string &name : scenes)
			if (auto ui = menu_ui(items_named(name)))
				for (const std::string &n : *ui)
					set_now(n, 1);
		// Every fade filter left at full opacity goes off (also on sources no longer faded).
		obs_enum_sources(
			[](void *, obs_source_t *src) {
				if (obs_source_t *f = obs_source_get_filter_by_name(src, FILTER)) {
					obs_data_t *s = obs_source_get_settings(f);
					fade_filter_on(f, obs_data_get_double(s, "opacity"));
					obs_data_release(s);
					obs_source_release(f);
				}
				return true;
			},
			nullptr);
	}

	// Graphics thread, every frame: returns at once unless there's work.
	void tick()
	{
		if (!busy.load(std::memory_order_relaxed))
			return;
		bool force = false;
		{
			std::lock_guard<std::recursive_mutex> l(cm);
			const int64_t now = now_ns();
			if (st.active && st.offset + (double)(now - st.start_ns) / 1e9 >= mode_end(st.mode) + 0.05) {
				st.active = false;
				force = st.drive;
			}
		}
		if (force)
			obs_transition_force_stop(source); // (its stop signal lands in on_stop_cb)

		std::lock_guard<std::recursive_mutex> l(cm);
		const int64_t now = now_ns();
		if (stop_pending.exchange(false)) {
			// A stop right after a start is OBS cutting the old transition on an interrupt.
			if (stop_at - st.start_ns > 50000000 || !st.active) {
				settle();
				// Every sound is due by the end, so one still waiting means the run was cut short
				// (the destination clicked again, a cut): it would play over B.
				events.clear();
			}
		}
		std::vector<Event> due, keep;
		for (Event &ev : events)
			(now >= ev.at ? due : keep).push_back(std::move(ev));
		events = std::move(keep);
		for (const Event &ev : due)
			play_due(ev.which, (double)(now - ev.at) / 1e9);

		std::vector<std::string> names;
		for (auto &kv : fades)
			names.push_back(kv.first);
		for (const std::string &name : names) {
			auto it = fades.find(name);
			if (it == fades.end())
				continue;
			Fade f = it->second;
			double x = (double)(now - f.t0) / 1e9 / f.dur;
			if (x < 0)
				continue;
			x = std::min(x, 1.0);
			double k = (f.to > f.from && !f.even) ? 1 - std::pow(1 - x, 3)
							     : (x < 0.5 ? 4 * x * x * x : 1 - std::pow(-2 * x + 2, 3) / 2);
			write_opacity(name, f.from + (f.to - f.from) * k);
			if (x >= 1) {
				if (f.after)
					fade(name, f.after->to, f.after->t0, f.after->dur);
				else
					fades.erase(name);
			}
		}
		busy = st.active || !fades.empty() || !events.empty();
		// (after the store: a stop from the audio thread sets stop_pending before busy, so one that
		// lands between the two is seen here instead of lost)
		if (stop_pending.load())
			busy = true;
	}

	// ------------------------------------------------------------ drawing

	void draw(gs_texture_t *a, gs_texture_t *b, uint32_t cx, uint32_t cy)
	{
		if (!effect)
			return;
		Timeline t;
		{
			std::lock_guard<std::mutex> l(tlm);
			t = tl;
		}
		const uint64_t f = obs_get_video_frame_time();
		const double e = t.offset + ((int64_t)f > t.start_ns ? (double)((int64_t)f - t.start_ns) / 1e9 : 0);

		// Which wave runs, and what the cells and the gaps between them show.
		gs_texture_t *plain = nullptr;
		bool reveal = false, under_b = false;
		double wt = 0;
		int content = 0; // 0 the menu gradient, 1 A, 2 B
		if (t.mode == 3) {
			plain = e < t.ui_out ? a : b;
		} else if (t.mode == 2) {
			if (e < t.ui_out)
				plain = a;
			else if (e >= t.ui_out + WAVE)
				plain = b;
			reveal = true;
			wt = e - t.ui_out;
			content = 1;
			under_b = true;
		} else if (t.mode == 1) {
			if (e >= WAVE)
				plain = b;
			wt = e;
			content = 2;
		} else {
			if (e >= REVEAL_AT + WAVE)
				plain = b;
			reveal = e >= REVEAL_AT;
			wt = reveal ? e - REVEAL_AT : std::min(e, WAVE);
			under_b = reveal;
		}

		const bool prev = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(true);
		const float linear_in = gs_get_color_space() == GS_CS_SRGB ? 0.0f : 1.0f;
		auto param = [&](const char *n) { return gs_effect_get_param_by_name(effect, n); };
		gs_effect_set_texture(param("image_a"), plain ? plain : a);
		gs_effect_set_texture(param("image_b"), b);
		gs_effect_set_float(param("u_linear_in"), linear_in);
		if (plain) {
			while (gs_effect_loop(effect, "Plain"))
				gs_draw_sprite(nullptr, 0, cx, cy);
		} else {
			// The lattice frame: the backdrop's drift at this frame (hex.hpp), scaled like the backdrop.
			const Drift dp = drift_at(clock_at(f));
			const double unit = view_k(cx, cy) * dp.scale;
			const double reach = std::hypot(cx * 0.5, cy * 0.5) + 48.0 * unit;
			vec2 v;
			vec2_set(&v, (float)cx, (float)cy);
			gs_effect_set_vec2(param("u_size"), &v);
			gs_effect_set_float(param("u_reveal"), reveal ? 1.0f : 0.0f);
			gs_effect_set_float(param("u_t"), (float)wt);
			gs_effect_set_float(param("u_content"), (float)content);
			gs_effect_set_float(param("u_under_b"), under_b ? 1.0f : 0.0f);
			vec2_set(&v, (float)std::cos(dp.angle), (float)std::sin(dp.angle));
			gs_effect_set_vec2(param("u_dir"), &v);
			gs_effect_set_float(param("u_unit"), (float)unit);
			gs_effect_set_float(param("u_reach"), (float)reach);
			gs_effect_set_float(param("u_palette"), t.crimson ? 1.0f : 0.0f);
			gs_effect_set_float(param("u_glow"), (float)t.glow);
			while (gs_effect_loop(effect, "Wave"))
				gs_draw_sprite(nullptr, 0, cx, cy);
		}
		gs_enable_framebuffer_srgb(prev);
	}

	// ------------------------------------------------------------ quiet sound sources

	// The sound sources ("... SFX ...": transitions, alerts) sit in every scene, so OBS would play each
	// file once whenever they go live: on start-up and on switching scene collection. They're set to
	// "Restart playback when source becomes active", and this stops them right after that restart and
	// right after creation, so they only ever play when restarted on purpose.
	static void quiet_sfx(void *, calldata_t *cd)
	{
		obs_source_t *src = (obs_source_t *)calldata_ptr(cd, "source");
		if (!src || strcmp(obs_source_get_unversioned_id(src), "ffmpeg_source") != 0)
			return;
		const char *name = obs_source_get_name(src);
		if (name && strstr(name, "SFX"))
			obs_source_media_stop(src);
	}

	static void quiet_sfx_hook(bool on)
	{
		static std::mutex m;
		static int users = 0;
		std::lock_guard<std::mutex> l(m);
		signal_handler_t *sh = obs_get_signal_handler();
		if (on && users++ == 0) {
			signal_handler_connect(sh, "source_create", quiet_sfx, nullptr);
			signal_handler_connect(sh, "source_activate", quiet_sfx, nullptr);
		} else if (!on && --users == 0) {
			signal_handler_disconnect(sh, "source_create", quiet_sfx, nullptr);
			signal_handler_disconnect(sh, "source_activate", quiet_sfx, nullptr);
		}
	}
};

// ---------------------------------------------------------------- properties

void add_sources(obs_property_t *list, const char *id)
{
	struct Ctx {
		obs_property_t *list;
		const char *id;
	} ctx{list, id};
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			auto *c = static_cast<Ctx *>(p);
			if (strcmp(obs_source_get_unversioned_id(s), c->id) == 0) {
				const char *n = obs_source_get_name(s);
				obs_property_list_add_string(c->list, n, n);
			}
			return true;
		},
		&ctx);
}

bool sounds_changed(obs_properties_t *p, obs_property_t *, obs_data_t *s)
{
	const std::string snd = obs_data_get_string(s, "sounds");
	obs_property_set_visible(obs_properties_get(p, "volume"), snd == "builtin");
	obs_property_set_visible(obs_properties_get(p, "monitor"), snd == "builtin");
	obs_property_set_visible(obs_properties_get(p, "sfx_cover"), snd == "sources");
	obs_property_set_visible(obs_properties_get(p, "sfx_reveal"), snd == "sources");
	return true;
}

obs_properties_t *properties()
{
	obs_properties_t *p = obs_properties_create();
	obs_properties_add_button(p, "page", "Backgrounds & Transitions settings", [](obs_properties_t *, obs_property_t *, void *) {
		st::open_settings("themes");
		return false;
	});
	obs_property_t *pal = obs_properties_add_list(p, "palette", "Palette", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(pal, "Onyx (teal, blue, violet)", "onyx");
	obs_property_list_add_string(pal, "Crimson (black and red)", "crimson");
	obs_properties_add_float_slider(p, "glow", "Glow outline strength", 0, 2, 0.01);
	obs_property_t *snd = obs_properties_add_list(p, "sounds", "Sound", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(snd, "Hex Wave's own sounds", "builtin");
	obs_property_list_add_string(snd, "My own media sources", "sources");
	obs_property_list_add_string(snd, "None", "off");
	obs_property_set_modified_callback(snd, sounds_changed);
	obs_properties_add_int_slider(p, "volume", "Volume (%)", 0, 200, 1);
	obs_properties_add_bool(p, "monitor", "Hear it in your headphones too");
	obs_property_t *sc = obs_properties_add_list(p, "sfx_cover", "Cover sound (media source)", OBS_COMBO_TYPE_EDITABLE,
						     OBS_COMBO_FORMAT_STRING);
	obs_property_t *sr = obs_properties_add_list(p, "sfx_reveal", "Reveal sound (media source)", OBS_COMBO_TYPE_EDITABLE,
						     OBS_COMBO_FORMAT_STRING);
	add_sources(sc, "ffmpeg_source");
	add_sources(sr, "ffmpeg_source");
	obs_properties_add_float_slider(p, "ui_out", "UI fade-out (s)", 0, 2, 0.01);
	obs_properties_add_float_slider(p, "ui_in", "UI fade-in (s)", 0.05, 2, 0.01);
	obs_property_t *bd = obs_properties_add_list(p, "backdrop", "Backdrop (makes a scene a menu scene)",
						     OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(bd, "Any Sintools Hex Backdrop", "");
	add_sources(bd, BACKDROP_ID);
	obs_properties_add_text(p, "overlays", "Also never fade (source names, comma separated)", OBS_TEXT_DEFAULT);
	obs_properties_add_text(p, "about",
				"A scene holding a Sintools Hex Backdrop is a menu scene: everything stacked above the "
				"backdrop is its UI, faded (or inked, with Sintools Ink Reveal) out and in around the hexes. "
				"Alerts and sources with no picture are never faded.",
				OBS_TEXT_INFO);
	return p;
}

void defaults(obs_data_t *s)
{
	const themes::Look lk = themes::look(); // (what the settings page set)
	obs_data_set_default_string(s, "palette", lk.palette.c_str());
	obs_data_set_default_double(s, "glow", lk.glow);
	obs_data_set_default_string(s, "backdrop", "");
	obs_data_set_default_string(s, "sounds", lk.sound ? "builtin" : "off");
	obs_data_set_default_int(s, "volume", lk.volume);
	obs_data_set_default_bool(s, "monitor", lk.monitor);
	obs_data_set_default_string(s, "sfx_cover", "");
	obs_data_set_default_string(s, "sfx_reveal", "");
	obs_data_set_default_double(s, "ui_out", lk.ui_out);
	obs_data_set_default_double(s, "ui_in", lk.ui_in);
	obs_data_set_default_string(s, "overlays", "");
}

float mix_a(void *, float t)
{
	return 1.0f - t;
}
float mix_b(void *, float t)
{
	return t;
}

} // namespace

void register_sources()
{
	register_backdrop();

	obs_source_info si = {};
	si.id = ID;
	si.type = OBS_SOURCE_TYPE_TRANSITION;
	si.get_name = [](void *) { return "Sintools Hex Wave"; };
	si.create = [](obs_data_t *s, obs_source_t *src) -> void * {
		auto *w = new Wave(src, s);
		if (!w->effect) {
			delete w;
			return nullptr;
		}
		return w;
	};
	si.destroy = [](void *d) { delete static_cast<Wave *>(d); };
	si.update = [](void *d, obs_data_t *s) { static_cast<Wave *>(d)->update(s); };
	si.get_defaults = defaults;
	si.get_properties = [](void *) { return properties(); };
	si.video_tick = [](void *d, float) { static_cast<Wave *>(d)->tick(); };
	si.video_render = [](void *d, gs_effect_t *) {
		auto *w = static_cast<Wave *>(d);
		const bool previous = gs_set_linear_srgb(true);
		obs_transition_video_render(w->source, [](void *p, gs_texture_t *a, gs_texture_t *b, float, uint32_t cx,
							  uint32_t cy) { static_cast<Wave *>(p)->draw(a, b, cx, cy); });
		gs_set_linear_srgb(previous);
	};
	si.audio_render = [](void *d, uint64_t *ts_out, obs_source_audio_mix *audio, uint32_t mixers, size_t channels,
			     size_t sample_rate) {
		return obs_transition_audio_render(static_cast<Wave *>(d)->source, ts_out, audio, mixers, channels,
						   sample_rate, mix_a, mix_b);
	};
	si.video_get_color_space = [](void *d, size_t count, const gs_color_space *preferred) {
		const gs_color_space ts = obs_transition_video_get_color_space(static_cast<Wave *>(d)->source);
		gs_color_space space = ts;
		for (size_t i = 0; i < count; ++i) {
			space = preferred[i];
			if (space == ts)
				break;
		}
		return space;
	};
	obs_register_source(&si);
}

} // namespace hex
