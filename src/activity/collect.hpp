// What the Activity dock hears: the shared chat feeds (Twitch and Kick), the signed-in Twitch
// channel's EventSub, Kick's follows (overlay/events.hpp) and YouTube's broadcasts (youtube/),
// turned into act::Ev. Opens nothing of
// its own: each socket is shared with Sintools Alerts and Sintools Chat. UI thread only.
#pragma once

#include "activity.hpp"

#include <functional>
#include <memory>

namespace act {

class Collector {
public:
	Collector();
	~Collector();

	std::function<void(Ev)> on_event;                                          // something happened
	std::function<void(const QString &gift_id, const QString &name)> on_recipient; // a gift bomb's sub
	// every chat message (Twitch, Kick; YouTube's when it listens to YouTube): platform, the chatter's login
	std::function<void(const QString &platform, const QString &login)> on_chat;

	void apply(const Cfg &c); // (re)connects to the chats and events the settings ask for
	void stop();

	static Ev sample(const QString &kind); // a made-up one, for trying the look

	struct Impl;

private:
	std::shared_ptr<Impl> d;
};

} // namespace act
