#include "targets.hpp"
#include "net.hpp"
#include "secret.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <QMetaObject>
#include <QObject>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <utility>

namespace ms {

enum Sig { SIG_START, SIG_STOP, SIG_RECONNECT, SIG_RECONNECTED };

static constexpr int RETRY_MAX_SEC = 60;  // our retries (after libobs's own reconnects) wait at most this
static constexpr int STOP_GRACE_SEC = 20; // a graceful stop that hasn't finished after delay + this is forced

Manager &Manager::get()
{
	static Manager m;
	return m;
}

const char *state_text(State s)
{
	switch (s) {
	case State::Off:
		return "Off";
	case State::Starting:
		return "Connecting";
	case State::Live:
		return "Live";
	case State::Reconnecting:
		return "Reconnecting";
	case State::Waiting:
		return "Retrying soon";
	case State::Stopping:
		return "Stopping";
	case State::Failed:
		return "Failed";
	}
	return "";
}

static bool contains(const std::string &s, const char *needle)
{
	return s.find(needle) != std::string::npos;
}

// Kick (Amazon IVS) and Twitch's single-track ingest take H.264 only.
static bool needs_h264(const std::string &server)
{
	return contains(server, "kick") || contains(server, "live-video.net") || contains(server, "twitch.tv");
}

static bool codec_ok(const Target &t, const char *codec)
{
	return codec && (!needs_h264(t.server) || strcmp(codec, "h264") == 0);
}

// Amazon IVS (Kick's ingest) ends a stream that has B-frames: it connects, then the server closes
// it after 10-15 s, every time.
static bool no_bframes(const Target &t)
{
	return contains(t.server, "kick") || contains(t.server, "live-video.net");
}

// Whether an encoder makes B-frames. AMF and NVENC call the setting "bf", QSV "bframes"; x264
// makes them unless its options say bframes=0. (An encoder's settings hold its defaults too.)
static bool has_bframes(obs_encoder_t *e)
{
	if (!e)
		return false;
	OBSDataAutoRelease s = obs_encoder_get_settings(e);
	if (strcmp(obs_encoder_get_id(e), "obs_x264") == 0) {
		std::string opts = obs_data_get_string(s, "x264opts");
		return opts.find("bframes=0") == std::string::npos;
	}
	return obs_data_get_int(s, "bf") > 0 || obs_data_get_int(s, "bframes") > 0;
}

// Whether a destination can take an encoder's packets as they are.
static bool encoder_ok(const Target &t, obs_encoder_t *e)
{
	return codec_ok(t, obs_encoder_get_codec(e)) && !(no_bframes(t) && has_bframes(e));
}

// The fallback encoders make no B-frames, so every platform takes them.
static void drop_bframes(const char *id, obs_data_t *s)
{
	if (strcmp(id, "obs_x264") == 0) {
		std::string opts = obs_data_get_string(s, "x264opts");
		obs_data_set_string(s, "x264opts", (opts.empty() ? "bframes=0" : opts + " bframes=0").c_str());
	} else {
		obs_data_set_int(s, "bf", 0);
		obs_data_set_int(s, "bframes", 0);
	}
}

// Failures that can pass by themselves (the network, the ingest server). A refused key, a bad URL
// or a codec the server won't take fail the same way every time, so they aren't retried.
static bool transient(int code)
{
	return code == OBS_OUTPUT_CONNECT_FAILED || code == OBS_OUTPUT_DISCONNECTED || code == OBS_OUTPUT_ERROR;
}

static bool reconnect_enabled()
{
	config_t *pc = obs_frontend_get_profile_config();
	return !pc || config_get_bool(pc, "Output", "Reconnect");
}

static std::string config_file()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	char *p = obs_module_config_path("targets.json");
	std::string s = p ? p : "";
	bfree(p);
	return s;
}

// OBS's own streaming output, or null while OBS is still loading or already closing (asking
// then crashes OBS: see frontend_ready).
static obs_output_t *main_output()
{
	return Manager::get().frontend_ready ? obs_frontend_get_streaming_output() : nullptr;
}

// When OBS's own stream is Enhanced Broadcasting, its encoders are a group, and a grouped encoder
// sends nothing until every encoder in its group has started. Its top track is shared only while
// OBS's stream is running (the group is up then); a destination started on it any other time
// would connect and then never send a frame.
static bool shareable(obs_output_t *main_out)
{
	bool grouped = main_out && obs_output_get_video_encoder2(main_out, 1);
	return !grouped || obs_output_active(main_out);
}

// OBS's stream audio encoder (advanced or simple output mode), for its type, settings and track.
static OBSEncoderAutoRelease stream_audio_ref()
{
	OBSEncoderAutoRelease a = obs_get_encoder_by_name("adv_stream_audio");
	if (!a)
		a = obs_get_encoder_by_name("simple_aac");
	return a;
}

// The audio track (mixer index) OBS's own stream sends.
static size_t stream_mixer()
{
	OBSEncoderAutoRelease a = stream_audio_ref();
	return a ? obs_encoder_get_mixer_index(a) : 0;
}

// The audio track a destination sends.
static size_t mixer_of(const Target &t)
{
	return t.audio_track >= 1 && t.audio_track <= MAX_AUDIO_MIXES ? (size_t)(t.audio_track - 1) : stream_mixer();
}

// Whether a destination sends another audio track than OBS's stream, so it can't take OBS's audio.
static bool own_track(const Target &t)
{
	return mixer_of(t) != stream_mixer();
}

void Manager::post(std::function<void()> fn, int delay_ms)
{
	if (!ctx)
		return;
	if (delay_ms > 0)
		QTimer::singleShot(delay_ms, ctx, std::move(fn));
	else
		QMetaObject::invokeMethod(ctx, std::move(fn), Qt::QueuedConnection);
}

// ---------------------------------------------------------------------------------------------
// Settings

