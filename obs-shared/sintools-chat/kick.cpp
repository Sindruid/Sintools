// Kick's chat (see kick.hpp).
#include "kick.hpp"
#include "async.hpp"
#include "ws.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace cp {

namespace {

// Kick's Pusher app (Nov 2026). set_pusher() puts in a newer one (OBSPETS' backend keeps it current).
std::string g_pusher_key = "34bf7a0ff419a2a775b9", g_pusher_cluster = "us2";
// channels whose ids are known without asking kick.com (the signed-in one): slug -> ids
QHash<QString, KickInfo> g_known;

QJsonObject obj(const QJsonValue &v)
{
	return v.toObject();
}
QString s(const QJsonValue &v)
{
	if (v.isString())
		return v.toString();
	if (v.isDouble())
		return QString::number((qint64)v.toDouble());
	return {};
}
double n(const QJsonValue &v, double def = 0)
{
	if (v.isDouble())
		return v.toDouble();
	if (v.isString()) {
		bool ok;
		double d = v.toString().toDouble(&ok);
		return ok ? d : def;
	}
	return def;
}
bool on(const QJsonValue &x)
{
	if (x.isObject()) {
		QJsonValue e = x.toObject().value("enabled");
		return e.isUndefined() || e.isNull() ? true : e.toBool();
	}
	if (x.isBool())
		return x.toBool();
	if (x.isDouble())
		return x.toDouble() != 0;
	return false;
}
qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}
qint64 parse_time(const QString &t)
{
	QDateTime d = QDateTime::fromString(t, Qt::ISODateWithMs);
	if (!d.isValid())
		d = QDateTime::fromString(t, Qt::ISODate);
	return d.isValid() ? d.toMSecsSinceEpoch() : 0;
}
QString ts(const QString &t)
{
	qint64 v = parse_time(t);
	return QString::number(v ? v : now_ms());
}

// Chat modes as Twitch's ROOMSTATE tags
QHash<QString, QString> modes_from(const QJsonObject &r)
{
	QHash<QString, QString> t;
	if (r.isEmpty())
		return t;
	QJsonValue slow = r.value("slow_mode"), fol = r.value("followers_mode");
	if (fol.isUndefined())
		fol = r.value("followers_only_mode");
	auto first = [](std::initializer_list<QJsonValue> vs, double def) {
		for (auto &v : vs)
			if (v.isDouble() || (v.isString() && !v.toString().isEmpty()))
				return n(v);
		return def;
	};
	if (!slow.isUndefined()) {
		QJsonObject so = slow.toObject();
		t["slow"] = on(slow) ? QString::number((qint64)first({so.value("message_interval"), so.value("interval_seconds"),
									    so.value("duration_seconds"), r.value("message_interval")},
									   0))
				     : "0";
	}
	if (!fol.isUndefined()) {
		QJsonObject fo = fol.toObject();
		double mins = fo.contains("min_duration") ? n(fo.value("min_duration"))
			      : fo.contains("duration_seconds") ? std::round(n(fo.value("duration_seconds")) / 60)
								 : n(r.value("following_min_duration"));
		t["followers-only"] = on(fol) ? QString::number((qint64)mins) : "-1";
	}
	QJsonValue subs = r.contains("subscribers_mode") ? r.value("subscribers_mode") : r.value("subscribers_only_mode");
	QJsonValue em = r.contains("emotes_mode") ? r.value("emotes_mode") : r.value("emotes_only_mode");
	if (!subs.isUndefined())
		t["subs-only"] = on(subs) ? "1" : "0";
	if (!em.isUndefined())
		t["emote-only"] = on(em) ? "1" : "0";
	return t;
}

void user_tags(Msg &m, const QJsonObject &u)
{
	m.set("user-id", u.contains("id") ? "k" + s(u.value("id")) : "");
	QString slug = s(u.value("slug"));
	m.set("login", (slug.isEmpty() ? s(u.value("username")) : slug).toLower());
	QString name = s(u.value("username"));
	m.set("display-name", name.isEmpty() ? slug : name);
}

