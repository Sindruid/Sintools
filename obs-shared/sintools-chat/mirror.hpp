// On your screen: your stream's own pets (OBSPETS), Sintools Chat and Sintools Alerts, drawn over your game where
// they are on stream, for your eyes only. Sintools and OBSPETS both build this in (it's in
// obs-shared/sintools-chat/, so OBSPETS has a copy), and one of them runs it:
//
//  - Sintools runs it when it's installed. OBSPETS runs it only when no plugin did by the time every
//    plugin has loaded (post_load). The one that runs it adds OBS procs ("sintools_mirror_*"), and the
//    other one's settings page goes through them, so both pages work the same switches.
//  - It mirrors, it doesn't copy: it draws the very sources your program scene shows (nested scenes
//    and groups too), each through its scene item's transform. So the pets on your screen are the
//    pets on stream, doing the same thing at the same moment. A second set of pets would hear every
//    alert and chat line too, play their sounds again and take reactions from the ones on stream.
//  - The canvas is fitted to the monitor you pick (the main one unless you pick another), centred.
//  - The window is see-through, clicks go through it, it never takes focus and it's always on top.
//    It's always left out of captures (SetWindowDisplayAffinity, WDA_EXCLUDEFROMCAPTURE, Windows 10
//    2004 or newer): your stream already shows these, so a Display Capture mustn't show them twice.
//    If Windows won't leave it out, it doesn't show at all.
//  - Like every overlay app, it shows over borderless or windowed games, not exclusive fullscreen.
//
// How it draws: OBS's graphics thread draws the items into a texture the size of their boxes on the
// monitor, copies it to the CPU a frame later (no stall), and finds
// what's actually drawn: the pets' source is usually the whole canvas, but the pets are a band along
// its bottom. Only those pixels go to the window, and only when they changed. It looks over the whole
// texture every 8th frame (and whenever something reaches the edge of where it looked), and only near
// what it found last time in between.
//
// Frame rates: pets, chat and alerts each have their own (pets and alerts 60 a second unless you pick less, chat 30;
// OBS's own rate is the most either gets). With both in the scene, each kind is drawn into a layer
// of its own at its rate, and the picture is put together from the layers in the scene's order.
//
// Settings: plugin_config/sintools-chat/screen-mirror.json (shared by both plugins, like look.json):
// on, pets, chat, alerts, the monitor, the frame rates and the hotkey. Alerts only with Sintools
// (hasAlerts: its source type is registered). An alert's sound isn't played again: it only draws.
#pragma once

#include <string>

namespace ov::mirror {

// `plugin`: "sintools" | "obspet". Module load (UI thread). Sintools runs it from here on.
void load(const char *plugin);
// obs_module_post_load (UI thread): OBSPETS runs it here if nothing else does.
void post_load();
void loaded(); // OBS has finished loading (UI thread): the window, if it's on
void exit();   // OBS is closing (UI thread): saves, closes the window, frees the textures
void unload(); // module unload

bool runs_here(); // this plugin runs it (the other one's page goes through its procs)

// For the settings pages (any thread; they wait for OBS's UI thread, 3 s at most). Either plugin may
// call these: when the other one runs it, they go through its procs.
// {"runs": "sintools"|"obspet"|"", "on", "pets", "chat", "alerts", "petsFps", "chatFps", "alertsFps",
//  "hasAlerts", "fpsChoices": [n], "obsFps": n, "screen", "screens": [{id, label}],
//  "status": "off"|"on"|"empty"|"failed", "found": {"pets": n, "chat": n, "alerts": n}}
std::string state_json();
// a patch: {"on", "pets", "chat", "alerts", "screen", "petsFps", "chatFps", "alertsFps"} (any of them). Answers the state.
std::string patch(const std::string &json);

} // namespace ov::mirror
