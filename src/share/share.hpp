// Share window: a window of what OBS shows, with the stream's sound, for sharing one window in
// Discord (or Zoom, Teams, ...), without the rest of your desktop's sound and without you hearing it
// twice.
//
//  - Its own small app (sintools-share.exe, helper/main.cpp) owns the window. When Discord shares a
//    window, it takes only that app's sound, so OBS's monitoring, Ears and chat sounds stay out.
//  - The picture: Program (what's live, the default), Preview (Studio Mode), or any scene or source
//    by name. Drawn at the window's own size, fitted, at up to 60 fps (shared GPU texture, no copies
//    through the CPU).
//  - The sound: OBS's audio tracks added (+) or taken away (−), e.g. Track 1 (the stream) minus a
//    mic-only track, so Discord doesn't get your voice twice. Played to a device you don't listen to
//    (Windows' per-app capture takes it whichever device it goes to): Auto picks one, such as
//    Steam Streaming Speakers or VB-CABLE's CABLE Input.
//  - Picture delay: OBS's sound runs behind its picture (its audio buffering); by default the
//    picture waits for it, so they match in the share.
//  - Window: always on top, no title bar, no mouse pointer, a set size (canvas, 1080p, 720p), its
//    shape kept while resizing. Its place is remembered; it comes back on when OBS starts if it was on.
//
// Ways in: Tools → Sintools: Share window, a hotkey, and the settings page (its own section).
// Settings: plugin_config/sintools/share-window.json.
#pragma once

#include <string>

namespace share {

void load();   // module load (UI thread): settings, hotkey
void loaded(); // OBS has finished loading: the window, if it was on
void exit();   // OBS is closing (UI thread): saves, closes the window
void unload(); // module unload: the hotkey

bool is_on();
void show(bool on);
void set_menu_action(void *action); // Tools menu's QAction: its tick follows on and off

// For the settings page (its server thread; these hop to the UI thread and wait for it)
std::string state_json();
std::string patch(const std::string &json);
bool action(const std::string &what); // "raise" | "canvas" | "1080" | "720" | "center"

} // namespace share
