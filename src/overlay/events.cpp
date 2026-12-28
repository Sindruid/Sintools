// Sintools' Twitch EventSub socket, shared by the alerts, the Activity dock and Chat+, and Kick's
// follows (see events.hpp). Chat itself comes from the shared chat feed (obs-shared/sintools-chat/feed.cpp).
#include "events.hpp"
#include "account.hpp" // (obs-shared/sintools-chat/: the signed-in channels)
#include "chat/api.hpp"
#include "async.hpp"
#include "ws.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <obs-module.h>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cstdlib>
#include <map>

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

// ------------------------------------------------------------------ Twitch's EventSub socket (es_want)

const char *ES_URL = "wss://eventsub.wss.twitch.tv/ws?keepalive_timeout_seconds=600";

QString es_key(const EsSub &s)
{
	return s.type + "/" + s.version + "/" +
	       QString::fromUtf8(QJsonDocument(s.condition).toJson(QJsonDocument::Compact)); // (keys sorted)
}

struct EsWant {
	EsSub sub;
	EsState state = EsState::Waiting;
	QString error, id; // id: Twitch's, once on (for the DELETE)
	bool asking = false;
};

struct Bus {
	struct L {
		std::weak_ptr<EsLink> link;
		std::map<QString, EsSub> subs; // by key
	};
	std::vector<L> links;
	std::map<QString, EsWant> subs; // by key: every one wanted, and those let go until tidied away
	std::unique_ptr<cp::Api> api;
	std::shared_ptr<cp::WebSocket> ws;
	QString login, sid;
	int gen = 0; // each start and stop: callbacks of an older run do nothing
	bool running = false;
	bool took = false;    // Twitch took something on this socket (if it drops: open again soon)
	int wait = 5000;      // before opening again
	int tries = 0;        // rounds Twitch refused some for now, since none was
	bool round_waiting = false;
	QStringList seen_ids; // the last messages (Twitch may send one twice)
	QTimer *dead = nullptr; // no keepalive for too long: open again
	QTimer *tidy = nullptr; // let-go subscriptions deleted, and the socket closed when none is left
} g_es;

std::vector<std::shared_ptr<EsLink>> es_links_of(const QString &key)
{
	std::vector<std::shared_ptr<EsLink>> out;
	for (auto &l : g_es.links)
		if (l.subs.count(key))
			if (auto p = l.link.lock())
				out.push_back(std::move(p));
	return out;
}

void es_set(const QString &key, EsState st, const QString &error = {})
{
	auto it = g_es.subs.find(key);
	if (it == g_es.subs.end())
		return;
	EsWant &w = it->second;
	if (w.state == st && w.error == error)
		return;
	w.state = st;
	w.error = error;
	EsSub sub = w.sub;
	for (auto &l : es_links_of(key))
		if (l->on_state)
			l->on_state(sub, st, error);
}

// The socket went (or a new one starts): nothing is on it
void es_all_waiting()
{
	QStringList keys;
	for (auto &[k, w] : g_es.subs) {
		w.id.clear();
		w.asking = false;
		keys.push_back(k);
	}
	for (const QString &k : keys)
		es_set(k, EsState::Waiting);
}

QSet<QString> es_wanted()
{
	g_es.links.erase(std::remove_if(g_es.links.begin(), g_es.links.end(),
					[](const Bus::L &l) { return l.link.expired(); }),
			 g_es.links.end());
	QSet<QString> out;
	for (auto &l : g_es.links)
		for (auto &[k, s] : l.subs)
			out.insert(k);
	return out;
}

void es_open(const QString &url, bool fresh);
void es_check();

void es_stop()
{
	g_es.gen++;
	g_es.running = false;
	g_es.round_waiting = false;
	if (g_es.ws)
		g_es.ws->close();
	g_es.ws = nullptr;
	g_es.api = nullptr;
	g_es.sid.clear();
	if (g_es.dead)
		g_es.dead->stop();
	es_all_waiting();
}