void Manager::load()
{
	if (!ctx)
		ctx = new QObject();
	OBSDataAutoRelease d = obs_data_create_from_json_file_safe(config_file().c_str(), "bak");
	if (!d)
		return;
	OBSDataArrayAutoRelease arr = obs_data_get_array(d, "targets");
	size_t n = obs_data_array_count(arr);
	for (size_t i = 0; i < n; i++) {
		OBSDataAutoRelease o = obs_data_array_item(arr, i);
		auto t = std::make_unique<Target>();
		t->id = next_id++;
		t->name = obs_data_get_string(o, "name");
		t->server = obs_data_get_string(o, "server");
		t->key = unprotect(obs_data_get_string(o, "key_dpapi"));
		obs_data_set_default_bool(o, "with_main", true);
		t->with_main = obs_data_get_bool(o, "with_main");
		t->multitrack = obs_data_get_bool(o, "multitrack");
		t->mt_max_tracks = (int)obs_data_get_int(o, "mt_max_tracks");
		t->mt_max_kbps = (int)obs_data_get_int(o, "mt_max_kbps");
		t->audio_track = std::clamp((int)obs_data_get_int(o, "audio_track"), 0, MAX_AUDIO_MIXES);
		targets.push_back(std::move(t));
	}
	hk_start_data = obs_data_get_array(d, "hotkey_start");
	hk_stop_data = obs_data_get_array(d, "hotkey_stop");
}

void Manager::save()
{
	OBSDataAutoRelease d = obs_data_create();
	OBSDataArrayAutoRelease arr = obs_data_array_create();
	for (auto &t : targets) {
		OBSDataAutoRelease o = obs_data_create();
		obs_data_set_string(o, "name", t->name.c_str());
		obs_data_set_string(o, "server", t->server.c_str());
		obs_data_set_string(o, "key_dpapi", protect(t->key).c_str());
		obs_data_set_bool(o, "with_main", t->with_main);
		obs_data_set_bool(o, "multitrack", t->multitrack);
		obs_data_set_int(o, "mt_max_tracks", t->mt_max_tracks);
		obs_data_set_int(o, "mt_max_kbps", t->mt_max_kbps);
		obs_data_set_int(o, "audio_track", t->audio_track);
		obs_data_array_push_back(arr, o);
	}
	obs_data_set_array(d, "targets", arr);
	if (hk_start != OBS_INVALID_HOTKEY_ID) {
		OBSDataArrayAutoRelease a = obs_hotkey_save(hk_start);
		OBSDataArrayAutoRelease b = obs_hotkey_save(hk_stop);
		obs_data_set_array(d, "hotkey_start", a);
		obs_data_set_array(d, "hotkey_stop", b);
	}
	obs_data_save_json_safe(d, config_file().c_str(), "tmp", "bak");
}

void Manager::register_hotkeys()
{
	// Hotkeys fire on OBS's hotkey thread; the work goes to the UI thread.
	auto on_start = [](void *, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
		if (pressed)
			Manager::get().post([] { Manager::get().start_all(); });
	};
	auto on_stop = [](void *, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
		if (pressed)
			Manager::get().post([] { Manager::get().stop_all(); });
	};
	hk_start = obs_hotkey_register_frontend("multistream.start_all", "Multistream: start all destinations",
						on_start, nullptr);
	hk_stop = obs_hotkey_register_frontend("multistream.stop_all", "Multistream: stop all destinations", on_stop,
					       nullptr);
	if (hk_start_data)
		obs_hotkey_load(hk_start, hk_start_data);
	if (hk_stop_data)
		obs_hotkey_load(hk_stop, hk_stop_data);
	hk_start_data = nullptr;
	hk_stop_data = nullptr;
}

// OBS is closing (or the module unloading). Every output is force-stopped and destroyed before
// this returns, so none outlives obs_shutdown. They close in parallel: destroying an RTMP output
// joins its threads, and one stuck in a TCP connect can take many seconds, so closing them one by
// one would add those up.
void Manager::shutdown()
{
	if (exiting)
		return;
	exiting = true;
	frontend_ready = false;
	on_list = nullptr;
	on_state = nullptr;

	if (hk_start != OBS_INVALID_HOTKEY_ID) {
		save(); // keeps hotkey bindings changed since the last edit
		obs_hotkey_unregister(hk_start);
		obs_hotkey_unregister(hk_stop);
		hk_start = hk_stop = OBS_INVALID_HOTKEY_ID;
	}

	// A track request still waiting on Twitch ends now rather than at its timeout. (OBS is
	// closing: the other requests would be ended right after this anyway.)
	if (!fetchers.empty()) {
		st::net_abort();
		for (auto &f : fetchers)
			if (f.second.joinable())
				f.second.join();
		fetchers.clear();
	}

	std::vector<std::thread> closers;
	for (auto &t : targets) {
		obs_output_t *o = t->output ? obs_output_get_ref(t->output) : nullptr;
		obs_encoder_group_t *g = o ? std::exchange(t->mt_group, nullptr) : nullptr;
		release(*t); // signals off first, so nothing more is posted
		t->state = State::Off;
		t->want_live = false;
		t->fetch = 0;
		if (o)
			closers.emplace_back([o, g] {
				obs_output_force_stop(o);
				obs_output_release(o);
				obs_encoder_group_destroy(g);
			});
	}
	for (auto &c : closers)
		c.join();
	for (auto &r : reapers)
		r.join();
	reapers.clear();
	if (!closers.empty())
		obs_log(LOG_INFO, "closed %zu destination(s) on exit", closers.size());

	fb_video = nullptr;
	fb_audio = nullptr;
	for (auto &w : tr_audio)
		w = nullptr;
	// Drops queued signal posts and scheduled retries that haven't run.
	delete ctx;
	ctx = nullptr;
}

// ---------------------------------------------------------------------------------------------
// The list

