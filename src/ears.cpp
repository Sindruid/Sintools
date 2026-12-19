/*
Sintools: Chat+, Stream Info, Multistream and Ads for OBS Studio
Copyright (C) 2026 Sindruid

This program is free software; you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License along with this program. If
not, see <https://www.gnu.org/licenses/>
*/

// Ears: plays a sound file to OBS's audio monitoring device only: never to the stream or
// recordings, and with nothing in the Audio Mixer or the scenes. Chat+'s chat sound uses it
// (ears::play). It was a plugin of its own; pages that talk to OBS over obs-websocket can still ask
// it for a sound, as before:
//
//   CallVendorRequest { vendorName: "ears", requestType: "Play",
//                       requestData: { file: "C:/.../chat-sound.wav", volume: 0.64 } }
//   -> responseData: { ok: true } or { ok: false, error: "..." }
//
// `volume` is a multiplier (0..4, default 1). Each file gets one private media source, made the
// first time it's played and kept until OBS closes, the way OBSPETS keeps its "ears":
// - private: in no scene and no output channel, so it never reaches the mix, and the Audio Mixer
//   doesn't list it;
// - on no audio tracks as well;
// - kept active, because OBS's monitor only plays a source that is active;
// - monitored (OBS 33: monitoring on; before: Monitor Only).
// The sound goes to whatever the monitoring device is (Settings > Advanced > Audio Monitoring
// Device), so the stream only hears it if something captures that device back into OBS.

#include "ears.hpp"

#include <obs-module.h>
#include <plugin-support.h>
#include <util/platform.h>

#include <map>
#include <string>

#include <windows.h>