void es_post(const QStringList &keys);

// One round of subscriptions Twitch refused for now (429: it still counts a socket that dropped a
// moment ago, and allows 3 per sign-in, OBSPETS' included): again on the same socket in 15 s, then
// twice as long each round (up to 5 min). If it took none, Twitch closes the socket after a few
// seconds and a new one subscribes everything anew.
void es_round()
{
	QStringList later;
	for (auto &[k, w] : g_es.subs)
		if (w.state == EsState::ForNow && !w.asking)
			later.push_back(w.sub.type);
	if (later.isEmpty()) {
		g_es.tries = 0;
		return;
	}
	if (g_es.round_waiting)
		return;
	g_es.round_waiting = true;
	int wait = std::min(15000 << std::min(g_es.tries++, 5), 300000);
	later.removeDuplicates();
	st::info("Twitch events: no %s for now (Twitch refused it for the moment); trying again in %d s",
		 later.join(", ").toUtf8().constData(), wait / 1000);
	int gen = g_es.gen;
	QString sid = g_es.sid;
	QTimer::singleShot(wait, host(), [gen, sid] {
		if (gen != g_es.gen || sid != g_es.sid)
			return;
		g_es.round_waiting = false;
		QSet<QString> wanted = es_wanted();
		QStringList again;
		for (auto &[k, w] : g_es.subs)
			if (w.state == EsState::ForNow && !w.asking && wanted.contains(k))
				again.push_back(k);
		es_post(again);
	});
}

void es_post(const QStringList &keys)
{
	if (keys.isEmpty() || !g_es.api || g_es.sid.isEmpty())
		return;
	int gen = g_es.gen;
	QString sid = g_es.sid;
	auto left = std::make_shared<int>((int)keys.size());
	for (const QString &key : keys) {
		EsWant &w = g_es.subs[key];
		w.asking = true;
		QJsonObject body{{"type", w.sub.type},
				 {"version", w.sub.version},
				 {"condition", w.sub.condition},
				 {"transport", QJsonObject{{"method", "websocket"}, {"session_id", sid}}}};
		g_es.api->call("POST", "eventsub/subscriptions", body, [gen, sid, key, left](cp::Answer a) {
			if (gen != g_es.gen || sid != g_es.sid)
				return;
			auto it = g_es.subs.find(key);
			if (it != g_es.subs.end()) {
				EsWant &w = it->second;
				w.asking = false;
				if (a.subscribed()) {
					w.id = a.json.value("data").toArray().at(0).toObject().value("id").toString();
					g_es.took = true;
					g_es.wait = 5000;
					es_set(key, EsState::On);
				} else if (a.for_now()) {
					es_set(key, EsState::ForNow, a.error);
				} else {
					st::info("Twitch events: no %s: %s", w.sub.type.toUtf8().constData(),
						 a.error.toUtf8().constData());
					es_set(key, EsState::Off, a.error);
				}
			}
			if (--*left == 0)
				es_round();
		});
	}
}

// Those wanted and not asked for yet on this socket
void es_post_new()
{
	QSet<QString> wanted = es_wanted();
	QStringList todo;
	for (auto &[k, w] : g_es.subs)
		if (wanted.contains(k) && w.state == EsState::Waiting && !w.asking)
			todo.push_back(k);
	es_post(todo);
}

void es_dispatch(const QJsonObject &sub, const QJsonObject &ev)
{
	QString id = sub.value("id").toString(), type = sub.value("type").toString();
	QString version = sub.value("version").toString();
	QJsonObject cond = sub.value("condition").toObject();
	auto matches = [&](const EsWant &w) {
		if (!id.isEmpty() && w.id == id)
			return true;
		if (w.sub.type != type || w.sub.version != version)
			return false;
		for (auto it = w.sub.condition.begin(); it != w.sub.condition.end(); ++it)
			if (cond.value(it.key()).toVariant().toString() != it.value().toVariant().toString())
				return false;
		return true;
	};
	std::vector<std::shared_ptr<EsLink>> to;
	for (auto &[k, w] : g_es.subs) {
		if (!matches(w))
			continue;
		for (auto &l : es_links_of(k))
			if (std::find(to.begin(), to.end(), l) == to.end())
				to.push_back(l);
	}
	for (auto &l : to)
		if (l->on_event)
			l->on_event(type, ev);
}

