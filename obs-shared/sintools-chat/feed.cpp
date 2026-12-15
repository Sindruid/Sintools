// Sintools Chat's chat sockets (see feed.hpp).
#include "feed.hpp"
#include "account.hpp"
#include "async.hpp"
#include "util.hpp"

#include <obs-module.h>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <map>

namespace ov {

namespace {

std::atomic<bool> g_closing{false};
bool g_loaded = false; // (UI thread, like everything below)
QObject *g_host = nullptr;
QTimer *g_sweep = nullptr;

QJsonObject jobj(const std::string &b)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(b)).object();
}
QJsonArray jarr(const std::string &b)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(b)).array();
}

template<class T> void prune(std::vector<std::weak_ptr<T>> &v)
{
	v.erase(std::remove_if(v.begin(), v.end(), [](const std::weak_ptr<T> &w) { return w.expired(); }), v.end());
}

// ------------------------------------------------------------------ one channel's chat

struct Feed {
	QString platform, channel;
	std::vector<std::weak_ptr<Link>> links;
	std::vector<std::weak_ptr<Link>> want_history; // asked for the last messages, not given them yet
	std::unique_ptr<cp::TwitchChat> tw;
	std::unique_ptr<cp::KickChat> kc;
	Room room;
	bool connected = false;
	bool extras_asked = false, badges_asked = false;
	// the last messages, once fetched (for a source that comes later)
	QVector<cp::Msg> history;
	qint64 history_at = 0; // ms, 0 = never
	bool history_busy = false;
};

std::map<QString, std::shared_ptr<Feed>> g_feeds; // "twitch:name", "kick:name"

std::vector<std::shared_ptr<Link>> live_links(Feed &f)
{
	std::vector<std::shared_ptr<Link>> live;
	for (auto &w : f.links)
		if (auto l = w.lock())
			live.push_back(std::move(l));
	return live;
}

void dispatch(Feed &f, const cp::Msg &m)
{
	for (auto &l : live_links(f))
		if (l->on_msg)
			l->on_msg(m, f.room);
}

void status(Feed &f, bool connected)
{
	f.connected = connected;
	for (auto &l : live_links(f))
		if (l->on_status)
			l->on_status(f.platform, connected);
}

// 7TV (Twitch and Kick), BTTV and FFZ (Twitch only), at 2x
void load_extras(const std::shared_ptr<Feed> &f, const QString &id)
{
	if (f->extras_asked || id.isEmpty())
		return;
	f->extras_asked = true;
	bool kick = f->platform == "kick";
	struct Got {
		int left = 0;
		QJsonObject stvG, stvC, btC;
		QJsonArray btG, ffz;
	};
	auto got = std::make_shared<Got>();
	std::weak_ptr<Feed> wf = f;
	auto finish = [wf, got] {
		auto f = wf.lock();
		if (!f)
			return;
		Room &r = f->room;
		for (auto v : got->ffz) {
			QJsonObject e = v.toObject(), im = e.value("images").toObject();
			QString u = im.value("2x").toString();
			r.ffz.insert(e.value("code").toString(), u.isEmpty() ? im.value("1x").toString() : u);
		}
		QJsonArray bt = got->btG;
		for (auto v : got->btC.value("channelEmotes").toArray())
			bt.append(v);
		for (auto v : got->btC.value("sharedEmotes").toArray())
			bt.append(v);
		for (auto v : bt) {
			QJsonObject e = v.toObject();
			r.bttv.insert(e.value("code").toString(), "https://cdn.betterttv.net/emote/" + e.value("id").toString() + "/2x.webp");
		}
		QJsonArray stv = got->stvG.value("emotes").toArray();
		for (auto v : got->stvC.value("emote_set").toObject().value("emotes").toArray())
			stv.append(v);
		for (auto v : stv) {
			QJsonObject e = v.toObject(), host = e.value("data").toObject().value("host").toObject();
			if (!host.isEmpty())
				r.stv.insert(e.value("name").toString(), "https:" + host.value("url").toString() + "/2x.webp");
		}
		r.stv.remove(QString());
		r.bttv.remove(QString());
		r.ffz.remove(QString());
		r.extra = r.ffz;
		r.extra.insert(r.bttv);
		r.extra.insert(r.stv);
	};
	auto getj = [got, finish](const std::string &url, std::function<void(const std::string &)> put) {
		got->left++;
		cp::get(url, [got, finish, put](cp::HttpResult r) {
			if (r.ok())
				put(r.body);
			if (--got->left == 0)
				finish();
		});
	};
	std::string sid = id.toStdString();
	getj("https://7tv.io/v3/emote-sets/global", [got](const std::string &b) { got->stvG = jobj(b); });
	getj("https://7tv.io/v3/users/" + f->platform.toStdString() + "/" + sid,
	     [got](const std::string &b) { got->stvC = jobj(b); });
	if (!kick) {
		getj("https://api.betterttv.net/3/cached/emotes/global", [got](const std::string &b) { got->btG = jarr(b); });
		getj("https://api.betterttv.net/3/cached/users/twitch/" + sid, [got](const std::string &b) { got->btC = jobj(b); });
		getj("https://api.betterttv.net/3/cached/frankerfacez/users/twitch/" + sid,
		     [got](const std::string &b) { got->ffz = jarr(b); });
	}
}