Target &Manager::add()
{
	auto t = std::make_unique<Target>();
	t->id = next_id++;
	targets.push_back(std::move(t));
	return *targets.back();
}

void Manager::remove(uint64_t id)
{
	for (auto it = targets.begin(); it != targets.end(); ++it) {
		if ((*it)->id != id)
			continue;
		drop_now(**it, false);
		targets.erase(it);
		save();
		if (on_list)
			on_list();
		return;
	}
}

Target *Manager::find(uint64_t id)
{
	for (auto &t : targets)
		if (t->id == id)
			return t.get();
	return nullptr;
}

Target *Manager::find_run(uint64_t run)
{
	for (auto &t : targets)
		if (t->run == run && t->output)
			return t.get();
	return nullptr;
}

void Manager::edited(Target &)
{
	save();
	if (on_list)
		on_list();
}

void Manager::changed(Target &t)
{
	if (on_state)
		on_state(t);
}

bool Manager::any_active() const
{
	for (auto &t : targets)
		if (t->active())
			return true;
	return false;
}

// ---------------------------------------------------------------------------------------------
// OBS's own stream

MainInfo Manager::main_info() const
{
	MainInfo m;
	m.live = frontend_ready && obs_frontend_streaming_active();
	if (obs_service_t *svc = frontend_ready ? obs_frontend_get_streaming_service() : nullptr) {
		const char *url = obs_service_get_connect_info(svc, OBS_SERVICE_CONNECT_INFO_SERVER_URL);
		m.configured = url && *url;
	}
	OBSOutputAutoRelease out = main_output();
	obs_encoder_t *v = out ? obs_output_get_video_encoder(out) : nullptr;
	obs_encoder_t *a = out ? obs_output_get_audio_encoder(out, 0) : nullptr;
	for (size_t i = 0; out && i < MAX_OUTPUT_VIDEO_ENCODERS; i++)
		if (obs_output_get_video_encoder2(out, i))
			m.tracks++;
	if (v && a && obs_encoder_video(v)) {
		m.ready = true;
		const char *name = obs_encoder_get_display_name(obs_encoder_get_id(v));
		m.encoder = name ? name : obs_encoder_get_id(v);
		const char *codec = obs_encoder_get_codec(v);
		m.codec = codec ? codec : "";
		OBSDataAutoRelease s = obs_encoder_get_settings(v);
		m.bitrate = (int)obs_data_get_int(s, "bitrate");
	}
	return m;
}

void Manager::main_started()
{
	OBSOutputAutoRelease main_out = main_output();
	obs_encoder_t *mv = main_out ? obs_output_get_video_encoder(main_out) : nullptr;
	obs_encoder_t *ma = main_out ? obs_output_get_audio_encoder(main_out, 0) : nullptr;
	bool ready = mv && ma && obs_encoder_video(mv) && obs_encoder_audio(ma) && shareable(main_out);

	for (auto &tp : targets) {
		Target &t = *tp;
		if (t.state == State::Waiting) {
			// OBS's stream just came up: try again now rather than at the end of the wait.
			t.retry_token++;
			t.retries = 0;
			t.state = State::Off;
			launch(t);
			continue;
		}
		if (!t.active()) {
			if (t.with_main)
				start(t);
			continue;
		}
		// Live on encoders that aren't OBS's current ones: its own (started before OBS's stream
		// had ever been live), or OBS's from before OBS rebuilt them (settings or profile changed
		// while this stayed live). Both are a second encode, and a second GPU encoder session,
		// for the rest of the stream. Moving it onto OBS's costs that platform a few seconds'
		// reconnect, once.
		// Only a live one: its socket closes at once. One still connecting or reconnecting
		// would have to wait for the connect thread, so it's left as it is.
		if (!ready || !t.output || t.state != State::Live || t.mt_live)
			continue; // (one sending its own tracks keeps them)
		if (obs_output_get_video_encoder(t.output) == mv &&
		    (own_track(t) || obs_output_get_audio_encoder(t.output, 0) == ma))
			continue;
		if (!encoder_ok(t, mv))
			continue; // it has its own because the platform needs a codec OBS's isn't, or no B-frames
		obs_log(LOG_INFO, "'%s': moving onto OBS's stream encoders", t.name.c_str());
		drop_now(t, true); // the old connection is gone before the new one starts
		t.state = State::Off;
		launch(t);
	}
}

void Manager::main_stopping()
{
	for (auto &t : targets)
		if (t->with_main && t->active())
			stop(*t);
}

void Manager::start_all()
{
	for (auto &t : targets)
		if (!t->active() || t->state == State::Waiting)
			start(*t);
}

void Manager::stop_all()
{
	for (auto &t : targets)
		if (t->active())
			stop(*t);
}

// ---------------------------------------------------------------------------------------------
// Encoders

// Prefers OBS's own stream encoders: the extra output gets the exact packets OBS already made, so a
// destination costs one socket and no encoding. libobs refcounts encoders per output, so they stay
// valid for as long as this output uses them, even if OBS stops its stream or rebuilds its encoders
// meanwhile (main_started() moves the output back onto OBS's current ones).
bool Manager::setup_encoders(Target &t, std::string &err)
{
	OBSOutputAutoRelease main_out = main_output();
	obs_encoder_t *mv = main_out ? obs_output_get_video_encoder(main_out) : nullptr;
	obs_encoder_t *ma = main_out ? obs_output_get_audio_encoder(main_out, 0) : nullptr;

	if (mv && ma && !shareable(main_out)) {
		t.enc_note = "OBS's Enhanced Broadcasting tracks can only be shared while its stream is live";
	} else if (mv && ma && obs_encoder_video(mv) && obs_encoder_audio(ma)) {
		const char *c = obs_encoder_get_codec(mv);
		if (encoder_ok(t, mv)) {
			t.shared = true;
			t.codec = c;
			t.enc_note.clear();
			obs_output_set_video_encoder(t.output, mv);
			if (own_track(t))
				return track_audio(t, err); // OBS's video, its own track's sound
			obs_output_set_audio_encoder(t.output, ma, 0);
			return true;
		}
		if (codec_ok(t, c))
			t.enc_note = "this platform drops streams with B-frames, and OBS's stream has them";
		else
			t.enc_note = std::string("this platform takes H.264 only, and OBS's stream is ") + (c ? c : "?");
	} else {
		t.enc_note = "OBS's stream hasn't been live yet, so there's nothing to share";
	}
	return own_encoders(t, nullptr, err);
}

