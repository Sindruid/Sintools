#pragma once

#include <obs.hpp>

#include "multitrack.hpp"

class QObject;

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace ms {

// Waiting: the last try failed in a way worth retrying, and the next one is scheduled.
enum class State { Off, Starting, Live, Reconnecting, Waiting, Stopping, Failed };

// One place to stream to besides OBS's own stream (Kick, YouTube, ...).
// Everything here is touched on OBS's UI thread only; output signals are posted there.
struct Target {
	uint64_t id = 0; // this run's id for the target, for the dock's rows
	std::string name;
	std::string server;
	std::string key;
	bool with_main = true; // goes live and ends with OBS's own stream
	// Enhanced Broadcasting (multitrack.hpp): the platform picks the qualities and this PC encodes
	// each one. 0 = let the platform decide.
	bool multitrack = false;
	int mt_max_tracks = 0;
	int mt_max_kbps = 0;
	// Which of OBS's audio tracks it sends (1-6), or 0 for the same track as OBS's own stream. A
	// track without the music keeps the music off this platform (Settings → Output → Audio, and
	// each source's tracks in Advanced Audio Properties).
	int audio_track = 0;

	State state = State::Off;
	std::string error; // why it last failed, shown in the dock
	bool shared = true; // streaming the main stream's encoded packets (no encode of its own)
	std::string codec;
	std::string enc_note; // why it has its own encoder, when it does
	bool mt_live = false; // this run sends the platform's tracks
	std::string mt_desc;  // "1080p60 · 720p60 · 480p30, 9.5 Mb/s in all", while mt_live
	std::string mt_note;  // why this run went out as one track although multitrack is on
	uint64_t live_since_ns = 0;
	double kbps = 0;
	int dropped = 0, frames = 0;
	float congestion = 0;

	// Live objects, only while it's starting, live or stopping.
	OBSOutputAutoRelease output;
	OBSServiceAutoRelease service;
	OBSEncoderAutoRelease own_video, own_audio; // only when it couldn't share
	std::vector<OBSEncoderAutoRelease> mt_video, mt_audio; // the tracks, when mt_live
	obs_encoder_group_t *mt_group = nullptr; // starts the tracks together; new for every run
	uint64_t fetch = 0; // the config request in flight (Manager's fetch number), or 0
	OBSSignal sig_start, sig_stop, sig_reconnect, sig_reconnected;
	uint64_t run = 0; // which start the signals belong to
	uint64_t last_bytes = 0, last_ns = 0;
	bool stop_requested = false;
	bool want_live = false; // started and not ended: failures that can pass are retried
	int retries = 0;        // retries since it was last live
	uint64_t retry_at_ns = 0;
	uint64_t retry_token = 0; // invalidates a scheduled retry

	bool active() const { return state != State::Off && state != State::Failed; }
};

struct MainInfo {
	bool live = false;
	bool configured = false; // OBS's own stream has somewhere to go (Settings → Stream has a server)
	bool ready = false; // OBS's stream encoders are set up and can be shared
	std::string encoder; // "NVIDIA NVENC H.264"
	std::string codec;   // "h264"
	int bitrate = 0;
	int tracks = 0; // more than 1: OBS's own stream is Enhanced Broadcasting
};

class Manager {
public:
	static Manager &get();

	std::vector<std::unique_ptr<Target>> targets;

	// OBS's window and output handler exist (OBS_FRONTEND_EVENT_FINISHED_LOADING until EXIT).
	// Before that, obs_frontend_get_streaming_output() dereferences a null output handler and
	// crashes OBS, so nothing asks about OBS's stream until this is set.
	bool frontend_ready = false;

	// The dock listens. Both run on the UI thread.
	std::function<void()> on_list;          // targets added, removed or edited
	std::function<void(Target &)> on_state; // one target's state changed

	void load();
	void save();
	void register_hotkeys();
	void shutdown(); // OBS is exiting: force everything off, forget the dock

	Target &add();
	void remove(uint64_t id);
	Target *find(uint64_t id);
	void edited(Target &t);

	bool start(Target &t);
	void stop(Target &t);
	void start_all();
	void stop_all();
	bool any_active() const;

	// OBS's own stream.
	void main_started();
	void main_stopping();
	MainInfo main_info() const;

	// Bitrate, dropped frames and congestion, for the dock's once-a-second tick.
	void sample(Target &t);

	// Called from output signal threads.
	void post_signal(uint64_t run, int what, int code);

private:
	Target *find_run(uint64_t run);
	void changed(Target &t);
	void release(Target &t);
	void drop_now(Target &t, bool wait);
	void finished(Target &t, int code);
	bool launch(Target &t);
	bool open(Target &t, const mt::Config *mtc);
	bool mt_encoders(Target &t, const mt::Config &c, std::string &err);
	void fetched(uint64_t id, uint64_t fetch, bool ok, mt::Config c, std::string err);
	void schedule_retry(Target &t);
	bool setup_encoders(Target &t, std::string &err);
	bool own_encoders(Target &t, const char *force_id, std::string &err);
	bool track_audio(Target &t, std::string &err);
	void post(std::function<void()> fn, int delay_ms = 0);

	QObject *ctx = nullptr; // queued calls go to this; deleting it drops the ones still pending
	// The one encoder pair destinations make when they can't share OBS's: every such destination
	// shares it, so at most one extra encoder (one GPU session) runs. Weak: the outputs own it.
	OBSWeakEncoderAutoRelease fb_video, fb_audio;
	// The audio encoders of destinations that send another track than OBS's stream, one per track,
	// shared by every destination on that track. Weak, like the fallback pair.
	OBSWeakEncoderAutoRelease tr_audio[MAX_AUDIO_MIXES];
	// Threads tearing outputs down off the UI thread (one stuck connecting can take seconds).
	std::vector<std::thread> reapers;
	// Threads asking a platform for its tracks (multitrack.cpp), by fetch number.
	std::map<uint64_t, std::thread> fetchers;
	uint64_t next_fetch = 1;

	uint64_t next_id = 1;
	uint64_t next_run = 1;
	bool exiting = false;
	obs_hotkey_id hk_start = OBS_INVALID_HOTKEY_ID, hk_stop = OBS_INVALID_HOTKEY_ID;
	OBSDataArrayAutoRelease hk_start_data, hk_stop_data;
};

const char *state_text(State s);

} // namespace ms
