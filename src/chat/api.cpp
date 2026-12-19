#include "api.hpp"
#include "async.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"
#include "youtube/youtube.hpp"
#include "yt-web.hpp" // (api_message_id)

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>

#include <chrono>
#include <mutex>

namespace cp {

const char *SIGN_IN_AGAIN[3] = {"sign out of Twitch and back in (gear button, All settings)",
				"sign out of Kick and back in (gear button, All settings)",
				"sign out of YouTube and back in (gear button, All settings)"};
const char *NO_LOGIN[3] = {"Not signed in with Twitch: sign in from the gear button, All settings",
			   "Not signed in with Kick: sign in from the gear button, All settings",
			   "Not signed in with YouTube in Sintools: sign in from the gear button, All settings"};

static const char *PF_NAME[3] = {"Twitch", "Kick", "YouTube"};

QString scope_hint(const QString &err, int pf)
{
	static const QRegularExpression re("scope|missing|401|403|can't|unauthori", QRegularExpression::CaseInsensitiveOption);
	if (!err.isEmpty() && re.match(err).hasMatch() && !err.contains("settings"))
		return err + " (" + SIGN_IN_AGAIN[pf] + ")";
	return err;
}

struct Api::Impl {
	int pf = TW;
	std::atomic<bool> signed_in{false};
	std::mutex m; // (the worker's state)
	bool started = false;
	std::chrono::steady_clock::time_point retry_at; // not known who yet: start() tries again from then
	si::Service::Token tok;
	bool have_tok = false;
	bool told = false; // (a refused sign-in: said once in the log)
	std::shared_ptr<Me> me; // set on a worker, read on the UI thread: replaced whole, never changed
	std::shared_ptr<Me> me_ui;
	QHash<QString, QString> yt_bans; // YouTube: viewer id -> the ban made from here (UI thread)

	struct Raw {
		long status = 0;
		QJsonObject json;
		QString error;
		QString reason; // (YouTube's)
	};