// Twitch's badge pictures: Helix, with a sign-in of either plugin (asked on a worker)
void load_badges(const std::shared_ptr<Feed> &f)
{
	if (f->platform != "twitch" || f->badges_asked || f->room.room_id.isEmpty())
		return;
	f->badges_asked = true;
	std::weak_ptr<Feed> wf = f;
	std::string args = "{\"channel\":" + st::jstr(f->channel.toStdString()) + ",\"room_id\":" +
			   st::jstr(f->room.room_id.toStdString()) + "}";
	cp::run_bg(cp::Pool::Api, [wf, args] {
		std::string a = ask_first("badges", args);
		cp::post_ui([wf, a] {
			auto f = wf.lock();
			if (!f)
				return;
			QJsonObject o = jobj(a);
			if (o.isEmpty()) {
				f->badges_asked = false; // (no sign-in yet: again when one comes)
				return;
			}
			for (auto it = o.begin(); it != o.end(); ++it)
				if (it.value().isString())
					f->room.badges.insert(it.key(), it.value().toString());
		});
	});
}

// ------------------------------------------------------------------ the last messages

void give_history(Feed &f)
{
	auto wants = std::move(f.want_history);
	f.want_history.clear();
	for (auto &w : wants)
		if (auto l = w.lock())
			if (l->on_history)
				l->on_history(f.history, f.room);
}

void fetch_history(const std::shared_ptr<Feed> &f)
{
	if (f->want_history.empty() || f->history_busy)
		return;
	qint64 now = QDateTime::currentMSecsSinceEpoch();
	if (f->history_at && now - f->history_at < 60000) {
		give_history(*f);
		return;
	}
	std::weak_ptr<Feed> wf = f;
	auto done = [wf](QVector<cp::Msg> msgs) {
		auto f = wf.lock();
		if (!f)
			return;
		f->history_busy = false;
		f->history = std::move(msgs);
		f->history_at = QDateTime::currentMSecsSinceEpoch();
		give_history(*f);
	};
	if (f->platform == "kick") {
		if (!f->room.kick)
			return; // (once the channel is known: start() asks again)
		f->history_busy = true;
		cp::kick::history(*f->room.kick, done);
		return;
	}
	f->history_busy = true;
	cp::get("https://recent-messages.robotty.de/api/v2/recent-messages/" +
			QUrl::toPercentEncoding(f->channel).toStdString() + "?limit=50",
		[done](cp::HttpResult r) {
			QVector<cp::Msg> out;
			if (r.ok())
				for (auto v : jobj(r.body).value("messages").toArray()) {
					cp::Msg m = cp::irc_parse(v.toString().trimmed());
					if (m.cmd == "PRIVMSG")
						out.push_back(std::move(m));
				}
			done(std::move(out));
		});
}