void es_open(const QString &url, bool fresh)
{
	int gen = g_es.gen;
	if (fresh)
		g_es.took = false; // (one that never opens: the next a while later)
	auto self = std::make_shared<std::weak_ptr<cp::WebSocket>>();
	cp::WebSocket::Handlers h;
	h.on_text = [gen, fresh, self](const std::string &data) {
		if (gen != g_es.gen)
			return;
		QJsonObject msg = jobj(data), meta = msg.value("metadata").toObject();
		QJsonObject payload = msg.value("payload").toObject();
		QString type = meta.value("message_type").toString();
		g_es.dead->start(620 * 1000);
		QString mid = meta.value("message_id").toString();
		if (!mid.isEmpty()) {
			if (g_es.seen_ids.contains(mid))
				return;
			g_es.seen_ids.push_back(mid);
			if (g_es.seen_ids.size() > 200)
				g_es.seen_ids.removeFirst();
		}
		if (type == "session_welcome") {
			QString was = g_es.sid;
			g_es.sid = payload.value("session").toObject().value("id").toString();
			if (!fresh && g_es.sid != was) {
				// (a reconnect keeps the subscriptions; answers and tries-again for the old id are dropped)
				g_es.round_waiting = false;
				QStringList keys;
				for (auto &[k, w] : g_es.subs)
					if (w.asking) {
						w.asking = false;
						keys.push_back(k);
					}
				for (const QString &k : keys)
					es_set(k, EsState::Waiting);
				es_post_new();
				es_round();
			}
			if (fresh) {
				g_es.took = false;
				g_es.tries = 0;
				g_es.round_waiting = false;
				es_all_waiting();
				es_post_new();
			}
		} else if (type == "session_reconnect") {
			// the new socket first (it keeps the subscriptions); this one closes a moment later
			auto old = self->lock();
			g_es.ws = nullptr;
			es_open(payload.value("session").toObject().value("reconnect_url").toString(), false);
			QTimer::singleShot(2000, host(), [old] {
				if (old)
					old->close();
			});
		} else if (type == "notification") {
			es_dispatch(payload.value("subscription").toObject(), payload.value("event").toObject());
		} else if (type == "revocation") {
			QJsonObject sub = payload.value("subscription").toObject();
			QString id = sub.value("id").toString(), status = sub.value("status").toString();
			st::info("Twitch events: Twitch stopped %s (%s)", sub.value("type").toString().toUtf8().constData(),
				 status.toUtf8().constData());
			for (auto &[k, w] : g_es.subs)
				if (!id.isEmpty() && w.id == id) {
					w.id.clear();
					es_set(k, EsState::Off, "Twitch stopped it (" + status + ")");
					break;
				}
		}
	};
	h.on_close = [gen, self] {
		auto me = self->lock();
		if (gen != g_es.gen || !me || g_es.ws != me)
			return; // (stopped, or replaced by a reconnect)
		g_es.ws = nullptr;
		g_es.sid.clear();
		g_es.dead->stop();
		g_es.round_waiting = false;
		es_all_waiting();
		// Twitch took nothing on it (all refused for now, or the network down): each time a while
		// later (up to 5 min). Otherwise again in 5 s.
		int wait = 5000;
		if (!g_es.took)
			wait = g_es.wait = std::min(g_es.wait * 2, 300000);
		QTimer::singleShot(wait, host(), [gen] {
			if (gen == g_es.gen && g_es.running && !g_es.ws)
				es_open(ES_URL, true);
		});
	};
	g_es.ws = cp::WebSocket::open(url.toStdString(), std::move(h));
	*self = g_es.ws;
}

