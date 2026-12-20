// Sintools Stats: your stream's numbers on Twitch, Kick and YouTube, each platform's or all of them
// added up, in one small panel you design on the settings page (Stream stats). It shows:
//
//  - On stream: a Sintools Stats source (any number of them, in any scene). The page's "Add to this
//    scene" puts one in the scene you're on. "Show on stream" off makes every one draw nothing
//    without taking it out of your scenes.
//  - On your screen: a small window over your game, for your eyes only: left out of captures, clicks
//    go through it, always on top. "Move" makes it draggable until you lock it again. Hotkeys show or
//    hide it and move it.
//  Either, both, or neither, and both draw the same panel.
//
// The numbers:
//  - Live now (asked every 30 s while you stream, every 2 min otherwise): viewers and how long you've
//    been live, from Twitch's API (the sign-in), kick.com's channel page and YouTube's live page
//    (yt-web: no API allowance). Followers in total: Twitch (the sign-in) and Kick.
//  - This stream (counted from what happens, as the Activity dock hears it: activity/collect.hpp):
//    new followers, subs (subs, resubs, gifted subs, YouTube members), Bits and Kicks, raids,
//    tips (other sites, Super Chats, in US dollars), chat messages and chatters, peak viewers. They
//    start over when you go live 30 min or more after you last were (or with "Start over"), and are
//    kept in stats-state.json in between, so a restart mid-stream keeps them.
//
// Settings: stats.json in the config folder (the panel's look, where it shows, the window's place,
// the hotkeys).
#pragma once

#include <QImage>

#include <cstdint>
#include <memory>
#include <string>

namespace stats {

// module load (UI thread): settings, hotkeys, the source type
void load();
void loaded();          // OBS has finished loading: counting and asking start, the window if it's on
void account_changed(); // a sign-in changed
void stream_started();
void stream_stopped();
void exit();            // OBS is closing (UI thread)
void unload();          // module unload

// The panel as it should look now (any thread): nullptr while it shows nothing. gen changes with it.
std::shared_ptr<const QImage> picture(uint64_t *gen = nullptr);
bool on_stream(); // "Show on stream" (any thread)

// ---- the settings page (any thread; they hop to the UI thread and wait for it, 3 s at most)
//   page_json()        {cfg: {...}, live: {...}, sources: n, capture: on|failed|off, ...}
//   page_patch(json)   merges cfg keys, saves, redraws -> page_json()
//   page_do(what)      "add" (a source in the current scene), "reset" (counts start over),
//                      "move" (the window: drag it), "lock", "center", "defaults" (the look)
//   preview_png(w)     the panel as it draws now (made-up numbers while nothing is live)
std::string page_json();
std::string page_patch(const std::string &json);
std::string page_do(const std::string &what);
std::string preview_png();

// ---- for the other files here
void register_source(); // source.cpp
int source_count();     // source.cpp: Sintools Stats sources (not private ones)

} // namespace stats