// A copy of an encoder's settings (what's set, not the defaults). An encoder keeps the settings
// object it's made with, so one made with OBS's own would share it: the changes own_encoders() makes
// would be OBS's stream encoder's too, and OBS's changes this one's.
static obs_data_t *settings_copy(obs_encoder_t *e)
{
	obs_data_t *d = obs_data_create();
	if (e) {
		OBSDataAutoRelease s = obs_encoder_get_settings(e);
		obs_data_apply(d, s);
	}
	return d;
}

// The fallback pair: one for every destination that can't share OBS's. force_id makes a new pair
// of that encoder (x264, when a GPU encoder couldn't open).
bool Manager::own_encoders(Target &t, const char *force_id, std::string &err)
{
	t.shared = false;
	t.own_video = nullptr;
	t.own_audio = nullptr;

	if (!force_id) {
		OBSEncoderAutoRelease v = obs_weak_encoder_get_encoder(fb_video);
		OBSEncoderAutoRelease a = obs_weak_encoder_get_encoder(fb_audio);
		if (v && a && codec_ok(t, obs_encoder_get_codec(v))) {
			t.own_video = std::move(v);
			t.own_audio = std::move(a);
		}
	}

	if (!t.own_video) {
		// OBS creates its stream encoders when the profile loads (advanced output mode gives them
		// their settings then), so copy their type and settings.
		OBSOutputAutoRelease main_out = main_output();
		obs_encoder_t *mv = main_out ? obs_output_get_video_encoder(main_out) : nullptr;
		OBSEncoderAutoRelease ref_v = obs_get_encoder_by_name("advanced_video_stream");
		if (!ref_v)
			ref_v = obs_get_encoder_by_name("simple_video_stream");
		OBSEncoderAutoRelease ref_a = stream_audio_ref();

		const char *vid = force_id ? force_id : ref_v ? obs_encoder_get_id(ref_v) : nullptr;
		if (!vid || !codec_ok(t, obs_get_encoder_codec(vid))) {
			static const char *pref[] = {"obs_nvenc_h264_tex", "jim_nvenc", "h264_texture_amf",
						     "obs_qsv11_v2", "obs_x264"};
			vid = nullptr;
			for (const char *id : pref)
				if (obs_get_encoder_codec(id)) {
					vid = id;
					break;
				}
			if (!vid) {
				err = "No H.264 encoder found.";
				return false;
			}
		}
		bool same = ref_v && strcmp(obs_encoder_get_id(ref_v), vid) == 0;
		OBSDataAutoRelease vs = settings_copy(same ? ref_v.Get() : nullptr);
		if (obs_data_get_int(vs, "bitrate") <= 0 || !obs_data_has_user_value(vs, "bitrate")) {
			int br = 0;
			if (mv) {
				OBSDataAutoRelease ms = obs_encoder_get_settings(mv);
				br = (int)obs_data_get_int(ms, "bitrate");
			}
			config_t *pc = obs_frontend_get_profile_config();
			if (br <= 0 && pc)
				br = (int)config_get_int(pc, "SimpleOutput", "VBitrate");
			obs_data_set_int(vs, "bitrate", br > 0 ? br : 6000);
		}
		if (!obs_data_has_user_value(vs, "rate_control"))
			obs_data_set_string(vs, "rate_control", "CBR");
		if (obs_data_get_int(vs, "keyint_sec") <= 0)
			obs_data_set_int(vs, "keyint_sec", 2);
		if (strcmp(vid, "obs_x264") == 0 && !obs_data_has_user_value(vs, "preset"))
			obs_data_set_string(vs, "preset", "veryfast");
		drop_bframes(vid, vs);

		t.own_video = obs_video_encoder_create(vid, "multistream video", vs, nullptr);
		if (!t.own_video) {
			err = std::string("Couldn't create the ") + vid + " encoder.";
			return false;
		}
		obs_encoder_set_video(t.own_video, obs_get_video());
		if (ref_v && obs_encoder_scaling_enabled(ref_v))
			obs_encoder_set_scaled_size(t.own_video, obs_encoder_get_width(ref_v),
						    obs_encoder_get_height(ref_v));

		const char *aid = ref_a ? obs_encoder_get_id(ref_a) : "ffmpeg_aac";
		OBSDataAutoRelease as = settings_copy(ref_a);
		if (obs_data_get_int(as, "bitrate") <= 0)
			obs_data_set_int(as, "bitrate", 160);
		size_t mixer = ref_a ? obs_encoder_get_mixer_index(ref_a) : 0;
		t.own_audio = obs_audio_encoder_create(aid, "multistream audio", as, mixer, nullptr);
		if (!t.own_audio) {
			t.own_video = nullptr;
			err = std::string("Couldn't create the ") + aid + " encoder.";
			return false;
		}
		obs_encoder_set_audio(t.own_audio, obs_get_audio());

		fb_video = obs_encoder_get_weak_encoder(t.own_video);
		fb_audio = obs_encoder_get_weak_encoder(t.own_audio);
	}

	const char *c = obs_encoder_get_codec(t.own_video);
	t.codec = c ? c : "";
	obs_output_set_video_encoder(t.output, t.own_video);
	if (own_track(t))
		return track_audio(t, err);
	obs_output_set_audio_encoder(t.output, t.own_audio, 0);
	return true;
}

