/*
Sintools: Chat+, Activity, Stream Info, Multistream and Ads for OBS Studio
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

// One plugin, five docks (Docks → Sintools) and two sources, all native (no browser):
//  - Chat+ (chat/): Twitch and Kick chat with moderation, the activity feed, and a chat sound only
//    you hear (ears.cpp);
//  - Stream Info (streaminfo/): the title, category and tags on Twitch and Kick at once;
//  - Multistream (multistream/): OBS's own stream to more platforms, without encoding again;
//  - Ads (ads/): Twitch's next scheduled ad, Run Ad and Snooze; Kick's ad breaks;
//  - Activity (activity/): follows, subs, gifts, raids, cheers and the rest, in a list of their own;
//  - the sources Sintools Chat and Sintools Alerts (overlay/): chat and alerts on stream;
//  - Backgrounds & Transitions (themes/, hex/): Sintools Hex Backdrop and the Hex Wave transition,
//    the menu scenes they make, Sintools Ink Reveal and the Sintools Countdown.
//  - Share window (share/): what OBS shows, with the stream's sound, in a window of its own to share
//    in Discord (its own small app, sintools-share.exe, so Discord hears only the share's sound).
//  - Goals (goals/): goal bars that count Twitch, Kick and YouTube together (the Sintools Goal
//    source), and the Goals dock to add to them by hand.
// Chat+, Stream Info and Ads share one sign-in (streaminfo/service.cpp, Stream Tools on sindruid.com).
// The settings page (settings.cpp, data/settings/) holds Chat+'s settings, the sign-in and the
// Update card (core/updater.cpp).

#include "activity/dock.hpp"
#include "ads/dock.hpp"
#include "automod.hpp"
#include "chat/chat.hpp"
#include "directmic/directmic.hpp"
#include "ears.hpp"
#include "goals/dock.hpp"
#include "goals/goals.hpp"
#include "stats/stats.hpp"
#include "hex/hex.hpp"
#include "themes/themes.hpp"
#include "multistream/dock.hpp"
#include "multistream/targets.hpp"
#include "net.hpp"
#include "mirror.hpp"
#include "overlay/overlay.hpp"
#include "screen/screen.hpp"
#include "server.hpp"
#include "settings.hpp"
#include "share/share.hpp"
#include "streaminfo/dock.hpp"
#include "streaminfo/service.hpp"
#include "tts/tts.hpp"
#include "updater.hpp"
#include "util.hpp"
#include "youtube/youtube.hpp"

#include <sintools-docks.hpp>

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>

#include <util/platform.h>

#include <QPointer>

#include <string>

OBS_DECLARE_MODULE()

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Sintools: Chat+ (Twitch and Kick chat with moderation), Activity (follows, subs, raids and the rest), Stream Info (title, category and tags "
	       "on Twitch and Kick at once), Multistream (more platforms without encoding again), Ads (Run Ad, "
	       "the next scheduled ad) and Goals (goal bars that count Twitch, Kick and YouTube together).";
}

MODULE_EXPORT const char *obs_module_name(void)
{
	return "Sintools";
}

static const char *MENU = "Sintools: Settings";

static QPointer<si::Dock> info_dock;
static QPointer<ms::Dock> multi_dock;
static QPointer<ads::Dock> ads_dock;
static QPointer<act::Dock> activity_dock;
static QPointer<goals::Dock> goals_dock;

static void on_event(enum obs_frontend_event ev, void *)
{
	ms::Manager &m = ms::Manager::get();
	switch (ev) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		// Only now: nothing here touches OBS's frontend state while it's still loading.
		sintools::group_docks(); // Docks → Sintools
		si::Service::get().shared_start(); // (OBSPETS has loaded too by now: borrow its sign-ins, lend ours)
		m.frontend_ready = true;
		if (info_dock)
			info_dock->obs_ready();
		if (multi_dock)
			multi_dock->update_main();
		st::updater_loaded();
		st::chat_loaded();
		ov::loaded(); // (after Chat+: its threads carry the overlays' chat)
		yt::start(); // (YouTube's chat; now, so it can see whether OBSPETS reads it instead)
		scr::loaded(); // (after the chat engine: the screen overlay draws a Sintools Chat)
		share::loaded();
		ov::mirror::loaded(); // (your stream's pets and chat on your screen too)
		if (ads_dock)
			ads_dock->obs_ready(); // (after Chat+: its workers make the calls)
		if (activity_dock)
			activity_dock->obs_ready(); // (after the overlays: it shares their sockets)
		goals::loaded(); // (the same)
		stats::loaded(); // (the same)
		themes::loaded();
		st::server::set_phase(st::server::Phase::Up); // (last: the settings page may ask for all of it now)
		break;
	// The settings API waits while another scene collection loads (it shows that collection's sources).
	// OBS's own first load counts as starting, not as a switch.
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		if (m.frontend_ready)
			st::server::set_phase(st::server::Phase::Switching);
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		if (m.frontend_ready) {
			st::server::set_phase(st::server::Phase::Up);
			themes::collection_changed();
		}
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
		if (m.frontend_ready)
			themes::scene_changed();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		// OBS has set its stream encoders up by now, so every destination shares them.
		if (multi_dock)
			multi_dock->update_main();
		m.main_started();
		st::updater_output_changed();
		if (activity_dock)
			activity_dock->stream_started();
		goals::stream_started();
		stats::stream_started();
		themes::stream_started();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
		// Only a deliberate Stop gets here (libobs signals "stopping" from obs_output_stop alone).
		// When OBS's own stream drops and gives up, the other destinations stay live.
		m.main_stopping();
		if (multi_dock)
			multi_dock->update_main();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		if (ev == OBS_FRONTEND_EVENT_STREAMING_STOPPED) {
			goals::stream_stopped();
			stats::stream_stopped();
		}
		if (multi_dock)
			multi_dock->update_main();
		st::updater_output_changed(ev == OBS_FRONTEND_EVENT_STREAMING_STARTING);
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		scr::scene_cleanup(); // (a source it shows: let go before OBS checks every source is gone)
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		if (multi_dock)
			multi_dock->update_main();
		break;
	// the Update card waits while any of these runs: updating closes OBS
	case OBS_FRONTEND_EVENT_RECORDING_STARTING:
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
		st::updater_output_changed(ev == OBS_FRONTEND_EVENT_RECORDING_STARTING ||
					   ev == OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING);
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		st::server::set_phase(st::server::Phase::Closing); // (first: the page stops asking for what goes away)
		if (ads_dock)
			ads_dock->shutdown();
		ads_dock = nullptr;
		if (activity_dock)
			activity_dock->shutdown(); // (before the overlays' sockets stop)
		activity_dock = nullptr;
		if (goals_dock)
			goals_dock->shutdown();
		goals_dock = nullptr;
		goals::release_preview();
		goals::exit(); // (before the overlays' sockets stop)
		stats::exit(); // (the same)
		themes::exit();
		yt::stop(); // (before the sign-in's worker: it may be waiting on it for a token)
		scr::exit(); // (before the chat engine stops: it frees its Sintools Chat)
		share::exit();
		ov::mirror::exit();
		ov::exit();
		st::chat_exit();
		st::updater_stop();
		si::Service::get().shutdown();
		m.shutdown();
		st::net_abort();
		info_dock = nullptr;
		multi_dock = nullptr;
		break;
	default:
		break;
	}
}

// Up to 0.3.0 this plugin was "Sindruid Tools", its DLL sindruid-tools.dll, so OBS kept its settings
// (and its sign-ins, the update handoff, Multistream's destinations) in plugin_config\sindruid-tools.
// They move to plugin_config\sintools the first time this one loads, before anything reads them.
static void move_old_config()
{
	char *now = obs_module_config_path("");
	if (!now)
		return;
	std::string dir = now;
	bfree(now);
	while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\'))
		dir.pop_back();
	size_t cut = dir.find_last_of("/\\");
	if (cut == std::string::npos)
		return;
	std::string old = dir.substr(0, cut + 1) + "sindruid-tools";
	if (!os_file_exists(old.c_str()) || os_file_exists(dir.c_str()))
		return;
	if (os_rename(old.c_str(), dir.c_str()) == 0)
		st::info("moved the settings from plugin_config/sindruid-tools (the plugin's old name)");
	else
		st::warn("couldn't move plugin_config/sindruid-tools to plugin_config/sintools: its settings start over");
}

bool obs_module_load(void)
{
	move_old_config();
	st::net_init();
	st::settings_load(); // (first: it moves in the older plugins' settings)

	// Stream Info, and the sign-in it shares with Chat+
	si::Service &s = si::Service::get();
	s.load();
	auto *id = new si::Dock();
	if (!sintools::add_dock("streaminfo", "Stream Info", id)) {
		delete id;
		st::warn("couldn't add the Stream Info dock");
	} else {
		info_dock = id;
	}
	s.on_change = [](const QString &msg, bool error, int fresh) {
		if (info_dock)
			info_dock->account_changed(msg, error, fresh);
		st::chat_account_changed();
		ov::account_changed();
		if (ads_dock)
			ads_dock->account_changed();
		if (activity_dock)
			activity_dock->account_changed();
		goals::account_changed();
		stats::account_changed();
	};

	// Multistream
	ms::Manager &m = ms::Manager::get();
	m.load();
	m.register_hotkeys();
	auto *md = new ms::Dock();
	if (!sintools::add_dock("multistream", "Multistream", md)) {
		delete md;
		st::warn("couldn't add the Multistream dock");
	} else {
		multi_dock = md;
		m.on_list = [] {
			if (multi_dock)
				multi_dock->rebuild();
		};
		m.on_state = [](ms::Target &t) {
			if (multi_dock)
				multi_dock->update_row(t);
		};
	}

	// Chat+ (it connects once OBS has finished loading)
	st::chat_dock_create();

	// Sintools Chat and Sintools Alerts: the on-stream sources (overlay/)
	ov::register_sources();

	// Backgrounds & Transitions: Sintools Hex Backdrop and the Hex Wave transition (hex/), the Ink
	// Reveal and Countdown filters and what the settings page sets up (themes/)
	themes::load(); // (first: the hex sources' defaults read its look)
	hex::register_sources();
	themes::register_sources();

	// Sintools Direct Mic: the mic from AudioCleaner without a virtual cable (directmic/)
	dm::register_source();

	// Screen overlay: chat over your game, left out of captures (screen/)
	scr::load();

	// Share window: what OBS shows, with the stream's sound, for sharing one window in Discord (share/)
	share::load();

	// On your screen: the stream's own pets and chat over your game (obs-shared/sintools-chat/mirror)
	ov::mirror::load("sintools");

	// Ads (Twitch's ad schedule, Run Ad; Kick's ad breaks)
	auto *ad = new ads::Dock();
	if (!sintools::add_dock("ads", "Ads", ad)) {
		delete ad;
		st::warn("couldn't add the Ads dock");
	} else {
		ads_dock = ad;
	}

	// Activity (the events, away from chat; it shares Sintools Alerts' sockets)
	auto *av = new act::Dock();
	if (!sintools::add_dock("activity", "Activity", av)) {
		delete av;
		st::warn("couldn't add the Activity dock");
	} else {
		activity_dock = av;
	}

	// Goals: the Sintools Goal source and the Goals dock (goals/)
	goals::register_source();
	auto *gd = new goals::Dock();
	if (!sintools::add_dock("goals", "Goals", gd)) {
		delete gd;
		st::warn("couldn't add the Goals dock");
	} else {
		goals_dock = gd;
	}

	// Stream stats: the Sintools Stats source and the window on your screen (stats/)
	stats::load();

	// AI voices for alerts' text-to-speech, downloaded from the settings page (tts/)
	tts::load();

	// OBSPETS' Auto mod verdicts, for a chat sound or a voice that waits for them (automod.hpp)
	am::load();

	st::updater_start();
	obs_frontend_add_event_callback(on_event, nullptr);
	obs_frontend_add_tools_menu_item(MENU, [](void *) { st::open_settings(); }, nullptr);
	// The Screen overlay's switch, where people look for it (ticked while it's on)
	scr::set_menu_action(obs_frontend_add_tools_menu_qaction("Sintools: Custom Overlay Window"));
	share::set_menu_action(obs_frontend_add_tools_menu_qaction("Sintools: Share Window"));
	// The page server runs from the start once the settings page has been used on this PC (so a page
	// left open reconnects after OBS restarts), when Screen chat is on (its link must work without the
	// settings page), or while developing the pages (SINTOOLS_PAGES).
	st::server::start_if_wanted();
	st::info("loaded (version %s), signed in to:%s%s%s; %zu Multistream destination(s)", PLUGIN_VERSION,
		 s.signed_in(si::TWITCH) ? " Twitch" : "", s.signed_in(si::KICK) ? " Kick" : "",
		 s.signed_in(si::YOUTUBE) ? " YouTube" : "", m.targets.size());
	return true;
}

// obs-websocket may load after this plugin
void obs_module_post_load(void)
{
	ears::post_load();
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_event, nullptr);
	st::chat_exit();
	st::updater_stop();
	st::server::stop();
	yt::stop();
	si::Service::get().shutdown();
	scr::unload();
	share::unload();
	ov::mirror::unload();
	dm::unload();
	goals::unload();
	stats::unload();
	tts::unload();
	am::unload();
	themes::unload();
	ov::unload();
	st::chat_unload(); // (after the sign-in's worker: a Chat+ thread may be waiting on it for a token)
	ms::Manager::get().shutdown();
	ears::unload();
	st::net_shutdown();
	st::info("unloaded");
}