void es_start()
{
	es_stop();
	g_es.running = true;
	g_es.wait = 2500; // (doubled before the first wait)
	g_es.took = false;
	g_es.api = std::make_unique<cp::Api>(cp::TW, true);
	es_open(ES_URL, true);
}

// Let-go subscriptions deleted, and the socket closed once none is wanted
void es_tidy()
{
	QSet<QString> wanted = es_wanted();
	bool again = false;
	for (auto it = g_es.subs.begin(); it != g_es.subs.end();) {
		if (wanted.contains(it->first)) {
			++it;
			continue;
		}
		if (it->second.asking) { // (its answer first)
			again = true;
			++it;
			continue;
		}
		if (!it->second.id.isEmpty() && g_es.api && !g_es.sid.isEmpty())
			g_es.api->call("DELETE", "eventsub/subscriptions?id=" + it->second.id, [](cp::Answer) {});
		it = g_es.subs.erase(it);
	}
	if (wanted.isEmpty() && g_es.running)
		es_stop();
	if (again && g_es.tidy)
		g_es.tidy->start(10000);
}

// The socket runs while something is wanted, Sintools is loaded and Twitch is signed in.
void es_check()
{
	QSet<QString> wanted = es_wanted();
	for (auto &l : g_es.links)
		for (auto &[k, s] : l.subs)
			if (!g_es.subs.count(k))
				g_es.subs[k].sub = s;
	if (!g_loaded || g_closed)
		return;
	if (!g_es.dead) {
		g_es.dead = new QTimer(host());
		g_es.dead->setSingleShot(true);
		QObject::connect(g_es.dead, &QTimer::timeout, [] {
			if (g_es.running && g_es.ws)
				g_es.ws->close(); // (its on_close opens again)
		});
		g_es.tidy = new QTimer(host());
		g_es.tidy->setSingleShot(true);
		QObject::connect(g_es.tidy, &QTimer::timeout, [] { es_tidy(); });
	}
	si::Service &s = si::Service::get();
	QString login = s.signed_in(si::TWITCH) ? s.login(si::TWITCH).toLower() : QString();
	if (g_es.running && (login.isEmpty() || login != g_es.login))
		es_stop();
	g_es.login = login;
	if ((int)wanted.size() < (int)g_es.subs.size() || (wanted.isEmpty() && g_es.running))
		if (!g_es.tidy->isActive())
			g_es.tidy->start(10000);
	if (wanted.isEmpty() || login.isEmpty())
		return;
	if (!g_es.running)
		es_start();
	else
		es_post_new();
}

// ------------------------------------------------------------------ the alerts' and the Activity dock's

struct Events {
	std::vector<std::weak_ptr<EventLink>> links;
	std::unique_ptr<cp::Api> api; // (who: the channel and its scopes)
	std::shared_ptr<EsLink> es;
	QString login; // whose events (the signed-in channel)
	QSet<QString> seen; // followers this run
	QSet<QString> told; // types said to be off (once a run)
	int gen = 0; // each start and stop: callbacks of an older run do nothing
	bool running = false;
} g_ev;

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

void ev_stop()
{
	g_ev.gen++;
	g_ev.running = false;
	if (g_ev.es)
		es_want(g_ev.es, {});
	g_ev.es = nullptr;
	g_ev.api = nullptr;
}