// The sound of a destination that sends another track than OBS's stream: an audio encoder of OBS's
// stream audio type and settings on that track. Audio is a light CPU encode, and every destination
// on the same track shares one, so the video can still be OBS's own packets.
bool Manager::track_audio(Target &t, std::string &err)
{
	size_t mixer = mixer_of(t);
	OBSEncoderAutoRelease a = obs_weak_encoder_get_encoder(tr_audio[mixer]);
	if (!a) {
		OBSEncoderAutoRelease ref_a = stream_audio_ref();
		const char *aid = ref_a ? obs_encoder_get_id(ref_a) : "ffmpeg_aac";
		OBSDataAutoRelease as = settings_copy(ref_a);
		if (obs_data_get_int(as, "bitrate") <= 0)
			obs_data_set_int(as, "bitrate", 160);
		std::string name = "multistream audio track " + std::to_string(mixer + 1);
		a = obs_audio_encoder_create(aid, name.c_str(), as, mixer, nullptr);
		if (!a) {
			err = std::string("Couldn't create the ") + aid + " encoder for audio track " +
			      std::to_string(mixer + 1) + ".";
			return false;
		}
		obs_encoder_set_audio(a, obs_get_audio());
		tr_audio[mixer] = obs_encoder_get_weak_encoder(a);
	}
	t.own_audio = std::move(a);
	obs_output_set_audio_encoder(t.output, t.own_audio, 0);
	return true;
}

// The platform's tracks, as OBS makes them for its own Enhanced Broadcasting stream
// (MultitrackVideoOutput.cpp): one encoder per quality, of the type and settings the platform
// asked for, scaled from OBS's canvas, all in one group so they start on the same frame and their
// keyframes line up. They're new for every run: a group can't take encoders once it has started.
bool Manager::mt_encoders(Target &t, const mt::Config &c, std::string &err)
{
	obs_video_info ovi = {};
	obs_get_video_info(&ovi);

	t.mt_group = obs_encoder_group_create();
	if (!t.mt_group) {
		err = "Couldn't group the track encoders.";
		return false;
	}
	for (size_t i = 0; i < c.video.size(); i++) {
		const mt::Video &v = c.video[i];
		if (!obs_get_encoder_codec(v.type.c_str())) {
			err = "Twitch asked for the " + v.type + " encoder, which this OBS doesn't have.";
			return false;
		}
		OBSDataAutoRelease s = obs_data_create_from_json(v.settings.c_str());
		if (!s)
			s = obs_data_create();
		obs_data_set_bool(s, "disable_scenecut", true);
		std::string name = "multistream: " + t.name + " track " + std::to_string(i);
		OBSEncoderAutoRelease e = obs_video_encoder_create(v.type.c_str(), name.c_str(), s, nullptr);
		if (!e) {
			err = "Couldn't create the " + v.type + " encoder for track " + std::to_string(i + 1) + ".";
			return false;
		}
		obs_encoder_set_video(e, obs_get_video());
		if (ovi.base_width < v.width || ovi.base_height < v.height)
			obs_log(LOG_WARNING, "'%s': track %zu (%ux%u) is bigger than the canvas (%ux%u)", t.name.c_str(),
				i, v.width, v.height, ovi.base_width, ovi.base_height);
		obs_encoder_set_scaled_size(e, v.width, v.height);
		obs_encoder_set_gpu_scale_type(e, v.scale);
		obs_encoder_set_preferred_video_format(e, v.format);
		obs_encoder_set_preferred_color_space(e, v.colorspace);
		obs_encoder_set_preferred_range(e, v.range);
		if (v.fps_num && v.fps_den && ovi.fps_num && ovi.fps_den &&
		    (ovi.fps_num != v.fps_num || ovi.fps_den != v.fps_den)) {
			uint64_t target = (uint64_t)v.fps_num * ovi.fps_den;
			uint64_t source = (uint64_t)ovi.fps_num * v.fps_den;
			uint32_t div = std::max<uint32_t>(1, (uint32_t)(source / target));
			if (div > 1)
				obs_encoder_set_frame_rate_divisor(e, div);
		}
		if (!obs_encoder_set_group(e, t.mt_group)) {
			err = "Couldn't group the track encoders.";
			return false;
		}
		obs_output_set_video_encoder2(t.output, e, i);
		t.mt_video.push_back(std::move(e));
	}

	// Audio: OBS's stream audio encoder type, the destination's track, the platform's settings.
	OBSEncoderAutoRelease ref_a = stream_audio_ref();
	const char *aid = ref_a ? obs_encoder_get_id(ref_a) : "ffmpeg_aac";
	size_t mixer = mixer_of(t);
	for (size_t i = 0; i < c.audio.size(); i++) {
		OBSDataAutoRelease s = obs_data_create_from_json(c.audio[i].settings.c_str());
		if (!s)
			s = obs_data_create();
		std::string name = "multistream: " + t.name + " audio " + std::to_string(i);
		OBSEncoderAutoRelease a = obs_audio_encoder_create(aid, name.c_str(), s, mixer, nullptr);
		if (!a) {
			err = std::string("Couldn't create the ") + aid + " audio encoder.";
			return false;
		}
		obs_encoder_set_audio(a, obs_get_audio());
		obs_output_set_audio_encoder(t.output, a, i);
		t.mt_audio.push_back(std::move(a));
	}

	const char *codec = obs_encoder_get_codec(t.mt_video.front());
	t.codec = codec ? codec : "";
	t.shared = false;
	t.enc_note.clear();
	t.mt_live = true;
	t.mt_desc = mt::describe(c);
	return true;
}

// ---------------------------------------------------------------------------------------------
// Start and stop

static void sig_cb(void *param, calldata_t *cd, int what)
{
	int code = what == SIG_STOP ? (int)calldata_int(cd, "code") : 0;
	Manager::get().post_signal((uint64_t)(uintptr_t)param, what, code);
}