namespace ears {

// ------------------------------------------------------------------ monitoring

// OBS 33 has monitoring on or off only, and its monitoring "type" calls are deprecated (each logs
// a warning). This builds against OBS 31's headers, so the new call is looked up at run time.
using SetMonitoring = void (*)(obs_source_t *, bool);
static SetMonitoring set_monitoring_enabled()
{
	static auto f = []() -> SetMonitoring {
		HMODULE m = GetModuleHandleW(L"obs.dll");
		return m ? reinterpret_cast<SetMonitoring>(GetProcAddress(m, "obs_source_set_monitoring_enabled")) : nullptr;
	}();
	return f;
}

static void monitor(obs_source_t *s)
{
	if (auto f = set_monitoring_enabled())
		f(s, true);
	else
		obs_source_set_monitoring_type(s, OBS_MONITORING_TYPE_MONITOR_ONLY);
}

// ------------------------------------------------------------------ the sources

// file -> its private source. Only touched on OBS's UI thread (plays run there, as monitoring is set
// there) and at unload.
static std::map<std::string, obs_source_t *> sources;

static obs_source_t *source_for(const std::string &file)
{
	auto it = sources.find(file);
	if (it != sources.end())
		return it->second;
	obs_data_t *st = obs_data_create();
	obs_data_set_bool(st, "is_local_file", true);
	obs_data_set_string(st, "local_file", file.c_str());
	obs_data_set_bool(st, "looping", false);
	obs_data_set_bool(st, "restart_on_activate", false);
	obs_data_set_bool(st, "close_when_inactive", false);
	obs_data_set_bool(st, "clear_on_media_end", true);
	obs_data_set_bool(st, "hw_decode", false);
	const char *slash = strrchr(file.c_str(), '/');
	const char *bs = strrchr(file.c_str(), '\\');
	const char *base = (bs && (!slash || bs > slash)) ? bs + 1 : slash ? slash + 1 : file.c_str();
	std::string name = std::string("Ears: ") + base;
	obs_source_t *s = obs_source_create_private("ffmpeg_source", name.c_str(), st);
	obs_data_release(st);
	if (!s)
		return nullptr;
	obs_source_set_audio_mixers(s, 0);
	monitor(s);
	obs_source_inc_active(s);
	sources[file] = s;
	obs_log(LOG_INFO, "ears: made %s (monitored, no tracks, in no scene)", name.c_str());
	return s;
}

struct Play {
	std::string file;
	float volume;
};

static void play_on_ui(void *p)
{
	Play *pl = static_cast<Play *>(p);
	if (obs_source_t *s = source_for(pl->file)) {
		obs_source_set_volume(s, pl->volume);
		obs_source_media_restart(s);
	} else {
		obs_log(LOG_WARNING, "ears: couldn't make a media source for %s", pl->file.c_str());
	}
	delete pl;
}

// ------------------------------------------------------------------ obs-websocket's vendor API
// What obs-websocket-api.h does, through libobs's proc handlers (the same names and calldata).

struct RequestCallback {
	void (*callback)(obs_data_t *request, obs_data_t *response, void *priv);
	void *priv_data;
};

static proc_handler_t *ws_ph()
{
	proc_handler_t *global = obs_get_proc_handler();
	if (!global)
		return nullptr;
	calldata_t cd = {};
	proc_handler_t *ph = nullptr;
	if (proc_handler_call(global, "obs_websocket_api_get_ph", &cd))
		ph = static_cast<proc_handler_t *>(calldata_ptr(&cd, "ph"));
	calldata_free(&cd);
	return ph;
}

static void *vendor = nullptr;

static void on_play(obs_data_t *req, obs_data_t *res, void *)
{
	std::string file = obs_data_get_string(req, "file");
	double volume = obs_data_has_user_value(req, "volume") ? obs_data_get_double(req, "volume") : 1.0;
	const char *err = file.empty() ? "no file" : !os_file_exists(file.c_str()) ? "file not found" : nullptr;
	if (err) {
		obs_data_set_bool(res, "ok", false);
		obs_data_set_string(res, "error", err);
		return;
	}
	play(file, (float)volume);
	obs_data_set_bool(res, "ok", true);
}

static void register_vendor()
{
	proc_handler_t *ph = ws_ph();
	if (!ph) {
		obs_log(LOG_INFO, "ears: obs-websocket isn't loaded, so only Chat+ plays sounds");
		return;
	}
	calldata_t cd = {};
	calldata_set_string(&cd, "name", "ears");
	proc_handler_call(ph, "vendor_register", &cd);
	vendor = calldata_ptr(&cd, "vendor");
	calldata_free(&cd);
	if (!vendor) {
		obs_log(LOG_WARNING, "ears: couldn't register with obs-websocket");
		return;
	}
	RequestCallback cb = {on_play, nullptr};   // (obs-websocket keeps a copy)
	cd = {};   // (calldata_free doesn't reset it: never reuse one without this)
	calldata_set_ptr(&cd, "vendor", vendor);
	calldata_set_string(&cd, "type", "Play");
	calldata_set_ptr(&cd, "callback", &cb);
	proc_handler_call(ph, "vendor_request_register", &cd);
	bool ok = calldata_bool(&cd, "success");
	calldata_free(&cd);
	obs_log(ok ? LOG_INFO : LOG_WARNING, ok ? "ears: obs-websocket vendor \"ears\", request \"Play\""
						: "ears: couldn't register the Play request with obs-websocket");
}

static void unregister_vendor()
{
	// (only while obs-websocket is still loaded: its proc handlers point into its DLL)
	proc_handler_t *ph = vendor && GetModuleHandleW(L"obs-websocket.dll") ? ws_ph() : nullptr;
	if (!ph)
		return;
	calldata_t cd = {};
	calldata_set_ptr(&cd, "vendor", vendor);
	calldata_set_string(&cd, "type", "Play");
	proc_handler_call(ph, "vendor_request_unregister", &cd);
	calldata_free(&cd);
	vendor = nullptr;
}

// ------------------------------------------------------------------ the plugin's side

void play(const std::string &file, float volume)
{
	volume = volume < 0 ? 0 : volume > 4 ? 4 : volume; // up to 4x (a 200% chat sound, squared)
	obs_queue_task(OBS_TASK_UI, play_on_ui, new Play{file, volume}, false);
}

// obs-websocket may load after this plugin, so the vendor is registered once every module is in.
void post_load()
{
	register_vendor();
}

void unload()
{
	unregister_vendor();
	for (auto &[file, s] : sources) {
		obs_source_dec_active(s);
		obs_source_release(s);
	}
	sources.clear();
}

} // namespace ears
