// YouTube's live chat, for Sintools Chat, Chat+, the Activity dock and Goals.
//
// YouTube's chat only exists while a broadcast is live. It's read from the public chat page
// (obs-shared/sintools-chat/yt-web.hpp), which uses none of the YouTube Data API's daily allowance that
// every Sintools and OBSPETS shares: the sign-in only says which channel is yours, and Chat+ sends and
// moderates through the Data API with it. Only one plugin reads a channel's chat:
//
//  - The reader. With Sintools signed in to YouTube, this reads the chat (a port of OBSPETS' reader:
//    obspet/plugin/src/hub.cpp) and broadcasts each line to every chat in OBS ("youtube",
//    "youtube_gone" and "youtube_follow" through ov::broadcast, as OBSPETS does), unless OBSPETS is
//    signed in to the same channel: then OBSPETS reads it and this listens to OBSPETS' broadcasts.
//  - Listeners. Chat+, Activity and Goals listen to the broadcasts, whichever plugin reads.
//
// It looks for a live stream once when it starts, then only while OBS streams (often at first, then
// less and less), asks the chat for what's new every couple of seconds, and stops a while after OBS
// stops streaming. New subscribers still come from the Data API (1 unit a minute while live).
#pragma once

#include <QJsonObject>
#include <QString>

#include <functional>
#include <string>

namespace yt {

void start(); // module load: the reader's thread (it sleeps while signed out)
void stop();  // OBS is closing: ends the chat stream and joins the thread

// The provider's answers (any thread): "" while this plugin doesn't read the chat (signed out, or
// OBSPETS reads it)
std::string state();       // on_air | looking | idle | quota | not_enabled | error
std::string recent_json(); // {"lines": [...]}: the last lines, for a chat that just started

// The live chat's id, for sending and moderating (a worker thread: it may ask YouTube, 1 unit).
// "" = nothing is live. `fresh` asks again (the one it had stopped working).
std::string chat_id(bool fresh = false);

// Every YouTube broadcast in OBS (this plugin's or OBSPETS'), on the UI thread: call is "youtube"
// ({lines}), "youtube_gone" ({id, uid}), "youtube_follow" ({user, uid, ts}) or "account_changed"
// ({}: a sign-in or YouTube's chat state changed; ov::account() has it). -> an id for unlisten.
int listen(std::function<void(const QString &call, const QJsonObject &args)> fn);
void unlisten(int id);

// A delete, ban or timeout made here went through (any thread): strike the message (message_id)
// or all of a viewer's (channel_id, without the "y") in every chat in OBS. YouTube doesn't always
// send its own event back to the channel that made it; when it does, the second strike changes nothing.
void removed(const QString &message_id, const QString &channel_id = {});

// "@someone" -> "someone" (YouTube shows handles with an @)
QString plain_name(const QString &display);

} // namespace yt