Msg chat_message(const QJsonObject &d, const KickInfo &k)
{
	Msg m;
	m.platform = "kick";
	m.cmd = "PRIVMSG";
	QJsonObject snd = d.value("sender").toObject(), id = snd.value("identity").toObject();
	QString text, tag;
	kick::emotes(s(d.value("content")), text, tag);
	// role badges -> Twitch-style "set/version" (so the broadcaster|moderator|vip checks work the same)
	QStringList badges;
	int months = 0;
	for (const QJsonValue &b : id.value("badges").toArray()) {
		QString type = s(b.toObject().value("type")).replace('_', '-');
		if (type.isEmpty())
			continue;
		int cnt = std::max(1, (int)n(b.toObject().value("count")));
		if (type == "subscriber")
			months = cnt;
		badges << type + "/" + QString::number(cnt);
	}
	QJsonValue metaV = d.value("metadata");
	QJsonObject meta = metaV.isString() ? QJsonDocument::fromJson(metaV.toString().toUtf8()).object() : metaV.toObject();
	user_tags(m, snd);
	m.set("id", s(d.value("id")));
	m.set("color", s(id.value("color")));
	m.set("badges", badges.join(','));
	m.set("badge-info", months ? "subscriber/" + QString::number(months) : "");
	m.set("emotes", tag);
	m.set("room-id", k.room_id);
	m.set("tmi-sent-ts", ts(s(d.value("created_at"))));
	if (s(d.value("type")) == "reply" && meta.contains("original_sender")) {
		QJsonObject os = meta.value("original_sender").toObject(), om = meta.value("original_message").toObject();
		m.set("reply-parent-display-name", s(os.value("username")));
		QString l = s(os.value("slug"));
		m.set("reply-parent-user-login", (l.isEmpty() ? s(os.value("username")) : l).toLower());
		QString rt, rtag;
		kick::emotes(s(om.value("content")), rt, rtag);
		m.set("reply-parent-msg-body", rt);
		m.set("reply-parent-msg-id", s(om.value("id")));
	}
	m.nick = m.tag("login");
	m.chan = k.slug;
	m.text = text;
	for (const QJsonValue &b : id.value("badges_v2").toArray()) {
		QJsonObject o = b.toObject();
		if (o.value("selected").toBool() && !s(o.value("image_url")).isEmpty())
			m.kick_badges.push_back({s(o.value("image_url")), s(o.value("name"))});
	}
	if (s(d.value("type")) == "celebration" || meta.contains("celebration")) {
		QJsonObject c = meta.value("celebration").toObject();
		int mo = (int)n(c.value("total_months"));
		if (!mo)
			mo = (int)n(c.value("metadata").toObject().value("total_months"));
		m.cmd = "USERNOTICE";
		m.set("msg-id", "resub");
		m.set("msg-param-cumulative-months", QString::number(std::max(1, mo)));
		m.set("system-msg", m.tag("display-name") + " resubscribed" +
					    (mo ? QString(" for %1 months").arg(mo) : QString()) + "!");
	}
	return m;
}

QSet<QString> gifts; // chunked gift events: only the first chunk counts

} // namespace

