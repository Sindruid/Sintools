// Chat+'s calls as the channel signed in with Sintools: moderation, sending, Helix, Kick's
// public API and YouTube's live chat. The token comes from the sign-in (si::Service::token), which renews it; when the
// platform refuses it, this asks for a fresh one once (never renews by itself: Kick hands out each
// refresh token once). Everything runs on a worker; `done` runs on the UI thread. No requests
// until the first call. The same as mod.js and api.js in the page it replaces.
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace cp {

extern const char *SIGN_IN_AGAIN[3]; // what to do when a platform refuses the sign-in
extern const char *NO_LOGIN[3];
enum { TW = 0, KK = 1, YT = 2 };

struct Me {
	QString id, login, name;
	QStringList scopes; // (Kick: empty when unknown: then try, and let Kick say no)
};

struct Answer {
	QJsonObject json; // the answer ({} for 204)
	QString error;    // "" = it worked
	long status = 0;  // HTTP status (0: no answer, or not signed in)
	bool ok() const { return error.isEmpty(); }
	// Refused for now, not for the sign-in: too many requests or sockets (Twitch's 429, as when it still
	// counts a socket that dropped a moment ago), or the platform down. Worth trying again by itself.
	// An EventSub subscription Twitch has (409: it already had it, as when an earlier try's answer got lost)
	bool subscribed() const { return ok() || status == 409; }
	bool for_now() const { return !ok() && (status == 429 || status >= 500 || error.startsWith("Can't reach")); }
};

class Api {
public:
	Api(int pf, bool signed_in);
	~Api();
	int pf() const;
	bool has_login() const;

	// Helix (Twitch: path after /helix/), Kick's /public/v1/ or YouTube's /youtube/v3/ (path after it)
	void call(const QString &method, const QString &path, const QJsonObject &body,
		  std::function<void(Answer)> done, bool has_body = true);
	void call(const QString &method, const QString &path, std::function<void(Answer)> done)
	{
		call(method, path, {}, std::move(done), false);
	}
	// who the token belongs to (nullptr: not signed in, or refused)
	void who(std::function<void(const Me *)> done);
	const Me *me() const; // once known

	// "" or what went wrong (seconds 0: a ban). YouTube: `room` is left out (its calls go to the live
	// chat, looked up), there are no replies, and unban only knows the bans made from this OBS.
	void ban(const QString &room, const QString &user, int seconds, const QString &reason,
		 std::function<void(QString)> done);
	void unban(const QString &room, const QString &user, std::function<void(QString)> done);
	void remove(const QString &room, const QString &msg_id, std::function<void(QString)> done);
	void send(const QString &room, const QString &text, const QString &reply_id, std::function<void(QString)> done);
	// the current access token, for EventSub and sindruid.com's Kick follows ("" = none)
	void token(std::function<void(QString)> done);

	struct Impl;

private:
	std::shared_ptr<Impl> d;
};

// a platform error with the sign-in hint added when it sounds like a missing permission
QString scope_hint(const QString &err, int pf);

} // namespace cp