void Manager::post_signal(uint64_t run, int what, int code)
{
	post([run, what, code] {
		Manager &m = Manager::get();
		if (m.exiting)
			return;
		Target *t = m.find_run(run);
		if (!t)
			return; // an output that has since been replaced or dropped
		switch (what) {
		case SIG_START:
			t->state = State::Live;
			t->live_since_ns = os_gettime_ns();
			t->last_bytes = 0;
			t->last_ns = 0;
			t->retries = 0;
			t->error.clear();
			break;
		case SIG_RECONNECT:
			t->state = State::Reconnecting; // libobs's own backoff (x1.5 each try, up to 15 min)
			break;
		case SIG_RECONNECTED:
			t->state = State::Live;
			break;
		case SIG_STOP:
			m.finished(*t, code);
			return;
		}
		m.changed(*t);
	});
}

static std::string stop_reason(int code, obs_output_t *out)
{
	const char *last = out ? obs_output_get_last_error(out) : nullptr;
	std::string r;
	switch (code) {
	case OBS_OUTPUT_BAD_PATH:
		r = "Bad server URL.";
		break;
	case OBS_OUTPUT_CONNECT_FAILED:
		r = "Couldn't connect to the server.";
		break;
	case OBS_OUTPUT_INVALID_STREAM:
		r = "The server refused the stream key.";
		break;
	case OBS_OUTPUT_DISCONNECTED:
		r = "Disconnected, and reconnecting didn't work.";
		break;
	case OBS_OUTPUT_UNSUPPORTED:
		r = "The server doesn't take this codec or format.";
		break;
	case OBS_OUTPUT_NO_SPACE:
	case OBS_OUTPUT_ENCODE_ERROR:
		r = "The encoder failed.";
		break;
	default:
		r = "Stopped with error " + std::to_string(code) + ".";
	}
	if (last && *last)
		r += std::string(" ") + last;
	return r;
}

void Manager::finished(Target &t, int code)
{
	bool requested = t.stop_requested;
	bool failed = code != OBS_OUTPUT_SUCCESS && !requested;
	std::string why = failed ? stop_reason(code, t.output) : std::string();
	release(t);
	t.error = why;
	if (failed && t.want_live && transient(code) && reconnect_enabled()) {
		obs_log(LOG_WARNING, "'%s' stopped: %s (retrying)", t.name.c_str(), why.c_str());
		schedule_retry(t);
		return;
	}
	if (failed)
		obs_log(LOG_WARNING, "'%s' stopped: %s", t.name.c_str(), why.c_str());
	else
		obs_log(LOG_INFO, "'%s' stopped", t.name.c_str());
	t.want_live = false;
	t.state = failed ? State::Failed : State::Off;
	changed(t);
}

// libobs only reconnects an output that was live; a first connect that fails, or a reconnect that
// ran out of tries, ends the output. A destination that's meant to be live keeps trying, doubling
// the wait each time (from OBS's retry delay, at least 2 s, up to 60 s, +-10% so several
// destinations don't hit the network in step), until it's live again or ended.
void Manager::schedule_retry(Target &t)
{
	config_t *pc = obs_frontend_get_profile_config();
	int base = std::max(2, pc ? (int)config_get_uint(pc, "Output", "RetryDelay") : 2);
	double sec = std::min((double)RETRY_MAX_SEC, base * std::pow(2.0, std::min(t.retries, 6)));
	sec *= 0.9 + 0.2 * (double)rand() / RAND_MAX;
	t.retries++;
	t.state = State::Waiting;
	t.retry_at_ns = os_gettime_ns() + (uint64_t)(sec * 1e9);
	uint64_t id = t.id, token = ++t.retry_token;
	post(
		[id, token] {
			Manager &m = Manager::get();
			Target *t = m.find(id);
			if (!t || m.exiting || t->state != State::Waiting || t->retry_token != token)
				return;
			t->state = State::Off;
			m.launch(*t);
		},
		(int)(sec * 1000));
	changed(t);
}

void Manager::release(Target &t)
{
	t.sig_start.Disconnect();
	t.sig_stop.Disconnect();
	t.sig_reconnect.Disconnect();
	t.sig_reconnected.Disconnect();
	t.output = nullptr;
	t.service = nullptr;
	t.own_video = nullptr;
	t.own_audio = nullptr;
	t.mt_video.clear();
	t.mt_audio.clear();
	// (callers that hand a still-running output to another thread take the group first, and
	// destroy it once that output is gone: see drop_now)
	obs_encoder_group_destroy(std::exchange(t.mt_group, nullptr));
	t.mt_live = false;
	t.kbps = 0;
	t.congestion = 0;
	t.stop_requested = false;
}

// Ends the output now, without waiting for its "stop": its signals are off at once, then it's
// force-stopped and destroyed (which joins its threads). wait: before this returns; otherwise on a
// reaper thread, so a connect that hangs can't freeze OBS's window. shutdown() joins the reapers.
void Manager::drop_now(Target &t, bool wait)
{
	t.retry_token++;
	t.fetch = 0; // a track request still out is forgotten (fetched() drops its answer)
	obs_output_t *out = t.output ? obs_output_get_ref(t.output) : nullptr;
	// The tracks' group outlives the output: an output still connecting starts its encoders from
	// its connect thread, and that must not find the group gone.
	obs_encoder_group_t *g = out ? std::exchange(t.mt_group, nullptr) : nullptr;
	release(t);
	if (!out)
		return;
	auto close = [out, g] {
		obs_output_force_stop(out);
		obs_output_release(out);
		obs_encoder_group_destroy(g);
	};
	if (wait)
		close();
	else
		reapers.emplace_back(close);
}

bool Manager::start(Target &t)
{
	if (exiting || !frontend_ready)
		return false;
	if (t.state == State::Waiting) {
		t.retry_token++; // started by hand while waiting: go now
		t.state = State::Off;
	}
	if (t.active())
		return true;
	t.want_live = true;
	t.retries = 0;
	return launch(t);
}

