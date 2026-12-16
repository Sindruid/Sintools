// One chat event from either platform, in Twitch's IRC shape (as twitch.js and kick.js gave the
// page): Kick's events are mapped onto the same commands and tags (kick.cpp), with "k" in front of
// Kick's user and room ids so they never clash with Twitch's.
#pragma once

#include <QHash>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class QJsonObject;

namespace cp {

struct Msg {
	QString platform = "twitch"; // "twitch", "kick" or "youtube"
	QString cmd, nick, chan, text;
	QHash<QString, QString> tags;
	struct Img {
		QString url, title;
	};
	QVector<Img> kick_badges; // Kick: the badge images the viewer picked to show

	QString tag(const char *k) const { return tags.value(QString::fromLatin1(k)); }
	bool has(const char *k) const { return tags.contains(QString::fromLatin1(k)); }
	void set(const char *k, const QString &v) { tags.insert(QString::fromLatin1(k), v); }
	bool kick() const { return platform == QLatin1String("kick"); }
	bool youtube() const { return platform == QLatin1String("youtube"); }
};

// One YouTube line as the readers broadcast it ({id, uid, user, text, kind, owner, mod, member,
// amount, ts}), in the same shape: platform "youtube", user ids "y" + the channel id, badges
// broadcaster/moderator/subscriber with version "yt", "yt-tag" = the amount, "member", "gift" or
// "jewels", "yt-kind" = the line's kind, "yt-amount" = its amount as shown, and anything but plain
// chat a highlighted message.
Msg yt_msg(const QJsonObject &l);

// "@a=1;b=x\sy :nick!u@h CMD #chan :text"
Msg irc_parse(const QString &line);

// Text split by the emotes tag ("id:0-4,6-10/id2:..."); positions count code points. Kick's
// emotes come in the same tag with ids "kick_<id>".
struct Part {
	QString text;  // text, or the emote's name
	QString emote; // the emote's image URL ("" = text)
};
QVector<Part> split_emotes(const QString &text, const QString &tag, bool animated, int scale);

// Twitch's chat over IRC, anonymous and read-only: one socket, reconnecting with backoff. Status
// is "connected" or "disconnected".
class TwitchChat {
public:
	TwitchChat(const QString &channel, std::function<void(const Msg &)> on_msg,
		   std::function<void(bool connected)> on_status);
	~TwitchChat();
	struct Impl;

private:
	std::shared_ptr<Impl> d;
};

} // namespace cp
