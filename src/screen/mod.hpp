// Moderating from the Screen overlay and from Screen chat's page: the Chat+ dock's viewer card
// buttons (Delete, timeouts, Warn, Ban, Unban, Pop out) without the dock. The calls are Chat+'s
// own (cp::Api, src/chat/api.cpp), as the channel signed in with Sintools: the token stays in OBS,
// and nothing here hands it to a page.
//
//  - The Screen overlay (screen.cpp) knows the line it was clicked on from the chat source itself
//    (its "hit" call): the room comes with it.
//  - Screen chat's page (data/screenchat/) sends only who and which message. The room is the one
//    the page shows for that platform (screenchat_config), worked out here, never taken from the
//    page: a page could only ever moderate the chats it shows.
#pragma once

#include <QString>

#include <functional>
#include <string>

namespace scr::mod {

struct Target {
	QString platform;          // twitch | kick (| youtube | test: test lines are pretend)
	QString room, user, login; // the channel's id, the chatter's id and login ("k..." ids on Kick)
	QString name, id, text;    // their display name, the message's id and its text
	QString channel;           // the channel's login, if known (Twitch's viewer card needs it)
};

// Why `what` can't be done to them, or "" ("del", "t", "warn", "ban", "unban", "pop")
QString why_not(const Target &t, const QString &what);

// UI thread. `seconds`: a timeout's ("t"); `reason`: a warning's. done(error, what was done) on
// the UI thread. Test lines are pretend: it just says it did it.
void run(const Target &t, const QString &what, int seconds, const QString &reason,
	 std::function<void(const QString &err, const QString &said)> done);

QString duration(int seconds); // "10m", "24h"

// Screen chat's page: POST /mod's body (JSON: {what, platform, user, login, name, id, seconds,
// reason}) -> the answer ({"ok":true,"said":..} or {"error":..}). The page server's thread: it waits
// for the platform's answer, 15 s at most, less if OBS is closing.
std::string page_call(const std::string &body);

void exit(); // OBS is closing (UI thread)

} // namespace scr::mod