namespace kick {

void emotes(const QString &content, QString &text, QString &tag)
{
	static const QRegularExpression re(R"(\[emote:(\d+):([^\]\s]*)\])");
	QStringList out;
	struct Span {
		QString id;
		int a, b;
	};
	std::vector<Span> spans;
	int at = 0, last = 0;
	auto cps = [](const QString &x) { return (int)x.toUcs4().size(); };
	for (auto it = re.globalMatch(content); it.hasNext();) {
		auto m = it.next();
		QString before = content.mid(last, m.capturedStart() - last);
		out << before;
		at += cps(before);
		QString name = m.captured(2).isEmpty() ? "emote" : m.captured(2);
		int len = cps(name);
		spans.push_back({m.captured(1), at, at + len - 1});
		out << name;
		at += len;
		last = m.capturedEnd();
	}
	out << content.mid(last);
	text = out.join(QString());
	QStringList ids;
	QHash<QString, QStringList> by;
	for (auto &sp : spans) {
		if (!by.contains(sp.id))
			ids << sp.id;
		by[sp.id] << QString("%1-%2").arg(sp.a).arg(sp.b);
	}
	QStringList parts;
	for (auto &i : ids)
		parts << "kick_" + i + ":" + by[i].join(',');
	tag = parts.join('/');
}

QVector<Msg> event(const QString &name, const QJsonObject &d, const KickInfo &k)
{
	QString ev = name;
	ev.remove(QRegularExpression(R"(^App\\Events\\)"));
	auto base = [&](const QString &cmd, QHash<QString, QString> tags = {}, const QString &text = {}) {
		Msg m;
		m.platform = "kick";
		m.cmd = cmd;
		m.chan = k.slug;
		m.text = text;
		m.tags = tags;
		if (!m.tags.contains("room-id"))
			m.set("room-id", k.room_id);
		if (!m.tags.contains("tmi-sent-ts"))
			m.set("tmi-sent-ts", QString::number(now_ms()));
		m.nick = m.tag("login");
		return m;
	};
	auto uname = [](const QJsonValue &u) { return s(u.toObject().value("username")); };
	if (ev == "ChatMessageEvent")
		return {chat_message(d, k)};
	if (ev == "MessageDeletedEvent") {
		QString id = s(d.value("message").toObject().value("id"));
		return {base("CLEARMSG", {{"target-msg-id", id.isEmpty() ? s(d.value("id")) : id}})};
	}
	if (ev == "ChatroomClearEvent")
		return {base("CLEARCHAT")};
	if (ev == "UserBannedEvent") {
		QJsonObject u = d.value("user").toObject();
		qint64 mins = 0;
		if (!d.value("permanent").toBool()) {
			mins = (qint64)n(d.value("duration"));
			if (!mins) {
				qint64 until = parse_time(s(d.value("expires_at")));
				mins = until ? std::max<qint64>(1, std::llround((until - now_ms()) / 60000.0)) : 0;
			}
		}
		QHash<QString, QString> t{{"target-user-id", u.contains("id") ? "k" + s(u.value("id")) : ""},
					  {"moderator", uname(d.value("banned_by"))}};
		if (mins)
			t["ban-duration"] = QString::number(mins * 60);
		return {base("CLEARCHAT", t, s(u.value("username")))};
	}
	if (ev == "UserUnbannedEvent") {
		QJsonObject u = d.value("user").toObject();
		return {base("UNBAN",
			     {{"target-user-id", u.contains("id") ? "k" + s(u.value("id")) : ""},
			      {"moderator", uname(d.value("unbanned_by"))}},
			     s(u.value("username")))};
	}
	if (ev == "SubscriptionEvent") {
		int months = std::max(1, (int)n(d.value("months"), 1));
		QString who = s(d.value("username"));
		return {base("USERNOTICE",
			     {{"login", who.toLower()},
			      {"display-name", who},
			      {"msg-id", months > 1 ? "resub" : "sub"},
			      {"msg-param-cumulative-months", QString::number(months)},
			      {"system-msg", who + " subscribed" + (months > 1 ? QString(" for %1 months").arg(months) : "") + "!"}})};
	}
	if (ev == "GiftedSubscriptionsEvent") {
		QJsonObject c = d.value("chunk_details").toObject();
		QString corr = s(c.value("correlation_id"));
		if (!corr.isEmpty()) {
			if (gifts.contains(corr))
				return {};
			gifts.insert(corr);
		}
		QJsonArray names = d.value("gifted_usernames").toArray();
		int cnt = (int)n(d.value("gifted_total"));
		if (!cnt)
			cnt = std::max(1, (int)names.size());
		QString who = s(d.value("gifter_username"));
		if (who.isEmpty())
			who = "Anonymous";
		QString to = names.isEmpty() ? "someone" : s(names.at(0));
		if (cnt == 1)
			return {base("USERNOTICE", {{"login", who.toLower()},
						    {"display-name", who},
						    {"msg-id", "subgift"},
						    {"msg-param-recipient-display-name", to},
						    {"system-msg", who + " gifted a sub to " + to + "!"}})};
		return {base("USERNOTICE", {{"login", who.toLower()},
					    {"display-name", who},
					    {"msg-id", "submysterygift"},
					    {"msg-param-mass-gift-count", QString::number(cnt)},
					    {"msg-param-community-gift-id", corr.isEmpty() ? "kg" + QString::number(now_ms()) : corr},
					    {"system-msg", QString("%1 gifted %2 subs to the community!").arg(who).arg(cnt)}})};
	}
	if (ev == "StreamHostedEvent") {
		QString who = uname(d.value("user"));
		if (who.isEmpty())
			who = s(d.value("host_username"));
		QJsonObject msg = d.value("message").toObject();
		int v = (int)(msg.contains("numberOfViewers") ? n(msg.value("numberOfViewers")) : n(d.value("number_viewers")));
		QString text = s(msg.value("optionalMessage"));
		if (text.isEmpty())
			text = s(d.value("optional_message"));
		return {base("USERNOTICE",
			     {{"login", who.toLower()},
			      {"display-name", who},
			      {"msg-id", "raid"},
			      {"msg-param-displayName", who},
			      {"msg-param-viewerCount", QString::number(v)},
			      {"system-msg", QString("%1 is hosting with %2 viewer%3!").arg(who).arg(v).arg(v == 1 ? "" : "s")}},
			     text)};
	}
	if (ev == "RewardRedeemedEvent") {
		QString who = s(d.value("username"));
		return {base("REDEEM",
			     {{"user-id", d.contains("user_id") ? "k" + s(d.value("user_id")) : ""},
			      {"login", who.toLower()},
			      {"display-name", who},
			      {"reward-title", s(d.value("reward_title"))},
			      {"reward-color", s(d.value("reward_background_color"))},
			      {"id", s(d.value("id"))}},
			     s(d.value("user_input")))};
	}
	if (ev == "KicksGifted") {
		QJsonObject snd = d.value("sender").toObject(), g = d.value("gift").toObject();
		Msg m = base("KICKS", {}, s(d.value("message")));
		user_tags(m, snd);
		m.set("color", s(snd.value("username_color")));
		m.set("kicks", QString::number((qint64)n(g.value("amount"))));
		m.set("gift-name", s(g.value("name")));
		m.set("id", s(d.value("gift_transaction_id")));
		m.nick = m.tag("login");
		return {m};
	}
	if (ev == "ChatSettingsChanged") {
		QJsonObject st = d.value("settings").toObject();
		if (st.contains("channel_id") && k.channel_id && (qint64)n(st.value("channel_id")) != k.channel_id)
			return {};
		return {base("ROOMSTATE", modes_from(st.isEmpty() ? d : st))};
	}
	if (ev == "ChatroomUpdatedEvent")
		return {base("ROOMSTATE", modes_from(d))};
	return {};
}

void set_pusher(const std::string &key, const std::string &cluster)
{
	static const QRegularExpression OK("^[A-Za-z0-9-]{1,64}$");
	if (OK.match(QString::fromStdString(key)).hasMatch() && OK.match(QString::fromStdString(cluster)).hasMatch()) {
		g_pusher_key = key;
		g_pusher_cluster = cluster;
	}
}

void know(const KickInfo &k)
{
	if (!k.slug.isEmpty() && k.chatroom_id)
		g_known.insert(k.slug.toLower(), k);
}

void info(const QString &slug_in, std::function<void(std::optional<KickInfo>)> done)
{
	QString slug = slug_in.toLower();
	if (slug.startsWith('@'))
		slug.remove(0, 1);
	std::string base = "https://kick.com/api/v2/channels/" + QUrl::toPercentEncoding(slug).toStdString();
	// kick.com often won't answer an app: for a channel whose ids are known, they do
	if (auto k = g_known.constFind(slug); k != g_known.constEnd())
		done = [done, known = *k](std::optional<KickInfo> got) { done(got ? got : std::optional<KickInfo>(known)); };
	run_bg(Pool::Api, [base, done] {
		auto a = st::http("GET", base, {"Accept: application/json"}, "", 15, cancel_flag());
		auto b = st::http("GET", base + "/chatroom", {"Accept: application/json"}, "", 15, cancel_flag());
		post_ui([a, b, done] {
			QJsonObject c = a.ok() ? QJsonDocument::fromJson(QByteArray::fromStdString(a.body)).object() : QJsonObject();
			QJsonObject room = b.ok() ? QJsonDocument::fromJson(QByteArray::fromStdString(b.body)).object() : QJsonObject();
			QJsonObject cr = c.value("chatroom").toObject();
			if (!cr.contains("id")) {
				done(std::nullopt);
				return;
			}
			KickInfo k;
			k.slug = s(c.value("slug"));
			QJsonObject u = c.value("user").toObject();
			k.name = s(u.value("username"));
			if (k.name.isEmpty())
				k.name = k.slug;
			k.channel_id = (qint64)n(c.value("id"));
			k.user_id = (qint64)n(c.value("user_id"));
			k.chatroom_id = (qint64)n(cr.value("id"));
			k.room_id = "k" + QString::number(k.user_id);
			k.avatar = s(u.value("profile_pic"));
			for (const QJsonValue &v : c.value("subscriber_badges").toArray()) {
				QJsonObject o = v.toObject();
				k.sub_badges.push_back({(int)n(o.value("months")), s(o.value("badge_image").toObject().value("src"))});
			}
			std::sort(k.sub_badges.begin(), k.sub_badges.end(),
				  [](const KickInfo::SubBadge &x, const KickInfo::SubBadge &y) { return x.months > y.months; });
			k.modes = modes_from(room.isEmpty() ? cr : room);
			done(k);
		});
	});
}

void history(const KickInfo &k, std::function<void(QVector<Msg>)> done)
{
	if (!k.channel_id) {
		done({});
		return;
	}
	get("https://kick.com/api/v2/channels/" + std::to_string(k.channel_id) + "/messages",
	    [k, done](HttpResult r) {
		    QVector<Msg> out;
		    if (r.ok()) {
			    QJsonArray a = QJsonDocument::fromJson(QByteArray::fromStdString(r.body))
						   .object()
						   .value("data")
						   .toObject()
						   .value("messages")
						   .toArray();
			    for (int i = a.size() - 1; i >= 0; i--)
				    out.push_back(chat_message(a.at(i).toObject(), k));
		    }
		    done(out);
	    },
	    4);
}

QByteArray badge_svg(const QString &type)
{
	struct Icon {
		const char *type, *bg, *fg, *path;
	};
	static const Icon ICONS[] = {
		{"broadcaster", "#53fc18", "#000", "M5 5h6v6H5z M11 7l3-2v6l-3-2z"},
		{"moderator", "#00c7ff", "#000", "M4 12 10 6l1-2 1 1-2 1-6 6z M9 9l3 3"},
		{"vip", "#ffc800", "#000", "M3 7l2-3h6l2 3-5 6z"},
		{"og", "#00e5ff", "#000", "M4 8a4 4 0 1 0 8 0 4 4 0 1 0-8 0"},
		{"founder", "#ffd700", "#000", "M8 3l1.5 3.5L13 7l-2.6 2.4L11 13 8 11l-3 2 .6-3.6L3 7l3.5-.5z"},
		{"verified", "#1475e1", "#fff", "M5 8l2 2 4-4"},
		{"staff", "#e9113c", "#fff", "M5 5h6v6H5z"},
		{"sub-gifter", "#a970ff", "#fff", "M4 7h8v6H4z M3 5h10v2H3z M8 5v8"},
		{"sidekick", "#ff6a4a", "#000", "M8 3l5 5-5 5-5-5z"},
	};
	for (auto &i : ICONS) {
		if (type != i.type)
			continue;
		QString p = i.path;
		bool filled = (p.endsWith('z') || p.contains("z ")) && type != "verified" && type != "moderator";
		return QString("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><rect width=\"16\" height=\"16\" "
			       "rx=\"3\" fill=\"%1\"/><path d=\"%2\" fill=\"%3\" stroke=\"%4\" stroke-width=\"1.4\" "
			       "stroke-linecap=\"round\" stroke-linejoin=\"round\"/></svg>")
			.arg(i.bg, p, filled ? i.fg : "none", i.fg)
			.toUtf8();
	}
	return {};
}

} // namespace kick