	// ---- on a worker
	bool get_token(const std::string &stale)
	{
		si::Service::Token t;
		auto r = si::Service::get().token(pf == TW ? si::TWITCH : pf == KK ? si::KICK : si::YOUTUBE, stale, t);
		if (r == si::Service::TokenResult::SignedOut) {
			signed_in = false;
			return false;
		}
		if (r != si::Service::TokenResult::Ok)
			return false;
		tok = t;
		have_tok = true;
		return true;
	}
	Raw http(const std::string &method, const std::string &url, const std::string &body, bool has_body)
	{
		std::vector<std::string> h;
		if (pf == TW) {
			h.push_back("Client-Id: " + tok.client_id);
			h.push_back("Authorization: Bearer " + tok.access);
		} else {
			h.push_back("Authorization: Bearer " + tok.access);
			h.push_back("Accept: application/json");
		}
		if (has_body)
			h.push_back("Content-Type: application/json");
		auto r = st::http(method, url, h, has_body ? body : "", 15, cancel_flag());
		Raw out;
		out.status = r.status;
		QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(r.body));
		out.json = doc.object();
		if (!r.status)
			out.error = QString("Can't reach ") + PF_NAME[pf];
		else if (!r.ok()) {
			QString m = out.json.value("message").toString();
			if (m.isEmpty())
				m = out.json.value("error").toString();
			// Google's: {"error": {"message", "errors": [{"reason"}]}}
			QJsonObject ge = out.json.value("error").toObject();
			if (!ge.isEmpty()) {
				out.reason = ge.value("errors").toArray().at(0).toObject().value("reason").toString();
				m = out.reason == "quotaExceeded" ? QString("Today's YouTube allowance is used up")
				    : out.reason == "liveChatEnded" || out.reason == "liveChatNotFound"
					    ? QString("The YouTube live chat is over")
				    : out.reason == "rateLimitExceeded" ? QString("Too fast for YouTube: try again in a moment")
									: ge.value("message").toString();
			}
			out.error = m.isEmpty() ? QString("HTTP %1").arg(r.status) : m;
		}
		return out;
	}
	// who the token belongs to. No answer at all (offline for a moment) keeps who it was.
	void validate()
	{
		std::shared_ptr<Me> who;
		if (have_tok && pf == YT) { // (who it is comes with the sign-in: no call, no quota)
			if (!tok.user_id.empty()) {
				who = std::make_shared<Me>();
				who->id = "y" + QString::fromStdString(tok.user_id);
				who->login = QString::fromStdString(tok.login).toLower();
				who->name = QString::fromStdString(tok.login);
			}
		} else if (have_tok) {
			if (pf == TW) {
				auto r = st::http("GET", "https://id.twitch.tv/oauth2/validate",
						  {"Authorization: OAuth " + tok.access}, "", 15, cancel_flag());
				if (!r.status)
					return;
				QJsonObject v = QJsonDocument::fromJson(QByteArray::fromStdString(r.body)).object();
				if (!v.value("user_id").toString().isEmpty()) {
					who = std::make_shared<Me>();
					who->id = v.value("user_id").toString();
					who->login = v.value("login").toString();
					who->name = who->login;
					for (auto s : v.value("scopes").toArray())
						who->scopes << s.toString();
				} else if (!stopping() && !told) {
					told = true;
					st::info("Chat+: Twitch refused the sign-in: %s", SIGN_IN_AGAIN[TW]);
				}
			} else {
				Raw u = http("GET", "https://api.kick.com/public/v1/users", "", false);
				if (!u.status)
					return;
				QJsonObject d = u.json.value("data").toArray().at(0).toObject();
				if (!d.isEmpty()) {
					Raw i = http("POST", "https://api.kick.com/oauth/token/introspect", "", false);
					who = std::make_shared<Me>();
					who->id = "k" + QString::number((qint64)d.value("user_id").toDouble());
					QString login = QString::fromStdString(tok.login);
					who->name = d.value("name").toString();
					who->login = (login.isEmpty() ? who->name : login).toLower();
					who->scopes = i.json.value("data").toObject().value("scope").toString().split(
						QRegularExpression("\\s+"), Qt::SkipEmptyParts);
				} else if (!stopping() && !told) {
					told = true;
					st::info("Chat+: Kick refused the sign-in: %s", SIGN_IN_AGAIN[KK]);
				}
			}
		}
		me = who;
	}
	// who the token belongs to, as the workers have it (another worker may be replacing it)
	std::shared_ptr<Me> me_now()
	{
		std::lock_guard<std::mutex> g(m);
		return me;
	}
	// (under m) once it's known who is signed in, nothing; until then, a try every 30 s at most (a
	// token the sign-in couldn't give yet, or no answer, isn't for the rest of the run)
	void start()
	{
		if (!signed_in || (started && me))
			return;
		auto now = std::chrono::steady_clock::now();
		if (started && now < retry_at)
			return;
		started = true;
		retry_at = now + std::chrono::seconds(30);
		if (get_token(""))
			validate();
	}
	// a call, with one fresh token when the platform refuses this one
	Raw call(const std::string &method, const std::string &url, const std::string &body, bool has_body)
	{
		std::lock_guard<std::mutex> g(m);
		start();
		if (!have_tok)
			return Raw{0, {}, NO_LOGIN[pf], {}};
		Raw r = http(method, url, body, has_body);
		if (r.status == 401) {
			std::string old = tok.access;
			if (get_token(old)) {
				if (pf == TW)
					validate();
				r = http(method, url, body, has_body);
			}
		}
		return r;
	}
};

Api::Api(int pf, bool signed_in) : d(std::make_shared<Impl>())
{
	d->pf = pf;
	d->signed_in = signed_in;
}

Api::~Api() = default;

int Api::pf() const
{
	return d->pf;
}

bool Api::has_login() const
{
	return d->signed_in;
}

const Me *Api::me() const
{
	return d->me_ui.get();
}

static void call_(std::shared_ptr<Api::Impl> d, const QString &method, const QString &path, const QJsonObject &body,
		  std::function<void(Answer)> done, bool has_body = true)
{
	if (!d->signed_in) {
		done(Answer{{}, NO_LOGIN[d->pf]});
		return;
	}
	std::string url = (d->pf == TW   ? std::string("https://api.twitch.tv/helix/")
			   : d->pf == KK ? std::string("https://api.kick.com/public/v1/")
					 : si::youtube_api() + "/") +
			  path.toStdString();
	std::string b = has_body ? QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString() : "";
	std::string mth = method.toStdString();
	auto d2 = d;
	run_bg(Pool::Api, [d2, mth, url, b, has_body, done] {
		Api::Impl::Raw r = d2->call(mth, url, b, has_body);
		auto me = d2->me_now();
		post_ui([d2, r, me, done] {
			d2->me_ui = me;
			done(Answer{r.json, r.error, r.status});
		});
	});
}

