// Kick's chat, anonymous and read-only, over Kick's own Pusher socket (what kick.com reads chat
// with). Every event becomes a Msg in Twitch's IRC shape (msg.hpp). The same as kick.js in the
// page it replaces.
//
// Events used: ChatMessageEvent, MessageDeletedEvent, UserBannedEvent, UserUnbannedEvent,
// ChatroomClearEvent, SubscriptionEvent, GiftedSubscriptionsEvent, StreamHostedEvent,
// RewardRedeemedEvent, KicksGifted, ChatSettingsChanged (and the older ChatroomUpdatedEvent). Extra
// commands beside Twitch's: REDEEM (a channel-point reward), KICKS (a Kicks gift), UNBAN.
#pragma once

#include "msg.hpp"

#include <QJsonObject>

#include <functional>
#include <memory>
#include <optional>

namespace cp {

struct KickInfo {
	QString slug, name, avatar;
	qint64 channel_id = 0, user_id = 0, chatroom_id = 0;
	QString room_id; // "k<user id>"
	struct SubBadge {
		int months = 0;
		QString url;
	};
	QVector<SubBadge> sub_badges; // most months first
	QHash<QString, QString> modes; // as ROOMSTATE tags
};

namespace kick {

// kick.com's channel API -> the channel, or nothing (done on the UI thread)
void info(const QString &slug, std::function<void(std::optional<KickInfo>)> done);
// the last messages, oldest first
void history(const KickInfo &k, std::function<void(QVector<Msg>)> done);
// one Pusher event -> messages (none for events Chat+ doesn't show)
QVector<Msg> event(const QString &name, const QJsonObject &d, const KickInfo &k);
// "[emote:123:name] hi" -> text "name hi", emotes tag "kick_123:0-3"
void emotes(const QString &content, QString &text, QString &tag);
// a small icon for Kick's role badges (Kick draws these itself): SVG, "" when there's none
QByteArray badge_svg(const QString &type);
// Kick's Pusher app key and cluster, when a newer one is known (UI thread)
void set_pusher(const std::string &key, const std::string &cluster);
// A channel's ids, known without asking kick.com: info() falls back on them (UI thread)
void know(const KickInfo &k);

} // namespace kick

class KickChat {
public:
	// Looks the channel up (again and again, until kick.com answers), then connects.
	// on_info comes once, with the channel.
	KickChat(const QString &slug, std::function<void(const KickInfo &)> on_info,
		 std::function<void(const Msg &)> on_msg, std::function<void(bool connected)> on_status);
	~KickChat();
	struct Impl;

private:
	std::shared_ptr<Impl> d;
};

} // namespace cp