// ------------------------------------------------------------------ the socket

struct KickChat::Impl : std::enable_shared_from_this<KickChat::Impl> {
	QString slug;
	std::function<void(const KickInfo &)> on_info;
	std::function<void(const Msg &)> on_msg;
	std::function<void(bool)> on_status;
	std::optional<KickInfo> k;
	std::shared_ptr<WebSocket> ws;
	int delay = 1000, info_wait = 2000, activity = 120;
	bool gone = false;
	QTimer *idle = nullptr, *dead = nullptr, *again = nullptr, *refind = nullptr;

	void find()
	{
		std::weak_ptr<Impl> wk = shared_from_this();
		kick::info(slug, [wk](std::optional<KickInfo> i) {
			auto s = wk.lock();
			if (!s || s->gone)
				return;
			if (!i) {
				s->on_status(false);
				s->refind->start(s->info_wait);
				s->info_wait = std::min(s->info_wait * 2, 60000);
				return;
			}
			s->k = i;
			s->on_info(*i);
			s->open();
		});
	}

	void alive()
	{
		dead->stop();
		idle->start(activity * 1000);
	}

	void send_json(const QJsonObject &o)
	{
		if (ws)
			ws->send(QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString());
	}

	void open()
	{
		if (gone)
			return;
		std::weak_ptr<Impl> wk = shared_from_this();
		WebSocket::Handlers h;
		h.on_text = [wk](const std::string &data) {
			if (auto s = wk.lock())
				s->text(data);
		};
		h.on_close = [wk] {
			auto s = wk.lock();
			if (!s || s->gone)
				return;
			s->idle->stop();
			s->dead->stop();
			s->on_status(false);
			s->again->start(s->delay);
			s->delay = std::min(s->delay * 2, 30000);
		};
		ws = WebSocket::open(std::string("wss://ws-") + g_pusher_cluster + ".pusher.com/app/" + g_pusher_key +
					     "?protocol=7&client=js&version=8.4.0&flash=false",
				     std::move(h));
	}