void start(const std::shared_ptr<Feed> &f)
{
	if (!g_loaded || g_closing || f->tw || f->kc)
		return;
	std::weak_ptr<Feed> wf = f;
	auto on_msg = [wf](const cp::Msg &m) {
		auto f = wf.lock();
		if (!f)
			return;
		if (m.cmd == "ROOMSTATE" && !m.kick() && !m.tag("room-id").isEmpty()) {
			f->room.room_id = m.tag("room-id");
			load_extras(f, f->room.room_id);
			load_badges(f);
		}
		dispatch(*f, m);
	};
	auto on_status = [wf](bool up) {
		if (auto f = wf.lock())
			status(*f, up);
	};
	if (f->platform == "kick")
		f->kc = std::make_unique<cp::KickChat>(
			f->channel,
			[wf](const cp::KickInfo &i) {
				auto f = wf.lock();
				if (!f)
					return;
				f->room.kick = i;
				f->room.room_id = i.room_id;
				load_extras(f, QString::number(i.user_id));
				fetch_history(f);
			},
			on_msg, on_status);
	else
		f->tw = std::make_unique<cp::TwitchChat>(f->channel, on_msg, on_status);
	st::info("Sintools Chat: %s chat of %s", f->platform.toUtf8().constData(), f->channel.toUtf8().constData());
}

void sweep()
{
	for (auto it = g_feeds.begin(); it != g_feeds.end();) {
		prune(it->second->links);
		if (it->second->links.empty()) {
			st::info("Sintools Chat: closed the %s chat of %s", it->second->platform.toUtf8().constData(),
				 it->second->channel.toUtf8().constData());
			it = g_feeds.erase(it); // (its socket closes)
		} else {
			++it;
		}
	}
	if (g_feeds.empty() && g_sweep)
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

// Kick's newest Pusher key and the signed-in channel's ids, from either plugin
void use_account()
{
	Account a = account();
	if (!a.kick_key.empty())
		cp::kick::set_pusher(a.kick_key, a.kick_cluster.empty() ? "us2" : a.kick_cluster);
	if (!a.kick_login.empty() && a.kick_chatroom_id) {
		cp::KickInfo k;
		k.slug = QString::fromStdString(a.kick_login);
		k.name = k.slug;
		k.channel_id = a.kick_channel_id;
		k.chatroom_id = a.kick_chatroom_id;
		k.user_id = a.kick_user_id;
		k.room_id = "k" + QString::number(a.kick_user_id);
		cp::kick::know(k);
	}
}

// ------------------------------------------------------------------ pronouns

QHash<QString, QString> g_pronoun_names; // id -> "he/him" style text
bool g_pronoun_names_asked = false;
QHash<QString, QString> g_pronouns; // login -> text ("" none)
QSet<QString> g_pronouns_loading;
std::vector<std::function<void()>> g_pronoun_waiters;

void pronoun_loaded()
{
	for (auto &f : g_pronoun_waiters)
		f();
}

QString pronoun_text(const QJsonObject &u)
{
	QString a = g_pronoun_names.value(u.value("pronoun_id").toString());
	QString alt = u.value("alt_pronoun_id").toString();
	if (a.isEmpty())
		return {};
	if (!alt.isEmpty()) {
		QString b = g_pronoun_names.value(alt);
		if (!b.isEmpty())
			return a.section('/', 0, 0) + "/" + b.section('/', 0, 0);
	}
	return a;
}

} // namespace

// ------------------------------------------------------------------ the rest

bool closing()
{
	return g_closing;
}

bool ready()
{
	return g_loaded && !g_closing;
}