static void call_(std::shared_ptr<Api::Impl> d, const QString &method, const QString &path,
		  std::function<void(Answer)> done)
{
	call_(std::move(d), method, path, {}, std::move(done), false);
}

static void who_(std::shared_ptr<Api::Impl> d, std::function<void(const Me *)> done)
{
	if (!d->signed_in) {
		done(nullptr);
		return;
	}
	auto d2 = d;
	run_bg(Pool::Api, [d2, done] {
		{
			std::lock_guard<std::mutex> g(d2->m);
			d2->start();
		}
		auto me = d2->me_now();
		post_ui([d2, me, done] {
			d2->me_ui = me;
			done(me.get());
		});
	});
}

void Api::call(const QString &method, const QString &path, const QJsonObject &body, std::function<void(Answer)> done,
	       bool has_body)
{
	call_(d, method, path, body, std::move(done), has_body);
}

void Api::who(std::function<void(const Me *)> done)
{
	who_(d, std::move(done));
}

void Api::token(std::function<void(QString)> done)
{
	if (!d->signed_in) {
		done({});
		return;
	}
	auto d2 = d;
	run_bg(Pool::Api, [d2, done] {
		QString t;
		std::shared_ptr<Me> me;
		{
			std::lock_guard<std::mutex> g(d2->m);
			d2->start();
			// (the sign-in renews it when it's about to run out)
			if (d2->me && d2->get_token(""))
				t = QString::fromStdString(d2->tok.access);
			me = d2->me;
		}
		post_ui([d2, me, t, done] {
			d2->me_ui = me;
			done(t);
		});
	});
}

static QString enc(const QString &s)
{
	return QString::fromLatin1(QUrl::toPercentEncoding(s));
}
static QString num(QString id)
{
	if (id.startsWith('k') || id.startsWith('y'))
		id.remove(0, 1);
	return id;
}

// YouTube's live-chat calls need the chat's id (looked up on a worker: yt::chat_id). One that says
// the chat is gone looks it up again once (a new stream has a new chat).
static void yt_chat(std::shared_ptr<Api::Impl> d, const std::string &method, std::function<std::string(const std::string &)> url,
		    std::function<QJsonObject(const std::string &)> body, std::function<void(Answer)> done)
{
	if (!d->signed_in) {
		done(Answer{{}, NO_LOGIN[YT]});
		return;
	}
	run_bg(Pool::Api, [d, method, url, body, done] {
		Api::Impl::Raw r;
		for (int attempt = 0; attempt < 2; attempt++) {
			std::string chat = yt::chat_id(attempt > 0);
			if (chat.empty()) {
				r = Api::Impl::Raw{0, {}, "Nothing is live on YouTube right now", {}};
				break;
			}
			QJsonObject b = body ? body(chat) : QJsonObject();
			std::string bs = b.isEmpty() ? "" : QJsonDocument(b).toJson(QJsonDocument::Compact).toStdString();
			r = d->call(method, si::youtube_api() + url(chat), bs, !bs.empty());
			if (r.reason != "liveChatEnded" && r.reason != "liveChatNotFound" && r.reason != "liveChatDisabled")
				break;
		}
		auto me = d->me_now();
		post_ui([d, r, me, done] {
			d->me_ui = me;
			done(Answer{r.json, r.error, r.status});
		});
	});
}