	void text(const std::string &data)
	{
		alive();
		QJsonObject m = QJsonDocument::fromJson(QByteArray::fromStdString(data)).object();
		QString ev = m.value("event").toString();
		if (ev == "pusher:connection_established") {
			int a = (int)n(QJsonDocument::fromJson(m.value("data").toString().toUtf8()).object().value("activity_timeout"));
			if (a > 0)
				activity = a;
			alive();
			QString r = QString::number(k->chatroom_id), c = QString::number(k->channel_id);
			for (const QString &ch : {"chatrooms." + r + ".v2", "chatroom_" + r, "chatrooms." + r, "channel_" + c, "channel." + c})
				send_json({{"event", "pusher:subscribe"}, {"data", QJsonObject{{"auth", ""}, {"channel", ch}}}});
			delay = 1000;
			on_status(true);
			if (!k->modes.isEmpty()) {
				Msg rs;
				rs.platform = "kick";
				rs.cmd = "ROOMSTATE";
				rs.chan = k->slug;
				rs.tags = k->modes;
				rs.set("room-id", k->room_id);
				on_msg(rs);
			}
			return;
		}
		if (ev == "pusher:ping") {
			send_json({{"event", "pusher:pong"}, {"data", QJsonObject()}});
			return;
		}
		if (ev.isEmpty() || ev.startsWith("pusher"))
			return;
		QJsonValue dv = m.value("data");
		QJsonObject d = dv.isString() ? QJsonDocument::fromJson(dv.toString().toUtf8()).object() : dv.toObject();
		for (const Msg &x : kick::event(ev, d, *k))
			on_msg(x);
	}
};

