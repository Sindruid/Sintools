// Moderating from the Screen overlay and Screen chat's page (see mod.hpp).
#include "mod.hpp"

#include "chat/api.hpp"
#include "async.hpp"
#include "server.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <obs-module.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace scr::mod {
namespace {

// One Api per platform, made again when who is signed in changes (UI thread)
struct Slot {
	std::unique_ptr<cp::Api> api;
	bool signed_in = false;
	QString login;
};
Slot g_api[2];
std::atomic<bool> closing{false};

cp::Api *api_for(int pf)
{
	si::Service &s = si::Service::get();
	int spf = pf == cp::KK ? si::KICK : si::TWITCH;
	bool in = s.signed_in(spf);
	QString login = in ? s.login(spf) : QString();
	Slot &sl = g_api[pf];
	if (!sl.api || sl.signed_in != in || sl.login != login) {
		sl.api = std::make_unique<cp::Api>(pf, in);
		sl.signed_in = in;
		sl.login = login;
	}
	return sl.api.get();
}

QString enc(const QString &s)
{
	return QString::fromLatin1(QUrl::toPercentEncoding(s));
}

std::string answer(const QString &err, const QString &said)
{
	QJsonObject o;
	if (err.isEmpty()) {
		o["ok"] = true;
		o["said"] = said;
	} else {
		o["error"] = err;
	}
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

// Twitch logins -> their ids, for the channel Screen chat shows (from Helix, once each; UI thread)
std::map<QString, QString> tw_ids;

// The channel the page shows on `pf`: its room id, then fn(room, error) (UI thread)
void page_room(int pf, const QString &login, const QString &kick_user,
	       std::function<void(const QString &room, const QString &err)> fn)
{
	if (login.isEmpty())
		return fn({}, pf == cp::KK ? "The External Chat URL shows no Kick chat." : "The External Chat URL shows no Twitch chat.");
	if (pf == cp::KK) {
		if (kick_user.isEmpty() || kick_user == "0")
			return fn({}, "Couldn't find that Kick channel. Try again in a minute.");
		return fn("k" + kick_user, {});
	}
	auto it = tw_ids.find(login);
	if (it != tw_ids.end())
		return fn(it->second, {});
	if (closing)
		return fn({}, "OBS is closing.");
	cp::Api *a = api_for(pf);
	a->call("GET", "users?login=" + enc(login), [login, fn](cp::Answer r) {
		QString id = r.json.value("data").toArray().at(0).toObject().value("id").toString();
		if (id.isEmpty())
			return fn({}, r.ok() ? "Couldn't find that Twitch channel." : cp::scope_hint(r.error, cp::TW));
		tw_ids[login] = id;
		fn(id, {});
	});
}

bool id_like(const QString &s, int most)
{
	static const QRegularExpression re("^[A-Za-z0-9_-]+$");
	return !s.isEmpty() && s.size() <= most && re.match(s).hasMatch();
}

} // namespace

QString duration(int s)
{
	if (s < 60)
		return QString::number(s) + "s";
	if (s < 3600)
		return QString::number(std::llround(s / 60.0)) + "m";
	if (s < 86400)
		return QString::number(std::llround(s / 3600.0)) + "h";
	return QString::number(std::llround(s / 86400.0)) + "d";
}

QString why_not(const Target &t, const QString &what)
{
	if (t.platform == "youtube")
		return "YouTube chat can't be moderated from here.";
	if (t.platform != "twitch" && t.platform != "kick" && t.platform != "test")
		return "This line isn't a chat message.";
	if (what == "pop")
		return t.login.isEmpty() ? "No viewer to show." : QString();
	if (what == "del")
		return t.id.isEmpty() ? "This message can't be deleted." : QString();
	if (t.user.isEmpty())
		return "No viewer on this line.";
	if (!t.room.isEmpty() && t.user == t.room)
		return "Your own message.";
	if (what == "warn" && t.platform == "kick")
		return "Kick has no warnings.";
	return {};
}

void run(const Target &t, const QString &what, int seconds, const QString &reason,
	 std::function<void(const QString &err, const QString &said)> done)
{
	QString no = why_not(t, what);
	if (!no.isEmpty())
		return done(no, {});
	if (what == "pop" && t.platform == "test")
		return done({}, "Their viewer card would open in your browser (test chat)");
	if (what == "pop") {
		// Kick has no viewer card page: theirs is their channel page. Twitch's needs the channel's
		// login (the one the chat shows, else the signed-in one).
		QString chan = !t.channel.isEmpty() ? t.channel : si::Service::get().login(si::TWITCH);
		if (t.platform == "kick")
			st::open_url("https://kick.com/" + enc(t.login).toStdString());
		else if (t.platform == "twitch")
			st::open_url("https://www.twitch.tv/popout/" + enc(chan.isEmpty() ? t.login : chan).toStdString() +
				     "/viewercard/" + enc(t.login).toStdString());
		return done({}, "Opened in your browser");
	}
	QString said = what == "del"    ? "Deleted"
		       : what == "t"    ? "Timed out for " + duration(seconds)
		       : what == "ban"  ? "Banned"
		       : what == "unban" ? "Unbanned"
		       : what == "warn" ? "Warned: they have to acknowledge it before they can chat again"
					: QString();
	if (said.isEmpty())
		return done("Unknown action.", {});
	if (what == "t" && (seconds < 1 || seconds > 1209600))
		return done("A timeout is 1 second to 2 weeks.", {});
	if (what == "warn" && reason.trimmed().isEmpty())
		return done("A warning needs a reason.", {});
	if (t.platform == "test")
		return done({}, said + " (test chat: nothing was sent)");
	if (closing)
		return done("OBS is closing.", {}); // (no new Api once exit() dropped them)
	const int pf = t.platform == "kick" ? cp::KK : cp::TW;
	cp::Api *m = api_for(pf);
	auto back = [done, said, pf](QString e) {
		if (closing)
			return;
		if (e.isEmpty())
			done({}, said);
		else
			done(cp::scope_hint(e, pf), {});
	};
	if (what == "del") {
		m->remove(t.room, t.id, [back, pf](QString e) {
			back(e.isEmpty() ? QString() : QString("Couldn't delete it (%1?)").arg(cp::SIGN_IN_AGAIN[pf]));
		});
	} else if (what == "t" || what == "ban") {
		m->ban(t.room, t.user, what == "t" ? seconds : 0, "", back);
	} else if (what == "unban") {
		m->unban(t.room, t.user, back);
	} else if (what == "warn") {
		QString room = t.room, user = t.user, why = reason.trimmed().left(500);
		// (not `m` in here: api_for() makes a new Api when the sign-in changes, and exit() drops it,
		// while who() is still out)
		m->who([pf, room, user, why, back](const cp::Me *me) {
			if (closing)
				return;
			if (!me)
				return back(cp::NO_LOGIN[cp::TW]);
			QString mid = me->id;
			api_for(pf)->call("POST", "moderation/warnings?broadcaster_id=" + enc(room) + "&moderator_id=" + enc(mid),
					  QJsonObject{{"data", QJsonObject{{"user_id", user}, {"reason", why}}}},
					  [back](cp::Answer a) { back(a.error); });
		});
	}
}

std::string page_call(const std::string &body)
{
	QJsonObject a = QJsonDocument::fromJson(QByteArray::fromStdString(body)).object();
	QString what = a.value("what").toString(), platform = a.value("platform").toString();
	Target t;
	t.platform = platform;
	t.user = a.value("user").toString();
	t.login = a.value("login").toString().toLower();
	t.name = a.value("name").toString().left(64);
	t.id = a.value("id").toString();
	int seconds = a.value("seconds").toInt();
	QString reason = a.value("reason").toString().left(500);
	if (platform != "twitch" && platform != "kick")
		return answer("Only Twitch and Kick chat can be moderated.", {});
	static const QStringList verbs{"del", "t", "warn", "ban", "unban", "pop"};
	if (!verbs.contains(what))
		return answer("Unknown action.", {});
	// (what a page sends is checked: ids are short and plain, the login is a login)
	if ((!t.user.isEmpty() && !id_like(t.user, 40)) || (!t.id.isEmpty() && !id_like(t.id, 80)) ||
	    (!t.login.isEmpty() && !id_like(t.login, 40)))
		return answer("That doesn't look like a chat message.", {});

	// The channels the page shows, as the page was told them (Kick's ids from kick.com, cached)
	QJsonObject cfg = QJsonDocument::fromJson(QByteArray::fromStdString(st::screenchat_config())).object();
	const int pf = platform == "kick" ? cp::KK : cp::TW;
	QString login = cfg.value(platform).toString();
	QJsonValue kuid = cfg.value("kickInfo").toObject().value("userId");
	QString kick_user = kuid.isDouble() ? QString::number((qint64)kuid.toDouble()) : QString();

	auto pr = std::make_shared<std::promise<std::string>>();
	auto fut = pr->get_future();
	auto once = std::make_shared<std::once_flag>();
	auto finish = [pr, once](std::string s) { std::call_once(*once, [&] { pr->set_value(std::move(s)); }); };
	cp::post_ui([=] {
		if (closing)
			return finish(answer("OBS is closing.", {}));
		page_room(pf, login, kick_user, [=](const QString &room, const QString &err) {
			if (!err.isEmpty())
				return finish(answer(err, {}));
			Target tt = t;
			tt.room = room;
			tt.channel = login;
			run(tt, what, seconds, reason, [finish](const QString &e, const QString &said) { finish(answer(e, said)); });
		});
	});
	// (the page server waits for its connections when OBS closes: never sit here past that)
	for (int i = 0; i < 150; i++) {
		if (fut.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready)
			return fut.get();
		if (st::server::is_stopping() || cp::stopping())
			return answer("OBS is closing.", {});
	}
	return answer("Twitch or Kick didn't answer in time. Try again.", {});
}

void exit()
{
	closing = true;
	for (Slot &s : g_api)
		s = Slot{};
}

} // namespace scr::mod
