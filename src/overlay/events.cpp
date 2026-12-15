// Sintools' alerts: Twitch's events over EventSub and Kick's follows (see events.hpp). Chat itself
// comes from the shared chat feed (obs-shared/sintools-chat/feed.cpp).
#include "events.hpp"
#include "chat/api.hpp"
#include "async.hpp"
#include "ws.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <obs-module.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cstdlib>

namespace ov {

namespace {

bool g_loaded = false, g_closed = false; // (UI thread, like everything below)
QTimer *g_sweep = nullptr;

QJsonObject jobj(const std::string &b)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(b)).object();
}

template<class T> void prune(std::vector<std::weak_ptr<T>> &v)
{
	v.erase(std::remove_if(v.begin(), v.end(), [](const std::weak_ptr<T> &w) { return w.expired(); }), v.end());
}

// ------------------------------------------------------------------ Twitch events (EventSub)

struct Events {
	std::vector<std::weak_ptr<EventLink>> links;
	std::unique_ptr<cp::Api> api;
	std::shared_ptr<cp::WebSocket> ws;
	QString login; // whose events (the signed-in channel)
	QString sid, uid;
	QStringList scopes;
	QSet<QString> seen; // followers this run
	int wait = 5000;
	int gen = 0; // each start and stop: callbacks of an older run do nothing
	bool running = false, told_off = false;
	QTimer *dead = nullptr; // no keepalive for too long: open again
} g_ev;

const char *ES_URL = "wss://eventsub.wss.twitch.tv/ws?keepalive_timeout_seconds=600";

struct EvSub {
	const char *type, *version, *scope;
	bool mod_id;
};
const EvSub EV_SUBS[] = {
	{"channel.follow", "2", "moderator:read:followers", true},
	{"channel.channel_points_custom_reward_redemption.add", "1", "channel:read:redemptions", false},
	{"channel.hype_train.begin", "2", "channel:read:hype_train", false},
	{"channel.hype_train.progress", "2", "channel:read:hype_train", false},
	{"channel.hype_train.end", "2", "channel:read:hype_train", false},
	{"channel.bits.use", "1", "bits:read", false},
	{"channel.charity_campaign.donate", "1", "channel:read:charity", false},
	{"channel.shoutout.receive", "1", "moderator:read:shoutouts", true},
	// the Activity dock's (alerts leave them out)
	{"channel.channel_points_automatic_reward_redemption.add", "2", "channel:read:redemptions", false},
	{"channel.ad_break.begin", "1", "channel:read:ads", false},
};

void ev_open(const QString &url, bool fresh);

void ev_stop()
{
	g_ev.gen++;
	g_ev.running = false;
	if (g_ev.ws)
		g_ev.ws->close();
	g_ev.ws = nullptr;
	g_ev.api = nullptr;
	g_ev.sid.clear();
	if (g_ev.dead)
		g_ev.dead->stop();
}

void ev_retry()
{
	int gen = g_ev.gen, wait = g_ev.wait;
	g_ev.wait = std::min(g_ev.wait * 2, 300000);
	QTimer::singleShot(wait, host(), [gen] {
		if (gen == g_ev.gen && g_ev.running)
			ev_open(ES_URL, true);
	});
}

void ev_subscribe()
{
	int gen = g_ev.gen;
	auto left = std::make_shared<int>(0);
	auto off = std::make_shared<QStringList>();
	auto done = [gen, left, off] {
		if (--*left || gen != g_ev.gen)
			return;
		if (!off->isEmpty() && !g_ev.told_off) {
			g_ev.told_off = true;
			st::warn("overlays: alerts without %s. To get them: %s", off->join(", ").toUtf8().constData(),
				 cp::SIGN_IN_AGAIN[cp::TW]);
		}
	};
	*left = 1; // (held until every call is out)
	for (const EvSub &s : EV_SUBS) {
		if (!g_ev.scopes.isEmpty() && !g_ev.scopes.contains(s.scope)) {
			off->push_back(QString(s.type) + " (" + s.scope + ")");
			continue;
		}
		QJsonObject cond{{"broadcaster_user_id", g_ev.uid}};
		if (s.mod_id)
			cond["moderator_user_id"] = g_ev.uid;
		QJsonObject body{{"type", s.type},
				 {"version", s.version},
				 {"condition", cond},
				 {"transport", QJsonObject{{"method", "websocket"}, {"session_id", g_ev.sid}}}};
		QString type = s.type;
		++*left;
		g_ev.api->call("POST", "eventsub/subscriptions", body, [gen, type, off, done](cp::Answer a) {
			if (gen != g_ev.gen)
				return;
			if (a.ok())
				g_ev.wait = 5000;
			else
				off->push_back(type + ": " + cp::scope_hint(a.error, cp::TW));
			done();
		});
	}
	st::info("overlays: alert events on for %s", g_ev.login.toUtf8().constData());
	done();
}