KickChat::KickChat(const QString &slug, std::function<void(const KickInfo &)> on_info,
		   std::function<void(const Msg &)> on_msg, std::function<void(bool)> on_status)
	: d(std::make_shared<Impl>())
{
	d->slug = slug;
	d->on_info = std::move(on_info);
	d->on_msg = std::move(on_msg);
	d->on_status = std::move(on_status);
	d->idle = new QTimer();
	d->idle->setSingleShot(true);
	d->dead = new QTimer();
	d->dead->setSingleShot(true);
	d->again = new QTimer();
	d->again->setSingleShot(true);
	d->refind = new QTimer();
	d->refind->setSingleShot(true);
	std::weak_ptr<Impl> wk = d;
	QObject::connect(d->refind, &QTimer::timeout, [wk] {
		if (auto s = wk.lock())
			if (!s->gone)
				s->find();
	});
	// quiet for a while: ping; no answer in 30 s and the socket is dead
	QObject::connect(d->idle, &QTimer::timeout, [wk] {
		if (auto s = wk.lock()) {
			s->send_json({{"event", "pusher:ping"}, {"data", QJsonObject()}});
			s->dead->start(30000);
		}
	});
	QObject::connect(d->dead, &QTimer::timeout, [wk] {
		if (auto s = wk.lock())
			if (s->ws)
				s->ws->close();
	});
	QObject::connect(d->again, &QTimer::timeout, [wk] {
		if (auto s = wk.lock())
			s->open();
	});
	d->find();
}

KickChat::~KickChat()
{
	d->gone = true;
	if (d->ws)
		d->ws->close();
	delete d->idle;
	delete d->dead;
	delete d->again;
	delete d->refind;
}

} // namespace cp
