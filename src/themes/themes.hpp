// Backgrounds & Transitions: the settings page's themes, and what makes them work with no other plugin.
//
// A theme is an animated backdrop and a transition that belong together (one so far: Hex, in Onyx or
// Crimson; src/hex/ draws it). What this part adds around them:
//  - Setup (the page's "Set Up"): creates the menu scenes (Starting Soon, Be Right Back, Ending) with
//    the backdrop, a title, a hairline accent, a subtitle and, on Starting Soon, a countdown, all inked
//    in by Sintools Ink Reveal; adds the Hex Wave transition to OBS's list and makes it the current one.
//    It only ever adds: a scene that is already a menu scene is left alone.
//  - The look (themes.json): the palette, glow, fades and sound the page sets. A change goes to every
//    Hex Backdrop and Hex Wave at once, and new ones start with it (their defaults read it).
//  - Hex Wave's own sounds: two private media sources on data/sounds/hex-*.wav, in a private scene on a
//    spare output channel. Not in any scene and not in the mixer; on every audio track, heard in your
//    headphones too unless that's off.
//  - Sintools Ink Reveal (ink.cpp): the filter that inks a menu scene's text in and out.
//  - Sintools Countdown: a filter that turns any Text source into the "starting soon" countdown (the
//    port of scripts/countdown.lua). One countdown for all of them; the page, hotkeys and typing a time
//    into the text set it. It starts by itself when a scene holding one goes on air.
//
// The settings created here carry "sintools_theme": "<scene>:<role>" in their settings, so the page
// can find them again to change their text and colours.
#pragma once

#include <obs-module.h>

#include <string>

namespace themes {

constexpr const char *INK_ID = "sintools_ink_reveal";
constexpr const char *COUNTDOWN_ID = "sintools_countdown";
constexpr const char *BACKDROP_ID = "sintools_hex_backdrop";
constexpr const char *WAVE_ID = "sintools_hex_wave";
constexpr int WAVE_MS = 2600; // Hex Wave's fixed length

void register_sources(); // module load: the Ink Reveal and Countdown filters
void load();             // module load (UI thread): themes.json, the hotkeys, the fonts for GDI+
void loaded();           // OBS has finished loading: the countdown's clock, the sounds
void scene_changed();    // the program scene changed: a countdown may start
void stream_started();
void collection_changed(); // (the frontend clears every output channel: the sounds go back on theirs)
void exit();               // OBS is closing (UI thread)
void unload();

// The look the page set (any thread): what new Hex sources start with.
struct Look {
	std::string palette = "onyx"; // onyx | crimson
	bool grain = true;
	double glow = 1.0;
	double ui_out = 0.30, ui_in = 0.45;
	bool sound = true;
	int volume = 80; // %
	bool monitor = true;
};
Look look();

// ---- Hex Wave's built-in sounds: 0 the cover, 1 the reveal
void sounds_prepare(); // UI thread: made and on their channel
void sound_play(int which, double late_s, int volume, bool monitor); // any thread
void sounds_stop();                                                   // any thread

// ---- the settings page (any thread; they hop to the UI thread and wait for it, 3 s at most)
//   page_json()      {cfg: {...}, themes: [...], state: {...}}
//   page_patch(json) merges cfg keys, saves, applies -> page_json()
//   page_do(what, body) "setup" {scenes: [start, brb, end]}, "transition", "backdrop" (into the
//                    current scene), "props" (Hex Wave's Properties: OBS's own preview), "count"
//                    {minutes} | "add" {minutes} | "stop"
std::string page_json();
std::string page_patch(const std::string &json);
std::string page_do(const std::string &what, const std::string &body);

void register_ink(); // ink.cpp

} // namespace themes