void ev_off(const QString &what)
{
	if (g_ev.told.contains(what))
		return;
	g_ev.told.insert(what);
	st::warn("overlays: alerts without %s", what.toUtf8().constData());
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

void ev_start()
{
	ev_stop();
	g_ev.running = true;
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
		std::vector<EsSub> subs;
		for (const EvSub &s : EV_SUBS) {
			if (!me->scopes.isEmpty() && !me->scopes.contains(s.scope)) {
				ev_off(QString(s.type) + " (" + s.scope + "). To get them: " + cp::SIGN_IN_AGAIN[cp::TW]);
				continue;
			}
			QJsonObject cond{{"broadcaster_user_id", me->id}};
			if (s.mod_id)
				cond["moderator_user_id"] = me->id;
			subs.push_back({s.type, s.version, cond});
		}
		g_ev.es = std::make_shared<EsLink>();
		g_ev.es->on_event = [](const QString &type, const QJsonObject &ev) { ev_dispatch(type, ev); };
		g_ev.es->on_state = [](const EsSub &sub, EsState st, const QString &error) {
			if (st == EsState::Off)
				ev_off(sub.type + ": " + cp::scope_hint(error, cp::TW));
		};
		st::info("overlays: alert events on for %s", g_ev.login.toUtf8().constData());
		es_want(g_ev.es, subs);
	});
}

// The alerts' link runs while some alert overlay wants it and Twitch is signed in.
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
	std::shared_ptr<cp::WebSocket> ws;
	QTimer *ping = nullptr, *dead = nullptr; // asks whether the socket is still there; no answer: closed
	QString login, cursor;
	bool has_cursor = false, running = false;
	bool up = false;      // the socket said hello: follows are pushed
	qint64 up_at = 0;
	int wait = 0;         // before trying again, once the socket goes
	QSet<QString> seen;
	QString said;
	int gen = 0;
} g_kf;

const int KF_WAIT = 3000, KF_WAIT_MAX = 40000; // (and up to half as much again: at most a minute)

std::vector<std::shared_ptr<KickFollowLink>> kf_links()
{
	std::vector<std::shared_ptr<KickFollowLink>> live;
	for (auto &w : g_kf.links)
		if (auto l = w.lock())
			live.push_back(std::move(l));
	return live;
}

void kf_say(const QString &m)
{
	if (m == g_kf.said)
		return;
	g_kf.said = m;
	if (!m.isEmpty())
		st::info("overlays: %s", m.toUtf8().constData());
	for (auto &l : kf_links())
		if (l->on_say)
			l->on_say(m);
}

// An answer's or a push's follows, and the cursor to go on from
void kf_take(const QJsonObject &j)
{
	if (g_kf.has_cursor) {
		auto live = kf_links();
		for (auto f : j.value("follows").toArray()) {
			QJsonObject o = f.toObject();
			QString id = o.value("user_id").toVariant().toString();
			if (id.isEmpty() || g_kf.seen.contains(id))
				continue;
			g_kf.seen.insert(id);
			QString login = o.value("login").toString(), name = o.value("name").toString();
			for (auto &l : live)
				if (l->on_follow)
					l->on_follow(id, login, name.isEmpty() ? login : name);
		}
	}
	if (j.contains("cursor") && !j.value("cursor").isNull()) {
		// (two at once can come in either order: never back)
		QString c = j.value("cursor").toVariant().toString();
		if (!g_kf.has_cursor || c.toLongLong() > g_kf.cursor.toLongLong())
			g_kf.cursor = c;
		g_kf.has_cursor = true;
	}
}

void kf_tick(int gen);

void kf_again(int gen, int ms)
{
	QTimer::singleShot(ms, host(), [gen] {
		if (gen == g_kf.gen && g_kf.running)
			kf_tick(gen);
	});
}

// The socket went, or never opened: asks once (what came meanwhile), then opens another
void kf_gone(int gen)
{
	if (g_kf.ping)
		g_kf.ping->stop();
	if (g_kf.dead)
		g_kf.dead->stop();
	g_kf.ws = nullptr;
	if (g_kf.up && QDateTime::currentMSecsSinceEpoch() - g_kf.up_at > 60000)
		g_kf.wait = KF_WAIT;
	g_kf.up = false;
	// (not all at the same moment, when sindruid.com restarts)
	kf_again(gen, g_kf.wait + (int)QRandomGenerator::global()->bounded(g_kf.wait / 2 + 1));
	g_kf.wait = std::min(g_kf.wait * 2, KF_WAIT_MAX);
}

