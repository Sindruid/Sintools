// Chat+ itself: the chats, the lines, moderation, the activity feed, the card and the commands.
// A port of the page it replaces (data/chat/index.html), kept close to it so the two read alike.
#include "panel_impl.hpp"
#include "async.hpp"
#include "images.hpp"
#include "settings.hpp"
#include "account.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"
#include "youtube/youtube.hpp"
#include "overlay/events.hpp"
#include "automod.hpp"

#include <QApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QPointer>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace cp {

namespace {
QString what_of(const QSet<QString> &types); // (EventSub, below)

qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}

QString dur(qint64 s)
{
	if (s < 60)
		return QString::number(s) + "s";
	if (s < 3600)
		return QString::number(std::llround(s / 60.0)) + "m";
	if (s < 86400)
		return QString::number(std::llround(s / 3600.0)) + "h";
	return QString::number(std::llround(s / 86400.0)) + "d";
}

QString age(qint64 ms)
{
	qint64 d = ms / 86400000;
	if (d < 1)
		return "today";
	if (d < 31)
		return QString::number(d) + (d == 1 ? " day" : " days");
	qint64 m = (qint64)std::floor(d / 30.44), y = m / 12;
	return y ? QString::number(y) + "y" + (m % 12 ? " " + QString::number(m % 12) + "mo" : "") : QString::number(m) + "mo";
}

QString thousands(qint64 n)
{
	return QLocale().toString(n);
}

QString many(qint64 n, const QString &one)
{
	return thousands(n) + " " + one + (n == 1 ? "" : "s");
}

qint64 iso_ms(const QString &t)
{
	QDateTime d = QDateTime::fromString(t, Qt::ISODateWithMs);
	if (!d.isValid())
		d = QDateTime::fromString(t, Qt::ISODate);
	return d.isValid() ? d.toMSecsSinceEpoch() : 0;
}

QString js(const QJsonValue &v)
{
	if (v.isString())
		return v.toString();
	if (v.isDouble())
		return QString::number((qint64)v.toDouble());
	return {};
}

QJsonObject jobj(const std::string &body)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(body)).object();
}

const QColor REDEEM(0x00, 0xc8, 0xaf), RET(0x1f, 0x69, 0xff), RET_LAB(0x5c, 0x9d, 0xff), HELD(0xff, 0x9d, 0x00),
	HELD_LAB(0xff, 0xb3, 0x47), BITLAB(0xff, 0xb3, 0x47);

QColor rgba(int r, int g, int b, double a)
{
	return QColor(r, g, b, qRound(a * 255));
}

const char *KIND_NAMES[][2] = {{"follow", "Follow"}, {"cheer", "Cheer"},     {"hype", "Hype train"},
			       {"power", "Power-up"}, {"unlock", "Unlock"}, {"charity", "Charity"},
			       {"shoutout", "Shoutout"}};
QString kind_name(const QString &k)
{
	for (auto &p : KIND_NAMES)
		if (k == p[0])
			return p[1];
	return k;
}
QColor kind_color(const QString &k)
{
	if (k == "hype")
		return QColor(0xff, 0x6a, 0x4a);
	if (k == "power")
		return QColor(0x00, 0xd6, 0xd6);
	if (k == "unlock")
		return QColor(0x00, 0xc8, 0xaf);
	if (k == "charity")
		return QColor(0xff, 0x5f, 0xa2);
	if (k == "shoutout")
		return QColor(0x5c, 0x9d, 0xff);
	return color::ACCENT;
}

const QSet<QString> BOTS = {"nightbot", "streamelements", "streamlabs", "moobot", "fossabot",
			    "wizebot",  "sery_bot",       "botrix",     "botrixoficial", "kickbot"};

const char *MARK_SVG[3] = {
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><path fill=\"#a970ff\" d=\"M3 1 1.5 4v10H5v2h2l2-2h3l3-3V1zm10.5 9.3-2 2H8.3l-2 2v-2H4V2.5h9.5z\"/><path fill=\"#a970ff\" d=\"M10 4.5h1.5V9H10zm-3.5 0H8V9H6.5z\"/></svg>",
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><rect width=\"16\" height=\"16\" rx=\"3\" fill=\"#53fc18\"/><path fill=\"#000\" d=\"M4 3h3v3h1V5h1V3h3v4h-1v1h-1v0h1v1h1v4H9v-2H8v-1H7v3H4z\"/></svg>",
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"><rect y=\"2.5\" width=\"16\" height=\"11\" rx=\"3.2\" fill=\"#ff0033\"/><path fill=\"#fff\" d=\"M6.5 5.4v5.2L10.8 8z\"/></svg>"};

// YouTube's chat badges: the channel owner, a moderator, a member
const char *YT_OWNER_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 18 18\"><rect width=\"18\" height=\"18\" rx=\"4\" fill=\"#ffd600\"/><path fill=\"#3a2c00\" d=\"M4 12.5h10l.9-6.3-3.4 2.4L9 4.5 6.5 8.6 3.1 6.2z\"/></svg>";
const char *YT_MOD_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 18 18\"><rect width=\"18\" height=\"18\" rx=\"4\" fill=\"#5e84f1\"/><path fill=\"#fff\" d=\"M12.6 3.4a3 3 0 0 0-3.9 3.9L3.8 12.2a1.1 1.1 0 0 0 1.6 1.6l4.9-4.9a3 3 0 0 0 3.9-3.9l-1.8 1.8-1.4-.4-.4-1.4z\"/></svg>";
const char *YT_MEMBER_SVG =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 18 18\"><rect width=\"18\" height=\"18\" rx=\"4\" fill=\"#2ba640\"/><path fill=\"#fff\" d=\"m9 3.6 1.6 3.4 3.7.4-2.8 2.5.8 3.7L9 11.7l-3.3 1.9.8-3.7-2.8-2.5 3.7-.4z\"/></svg>";

QString pname(const QString &p)
{
	return p == "kick" ? "Kick" : p == "youtube" ? "YouTube" : "Twitch";
}

std::string backend()
{
	const char *b = getenv("SINTOOLS_BACKEND");
	return b && *b ? b : "https://sindruid.com";
}

QString enc(const QString &s)
{
	return QString::fromLatin1(QUrl::toPercentEncoding(s));
}

// a few things at once: `done` once all have answered
struct Join {
	int left;
	std::function<void()> done;
	void one()
	{
		if (--left == 0 && done)
			done();
	}
};

} // namespace

// ------------------------------------------------------------------ setup