void Api::ban(const QString &room, const QString &user, int seconds, const QString &reason,
	      std::function<void(QString)> done)
{
	int pf = d->pf;
	if (pf == YT) {
		QString cid = num(user);
		yt_chat(
			d, "POST", [](const std::string &) { return std::string("/liveChat/bans?part=snippet"); },
			[cid, seconds](const std::string &chat) {
				QJsonObject sn{{"liveChatId", QString::fromStdString(chat)},
					       {"type", seconds > 0 ? "temporary" : "permanent"},
					       {"bannedUserDetails", QJsonObject{{"channelId", cid}}}};
				if (seconds > 0)
					sn["banDurationSeconds"] = seconds;
				return QJsonObject{{"snippet", sn}};
			},
			[d2 = d, user, cid, done](Answer a) {
				QString id = a.json.value("id").toString();
				if (a.ok() && !id.isEmpty())
					d2->yt_bans.insert(user, id);
				if (a.ok())
					yt::removed({}, cid);
				done(a.error);
			});
		return;
	}
	who_(d, [d2 = d, pf, room, user, seconds, reason, done](const Me *me) {
		if (!me) {
			done(NO_LOGIN[pf]);
			return;
		}
		auto can = [me, pf](const char *s) { return (pf == KK && me->scopes.isEmpty()) || me->scopes.contains(s); };
		if (pf == TW) {
			if (!can("moderator:manage:banned_users")) {
				done(QString("The Twitch sign-in can't ban: ") + SIGN_IN_AGAIN[TW]);
				return;
			}
			QJsonObject data{{"user_id", user}};
			if (seconds > 0)
				data["duration"] = seconds;
			if (!reason.isEmpty())
				data["reason"] = reason;
			call_(d2, "POST", "moderation/bans?broadcaster_id=" + enc(room) + "&moderator_id=" + enc(me->id),
			     QJsonObject{{"data", data}}, [done](Answer a) { done(a.error); });
		} else {
			if (!can("moderation:ban")) {
				done(QString("The Kick sign-in can't ban: ") + SIGN_IN_AGAIN[KK]);
				return;
			}
			QJsonObject b{{"broadcaster_user_id", num(room.isEmpty() ? me->id : room).toLongLong()},
				      {"user_id", num(user).toLongLong()}};
			if (seconds > 0)
				b["duration"] = std::min(10080, std::max(1, (int)std::lround(seconds / 60.0)));
			if (!reason.isEmpty())
				b["reason"] = reason.left(100);
			call_(d2, "POST", "moderation/bans", b, [done](Answer a) { done(a.error); });
		}
	});
}

void Api::unban(const QString &room, const QString &user, std::function<void(QString)> done)
{
	int pf = d->pf;
	if (pf == YT) {
		QString ban = d->yt_bans.value(user);
		if (ban.isEmpty()) {
			done("Lift this ban in YouTube Studio: only bans made here can be lifted here");
			return;
		}
		call_(d, "DELETE", "liveChat/bans?id=" + enc(ban), [d2 = d, user, done](Answer a) {
			if (a.ok())
				d2->yt_bans.remove(user);
			done(a.error);
		});
		return;
	}
	who_(d, [d2 = d, pf, room, user, done](const Me *me) {
		if (!me) {
			done(NO_LOGIN[pf]);
			return;
		}
		if (pf == TW) {
			if (!me->scopes.contains("moderator:manage:banned_users")) {
				done(QString("The Twitch sign-in can't unban: ") + SIGN_IN_AGAIN[TW]);
				return;
			}
			call_(d2, "DELETE",
			     "moderation/bans?broadcaster_id=" + enc(room) + "&moderator_id=" + enc(me->id) + "&user_id=" + enc(user),
			     [done](Answer a) { done(a.error); });
		} else {
			if (!me->scopes.isEmpty() && !me->scopes.contains("moderation:ban")) {
				done(QString("The Kick sign-in can't unban: ") + SIGN_IN_AGAIN[KK]);
				return;
			}
			call_(d2, "DELETE", "moderation/bans",
			     QJsonObject{{"broadcaster_user_id", num(room.isEmpty() ? me->id : room).toLongLong()},
					 {"user_id", num(user).toLongLong()}},
			     [done](Answer a) { done(a.error); });
		}
	});
}

