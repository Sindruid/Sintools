// Sintools Chat's chat: one Twitch or Kick socket per channel, shared by every chat overlay that
// shows that channel, with the channel's extras (7TV, BTTV and FFZ emotes, Twitch badges, Kick's
// subscriber badges), its last messages, and chatters' pronouns. Everything here runs on OBS's UI
// thread, except want(), on_ui() and closing(), which any thread may call.
//
// A source keeps a Link alive for as long as it wants a channel. The feed only holds it weakly, so
// a source going away needs no call back here: its feed closes at the next sweep, a few seconds
// later, if nothing else shows that channel.
#pragma once

#include "kick.hpp"
#include "msg.hpp"

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>

namespace ov {

// The channel's own extras, loaded once per channel.
struct Room {
	QHash<QString, QString> stv, bttv, ffz; // emote code -> image URL (2x)
	QHash<QString, QString> extra;          // all three, 7TV first (Sintools' alerts)
	QHash<QString, QString> badges;         // Twitch: "set/version" -> image URL (needs a sign-in)
	std::optional<cp::KickInfo> kick;       // Kick: the channel (its subscriber badges)
	QString room_id;
};

struct Link {
	// UI thread. `room` stays valid only during the call.
	std::function<void(const cp::Msg &, const Room &room)> on_msg;
	// connected or not (UI thread)
	std::function<void(const QString &platform, bool connected)> on_status;
	// the channel's last messages, once, oldest first (UI thread). Only if history is set.
	std::function<void(const QVector<cp::Msg> &, const Room &room)> on_history;
	bool history = false;
};

// platform: "twitch" or "kick"; channel: lowercase login. Connects once OBS has loaded.
void want(const std::shared_ptr<Link> &link, const QString &platform, const QString &channel);

// Runs fn on OBS's UI thread soon (any thread). Dropped once OBS is closing.
void on_ui(std::function<void()> fn);
// UI thread: a QObject that lives until OBS closes, for timers.
QObject *host();
bool closing();
bool ready(); // UI thread: OBS has finished loading (the threads for images and HTTP run)

// A channel as typed ("Name", "#name", "@name" or a pasted link) -> "name"; empty: the channel
// signed in on that platform, in either plugin ("" if none). UI thread.
QString channel_of(const QString &typed, const QString &platform);

// A chatter's pronouns (pronouns.alejo.io, Twitch names): "he/him", "" for none, or nothing while
// they load (loading starts; on_loaded() runs when they're in). UI thread.
std::optional<QString> pronouns_of(const QString &login);
void on_pronouns(std::function<void()> fn);

// for the engine
void feeds_loaded();
void feeds_account_changed(); // badges come with a sign-in; Kick's key may be newer
void feeds_exit();

} // namespace ov
