// Sintools Chat, the source (see engine.hpp).
#include "engine.hpp"
#include "async.hpp"
#include "ws.hpp"
#include "chat-paint.hpp"
#include "feed.hpp"
#include "gfx.hpp"
#include "images.hpp"
#include "kit.hpp"
#include "look.hpp"
#include "util.hpp"

#include <obs-module.h>
#include <callback/calldata.h>
#include <callback/proc.h>

#include <QBuffer>
#include <QDateTime>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <unordered_map>

namespace ov {

const char *const CHAT_ID = "sintools_chat";
const char *const LEGACY_ID = "obspet_chat";
const char *const OLD_SINTOOLS_ID = "sindruid_chat";

bool is_chat(const char *id)
{
	return id && (strcmp(id, CHAT_ID) == 0 || strcmp(id, LEGACY_ID) == 0 || strcmp(id, OLD_SINTOOLS_ID) == 0);
}

namespace {

EngineHost g_cfg;
bool g_loaded = false;

QJsonObject jobj(const std::string &s)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(s)).object();
}
std::string jdump(const QJsonObject &o)
{
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

// ------------------------------------------------------------------ settings

struct Cfg {
	QString channel, kick; // as typed ("" = the signed-in channel)
	bool twitch_on = true, kick_on = true, youtube = true, test = false, follow = true;
	int width = 440, height = 720;
	int scale = 100; // % ("chat_scale"): the whole chat bigger or smaller, inside the same width and height
	ChatLook look;   // (already scaled)
};

// "chat_scale" as a source has it: 0 (no value yet, raw settings) is 100
int chat_scale_of(obs_data_t *s)
{
	long long v = s ? obs_data_get_int(s, "chat_scale") : 0;
	return v <= 0 ? 100 : (int)std::clamp<long long>(v, 25, 400);
}

// the look drawn `scale`% as big: its text and the px around it (the margins at the source's edges stay)
void scale_look(ChatLook &L, int scale)
{
	if (scale == 100)
		return;
	auto k = [scale](int v) { return (int)std::lround(v * scale / 100.0); };
	L.size = std::max(4, k(L.size));
	L.outline = k(L.outline);
	L.radius = k(L.radius);
	L.padding = k(L.padding);
	L.gap = k(L.gap);
}

Cfg read_cfg(obs_data_t *s)
{
	Cfg c;
	c.channel = QString::fromStdString(st::str(s, "channel"));
	c.kick = QString::fromStdString(st::str(s, "kick"));
	c.twitch_on = obs_data_get_bool(s, "twitch_on");
	c.kick_on = obs_data_get_bool(s, "kick_on");
	c.youtube = obs_data_get_bool(s, "youtube");
	c.test = obs_data_get_bool(s, "test");
	c.follow = obs_data_get_bool(s, "follow");
	c.width = (int)std::clamp<long long>(obs_data_get_int(s, "width"), 50, 8192);
	c.height = (int)std::clamp<long long>(obs_data_get_int(s, "height"), 50, 8192);
	c.look = c.follow ? shared_look() : ChatLook::defaults();
	if (!c.follow)
		c.look.read(s);
	c.scale = chat_scale_of(s);
	scale_look(c.look, c.scale);
	return c;
}

void defaults(obs_data_t *s, bool legacy)
{
	ChatLook::set_defaults(s);
	obs_data_set_default_string(s, "channel", "");
	obs_data_set_default_string(s, "kick", "");
	obs_data_set_default_bool(s, "twitch_on", true);
	obs_data_set_default_bool(s, "kick_on", true);
	obs_data_set_default_bool(s, "youtube", true);
	obs_data_set_default_bool(s, "test", false);
	obs_data_set_default_bool(s, "follow", !legacy);
	obs_data_set_default_int(s, "width", legacy ? 450 : 440);
	obs_data_set_default_int(s, "height", legacy ? 700 : 720);
	obs_data_set_default_int(s, "chat_scale", 100);
	if (legacy) { // OBSPETS Chat's old defaults: its look was its own
		obs_data_set_default_string(s, "theme", "custom");
		obs_data_set_default_int(s, "size", 24);
		obs_data_set_default_int(s, "max", 30);
		obs_data_set_default_int(s, "fade", 30);
	}
}

// OBSPETS Chat kept its font as an OBS font object: into the look's keys, once
void migrate_legacy(obs_data_t *s)
{
	obs_data_item_t *it = obs_data_item_byname(s, "font");
	bool obj = it && obs_data_item_gettype(it) == OBS_DATA_OBJECT;
	obs_data_item_release(&it);
	if (!obj)
		return;
	st::Data f(obs_data_get_obj(s, "font"));
	std::string face = f ? st::str(f.get(), "face") : std::string();
	long long size = f ? obs_data_get_int(f.get(), "size") : 0, fl = f ? obs_data_get_int(f.get(), "flags") : 0;
	obs_data_erase(s, "font"); // (an object: a string can't take its place until it's gone)
	if (!face.empty())
		obs_data_set_string(s, "font", face.c_str());
	if (size > 0)
		obs_data_set_int(s, "size", std::clamp<long long>(size, 8, 120));
	obs_data_set_bool(s, "bold", (fl & OBS_FONT_BOLD) != 0);
	obs_data_set_bool(s, "italic", (fl & OBS_FONT_ITALIC) != 0);
	obs_data_erase(s, "css"); // (the browser chat's own CSS: nothing draws it now)
}

// ------------------------------------------------------------------ made-up chat (test, preview)

struct Sample {
	const char *name, *color, *badges, *text, *emotes;
	int kind; // 0 plain, 1 first, 2 highlight, 3 reply, 4 mention
};
const Sample SAMPLES[] = {
	{"Nightowl", "#1E90FF", "", "hello chat!", "", 0},
	{"pixelpanda", "#FF4500", "subscriber/12", "Kappa that play was so clean", "25:0-4", 0},
	{"cozy_cactus", "#9ACD32", "", "first time here, hi everyone!", "", 1},
	{"ModMatt", "#8A2BE2", "moderator/1", "welcome! enjoy the stream", "", 3},
	{"toastyboi", "#DAA520", "subscriber/3", "\x01" "ACTION grabs a snack and settles in\x01", "", 0},
	{"lurkingLuna", "", "vip/1", "this message was highlighted with channel points", "", 2},
	{"quietfern", "#2E8B57", "", "hey @%me how's your day going?", "", 4},
	{"Nightowl", "#1E90FF", "", "LUL LUL", "425618:0-2,4-6", 0},
	{"pixelpanda", "#FF4500", "subscriber/12",
	 "been lurking for a while and finally saying hi. good vibes in here, how long have you been streaming?", "", 0},
	{"%me", "#B22222", "broadcaster/1", "thanks for hanging out, gg", "", 0},
};

const Room &sample_room()
{
	static Room r = [] {
		Room x;
		const QString B = "https://static-cdn.jtvnw.net/badges/v1/";
		x.badges.insert("broadcaster/1", B + "5527c58c-fb7d-422d-b71b-f309dcb85cc1/2");
		x.badges.insert("moderator/1", B + "3267646d-33f0-4b17-b3df-f923a41db1d0/2");
		x.badges.insert("vip/1", B + "b817aba4-fad8-49e2-b88a-7cc744dfa6ec/2");
		x.badges.insert("subscriber/12", B + "5d9f2208-5dd8-11e7-8513-2ff4adfae661/2");
		x.badges.insert("subscriber/3", B + "5d9f2208-5dd8-11e7-8513-2ff4adfae661/2");
		return x;
	}();
	return r;
}

cp::Msg sample_msg(int i, const QString &me)
{
	const Sample &s = SAMPLES[i % (int)(sizeof SAMPLES / sizeof SAMPLES[0])];
	cp::Msg m;
	m.platform = "test";
	m.cmd = "PRIVMSG";
	QString name = QString::fromUtf8(s.name).replace("%me", me);
	m.nick = name.toLower();
	m.text = QString::fromUtf8(s.text).replace("%me", me);
	m.set("display-name", name);
	m.set("color", s.color);
	m.set("badges", s.badges);
	m.set("emotes", s.emotes);
	m.set("id", "t" + QString::number(i));
	m.set("user-id", "u" + QString::number(i % 7));
	if (s.kind == 1)
		m.set("first-msg", "1");
	if (s.kind == 2)
		m.set("msg-id", "highlighted-message");
	if (s.kind == 3) {
		m.set("reply-parent-display-name", "cozy_cactus");
		m.set("reply-parent-user-login", "cozy_cactus");
		m.set("reply-parent-msg-body", "first time here, hi everyone!");
	}
	return m;
}

// ------------------------------------------------------------------ stream activity (engine_activity)

QJsonObject activity_json(const Activity &a)
{
	QJsonObject o;
	o["kind"] = QString::fromStdString(a.kind);
	o["label"] = QString::fromStdString(a.label);
	o["platform"] = QString::fromStdString(a.platform);
	o["name"] = QString::fromStdString(a.name);
	o["login"] = QString::fromStdString(a.login);
	o["color"] = QString::fromStdString(a.color);
	o["text"] = QString::fromStdString(a.text);
	o["msg"] = QString::fromStdString(a.msg);
	return o;
}

// One as a chat line: its label, the name, what happened, and what they wrote with it
cp::Msg activity_msg(const QJsonObject &a)
{
	cp::Msg m;
	m.platform = a.value("platform").toString();
	m.cmd = "PRIVMSG";
	QString name = a.value("name").toString(), login = a.value("login").toString();
	m.nick = (login.isEmpty() ? name : login).toLower();
	QString text = a.value("text").toString().trimmed(), msg = a.value("msg").toString().trimmed();
	m.text = msg.isEmpty() ? text : text + QString::fromUtf8(" \xE2\x80\x94 ") + msg;
	m.set("display-name", name);
	m.set("color", a.value("color").toString());
	m.set("act-tag", a.value("label").toString());
	return m;
}

// made-up ones (the made-up chat, the preview)
struct ActSample {
	const char *kind, *label, *name, *color, *text, *msg;
};
const ActSample ACT_SAMPLES[] = {
	{"raid", "Raid", "StarfallTV", "#9146FF", "raided with 42 viewers", ""},
	{"resub", "Resub", "pixelpanda", "#FF4500", "resubscribed \xC2\xB7 12 months", "a whole year already!"},
	{"follow", "Follow", "cozy_cactus", "#9ACD32", "followed", ""},
	{"bomb", "Gift bomb", "Nightowl", "#1E90FF", "gifted 5 subs", ""},
	{"bits", "Cheer", "lurkingLuna", "", "cheered 500 bits", ""},
	{"sub", "Sub", "quietfern", "#2E8B57", "subscribed", ""},
	{"gift", "Gift sub", "toastyboi", "#DAA520", "gifted a sub to quietfern", ""},
	{"redeem", "Redemption", "ModMatt", "#8A2BE2", "redeemed Hydrate", ""},
	{"tip", "Tip", "Nightowl", "#1E90FF", "tipped $5.00", "keep it up!"},
	{"kicks", "Kicks", "pixelpanda", "#FF4500", "sent 100 Kicks", ""},
	{"host", "Host", "StarfallTV", "#53FC18", "hosted with 12 viewers", ""},
	{"hype", "Hype train", "", "", "started level 1", ""},
	{"charity", "Charity", "cozy_cactus", "#9ACD32", "gave $10.00", ""},
};

// the i-th made-up one this look shows (false: it shows none)
bool sample_activity(const ChatLook &L, int i, QJsonObject &out)
{
	const int n = (int)(sizeof ACT_SAMPLES / sizeof ACT_SAMPLES[0]);
	for (int k = 0; k < n; k++) {
		const ActSample &a = ACT_SAMPLES[(i + k) % n];
		if (!L.shows_activity(a.kind))
			continue;
		Activity x;
		x.kind = a.kind;
		x.label = a.label;
		x.platform = a.kind == std::string("kicks") || a.kind == std::string("host") ? "kick" : "test";
		x.name = a.name;
		x.color = a.color;
		x.text = a.text;
		x.msg = a.msg;
		out = activity_json(x);
		return true;
	}
	return false;
}

// ------------------------------------------------------------------ the UI side -> the graphics side

struct Meta {
	QString id, uid, login, name;
	bool struck = false, redacted = false;
	bool old = false;   // from before (history, a restyle): no animation in
	uint64_t born = 0;  // gfx::now_ms when it first showed (its fade counts from then)
	QString platform, room, text; // for "hit" (a click on the line: who to moderate)
};

Meta meta_of(const ChatParts &p, bool struck, bool redacted, bool old, uint64_t born)
{
	Meta m{p.id, p.user, p.login, p.name, struck, redacted, old, born};
	m.platform = p.platform;
	m.room = p.room;
	m.text = redacted ? QString() : p.plain(300); // (a barred line's text is never handed out)
	return m;
}

struct Cmd {
	enum K { Add, Replace, DropId, DropUser, Clear, Yank, YankDone, Panel, Note } k;
	std::shared_ptr<ChatLine> line;
	Meta meta;
	QString key;
	long long req = 0;
	bool flag = false; // DropId: even a struck one; YankDone: took
	QImage img;        // Panel, Note
	int corner = 0;
};

struct YankReply {
	bool ready = false, found = false;
	double fx = .5, fy = .9, page_w = 0;
	std::string text, img;
};

// where a line is, for pets (the graphics side publishes it, any thread reads it)
struct Pub {
	QString id, uid, login, name;
	float x, y, w, h;
	bool struck, yanked;
	QString platform, room, text;
};

struct Shared {
	std::mutex mu;
	std::vector<Cmd> cmds;
	int W = 440, H = 720, max = 14, fade = 0, gap = 8, edge = 12, side = 16, pad = 0;
	bool right = false, down = false, panel = false;
	std::string anim = "slide";
	std::atomic<uint32_t> w{440}, h{720};
	// for pets
	std::vector<Pub> pub;
	long long top = 0, seq = 0;
	bool reported = false;
	std::map<long long, YankReply> yanks;
	std::string hide;
	std::string status;
	std::atomic<long long> test_n{0};
};

// ------------------------------------------------------------------ the UI side (UI thread only)

struct Ui : std::enable_shared_from_this<Ui> {
	std::weak_ptr<Shared> sh;
	obs_weak_source_t *self = nullptr;
	Cfg cfg;
	bool has_cfg = false;
	std::string paint_key;
	Filter filter;
	Mine mine;
	std::shared_ptr<Link> tw, kk;
	QString tw_on, kk_on; // the channels the links are for
	bool tw_up = false, kk_up = false;
	struct Wait {
		ChatParts parts;
		uint64_t since; // when it came (it waits for its pictures 1.5 s at most)
		bool old;
	};
	std::deque<Wait> waiting;
	struct Held {
		ChatParts parts;
		QTimer *timer;
	};
	std::map<QString, Held> held;
	std::vector<QString> held_order;
	QHash<QString, bool> verdicts; // id -> left (true) or deleted (false)
	std::deque<QString> verdict_order;
	struct Kept {
		ChatParts parts;
		uint64_t born;
	};
	std::deque<Kept> kept; // what's on screen, newest last (to draw again: a new look, a strike, a yank)
	QPointer<QTimer> test; // (a child of host(): gone with it when OBS closes)
	int test_i = 0;
	long long n = 0; // ids for lines without one
	bool flush_due = false;
	static constexpr uint64_t WAIT_MS = 1500;
	int gen = 0;

	~Ui()
	{
		for (auto &[id, h] : held)
			delete h.timer;
		if (test)
			test->deleteLater();
		if (self)
			obs_weak_source_release(self);
	}

	void push(Cmd c)
	{
		auto s = sh.lock();
		if (!s)
			return;
		std::lock_guard<std::mutex> g(s->mu);
		if (c.k == Cmd::Clear)
			s->cmds.erase(std::remove_if(s->cmds.begin(), s->cmds.end(), [](const Cmd &x) { return x.k == Cmd::Add; }),
				      s->cmds.end());
		s->cmds.push_back(std::move(c));
		// (nobody drawing it: keep only the lines it could show, and what came after them)
		int adds = 0;
		for (auto &x : s->cmds)
			adds += x.k == Cmd::Add;
		while ((adds > s->max + 4 || s->cmds.size() > 400) && !s->cmds.empty()) {
			adds -= s->cmds.front().k == Cmd::Add;
			s->cmds.erase(s->cmds.begin());
		}
	}

	void set_status()
	{
		QStringList out;
		auto who = [](const QString &c) { return c.isEmpty() ? QString("your") : c + "'s"; };
		if (cfg.test) {
			out << "Showing made-up chat. Untick \"Made-up chat\" to show yours.";
		} else {
			if (!tw_on.isEmpty())
				out << (tw_up ? "Showing " + who(tw_on) + " Twitch chat." : "Connecting to " + who(tw_on) + " Twitch chat…");
			if (!kk_on.isEmpty())
				out << (kk_up ? "Showing " + who(kk_on) + " Kick chat." : "Connecting to " + who(kk_on) + " Kick chat…");
			if (yt_on()) {
				Account a = account();
				QString n = QString::fromStdString(a.yt_name.empty() ? a.yt_login : a.yt_name);
				static const std::map<std::string, const char *> YT = {
					{"on_air", "Showing %1's YouTube live chat."},
					{"looking", "Waiting for %1 to go live on YouTube."},
					{"idle", "%1's YouTube chat shows here once OBS is streaming."},
					{"quota", "YouTube chat is paused: today's YouTube allowance is used up."},
					{"not_enabled", "Can't show YouTube chat: live streaming isn't on in YouTube Studio."},
					{"error", "Can't reach YouTube chat right now. Trying again…"}};
				auto it = YT.find(a.yt_state);
				QString line = QString::fromUtf8(it != YT.end() ? it->second : "Connecting to YouTube…");
				out << (line.contains("%1") ? line.arg(n) : line);
			}
			if (out.isEmpty())
				out << "No channel yet: type your Twitch or Kick channel, or sign in to Sintools or OBSPETS.";
		}
		std::string st = out.join(' ').toStdString();
		if (auto s = sh.lock()) {
			std::lock_guard<std::mutex> g(s->mu);
			s->status = st;
		}
		// the note on screen when there's nothing to show
		bool none = !cfg.test && tw_on.isEmpty() && kk_on.isEmpty() && !yt_on();
		Cmd c{Cmd::Note};
		if (none) {
			QFont f = kit::font(kit::UI, 16, QFont::DemiBold);
			QString t = "Sintools Chat: no channel yet. Type yours in its properties.";
			QFontMetricsF fm(f);
			c.img = kit::blank((int)std::ceil(fm.horizontalAdvance(t)) + 8, (int)std::ceil(fm.height()) + 8);
			QPainter g(&c.img);
			g.setRenderHint(QPainter::TextAntialiasing);
			g.setFont(f);
			g.setPen(QColor(0, 0, 0, 200));
			g.drawText(QPointF(4, 5 + fm.ascent()), t);
			g.setPen(QColor(0xec, 0xe4, 0xde, 220));
			g.drawText(QPointF(4, 4 + fm.ascent()), t);
		}
		push(std::move(c));
	}

	bool yt_on() const
	{
		return cfg.youtube && !cfg.test && !account().yt_login.empty();
	}

	std::shared_ptr<Link> link_for(const QString &platform, const QString &channel)
	{
		if (channel.isEmpty())
			return nullptr;
		auto l = std::make_shared<Link>();
		std::weak_ptr<Ui> w = weak_from_this();
		int my_gen = gen;
		l->on_msg = [w](const cp::Msg &m, const Room &r) {
			if (auto u = w.lock())
				u->on_msg(m, r);
		};
		l->on_status = [w](const QString &pf, bool up) {
			if (auto u = w.lock()) {
				(pf == "kick" ? u->kk_up : u->tw_up) = up;
				u->set_status();
			}
		};
		l->history = cfg.look.history;
		l->on_history = [w, my_gen](const QVector<cp::Msg> &msgs, const Room &r) {
			auto u = w.lock();
			if (!u || u->gen != my_gen)
				return;
			u->history(msgs, r);
		};
		want(l, platform, channel);
		return l;
	}

	void clear_all()
	{
		waiting.clear();
		for (auto &[id, h] : held)
			delete h.timer;
		held.clear();
		held_order.clear();
		kept.clear();
		push({Cmd::Clear});
	}

	void apply(const Cfg &c)
	{
		bool first = !has_cfg;
		Cfg was = cfg;
		cfg = c;
		has_cfg = true;
		filter.set(c.look);
		QString t = c.twitch_on && !c.test ? channel_of(c.channel, "twitch") : QString();
		QString k = c.kick_on && !c.test ? channel_of(c.kick, "kick") : QString();
		Account a = account();
		mine.set({t, k, QString::fromStdString(a.yt_login), c.test ? test_me() : QString()});
		if (auto s = sh.lock()) {
			std::lock_guard<std::mutex> g(s->mu);
			s->hide = c.look.hide_users;
		}
		bool restart = first || t != tw_on || k != kk_on || c.test != was.test || c.youtube != was.youtube ||
			       c.look.history != was.look.history;
		if (restart) {
			gen++;
			clear_all();
			tw_on = t;
			kk_on = k;
			tw_up = kk_up = false;
			tw = link_for("twitch", t);
			kk = link_for("kick", k);
			if (yt_on() && c.look.history)
				youtube_history();
		} else if (c.look.paint_key() != paint_key) {
			restyle();
		}
		paint_key = c.look.paint_key();
		// a new look's panel (bg "panel")
		Cmd pc{Cmd::Panel};
		if (c.look.custom() && c.look.bg == "panel")
			pc.img = panel_tile(c.look, pc.corner);
		push(std::move(pc));
		for (auto it = held_order.begin(); it != held_order.end();) // (no longer held back here: show them)
			if (!holds(held.count(*it) ? held[*it].parts.platform : QString())) {
				QString id = *it;
				it = held_order.erase(it);
				release(id);
			} else {
				++it;
			}
		if (c.test && !test) {
			test = new QTimer(host());
			test->setInterval(1400);
			std::weak_ptr<Ui> w = weak_from_this();
			QObject::connect(test, &QTimer::timeout, [w] {
				if (auto u = w.lock())
					u->test_tick();
			});
			test->start();
			for (int i = 0; i < std::min(4, c.look.max); i++)
				test_tick();
		} else if (!c.test && test) {
			test->deleteLater();
			test = nullptr;
		}
		set_status();
	}

	// a new look: every line on screen is drawn again, where it is
	void restyle()
	{
		std::deque<Kept> was;
		was.swap(kept);
		waiting.clear();
		push({Cmd::Clear});
		uint64_t now = gfx::now_ms();
		for (auto &k : was) {
			if (cfg.look.fade > 0 && now - k.born > (uint64_t)cfg.look.fade * 1000)
				continue;
			show(k.parts, true, k.born);
		}
	}

	// ---- messages in

	bool holds(const QString &platform) const
	{
		if (!cfg.look.automod_hold || cfg.test)
			return false;
		Account a = account();
		if (platform == "youtube")
			return a.hold_youtube && a.yt_state == "on_air";
		if (platform == "kick")
			return a.hold_kick && !kk_on.isEmpty() && kk_on.toStdString() == a.kick_login;
		return a.hold_twitch && !tw_on.isEmpty() && tw_on.toStdString() == a.twitch_login;
	}

	void on_msg(const cp::Msg &m, const Room &room)
	{
		if (m.cmd == "PRIVMSG") {
			incoming(m, room, false);
		} else if (m.cmd == "CLEARMSG") {
			drop_id(m.tag("target-msg-id"), false);
		} else if (m.cmd == "CLEARCHAT") {
			QString uid = m.tag("target-user-id");
			if (uid.isEmpty()) {
				clear_all();
				return;
			}
			drop_user(uid);
		}
	}

	void incoming(const cp::Msg &m, const Room &room, bool old, bool check = true)
	{
		if (!ready())
			return;
		auto p = chat_parts(m, room, cfg.look, filter, mine);
		if (!p)
			return;
		if (p->id.isEmpty())
			p->id = "n" + QString::number(++n);
		if (check && !old && !cfg.test && !p->role() && holds(p->platform)) {
			hold(std::move(*p));
			return;
		}
		enqueue(std::move(*p), old);
	}

	void history(const QVector<cp::Msg> &msgs, const Room &room)
	{
		qint64 now = QDateTime::currentMSecsSinceEpoch();
		int from = std::max(0, (int)msgs.size() - cfg.look.max);
		for (int i = from; i < msgs.size(); i++) {
			const cp::Msg &m = msgs[i];
			qint64 at = m.tag("tmi-sent-ts").toLongLong();
			if (cfg.look.fade > 0 && at > 0 && now - at > cfg.look.fade * 1000LL)
				continue;
			incoming(m, room, true);
		}
	}

	void enqueue(ChatParts p, bool old)
	{
		waiting.push_back({std::move(p), gfx::now_ms(), old});
		while ((int)waiting.size() > cfg.look.max * 2)
			waiting.pop_front();
		flush();
	}

	void show(const ChatParts &p, bool old, uint64_t born)
	{
		auto line = paint_chat(p, cfg.look, cfg.width);
		if (!line)
			return;
		Meta mt = meta_of(p, p.struck, p.redacted, old, born ? born : gfx::now_ms());
		kept.push_back({p, mt.born});
		while ((int)kept.size() > cfg.look.max + 8)
			kept.pop_front();
		push({Cmd::Add, line, mt});
	}

	// in order: one still loading holds up the ones after it (chat never shows out of order)
	void flush()
	{
		uint64_t now = gfx::now_ms();
		while (!waiting.empty()) {
			Wait &w = waiting.front();
			if (!chat_ready(w.parts, cfg.look) && now - w.since < WAIT_MS)
				break;
			show(w.parts, w.old, 0);
			waiting.pop_front();
		}
		if (!waiting.empty() && !flush_due) {
			flush_due = true;
			std::weak_ptr<Ui> w = weak_from_this();
			int left = (int)std::max<int64_t>(20, (int64_t)WAIT_MS - (int64_t)(now - waiting.front().since) + 20);
			QTimer::singleShot(left, host(), [w] {
				if (auto u = w.lock()) {
					u->flush_due = false;
					u->flush();
				}
			});
		}
	}

	template<class F> void drop_waiting(F which)
	{
		waiting.erase(std::remove_if(waiting.begin(), waiting.end(), [&](const Wait &w) { return which(w.parts); }),
			      waiting.end());
		for (auto it = held_order.begin(); it != held_order.end();) {
			auto h = held.find(*it);
			if (h != held.end() && which(h->second.parts)) {
				delete h->second.timer;
				held.erase(h);
				it = held_order.erase(it);
			} else {
				++it;
			}
		}
	}

	void drop_id(const QString &id, bool force)
	{
		if (id.isEmpty())
			return;
		drop_waiting([&](const ChatParts &p) { return p.id == id; });
		if (force)
			kept.erase(std::remove_if(kept.begin(), kept.end(), [&](const Kept &k) { return k.parts.id == id; }), kept.end());
		Cmd c{Cmd::DropId};
		c.key = id;
		c.flag = force;
		push(std::move(c));
	}

	void drop_user(const QString &uid)
	{
		drop_waiting([&](const ChatParts &p) { return p.user == uid; });
		Cmd c{Cmd::DropUser};
		c.key = uid;
		push(std::move(c));
	}

	// ---- waiting for Auto mod (OBSPETS)

	void verdict(const QString &id, bool ok)
	{
		if (!verdicts.contains(id))
			verdict_order.push_back(id);
		verdicts.insert(id, ok);
		while (verdict_order.size() > 500) {
			verdicts.remove(verdict_order.front());
			verdict_order.pop_front();
		}
	}

	void hold(ChatParts p)
	{
		QString id = p.id;
		auto v = verdicts.constFind(id);
		if ((v != verdicts.constEnd() && !*v) || held.count(id))
			return; // deleted already, or a second copy
		if (v != verdicts.constEnd() && *v) {
			enqueue(std::move(p), false);
			return;
		}
		auto *t = new QTimer();
		t->setSingleShot(true);
		std::weak_ptr<Ui> w = weak_from_this();
		QObject::connect(t, &QTimer::timeout, [w, id] {
			if (auto u = w.lock())
				u->release(id);
		});
		t->start(std::clamp(account().hold_max, 5, 330) * 1000);
		held[id] = {std::move(p), t};
		held_order.push_back(id);
	}

	void release(const QString &id)
	{
		auto h = held.find(id);
		if (h == held.end())
			return;
		ChatParts p = std::move(h->second.parts);
		h->second.timer->deleteLater();
		held.erase(h);
		held_order.erase(std::remove(held_order.begin(), held_order.end(), id), held_order.end());
		enqueue(std::move(p), false); // (slides in now, and fades from now)
	}

	void checked(const QStringList &ids)
	{
		for (const QString &id : ids)
			verdict(id, true);
		auto order = held_order;
		for (const QString &id : order)
			if (verdicts.value(id, false))
				release(id);
	}

	// Auto mod deleted it on its platform: crossed out at once, and kept for a pet. keep false: no
	// pet comes for it, so it goes now.
	void strike(const QString &id, bool hide, bool keep)
	{
		if (id.isEmpty())
			return;
		verdict(id, false);
		auto h = held.find(id);
		if (h != held.end()) { // held back for Auto mod: never readable on stream, even while a pet rips it out
			ChatParts p = std::move(h->second.parts);
			delete h->second.timer;
			held.erase(h);
			held_order.erase(std::remove(held_order.begin(), held_order.end(), id), held_order.end());
			if (!keep)
				return;
			p.struck = p.redacted = true;
			show(p, false, 0);
			return;
		}
		if (!keep) {
			drop_id(id, true);
			return;
		}
		for (auto &k : kept)
			if (k.parts.id == id) {
				k.parts.struck = true;
				k.parts.redacted = k.parts.redacted || hide;
				auto line = paint_chat(k.parts, cfg.look, cfg.width);
				Cmd c{Cmd::Replace, line};
				c.meta = meta_of(k.parts, true, k.parts.redacted, true, k.born);
				c.key = id;
				push(std::move(c));
				return;
			}
		// (still waiting for its pictures: it shows crossed out)
		for (auto &w : waiting)
			if (w.parts.id == id) {
				w.parts.struck = true;
				w.parts.redacted = w.parts.redacted || hide;
			}
	}

	// ---- YouTube (Sintools or OBSPETS reads it and broadcasts it)

	void youtube(const QJsonArray &lines, bool old)
	{
		if (!yt_on())
			return;
		static const Room none;
		qint64 now = QDateTime::currentMSecsSinceEpoch();
		for (auto v : lines) {
			QJsonObject l = v.toObject();
			cp::Msg m = cp::yt_msg(l);
			if (m.text.isEmpty() && m.tag("yt-tag").isEmpty())
				continue;
			if (old && cfg.look.fade > 0 && now - m.tag("tmi-sent-ts").toLongLong() > cfg.look.fade * 1000LL)
				continue;
			QString kind = l.value("kind").toString();
			// (Auto mod checks what people wrote: chat, and a Super Chat's or milestone's comment)
			bool check = (kind == "chat" || kind == "superchat" || kind == "milestone") && !m.text.trimmed().isEmpty();
			incoming(m, none, old, check);
		}
	}

	void youtube_history()
	{
		std::weak_ptr<Ui> w = weak_from_this();
		int my_gen = gen;
		cp::run_bg(cp::Pool::Api, [w, my_gen] {
			std::string a = ask_first("youtube_recent");
			cp::post_ui([w, my_gen, a] {
				auto u = w.lock();
				if (!u || u->gen != my_gen)
					return;
				QJsonArray lines = jobj(a).value("lines").toArray();
				QJsonArray last;
				for (int i = std::max(0, (int)lines.size() - u->cfg.look.max); i < lines.size(); i++)
					last.append(lines[i]);
				u->youtube(last, true);
			});
		});
	}

	// ---- pets

	void yank(long long req, const QString &id, const QString &user, bool strike_it)
	{
		auto s = sh.lock();
		if (!s)
			return;
		flush();
		Pub hit{};
		bool found = false;
		{
			std::lock_guard<std::mutex> g(s->mu);
			// a line that came in this frame (the pet's own test line) isn't published yet: look
			// in the queue too
			auto pick = [&](const Pub &p) {
				if (p.yanked)
					return false;
				if (!id.isEmpty())
					return p.id == id;
				QString u = user.toLower();
				return !u.isEmpty() && (p.login == u || p.name.toLower() == u);
			};
			const auto &list = s->pub;
			if (cfg.look.order == "down" || !id.isEmpty()) {
				for (auto &p : list)
					if (pick(p)) {
						hit = p;
						found = true;
						break;
					}
			} else {
				for (auto it = list.rbegin(); it != list.rend(); ++it)
					if (pick(*it)) {
						hit = *it;
						found = true;
						break;
					}
			}
			if (!found)
				for (auto &c : s->cmds)
					if (c.k == Cmd::Add && ((!id.isEmpty() && c.meta.id == id) ||
								(id.isEmpty() && !user.isEmpty() && c.meta.login == user.toLower()))) {
						hit = Pub{c.meta.id, c.meta.uid, c.meta.login, c.meta.name,
							  (float)(s->right ? s->W - s->side - c.line->bw : s->side),
							  (float)(s->down ? s->edge : s->H - s->edge - c.line->bh),
							  (float)c.line->bw, (float)c.line->bh, c.meta.struck, false};
						found = true;
					}
			YankReply r;
			r.ready = true;
			r.found = found;
			if (found) {
				for (auto &p : s->pub)
					if (p.id == hit.id)
						p.yanked = true;
				r.fx = std::clamp((hit.x + hit.w / 2) / std::max(1, s->W), 0.f, 1.f);
				r.fy = std::clamp((hit.y + hit.h / 2) / std::max(1, s->H), 0.f, 1.f);
				r.page_w = s->W;
				Cmd c{Cmd::Yank};
				c.key = hit.id;
				c.req = req;
				s->cmds.push_back(std::move(c));
			}
			if (!found) {
				s->yanks[req] = r;
				while (s->yanks.size() > 8)
					s->yanks.erase(s->yanks.begin());
				return;
			}
			s->yanks[req] = r; // (where it is: the picture follows in a moment)
			s->yanks[req].ready = false;
		}
		// its picture, in the chat's look (what flies out looks like what was in the chat)
		ChatParts p;
		bool have = false;
		for (auto &k : kept)
			if (k.parts.id == hit.id) {
				p = k.parts;
				have = true;
			}
		std::string text, img;
		if (have) {
			p.struck = p.struck || strike_it;
			text = p.redacted ? std::string(16, ' ') : p.plain(48).toStdString();
			PaintOpts o;
			o.one_line = true;
			o.max_chars = 48;
			o.no_reply = true;
			o.no_head_extras = true;
			if (auto line = paint_chat(p, cfg.look, cfg.width, o)) {
				QByteArray png;
				QBuffer buf(&png);
				buf.open(QIODevice::WriteOnly);
				line->img.copy(line->ox - 6, line->oy - 6, line->bw + 12, line->bh + 12).save(&buf, "PNG");
				img = png.toBase64().toStdString();
			}
		}
		std::lock_guard<std::mutex> g(s->mu);
		auto it = s->yanks.find(req);
		if (it != s->yanks.end()) {
			it->second.text = text;
			it->second.img = img;
			it->second.ready = true;
		}
	}

	void test_line(const QString &id, const QString &user, const QString &text, const QString &color)
	{
		cp::Msg m;
		m.platform = "test";
		m.cmd = "PRIVMSG";
		m.nick = user.toLower();
		m.text = text;
		m.set("display-name", user);
		m.set("color", color);
		m.set("id", id);
		static const Room none;
		incoming(m, none, false, false);
	}

	// who the made-up chat talks to: the channel typed or signed in, else "you"
	QString test_me() const
	{
		QString me = channel_of(cfg.channel, "twitch");
		return me.isEmpty() ? QString("you") : me;
	}

	// stream activity (engine_activity): a line of its own, if this chat shows that kind
	void activity(const QJsonObject &a)
	{
		if (!ready() || !cfg.look.shows_activity(a.value("kind").toString().toStdString()))
			return;
		QString pf = a.value("platform").toString();
		if ((pf == "twitch" && !cfg.twitch_on) || (pf == "kick" && !cfg.kick_on) || (pf == "youtube" && !cfg.youtube))
			return;
		cp::Msg m = activity_msg(a);
		m.set("id", "a" + QString::number(++n));
		static const Room none;
		incoming(m, none, false, false);
	}

	void test_tick()
	{
		if (!ready())
			return;
		QJsonObject act;
		if (test_i % 5 == 4 && sample_activity(cfg.look, test_i / 5, act)) {
			test_i++;
			cp::Msg m = activity_msg(act);
			m.set("id", "ta" + QString::number(test_i) + "-" + QString::number(gen));
			static const Room none;
			incoming(m, none, false, false);
			return;
		}
		cp::Msg m = sample_msg(test_i++, test_me());
		m.set("id", "t" + QString::number(test_i) + "-" + QString::number(gen));
		incoming(m, sample_room(), false, false);
	}
};

std::vector<std::weak_ptr<Ui>> g_uis; // (UI thread) for sign-in changes, broadcasts, emotes that loaded

void each_ui(const std::function<void(Ui &)> &fn)
{
	g_uis.erase(std::remove_if(g_uis.begin(), g_uis.end(), [](auto &w) { return w.expired(); }), g_uis.end());
	auto copy = g_uis;
	for (auto &w : copy)
		if (auto u = w.lock())
			fn(*u);
}

// ------------------------------------------------------------------ the graphics side

// An animated emote's frames as textures, each made the first time it shows: making all of a
// 200-frame emote's at once took ~7 ms of one frame, and a line in a busy chat is gone before
// most of them ever show.
struct AnimTex {
	std::shared_ptr<const Anim> anim;
	std::vector<gs_texture_t *> tex;   // by frame (nullptr: not made yet, or it won't be)
	std::vector<bool> tried;
	explicit AnimTex(std::shared_ptr<const Anim> a)
		: anim(std::move(a)), tex(anim->frames.size(), nullptr), tried(anim->frames.size(), false)
	{
	}
	~AnimTex()
	{
		for (auto *t : tex)
			if (t)
				gs_texture_destroy(t);
	}
	gs_texture_t *at(uint64_t now)
	{
		if (tex.empty())
			return nullptr;
		size_t i = 0;
		if (anim->loop_ms > 0 && tex.size() >= 2) {
			int t = (int)(now % (uint64_t)anim->loop_ms);
			i = std::min<size_t>(std::upper_bound(anim->ends_ms.begin(), anim->ends_ms.end(), t) - anim->ends_ms.begin(),
					     tex.size() - 1);
		}
		if (!tried[i]) {
			tried[i] = true;
			tex[i] = gfx::upload(anim->frames[(int)i]);
		}
		return tex[i];
	}
};

struct GLine {
	gs_texture_t *tex = nullptr;
	int iw = 0, ih = 0, ox = 0, oy = 0, bw = 0, bh = 0;
	struct P {
		int x, y, w, h;
		std::shared_ptr<AnimTex> anim;
	};
	std::vector<P> pieces;
	Meta meta;
	uint64_t shown = 0; // when it came on screen (its animation in)
	float y_from = 0, y_to = 0;
	uint64_t y_t0 = 0;
	bool placed = false, dying = false;
	uint64_t die_t0 = 0;
	uint64_t struck_at = 0;
	long long yank_req = 0;
	uint64_t yank_at = 0;
	GLine() = default;
	GLine(const GLine &) = delete;
	GLine &operator=(const GLine &) = delete;
	GLine(GLine &&o) noexcept { *this = std::move(o); }
	GLine &operator=(GLine &&o) noexcept
	{
		std::swap(tex, o.tex);
		iw = o.iw;
		ih = o.ih;
		ox = o.ox;
		oy = o.oy;
		bw = o.bw;
		bh = o.bh;
		pieces = std::move(o.pieces);
		meta = std::move(o.meta);
		shown = o.shown;
		y_from = o.y_from;
		y_to = o.y_to;
		y_t0 = o.y_t0;
		placed = o.placed;
		dying = o.dying;
		die_t0 = o.die_t0;
		struck_at = o.struck_at;
		yank_req = o.yank_req;
		yank_at = o.yank_at;
		return *this;
	}
	~GLine() { gfx::free_tex(tex); }

	float y(uint64_t now) const
	{
		float t = gfx::clamp01((now - y_t0) / 260.f);
		return gfx::lerp(y_from, y_to, gfx::bezier(.2f, .8f, .2f, 1.f, t));
	}
};

// The panel (bg "panel"): across the chat, from the edge the messages start at to past the last one.
// lo, hi: the messages' top and bottom.
std::array<float, 4> panel_rect(bool down, int W, int H, int side, int pad, int edge, float lo, float hi)
{
	float x = (float)std::max(0, side - pad), w = std::max(0.f, W - 2 * x);
	float y0 = down ? (float)edge : lo - pad, y1 = down ? hi + pad : (float)(H - edge);
	// inside the source, as the messages are (they're cut at its edges: a panel that followed one
	// half past the top stood out above the chat)
	y0 = std::max(0.f, y0);
	y1 = std::min((float)H, y1);
	return {x, y0, w, std::max(0.f, y1 - y0)};
}

const uint64_t IN_MS = 320, OUT_MS = 600, STRUCK_MS = 20000, YANK_MS = 25000;

struct ChatSrc {
	obs_source_t *self;
	bool legacy;
	std::shared_ptr<Shared> sh = std::make_shared<Shared>();
	std::shared_ptr<Ui> ui = std::make_shared<Ui>();
	uint64_t last_update_ns = 0;
	// graphics thread
	std::deque<GLine> lines;
	std::unordered_map<const Anim *, std::weak_ptr<AnimTex>> anims;
	gs_texture_t *panel = nullptr, *note = nullptr;
	int panel_corner = 0;
	float panel_op = 0;
	uint64_t panel_t = 0;     // the last frame (its fade)
	std::array<float, 4> panel_r{}; // x, y, w, h: where the messages were last
	// what publish last told pets: each line (its id, where it ends up, struck, yanked) and the size
	struct PubKey {
		QString id;
		int y;
		bool struck, yank;
		bool operator==(const PubKey &o) const { return y == o.y && struck == o.struck && yank == o.yank && id == o.id; }
	};
	std::vector<PubKey> pub_key, pub_key_now; // (two, swapped: no allocating at every frame)
	int pub_w = -1, pub_h = -1;

	ChatSrc(obs_data_t *s, obs_source_t *src, bool legacy_) : self(src), legacy(legacy_)
	{
		ui->sh = sh;
		ui->self = obs_source_get_weak_source(src);
		std::weak_ptr<Ui> w = ui;
		on_ui([w] {
			if (w.lock())
				g_uis.push_back(w);
		});
		proc_handler_add(obs_source_get_proc_handler(src), "void sintools_chat(in string call, in string args, out string result)",
				 &ChatSrc::proc, this);
		if (legacy)
			migrate_legacy(s);
		update(s);
	}

	~ChatSrc()
	{
		obs_enter_graphics();
		lines.clear();
		anims.clear();
		gfx::free_tex(panel);
		gfx::free_tex(note);
		obs_leave_graphics();
	}

	void update(obs_data_t *s)
	{
		Cfg c = read_cfg(s);
		{
			std::lock_guard<std::mutex> g(sh->mu);
			sh->W = c.width;
			sh->H = c.height;
			sh->max = c.look.max;
			sh->fade = c.look.fade;
			sh->panel = c.look.custom() && c.look.bg == "panel";
			sh->pad = sh->panel ? c.look.padding : 0;
			sh->gap = chat_gap(c.look);
			sh->edge = chat_edge(c.look);
			sh->side = chat_side(c.look) + sh->pad;
			sh->right = c.look.align == "right";
			sh->down = c.look.order == "down";
			sh->anim = c.look.anim;
		}
		sh->w = (uint32_t)c.width;
		sh->h = (uint32_t)c.height;
		std::weak_ptr<Ui> w = ui;
		on_ui([w, c] {
			if (auto u = w.lock())
				u->apply(c);
		});
	}

	// a following chat: the shared look changed, or the sign-ins did
	void reapply()
	{
		st::Data s(obs_source_get_settings(self));
		update(s.get());
	}

	std::shared_ptr<AnimTex> anim_tex(const std::shared_ptr<const Anim> &a)
	{
		if (auto t = anims[a.get()].lock())
			return t;
		auto t = std::make_shared<AnimTex>(a);   // (its frames are made as they show: AnimTex::at)
		anims[a.get()] = t;
		return t;
	}

	void make(GLine &l, const ChatLine &c)
	{
		l.tex = gfx::upload(c.img);
		l.iw = c.img.width();
		l.ih = c.img.height();
		l.ox = c.ox;
		l.oy = c.oy;
		l.bw = c.bw;
		l.bh = c.bh;
		l.pieces.clear();
		for (auto &p : c.pieces)
			l.pieces.push_back({p.x, p.y, p.w, p.h, anim_tex(p.anim)});
	}

	void let_go(GLine &l) // the pet isn't taking it after all (a struck one goes: it's deleted)
	{
		l.yank_req = 0;
		if (l.meta.struck)
			l.meta.uid = "\x01gone";
	}

	void render()
	{
		std::vector<Cmd> cmds;
		int W, H, max, fade, gap, edge, side, pad;
		bool right, down, has_panel;
		std::string anim;
		{
			std::lock_guard<std::mutex> g(sh->mu);
			cmds.swap(sh->cmds);
			W = sh->W;
			H = sh->H;
			max = sh->max;
			fade = sh->fade;
			gap = sh->gap;
			edge = sh->edge;
			side = sh->side;
			pad = sh->pad;
			right = sh->right;
			down = sh->down;
			has_panel = sh->panel;
			anim = sh->anim;
		}
		uint64_t now = gfx::now_ms();
		long long added = 0;
		for (Cmd &c : cmds) {
			switch (c.k) {
			case Cmd::Add: {
				GLine l;
				make(l, *c.line);
				if (!l.tex)
					break;
				l.meta = c.meta;
				l.shown = c.meta.old ? 0 : now;
				if (c.meta.struck)
					l.struck_at = now;
				lines.push_back(std::move(l));
				added++;
				break;
			}
			case Cmd::Replace:
				for (GLine &l : lines)
					if (l.meta.id == c.key) {
						gfx::free_tex(l.tex);
						make(l, *c.line);
						bool was = l.meta.struck;
						l.meta.struck = c.meta.struck;
						l.meta.redacted = c.meta.redacted;
						if (c.meta.struck && !was)
							l.struck_at = now;
					}
				break;
			case Cmd::DropId:
				lines.erase(std::remove_if(lines.begin(), lines.end(),
							   [&](const GLine &l) {
								   // (a line Auto mod struck stays for the pet, though its platform says it's deleted)
								   return l.meta.id == c.key && (c.flag || !l.meta.struck);
							   }),
					    lines.end());
				break;
			case Cmd::DropUser:
				lines.erase(std::remove_if(lines.begin(), lines.end(),
							   [&](const GLine &l) { return l.meta.uid == c.key && !l.meta.struck; }),
					    lines.end());
				break;
			case Cmd::Clear:
				lines.clear();
				break;
			case Cmd::Yank:
				for (GLine &l : lines)
					if (l.meta.id == c.key) {
						l.yank_req = c.req;
						l.yank_at = now;
					}
				break;
			case Cmd::YankDone:
				for (auto it = lines.begin(); it != lines.end(); ++it)
					if (it->yank_req == c.req) {
						if (c.flag)
							lines.erase(it); // the pet has it
						else
							let_go(*it);
						break;
					}
				break;
			case Cmd::Panel:
				gfx::free_tex(panel);
				panel = c.img.isNull() ? nullptr : gfx::upload(c.img);
				panel_corner = c.corner;
				break;
			case Cmd::Note:
				gfx::free_tex(note);
				note = c.img.isNull() ? nullptr : gfx::upload(c.img);
				break;
			}
		}
		cmds.clear(); // (the pictures' memory goes now, not at the next swap)

		// gone: faded out, struck too long, past the most kept, off screen
		for (GLine &l : lines) {
			if (fade > 0 && !l.dying && !l.yank_req && now - l.meta.born >= (uint64_t)fade * 1000) {
				l.dying = true;
				l.die_t0 = std::max(now, l.meta.born + (uint64_t)fade * 1000);
			}
			if (l.yank_req && now - l.yank_at > YANK_MS) // (the pet never came for it)
				let_go(l);
		}
		lines.erase(std::remove_if(lines.begin(), lines.end(),
					   [&](const GLine &l) {
						   return (l.dying && now - l.die_t0 >= OUT_MS) || l.meta.uid == "\x01gone" ||
							  (l.meta.struck && !l.yank_req && now - l.struck_at > STRUCK_MS);
					   }),
			    lines.end());
		while ((int)lines.size() > max)
			lines.pop_front();

		// where each goes (newest last in `lines`)
		const bool slide = anim == "slide";
		float y = down ? (float)(edge + pad) : (float)(H - edge - pad);
		for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
			float target = down ? y : y - it->bh;
			if (!it->placed) {
				it->placed = true;
				it->y_from = it->y_to = target;
				it->y_t0 = now;
			} else if (it->y_to != target) {
				it->y_from = slide ? it->y(now) : target;
				it->y_to = target;
				it->y_t0 = now;
			}
			y = down ? y + it->bh + gap : y - it->bh - gap;
		}
		// past the far edge and not moving: gone
		lines.erase(std::remove_if(lines.begin(), lines.end(),
					   [&](const GLine &l) {
						   return !l.yank_req && (down ? l.y_to > H + 40 : l.y_to + l.bh < -40) && now - l.y_t0 > 300;
					   }),
			    lines.end());

		publish(W, H, down, right, side, edge, pad, added);

		// the panel behind them all: fades in with the first message, out after the last
		float target_op = has_panel && panel && !lines.empty() ? 1.f : 0.f;
		float step = panel_t ? (now - panel_t) / 400.f : 1.f;
		panel_t = now;
		panel_op = target_op > panel_op ? std::min(target_op, panel_op + step) : std::max(target_op, panel_op - step);
		if (!lines.empty()) {
			float lo = 1e9f, hi = -1e9f;
			for (GLine &l : lines) {
				float ly = l.y(now);
				lo = std::min(lo, ly);
				hi = std::max(hi, ly + l.bh);
			}
			panel_r = panel_rect(down, W, H, side, pad, edge, lo, hi);
		}

		if (lines.empty() && panel_op <= 0 && !note) {
			if (anims.size() > 64)
				anims.clear();
			return;
		}
		if (!gfx::begin())
			return;
		if (panel && panel_op > 0.002f)
			draw_panel(panel_r[0], panel_r[1], panel_r[2], panel_r[3], panel_op);
		for (GLine &l : lines)
			draw_line(l, now, W, H, right, side, down, anim);
		if (note)
			gfx::draw(note, 14, (float)H - 14 - gs_texture_get_height(note), 1.f);
		gfx::end();
	}

	void draw_panel(float x, float y, float w, float h, float op)
	{
		float c = (float)panel_corner, tw = (float)gs_texture_get_width(panel);
		if (w < 2 * c + 2 || h < 2 * c + 2)
			return;
		float mid = tw - 2 * c; // (the tile's middle: 2 px)
		float xs[3] = {x, x + c, x + w - c}, ws[3] = {c, w - 2 * c, c};
		float ys[3] = {y, y + c, y + h - c}, hs[3] = {c, h - 2 * c, c};
		float sx[3] = {0, c, c + mid}, sw[3] = {c, mid, c};
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				gfx::draw_sub(panel, sx[j], sx[i], sw[j], sw[i], xs[j], ys[i], ws[j], hs[i], op);
	}

	void draw_line(GLine &l, uint64_t now, int W, int H, bool right, int side, bool down, const std::string &anim)
	{
		float op = 1, dy = 0, scale = 1;
		if (l.shown) {
			float in = gfx::clamp01((now - l.shown) / (float)IN_MS);
			if (in < 1) {
				float e = gfx::bezier(.2f, .8f, .2f, 1.f, in);
				if (anim == "slide") { // rises (or drops) in and fades in
					op = e;
					dy = (down ? -10.f : 10.f) * (1 - e);
				} else if (anim == "fade") {
					op = e;
				} else if (anim == "pop") {
					op = gfx::clamp01(in / .7f);
					scale = in < .7f ? gfx::lerp(.85f, 1.03f, gfx::ease(in / .7f)) : gfx::lerp(1.03f, 1.f, gfx::ease((in - .7f) / .3f));
				}
			}
		}
		if (l.dying)
			op *= 1 - gfx::ease(gfx::clamp01((now - l.die_t0) / (float)OUT_MS));
		if (l.meta.struck)
			op *= gfx::lerp(1.f, .55f, gfx::clamp01((now - l.struck_at) / 250.f));
		if (op <= 0.002f)
			return;
		float bx = right ? (float)(W - side - l.bw) : (float)side;
		float tx = std::round(bx - l.ox), ty = std::round(l.y(now) + dy - l.oy);
		if (scale != 1) {
			gfx::draw_xf(l.tex, tx, ty, scale, scale, 0, op);
			float cx = tx + l.iw / 2.f, cy = ty + l.ih / 2.f;
			for (auto &p : l.pieces) {
				float px = cx + (tx + p.x + p.w / 2.f - cx) * scale - p.w / 2.f;
				float py = cy + (ty + p.y + p.h / 2.f - cy) * scale - p.h / 2.f;
				gfx::draw_xf(p.anim->at(now), px, py, scale, scale, 0, op);
			}
			return;
		}
		// only the rows inside the source
		int r0 = std::max(0, (int)-ty), r1 = std::min(l.ih, (int)(H - ty));
		if (r1 <= r0)
			return;
		if (r0 == 0 && r1 == l.ih)
			gfx::draw(l.tex, tx, ty, op);
		else
			gfx::draw_rows(l.tex, tx, ty, r0, r1 - r0, op);
		for (auto &p : l.pieces) {
			float py = ty + p.y;
			if (py < 0 || py + p.h > H)
				continue;
			gfx::draw(p.anim->at(now), tx + p.x, py, op);
		}
	}

	// where the lines are, for pets (only when it changed)
	void publish(int W, int H, bool down, bool right, int side, int edge, int pad, long long added)
	{
		pub_key_now.clear();
		for (GLine &l : lines)
			pub_key_now.push_back({l.meta.id, (int)l.y_to, l.meta.struck, l.yank_req != 0});
		if (pub_key_now == pub_key && W == pub_w && H == pub_h && !added)
			return;
		pub_key.swap(pub_key_now);
		pub_w = W;
		pub_h = H;
		std::vector<Pub> pub;
		pub.reserve(lines.size());
		for (GLine &l : lines) {
			float x = right ? (float)(W - side - l.bw) : (float)side;
			pub.push_back({l.meta.id, l.meta.uid, l.meta.login, l.meta.name, x, l.y_to, (float)l.bw, (float)l.bh,
				       l.meta.struck, l.yank_req != 0, l.meta.platform, l.meta.room, l.meta.text});
		}
		// the top of the messages, in px up from the bottom (a pet sits on it). A full chat's top
		// lines run up past its box (they scroll out there): those don't count, and it's never more
		// than the box, or the pet would stand in the air above it.
		long long t = 0;
		float lo = 1e9f;
		for (GLine &l : lines)
			if (l.y_to + l.bh > 0)
				lo = std::min(lo, l.y_to);
		if (lo < 1e9f)
			t = down ? H - edge : std::min<long long>(H, (long long)std::lround(H - (std::max(lo, 0.0f) - pad)));
		std::lock_guard<std::mutex> g(sh->mu);
		sh->pub = std::move(pub);
		sh->top = t;
		sh->seq += added;
		sh->reported = true;
	}

	// ---- pets (any thread)

	static void proc(void *data, calldata_t *cd)
	{
		auto *self = static_cast<ChatSrc *>(data);
		const char *call = calldata_string(cd, "call");
		const char *args = calldata_string(cd, "args");
		std::string r = self->pet_call(call ? call : "", args ? args : "{}");
		calldata_set_string(cd, "result", r.c_str());
	}

	std::string pet_call(const std::string &call, const std::string &args)
	{
		QJsonObject a = jobj(args);
		if (call == "info")
			return jdump({{"plugin", QString::fromStdString(plugin_name())}, {"version", 1}});
		if (call == "layout") {
			std::lock_guard<std::mutex> g(sh->mu);
			return jdump({{"ok", sh->reported},
				      {"top", (double)sh->top},
				      {"h", sh->H},
				      {"seq", (double)sh->seq},
				      {"hide", QString::fromStdString(sh->hide)}});
		}
		if (call == "status") {
			std::lock_guard<std::mutex> g(sh->mu);
			return jdump({{"text", QString::fromStdString(sh->status)}});
		}
		if (call == "hit") { // the line at {x, y} (source px, from the top left), for a click on it
			double x = a.value("x").toDouble(-1), y = a.value("y").toDouble(-1);
			std::lock_guard<std::mutex> g(sh->mu);
			for (auto it = sh->pub.rbegin(); it != sh->pub.rend(); ++it) {
				const Pub &p = *it;
				if (p.yanked || x < p.x || x >= p.x + p.w || y < p.y || y >= p.y + p.h)
					continue;
				return jdump({{"found", true},
					      {"id", p.id},
					      {"user", p.uid},
					      {"login", p.login},
					      {"name", p.name},
					      {"platform", p.platform},
					      {"room", p.room},
					      {"text", p.text},
					      {"struck", p.struck},
					      {"x", p.x},
					      {"y", p.y},
					      {"w", p.w},
					      {"h", p.h}});
			}
			return jdump({{"found", false}});
		}
		if (call == "yank") {
			long long req = (long long)a.value("req").toDouble();
			QString id = a.value("id").toString(), user = a.value("user").toString();
			bool strike = a.value("strike").toBool();
			{
				std::lock_guard<std::mutex> g(sh->mu);
				sh->yanks[req] = YankReply{}; // (not ready yet)
			}
			std::weak_ptr<Ui> w = ui;
			on_ui([w, req, id, user, strike] {
				if (auto u = w.lock())
					u->yank(req, id, user, strike);
			});
			return "{}";
		}
		if (call == "yank_reply") {
			long long req = (long long)a.value("req").toDouble();
			std::lock_guard<std::mutex> g(sh->mu);
			auto it = sh->yanks.find(req);
			if (it == sh->yanks.end() || !it->second.ready)
				return jdump({{"ready", false}});
			const YankReply &y = it->second;
			return jdump({{"ready", true},
				      {"found", y.found},
				      {"fx", y.fx},
				      {"fy", y.fy},
				      {"page_w", y.page_w},
				      {"text", QString::fromStdString(y.text)},
				      {"img", QString::fromStdString(y.img)}});
		}
		if (call == "yank_done") {
			long long req = (long long)a.value("req").toDouble();
			std::lock_guard<std::mutex> g(sh->mu);
			sh->yanks.erase(req);
			Cmd c{Cmd::YankDone};
			c.req = req;
			c.flag = a.value("took").toBool();
			sh->cmds.push_back(std::move(c));
			return "{}";
		}
		if (call == "strike") {
			QString id = a.value("id").toString();
			bool hide = a.value("hide").toBool();
			std::weak_ptr<Ui> w = ui;
			on_ui([w, id, hide] {
				if (auto u = w.lock())
					u->strike(id, hide, true);
			});
			return "{}";
		}
		if (call == "test_line") {
			QString id = "test-" + QString::number(++sh->test_n);
			QString user = a.value("user").toString(), text = a.value("text").toString(), color = a.value("color").toString();
			std::weak_ptr<Ui> w = ui;
			on_ui([w, id, user, text, color] {
				if (auto u = w.lock())
					u->test_line(id, user, text, color);
			});
			return jdump({{"id", id}});
		}
		return "{}";
	}

	// ---- properties

	obs_properties_t *properties()
	{
		obs_properties_t *p = obs_properties_create();
		std::string status;
		{
			std::lock_guard<std::mutex> g(sh->mu);
			status = sh->status;
		}
		std::string intro = "Twitch, Kick and YouTube chat, drawn by " +
				    std::string(plugin_name() == "obspet" ? "OBSPETS" : "Sintools") +
				    " (no browser). An empty channel shows the one you're signed in to.";
		if (!status.empty())
			intro += "\n" + status;
		obs_properties_add_text(p, "note", intro.c_str(), OBS_TEXT_INFO);
		obs_properties_add_bool(p, "twitch_on", "Twitch chat");
		obs_properties_add_text(p, "channel", "Twitch channel", OBS_TEXT_DEFAULT);
		obs_properties_add_bool(p, "kick_on", "Kick chat");
		obs_properties_add_text(p, "kick", "Kick channel", OBS_TEXT_DEFAULT);
		obs_property_t *yt = obs_properties_add_bool(p, "youtube", "YouTube chat (signed in with Sintools or OBSPETS)");
		obs_property_set_long_description(yt, "Your own YouTube live chat, which Sintools or OBSPETS reads while you're live.");
		obs_properties_add_int(p, "width", "Width", 100, 8192, 10);
		obs_properties_add_int(p, "height", "Height", 50, 8192, 10);
		obs_property_t *sc = obs_properties_add_int_slider(p, "chat_scale", "Scale (%)", 25, 400, 5);
		obs_property_set_long_description(sc, "The whole chat bigger or smaller (text, emotes, badges, boxes), in the same width and height. 100% is as the look draws it.");
		obs_properties_add_bool(p, "test", "Made-up chat (for placing it and trying looks)");

		obs_property_t *fo = obs_properties_add_bool(p, "follow", "Use the shared look");
		std::string other = other_loaded() ? std::string(" It's shared with ") + other_title() + "." : std::string();
		obs_property_set_long_description(
			fo, ("One look for every Sintools Chat, changed in " + g_cfg.look_settings_name + "." + other +
			     " Untick to give this chat a look of its own.")
				    .c_str());
		obs_properties_add_button(p, "open_settings", "Change the shared look", [](obs_properties_t *, obs_property_t *, void *) {
			if (g_cfg.open_look_settings)
				g_cfg.open_look_settings();
			return false;
		});

		obs_properties_t *look = obs_properties_create();
		obs_property_t *th = obs_properties_add_list(look, "theme", "Look", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(th, "Paper (ink text on paper chips)", "paper");
		obs_property_list_add_string(th, "Ink (bone text on dark chips)", "ink");
		obs_property_list_add_string(th, "Custom (your font, colors and box)", "custom");
		obs_properties_add_int_slider(look, "size", "Text size (px)", 8, 120, 1);
		obs_property_t *fl = obs_properties_add_list(look, "font", "Font", OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_FORMAT_STRING);
		for (const QString &f : QFontDatabase::families())
			if (!QFontDatabase::isPrivateFamily(f))
				obs_property_list_add_string(fl, f.toUtf8().constData(), f.toUtf8().constData());
		obs_properties_add_bool(look, "bold", "Bold");
		obs_properties_add_bool(look, "italic", "Italic");
		obs_properties_add_color(look, "text_color", "Text color");
		obs_properties_add_int_slider(look, "outline", "Outline (px)", 0, 12, 1);
		obs_properties_add_color(look, "outline_color", "Outline color");
		obs_properties_add_bool(look, "shadow", "Shadow");
		obs_property_t *bg = obs_properties_add_list(look, "bg", "Background", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(bg, "None", "none");
		obs_property_list_add_string(bg, "A box behind each message", "box");
		obs_property_list_add_string(bg, "One panel behind them all", "panel");
		obs_properties_add_color_alpha(look, "bg_color", "Background color");
		obs_properties_add_int_slider(look, "radius", "Corner radius (px)", 0, 60, 1);
		obs_properties_add_int_slider(look, "padding", "Padding (px)", 0, 60, 1);
		obs_properties_add_int_slider(look, "gap", "Space between messages (px)", 0, 60, 1);
		obs_property_t *nc = obs_properties_add_list(look, "name_colors", "Names", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(nc, "Each chatter's own color", "twitch");
		obs_property_list_add_string(nc, "One color", "one");
		obs_properties_add_color(look, "name_color", "Name color");
		obs_properties_add_bool(look, "readable", "Keep names readable");
		obs_properties_add_bool(look, "name_line", "Name on its own line");
		obs_properties_add_bool(look, "colon", "Colon after the name");
		obs_properties_add_bool(look, "badges", "Badges");
		obs_properties_add_bool(look, "pronouns", "Pronouns (pronouns.alejo.io)");
		obs_properties_add_bool(look, "roles", "Mark the broadcaster, mods and VIPs");
		obs_properties_add_color(look, "role_color", "Mark color");
		obs_properties_add_bool(look, "mentions", "Messages that name you stand out");
		obs_properties_add_color(look, "mention_color", "Mention color");
		obs_properties_add_bool(look, "highlights", "Channel-point highlights stand out");
		obs_properties_add_bool(look, "first", "\"First chat\" label");
		obs_properties_add_bool(look, "replies", "Show what a reply answers");
		obs_properties_add_bool(look, "me_color", "/me in the chatter's color");
		obs_properties_add_bool(look, "emotes_7tv", "7TV emotes");
		obs_properties_add_bool(look, "emotes_bttv", "BTTV emotes");
		obs_properties_add_bool(look, "emotes_ffz", "FFZ emotes");
		obs_property_t *es = obs_properties_add_int_slider(look, "emote_scale", "Emote size", 50, 300, 5);
		obs_property_int_set_suffix(es, " %");
		obs_properties_add_bool(look, "big_emotes", "Bigger emotes when a message is only emotes");
		obs_properties_add_group(p, "look_group", "Its own look", OBS_GROUP_NORMAL, look);

		obs_properties_t *what = obs_properties_create();
		obs_properties_add_int_slider(what, "max", "Messages on screen", 1, 100, 1);
		obs_property_t *fd = obs_properties_add_int(what, "fade", "Fade out after (0 = never)", 0, 3600, 5);
		obs_property_int_set_suffix(fd, " s");
		obs_property_t *od = obs_properties_add_list(what, "order", "Newest", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(od, "At the bottom", "up");
		obs_property_list_add_string(od, "At the top", "down");
		obs_property_t *al = obs_properties_add_list(what, "align", "Side", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(al, "Left", "left");
		obs_property_list_add_string(al, "Right", "right");
		obs_property_t *an = obs_properties_add_list(what, "anim", "New messages", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(an, "Slide in", "slide");
		obs_property_list_add_string(an, "Fade in", "fade");
		obs_property_list_add_string(an, "Pop in", "pop");
		obs_property_list_add_string(an, "Just appear", "none");
		obs_properties_add_bool(what, "history", "Show the last messages when it starts");
		obs_properties_add_text(what, "hide_users", "Hide these chatters, every platform (comma separated)", OBS_TEXT_DEFAULT);
		obs_properties_add_text(what, "hide_twitch", "Hide on Twitch only", OBS_TEXT_DEFAULT);
		obs_properties_add_text(what, "hide_kick", "Hide on Kick only", OBS_TEXT_DEFAULT);
		obs_properties_add_text(what, "hide_youtube", "Hide on YouTube only", OBS_TEXT_DEFAULT);
		obs_properties_add_bool(what, "hide_commands", "Hide !commands");
		obs_properties_add_bool(what, "hide_links", "Hide messages with links");
		obs_properties_add_text(what, "words", "Words (comma separated)", OBS_TEXT_DEFAULT);
		obs_property_t *wm = obs_properties_add_list(what, "words_mode", "Those words", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(wm, "Hide the message", "hide");
		obs_property_list_add_string(wm, "Turn into ***", "mask");
		obs_property_t *ah = obs_properties_add_bool(what, "automod_hold", "Wait for Auto mod (OBSPETS)");
		obs_property_set_long_description(ah, "A new message waits, unseen, until OBSPETS' Auto mod has checked it, so what it "
						      "deletes never shows. Only on the channel you're signed in to.");
		obs_property_t *ac = obs_properties_add_bool(what, "activity", "Stream activity in the chat");
		obs_property_set_long_description(ac, "Follows, subs, raids, cheers and the rest, each a line of its own among the messages.");
		obs_property_t *ak = obs_properties_add_text(what, "activity_kinds", "Which activity (comma separated)", OBS_TEXT_DEFAULT);
		obs_property_set_long_description(ak, "Any of: follow, sub, resub, gift, bomb, raid, bits, kicks, host, redeem, unlock, "
						      "hype, power, charity, tip, shoutout, streak, ad");
		obs_properties_add_group(p, "what_group", "What it shows (its own)", OBS_GROUP_NORMAL, what);

		auto vis = [](obs_properties_t *pp, obs_property_t *, obs_data_t *s) {
			bool own = !obs_data_get_bool(s, "follow");
			bool custom = std::string(obs_data_get_string(s, "theme")) == "custom";
			obs_property_set_visible(obs_properties_get(pp, "look_group"), own);
			obs_property_set_visible(obs_properties_get(pp, "what_group"), own);
			obs_property_set_visible(obs_properties_get(pp, "open_settings"), !own);
			for (const char *k : {"font", "bold", "italic", "text_color", "outline", "outline_color", "shadow", "bg",
					      "bg_color", "radius", "padding", "gap", "role_color"})
				obs_property_set_visible(obs_properties_get(pp, k), own && custom);
			obs_property_set_visible(obs_properties_get(pp, "name_color"),
						 own && std::string(obs_data_get_string(s, "name_colors")) == "one");
			return true;
		};
		obs_property_set_modified_callback(fo, vis);
		obs_property_set_modified_callback(th, vis);
		obs_property_set_modified_callback(nc, vis);
		return p;
	}
};

std::mutex g_srcs_mu;
std::vector<ChatSrc *> g_srcs; // every source of this plugin's, for broadcasts (any thread, under g_srcs_mu)

void each_src(const std::function<void(ChatSrc &)> &fn)
{
	std::vector<obs_source_t *> refs;
	{
		std::lock_guard<std::mutex> g(g_srcs_mu);
		for (ChatSrc *c : g_srcs)
			if (obs_source_t *s = obs_source_get_ref(c->self))
				refs.push_back(s);
	}
	for (obs_source_t *s : refs) {
		if (auto *c = static_cast<ChatSrc *>(obs_obj_get_data(s)))
			fn(*c);
		obs_source_release(s);
	}
}

void handle_broadcast(const std::string &call, const std::string &args)
{
	if (call == "look_changed") {
		reload_shared_look();
		each_src([](ChatSrc &c) { c.reapply(); });
		return;
	}
	if (call == "account_changed") {
		feeds_account_changed();
		each_src([](ChatSrc &c) { c.reapply(); });
		return;
	}
	QJsonObject a = jobj(args);
	on_ui([call, a] {
		if (call == "strike") {
			QString id = a.value("id").toString();
			bool hide = a.value("hide").toBool(), keep = a.value("keep").toBool(true);
			each_ui([&](Ui &u) { u.strike(id, hide, keep); });
		} else if (call == "checked") {
			QStringList ids;
			for (auto v : a.value("ids").toArray())
				ids << (v.isObject() ? v.toObject().value("id").toString() : v.toString());
			ids.removeAll(QString());
			if (!ids.isEmpty())
				each_ui([&](Ui &u) { u.checked(ids); });
		} else if (call == "youtube") {
			QJsonArray lines = a.value("lines").toArray();
			each_ui([&](Ui &u) { u.youtube(lines, false); });
		} else if (call == "youtube_gone") {
			QString id = a.value("id").toString(), uid = a.value("uid").toString();
			each_ui([&](Ui &u) {
				if (!id.isEmpty())
					u.drop_id(id, false);
				else if (!uid.isEmpty())
					u.drop_user("y" + uid);
			});
		} else if (call == "youtube_state") {
			each_ui([](Ui &u) { u.set_status(); });
		} else if (call == "activity") {
			each_ui([&](Ui &u) { u.activity(a); });
		}
	});
}

// ------------------------------------------------------------------ the settings pages' preview

QImage preview(const ChatLook &L, int W, int H, bool &pending)
{
	QImage out = kit::blank(W, H);
	Filter f;
	f.set(L);
	Mine mine;
	Account a = account();
	QString me = QString::fromStdString(a.twitch_login.empty() ? std::string("you") : a.twitch_login);
	mine.set({me});
	std::vector<std::shared_ptr<ChatLine>> painted;
	pending = false;
	int n = (int)(sizeof SAMPLES / sizeof SAMPLES[0]);
	QJsonObject act;
	const bool with_act = sample_activity(L, 0, act);
	for (int i = 0; i < n; i++) {
		// (one activity line among them, when the look shows activity)
		cp::Msg m = with_act && i == n - 4 ? activity_msg(act) : sample_msg(i, me);
		auto p = chat_parts(m, with_act && i == n - 4 ? Room() : sample_room(), L, f, mine);
		if (!p)
			continue;
		if (!chat_ready(*p, L))
			pending = true;
		if (auto line = paint_chat(*p, L, W))
			painted.push_back(line);
	}
	const bool panel = L.custom() && L.bg == "panel";
	const int pad = panel ? L.padding : 0, gap = chat_gap(L), edge = chat_edge(L), side = chat_side(L) + pad;
	const bool down = L.order == "down", right = L.align == "right";
	// newest last; as many as fit (and at most `max`)
	int count = std::min<int>((int)painted.size(), L.max);
	std::vector<std::pair<std::shared_ptr<ChatLine>, int>> placed;
	int y = down ? edge + pad : H - edge - pad;
	for (int i = (int)painted.size() - 1; i >= (int)painted.size() - count; i--) {
		auto &l = painted[i];
		int top = down ? y : y - l->bh;
		if (down ? top > H : top + l->bh < 0)
			break;
		placed.push_back({l, top});
		y = down ? y + l->bh + gap : y - l->bh - gap;
	}
	QPainter g(&out);
	g.setRenderHint(QPainter::Antialiasing);
	if (panel && !placed.empty()) {
		int lo = H, hi = 0;
		for (auto &[l, top] : placed) {
			lo = std::min(lo, top);
			hi = std::max(hi, top + l->bh);
		}
		auto r = panel_rect(down, W, H, side, pad, edge, (float)lo, (float)hi);
		g.fillPath(kit::rrect(QRectF(r[0], r[1], r[2], r[3]), L.radius), kit::obs_color(L.bg_color));
	}
	for (auto &[l, top] : placed) {
		int x = right ? W - side - l->bw : side;
		g.drawImage(x - l->ox, top - l->oy, l->img);
		for (auto &p : l->pieces)
			if (!p.anim->frames.isEmpty())
				g.drawImage(QRectF(x - l->ox + p.x, top - l->oy + p.y, p.w, p.h), p.anim->frames[0]);
	}
	return out;
}

} // namespace

// ------------------------------------------------------------------ the engine

void engine_load(EngineHost host)
{
	g_cfg = std::move(host);
	set_provider(g_cfg.plugin, g_cfg.provider);
	on_broadcast(handle_broadcast);
	kit::load_fonts();
}

void engine_activity(const Activity &a)
{
	if (a.kind.empty())
		return;
	broadcast("activity", QJsonDocument(activity_json(a)).toJson(QJsonDocument::Compact).toStdString());
}

bool engine_type_registered(const char *id)
{
	return obs_get_source_output_flags(id) != 0;
}

void engine_register(const char *id, const char *name, bool hidden, bool legacy, const char *name_with_obspets)
{
	struct Names {
		std::string name, with_obspets; // (with_obspets: "" for always `name`)
	};
	obs_source_info si = {};
	si.id = id;
	si.type = OBS_SOURCE_TYPE_INPUT;
	si.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | (hidden ? OBS_SOURCE_CAP_DISABLED : 0);
	si.icon_type = OBS_ICON_TYPE_TEXT;
	si.type_data = new Names{name, name_with_obspets ? name_with_obspets : ""}; // (lives as long as OBS)
	si.free_type_data = [](void *d) { delete static_cast<Names *>(d); };
	// (asked each time OBS lists it, so it can tell whether OBSPETS is in, whichever loaded first)
	si.get_name = [](void *d) {
		auto *n = static_cast<Names *>(d);
		return !n->with_obspets.empty() && obs_get_module("obspet") ? n->with_obspets.c_str() : n->name.c_str();
	};
	if (legacy) {
		si.create = [](obs_data_t *s, obs_source_t *src) -> void * {
			auto *c = new ChatSrc(s, src, true);
			std::lock_guard<std::mutex> g(g_srcs_mu);
			g_srcs.push_back(c);
			return c;
		};
		si.get_defaults = [](obs_data_t *s) { defaults(s, true); };
	} else {
		si.create = [](obs_data_t *s, obs_source_t *src) -> void * {
			auto *c = new ChatSrc(s, src, false);
			std::lock_guard<std::mutex> g(g_srcs_mu);
			g_srcs.push_back(c);
			return c;
		};
		si.get_defaults = [](obs_data_t *s) { defaults(s, false); };
	}
	si.destroy = [](void *d) {
		auto *c = static_cast<ChatSrc *>(d);
		{
			std::lock_guard<std::mutex> g(g_srcs_mu);
			g_srcs.erase(std::remove(g_srcs.begin(), g_srcs.end(), c), g_srcs.end());
		}
		delete c;
	};
	si.get_properties = [](void *d) -> obs_properties_t * {
		return d ? static_cast<ChatSrc *>(d)->properties() : obs_properties_create();
	};
	si.update = [](void *d, obs_data_t *s) { static_cast<ChatSrc *>(d)->update(s); };
	si.video_render = [](void *d, gs_effect_t *) { static_cast<ChatSrc *>(d)->render(); };
	si.get_width = [](void *d) { return static_cast<ChatSrc *>(d)->sh->w.load(); };
	si.get_height = [](void *d) { return static_cast<ChatSrc *>(d)->sh->h.load(); };
	obs_register_source(&si);
}

void engine_loaded()
{
	if (g_loaded)
		return;
	g_loaded = true;
	if (g_cfg.owns_async)
		cp::async_start();
	feeds_loaded();
	cp::images::on_loaded([] { each_ui([](Ui &u) { u.flush(); }); });
	on_pronouns([] { each_ui([](Ui &u) { u.flush(); }); });
	each_ui([](Ui &u) {
		if (u.has_cfg)
			u.apply(u.cfg);
	});
}

void engine_account_changed()
{
	account_dirty(); // (tells every chat in OBS, the other plugin's too)
}

void engine_exit()
{
	feeds_exit();
	if (g_cfg.owns_async) {
		cp::ws_close_all();
		cp::async_stop();
	}
}

void engine_unload()
{
	engine_exit();
	if (g_cfg.owns_async) {
		cp::async_join();
		cp::images::clear();
	}
	gfx::unload();
	account_unload();
}

namespace {

// Every Sintools Chat in OBS, whichever plugin draws it (OBSPETS draws "obspet_chat"), by its settings
// only: the other plugin's sources aren't this plugin's ChatSrc.
std::vector<obs_source_t *> all_chats() // (each one a ref: release it)
{
	std::vector<obs_source_t *> out;
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			if (is_chat(obs_source_get_unversioned_id(s)))
				if (obs_source_t *r = obs_source_get_ref(s))
					static_cast<std::vector<obs_source_t *> *>(p)->push_back(r);
			return true;
		},
		&out);
	return out;
}

obs_source_t *chat_by_name(const std::string &name) // a ref, or null
{
	obs_source_t *s = name.empty() ? nullptr : obs_get_source_by_name(name.c_str());
	if (s && !is_chat(obs_source_get_unversioned_id(s))) {
		obs_source_release(s);
		s = nullptr;
	}
	return s;
}

ChatLook own_look(obs_source_t *src) // its own look's keys (its defaults included: the old chat's are its own)
{
	st::Data s(obs_source_get_settings(src));
	ChatLook L = ChatLook::defaults();
	L.read(s.get());
	return L;
}

} // namespace

std::string chat_sources_json()
{
	std::map<obs_source_t *, std::string> status; // (this plugin's own know theirs)
	each_src([&](ChatSrc &c) {
		std::lock_guard<std::mutex> g(c.sh->mu);
		status[c.self] = c.sh->status;
	});
	QJsonArray arr;
	for (obs_source_t *src : all_chats()) {
		st::Data s(obs_source_get_settings(src));
		const char *name = obs_source_get_name(src);
		bool follow = obs_data_get_bool(s.get(), "follow");
		QJsonObject o{{"name", QString::fromUtf8(name ? name : "")},
			      {"id", QString::fromUtf8(obs_source_get_unversioned_id(src))},
			      {"follow", follow},
			      {"active", obs_source_active(src)},
			      {"showing", obs_source_showing(src)},
			      {"status", QString::fromStdString(status.count(src) ? status[src] : std::string())},
			      {"width", (qint64)obs_data_get_int(s.get(), "width")},
			      {"height", (qint64)obs_data_get_int(s.get(), "height")},
			      {"scale", chat_scale_of(s.get())}};
		if (!follow)
			o.insert("look", jobj(own_look(src).json()));
		arr.append(o);
		obs_source_release(src);
	}
	return QJsonDocument(arr).toJson(QJsonDocument::Compact).toStdString();
}

bool patch_source_look(const std::string &name, const std::string &patch)
{
	obs_source_t *src = chat_by_name(name);
	if (!src)
		return false;
	st::Data p = st::data_json(patch);
	bool ok = (bool)p;
	if (ok) {
		ChatLook L = own_look(src);
		L.read(p.get());
		st::Data d = st::data_new();
		L.write(d.get());
		obs_source_update(src, d.get());
	}
	obs_source_release(src);
	return ok;
}

bool patch_source_size(const std::string &name, const std::string &patch)
{
	obs_source_t *src = chat_by_name(name);
	if (!src)
		return false;
	st::Data p = st::data_json(patch);
	bool ok = (bool)p;
	if (ok) {
		st::Data d = st::data_new();
		if (obs_data_has_user_value(p.get(), "width"))
			obs_data_set_int(d.get(), "width", std::clamp<long long>(obs_data_get_int(p.get(), "width"), 100, 8192));
		if (obs_data_has_user_value(p.get(), "height"))
			obs_data_set_int(d.get(), "height", std::clamp<long long>(obs_data_get_int(p.get(), "height"), 50, 8192));
		if (obs_data_has_user_value(p.get(), "scale"))
			obs_data_set_int(d.get(), "chat_scale", std::clamp<long long>(obs_data_get_int(p.get(), "scale"), 25, 400));
		obs_source_update(src, d.get());
	}
	obs_source_release(src);
	return ok;
}

bool reset_source_look(const std::string &name)
{
	obs_source_t *src = chat_by_name(name);
	if (!src)
		return false;
	{
		st::Data s(obs_source_get_settings(src));
		st::Data keys = st::data_new();
		ChatLook::defaults().write(keys.get());
		for (obs_data_item_t *it = obs_data_first(keys.get()); it; obs_data_item_next(&it))
			obs_data_unset_user_value(s.get(), obs_data_item_get_name(it)); // (back to its own defaults)
	}
	st::Data none = st::data_new();
	obs_source_update(src, none.get());
	obs_source_release(src);
	return true;
}

bool source_follow(const std::string &name, bool take_its_look)
{
	obs_source_t *src = chat_by_name(name);
	if (!src)
		return false;
	if (take_its_look)
		patch_shared_look(own_look(src).json());
	st::Data d = st::data_new();
	obs_data_set_bool(d.get(), "follow", true);
	obs_source_update(src, d.get());
	obs_source_release(src);
	return true;
}

bool chat_preview_png(const std::string &look_json, int w, int h, std::string &png, bool &pending)
{
	w = std::clamp(w, 100, 1600);
	h = std::clamp(h, 100, 1600);
	ChatLook L = shared_look();
	if (st::Data d = st::data_json(look_json))
		L.read(d.get());
	auto done = std::make_shared<std::promise<std::pair<QByteArray, bool>>>();
	auto got = done->get_future();
	on_ui([done, L, w, h] {
		bool pend = false;
		QImage img = preview(L, w, h, pend);
		QByteArray bytes;
		QBuffer buf(&bytes);
		buf.open(QIODevice::WriteOnly);
		img.save(&buf, "PNG");
		done->set_value({bytes, pend});
	});
	if (got.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
		return false;
	auto r = got.get();
	png.assign(r.first.constData(), (size_t)r.first.size());
	pending = r.second;
	return !png.empty();
}

} // namespace ov
