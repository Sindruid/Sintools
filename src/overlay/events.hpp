// Sintools Alerts' and the Activity dock's events, beside the shared chat feed (feed.hpp): Twitch's over EventSub and
// Kick's follows through sindruid.com. UI thread, except want_events() and want_kick_follows().
#pragma once

#include "feed.hpp" // (obs-shared/sintools-chat/: want(), on_ui(), host(), channel_of())

#include <QJsonObject>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

namespace ov {

// The signed-in Twitch channel's EventSub events, whatever channel the overlay shows:
// channel.follow, channel.channel_points_custom_reward_redemption.add,
// channel.hype_train.begin/progress/end, channel.bits.use, channel.charity_campaign.donate and
// channel.shoutout.receive, and for the Activity dock
// channel.channel_points_automatic_reward_redemption.add and channel.ad_break.begin. One socket for every overlay; each type the sign-in has no scope for is
// left out (and logged). A follow comes once per follower per OBS run.
struct EventLink {
	std::function<void(const QString &type, const QJsonObject &event)> on_event; // UI thread
};
void want_events(const std::shared_ptr<EventLink> &link);

// Twitch's EventSub socket, one for all of Sintools: the links above, the Activity dock and Chat+
// (each Chat+ dock its own link). Twitch allows 3 sockets per sign-in and OBSPETS takes one; with
// one here, a spare is left for when Twitch still counts one that just dropped.
//
// A link says which subscriptions it wants (type, version, condition); each is subscribed once
// however many want it, a notification goes to every link that wants it (matched by its condition,
// so a Chat+ dock on another channel gets that channel's), and one nobody wants any more is
// deleted 10 s later (so a Chat+ dock that starts again with new settings keeps them). The socket
// runs while something is wanted and Twitch is signed in. UI thread.
struct EsSub {
	QString type, version;
	QJsonObject condition;
};
enum class EsState {
	Waiting, // not yet: the socket is opening, or a request is out
	On,
	ForNow,  // Twitch refused it for the moment (429: most often a socket it still counts): tried again
	Off,     // refused (a scope, not a mod there) or revoked; `error` says why
};
struct EsLink {
	std::function<void(const QString &type, const QJsonObject &event)> on_event;
	std::function<void(const EsSub &sub, EsState state, const QString &error)> on_state; // each change
};
void es_want(const std::shared_ptr<EsLink> &link, const std::vector<EsSub> &subs); // all of its; {}: none

// Kick follows of the signed-in Kick channel: Kick's chat socket never says who followed, so they
// come from sindruid.com, which takes Kick's follow webhooks and pushes each one over a WebSocket
// (opened with the Kick login). One for all of Sintools: the alerts, the Activity dock and Chat+.
struct KickFollowLink {
	std::function<void(const QString &user_id, const QString &login, const QString &name)> on_follow; // UI thread
	std::function<void(const QString &text)> on_say; // why there are none ("": they work), each change
};
void want_kick_follows(const std::shared_ptr<KickFollowLink> &link);

// The channel Sintools Alerts and the Activity dock listen to on a platform: always the signed-in
// one, so a typo in a source's channel box can't send them to an empty chat. `typed` is used only
// while that platform isn't signed in (an account that only reads a public chat). Any thread.
QString own_channel(const QString &typed, const QString &platform);

void events_loaded();
void events_account_changed();
void events_exit(); // OBS is closing: before the chat engine's exit

} // namespace ov