Session::Session(Panel::Impl *u) : ui(u), S(u->S)
{
	testing = qEnvironmentVariable("SINTOOLS_CHAT_TEST") == "1";
	si::Service &sv = si::Service::get();
	if (sv.signed_in(si::TWITCH))
		own_twitch = sv.login(si::TWITCH);
	if (sv.signed_in(si::KICK))
		own_kick = sv.login(si::KICK);
	if (sv.signed_in(si::YOUTUBE)) {
		own_youtube = sv.login(si::YOUTUBE).toLower();
		yt_self = "y" + sv.user_id(si::YOUTUBE);
	}
	mod = std::make_unique<Api>(TW, !own_twitch.isEmpty());
	kmod = std::make_unique<Api>(KK, !own_kick.isEmpty());
	ymod = std::make_unique<Api>(YT, !own_youtube.isEmpty());

	auto B = [this](const char *k, bool def) { return S.contains(k) ? S.value(k).toBool(def) : def; };
	animated = B("animatedEmotes", true);
	show_time = B("timestamps", true);
	clock24 = B("clock24", false);
	QStringList hl;
	for (const QString &w : S.value("highlights").toString().split(','))
		if (!w.trimmed().isEmpty())
			hl << QRegularExpression::escape(w.trimmed());
	if (!hl.isEmpty())
		hl_re = QRegularExpression("(?<![\\p{L}\\p{N}_])(?:" + hl.join('|') + ")(?![\\p{L}\\p{N}_])",
					   QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
	auto names = [this](const char *k) {
		QSet<QString> out;
		for (QString h : S.value(k).toString().toLower().split(',')) {
			h = h.trimmed();
			if (h.startsWith('@'))
				h.remove(0, 1);
			if (!h.isEmpty())
				out.insert(h);
		}
		return out;
	};
	hide = names("hide");
	hide_twitch = names("hideTwitch");
	hide_kick = names("hideKick");
	hide_youtube = names("hideYoutube");
	MAX = std::max(20, S.value("maxLines").toInt(150));
	scale = qApp->devicePixelRatio() > 1.25 ? 2 : 1;
	QString tc = S.value("twitchChannel").toString(), kch = S.value("kickChannel").toString();
	channel = B("twitch", true) ? (tc.isEmpty() ? own_twitch : tc).toLower() : QString();
	if (channel.startsWith('#'))
		channel.remove(0, 1);
	kick_channel = B("kick", true) ? (kch.isEmpty() ? own_kick : kch).toLower() : QString();
	if (kick_channel.startsWith('@'))
		kick_channel.remove(0, 1);
	twitch_wanted = B("twitch", true) && (!channel.isEmpty() || !own_twitch.isEmpty());
	yt_wanted = B("youtube", true);
	QString kinds = S.contains("activityKinds") ? S.value("activityKinds").toString()
						    : "follow,cheer,hype,power,unlock,charity,shoutout";
	for (const QString &k : kinds.split(','))
		for (auto &p : KIND_NAMES)
			if (k == p[0])
				act_kinds.insert(k);
	activity = B("activity", false);
	snd_mode = QStringList{"off", "quiet", "all"}.contains(S.value("sound").toString()) ? S.value("sound").toString() : "quiet";
	int q = S.value("soundQuiet").toVariant().toInt();
	snd_quiet = QList<int>{30, 60, 120, 300, 600}.contains(q) ? q : 120;
	snd_file = S.value("soundFile").toString() == "low" ? "low" : "tap";
	snd_vol = S.contains("soundVolume") ? std::clamp(S.value("soundVolume").toVariant().toInt(), 0, 200) : 80;
	snd_automod = B("soundAutomod", false);

	// where the box sends, when both chats are on (kept between runs)
	st::Data saved(obs_data_create_from_json_file_safe(st::config_path("chatplus-ui.json").c_str(), "bak"));
	QString t = saved ? QString::fromUtf8(obs_data_get_string(saved.get(), "target")) : QString();
	if (t == "twitch" || t == "kick" || t == "youtube" || t == "both")
		target = t;

	ChatView *v = ui->view;
	v->set_max(MAX);
	v->set_alternate(B("alternate", false));
	v->set_hide_deleted(S.value("deleted").toString() == "hide");
	v->set_hover_pause(B("hoverPause", false));
	v->set_scroll_speed(S.contains("scroll") ? S.value("scroll").toDouble(2.5) : 2.5);
	v->set_zoom(S.value("textSize").toDouble(13) / 13.0);
	v->set_activity(activity);

	es_slow = new QTimer(&host);
	es_slow->setSingleShot(true);
	QObject::connect(es_slow, &QTimer::timeout, &host, [this] {
		if (es_out.isEmpty() || es_for_now)
			return;
		es_for_now = true;
		add(sys("Chat+ is still connecting to Twitch, so " + what_of(es_out) +
			" are off for now. It keeps trying by itself."));
	});
	ban_t = new QTimer(&host);
	ban_t->setSingleShot(true);
	QObject::connect(ban_t, &QTimer::timeout, &host, [this] { disarm(); });
	live_t = new QTimer(&host);
	live_t->setInterval(60000);
	QObject::connect(live_t, &QTimer::timeout, &host, [this] { poll_live(); });
}

Session::~Session()
{
	if (yt_listen)
		yt::unlisten(yt_listen);
	tw.reset();
	kc.reset();
	if (es)
		ov::es_want(es, {}); // (the socket stays: another dock, the alerts, or this one starting again)
}

void Session::after(int ms, std::function<void()> fn)
{
	QTimer::singleShot(ms, &host, guard([fn = std::move(fn)] { fn(); }));
}

void Session::start()
{
	if (testing) {
		start_test();
		return;
	}
	auto go = guard([this] {
		twitch_on = twitch_wanted && !channel.isEmpty();
		kick_on = !kick_channel.isEmpty();
		// (YouTube's chat is the one Sintools or OBSPETS reads: whichever is signed in to YouTube)
		yt_on = yt_wanted && !ov::account().yt_login.empty();
		multi = on_list().size() > 1;
		if (!is_on(target) && target != "both")
			target = "both";
		// (listening also while YouTube's off: a sign-in, here or in OBSPETS, starts it)
		if (yt_wanted && !yt_listen)
			yt_listen = yt::listen(guard([this](const QString &c, const QJsonObject &a) { youtube(c, a); }));
		paint_target();
		if (on_list().isEmpty()) {
			welcome();
			return;
		}
		// the last messages from before, then the live chat
		auto step5 = guard([this](QVector<Msg> old) {
			auto when = [](const Msg &m) {
				qint64 t = m.tag("tmi-sent-ts").toLongLong();
				return t ? t : m.tag("rm-received-ts").toLongLong();
			};
			std::stable_sort(old.begin(), old.end(), [&](const Msg &a, const Msg &b) { return when(a) < when(b); });
			if (old.size() > MAX)
				old = old.mid(old.size() - MAX);
			for (const Msg &m : old)
				if (m.cmd != "ROOMSTATE")
					on_message(m);
			if (!old.isEmpty())
				add(sys("— earlier messages above —"));
			chat_live = true;
			if (yt_on)
				youtube("account_changed", {}); // (says how YouTube's chat is doing)
			if (twitch_on)
				tw = std::make_unique<TwitchChat>(
					channel, guard([this](const Msg &m) { on_message(m); }),
					guard([this](bool c) { conn_status("twitch", c); }));
			if (kick_on)
				kc = std::make_unique<KickChat>(
					kick_channel, guard([this](const KickInfo &i) {
						if (!kick_info)
							kick_info = i;
					}),
					guard([this](const Msg &m) { on_message(m); }),
					guard([this](bool c) { conn_status("kick", c); }));
			if (kick_on && S.value("kickFollows").toBool(true) && kmod->has_login())
				poll_kick_follows();
			if (!twitch_on)
				poll_live();
		});
		auto step3 = guard([this, step5] {
			auto old = std::make_shared<QVector<Msg>>();
			auto j = std::make_shared<Join>(Join{3, nullptr});
			j->done = guard([this, old, step5]() mutable {
				QString rid;
				for (const Msg &m : *old)
					if (!m.kick() && !m.tag("room-id").isEmpty()) {
						rid = m.tag("room-id");
						break;
					}
				if (rid.isEmpty()) {
					step5(*old);
					return;
				}
				set_room(rid);
				auto fired = std::make_shared<bool>(false);
				auto next = [old, step5, fired]() mutable {
					if (*fired)
						return;
					*fired = true;
					step5(*old);
				};
				if (room_state == 2)
					next();
				else {
					room_waiters.push_back(next);
					after(2500, next);
				}
			});
			if (twitch_on)
				recent(guard([old, j](QVector<Msg> m) {
					*old += m;
					j->one();
				}));
			else
				j->one();
			if (kick_on && kick_info && S.value("history").toBool(true))
				kick::history(*kick_info, guard([old, j](QVector<Msg> m) {
						      *old += m;
						      j->one();
					      }));
			else
				j->one();
			if (yt_on && S.value("history").toBool(true))
				youtube_history(guard([old, j](QVector<Msg> m) {
					*old += m;
					j->one();
				}));
			else
				j->one();
		});
		if (kick_on)
			kick::info(kick_channel, guard([this, step3](std::optional<KickInfo> i) {
					   kick_info = i;
					   if (!kick_info) {
						   step3();
						   return;
					   }
					   auto fired = std::make_shared<bool>(false);
					   auto next = [step3, fired] {
						   if (!*fired) {
							   *fired = true;
							   step3();
						   }
					   };
					   load_kick(next);
					   after(2500, next);
				   }));
		else
			step3();
	});
	if (twitch_wanted && channel.isEmpty())
		mod->who(guard([this, go](const Me *me) mutable {
			channel = me ? me->login.toLower() : QString();
			go();
		}));
	else
		go();
}

// ------------------------------------------------------------------ lines

QVector<Run> Session::mark(const QString &platform, int h)
{
	Run r;
	r.kind = Run::Img;
	r.url = QString("svg:") + MARK_SVG[platform == "kick" ? 1 : platform == "youtube" ? 2 : 0];
	r.text = pname(platform);
	r.h = h;
	r.gap = 3;
	return {r};
}

QString Session::stamp(const Msg *m) const
{
	qint64 t = m ? m->tag("tmi-sent-ts").toLongLong() : 0;
	if (!t && m)
		t = m->tag("rm-received-ts").toLongLong();
	QDateTime d = t ? QDateTime::fromMSecsSinceEpoch(t) : QDateTime::currentDateTime();
	int h = d.time().hour();
	return (clock24 ? QString("%1").arg(h, 2, 10, QChar('0')) : QString::number(h % 12 ? h % 12 : 12)) + ":" +
	       QString("%1").arg(d.time().minute(), 2, 10, QChar('0'));
}

// The viewer's color, lifted where it would be too dark on the dark background; no color set: one of
// Twitch's defaults, picked by name.
QColor Session::name_color(const QString &hex_in, const QString &login)
{
	static const char *DEFAULTS[] = {"#FF0000", "#0000FF", "#008000", "#B22222", "#FF7F50",
					 "#9ACD32", "#FF4500", "#2E8B57", "#DAA520", "#D2691E",
					 "#5F9EA0", "#1E90FF", "#FF69B4", "#8A2BE2", "#00FF7F"};
	static QHash<QString, QColor> colors;
	static const QRegularExpression hexre("^#[0-9a-fA-F]{6}$");
	QString hex = hex_in;
	if (!hexre.match(hex).hasMatch()) {
		qint32 h = 0;
		for (QChar c : login)
			h = (qint32)((quint32)h * 31u + c.unicode());
		hex = DEFAULTS[std::abs((qint64)h) % 15];
	}
	auto it = colors.find(hex);
	if (it != colors.end())
		return *it;
	QColor c(hex);
	double r = c.redF(), g = c.greenF(), b = c.blueF();
	QColor out = c;
	if (.299 * r + .587 * g + .114 * b < .45) {
		double mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn, l = (mx + mn) / 2, h = 0, s = 0;
		if (d > 0) {
			s = d / (1 - std::abs(2 * l - 1));
			h = mx == r ? std::fmod((g - b) / d, 6.0) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
		}
		int hue = ((int)std::lround(h * 60 + 360)) % 360;
		out = QColor::fromHslF(hue / 360.0, std::clamp(s, 0.0, 1.0), std::max(l, .62));
	}
	colors.insert(hex, out);
	return out;
}

QVector<Run> Session::fill_text(const QString &text, const QString &emotes, bool bits, bool giga, QColor col, Font font)
{
	static const QRegularExpression LINK(
		R"(^(https?://\S+|www\.\S+\.\S+|[a-z0-9-]+(\.[a-z0-9-]+)*\.(com|net|org|tv|gg|io|co|me|be|ly|dev|app|xyz|uk|de|fr|jp|ca|us)(/\S*)?)$)",
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression AT(R"(^@([\w-]{2,25})(\W*)$)", QRegularExpression::UseUnicodePropertiesOption);
	static const QRegularExpression CHEER(R"(^([a-z]+)(\d+)$)", QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression SPACES("( +)");
	QVector<Run> out;
	int last_emote = -1;
	auto text_run = [&](const QString &t) {
		if (t.isEmpty())
			return;
		if (!out.isEmpty() && out.back().kind == Run::Text && out.back().font == font && out.back().body) {
			out.back().text += t;
			return;
		}
		Run r;
		r.font = font;
		r.text = t;
		r.color = col;
		r.body = true;
		out.push_back(r);
	};
	auto emote_run = [&](const QString &url, const QString &name) {
		Run r;
		r.kind = Run::Img;
		r.url = url;
		r.text = name;
		r.h = 28;
		r.body = true;
		out.push_back(r);
		last_emote = out.size() - 1;
	};
	for (const Part &part : split_emotes(text, emotes, animated, scale)) {
		if (!part.emote.isEmpty()) {
			emote_run(part.emote, part.text);
			if (!part.text.isEmpty())
				seen_emotes.insert(part.text);
			continue;
		}
		// words and the spaces between them
		QStringList toks;
		int at = 0;
		for (auto it = SPACES.globalMatch(part.text); it.hasNext();) {
			auto m = it.next();
			toks << part.text.mid(at, m.capturedStart() - at) << m.captured();
			at = m.capturedEnd();
		}
		toks << part.text.mid(at);
		for (const QString &w : toks) {
			if (w.size() > 1 && !w.trimmed().isEmpty()) {
				auto ex = extra.find(w);
				if (ex != extra.end()) {
					emote_run(*ex, w);
					continue;
				}
				if (bits) {
					auto m = CHEER.match(w);
					auto tiers = m.hasMatch() ? cheers.find(m.captured(1).toLower()) : cheers.end();
					if (tiers != cheers.end() && !tiers->isEmpty()) {
						int n = m.captured(2).toInt();
						const Tier *t = &tiers->back();
						for (const Tier &x : *tiers)
							if (n >= x.min) {
								t = &x;
								break;
							}
						if (!t->url.isEmpty())
							emote_run(t->url, w);
						Run c;
						c.font = F_BOLD;
						c.text = QString::number(n);
						c.color = t->color;
						c.body = true;
						c.gap = 2;
						out.push_back(c);
						continue;
					}
				}
				if (LINK.match(w).hasMatch()) {
					Run r;
					r.kind = Run::Link;
					r.font = font;
					r.text = w;
					r.url = w.startsWith("http", Qt::CaseInsensitive) ? w : "https://" + w;
					r.color = color::LINK;
					r.body = true;
					r.keep = true;
					out.push_back(r);
					continue;
				}
				auto a = AT.match(w);
				if (a.hasMatch()) {
					Run r;
					r.kind = Run::At;
					r.font = F_AT;
					r.text = "@" + a.captured(1);
					r.url = a.captured(1).toLower();
					r.color = col;
					r.body = true;
					r.keep = true;
					out.push_back(r);
					text_run(a.captured(2));
					continue;
				}
			}
			text_run(w);
		}
	}
	if (giga && last_emote >= 0) {
		Run &e = out[last_emote];
		e.h = 84;
		if (e.url.contains("static-cdn.jtvnw.net"))
			e.url = e.url.replace(QRegularExpression("/[123]\\.0$"), "/3.0");
	}
	return out;
}

LineP Session::build(const Msg &m, const QString &notice)
{
	auto l = std::make_shared<Line>();
	const QString login = (m.tag("login").isEmpty() ? m.nick : m.tag("login")).toLower();
	QString text = m.text;
	bool action = false;
	if (text.startsWith("\x01" "ACTION ") && text.endsWith("\x01")) {
		text = text.mid(8, text.size() - 9);
		action = true;
	}
	l->platform = m.platform;
	l->id = m.tag("id");
	l->uid = m.tag("user-id");
	l->login = login;
	if (m.tag("rm-deleted") == "1")
		l->del = true;
	static const QRegularExpression MONTHS("(?:^|,)(?:subscriber|founder)/(\\d+)");
	auto mo = MONTHS.match(m.tag("badge-info"));
	if (mo.hasMatch())
		l->months = mo.captured(1);
	if (!notice.isEmpty()) {
		static const QHash<QString, QColor> ANN = {{"BLUE", QColor(0x1f, 0x69, 0xff)},
							   {"GREEN", QColor(0x00, 0xb5, 0xad)},
							   {"ORANGE", QColor(0xff, 0x9d, 0x00)},
							   {"PURPLE", QColor(0x91, 0x46, 0xff)}};
		l->edge = ANN.value(m.tag("msg-param-color"), color::ACCENT);
		l->edge_w = 4;
		l->bg = rgba(169, 112, 255, .07);
		if (multi)
			l->notice = mark(l->platform);
		Run n;
		n.font = F_AT;
		n.text = notice;
		n.color = color::TEXT;
		l->notice.push_back(n);
	}
	auto lab = [&](const QString &t, QColor c, bool act = false) { l->labels.push_back({t, c, act}); };
	if (m.tag("first-msg") == "1") {
		l->edge = color::ACCENT;
		l->edge_w = 3;
		lab("First-time chat", color::ACCENT);
	} else if (m.tag("returning-chatter") == "1") {
		l->edge = RET;
		l->edge_w = 3;
		lab("Returning chatter", RET_LAB);
	}
	if (!m.tag("custom-reward-id").isEmpty()) {
		l->edge = REDEEM;
		l->edge_w = 4;
		lab("Redeemed " + rewards.value(m.tag("custom-reward-id"), "a reward"), REDEEM);
	}
	if (m.youtube()) { // Super Chats, memberships, Jewels: their own label
		static const QColor GOLD(0xff, 0xca, 0x28), GREEN(0x2b, 0xa6, 0x40), PINK(0xff, 0x5f, 0xa2);
		QString k = m.tag("yt-kind"), amt = m.tag("yt-amount");
		if (k == "superchat" || k == "sticker") {
			l->bg = rgba(255, 202, 40, .14);
			l->edge = GOLD;
			l->edge_w = 4;
			lab((k == "sticker" ? "Super Sticker " : "Super Chat ") + amt, GOLD);
		} else if (k == "member" || k == "milestone" || k == "gifting") {
			l->bg = rgba(43, 166, 64, .14);
			l->edge = GREEN;
			l->edge_w = 4;
			lab(k == "member" ? QString("New member") : k == "gifting" ? QString("Gifted memberships")
										  : (amt.isEmpty() ? QString("Member") : amt),
			    GREEN);
		} else if (k == "gift") {
			l->bg = rgba(255, 95, 162, .12);
			l->edge = PINK;
			l->edge_w = 4;
			lab("Jewels", PINK);
		}
	} else if (m.tag("msg-id") == "highlighted-message") {
		l->bg = rgba(169, 112, 255, .18);
		lab("Highlighted message", color::ACCENT);
	}
	qint64 bits = m.tag("bits").toLongLong();
	if (bits > 0 && act_kinds.contains("cheer"))
		lab(QString("Cheered %1 bit%2").arg(thousands(bits), bits == 1 ? "" : "s"), BITLAB, true);
	if (m.tag("msg-id") == "animated-message")
		l->fx = true;
	if (!m.tag("reply-parent-display-name").isEmpty()) {
		l->reply = "↪ Replying to @" + m.tag("reply-parent-display-name") + ": " + m.tag("reply-parent-msg-body");
		QString lg = m.tag("reply-parent-user-login");
		QString at = "@" + (lg.isEmpty() ? m.tag("reply-parent-display-name") : lg) + " ";
		if (text.startsWith(at, Qt::CaseInsensitive))
			text = text.mid(at.size());
	}
	if (text.isEmpty())
		return l; // a sub or redemption without a message
	if (show_time) {
		Run t;
		t.font = F_TS;
		t.text = stamp(&m);
		t.color = color::MUTED;
		t.gap = 5;
		l->runs.push_back(t);
	}
	if (multi)
		l->runs += mark(l->platform);
	// shared chat: a message from another channel's chat shows that channel's avatar
	QString src = m.tag("source-room-id");
	if (!src.isEmpty() && !m.tag("room-id").isEmpty() && src != m.tag("room-id")) {
		Run a;
		a.kind = Run::Img;
		a.h = 18;
		a.round = true;
		a.gap = 3;
		a.text = "From another channel's chat";
		int idx = l->runs.size();
		l->runs.push_back(a);
		std::weak_ptr<Line> wl = l;
		user_info(src, guard([this, wl, idx](const UserInfo &u) {
				  auto line = wl.lock();
				  if (!line || u.avatar.isEmpty() || idx >= line->runs.size())
					  return;
				  line->runs[idx].url = u.avatar;
				  ui->view->changed(line.get());
			  }));
	}
	if (m.kick()) {
		kick_badges(*l, m);
	} else if (m.youtube()) {
		yt_badges(*l, m);
	} else {
		QString list = !m.tag("source-badges").isEmpty() && src != m.tag("room-id") ? m.tag("source-badges")
											     : m.tag("badges");
		for (const QString &b : list.split(',')) {
			auto it = badges.find(b);
			if (b.isEmpty() || it == badges.end())
				continue;
			Run r;
			r.kind = Run::Img;
			r.url = it->first;
			r.text = it->second;
			r.h = 18;
			r.gap = 3;
			l->runs.push_back(r);
		}
	}
	QString display = m.tag("display-name").isEmpty() ? m.nick : m.tag("display-name");
	QColor col = name_color(m.tag("color"), login);
	Run name;
	name.font = F_NAME;
	name.text = display;
	if (!m.tag("display-name").isEmpty() && m.tag("display-name").toLower() != login && !m.youtube())
		name.text += " (" + login + ")"; // (YouTube's name is its handle: "@name")
	name.color = col;
	name.keep = true;
	l->runs.push_back(name);
	l->name = display;
	l->name_color = col;
	Run sep;
	sep.text = action ? " " : ": ";
	sep.color = col;
	l->runs.push_back(sep);
	l->runs += fill_text(text, m.tag("emotes"), bits > 0, m.tag("msg-id") == "gigantified-emote-message",
			     action ? col : QColor(), action ? F_ITALIC : F_BODY);
	QStringList mine;
	for (const QString &c : {channel, kick_channel, own_youtube})
		if (!c.isEmpty())
			mine << c;
	if (!mention_re && !mine.isEmpty()) {
		QStringList names;
		for (QString c : mine)
			names << c.remove(QRegularExpression("[^a-z0-9_-]"));
		mention_re = QRegularExpression("(^|\\W)@?(" + names.join('|') + ")\\b", QRegularExpression::CaseInsensitiveOption);
	}
	if (mention_re && !mine.contains(login) && mention_re->match(text).hasMatch()) {
		if (notice.isEmpty())
			l->bg = rgba(235, 4, 0, .16);
	} else if (hl_re.isValid() && !hl_re.pattern().isEmpty() && hl_re.match(text).hasMatch()) {
		if (notice.isEmpty())
			l->bg = rgba(255, 157, 0, .14);
	}
	return l;
}

void Session::yt_badges(Line &l, const Msg &m)
{
	const QString b = m.tag("badges");
	auto add_one = [&](const char *svg, const char *title) {
		Run r;
		r.kind = Run::Img;
		r.url = QString("svg:") + svg;
		r.text = title;
		r.h = 18;
		r.gap = 3;
		l.runs.push_back(r);
	};
	if (b.contains("broadcaster/"))
		add_one(YT_OWNER_SVG, "Owner");
	if (b.contains("moderator/"))
		add_one(YT_MOD_SVG, "Moderator");
	if (b.contains("subscriber/"))
		add_one(YT_MEMBER_SVG, "Member");
}

// Kick's badges: its role icons, the channel's subscriber badge for their months, and the global
// ones the viewer picked to show
void Session::kick_badges(Line &l, const Msg &m)
{
	for (const QString &b : m.tag("badges").split(',')) {
		QString type = b.section('/', 0, 0), n = b.section('/', 1);
		if (type.isEmpty())
			continue;
		Run r;
		r.kind = Run::Img;
		r.h = 18;
		r.gap = 3;
		if (type == "subscriber" && kick_info && !kick_info->sub_badges.isEmpty()) {
			int months = std::max(1, n.toInt());
			const KickInfo::SubBadge *sb = &kick_info->sub_badges.back();
			for (auto &x : kick_info->sub_badges)
				if (x.months <= months) {
					sb = &x;
					break;
				}
			if (!sb->url.isEmpty()) {
				r.url = sb->url;
				r.text = QString("Subscriber (%1 month%2)").arg(n, n == "1" ? "" : "s");
				l.runs.push_back(r);
				continue;
			}
		}
		QByteArray svg = kick::badge_svg(type);
		if (svg.isEmpty())
			continue;
		r.url = "svg:" + QString::fromUtf8(svg);
		QString t = type;
		t.replace('-', ' ');
		if (!t.isEmpty())
			t[0] = t[0].toUpper();
		r.text = t;
		l.runs.push_back(r);
	}
	for (auto &b : m.kick_badges) {
		Run r;
		r.kind = Run::Img;
		r.url = b.url;
		r.text = b.title;
		r.h = 18;
		r.gap = 3;
		l.runs.push_back(r);
	}
}

LineP Session::sys(const QString &text, const QString &platform)
{
	auto l = std::make_shared<Line>();
	l->kind = Line::Sys;
	l->clickable = false;
	l->text_color = color::MUTED;
	if (multi && !platform.isEmpty())
		l->runs = mark(platform);
	Run r;
	r.text = text;
	l->runs.push_back(r);
	return l;
}

// An activity-feed line: [time] [platform] KIND Name what amount. With a viewer it opens their card.
LineP Session::act_line(const QString &kind, const QString &platform, const QJsonObject *who, QVector<Run> what,
			const QString &amount, const QString &label)
{
	auto l = std::make_shared<Line>();
	l->kind = Line::Ev;
	l->platform = platform;
	l->text_color = color::MUTED;
	l->edge = kind_color(kind);
	l->edge_w = 3;
	QString login = who ? js(who->value("login")).toLower() : QString();
	if (!login.isEmpty()) {
		l->login = login;
		l->uid = js(who->value("id"));
	} else {
		l->clickable = false;
	}
	if (show_time) {
		Run t;
		t.font = F_TS;
		t.text = stamp(nullptr);
		t.color = color::MUTED;
		t.gap = 5;
		l->runs.push_back(t);
	}
	l->runs += mark(platform);
	Run k;
	k.font = F_EK;
	k.text = label.isEmpty() ? kind_name(kind) : label;
	k.color = kind_color(kind);
	k.gap = 5;
	k.keep = true;
	l->runs.push_back(k);
	if (who) {
		Run n;
		n.font = F_AMT;
		n.text = js(who->value("name"));
		if (n.text.isEmpty())
			n.text = js(who->value("login"));
		n.color = name_color("", login);
		n.gap = 4;
		n.keep = true;
		l->runs.push_back(n);
		l->name = n.text;
		l->name_color = n.color;
	}
	for (Run &r : what) {
		if (r.kind == Run::Text)
			r.font = F_EV;
		if (r.kind == Run::Img)
			r.h = 20;
		r.body = true;
		l->runs.push_back(r);
	}
	if (!amount.isEmpty()) {
		Run a;
		a.font = F_AMT;
		a.text = " " + amount;
		a.color = color::TEXT;
		l->runs.push_back(a);
	}
	return l;
}

void Session::add(LineP l)
{
	ui->view->add(std::move(l));
}

void Session::strike(std::function<bool(const Line &)> which, const QString &by)
{
	bool any = false;
	ui->view->for_each([&](Line &l) {
		if (!which(l))
			return;
		l.del = true;
		l.lw = -1;
		if (!by.isEmpty())
			l.del_by = "Deleted by " + by;
		any = true;
	});
	if (any)
		ui->view->changed();
}

void Session::chatted(const QString &login, const QString &display)
{
	if (login.isEmpty())
		return;
	chatter_order.removeOne(login);
	chatter_order.push_back(login);
	chatter_names[login] = !display.isEmpty() && display.toLower() == login ? display : login;
	if (chatter_order.size() > 500)
		chatter_names.remove(chatter_order.takeFirst());
}

// ------------------------------------------------------------------ chat

// a chatter in "Hidden users": on every platform, or on the message's
bool Session::hidden(const Msg &m, const QString &login) const
{
	QString l = login.toLower(), name = m.tag("display-name").toLower();
	if (name.startsWith('@'))
		name.remove(0, 1);
	const QSet<QString> &pf = m.kick() ? hide_kick : m.youtube() ? hide_youtube : hide_twitch;
	for (const QSet<QString> *s : {&hide, &pf})
		if ((!l.isEmpty() && s->contains(l)) || (!name.isEmpty() && s->contains(name)))
			return true;
	return false;
}

void Session::on_message(const Msg &m)
{
	const bool kick = m.kick();
	const QString cmd = m.cmd;
	if (cmd == "PRIVMSG") {
		if (!kick && !m.tag("room-id").isEmpty() && room_id.isEmpty())
			set_room(m.tag("room-id"));
		if (hidden(m, m.nick))
			return;
		if (m.youtube() && !m.tag("id").isEmpty()) {
			if (yt_ids.size() > 5000)
				yt_ids.clear();
			yt_ids.insert(m.tag("id"));
		}
		add(build(m));
		heard(m);
		chatted((m.tag("login").isEmpty() ? m.nick : m.tag("login")).toLower(), m.tag("display-name"));
	} else if (cmd == "USERNOTICE") { // subs, gifts, raids, announcements
		if (hidden(m, m.tag("login")))
			return;
		QString id = m.tag("msg-id");
		QString notice = !m.tag("system-msg").isEmpty() ? m.tag("system-msg")
				 : id == "announcement"           ? "Announcement"
				 : id == "viewermilestone"        ? "Watch streak"
								  : "";
		if (!notice.isEmpty() || !m.text.isEmpty())
			add(build(m, notice));
		if (!m.text.isEmpty())
			heard(m);
	} else if (cmd == "ROOMSTATE") {
		if (!kick && !m.tag("room-id").isEmpty() && room_id.isEmpty())
			set_room(m.tag("room-id"));
		for (const char *k : {"emote-only", "followers-only", "r9k", "slow", "subs-only"})
			if (m.has(k))
				(kick ? kick_modes : room_modes)[k] = m.tag(k);
		paint_modes();
	} else if (cmd == "CLEARMSG") {
		QString id = m.tag("target-msg-id");
		if (!id.isEmpty())
			strike([id](const Line &l) { return l.id == id; });
	} else if (cmd == "CLEARCHAT") {
		QString uid = m.tag("target-user-id");
		if (!uid.isEmpty())
			strike([uid](const Line &l) { return l.uid == uid; });
		if (!kick && mod_feed && !m.has("historical"))
			return; // channel.moderate says it, with who did it
		qint64 s = m.tag("ban-duration").toLongLong();
		QString by = m.tag("moderator").isEmpty() ? QString() : " by " + m.tag("moderator");
		add(sys(uid.isEmpty() ? "Chat was cleared by a moderator"
				      : m.text + (s ? " was timed out for " + dur(s) : QString(" was banned")) + by,
			m.platform));
	} else if (cmd == "UNBAN") { // Kick
		add(sys((m.tag("moderator").isEmpty() ? QString("A moderator") : m.tag("moderator")) + " unbanned " +
				(m.text.isEmpty() ? QString("someone") : m.text),
			"kick"));
	} else if (cmd == "REDEEM") { // Kick: a channel-point reward
		if (hidden(m, m.tag("login")))
			return;
		Msg x = m;
		x.cmd = "PRIVMSG";
		x.nick = m.tag("login");
		auto l = build(x, m.tag("display-name") + " redeemed " +
					  (m.tag("reward-title").isEmpty() ? QString("a reward") : m.tag("reward-title")));
		l->edge = REDEEM;
		l->edge_w = 4;
		add(l);
		if (!m.text.isEmpty())
			heard(m);
	} else if (cmd == "KICKS") { // Kick: a Kicks gift, maybe with a message
		int n = m.tag("kicks").toInt();
		Msg x = m;
		x.cmd = "PRIVMSG";
		x.nick = m.tag("login");
		add(build(x, QString("%1 sent %2 Kick%3%4")
				     .arg(m.tag("display-name"))
				     .arg(n)
				     .arg(n == 1 ? "" : "s")
				     .arg(m.tag("gift-name").isEmpty() ? QString() : " (" + m.tag("gift-name") + ")")));
	} else if (cmd == "NOTICE") {
		if (!m.text.isEmpty() && !mod_feed)
			add(sys(m.text, "twitch"));
	}
}

void Session::set_room(const QString &id)
{
	room_id = id;
	load_room(id);
	eventsub();
	poll_live();
}

// badges, cheermotes, reward names, 3rd-party emotes: once
void Session::load_room(const QString &id)
{
	if (room_state)
		return;
	room_state = 1;
	auto finish = guard([this] {
		room_state = 2;
		auto w = std::move(room_waiters);
		room_waiters.clear();
		for (auto &f : w)
			f();
		ui->view->relayout(); // (badges and emotes for lines already shown don't come back; sizes might)
	});
	auto third = guard([this, id, finish] {
		if (!S.value("thirdPartyEmotes").toBool(true) || testing) {
			finish();
			return;
		}
		struct Got {
			QJsonObject stvG, stvC, btC;
			QJsonArray btG, ffz;
		};
		auto got = std::make_shared<Got>();
		auto j = std::make_shared<Join>(Join{5, nullptr});
		j->done = guard([this, got, finish] {
			QString sc = QString::number(scale);
			for (auto v : got->ffz) {
				QJsonObject e = v.toObject(), im = e.value("images").toObject();
				QString u = im.value(sc + "x").toString();
				extra.insert(e.value("code").toString(), u.isEmpty() ? im.value("1x").toString() : u);
			}
			QJsonArray bt = got->btG;
			for (auto v : got->btC.value("channelEmotes").toArray())
				bt.append(v);
			for (auto v : got->btC.value("sharedEmotes").toArray())
				bt.append(v);
			for (auto v : bt) {
				QJsonObject e = v.toObject();
				extra.insert(e.value("code").toString(),
					     QString("https://cdn.betterttv.net/emote/%1/%2%3x.webp")
						     .arg(e.value("id").toString(),
							  e.value("animated").toBool() && !animated ? "static/" : "", sc));
			}
			QJsonArray stv = got->stvG.value("emotes").toArray();
			for (auto v : got->stvC.value("emote_set").toObject().value("emotes").toArray())
				stv.append(v);
			for (auto v : stv) {
				QJsonObject e = v.toObject(), data = e.value("data").toObject(), host = data.value("host").toObject();
				if (host.isEmpty())
					continue;
				extra.insert(e.value("name").toString(),
					     QString("https:%1/%2x%3.webp")
						     .arg(host.value("url").toString(), sc,
							  data.value("animated").toBool() && !animated ? "_static" : ""));
			}
			finish();
		});
		auto getj = [this, j](const std::string &url, std::function<void(const std::string &)> put) {
			get(url, guard([j, put](HttpResult r) {
				    if (r.ok())
					    put(r.body);
				    j->one();
			    }));
		};
		std::string sid = id.toStdString();
		getj("https://7tv.io/v3/emote-sets/global", [got](const std::string &b) { got->stvG = jobj(b); });
		getj("https://7tv.io/v3/users/twitch/" + sid, [got](const std::string &b) { got->stvC = jobj(b); });
		getj("https://api.betterttv.net/3/cached/emotes/global",
		     [got](const std::string &b) { got->btG = QJsonDocument::fromJson(QByteArray::fromStdString(b)).array(); });
		getj("https://api.betterttv.net/3/cached/users/twitch/" + sid, [got](const std::string &b) { got->btC = jobj(b); });
		getj("https://api.betterttv.net/3/cached/frankerfacez/users/twitch/" + sid,
		     [got](const std::string &b) { got->ffz = QJsonDocument::fromJson(QByteArray::fromStdString(b)).array(); });
	});
	if (testing) {
		third();
		return;
	}
	auto got = std::make_shared<std::vector<QJsonObject>>(4);
	auto j = std::make_shared<Join>(Join{4, nullptr});
	j->done = guard([this, got, third] {
		for (int k = 0; k < 2; k++)
			for (auto set : (*got)[k].value("data").toArray()) {
				QJsonObject so = set.toObject();
				for (auto v : so.value("versions").toArray()) {
					QJsonObject vo = v.toObject();
					badges.insert(so.value("set_id").toString() + "/" + vo.value("id").toString(),
						      {vo.value(scale > 1 ? "image_url_2x" : "image_url_1x").toString(),
						       vo.value("title").toString()});
				}
			}
		for (auto c : (*got)[2].value("data").toArray()) {
			QJsonObject co = c.toObject();
			QVector<Tier> tiers;
			for (auto t : co.value("tiers").toArray()) {
				QJsonObject to = t.toObject();
				Tier x;
				x.min = to.value("min_bits").toInt();
				x.color = QColor(to.value("color").toString());
				x.url = to.value("images").toObject().value("dark").toObject().value(animated ? "animated" : "static")
						.toObject()
						.value(QString::number(scale))
						.toString();
				tiers.push_back(x);
			}
			std::sort(tiers.begin(), tiers.end(), [](const Tier &a, const Tier &b) { return a.min > b.min; });
			cheers.insert(co.value("prefix").toString().toLower(), tiers);
		}
		for (auto r : (*got)[3].value("data").toArray())
			rewards.insert(r.toObject().value("id").toString(), r.toObject().value("title").toString());
		third();
	});
	const QString paths[4] = {"chat/badges/global", "chat/badges?broadcaster_id=" + id,
				  "bits/cheermotes?broadcaster_id=" + id,
				  "channel_points/custom_rewards?broadcaster_id=" + id};
	for (int k = 0; k < 4; k++)
		mod->call("GET", paths[k], guard([got, j, k](Answer a) {
				  (*got)[k] = a.json;
				  j->one();
			  }));
}

// Users looked up by id (avatar, account age), once each
void Session::user_info(const QString &id, std::function<void(const UserInfo &)> done)
{
	auto p = users.value(id);
	if (!p) {
		p = std::make_shared<Pending>();
		users.insert(id, p);
		if (testing) {
			p->ready = true;
			p->info.created = now_ms() - 400LL * 86400000;
		} else {
			mod->call("GET", "users?id=" + enc(id), guard([p](Answer a) {
					  QJsonObject u = a.json.value("data").toArray().at(0).toObject();
					  p->info.created = iso_ms(u.value("created_at").toString());
					  p->info.avatar = u.value("profile_image_url").toString();
					  p->ready = true;
					  auto w = std::move(p->waiters);
					  for (auto &f : w)
						  f(p->info);
				  }));
		}
	}
	if (p->ready)
		done(p->info);
	else
		p->waiters.push_back(std::move(done));
}

// --- the chat sound: the first message after quiet (or every one), only on the monitoring device
void Session::heard(const Msg &m)
{
	QString login = (m.tag("login").isEmpty() ? m.nick : m.tag("login")).toLower();
	if (login.isEmpty() || BOTS.contains(login))
		return;
	qint64 at = chat_live ? now_ms() : m.tag("tmi-sent-ts").toLongLong();
	if (!chat_live && !at)
		at = m.tag("rm-received-ts").toLongLong();
	// Waiting for OBSPETS' Auto mod: a chat line it checks counts once it's left (or no answer came in
	// time), and never when it's deleted, so spam neither chimes nor resets After Quiet's quiet. Only
	// chat lines: Auto mod never sees subs' messages, redemptions or Twitch's AutoMod holds.
	QString id = m.tag("id");
	if (chat_live && snd_automod && snd_mode != "off" && m.cmd == "PRIVMSG" && !id.isEmpty() &&
	    am::checks(m.platform, m.kick() ? kick_channel : channel)) {
		QByteArray who = login.toUtf8();
		am::wait(id, guard([this, at, who](am::Verdict v) {
			if (v == am::Verdict::Deleted)
				st::info("Chat+: no chat sound for %s's message: OBSPETS' Auto mod deleted it", who.constData());
			else if (heard_at(at))
				st::info("Chat+: the chat sound waited %lld ms for OBSPETS' Auto mod%s", (long long)(now_ms() - at),
					 v == am::Verdict::NoAnswer ? " (it didn't answer in time)" : "");
		}));
		return;
	}
	heard_at(at);
}

bool Session::heard_at(qint64 at)
{
	// your own messages chime too (by request), so a test message or a mod-account line is heard.
	// Every Message's 3 s are counted from the last chime, so lines Auto mod lets through together
	// chime once.
	qint64 now = now_ms();
	bool chimes = chat_live && snd_mode != "off" && snd_vol > 0 &&
		      (snd_mode == "all" ? now - last_chime >= 3000 : at - last_chat >= (qint64)snd_quiet * 1000);
	if (chimes) {
		last_chime = now;
		chime();
	}
	last_chat = std::max(last_chat, at);
	return chimes;
}

void Session::chime()
{
	bool ok = st::play_chime(snd_file.toStdString(), snd_vol);
	ui->menu.sndnote->setText(ok ? "" : "That sound is missing from the plugin.");
	ui->menu.sndnote->setVisible(!ok);
}

void Session::conn_status(const QString &p, bool connected)
{
	if (connected)
		down.remove(p);
	else
		down.insert(p);
	QStringList names;
	for (const QString &x : down)
		names << pname(x);
	names.sort();
	ui->status->setText("Reconnecting to " + (multi ? names.join(" and ") + " " : QString()) + "chat…");
	ui->status->setVisible(!down.isEmpty());
	ui->place();
	if (connected) {
		QString name = p == "kick" ? (kick_info ? kick_info->name : kick_channel) : channel;
		add(sys(joined.value(p) ? "Reconnected" + (multi ? " to " + pname(p) : QString())
					: "Welcome to " + name + "'s " + (multi ? pname(p) + " " : QString()) + "chat room!"));
		joined[p] = true;
	}
}

// The last messages from before (recent-messages.robotty.de keeps 24 h of a channel)
void Session::recent(std::function<void(QVector<Msg>)> done)
{
	if (!S.value("history").toBool(true) || testing) {
		done({});
		return;
	}
	get("https://recent-messages.robotty.de/api/v2/recent-messages/" + enc(channel).toStdString() +
		    "?limit=" + std::to_string(MAX),
	    [done](HttpResult r) {
		    QVector<Msg> out;
		    for (auto v : jobj(r.body).value("messages").toArray())
			    out.push_back(irc_parse(v.toString()));
		    done(out);
	    },
	    4);
}

// Kick: 7TV emotes for the channel (Kick's own come inside each message), once
void Session::load_kick(std::function<void()> done)
{
	if (!S.value("thirdPartyEmotes").toBool(true) || !kick_info || !kick_info->user_id) {
		done();
		return;
	}
	auto got = std::make_shared<std::vector<QJsonObject>>(2);
	auto j = std::make_shared<Join>(Join{2, nullptr});
	j->done = guard([this, got, done] {
		QJsonArray all = (*got)[0].value("emotes").toArray();
		for (auto v : (*got)[1].value("emote_set").toObject().value("emotes").toArray())
			all.append(v);
		for (auto v : all) {
			QJsonObject e = v.toObject(), data = e.value("data").toObject(), host = data.value("host").toObject();
			QString name = e.value("name").toString();
			if (host.isEmpty() || extra.contains(name))
				continue;
			extra.insert(name, QString("https:%1/%2x%3.webp")
						   .arg(host.value("url").toString(), QString::number(scale),
							data.value("animated").toBool() && !animated ? "_static" : ""));
		}
		done();
	});
	get("https://7tv.io/v3/emote-sets/global", guard([got, j](HttpResult r) {
		    (*got)[0] = jobj(r.body);
		    j->one();
	    }));
	get("https://7tv.io/v3/users/kick/" + std::to_string(kick_info->user_id), guard([got, j](HttpResult r) {
		    (*got)[1] = jobj(r.body);
		    j->one();
	    }));
}

// --- Viewers and uptime (a setting): asks once a minute, not while the dock is hidden
void Session::poll_live()
{
	if (!S.value("liveStats").toBool(false))
		return;
	if (!live_t->isActive())
		live_t->start();
	if (!ui->w->isVisible())
		return;
	live_polled = now_ms();
	if (testing) {
		live_now["twitch"] = {123, now_ms() - 83 * 60000};
		if (kick_on)
			live_now["kick"] = {45, now_ms() - 80 * 60000};
		paint_live();
		return;
	}
	if (twitch_on && !room_id.isEmpty() && mod->has_login())
		mod->call("GET", "streams?user_id=" + room_id, guard([this](Answer a) {
				  QJsonObject s = a.json.value("data").toArray().at(0).toObject();
				  if (s.isEmpty())
					  live_now.erase("twitch");
				  else
					  live_now["twitch"] = {s.value("viewer_count").toInt(),
								iso_ms(s.value("started_at").toString())};
				  paint_live();
			  }));
	if (kick_on)
		get("https://kick.com/api/v2/channels/" + enc(kick_channel).toStdString(), guard([this](HttpResult r) {
			    QJsonObject ls = jobj(r.body).value("livestream").toObject();
			    if (ls.isEmpty()) {
				    live_now.erase("kick");
			    } else {
				    QString t = ls.value("start_time").toString();
				    if (t.isEmpty())
					    t = ls.value("created_at").toString();
				    if (!t.contains('T'))
					    t.replace(' ', 'T');
				    if (!t.endsWith('Z') && !QRegularExpression("[+-]\\d\\d:?\\d\\d$").match(t).hasMatch())
					    t += 'Z';
				    qint64 since = iso_ms(t);
				    live_now["kick"] = {ls.value("viewer_count").toInt(), since ? since : now_ms()};
			    }
			    paint_live();
		    }));
}

void Session::paint_live()
{
	QStringList parts;
	for (const char *p : {"twitch", "kick"}) {
		auto it = live_now.find(p);
		if (it == live_now.end())
			continue;
		qint64 m = std::max<qint64>(0, (now_ms() - it->second.since) / 60000);
		QString up = m >= 60 ? QString("%1h %2m").arg(m / 60).arg(m % 60) : QString("%1m").arg(m);
		parts << QString("<span style=\"color:#e5484d\">●</span> %1<b style=\"color:#efeff1\">%2</b> watching · live %3")
				 .arg(multi ? pname(p) + " " : QString(), thousands(it->second.viewers), up);
	}
	ui->live->setText(parts.join("&nbsp;&nbsp;&nbsp;&nbsp;"));
	ui->live->setVisible(!parts.isEmpty());
}

// --- Chat modes: a strip when any is on; the gear button (or the strip) opens the switches
static QStringList mode_list(const QHash<QString, QString> &s)
{
	QStringList on;
	if (s.value("slow").toInt() > 0)
		on << "<b>Slow</b> " + dur(s.value("slow").toInt());
	if (s.contains("followers-only") && s.value("followers-only").toInt() >= 0)
		on << "<b>Followers-only</b>" +
			      (s.value("followers-only").toInt() ? " " + dur(s.value("followers-only").toLongLong() * 60) : QString());
	if (s.value("subs-only") == "1")
		on << "<b>Sub-only</b>";
	if (s.value("emote-only") == "1")
		on << "<b>Emote-only</b>";
	if (s.value("r9k") == "1")
		on << "<b>Unique chat</b>";
	return on;
}

void Session::paint_modes()
{
	QStringList tw = mode_list(room_modes), kk = mode_list(kick_modes), on;
	if (multi) {
		if (!tw.isEmpty())
			on << "Twitch: " + tw.join(" · ");
		if (!kk.isEmpty())
			on << "Kick: " + kk.join(" · ");
	} else {
		on = tw + kk;
	}
	ui->modes->setText(on.join(multi ? " &nbsp;|&nbsp; " : " · "));
	ui->modes->setVisible(!on.isEmpty());
	paint_menu();
}

void Session::set_modes(const QJsonObject &body, std::function<void(QString)> done)
{
	if (testing) { // play what Twitch would send back
		Msg m;
		m.cmd = "ROOMSTATE";
		QString k = body.keys().value(0);
		bool v = body.value(k).toBool();
		if (k == "emote_mode")
			m.set("emote-only", v ? "1" : "0");
		else if (k == "subscriber_mode")
			m.set("subs-only", v ? "1" : "0");
		else if (k == "unique_chat_mode")
			m.set("r9k", v ? "1" : "0");
		else if (k == "slow_mode")
			m.set("slow", QString::number(body.value("slow_mode_wait_time").toInt()));
		else if (k == "follower_mode")
			m.set("followers-only", v ? QString::number(body.value("follower_mode_duration").toInt()) : "-1");
		on_message(m);
		done({});
		return;
	}
	mod->who(guard([this, body, done](const Me *me) {
		if (!me) {
			done(NO_LOGIN[TW]);
			return;
		}
		mod->call("PATCH", "chat/settings?broadcaster_id=" + room_id + "&moderator_id=" + me->id, body,
			  guard([done](Answer a) {
				  static const QRegularExpression re("scope|permission|401|403", QRegularExpression::CaseInsensitiveOption);
				  done(a.ok() ? QString()
				       : re.match(a.error).hasMatch()
					       ? QString("The Twitch sign-in can't change modes: ") + SIGN_IN_AGAIN[TW]
					       : a.error);
			  }));
	}));
}

// ------------------------------------------------------------------ EventSub

namespace {
// Chat+'s own: AutoMod, mod actions (with who), redemptions and unban requests
struct CoreSub {
	const char *type, *version, *what;
	bool mc;
};
const CoreSub CORE_SUBS[] = {{"automod.message.hold", "2", "AutoMod", true},
			     {"automod.message.update", "2", "AutoMod", true},
			     {"channel.moderate", "2", "mod actions", true},
			     {"channel.channel_points_custom_reward_redemption.add", "1", "redemptions", false},
			     {"channel.unban_request.create", "1", "unban requests", true}};

const CoreSub *core_sub(const QString &type)
{
	for (const CoreSub &s : CORE_SUBS)
		if (type == s.type)
			return &s;
	return nullptr;
}

// "AutoMod, mod actions and redemptions"
QString what_of(const QSet<QString> &types)
{
	QStringList out;
	for (const CoreSub &s : CORE_SUBS)
		if (types.contains(s.type) && !out.contains(s.what))
			out.push_back(s.what);
	if (out.size() < 2)
		return out.join("");
	QString last = out.takeLast();
	return out.join(", ") + " and " + last;
}
} // namespace

// On the Twitch events socket Sintools shares (overlay/events.hpp), once the sign-in is known
void Session::eventsub()
{
	if (testing || !mod->has_login())
		return;
	if (es_on) {
		es_subscribe();
		return;
	}
	es_on = true;
	mod->who(guard([this](const Me *me) {
		if (me)
			es_subscribe();
	}));
}

// Chat+'s subscriptions: its own, and the activity feed's while the feed is on. Nothing is said while
// they come on, or when Twitch refuses them for a moment and they come on by themselves; only when
// they're still not on after 5 minutes, and then when they are.
void Session::es_subscribe()
{
	const Me *me = mod->me();
	if (!es_on || !me || testing || room_id.isEmpty())
		return;
	if (!es) {
		es = std::make_shared<ov::EsLink>();
		es->on_event = [this](const QString &type, const QJsonObject &ev) { on_event(type, ev); };
		es->on_state = [this](const ov::EsSub &sub, ov::EsState st, const QString &error) {
			es_state(sub.type, st, error);
		};
	}
	if (es_room != room_id) {
		es_room = room_id;
		es_in.clear();
		es_out.clear();
		es_off.clear();
		mod_feed = false;
	}
	QJsonObject mc{{"broadcaster_user_id", room_id}, {"moderator_user_id", me->id}};
	std::vector<ov::EsSub> subs;
	for (const CoreSub &s : CORE_SUBS) {
		subs.push_back({s.type, s.version, s.mc ? mc : QJsonObject{{"broadcaster_user_id", room_id}}});
		if (!es_in.contains(s.type) && !es_off.contains(s.type))
			es_out.insert(s.type);
	}
	if (activity) {
		struct ActSub {
			const char *kind, *type, *version, *scope;
			bool mod_id;
		};
		static const ActSub ACT_SUBS[] = {
			{"follow", "channel.follow", "2", "moderator:read:followers", true},
			{"hype", "channel.hype_train.begin", "2", "channel:read:hype_train", false},
			{"hype", "channel.hype_train.progress", "2", "channel:read:hype_train", false},
			{"hype", "channel.hype_train.end", "2", "channel:read:hype_train", false},
			{"power", "channel.bits.use", "1", "bits:read", false},
			{"unlock", "channel.channel_points_automatic_reward_redemption.add", "2", "channel:read:redemptions", false},
			{"charity", "channel.charity_campaign.donate", "1", "channel:read:charity", false},
			{"shoutout", "channel.shoutout.receive", "1", "moderator:read:shoutouts", true},
		};
		QStringList off;
		for (const ActSub &s : ACT_SUBS) {
			if (!act_kinds.contains(s.kind))
				continue;
			if (!me->scopes.isEmpty() && !me->scopes.contains(s.scope)) {
				off.push_back(QString(s.type) + " (" + s.scope + ")");
				continue;
			}
			QJsonObject cond{{"broadcaster_user_id", room_id}};
			if (s.mod_id)
				cond["moderator_user_id"] = me->id;
			subs.push_back({s.type, s.version, cond});
		}
		if (!off.isEmpty() && !act_warned) {
			act_warned = true;
			st::info("Chat+: activity feed without %s. To get them: %s", off.join(", ").toUtf8().constData(),
				 SIGN_IN_AGAIN[TW]);
		}
	}
	ov::es_want(es, subs);
	es_watch();
}

void Session::es_state(const QString &type, ov::EsState st, const QString &error)
{
	if (type == "channel.moderate")
		mod_feed = st == ov::EsState::On;
	if (!core_sub(type)) {
		if (st == ov::EsState::Off && !act_warned) {
			act_warned = true;
			st::info("Chat+: activity feed without %s: %s", type.toUtf8().constData(), error.toUtf8().constData());
		}
		return;
	}
	es_in.remove(type);
	es_off.remove(type);
	es_out.remove(type);
	if (st == ov::EsState::On)
		es_in.insert(type);
	else if (st == ov::EsState::Off)
		es_off.insert(type);
	else
		es_out.insert(type);
	if (st == ov::EsState::Off && !es_told) {
		// (a moment later: the others' answers too, in one line)
		es_told = true;
		after(1500, [this] {
			if (!es_off.isEmpty())
				add(sys("Some of Chat+ is off (" + what_of(es_off) + "): " + SIGN_IN_AGAIN[TW]));
		});
	}
	es_watch();
}

// Chat+'s own not on yet: said after 5 minutes, and once they're all on again, that too
void Session::es_watch()
{
	if (!es_out.isEmpty()) {
		if (!es_slow->isActive() && !es_for_now)
			es_slow->start(5 * 60 * 1000);
		return;
	}
	es_slow->stop();
	if (es_for_now) {
		es_for_now = false;
		add(sys("Chat+ is connected to Twitch again."));
	}
}

void Session::on_event(const QString &type, const QJsonObject &ev)
{
	auto m_from = [](const QJsonObject &e, const QString &text) {
		Msg m;
		m.cmd = "PRIVMSG";
		m.nick = e.value("user_login").toString();
		m.text = text;
		m.set("display-name", e.value("user_name").toString());
		m.set("login", e.value("user_login").toString());
		m.set("user-id", e.value("user_id").toString());
		return m;
	};
	if (type == "automod.message.hold") {
		Msg h;
		h.nick = ev.value("user_login").toString();
		heard(h);
		add(held_line(ev));
		return;
	}
	if (type == "automod.message.update") {
		QString id = ev.value("message_id").toString();
		ui->view->for_each([&](Line &l) {
			if (l.kind == Line::Held && l.held_id == id && l.held_state < 2)
				held_done(l, ev.value("status").toString(), ev.value("moderator_user_name").toString());
		});
		return;
	}
	if (type == "channel.channel_points_custom_reward_redemption.add") {
		QJsonObject r = ev.value("reward").toObject();
		rewards.insert(r.value("id").toString(), r.value("title").toString());
		if (!ev.value("user_input").toString().isEmpty())
			return; // it comes over chat too, with the message
		auto l = build(m_from(ev, ""), ev.value("user_name").toString() + " redeemed " + r.value("title").toString());
		l->edge = REDEEM;
		l->edge_w = 4;
		add(l);
		return;
	}
	if (type == "channel.moderate") {
		add(sys(moderation(ev), "twitch"));
		return;
	}
	if (type == "channel.unban_request.create") { // their card has Unban
		auto l = build(m_from(ev, ev.value("text").toString()), ev.value("user_name").toString() + " asked to be unbanned");
		l->edge = RET_LAB;
		l->id.clear();
		add(l);
		return;
	}
	if (auto l = activity_line(type, ev))
		add(l);
}

// The activity feed's events as lines (null: not shown). Cheers, Gigantify, message effects,
// highlighted messages, subs and raids come over chat, so they aren't repeated here.
LineP Session::activity_line(const QString &type, const QJsonObject &ev)
{
	auto on = [this](const char *k) { return activity && act_kinds.contains(k); };
	QJsonObject viewer{{"id", ev.value("user_id")}, {"login", ev.value("user_login")}, {"name", ev.value("user_name")}};
	auto text = [](const QString &t) {
		Run r;
		r.text = t;
		return r;
	};
	auto emote = [this](const QJsonObject &e) {
		Run r;
		r.kind = Run::Img;
		r.url = QString("https://static-cdn.jtvnw.net/emoticons/v2/%1/%2/dark/%3.0")
				.arg(e.value("id").toString(), animated ? "default" : "static")
				.arg(scale);
		r.text = e.value("name").toString().isEmpty() ? "emote" : e.value("name").toString();
		r.h = 20;
		return r;
	};
	if (type == "channel.follow") {
		QString uid = ev.value("user_id").toString();
		if (!on("follow") || followed.contains(uid))
			return nullptr;
		followed.insert(uid);
		return act_line("follow", "twitch", &viewer, {}, {});
	}
	if (type.startsWith("channel.hype_train.")) {
		if (!on("hype"))
			return nullptr;
		QString phase = type.mid(19);
		int level = std::max(1, ev.value("level").toInt());
		QString id = ev.value("id").toString();
		if (phase == "progress" && id == hype_id && level <= hype_level)
			return nullptr; // only level-ups
		if (phase == "end") {
			hype_id.clear();
			hype_level = 0;
		} else {
			hype_id = id;
			hype_level = level;
		}
		QStringList sort;
		QString t = ev.value("type").toString();
		if (t == "golden_kappa")
			sort << "Golden Kappa";
		else if (t == "treasure")
			sort << "Treasure";
		else if (t == "mythic")
			sort << "Mythic";
		if (ev.value("is_shared_train").toBool())
			sort << "shared";
		QString what = (sort.isEmpty() ? QString() : sort.join(", ") + " · ") +
			       (phase == "begin" ? "started" : phase == "progress" ? "reached" : "ended at");
		if (phase != "end")
			return act_line("hype", "twitch", nullptr, {text(what)}, "level " + QString::number(level));
		// ended: the level it got to, and who gave the most
		QJsonObject top;
		for (auto c : ev.value("top_contributions").toArray())
			if (top.isEmpty() || c.toObject().value("total").toDouble() > top.value("total").toDouble())
				top = c.toObject();
		return act_line("hype", "twitch", nullptr,
				{text(what + " level " + QString::number(level) +
				      (top.isEmpty() ? QString() : " · top: " + top.value("user_name").toString()))},
				top.value("type").toString() == "bits" ? many((qint64)top.value("total").toDouble(), "bit") : QString());
	}
	if (type == "channel.bits.use") {
		QJsonObject p = ev.value("power_up").toObject();
		QString what = ev.value("type").toString() == "custom_power_up"
				       ? (ev.value("custom_power_up").toObject().value("title").toString().isEmpty()
						  ? QString("a custom power-up")
						  : ev.value("custom_power_up").toObject().value("title").toString())
			       : p.value("type").toString() == "celebration" ? "On-screen Celebration"
									      : "";
		if (!on("power") || what.isEmpty())
			return nullptr; // cheers, Gigantify and message effects show in chat
		QVector<Run> w{text(what + (p.value("emote").toObject().contains("id") ? " " : ""))};
		if (p.value("emote").toObject().contains("id"))
			w.push_back(emote(p.value("emote").toObject()));
		return act_line("power", "twitch", &viewer, w, many(ev.value("bits").toInt(), "bit"));
	}
	if (type == "channel.channel_points_automatic_reward_redemption.add") {
		QJsonObject r = ev.value("reward").toObject();
		QString rt = r.value("type").toString();
		QString what = rt == "random_sub_emote_unlock"            ? "unlocked a random emote"
			       : rt == "chosen_sub_emote_unlock"          ? "unlocked"
			       : rt == "chosen_modified_sub_emote_unlock" ? "unlocked a modified"
			       : rt == "single_message_bypass_sub_mode"   ? "chatted in sub-only mode"
									  : "";
		if (!on("unlock") || what.isEmpty())
			return nullptr; // highlighted messages show in chat
		QVector<Run> w{text(what + (r.value("emote").toObject().contains("id") ? " " : ""))};
		if (r.value("emote").toObject().contains("id"))
			w.push_back(emote(r.value("emote").toObject()));
		int pts = r.contains("channel_points") ? r.value("channel_points").toInt() : r.value("cost").toInt();
		return act_line("unlock", "twitch", &viewer, w, many(pts, "point"),
				rt == "single_message_bypass_sub_mode" ? "Points" : "");
	}
	if (type == "channel.charity_campaign.donate") {
		if (!on("charity"))
			return nullptr;
		QJsonObject a = ev.value("amount").toObject();
		double n = a.value("value").toDouble() / std::pow(10.0, a.value("decimal_places").toInt());
		QString cur = a.value("currency").toString();
		QString sym = cur.isEmpty() || cur == "USD" ? "$" : cur == "EUR" ? "€" : cur == "GBP" ? "£" : cur + " ";
		QString money = QLocale().toCurrencyString(n, sym);
		QString cn = ev.value("charity_name").toString();
		return act_line("charity", "twitch", &viewer, cn.isEmpty() ? QVector<Run>{} : QVector<Run>{text("for " + cn)}, money);
	}
	if (type == "channel.shoutout.receive") {
		if (!on("shoutout"))
			return nullptr;
		QJsonObject from{{"id", ev.value("from_broadcaster_user_id")},
				 {"login", ev.value("from_broadcaster_user_login")},
				 {"name", ev.value("from_broadcaster_user_name")}};
		return act_line("shoutout", "twitch", &from, {text("shouted you out")},
				many(ev.value("viewer_count").toInt(), "viewer"));
	}
	return nullptr;
}

QString Session::moderation(const QJsonObject &ev)
{
	QString by = ev.value("moderator_user_name").toString();
	if (by.isEmpty())
		by = "A moderator";
	QString a = ev.value("action").toString();
	QJsonObject o = ev.value(a).toObject();
	QString who = o.value("user_name").toString();
	if (who.isEmpty())
		who = o.value("user_login").toString();
	if (who.isEmpty())
		who = "someone";
	QString why = o.value("reason").toString().isEmpty() ? QString() : ": " + o.value("reason").toString();
	QString shared = a.startsWith("shared_chat_") ? " (shared chat)" : "";
	QString k = a;
	k.remove(QRegularExpression("^shared_chat_"));
	if (k == "ban")
		return who + " was banned by " + by + shared + why;
	if (k == "timeout") {
		qint64 left = std::max<qint64>(1, std::llround((iso_ms(o.value("expires_at").toString()) - now_ms()) / 1000.0));
		return who + " was timed out for " + dur(left) + " by " + by + shared + why;
	}
	if (k == "unban")
		return by + " unbanned " + who + shared;
	if (k == "untimeout")
		return by + " removed " + who + "'s timeout" + shared;
	if (k == "delete") {
		QString id = o.value("message_id").toString();
		if (!id.isEmpty())
			strike([id](const Line &l) { return l.id == id; }, by);
		return by + " deleted a message from " + who + shared;
	}
	if (k == "clear")
		return by + " cleared chat";
	if (k == "emoteonly")
		return by + " turned on emote-only mode";
	if (k == "emoteonlyoff")
		return by + " turned off emote-only mode";
	if (k == "followers") {
		int fm = o.value("follow_duration_minutes").toInt();
		return by + " turned on followers-only mode" + (fm ? " (" + dur(fm * 60LL) + ")" : QString());
	}
	if (k == "followersoff")
		return by + " turned off followers-only mode";
	if (k == "slow")
		return by + " turned on slow mode (" + dur(o.value("wait_time_seconds").toInt()) + ")";
	if (k == "slowoff")
		return by + " turned off slow mode";
	if (k == "subscribers")
		return by + " turned on sub-only mode";
	if (k == "subscribersoff")
		return by + " turned off sub-only mode";
	if (k == "uniquechat")
		return by + " turned on unique chat";
	if (k == "uniquechatoff")
		return by + " turned off unique chat";
	if (k == "warn")
		return by + " warned " + who + why;
	if (k == "mod")
		return by + " made " + who + " a moderator";
	if (k == "unmod")
		return by + " removed " + who + " as a moderator";
	if (k == "vip")
		return by + " made " + who + " a VIP";
	if (k == "unvip")
		return by + " removed " + who + " as a VIP";
	if (k == "raid")
		return by + " started a raid to " + who;
	if (k == "unraid")
		return by + " canceled the raid to " + who;
	if (k == "unban_request")
		return by + " " + (o.value("is_approved").toBool() ? "approved" : "denied") + " " + who + "'s unban request";
	if (k == "add_blocked_term" || k == "add_permitted_term" || k == "remove_blocked_term" || k == "remove_permitted_term") {
		QStringList terms;
		for (auto t : ev.value("automod_terms").toObject().value("terms").toArray())
			terms << t.toString();
		return by + " changed AutoMod's terms: " + terms.join(", ");
	}
	return by + ": " + a + (o.value("user_name").toString().isEmpty() ? QString() : " " + o.value("user_name").toString());
}

// AutoMod held a message: show it with Allow / Deny, until someone decides or it expires
LineP Session::held_line(const QJsonObject &ev)
{
	Msg m;
	m.cmd = "PRIVMSG";
	m.nick = ev.value("user_login").toString();
	m.text = ev.value("message").toObject().value("text").toString();
	m.set("display-name", ev.value("user_name").toString());
	m.set("login", ev.value("user_login").toString());
	m.set("user-id", ev.value("user_id").toString());
	auto l = build(m);
	l->kind = Line::Held;
	l->clickable = false;
	l->held_id = ev.value("message_id").toString();
	l->id.clear();
	l->edge = HELD;
	l->edge_w = 4;
	l->bg = rgba(255, 157, 0, .08);
	QJsonObject am = ev.value("automod").toObject();
	QString why = ev.value("reason").toString() == "blocked_term" ? "a blocked term"
		      : !am.isEmpty() ? QString("%1 (level %2)").arg(am.value("category").toString()).arg(am.value("level").toInt())
				      : "";
	l->labels.insert(0, {"AutoMod held this" + (why.isEmpty() ? QString() : ": " + why), HELD_LAB});
	return l;
}

void Session::held_done(Line &l, QString status, const QString &by)
{
	status = status.toLower();
	l.held_state = 2;
	if (!l.labels.isEmpty()) {
		l.labels[0].text = status == "expired" ? "AutoMod held this; nobody decided in time"
					       : QString(status == "approved" ? "Allowed" : "Denied") + " by " +
							 (by.isEmpty() ? QString("a moderator") : by);
		l.labels[0].color = color::MUTED;
	}
	l.edge = color::FAINT;
	l.bg = QColor();
	if (status != "approved")
		l.del = true;
	l.lw = -1;
	ui->view->changed(&l);
}

// ------------------------------------------------------------------ Kick follows

// Kick's chat socket doesn't say who followed: sindruid.com takes Kick's follow webhooks, and this asks
// for the new ones every 10 s with the Kick login, while the activity feed shows follows. Only for
// the login's own channel.
void Session::poll_kick_follows()
{
	kmod->who(guard([this](const Me *who) {
		auto slug = [](QString s) { return s.toLower().replace('_', '-'); };
		if (who && slug(who->login) == slug(kick_channel))
			kf_tick();
	}));
}

void Session::kf_tell(const QString &msg)
{
	if (msg == kf_said)
		return;
	kf_said = msg;
	if (!msg.isEmpty())
		add(sys(msg, "kick"));
}

void Session::kf_tick()
{
	auto again = [this](int ms) { after(ms, [this] { kf_tick(); }); };
	if (!(activity && act_kinds.contains("follow"))) {
		kf_has_cursor = false; // (turned on again later: from then on, not what came meanwhile)
		again(10000);
		return;
	}
	kmod->token(guard([this, again](QString tok) {
		QString hint = QString(SIGN_IN_AGAIN[KK]);
		hint[0] = hint[0].toUpper();
		if (tok.isEmpty()) {
			kf_tell("Kick follow alerts are off: the Kick sign-in isn't working. " + hint + ".");
			again(300000);
			return;
		}
		std::string url = backend() + "/streamtools/api/kick/follows" +
				  (kf_has_cursor ? "?after=" + enc(kf_cursor).toStdString() : "");
		fetch("GET", url, {"Authorization: Bearer " + tok.toStdString()}, "",
		      guard([this, again, hint](HttpResult r) {
			      QJsonObject j = jobj(r.body);
			      int wait = 10000;
			      if (r.ok()) {
				      if (kf_has_cursor)
					      for (auto f : j.value("follows").toArray())
						      kick_follow(f.toObject());
				      if (j.contains("cursor") && !j.value("cursor").isNull()) {
					      kf_cursor = js(j.value("cursor"));
					      kf_has_cursor = true;
				      }
				      kf_tell(j.value("message").toString());
			      } else if (!r.status || r.status < 500) {
				      kf_tell(!r.status ? "Kick follow alerts are off: the Kick sign-in isn't working. " + hint + "."
					      : j.value("error").toString() == "kick_refused"
						      ? "Kick follow alerts are off: Kick refused the sign-in. " + hint + "."
					      : !j.value("message").toString().isEmpty() ? j.value("message").toString()
											 : "Kick follow alerts are off right now.");
				      wait = 300000;
			      } else {
				      wait = 30000; // (sindruid.com or Kick is down for a moment)
			      }
			      again(wait);
		      }));
	}));
}

void Session::kick_follow(const QJsonObject &f)
{
	QString id = "k" + js(f.value("user_id"));
	if (!(activity && act_kinds.contains("follow")) || followed.contains(id))
		return;
	followed.insert(id);
	QJsonObject who{{"id", id}, {"login", f.value("login")}, {"name", f.value("name")}};
	add(act_line("follow", "kick", &who, {}, {}));
}

// Nothing to show: no sign-in and no channel picked
QStringList Session::on_list() const
{
	QStringList out;
	for (const char *p : {"twitch", "kick", "youtube"})
		if (is_on(p))
			out << p;
	return out;
}

// YouTube's last lines, from whichever plugin reads its chat
void Session::youtube_history(std::function<void(QVector<Msg>)> done)
{
	run_bg(Pool::Api, [done, max = MAX] {
		std::string a = ov::ask_first("youtube_recent");
		post_ui([done, a, max] {
			QJsonArray lines = jobj(a).value("lines").toArray();
			QVector<Msg> out;
			for (int i = std::max(0, (int)lines.size() - max); i < lines.size(); i++) {
				Msg m = yt_msg(lines[i].toObject());
				if (!m.text.isEmpty() || !m.tag("yt-tag").isEmpty())
					out.push_back(m);
			}
			done(out);
		});
	});
}

// What the YouTube reader broadcasts (Sintools' or OBSPETS'): lines, deletions, new subscribers
void Session::youtube(const QString &call, const QJsonObject &a)
{
	if (call == "account_changed") {
		ov::Account ac = ov::account();
		if (yt_wanted && yt_on != !ac.yt_login.empty()) { // YouTube's chat came, or went: start over
			if (!testing)
				QTimer::singleShot(0, ui->w, [w = QPointer<Panel>(ui->w)] {
					if (w)
						w->restart();
				});
			return;
		}
		if (!yt_on || !chat_live || ac.yt_state == yt_said)
			return;
		yt_said = ac.yt_state;
		QString who = QString::fromStdString(ac.yt_name.empty() ? ac.yt_login : ac.yt_name);
		const std::string &s = ac.yt_state;
		QString msg = s == "on_air"        ? "Connected to " + who + "'s YouTube live chat"
			      : s == "looking"     ? "Waiting for " + who + "'s YouTube stream to go live…"
			      : s == "idle"        ? "YouTube chat shows here once " + who + " is live on YouTube"
			      : s == "quota"       ? QString("YouTube chat is paused: today's YouTube allowance is used up")
			      : s == "not_enabled" ? QString("Live streaming isn't turned on for this channel in YouTube Studio")
			      : s == "error"       ? QString("Can't reach YouTube chat right now. Trying again…")
						   : QString();
		if (!msg.isEmpty())
			add(sys(msg, "youtube"));
		return;
	}
	if (!yt_on || !chat_live)
		return;
	if (call == "youtube") {
		for (auto v : a.value("lines").toArray()) {
			QJsonObject o = v.toObject();
			QString id = o.value("id").toString();
			if (!id.isEmpty() && yt_ids.contains(id))
				continue;
			Msg m = yt_msg(o);
			if (m.text.isEmpty() && m.tag("yt-tag").isEmpty())
				continue;
			on_message(m);
		}
	} else if (call == "youtube_gone") {
		QString id = a.value("id").toString(), uid = a.value("uid").toString();
		strike([id, uid](const Line &l) {
			return l.platform == "youtube" && ((!id.isEmpty() && l.id == id) || (!uid.isEmpty() && l.uid == "y" + uid));
		});
	} else if (call == "youtube_follow") {
		if (!(activity && act_kinds.contains("follow")))
			return;
		QString name = yt::plain_name(a.value("user").toString());
		QJsonObject who{{"name", name}, {"login", name.toLower()}, {"id", "y" + a.value("uid").toString()}};
		add(act_line("follow", "youtube", &who, {}, {}, "Subscribed"));
	}
}

void Session::welcome()
{
	ui->welcome->show();
	ui->bar->hide();
	ui->view->hide();
	ui->place();
}

// A ?test=1 line: nothing goes to the platform; Chat+ plays what it would send back
bool Session::fake(const Line &l, const QString &cmd, QHash<QString, QString> ex)
{
	static const QRegularExpression ID("^[0-9a-f-]{36}$", QRegularExpression::CaseInsensitiveOption), UID("^k?\\d{3,}$");
	bool real = ID.match(l.id).hasMatch() && UID.match(l.uid).hasMatch();
	if (real || !testing)
		return false;
	Msg m;
	m.cmd = cmd;
	m.platform = l.platform;
	m.text = l.login;
	m.set("target-msg-id", l.id);
	m.set("target-user-id", l.uid);
	for (auto it = ex.begin(); it != ex.end(); ++it)
		m.tags.insert(it.key(), it.value());
	after(150, [this, m] { on_message(m); });
	return true;
}

} // namespace cp