void ev_dispatch(const QString &type, const QJsonObject &ev)
{
	if (type == "channel.follow") {
		QString id = ev.value("user_id").toString();
		if (id.isEmpty() || g_ev.seen.contains(id)) // (unfollow and follow again: once)
			return;
		g_ev.seen.insert(id);
	}
	std::vector<std::shared_ptr<EventLink>> live;
	for (auto &w : g_ev.links)
		if (auto l = w.lock())
			live.push_back(std::move(l));
	for (auto &l : live)
		if (l->on_event)
			l->on_event(type, ev);
}

void ev_open(const QString &url, bool fresh)
{
	int gen = g_ev.gen;
	auto self = std::make_shared<std::weak_ptr<cp::WebSocket>>();
	cp::WebSocket::Handlers h;
	h.on_text = [gen, fresh, self](const std::string &data) {
		if (gen != g_ev.gen)
			return;
		QJsonObject msg = jobj(data), meta = msg.value("metadata").toObject();
		QJsonObject payload = msg.value("payload").toObject();
		QString type = meta.value("message_type").toString();
		g_ev.dead->start(620 * 1000);
		if (type == "session_welcome") {
			g_ev.sid = payload.value("session").toObject().value("id").toString();
			if (fresh)
				ev_subscribe();
		} else if (type == "session_reconnect") {
			auto old = self->lock();
			g_ev.ws = nullptr;
			ev_open(payload.value("session").toObject().value("reconnect_url").toString(), false);
			QTimer::singleShot(2000, host(), [old] {
				if (old)
					old->close();
			});
		} else if (type == "notification") {
			ev_dispatch(meta.value("subscription_type").toString(), payload.value("event").toObject());
		}
	};
	h.on_close = [gen, self] {
		auto me = self->lock();
		if (gen != g_ev.gen || !me || g_ev.ws != me)
			return; // (stopped, or replaced by a reconnect)
		g_ev.ws = nullptr;
		g_ev.sid.clear();
		g_ev.dead->stop();
		ev_retry();
	};
	g_ev.ws = cp::WebSocket::open(url.toStdString(), std::move(h));
	*self = g_ev.ws;
}

void ev_start()
{
	ev_stop();
	g_ev.running = true;
	g_ev.wait = 5000;
	if (!g_ev.dead) {
		g_ev.dead = new QTimer(host());
		g_ev.dead->setSingleShot(true);
		QObject::connect(g_ev.dead, &QTimer::timeout, [] {
			if (g_ev.running && g_ev.ws)
				g_ev.ws->close(); // (its on_close opens again)
		});
	}
	g_ev.api = std::make_unique<cp::Api>(cp::TW, true);
	int gen = g_ev.gen;
	g_ev.api->who([gen](const cp::Me *me) {
		if (gen != g_ev.gen)
			return;
		if (!me) {
			st::warn("overlays: no Twitch alert events: the Twitch sign-in was refused (%s)", cp::SIGN_IN_AGAIN[cp::TW]);
			ev_stop();
			return;
		}
		g_ev.uid = me->id;
		g_ev.scopes = me->scopes;
		ev_open(ES_URL, true);
	});
}

// The socket runs while some alert overlay wants it and Twitch is signed in.
void ev_check()
{
	prune(g_ev.links);
	if (!g_loaded || g_closed)
		return;
	si::Service &s = si::Service::get();
	QString login = s.signed_in(si::TWITCH) ? s.login(si::TWITCH).toLower() : QString();
	bool wanted = !g_ev.links.empty();
	static bool told = false;
	if (wanted && login.isEmpty() && !told) {
		told = true;
		st::info("overlays: no follow, redemption or hype train alerts until Twitch is signed in (Tools -> Sintools)");
	}
	wanted = wanted && !login.isEmpty();
	if (wanted && (!g_ev.running || g_ev.login != login)) {
		g_ev.login = login;
		ev_start();
	} else if (!wanted && g_ev.running) {
		ev_stop();
	}
}

// ------------------------------------------------------------------ Kick follows (sindruid.com)

std::string backend()
{
	const char *b = getenv("SINTOOLS_BACKEND");
	return b && *b ? b : "https://sindruid.com";
}

struct KickFollows {
	std::vector<std::weak_ptr<KickFollowLink>> links;
	std::unique_ptr<cp::Api> api;
	QString cursor;
	bool has_cursor = false, running = false;
	QSet<QString> seen;
	QString said;
	int gen = 0;
} g_kf;

void kf_say(const QString &m)
{
	if (m == g_kf.said)
		return;
	g_kf.said = m;
	if (!m.isEmpty())
		st::info("overlays: %s", m.toUtf8().constData());
}

void kf_tick(int gen);

void kf_again(int gen, int ms)
{
	QTimer::singleShot(ms, host(), [gen] {
		if (gen == g_kf.gen && g_kf.running)
			kf_tick(gen);
	});
}