void kf_open(int gen, const QString &tok)
{
	if (!g_kf.ping) {
		g_kf.ping = new QTimer(host());
		g_kf.ping->setInterval(60000);
		g_kf.dead = new QTimer(host());
		g_kf.dead->setSingleShot(true);
		g_kf.dead->setInterval(20000);
		QObject::connect(g_kf.ping, &QTimer::timeout, [] {
			if (!g_kf.ws)
				return;
			g_kf.ws->send("ping"); // (answered without waking anything there)
			if (!g_kf.dead->isActive())
				g_kf.dead->start();
		});
		QObject::connect(g_kf.dead, &QTimer::timeout, [] {
			if (g_kf.ws)
				g_kf.ws->close(); // (on_close comes)
		});
	}
	cp::WebSocket::Handlers h;
	h.on_text = [gen](const std::string &data) {
		if (gen != g_kf.gen)
			return;
		g_kf.dead->stop();
		QJsonObject j = jobj(data);
		QString type = j.value("type").toString();
		if (type.isEmpty())
			return; // ("pong")
		if (type == "hello") {
			g_kf.up = true;
			g_kf.up_at = QDateTime::currentMSecsSinceEpoch();
			st::info("Kick follows: connected to sindruid.com");
		}
		kf_take(j);
		if (type == "hello" || type == "state")
			kf_say(j.value("message").toString());
	};
	h.on_close = [gen] {
		if (gen == g_kf.gen)
			kf_gone(gen);
	};
	std::string url = backend() + "/streamtools/api/kick/follows/live?after=" + QUrl::toPercentEncoding(g_kf.cursor).toStdString();
	if (url.rfind("http", 0) == 0)
		url.replace(0, 4, "ws"); // (https -> wss)
	g_kf.ping->start();
	g_kf.dead->start(); // (hello comes within 20 s)
	g_kf.ws = cp::WebSocket::open(url, std::move(h), "Authorization: Bearer " + tok.toStdString());
}

// Asks for what came since the cursor, which also says what's wrong when follows can't come, then
// opens the socket. While that won't open, this is the backup: at least once a minute.
void kf_tick(int gen)
{
	g_kf.api->token([gen](QString tok) {
		if (gen != g_kf.gen)
			return;
		QString hint = cp::SIGN_IN_AGAIN[cp::KK];
		hint[0] = hint[0].toUpper();
		if (tok.isEmpty()) {
			kf_say("Kick follow alerts are off: the Kick sign-in isn't working. " + hint + ".");
			kf_again(gen, 300000);
			return;
		}
		std::string url = backend() + "/streamtools/api/kick/follows" +
				  (g_kf.has_cursor ? "?after=" + QUrl::toPercentEncoding(g_kf.cursor).toStdString() : "");
		cp::fetch("GET", url, {"Authorization: Bearer " + tok.toStdString()}, "", [gen, tok, hint](cp::HttpResult r) {
			if (gen != g_kf.gen)
				return;
			QJsonObject j = jobj(r.body);
			if (r.ok()) {
				kf_take(j);
				kf_say(j.value("message").toString());
				kf_open(gen, tok);
			} else if (!r.status || r.status >= 500) {
				kf_again(gen, 30000); // (offline, or sindruid.com or Kick is down for a moment)
			} else {
				kf_say(j.value("error").toString() == "kick_refused"
					       ? "Kick follow alerts are off: Kick refused the sign-in. " + hint + "."
				       : !j.value("message").toString().isEmpty() ? j.value("message").toString()
										  : "Kick follow alerts are off right now.");
				kf_again(gen, 300000);
			}
		});
	});
}