// Starts the output. A destination with Enhanced Broadcasting on first asks the platform for its
// tracks, on a worker thread (it's HTTP, up to 8 s); the target shows "Connecting" meanwhile, with
// no output yet (t.fetch). The answer comes back to fetched().
bool Manager::launch(Target &t)
{
	if (exiting)
		return false;
	if (t.output || t.fetch)
		return true;
	t.mt_note.clear();
	const char *url = t.multitrack ? mt::config_url(t.server) : nullptr;
	if (t.multitrack && !url)
		t.mt_note = "Enhanced Broadcasting is only for Twitch, so this streams one track";
	if (!url || t.key.empty())
		return open(t, nullptr);

	uint64_t id = t.id, f = next_fetch++;
	std::string body = mt::request_body(t.key, t.mt_max_tracks, t.mt_max_kbps);
	std::string key = t.key, server = t.server, u = url;
	t.fetch = f;
	t.error.clear();
	t.state = State::Starting;
	// (the answer is posted to the UI thread, which runs only after this returns, so the thread
	// is in the map by the time fetched() looks for it)
	fetchers.emplace(f, std::thread([id, f, u, body, key, server] {
		mt::Config c;
		std::string err;
		bool ok = mt::fetch(u, body, key, server, c, err);
		Manager::get().post([id, f, ok, c, err] { Manager::get().fetched(id, f, ok, c, err); });
	}));
	obs_log(LOG_INFO, "'%s': asking Twitch for its Enhanced Broadcasting tracks", t.name.c_str());
	changed(t);
	return true;
}

void Manager::fetched(uint64_t id, uint64_t f, bool ok, mt::Config c, std::string err)
{
	auto it = fetchers.find(f);
	if (it != fetchers.end()) {
		if (it->second.joinable())
			it->second.join(); // (it has just posted this and is ending)
		fetchers.erase(it);
	}
	if (exiting)
		return;
	Target *t = find(id);
	if (!t || t->fetch != f)
		return; // ended or removed while it asked
	t->fetch = 0;
	t->state = State::Off; // open() sets it again
	if (!ok) {
		// Never a reason to stay off the air: it goes out as one track, as it would without this.
		obs_log(LOG_WARNING, "'%s': no Enhanced Broadcasting (%s); streaming one track", t->name.c_str(),
			err.c_str());
		t->mt_note = err + ", so this run streams one track";
		open(*t, nullptr);
		return;
	}
	if (!c.warning.empty())
		obs_log(LOG_WARNING, "'%s': Twitch says: %s", t->name.c_str(), c.warning.c_str());
	open(*t, &c);
}

