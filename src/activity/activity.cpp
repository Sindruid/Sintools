// The Activity dock's kinds, settings and events (see activity.hpp).
#include "activity.hpp"
#include "async.hpp"
#include "ears.hpp"
#include "overlay/alerts.hpp"
#include "util.hpp"

#include <util/platform.h>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace act {

const Kind KINDS[] = {
	{"follow", "Follow", "FOLLOW", "#9b8cff", true, nullptr, 0, "follow"},
	{"sub", "Sub", "SUB", "#ffb020", true, nullptr, 0, "sub"},
	{"resub", "Resub", "RESUB", "#ffb020", true, "months", 0, "resub"},
	{"gift", "Gift sub", "GIFT", "#ff8a3d", true, nullptr, 0, "gift"},
	{"bomb", "Gift bomb", "GIFTS", "#ff6a3d", true, "subs", 10, "bomb"},
	{"raid", "Raid", "RAID", "#2fc5ff", true, "viewers", 100, "raid"},
	{"bits", "Cheer", "CHEER", "#c26bff", true, "bits", 1000, "bits"},
	{"kicks", "Kicks", "KICKS", "#53fc18", true, "Kicks", 1000, "kicks"},
	{"host", "Host", "HOST", "#53fc18", true, "viewers", 100, "host"},
	{"redeem", "Redemption", "REDEEM", "#5c9dff", true, "points", 0, "redeem"},
	{"unlock", "Emote unlock", "UNLOCK", "#00c8af", false, "points", 0, nullptr},
	{"hype", "Hype train", "HYPE", "#ff6a4a", true, "level", 0, "hype"},
	{"power", "Power-up", "POWER", "#00d6d6", true, "bits", 0, "power"},
	{"charity", "Charity", "CHARITY", "#ff5fa2", true, "amount", 0, "charity"},
	// A tip from another site (tips/: Streamlabs, StreamElements, Ko-fi, ...), in rough US dollars
	{"tip", "Tip", "TIP", "#e8a317", true, "dollars", 20, "tip"},
	{"shoutout", "Shoutout", "SHOUTOUT", "#5c9dff", true, "viewers", 0, "shoutout"},
	{"streak", "Watch streak", "STREAK", "#7bd88f", false, "streams", 0, nullptr},
	{"first", "First message", "FIRST", "#adadb8", false, nullptr, 0, nullptr},
	{"ad", "Ad break", "AD", "#d29922", true, nullptr, 0, nullptr},
	// YouTube's (a new subscriber is a follow). Super Chats count in rough US dollars.
	{"superchat", "Super Chat", "SUPER CHAT", "#ffca28", true, "dollars", 20, "superchat"},
	{"sticker", "Super Sticker", "STICKER", "#ffca28", true, "dollars", 20, "superchat"},
	{"member", "New member", "MEMBER", "#2ba640", true, nullptr, 0, "member"},
	{"milestone", "Member milestone", "MILESTONE", "#2ba640", true, "months", 0, nullptr},
	{"gifting", "Gifted memberships", "GIFTED", "#3ecf5a", true, "gifts", 10, "ytgift"},
	{"jewels", "Jewels", "JEWELS", "#ff5fa2", true, "Jewels", 0, nullptr},
};
static_assert(std::size(KINDS) == KIND_COUNT);

const Kind *kind(const QString &id)
{
	for (const Kind &k : KINDS)
		if (id == k.id)
			return &k;
	return nullptr;
}

const KindCfg &Cfg::of(const QString &id) const
{
	static const KindCfg none{false};
	auto it = kinds.find(id);
	return it == kinds.end() ? none : it->second;
}

Cfg default_cfg()
{
	Cfg c;
	for (const Kind &k : KINDS) {
		KindCfg x;
		x.show = k.on;
		x.color = QColor(k.color);
		x.highlight = k.highlight;
		x.sound = k.on && strcmp(k.id, "follow") && strcmp(k.id, "redeem") && strcmp(k.id, "ad");
		c.kinds[k.id] = x;
	}
	return c;
}