void kf_stop()
{
	g_kf.gen++;
	g_kf.running = g_kf.up = false;
	if (g_kf.ping)
		g_kf.ping->stop();
	if (g_kf.dead)
		g_kf.dead->stop();
	if (g_kf.ws)
		g_kf.ws->close();
	g_kf.ws = nullptr;
	g_kf.api = nullptr;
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
		g_kf.login = s.login(si::KICK);
		g_kf.wait = KF_WAIT;
		g_kf.has_cursor = false; // (from now on, not what came while off)
		g_kf.api = std::make_unique<cp::Api>(cp::KK, true);
		kf_tick(g_kf.gen);
	} else if (!wanted && g_kf.running) {
		kf_stop();
	}
}

// ------------------------------------------------------------------ keeping it tidy

void sweep()
{
	ev_check();
	es_check();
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

void es_want(const std::shared_ptr<EsLink> &link, const std::vector<EsSub> &subs)
{
	if (!link || g_closed)
		return;
	auto it = std::find_if(g_es.links.begin(), g_es.links.end(),
			       [&](const Bus::L &l) { return l.link.lock() == link; });
	if (it == g_es.links.end() && !subs.empty())
		it = g_es.links.insert(g_es.links.end(), Bus::L{link, {}});
	QStringList keys;
	if (it != g_es.links.end()) {
		it->subs.clear();
		for (const EsSub &s : subs) {
			QString k = es_key(s);
			it->subs[k] = s;
			keys.push_back(k);
		}
		if (subs.empty())
			g_es.links.erase(it);
	}
	es_check();
	// what's known already (each later change comes by itself)
	std::weak_ptr<EsLink> wl = link;
	if (!keys.isEmpty())
		QTimer::singleShot(0, host(), [wl, keys] {
			auto l = wl.lock();
			if (!l || !l->on_state || g_closed)
				return;
			for (const QString &k : keys) {
				auto w = g_es.subs.find(k);
				if (w != g_es.subs.end() && w->second.state != EsState::Waiting)
					l->on_state(w->second.sub, w->second.state, w->second.error);
			}
		});
}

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
		if (auto l = wl.lock(); l && l->on_say && g_kf.running && !g_kf.said.isEmpty())
			l->on_say(g_kf.said);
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
	es_check();
	kf_check();
}

void events_account_changed()
{
	on_ui([] {
		if (!g_loaded || g_closed)
			return;
		if (g_ev.running)
			ev_stop();
		// Another channel: es_check starts again. The same one signed in again: again too if Twitch
		// had stopped something (it revokes them when a sign-in goes).
		bool revoked = false;
		for (auto &[k, w] : g_es.subs)
			revoked = revoked || w.state == EsState::Off;
		if (g_es.running && revoked)
			es_stop();
		ev_check();
		es_check();
		// (the same channel with its socket open: nothing changed for it)
		if (g_kf.running && !(g_kf.up && si::Service::get().signed_in(si::KICK) && si::Service::get().login(si::KICK) == g_kf.login))
			kf_stop();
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
	es_stop(); // (a close frame: Twitch frees the socket at once)
	g_es.links.clear();
	g_es.subs.clear();
	delete g_es.dead;
	g_es.dead = nullptr;
	delete g_es.tidy;
	g_es.tidy = nullptr;
	kf_stop();
	g_kf.links.clear();
	delete g_kf.ping;
	delete g_kf.dead;
	g_kf.ping = g_kf.dead = nullptr;
	delete g_sweep; // (before the feed's host() goes, and these timers with it)
	g_sweep = nullptr;
}

QString own_channel(const QString &typed, const QString &platform)
{
	Account a = account();
	std::string me = platform == "kick" ? a.kick_login : a.twitch_login;
	if (!me.empty())
		return QString::fromStdString(me).toLower();
	return channel_of(typed, platform);
}

} // namespace ov