void kf_tick(int gen)
{
	g_kf.api->token([gen](QString tok) {
		if (gen != g_kf.gen)
			return;
		if (tok.isEmpty()) {
			kf_say("no Kick follow alerts: the Kick sign-in isn't working");
			kf_again(gen, 300000);
			return;
		}
		std::string url = backend() + "/streamtools/api/kick/follows" +
				  (g_kf.has_cursor ? "?after=" + QUrl::toPercentEncoding(g_kf.cursor).toStdString() : "");
		cp::fetch("GET", url, {"Authorization: Bearer " + tok.toStdString()}, "", [gen](cp::HttpResult r) {
			if (gen != g_kf.gen)
				return;
			QJsonObject j = jobj(r.body);
			int wait = 10000;
			if (r.ok()) {
				if (g_kf.has_cursor) {
					std::vector<std::shared_ptr<KickFollowLink>> live;
					for (auto &w : g_kf.links)
						if (auto l = w.lock())
							live.push_back(std::move(l));
					for (auto f : j.value("follows").toArray()) {
						QJsonObject o = f.toObject();
						QString id = o.value("user_id").toVariant().toString();
						if (id.isEmpty() || g_kf.seen.contains(id))
							continue;
						g_kf.seen.insert(id);
						QString name = o.value("name").toString();
						if (name.isEmpty())
							name = o.value("login").toString();
						for (auto &l : live)
							if (l->on_follow)
								l->on_follow(id, name);
					}
				}
				if (j.contains("cursor") && !j.value("cursor").isNull()) {
					g_kf.cursor = j.value("cursor").toVariant().toString();
					g_kf.has_cursor = true;
				}
				kf_say(j.value("message").toString());
			} else if (!r.status || r.status < 500) {
				kf_say(j.value("message").toString().isEmpty() ? "no Kick follow alerts right now ("
											 + QString::number(r.status) + ")"
										 : j.value("message").toString());
				wait = 300000;
			} else {
				wait = 30000; // (sindruid.com or Kick is down for a moment)
			}
			kf_again(gen, wait);
		});
	});
}

void kf_check()
{
	prune(g_kf.links);
	if (!g_loaded || g_closed)
		return;
	si::Service &s = si::Service::get();
	bool wanted = !g_kf.links.empty() && s.signed_in(si::KICK);
	if (wanted && !g_kf.running) {
		g_kf.gen++;
		g_kf.running = true;
		g_kf.has_cursor = false; // (from now on, not what came while off)
		g_kf.api = std::make_unique<cp::Api>(cp::KK, true);
		kf_tick(g_kf.gen);
	} else if (!wanted && g_kf.running) {
		g_kf.gen++;
		g_kf.running = false;
		g_kf.api = nullptr;
	}
}

// ------------------------------------------------------------------ keeping it tidy

void sweep()
{
	ev_check();
	kf_check();
	if (g_ev.links.empty() && g_kf.links.empty() && g_sweep)
		g_sweep->stop();
}

void sweep_soon()
{
	if (!g_sweep) {
		g_sweep = new QTimer(host());
		g_sweep->setInterval(5000);
		QObject::connect(g_sweep, &QTimer::timeout, sweep);
	}
	if (!g_sweep->isActive())
		g_sweep->start();
}

} // namespace

void want_events(const std::shared_ptr<EventLink> &link)
{
	if (!link)
		return;
	std::weak_ptr<EventLink> wl = link;
	on_ui([wl] {
		if (wl.expired() || g_closed)
			return;
		g_ev.links.push_back(wl);
		ev_check();
		sweep_soon();
	});
}

void want_kick_follows(const std::shared_ptr<KickFollowLink> &link)
{
	if (!link)
		return;
	std::weak_ptr<KickFollowLink> wl = link;
	on_ui([wl] {
		if (wl.expired() || g_closed)
			return;
		g_kf.links.push_back(wl);
		kf_check();
		sweep_soon();
	});
}

void events_loaded()
{
	if (g_loaded || g_closed)
		return;
	g_loaded = true;
	ev_check();
	kf_check();
}

void events_account_changed()
{
	on_ui([] {
		if (!g_loaded || g_closed)
			return;
		if (g_ev.running)
			ev_stop();
		ev_check();
		if (g_kf.running) {
			g_kf.gen++;
			g_kf.running = false;
		}
		kf_check();
	});
}

void events_exit()
{
	if (g_closed)
		return;
	g_closed = true;
	ev_stop();
	g_ev.links.clear();
	g_kf.gen++;
	g_kf.running = false;
	g_kf.api = nullptr;
	g_kf.links.clear();
	delete g_sweep; // (before the feed's host() goes, and these timers with it)
	g_sweep = nullptr;
	delete g_ev.dead;
	g_ev.dead = nullptr;
}

} // namespace ov