void Api::remove(const QString &room, const QString &msg_id, std::function<void(QString)> done)
{
	int pf = d->pf;
	if (!d->signed_in) {
		done(QString("not signed in with ") + PF_NAME[pf]);
		return;
	}
	if (pf == YT) {
		if (msg_id.isEmpty())
			return done("no message");
		auto del = [d2 = d, msg_id, done](const QString &api_id) {
			call_(d2, "DELETE", "liveChat/messages?id=" + enc(api_id), [msg_id, done](Answer a) {
				if (a.ok())
					yt::removed(msg_id);
				done(a.error);
			});
		};
		if (msg_id.startsWith("LCC.")) { // (a Data API id)
			del(msg_id);
			return;
		}
		// The chat is read from YouTube's chat page, whose message ids aren't the Data API's: find it in
		// the chat's recent messages (5 units) first
		yt_chat(
			d, "GET",
			[](const std::string &chat) {
				return "/liveChat/messages?liveChatId=" + QUrl::toPercentEncoding(QString::fromStdString(chat)).toStdString() +
				       "&part=id&maxResults=2000";
			},
			nullptr,
			[msg_id, del, done](Answer a) {
				if (!a.ok())
					return done(a.error);
				std::vector<std::string> ids;
				for (auto v : a.json.value("items").toArray())
					ids.push_back(v.toObject().value("id").toString().toStdString());
				std::string id = ytweb::api_message_id(ids, msg_id.toStdString());
				if (id.empty())
					return done("YouTube didn't list that message (deleted already?)");
				del(QString::fromStdString(id));
			});
		return;
	}
	who_(d, [d2 = d, pf, room, msg_id, done](const Me *me) {
		if (!me) {
			done(NO_LOGIN[pf]);
			return;
		}
		if (msg_id.isEmpty()) {
			done("no message");
			return;
		}
		if (pf == TW) {
			if (!me->scopes.contains("moderator:manage:chat_messages")) {
				done(QString("the Twitch sign-in can't delete messages: ") + SIGN_IN_AGAIN[TW]);
				return;
			}
			call_(d2, "DELETE",
			     "moderation/chat?broadcaster_id=" + enc(room) + "&moderator_id=" + enc(me->id) + "&message_id=" + enc(msg_id),
			     [done](Answer a) { done(a.error); });
		} else {
			if (!me->scopes.isEmpty() && !me->scopes.contains("moderation:chat_message:manage")) {
				done(QString("the Kick sign-in can't delete messages: ") + SIGN_IN_AGAIN[KK]);
				return;
			}
			call_(d2, "DELETE", "chat/" + enc(msg_id), [done](Answer a) { done(a.error); });
		}
	});
}

void Api::send(const QString &room, const QString &text, const QString &reply_id, std::function<void(QString)> done)
{
	int pf = d->pf;
	if (pf == YT) { // (no replies on YouTube: the box puts their @name in front instead)
		QString t = text.left(200);
		yt_chat(
			d, "POST", [](const std::string &) { return std::string("/liveChat/messages?part=snippet"); },
			[t](const std::string &chat) {
				return QJsonObject{{"snippet", QJsonObject{{"liveChatId", QString::fromStdString(chat)},
									  {"type", "textMessageEvent"},
									  {"textMessageDetails", QJsonObject{{"messageText", t}}}}}};
			},
			[done](Answer a) { done(a.error); });
		return;
	}
	who_(d, [d2 = d, pf, room, text, reply_id, done](const Me *me) {
		if (!me) {
			done(NO_LOGIN[pf]);
			return;
		}
		if (pf == TW) {
			if (!me->scopes.contains("user:write:chat")) {
				done(QString("The Twitch sign-in can't chat: ") + SIGN_IN_AGAIN[TW]);
				return;
			}
			QJsonObject b{{"broadcaster_id", room}, {"sender_id", me->id}, {"message", text}};
			if (!reply_id.isEmpty())
				b["reply_parent_message_id"] = reply_id;
			call_(d2, "POST", "chat/messages", b, [done](Answer a) {
				if (!a.ok()) {
					done(a.error);
					return;
				}
				QJsonObject d0 = a.json.value("data").toArray().at(0).toObject();
				if (!d0.isEmpty() && !d0.value("is_sent").toBool()) {
					QString why = d0.value("drop_reason").toObject().value("message").toString();
					done(why.isEmpty() ? "Twitch didn't send it" : why);
					return;
				}
				done({});
			});
		} else {
			if (!me->scopes.isEmpty() && !me->scopes.contains("chat:write")) {
				done(QString("The Kick sign-in can't chat: ") + SIGN_IN_AGAIN[KK]);
				return;
			}
			QJsonObject b{{"broadcaster_user_id", num(room.isEmpty() ? me->id : room).toLongLong()},
				      {"content", text.left(500)},
				      {"type", "user"}};
			if (!reply_id.isEmpty())
				b["reply_to_message_id"] = reply_id;
			call_(d2, "POST", "chat", b, [done](Answer a) {
				if (!a.ok()) {
					done(a.error);
					return;
				}
				QJsonValue sent = a.json.value("data").toObject().value("is_sent");
				done(sent.isBool() && !sent.toBool() ? "Kick didn't send it" : QString());
			});
		}
	});
}

} // namespace cp