namespace {

const char *FILE_NAME = "activity.json";
std::mutex g_mu; // activity.json: the dock (UI thread) and the settings page (its server's thread)
std::function<void()> g_changed;                   // (UI thread)
std::function<void(const QString &)> g_do;         // (UI thread)

QJsonObject read_json(const char *name)
{
	st::Data d(obs_data_create_from_json_file_safe(st::config_path(name).c_str(), "bak"));
	if (!d)
		return {};
	const char *j = obs_data_get_json(d.get());
	return j ? QJsonDocument::fromJson(QByteArray(j)).object() : QJsonObject();
}

QString color_str(const QColor &c)
{
	return c.isValid() ? c.name() : QString();
}

Cfg from_json(const QJsonObject &o)
{
	Cfg c = default_cfg();
	auto b = [&o](const char *k, bool d) { return o.value(k).toBool(d); };
	auto i = [&o](const char *k, int d, int lo, int hi) { return std::clamp(o.value(k).toInt(d), lo, hi); };
	c.twitch = b("twitch", c.twitch);
	c.kick = b("kick", c.kick);
	c.youtube = b("youtube", c.youtube);
	c.twitch_channel = o.value("twitchChannel").toString().trimmed().left(100);
	c.kick_channel = o.value("kickChannel").toString().trimmed().left(100);
	c.newest_top = b("newestTop", c.newest_top);
	c.keep = i("keep", c.keep, 50, 5000);
	c.persist = b("persist", c.persist);
	c.on_live = i("onLive", c.on_live, 0, 2);
	c.unread = b("unread", c.unread);
	c.group_gifts = b("groupGifts", c.group_gifts);
	c.only_unread = b("onlyUnread", false);
	c.only_highlight = b("onlyHighlight", false);
	c.text_size = i("textSize", c.text_size, 8, 24);
	c.density = i("density", c.density, 0, 2);
	c.time = i("time", c.time, 0, 3);
	c.icon = b("icon", c.icon);
	c.tag = b("tag", c.tag);
	c.bar = b("bar", c.bar);
	c.messages = b("messages", c.messages);
	c.msg_lines = i("msgLines", c.msg_lines, 0, 10);
	c.alt_rows = b("altRows", c.alt_rows);
	c.toolbar = b("toolbar", c.toolbar);
	c.bg = QColor(o.value("bg").toString());
	c.text = QColor(o.value("text").toString());
	c.sound = b("sound", c.sound);
	c.sound_file = o.value("soundFile").toString(c.sound_file);
	if (c.sound_file != "chime" && c.sound_file != "low" && !st::file_exists(c.sound_file.toStdString()))
		c.sound_file = "chime";
	c.volume = i("volume", c.volume, 0, 100);
	c.sound_gap = std::clamp(o.value("soundGap").toDouble(c.sound_gap), 0.0, 30.0);
	QJsonObject ks = o.value("kinds").toObject();
	for (const Kind &k : KINDS) {
		QJsonObject e = ks.value(k.id).toObject();
		KindCfg &x = c.kinds[k.id];
		x.show = e.value("show").toBool(x.show);
		x.sound = e.value("sound").toBool(x.sound);
		QColor col(e.value("color").toString());
		if (col.isValid())
			x.color = col;
		x.min = std::clamp<long long>((long long)e.value("min").toDouble(0), 0, 100000000);
		x.highlight = std::clamp<long long>((long long)e.value("highlight").toDouble((double)x.highlight), 0, 100000000);
	}
	return c;
}

QJsonObject to_json(const Cfg &c)
{
	QJsonObject ks;
	for (auto &[id, x] : c.kinds)
		ks[id] = QJsonObject{{"show", x.show},
				     {"sound", x.sound},
				     {"color", color_str(x.color)},
				     {"min", (double)x.min},
				     {"highlight", (double)x.highlight}};
	return QJsonObject{{"twitch", c.twitch},
			   {"kick", c.kick},
			   {"youtube", c.youtube},
			   {"twitchChannel", c.twitch_channel},
			   {"kickChannel", c.kick_channel},
			   {"newestTop", c.newest_top},
			   {"keep", c.keep},
			   {"persist", c.persist},
			   {"onLive", c.on_live},
			   {"unread", c.unread},
			   {"groupGifts", c.group_gifts},
			   {"onlyUnread", c.only_unread},
			   {"onlyHighlight", c.only_highlight},
			   {"textSize", c.text_size},
			   {"density", c.density},
			   {"time", c.time},
			   {"icon", c.icon},
			   {"tag", c.tag},
			   {"bar", c.bar},
			   {"messages", c.messages},
			   {"msgLines", c.msg_lines},
			   {"altRows", c.alt_rows},
			   {"toolbar", c.toolbar},
			   {"bg", color_str(c.bg)},
			   {"text", color_str(c.text)},
			   {"sound", c.sound},
			   {"soundFile", c.sound_file},
			   {"volume", c.volume},
			   {"soundGap", c.sound_gap},
			   {"kinds", ks}};
}

void write_locked(const Cfg &c)
{
	st::Data d = st::data_json(QJsonDocument(to_json(c)).toJson(QJsonDocument::Compact).toStdString());
	if (d)
		obs_data_save_json_safe(d.get(), st::config_path(FILE_NAME).c_str(), "tmp", "bak");
}

QJsonObject merge(QJsonObject into, const QJsonObject &patch)
{
	for (auto it = patch.begin(); it != patch.end(); ++it) {
		if (it.value().isObject() && into.value(it.key()).isObject())
			into[it.key()] = merge(into.value(it.key()).toObject(), it.value().toObject());
		else
			into[it.key()] = it.value();
	}
	return into;
}

std::string page_json_locked(const Cfg &c)
{
	QJsonObject o = to_json(c);
	QString f = c.sound_file;
	o["soundName"] = f == "chime" || f == "low" ? QString() : QFileInfo(f).fileName();
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

void tell_dock()
{
	cp::post_ui([] {
		if (g_changed)
			g_changed();
	});
}

} // namespace

Cfg load_cfg()
{
	std::lock_guard<std::mutex> g(g_mu);
	return from_json(read_json(FILE_NAME));
}

void save_cfg(const Cfg &c)
{
	std::lock_guard<std::mutex> g(g_mu);
	write_locked(c);
}

std::string sound_path(const Cfg &c)
{
	return c.sound_file == "chime" ? st::module_data_path("sounds/chat-sound.wav")
	       : c.sound_file == "low" ? st::module_data_path("sounds/chat-sound-low.wav")
				       : c.sound_file.toStdString();
}

void set_dock_hooks(std::function<void()> changed, std::function<void(const QString &)> act)
{
	g_changed = std::move(changed);
	g_do = std::move(act);
}

std::string page_json()
{
	std::lock_guard<std::mutex> g(g_mu);
	return page_json_locked(from_json(read_json(FILE_NAME)));
}

std::string page_kinds_json()
{
	QJsonArray a;
	for (const Kind &k : KINDS)
		a.append(QJsonObject{{"id", k.id},
				     {"label", k.label},
				     {"unit", k.unit ? QString(k.unit) : QString()},
				     {"color", k.color},
				     {"alert", k.alert != nullptr}});
	return QJsonDocument(a).toJson(QJsonDocument::Compact).toStdString();
}

std::string page_patch(const std::string &patch)
{
	QJsonObject p = QJsonDocument::fromJson(QByteArray::fromStdString(patch)).object();
	p.remove("soundFile"); // (only an upload sets a file; "chime" and "low" come as soundPick)
	QString pick = p.take("soundPick").toString();
	std::string out;
	{
		std::lock_guard<std::mutex> g(g_mu);
		QJsonObject now = to_json(from_json(read_json(FILE_NAME)));
		if (pick == "chime" || pick == "low")
			now["soundFile"] = pick;
		Cfg c = from_json(merge(now, p));
		write_locked(c);
		out = page_json_locked(c);
	}
	tell_dock();
	return out;
}

std::string page_reset()
{
	std::string out;
	{
		std::lock_guard<std::mutex> g(g_mu);
		Cfg c = default_cfg();
		write_locked(c);
		out = page_json_locked(c);
	}
	tell_dock();
	return out;
}

bool page_do(const std::string &what)
{
	if (what == "play") {
		Cfg c = load_cfg();
		double v = c.volume / 100.0;
		std::string path = sound_path(c);
		if (!path.empty())
			ears::play(path, (float)(v * v));
		return true;
	}
	if (what != "test" && what != "clear" && what != "read" && what != "show")
		return false;
	QString w = QString::fromStdString(what);
	cp::post_ui([w] {
		if (g_do)
			g_do(w);
	});
	return true;
}

std::string page_sound_file(const std::string &bytes)
{
	if (ov::alert_file_ext(false, bytes) != "wav")
		return "";
	std::string path = st::config_path("activity-sound.wav");
	FILE *f = os_fopen(path.c_str(), "wb");
	if (!f)
		return "";
	bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
	fclose(f);
	if (!ok)
		return "";
	std::string out;
	{
		std::lock_guard<std::mutex> g(g_mu);
		QJsonObject now = to_json(from_json(read_json(FILE_NAME)));
		now["soundFile"] = QString::fromStdString(path);
		Cfg c = from_json(now);
		write_locked(c);
		out = page_json_locked(c);
	}
	tell_dock();
	return out;
}

QJsonObject Ev::to_json() const
{
	QJsonObject vars;
	for (auto it = v.begin(); it != v.end(); ++it)
		vars[it.key()] = it.value();
	QJsonObject o{{"kind", kind}, {"platform", platform}, {"name", name}, {"at", (double)at}, {"n", (double)n}};
	if (!login.isEmpty())
		o["login"] = login;
	if (!msg.isEmpty())
		o["msg"] = msg;
	if (!vars.isEmpty())
		o["v"] = vars;
	if (!recipients.isEmpty()) // (one string: obs_data keeps only arrays of objects)
		o["to"] = recipients.join(',');
	if (unread)
		o["unread"] = true;
	if (test)
		o["test"] = true;
	return o;
}

Ev Ev::from_json(const QJsonObject &o)
{
	Ev e;
	e.kind = o.value("kind").toString();
	e.platform = o.value("platform").toString("twitch");
	e.name = o.value("name").toString();
	e.login = o.value("login").toString();
	e.msg = o.value("msg").toString();
	e.at = (qint64)o.value("at").toDouble();
	e.n = (long long)o.value("n").toDouble();
	QJsonObject vars = o.value("v").toObject();
	for (auto it = vars.begin(); it != vars.end(); ++it)
		e.v.insert(it.key(), it.value().toString());
	e.recipients = o.value("to").toString().split(',', Qt::SkipEmptyParts);
	e.unread = o.value("unread").toBool();
	e.test = o.value("test").toBool();
	return e;
}

std::vector<std::pair<QString, bool>> describe(const Ev &e)
{
	std::vector<std::pair<QString, bool>> out;
	auto t = [&out](const QString &s) { out.push_back({s, false}); };
	auto b = [&out](const QString &s) { out.push_back({s, true}); };
	auto v = [&e](const char *k) { return e.v.value(k); };
	auto many = [](const QString &n, const char *one, const char *more) {
		return n + " " + (n == "1" ? one : more);
	};
	auto tier = [&] {
		if (!v("tier").isEmpty())
			t(" \xC2\xB7 " + v("tier"));
	};
	const QString &k = e.kind;
	if (k == "follow") {
		t(e.platform == "youtube" ? "subscribed" : "followed"); // a YouTube "follow" is a (free) subscription
	} else if (k == "sub") {
		t("subscribed");
		tier();
	} else if (k == "resub") {
		t("resubscribed");
		if (!v("months").isEmpty()) {
			t(" \xC2\xB7 ");
			b(many(v("months"), "month", "months"));
		}
		tier();
	} else if (k == "gift") {
		t("gifted a sub to ");
		b(v("recipient").isEmpty() ? "someone" : v("recipient"));
	} else if (k == "bomb") {
		t("gifted ");
		b(many(v("count"), "sub", "subs"));
		tier();
	} else if (k == "raid" || k == "host") {
		t(k == "raid" ? "raided with " : "hosted with ");
		b(many(v("viewers"), "viewer", "viewers"));
	} else if (k == "bits") {
		t("cheered ");
		b(many(v("amount"), "bit", "bits"));
	} else if (k == "kicks") {
		t("sent ");
		b(many(v("amount"), "Kick", "Kicks"));
		if (!v("gift").isEmpty())
			t(" \xC2\xB7 " + v("gift"));
	} else if (k == "redeem") {
		t("redeemed ");
		b(v("reward"));
		if (!v("cost").isEmpty())
			t(" \xC2\xB7 " + many(v("cost"), "point", "points"));
	} else if (k == "unlock") {
		t(v("what"));
		if (!v("cost").isEmpty())
			t(" \xC2\xB7 " + many(v("cost"), "point", "points"));
	} else if (k == "hype") {
		t(v("status") + " ");
		b("level " + v("level"));
		if (!v("top").isEmpty())
			t(" \xC2\xB7 top: " + v("top"));
	} else if (k == "power") {
		t("used ");
		b(v("power"));
		if (!v("amount").isEmpty())
			t(" \xC2\xB7 " + many(v("amount"), "bit", "bits"));
	} else if (k == "charity") {
		t("gave ");
		b(v("amount"));
		if (!v("charity").isEmpty())
			t(" to " + v("charity"));
	} else if (k == "shoutout") {
		t("shouted you out to ");
		b(many(v("viewers"), "viewer", "viewers"));
	} else if (k == "streak") {
		t("watched ");
		b(many(v("months"), "stream", "streams"));
		t(" in a row");
	} else if (k == "first") {
		t("chatted for the first time");
	} else if (k == "ad") {
		b(v("length") + " s");
		t(v("auto") == "1" ? " \xC2\xB7 scheduled" : " \xC2\xB7 started");
	} else if (k == "tip") {
		t("tipped ");
		b(v("amount"));
		if (!v("gift").isEmpty())
			t(" \xC2\xB7 " + v("gift"));
		if (!v("via").isEmpty())
			t(" on " + v("via"));
	} else if (k == "superchat" || k == "sticker") {
		t(k == "superchat" ? "sent a Super Chat " : "sent a Super Sticker ");
		b(v("amount"));
	} else if (k == "member") {
		t(v("upgrade") == "1" ? "upgraded their membership" : "became a member");
		if (!v("level").isEmpty())
			t(" \xC2\xB7 " + v("level"));
	} else if (k == "milestone") {
		t("has been a member for ");
		b(many(v("months"), "month", "months"));
	} else if (k == "gifting") {
		t("gifted ");
		b(many(v("count"), "membership", "memberships"));
		if (!v("level").isEmpty())
			t(" \xC2\xB7 " + v("level"));
	} else if (k == "jewels") {
		t("sent ");
		b(v("gift").isEmpty() ? many(v("amount"), "Jewel", "Jewels") : v("gift"));
		if (!v("gift").isEmpty() && !v("amount").isEmpty())
			t(" \xC2\xB7 " + many(v("amount"), "Jewel", "Jewels"));
	}
	return out;
}

} // namespace act
