// The on-stream sources: Sintools Chat (sintools_chat) and Sintools Alerts (sintools_alerts), both
// native OBS sources, no browser.
//
// The chat is the shared engine in obs-shared/sintools-chat/ (OBSPETS builds the same one in: see
// engine.hpp for how the two never show two chats). This plugin gives it its sign-ins and Twitch
// badges (provider.cpp) and its settings page edits the shared look. The alerts are this plugin's
// own (alert-source.cpp, paint.cpp), on the same feed, kit and GPU drawing, with Twitch's events
// over EventSub and Kick's follows (events.cpp).
#pragma once

namespace ov {

void register_sources(); // module load (UI thread)
void loaded();           // OBS has finished loading, after Chat+ started its threads: the chats connect
void account_changed();  // any thread: a sign-in changed (the chats and the follow alerts start over)
void exit();             // OBS is closing (UI thread): every socket and timer stops
void unload();           // module unload: frees the effect

} // namespace ov