// mtc: the platform's tracks, or null for one track (OBS's encoders, or the fallback pair).
bool Manager::open(Target &t, const mt::Config *mtc)
{
	if (exiting)
		return false;
	if (t.output)
		return true;
	auto fail = [&](const std::string &why) {
		obs_log(LOG_WARNING, "'%s' didn't start: %s", t.name.c_str(), why.c_str());
		release(t);
		t.error = why;
		t.want_live = false;
		t.state = State::Failed;
		changed(t);
		return false;
	};
	if (t.server.empty())
		return fail("No server URL.");

	std::string base = "multistream: " + t.name;

	OBSDataAutoRelease ss = obs_data_create();
	obs_data_set_string(ss, "server", mtc ? mtc->server.c_str() : t.server.c_str());
	obs_data_set_string(ss, "key", mtc ? mtc->key.c_str() : t.key.c_str());
	obs_data_set_bool(ss, "use_auth", false);
	t.service = obs_service_create_private("rtmp_custom", base.c_str(), ss);
	if (!t.service)
		return fail("Couldn't create the service.");

	// rtmp(s):// -> rtmp_output, srt:// and rist:// -> the MPEG-TS output.
	const char *type = mtc ? "rtmp_output" : obs_service_get_preferred_output_type(t.service);
	if (!type)
		type = "rtmp_output";

	// The network settings follow OBS's (Settings > Advanced > Network).
	config_t *pc = obs_frontend_get_profile_config();
	OBSDataAutoRelease os = obs_data_create();
	if (pc) {
		obs_data_set_string(os, "bind_ip", config_get_string(pc, "Output", "BindIP"));
		obs_data_set_string(os, "ip_family", config_get_string(pc, "Output", "IPFamily"));
		obs_data_set_bool(os, "new_socket_loop_enabled", config_get_bool(pc, "Output", "NewSocketLoopEnable"));
		obs_data_set_bool(os, "low_latency_mode_enabled", config_get_bool(pc, "Output", "LowLatencyEnable"));
	}
	// Dynamic bitrate would turn a shared encoder down for every destination at once: off.
	obs_data_set_bool(os, "dyn_bitrate", false);

	t.output = obs_output_create(type, base.c_str(), os, nullptr);
	if (!t.output)
		return fail(std::string("Couldn't create a ") + type + " output.");

	std::string err;
	if (mtc && !mt_encoders(t, *mtc, err)) {
		obs_log(LOG_WARNING, "'%s': %s Streaming one track instead.", t.name.c_str(), err.c_str());
		release(t);
		t.mt_note = err + " So this run streams one track.";
		return open(t, nullptr);
	}
	if (!mtc && !setup_encoders(t, err))
		return fail(err);
	obs_output_set_service(t.output, t.service);

	// Reconnect and stream delay follow OBS's (Settings > Advanced), so every destination is
	// delayed alike.
	if (pc) {
		bool reconnect = config_get_bool(pc, "Output", "Reconnect");
		int retry_delay = (int)config_get_uint(pc, "Output", "RetryDelay");
		int max_retries = (int)config_get_uint(pc, "Output", "MaxRetries");
		obs_output_set_reconnect_settings(t.output, reconnect ? max_retries : 0, retry_delay);
		bool delay = config_get_bool(pc, "Output", "DelayEnable");
		uint32_t delay_sec = (uint32_t)config_get_int(pc, "Output", "DelaySec");
		bool preserve = config_get_bool(pc, "Output", "DelayPreserve");
		obs_output_set_delay(t.output, delay ? delay_sec : 0, preserve ? OBS_OUTPUT_DELAY_PRESERVE : 0);
	}

	t.run = next_run++;
	void *p = (void *)(uintptr_t)t.run;
	signal_handler_t *sh = obs_output_get_signal_handler(t.output);
	t.sig_start.Connect(sh, "start", [](void *d, calldata_t *cd) { sig_cb(d, cd, SIG_START); }, p);
	t.sig_stop.Connect(sh, "stop", [](void *d, calldata_t *cd) { sig_cb(d, cd, SIG_STOP); }, p);
	t.sig_reconnect.Connect(sh, "reconnect", [](void *d, calldata_t *cd) { sig_cb(d, cd, SIG_RECONNECT); }, p);
	t.sig_reconnected.Connect(sh, "reconnect_success",
				  [](void *d, calldata_t *cd) { sig_cb(d, cd, SIG_RECONNECTED); }, p);

	t.stop_requested = false;
	// The encoders open inside obs_output_start. A GPU encoder that can't (most often: the GPU
	// has no free encoder session, with OBS's stream, a recording and this all on it) makes the
	// start fail at once; then it tries again on x264, on the CPU.
	if (!obs_output_start(t.output)) {
		const char *last = obs_output_get_last_error(t.output);
		std::string why = last && *last ? last : "The output didn't start.";
		if (mtc) {
			// Most often a GPU without enough free encoder sessions for every track.
			obs_log(LOG_WARNING, "'%s': Twitch's tracks didn't start (%s); streaming one track instead",
				t.name.c_str(), why.c_str());
			release(t);
			t.mt_note = "Twitch's tracks didn't start (" + why +
				    "; not enough free GPU encoder sessions?), so this run streams one track";
			return open(t, nullptr);
		}
		obs_encoder_t *v = obs_output_get_video_encoder(t.output);
		std::string vid = v ? obs_encoder_get_id(v) : "";
		bool started = false;
		if (vid != "obs_x264" && obs_get_encoder_codec("obs_x264")) {
			obs_log(LOG_WARNING, "'%s': the %s encoder didn't open (%s); trying x264", t.name.c_str(),
				vid.c_str(), why.c_str());
			std::string err2;
			started = own_encoders(t, "obs_x264", err2) && obs_output_start(t.output);
			if (started)
				t.enc_note = "the GPU encoder couldn't open (no free session?), so x264 on the CPU";
		}
		if (!started)
			return fail(why);
	}
	t.error.clear();
	t.state = State::Starting;
	if (t.mt_live)
		obs_log(LOG_INFO, "'%s' starting (Enhanced Broadcasting: %s)", t.name.c_str(), t.mt_desc.c_str());
	else
		obs_log(LOG_INFO, "'%s' starting (%s, %s encoder %s%s%s)", t.name.c_str(), type,
			t.shared ? "OBS's" : "own", t.codec.c_str(), t.enc_note.empty() ? "" : ": ",
			t.enc_note.c_str());
	changed(t);
	return true;
}

void Manager::stop(Target &t)
{
	t.want_live = false;
	if (t.state == State::Waiting) {
		t.retry_token++;
		t.state = State::Off;
		t.error.clear();
		changed(t);
		return;
	}
	if (t.fetch) { // still asking Twitch for its tracks: nothing is connected yet
		t.fetch = 0;
		t.state = State::Off;
		t.error.clear();
		obs_log(LOG_INFO, "'%s' stopped", t.name.c_str());
		changed(t);
		return;
	}
	if (!t.output || t.state == State::Stopping)
		return;
	// Still connecting, or between reconnects: obs_output_stop ignores an output that isn't
	// active yet (it would go live anyway), and stopping one that's reconnecting can wait on its
	// connect thread. There's nothing to flush, so it's dropped on a reaper thread.
	if (t.state == State::Starting || t.state == State::Reconnecting) {
		drop_now(t, false);
		t.state = State::Off;
		t.error.clear();
		obs_log(LOG_INFO, "'%s' stopped", t.name.c_str());
		changed(t);
		return;
	}
	t.stop_requested = true;
	t.state = State::Stopping;
	changed(t);
	// "stop" arrives when it's done: after the stream delay when it keeps it. If it never does
	// (a hung socket), it's forced after the delay plus STOP_GRACE_SEC.
	uint32_t delay = obs_output_get_active_delay(t.output);
	uint64_t run = t.run;
	obs_output_stop(t.output);
	post(
		[run] {
			Manager &m = Manager::get();
			Target *t = m.find_run(run);
			if (!t || m.exiting || t->state != State::Stopping)
				return;
			obs_log(LOG_WARNING, "'%s' didn't stop in time; forcing it", t->name.c_str());
			m.drop_now(*t, false);
			t->state = State::Off;
			m.changed(*t);
		},
		(int)(delay + STOP_GRACE_SEC) * 1000);
}

void Manager::sample(Target &t)
{
	if (!t.output || t.state != State::Live && t.state != State::Reconnecting)
		return;
	uint64_t now = os_gettime_ns();
	uint64_t bytes = obs_output_get_total_bytes(t.output);
	if (t.last_ns && now > t.last_ns && bytes >= t.last_bytes)
		t.kbps = (double)(bytes - t.last_bytes) * 8.0 / ((double)(now - t.last_ns) / 1e6); // bits/ms = kb/s
	t.last_bytes = bytes;
	t.last_ns = now;
	t.dropped = obs_output_get_frames_dropped(t.output);
	t.frames = obs_output_get_total_frames(t.output);
	t.congestion = obs_output_get_congestion(t.output);
}

} // namespace ms
