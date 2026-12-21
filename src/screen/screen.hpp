// Screen overlay: chat over your game, on your own screen, drawn by Sintools itself. No second app
// (like Transparent Twitch Chat Overlay) and no browser.
//
//  - A frameless, see-through window, always on top. Clicks go through it to the game, and it
//    never takes the game's focus. "Move and resize" (a hotkey, or the settings page) makes it
//    grabbable until you lock it again.
//  - What it shows ("show"), picked on the settings page:
//     - "chat" (the default): a private Sintools Chat (obs-shared/sintools-chat/), the same engine as
//       the source on stream: the shared look, or one of its own (its OBS Properties, "Edit its look").
//     - "url": a private Browser source of a link you paste (or a file on this PC), sized to the
//       window. Its sound is Monitor only: OBS's
//       monitoring device, not OBS's stream mix.
//     - "source": one of your OBS sources or scenes, by name, drawn as it is (as a projector does),
//       fitted into the window. Renamed, it follows; deleted, it waits for one of that name.
//    Moderating and made-up chat are chat's only.
//  - "Hide it from your stream" (on by default) asks Windows to leave the window out of every
//    capture: SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE), Windows 10 2004 or newer. You see
//    it; OBS (Display Capture too), Discord's screen share and screenshots don't.
//  - Like every overlay app, it shows over borderless or windowed games, not exclusive fullscreen.
//  - "Moderate" (a hotkey, or the settings page): clicks land on it until it stops (Done, the hotkey
//    again; a minute without the mouse on it pauses it until it's shown again), and a click on a message opens Chat+'s viewer card
//    inside the window (so it's left out of captures with it). The chat source says which line was
//    clicked ("hit", pet-link.hpp); mod.cpp does the moderating.
//
// How it draws: OBS's graphics thread renders the private source into a texture each frame (at
// most 30 times a second), reads it back one frame later (no stall), and hands the pixels to the
// window on the UI thread only when they changed. The window is a Qt translucent window, which
// Windows composites with per-pixel alpha (a layered window).
//
// Settings: plugin_config/sintools/screen-overlay.json (the window's place, the switches, the
// private source's settings and the hotkeys).
#pragma once

#include <string>

namespace scr {

void load();   // module load (UI thread): settings, hotkeys
void loaded(); // OBS has finished loading, after the chat engine: the window, if it was on
void exit();   // OBS is closing (UI thread): saves, closes the window, frees the source
void unload(); // module unload: the hotkeys
// OBS is clearing its scene collection (switching collections, or closing; UI thread): lets go of the
// source it shows ("source"), which the next collection may have again by that name
void scene_cleanup();

// The easy ways in (UI thread): OBS's Tools menu (Sintools: Screen overlay) and Chat+'s gear menu.
// Turned on for the first time (never placed), it comes up ready to drag into place, showing made-up
// chat so there's something to see; locking it puts the real chat back.
bool is_on();
void show(bool on);
void start_moving();                // move and resize it (turns it on if it's off)
void set_menu_action(void *action); // the Tools menu's QAction: its tick follows on and off

// For the settings page (its server thread; these hop to the UI thread and wait for it)
std::string state_json();
// a patch: {"on", "hideCapture", "locked", "moderating", "opacity", "follow", "test", "show", "url",
// "source"} (any of them)
std::string patch(const std::string &json);
// "look": the private source's Properties; "center": back to the middle of the main screen
bool action(const std::string &what);

} // namespace scr