QString channel_of(const QString &typed, const QString &platform)
{
	QString c = typed.trimmed().toLower();
	int slash = c.lastIndexOf('/');
	if (slash >= 0)
		c = c.mid(slash + 1);
	if (c.startsWith('#') || c.startsWith('@'))
		c.remove(0, 1);
	static const QRegularExpression OK("^[a-z0-9_.-]{1,40}$");
	if (!c.isEmpty())
		return OK.match(c).hasMatch() ? c : QString();
	Account a = account();
	return QString::fromStdString(platform == "kick" ? a.kick_login : a.twitch_login);
}

void on_ui(std::function<void()> fn)
{
	if (g_closing)
		return;
	auto *heap = new std::function<void()>(std::move(fn));
	obs_queue_task(
		OBS_TASK_UI,
		[](void *p) {
			std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()> *>(p));
			if (!g_closing)
				(*f)();
		},
		heap, false);
}

QObject *host()
{
	if (!g_host)
		g_host = new QObject();
	return g_host;
}

void want(const std::shared_ptr<Link> &link, const QString &platform, const QString &channel)
{
	if (!link || channel.isEmpty())
		return;
	std::weak_ptr<Link> wl = link;
	on_ui([wl, platform, channel] {
		auto l = wl.lock();
		if (!l)
			return;
		QString key = platform + ":" + channel;
		auto &f = g_feeds[key];
		if (!f) {
			f = std::make_shared<Feed>();
			f->platform = platform;
			f->channel = channel;
		}
		f->links.push_back(wl);
		if (l->history)
			f->want_history.push_back(wl);
		start(f);
		if (f->connected && l->on_status)
			l->on_status(platform, true);
		if (l->history && g_loaded)
			fetch_history(f);
		sweep_soon();
	});
}

std::optional<QString> pronouns_of(const QString &login_in)
{
	QString login = login_in.toLower();
	if (login.isEmpty())
		return QString();
	auto it = g_pronouns.constFind(login);
	if (it != g_pronouns.constEnd())
		return *it;
	if (!g_loaded || g_closing)
		return QString();
	if (!g_pronoun_names_asked) {
		g_pronoun_names_asked = true;
		cp::get("https://api.pronouns.alejo.io/v1/pronouns", [](cp::HttpResult r) {
			QJsonObject o = r.ok() ? jobj(r.body) : QJsonObject();
			for (auto i = o.begin(); i != o.end(); ++i) {
				QJsonObject p = i.value().toObject();
				QString subj = p.value("subject").toString(), obj = p.value("object").toString();
				g_pronoun_names.insert(i.key(), p.value("singular").toBool() || obj.isEmpty() ? subj : subj + "/" + obj);
			}
			if (g_pronoun_names.isEmpty())
				g_pronoun_names.insert("", ""); // (asked: don't wait on it)
			pronoun_loaded();
		});
	}
	if (g_pronoun_names.isEmpty() || g_pronouns_loading.contains(login))
		return std::nullopt;
	if (g_pronouns.size() > 5000)
		g_pronouns.clear();
	g_pronouns_loading.insert(login);
	cp::get("https://api.pronouns.alejo.io/v1/users/" + QUrl::toPercentEncoding(login).toStdString(),
		[login](cp::HttpResult r) {
			g_pronouns_loading.remove(login);
			g_pronouns.insert(login, r.ok() ? pronoun_text(jobj(r.body)) : QString());
			pronoun_loaded();
		},
		8);
	return std::nullopt;
}

void on_pronouns(std::function<void()> fn)
{
	g_pronoun_waiters.push_back(std::move(fn));
}

void feeds_loaded()
{
	if (g_loaded || g_closing)
		return;
	g_loaded = true;
	use_account();
	for (auto &[k, f] : g_feeds) {
		start(f);
		fetch_history(f);
	}
}

void feeds_account_changed()
{
	on_ui([] {
		if (!g_loaded)
			return;
		use_account();
		for (auto &[k, f] : g_feeds)
			load_badges(f);
	});
}

void feeds_exit()
{
	if (g_closing.exchange(true))
		return;
	g_feeds.clear();
	g_pronoun_waiters.clear();
	delete g_host; // (its timers with it)
	g_host = nullptr;
	g_sweep = nullptr;
}

} // namespace ov
