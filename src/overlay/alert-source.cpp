// Sintools Alerts (sintools_alerts): alerts on stream, one at a time. The native version of
// sources/alerts/ (see overlay.hpp).
//
//  - Twitch, over chat: subs, resubs, gift subs, gift bombs, raids and cheers.
//  - Twitch, over EventSub with the plugin's Twitch sign-in (the signed-in channel's, whatever
//    channel the source shows): follows, channel-point redemptions, hype trains, power-ups,
//    charity donations and shoutouts (feed.cpp).
//  - Kick, over chat: subs, gifts, hosts, Kicks and channel-point redemptions; its follows through
//    sindruid.com with the plugin's Kick sign-in (feed.cpp).
//  - YouTube, from the YouTube reader (youtube/): Super Chats, Super Stickers, new members and
//    gifted memberships.
//  - Tips from other sites (tips/): Streamlabs, StreamElements, Ko-fi, Buy Me a Coffee, Fourthwall
//    and Throne as tips, Extra Life and Streamlabs Charity as charity.
//
// What each kind says, its sound, picture, voice and smallest amount, and each look's colours,
// size, place and motion, are the settings page's (settings.hpp: alerts_json), the same for every
// source. Each source has its own look (Paper or Onyx), channels, size and test mode.
//
// Each alert is drawn once (paint_alert) as a few layers; the stamp, the wipe and the fades are
// those layers moved and faded on the GPU. The sound and the voice come out of this source itself
// (its own fader in the Audio Mixer), one after the other.
#include "sources.hpp"
#include "alerts.hpp"
#include "audio.hpp"
#include "events.hpp"
#include "gfx.hpp"
#include "paint.hpp"
#include "settings.hpp"
#include "util.hpp"
#include "async.hpp"
#include "tips/tips.hpp"
#include "tts/tts.hpp"
#include "automod.hpp"
#include "tts-spam.hpp"
#include "account.hpp" // (obs-shared/sintools-chat/: the signed-in channels)
#include "youtube/youtube.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <graphics/vec4.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <QBuffer>
#include <QDateTime>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace ov {

namespace {

const char *ID = "sintools_alerts";
const char *OLD_ID = "sindruid_alerts"; // 0.3.0's, when the plugin was Sindruid Tools: still loads, hidden

// ------------------------------------------------------------------ the settings page's settings

struct LookCfg {
	AlertStyle style;
	int anim = 0; // 0 full, 1 fade, 2 none
	double speed = 1;
};

struct EvCfg {
	bool on = true;
	long long min = 0;
	QString text, seal, sound, image;
	double volume = 1, hold = 0;
	bool msg = true, tts = false;
};

struct AlertCfg {
	double hold = 5, gap = .5;
	int queue = 50;
	bool msgs = true, hide_links = true;
	int msg_max = 200;
	QStringList blocked;
	bool sound = true;
	double volume = .64; // (felt loudness: squared)
	bool pet_check = true;
	QString voice;
	double tts_speed = 1; // × normal
	double tts_pitch = 0; // semitones
	int tts_max = 150;
	double tts_volume = .64;
	bool tts_name = true, paused = false;
	bool tts_no_exclaim = true; // "!" isn't given to the voice (tts-spam.hpp)
	bool tts_chat = false;    // chat messages read out too
	bool tts_automod = false; // every voice waits for OBSPETS' Auto mod to leave its text (automod.hpp)
	st::spam::Rules spam;     // chat read out: Skip Chat Spam (tts-spam.hpp)
	QSet<QString> tts_ignore; // chat read out: these chatters never (lowercase names, no "@")
	LookCfg paper, onyx;
	std::map<QString, EvCfg> ev;

	const EvCfg &of(const QString &kind) const
	{
		static const EvCfg none{false};
		auto it = ev.find(kind);
		return it == ev.end() ? none : it->second;
	}
	const LookCfg &look(bool o) const { return o ? onyx : paper; }
};

QColor color_of(const QJsonObject &o, const char *k, const QColor &def)
{
	QColor c(o.value(k).toString());
	return c.isValid() ? c : def;
}

LookCfg read_look(const QJsonObject &o, bool onyx)
{
	LookCfg l;
	AlertStyle d = default_alert_style(onyx);
	l.style = d;
	l.style.accent = color_of(o, "accent", d.accent);
	l.style.text = color_of(o, "text", d.text);
	l.style.bg = color_of(o, "bg", d.bg);
	l.style.scrim = std::clamp(o.value("scrim").toInt(100), 0, 100);
	l.style.scale = std::clamp(o.value("scale").toInt(100), 50, 200) / 100.0;
	QString h = o.value("halign").toString(), v = o.value("valign").toString();
	l.style.halign = h == "left" ? 0 : h == "right" ? 2 : 1;
	l.style.valign = v == "top" ? 0 : v == "bottom" ? 2 : v == "middle" ? 1 : onyx ? 1 : 0;
	l.style.font = o.value("font").toString().trimmed();
	QString a = o.value("anim").toString();
	l.anim = a == "fade" ? 1 : a == "none" ? 2 : 0;
	l.speed = std::clamp(o.value("speed").toInt(100), 25, 300) / 100.0;
	return l;
}

AlertCfg read_alerts()
{
	QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(st::alerts_json())).object();
	AlertCfg c;
	auto vol = [](int pct) { double v = std::clamp(pct, 0, 100) / 100.0; return v * v; };
	c.hold = std::clamp(o.value("hold").toDouble(5), 1.0, 60.0);
	c.gap = std::clamp(o.value("gap").toDouble(.5), 0.0, 10.0);
	c.queue = std::clamp(o.value("queue").toInt(50), 1, 200);
	c.msgs = o.value("msgs").toBool(true);
	c.msg_max = std::clamp(o.value("msgMax").toInt(200), 0, 500);
	c.hide_links = o.value("hideLinks").toBool(true);
	for (const QString &w : o.value("blocked").toString().split(',', Qt::SkipEmptyParts))
		c.blocked << w.trimmed().toLower();
	c.sound = o.value("sound").toBool(true);
	c.volume = vol(o.value("volume").toInt(80));
	c.pet_check = o.value("petCheck").toBool(true);
	c.voice = o.value("ttsVoice").toString();
	c.tts_speed = std::clamp(o.value("ttsSpeed").toDouble(1), 0.5, 2.0);
	c.tts_pitch = std::clamp(o.value("ttsPitch").toDouble(0), -12.0, 12.0);
	c.tts_volume = vol(o.value("ttsVolume").toInt(60));
	c.tts_max = std::clamp(o.value("ttsMax").toInt(150), 10, 500);
	c.tts_name = o.value("ttsName").toBool(true);
	c.tts_no_exclaim = o.value("ttsNoExclaim").toBool(true);
	c.tts_chat = o.value("ttsChat").toBool(false);
	c.tts_automod = o.value("ttsAutomod").toBool(false);
	for (QString w : o.value("ttsIgnore").toString().split(',', Qt::SkipEmptyParts)) { // (commas only: "Night Bot" is one name)
		w = w.trimmed().toLower();
		if (w.startsWith('@'))
			w = w.mid(1);
		if (!w.isEmpty())
			c.tts_ignore.insert(w);
	}
	c.spam.on = o.value("ttsSpam").toBool(true);
	c.spam.emotes = o.value("ttsSpamEmotes").toBool(true);
	c.spam.repeats = o.value("ttsSpamRepeats").toBool(true);
	c.spam.junk = o.value("ttsSpamJunk").toBool(true);
	c.spam.same_s = std::clamp(o.value("ttsSpamSame").toInt(60), 0, 300);
	c.spam.cooldown_s = std::clamp(o.value("ttsSpamCooldown").toInt(0), 0, 120);
	c.paused = o.value("paused").toBool(false);
	c.paper = read_look(o.value("paper").toObject(), false);
	c.onyx = read_look(o.value("onyx").toObject(), true);
	QJsonObject ev = o.value("ev").toObject();
	for (size_t i = 0; i < st::ALERT_KIND_COUNT; i++) {
		const st::AlertKind &k = st::ALERT_KINDS[i];
		QJsonObject e = ev.value(k.id).toObject();
		EvCfg x;
		x.on = e.value("on").toBool(k.on);
		x.min = (long long)e.value("min").toDouble(k.min);
		x.text = e.value("text").toString(QString::fromUtf8(k.text));
		x.seal = e.value("seal").toString(QString::fromUtf8(k.seal)).toUpper();
		x.sound = e.value("sound").toString();
		x.image = e.value("image").toString();
		x.volume = std::clamp(e.value("volume").toInt(100), 0, 200) / 100.0;
		x.hold = std::clamp(e.value("hold").toDouble(0), 0.0, 60.0);
		x.msg = e.value("msg").toBool(true);
		x.tts = e.value("tts").toBool(false);
		c.ev[k.id] = x;
	}
	return c;
}

// ------------------------------------------------------------------ one source's own settings

struct Cfg {
	QString channel, kick;
	bool twitch_on = true, kick_on = true, youtube_on = true, tips_on = true;
	bool onyx = false;
	QString sound; // this source's sound for every alert ("" = the settings page's)
	QString pet;   // "" = any OBSPETS pet in the program scene
	bool test = false;
	int width = 1000, height = 320;
	AlertCfg a;
};

Cfg read_cfg(obs_data_t *s)
{
	Cfg c;
	c.channel = QString::fromStdString(st::str(s, "channel"));
	c.kick = QString::fromStdString(st::str(s, "kick"));
	c.twitch_on = obs_data_get_bool(s, "twitch_on");
	c.kick_on = obs_data_get_bool(s, "kick_on");
	c.youtube_on = obs_data_get_bool(s, "youtube_on");
	c.tips_on = obs_data_get_bool(s, "tips_on");
	c.onyx = st::str(s, "style") == "onyx";
	c.sound = QString::fromStdString(st::str(s, "sound"));
	c.pet = QString::fromStdString(st::trim(st::str(s, "pet")));
	c.test = obs_data_get_bool(s, "test");
	c.width = (int)std::clamp<long long>(obs_data_get_int(s, "width"), 300, 4096);
	c.height = (int)std::clamp<long long>(obs_data_get_int(s, "height"), 100, 4096);
	c.a = read_alerts();
	return c;
}

// ------------------------------------------------------------------ an alert

struct Alert {
	QString kind;                // an ALERT_KINDS id
	QString name, msg;           // who (may be blocked: "Someone"), and their message
	QHash<QString, QString> v;   // the {vars} of its text
	long long n = 0;             // what "min" is held against
	bool blocked = false;        // a blocked word: no message, no voice
	bool made_up = false;
	QString platform;            // "twitch" | "kick" | "youtube" | "" (a tip)
	QString msg_id;              // its message's chat line, when it's one (Auto mod checks those itself)
};

// What the OBSPETS pet answers (its alert kinds)
QString pet_kind(const QString &k)
{
	if (k == "follow")
		return "follow";
	if (k == "sub" || k == "resub")
		return "sub";
	if (k == "gift" || k == "bomb")
		return "gift";
	if (k == "raid" || k == "host")
		return "raid";
	if (k == "bits" || k == "kicks" || k == "power")
		return "bits";
	return "";
}

// A kind's text with its {vars}: {var} bold, [ ... ] left out when a {var} in it is empty, {s} "s"
// unless the number before it is 1.
std::vector<std::pair<QString, bool>> expand(const QString &tpl, const Alert &a)
{
	std::vector<std::pair<QString, bool>> out;
	auto put = [&out](const QString &t, bool bold) {
		if (t.isEmpty())
			return;
		if (!out.empty() && out.back().second == bold)
			out.back().first += t;
		else
			out.push_back({t, bold});
	};
	long long last = 0;
	bool has_last = false;
	// one stretch (no brackets): -> false if a var in it is empty
	auto run = [&](const QString &s, std::vector<std::pair<QString, bool>> &into, bool &ok) {
		std::vector<std::pair<QString, bool>> mine;
		auto add = [&mine](const QString &t, bool bold) {
			if (t.isEmpty())
				return;
			if (!mine.empty() && mine.back().second == bold)
				mine.back().first += t;
			else
				mine.push_back({t, bold});
		};
		ok = true;
		for (int i = 0; i < s.size();) {
			int open = s.indexOf('{', i);
			int close = open < 0 ? -1 : s.indexOf('}', open);
			if (open < 0 || close < 0) {
				add(s.mid(i), false);
				break;
			}
			add(s.mid(i, open - i), false);
			QString var = s.mid(open + 1, close - open - 1).trimmed().toLower();
			if (var == "s") {
				add(has_last && last == 1 ? "" : "s", false);
			} else {
				QString val = var == "name" ? a.name : a.v.value(var);
				if (val.isEmpty())
					ok = false;
				QString digits = val;
				digits.remove(QRegularExpression("[^0-9]"));
				if (!digits.isEmpty() && digits.size() < 16) {
					last = digits.toLongLong();
					has_last = true;
				}
				add(val, var != "status");
			}
			i = close + 1;
		}
		into = std::move(mine);
	};
	for (int i = 0; i < tpl.size();) {
		int open = tpl.indexOf('[', i);
		int close = open < 0 ? -1 : tpl.indexOf(']', open);
		QString plain = open < 0 || close < 0 ? tpl.mid(i) : tpl.mid(i, open - i);
		std::vector<std::pair<QString, bool>> seg;
		bool ok;
		run(plain, seg, ok);
		for (auto &[t, b] : seg)
			put(t, b);
		if (open < 0 || close < 0)
			break;
		run(tpl.mid(open + 1, close - open - 1), seg, ok);
		if (ok)
			for (auto &[t, b] : seg)
				put(t, b);
		i = close + 1;
	}
	return out;
}

QString no_links(QString m)
{
	static const QRegularExpression LINK(
		"(?:https?://|www\\.)\\S+|\\b[\\w-]+(?:\\.[\\w-]+)*\\.(?:com|net|org|tv|gg|io|ly|me|co|xyz|app|dev|link|gl)\\b\\S*",
		QRegularExpression::CaseInsensitiveOption);
	return m.replace(LINK, "");
}

QString tidy_msg(QString m, const AlertCfg &c)
{
	if (c.hide_links)
		m = no_links(m);
	m = m.simplified();
	if (m.size() > c.msg_max)
		m = m.left(std::max(0, c.msg_max - 1)).trimmed() + QString::fromUtf8("\xE2\x80\xA6");
	return m;
}

// Chat lines a Sintools Alerts reads out (or waits to): each is read once, by the first live source
// to get it. UI thread.
QSet<QString> g_said;
std::deque<QString> g_said_order;
bool claim_line(const QString &key)
{
	if (g_said.contains(key))
		return false;
	g_said.insert(key);
	g_said_order.push_back(key);
	while (g_said_order.size() > 1000) {
		g_said.remove(g_said_order.front());
		g_said_order.pop_front();
	}
	return true;
}

// What chat read out lately, for Skip Chat Spam's rules with a time: one memory for every source,
// like g_said. UI thread.
st::spam::Memory g_spam;

// The message without its emotes: Twitch's and Kick's (the emotes tag), the channel's 7TV, BTTV and
// FFZ ones (`extra`), YouTube's custom ones (":shortcut:")
QString no_emotes(const QString &text, const QString &platform, const QString &tag, const QHash<QString, QString> *extra)
{
	QString t;
	if (platform == "youtube") {
		static const QRegularExpression SHORTCUT(R"(:[^:\s]+:)");
		t = QString(text).replace(SHORTCUT, " ");
	} else {
		for (const cp::Part &part : cp::split_emotes(text, tag, false, 1))
			t += part.emote.isEmpty() ? part.text : QStringLiteral(" ");
	}
	if (!extra || extra->isEmpty())
		return t.simplified();
	QStringList words;
	for (const QString &w : t.split(' ', Qt::SkipEmptyParts))
		if (!extra->contains(w))
			words << w;
	return words.join(' ');
}

// Chat bots, never read out (Chat+'s list: chat/session.cpp)
const QSet<QString> CHAT_BOTS = {"nightbot", "streamelements", "streamlabs", "moobot", "fossabot",
				 "wizebot",  "sery_bot",       "botrix",     "botrixoficial", "kickbot"};

bool has_blocked(const QString &s, const AlertCfg &c)
{
	QString l = s.toLower();
	for (auto &w : c.blocked)
		if (!w.isEmpty() && l.contains(w))
			return true;
	return false;
}

// The alert's words, with the settings as they are now
AlertText text_of(const Alert &a, const AlertCfg &c)
{
	const EvCfg &e = c.of(a.kind);
	AlertText t;
	t.seal = e.seal;
	t.name = a.name;
	t.what = expand(e.text, a);
	if (c.msgs && e.msg && !a.blocked && c.msg_max > 0)
		t.msg = tidy_msg(a.msg, c);
	return t;
}

// A made-up alert of each kind (test mode, the page's Test buttons and its preview)
Alert sample_of(const QString &kind)
{
	Alert a;
	a.kind = kind;
	a.made_up = true;
	auto set = [&](const char *name, std::initializer_list<std::pair<const char *, const char *>> vars, const char *msg = "") {
		a.name = name;
		for (auto &[k, v] : vars)
			a.v.insert(k, v);
		a.msg = QString::fromUtf8(msg);
	};
	if (kind == "follow")
		set("paperlantern", {});
	else if (kind == "sub")
		set("Kurobune", {{"tier", ""}}, "first sub, finally");
	else if (kind == "resub")
		set("Kurobune", {{"tier", ""}, {"months", "12"}, {"streak", "12"}}, "a whole year already. still the comfiest stream around");
	else if (kind == "gift")
		set("MossGarden", {{"recipient", "Kurobune"}, {"tier", ""}});
	else if (kind == "bomb")
		set("MossGarden", {{"count", "5"}, {"tier", ""}, {"total", "25"}});
	else if (kind == "raid")
		set("DryWash", {{"viewers", "48"}});
	else if (kind == "bits")
		set("Inkwell", {{"amount", "500"}}, "for the brush font");
	else if (kind == "kicks")
		set("Hanko", {{"amount", "100"}, {"gift", "Full Send"}}, "gg");
	else if (kind == "host")
		set("drywash", {{"viewers", "31"}});
	else if (kind == "redeem")
		set("Inkwell", {{"reward", "Hydrate"}, {"cost", "500"}});
	else if (kind == "hype")
		set("Hype train", {{"status", "reached"}, {"level", "3"}});
	else if (kind == "charity")
		set("MossGarden", {{"amount", "$25.00"}, {"charity", "Doctors Without Borders"}});
	else if (kind == "shoutout")
		set("DryWash", {{"viewers", "212"}});
	else if (kind == "power")
		set("Kurobune", {{"power", "Gigantify"}, {"amount", "50"}});
	else if (kind == "tip")
		set("Inkwell", {{"amount", "$5.00"}, {"via", "Ko-fi"}}, "coffee's on me");
	else if (kind == "superchat")
		set("MossGarden", {{"what", "Super Chat"}, {"amount", "$10.00"}}, "love the stream, keep it up!");
	else if (kind == "member")
		set("paperlantern", {{"level", "Member"}});
	else if (kind == "ytgift")
		set("Kurobune", {{"count", "5"}, {"level", "Member"}});
	else
		set("paperlantern", {});
	QString digits = a.v.value(kind == "resub" ? "months" : kind == "bomb" ? "count" : kind == "hype" ? "level"
							      : kind == "redeem" ? "cost"
							      : kind == "raid" || kind == "host" ? "viewers"
							      : kind == "ytgift"                 ? "count"
												 : "amount");
	a.n = kind == "tip" || kind == "superchat" ? std::llround(digits.toDouble() / 100) : digits.toLongLong();
	return a;
}

// ------------------------------------------------------------------ the sound

// The sound goes to OBS in real time, a little ahead, not all at once. All at once reaches the
// stream fine (OBS goes by the timestamps), but OBS's monitoring on Windows writes each piece
// straight into the device's buffer (about 1 s) and resets the device when one doesn't fit, so in
// the headphones a longer sound, such as a voice, was cut up or lost. One thread feeds every source.
struct FeedJob {
	obs_weak_source_t *src; // (a reference of its own)
	std::shared_ptr<Pcm> pcm;
	float gain;
	uint64_t t0;    // when its first frame plays (ns)
	size_t off = 0; // frames sent so far
};

const uint64_t FEED_AHEAD = 100000000; // ns: how far ahead of now a piece is sent
const size_t FEED_CHUNK = 1024;        // frames a piece

std::mutex feed_mu;
std::condition_variable feed_cv;
std::vector<FeedJob> feed_jobs; // (feed_mu) in the order they were played
std::thread feed_thread;
bool feed_quit = false; // (feed_mu)

// Sends the job's pieces that are due by `until`. -> true when it's all sent (or its source is gone).
bool feed_some(FeedJob &j, uint64_t until)
{
	obs_source_t *src = obs_weak_source_get_source(j.src);
	if (!src)
		return true;
	const Pcm &pcm = *j.pcm;
	obs_source_audio a = {};
	a.speakers = SPEAKERS_STEREO;
	a.format = AUDIO_FORMAT_FLOAT_PLANAR;
	a.samples_per_sec = pcm.rate;
	float l[FEED_CHUNK], r[FEED_CHUNK];
	while (j.off < pcm.l.size()) {
		uint64_t ts = j.t0 + (uint64_t)j.off * 1000000000ull / pcm.rate;
		if (ts > until)
			break;
		size_t n = std::min(FEED_CHUNK, pcm.l.size() - j.off);
		for (size_t i = 0; i < n; i++) {
			l[i] = std::clamp(pcm.l[j.off + i] * j.gain, -1.f, 1.f);
			r[i] = std::clamp(pcm.r[j.off + i] * j.gain, -1.f, 1.f);
		}
		a.data[0] = reinterpret_cast<const uint8_t *>(l);
		a.data[1] = reinterpret_cast<const uint8_t *>(r);
		a.frames = (uint32_t)n;
		a.timestamp = ts;
		obs_source_output_audio(src, &a);
		j.off += n;
	}
	obs_source_release(src);
	return j.off >= pcm.l.size();
}

void feed_loop()
{
	std::unique_lock<std::mutex> lk(feed_mu);
	while (!feed_quit) {
		if (feed_jobs.empty()) {
			feed_cv.wait(lk);
			continue;
		}
		uint64_t until = os_gettime_ns() + FEED_AHEAD;
		for (size_t i = 0; i < feed_jobs.size();) {
			if (feed_some(feed_jobs[i], until)) {
				obs_weak_source_release(feed_jobs[i].src);
				feed_jobs.erase(feed_jobs.begin() + (std::ptrdiff_t)i);
			} else {
				i++;
			}
		}
		feed_cv.wait_for(lk, std::chrono::milliseconds(10));
	}
	for (auto &j : feed_jobs)
		obs_weak_source_release(j.src);
	feed_jobs.clear();
}

// Plays `pcm` on the source at `gain`, starting at `*end_ns` if that's later than now (so a voice
// follows the sound); moves `*end_ns` to where it ends.
void play(obs_source_t *src, const Pcm &pcm, double gain, uint64_t *end_ns)
{
	if (pcm.l.empty() || gain <= 0)
		return;
	uint64_t now = os_gettime_ns();
	uint64_t t0 = end_ns && *end_ns > now && *end_ns - now < 30000000000ull ? *end_ns : now;
	if (end_ns)
		*end_ns = t0 + (uint64_t)pcm.l.size() * 1000000000ull / pcm.rate;
	std::lock_guard<std::mutex> g(feed_mu);
	if (feed_quit)
		return;
	feed_jobs.push_back({obs_source_get_weak_source(src), std::make_shared<Pcm>(pcm), (float)gain, t0});
	if (!feed_thread.joinable())
		feed_thread = std::thread(feed_loop);
	feed_cv.notify_one();
}

// ------------------------------------------------------------------ the pet (OBSPETS)

struct FindPet {
	QString name;
	obs_sceneitem_t *item = nullptr;
};
bool find_pet(obs_scene_t *, obs_sceneitem_t *item, void *p)
{
	auto *f = static_cast<FindPet *>(p);
	if (obs_sceneitem_is_group(item)) {
		obs_sceneitem_group_enum_items(item, find_pet, p);
		return !f->item;
	}
	obs_source_t *s = obs_sceneitem_get_source(item);
	const char *id = obs_source_get_unversioned_id(s);
	if (id && !strcmp(id, "obspet") && obs_sceneitem_visible(item) &&
	    (f->name.isEmpty() || f->name == QString::fromUtf8(obs_source_get_name(s)))) {
		f->item = item;
		return false;
	}
	return true;
}

// OBSPETS makes its own sound for every alert (a mew or a mrrow), through its own source, so the
// alert's sound is left out when it will: a pet shown in the program scene, not muted, with its
// alert reactions on and that alert's sound going to the stream ("sfx_<kind>", else "hear": both or
// stream). The same check as the page's petSpeaks. UI thread.
bool pet_speaks(const QString &pet, const QString &kind)
{
	if (kind.isEmpty())
		return false;
	obs_source_t *scene_src = obs_frontend_get_current_scene();
	obs_scene_t *scene = obs_scene_from_source(scene_src);
	FindPet f{pet};
	if (scene)
		obs_scene_enum_items(scene, find_pet, &f);
	bool speaks = false;
	if (f.item) {
		obs_source_t *s = obs_sceneitem_get_source(f.item);
		obs_data_t *set = obs_source_get_settings(s);
		auto on = [&](const char *k) {
			return !obs_data_has_user_value(set, k) && !obs_data_has_default_value(set, k) ? true
															  : obs_data_get_bool(set, k);
		};
		std::string heard = st::str(set, ("sfx_" + kind.toStdString()).c_str());
		if (heard.empty())
			heard = st::str(set, "hear");
		speaks = on("reactions") && on("twitch_alerts") && on("sounds") && heard != "me" && heard != "off" &&
			 !obs_source_muted(s);
		obs_data_release(set);
	}
	obs_source_release(scene_src);
	return speaks;
}

// ------------------------------------------------------------------ UI side -> graphics side

// A video picture's Media Source, for the graphics side to draw (a weak reference: the UI side owns it)
using WeakSrc = std::shared_ptr<obs_weak_source_t>;
WeakSrc weak_of(obs_source_t *s)
{
	return s ? WeakSrc(obs_source_get_weak_source(s), obs_weak_source_release) : nullptr;
}

struct Cmd {
	enum K { Show, Out, Clear } k;
	std::shared_ptr<AlertCard> card;
	int anim = 0;
	double speed = 1;
	WeakSrc video; // Show: the picture is this video
};

struct Shared {
	std::mutex mu;
	std::vector<Cmd> cmds;
	std::atomic<uint32_t> w{1000}, h{320};
};

int out_ms(const LookCfg &l)
{
	return l.anim == 2 ? 0 : (int)std::lround(700 / l.speed);
}

// ------------------------------------------------------------------ the UI side (UI thread only)

struct Ui : std::enable_shared_from_this<Ui> {
	std::weak_ptr<Shared> sh;
	obs_weak_source_t *weak = nullptr;
	Cfg cfg;
	bool has_cfg = false;
	std::shared_ptr<Link> tw, kk;
	std::shared_ptr<EventLink> evl;
	std::shared_ptr<KickFollowLink> kfl;
	std::shared_ptr<tips::TipLink> tl;
	int yt_listen = 0;
	QSet<QString> yt_seen;
	QString tw_on, kk_on;
	std::deque<Alert> q;
	bool busy = false;
	int gen = 0;     // a cleared queue drops the alert on screen and its timers
	int show_id = 0; // the alert on screen (its timers)
	std::unique_ptr<Alert> now, last;
	uint64_t keep_until = 0; // ms (gfx clock): a voice still speaking (or waiting for Auto mod) keeps the alert up
	uint64_t audio_end = 0;  // ns: where this source's sound ends
	// Chat lines read out (Text-to-Speech → Read Chat Messages), one at a time, never over an alert
	struct Voice {
		QString who, name, text; // who: "<platform>:<login>"; name: as shown
		uint64_t at;             // ms (gfx clock): when it was queued
	};
	// Read Username Before Message: the chatter read out last, and when. Their next message, right
	// after, goes without the name ("Yuki: hi" then "how are you"); an alert or someone else between says it again.
	QString said_who;
	uint64_t said_at = 0;
	std::deque<Voice> voices;
	bool voicing = false;     // one is being made or read out
	bool alert_waits = false; // an alert waits for it to end
	int voice_gen = 0;        // (a cleared queue: the one being made is dropped)
	QSet<QString> mass_gifts;
	QString hype_id;
	int hype_level = 0;
	std::map<QString, std::shared_ptr<Pcm>> sounds; // path -> sound ("" for unreadable)
	std::map<QString, std::shared_ptr<const Anim>> images;
	// Video pictures: a private Media Source each (OBS's own decoder, so WebM keeps its
	// transparency), muted (the alert's sound is its sound), played while its alert shows
	std::map<QString, obs_source_t *> videos;
	std::map<QString, int> video_ms; // path -> its length (0: unknown)
	obs_source_t *playing = nullptr;  // (one of videos)
	QTimer *test = nullptr;
	int test_i = 0;

	~Ui()
	{
		if (yt_listen)
			yt::unlisten(yt_listen);
		drop_videos();
		obs_weak_source_release(weak);
	}

	obs_source_t *video(const QString &path)
	{
		auto it = videos.find(path);
		if (it != videos.end())
			return it->second;
		obs_data_t *d = obs_data_create();
		obs_data_set_bool(d, "is_local_file", true);
		obs_data_set_string(d, "local_file", path.toUtf8().constData());
		obs_data_set_bool(d, "looping", true);
		obs_data_set_bool(d, "restart_on_activate", false);
		obs_data_set_bool(d, "clear_on_media_end", true);
		// (hardware decoding drops a WebM's transparency)
		obs_data_set_bool(d, "hw_decode", !path.endsWith(".webm", Qt::CaseInsensitive));
		obs_source_t *v = obs_source_create_private("ffmpeg_source", "Sintools Alerts video", d);
		obs_data_release(d);
		if (v) {
			obs_source_set_muted(v, true);
			obs_source_inc_showing(v); // (a Media Source plays only while it's shown: this source shows it)
			obs_source_media_stop(v);  // (it starts by itself: from the start when its alert shows)
		} else {
			st::warn("overlays: OBS's Media Source isn't there, so the alert video %s can't play",
				 path.toUtf8().constData());
		}
		videos[path] = v;
		return v;
	}

	void stop_video()
	{
		if (playing)
			obs_source_media_stop(playing);
		playing = nullptr;
	}

	void drop_videos()
	{
		stop_video();
		for (auto &[p, v] : videos)
			if (v) {
				obs_source_dec_showing(v);
				obs_source_release(v);
			}
		videos.clear();
	}

	void push(Cmd c)
	{
		if (auto s = sh.lock()) {
			std::lock_guard<std::mutex> g(s->mu);
			if (c.k != Cmd::Out)
				s->cmds.clear(); // (only the newest picture matters)
			s->cmds.push_back(std::move(c));
		}
	}

	const LookCfg &look() const { return cfg.a.look(cfg.onyx); }

	std::shared_ptr<Pcm> sound(const QString &path)
	{
		if (path.isEmpty())
			return nullptr;
		auto it = sounds.find(path);
		if (it != sounds.end())
			return it->second;
		auto p = load_sound(path);
		if (!p)
			st::warn("overlays: couldn't read the alert sound %s", path.toUtf8().constData());
		sounds[path] = p;
		return p;
	}

	std::shared_ptr<const Anim> image(const QString &name)
	{
		QString path = QString::fromStdString(st::alert_file_path(name.toStdString()));
		if (path.isEmpty())
			return nullptr;
		QString key = path + QString("@%1x%2").arg(cfg.width).arg(cfg.height);
		auto it = images.find(key);
		if (it != images.end())
			return it->second;
		std::shared_ptr<const Anim> a;
		if (is_video_file(path)) {
			VideoInfo vi;
			a = load_alert_video(path, (int)(cfg.width * .6), (int)(cfg.height * .5), false, &vi);
			video_ms[path] = vi.ms;
		} else {
			a = load_alert_image(path, (int)(cfg.width * .6), (int)(cfg.height * .5));
		}
		if (!a)
			st::warn("overlays: couldn't read the alert picture %s", path.toUtf8().constData());
		images[key] = a;
		return a;
	}

	std::shared_ptr<AlertCard> card_of(const Alert &a)
	{
		const EvCfg &e = cfg.a.of(a.kind);
		return paint_alert(text_of(a, cfg.a), look().style, cfg.width, cfg.height, image(e.image));
	}

	void apply(const Cfg &c)
	{
		bool relook = has_cfg && (c.onyx != cfg.onyx || c.width != cfg.width || c.height != cfg.height ||
					  c.a.look(c.onyx).style != cfg.a.look(cfg.onyx).style);
		bool unpaused = has_cfg && cfg.a.paused && !c.a.paused;
		bool images_changed = false;
		if (has_cfg)
			for (auto &[k, e] : c.a.ev)
				if (e.image != cfg.a.of(k).image || e.text != cfg.a.of(k).text || e.seal != cfg.a.of(k).seal)
					images_changed = true;
		if (c.a.tts_chat != (has_cfg && cfg.a.tts_chat) || c.a.tts_automod != (has_cfg && cfg.a.tts_automod))
			if (obs_source_t *s = obs_weak_source_get_source(weak)) {
				st::info("alerts: '%s' reads chat out: %s%s (right now it's %sin the live scene)", obs_source_get_name(s),
					 c.a.tts_chat ? "on" : "off", c.a.tts_automod ? ", after OBSPETS' Auto mod" : "",
					 obs_source_active(s) ? "" : "not ");
				obs_source_release(s);
			}
		cfg = c;
		has_cfg = true;
		sounds.clear(); // (read again: a file may have changed)
		if (images_changed && !now)
			drop_videos(); // (a video that's gone, or replaced)
		std::weak_ptr<Ui> w = weak_from_this();
		// (the signed-in channels, whatever its old channel boxes say: those are only for a platform
		//  that isn't signed in)
		QString t = c.twitch_on && !c.test ? own_channel(c.channel, "twitch") : QString();
		QString k = c.kick_on && !c.test ? own_channel(c.kick, "kick") : QString();
		auto ignored = [&](const QString &typed, const QString &used, const char *pf) {
			QString ty = channel_of(typed, pf);
			if (typed.trimmed().isEmpty() || used.isEmpty() || ty == used)
				return;
			if (obs_source_t *s = obs_weak_source_get_source(weak)) {
				st::info("alerts: '%s' uses the signed-in %s channel %s, not '%s' from its properties",
					 obs_source_get_name(s), pf, used.toUtf8().constData(), typed.trimmed().toUtf8().constData());
				obs_source_release(s);
			}
		};
		if (t != tw_on)
			ignored(c.channel, t, "twitch");
		if (k != kk_on)
			ignored(c.kick, k, "kick");
		auto link = [&](const QString &platform, const QString &ch) -> std::shared_ptr<Link> {
			if (ch.isEmpty())
				return nullptr;
			auto l = std::make_shared<Link>();
			l->on_msg = [w](const cp::Msg &m, const Room &room) {
				if (auto u = w.lock())
					u->on_msg(m, &room.extra);
			};
			want(l, platform, ch);
			return l;
		};
		if (t != tw_on || !tw) {
			tw_on = t;
			tw = link("twitch", t);
		}
		if (k != kk_on || !kk) {
			kk_on = k;
			kk = link("kick", k);
		}
		bool ev_want = c.twitch_on && !c.test;
		if (ev_want != (evl != nullptr)) {
			evl = nullptr;
			if (ev_want) {
				evl = std::make_shared<EventLink>();
				evl->on_event = [w](const QString &type, const QJsonObject &e) {
					if (auto u = w.lock())
						u->on_event(type, e);
				};
				want_events(evl);
			}
		}
		bool kf_want = c.kick_on && !c.test && c.a.of("follow").on;
		if (kf_want != (kfl != nullptr)) {
			kfl = nullptr;
			if (kf_want) {
				kfl = std::make_shared<KickFollowLink>();
				kfl->on_follow = [w](const QString &, const QString &, const QString &name) {
					if (auto u = w.lock()) {
						Alert a;
						a.kind = "follow";
						a.name = name;
						u->add(std::move(a));
					}
				};
				want_kick_follows(kfl);
			}
		}
		bool tips_want = c.tips_on && !c.test;
		if (tips_want != (tl != nullptr)) {
			tl = nullptr;
			if (tips_want) {
				tl = std::make_shared<tips::TipLink>();
				tl->on_tip = [w](const tips::Tip &t) {
					if (auto u = w.lock())
						u->on_tip(t);
				};
				tips::want_tips(tl);
			}
		}
		bool yt_want = c.youtube_on && !c.test;
		if (yt_want != (yt_listen != 0)) {
			if (yt_listen)
				yt::unlisten(yt_listen);
			yt_listen = 0;
			if (yt_want)
				yt_listen = yt::listen([w](const QString &call, const QJsonObject &args) {
					if (auto u = w.lock())
						u->on_youtube(call, args);
				});
		}
		if ((relook || images_changed) && now) // the one on screen, again in the new look
			push({Cmd::Show, card_of(*now), look().anim, look().speed});
		if (c.test && !test) {
			test = new QTimer(host());
			test->setInterval(2500);
			QTimer *tm = test;
			QObject::connect(test, &QTimer::timeout, [w, tm] {
				auto u = w.lock();
				if (!u || u->test != tm) {
					tm->deleteLater();
					return;
				}
				if (!u->busy && ready())
					u->sample();
			});
			test->start();
			QTimer::singleShot(300, host(), [w] {
				auto u = w.lock();
				if (u && u->test && !u->busy && ready())
					u->sample();
			});
		} else if (!c.test && test) {
			test->deleteLater();
			test = nullptr;
			clear(true);
		}
		while ((int)q.size() > cfg.a.queue)
			q.pop_front();
		if (unpaused && !busy)
			next();
	}

	// the queue empties (and, with `screen`, the one on screen goes at once)
	void clear(bool screen)
	{
		q.clear();
		if (!screen)
			return;
		gen++;
		busy = false;
		now.reset();
		stop_video();
		push({Cmd::Clear});
		voices.clear();
		said_who.clear();
		voice_gen++;
		voicing = alert_waits = false;
	}

	void add(Alert a)
	{
		const EvCfg &e = cfg.a.of(a.kind);
		if (!e.on || (!a.made_up && a.n < e.min))
			return;
		if (has_blocked(a.name, cfg.a) || has_blocked(a.v.value("recipient"), cfg.a)) {
			a.name = "Someone";
			a.v.insert("recipient", "someone");
			a.blocked = true;
		}
		if (has_blocked(a.msg, cfg.a))
			a.blocked = true;
		q.push_back(std::move(a));
		while ((int)q.size() > cfg.a.queue) // (a raid of gift bombs: the oldest go)
			q.pop_front();
		if (!busy)
			next();
	}

	void next()
	{
		if (q.empty() || cfg.a.paused) {
			busy = false;
			pump(); // (chat read out between alerts)
			return;
		}
		busy = true;
		if (voicing) { // a chat line is being read out: the alert comes once it's done
			alert_waits = true;
			return;
		}
		now = std::make_unique<Alert>(std::move(q.front()));
		q.pop_front();
		const Alert &a = *now;
		if (!a.made_up)
			last = std::make_unique<Alert>(a);
		const EvCfg &e = cfg.a.of(a.kind);
		AlertText t = text_of(a, cfg.a);
		Cmd show{Cmd::Show, card_of(a), look().anim, look().speed};
		int video_ms_ = 0;
		stop_video();
		if (!e.image.isEmpty()) {
			QString vp = QString::fromStdString(st::alert_file_path(e.image.toStdString()));
			if (is_video_file(vp) && show.card)
				if (obs_source_t *v = video(vp)) {
					obs_source_media_restart(v);
					playing = v;
					show.video = weak_of(v);
					video_ms_ = video_ms[vp];
				}
		}
		push(std::move(show));
		int id = ++show_id;
		keep_until = 0;

		// the sound: the kind's own, else this source's, else the look's; then the voice
		QString path = e.sound == "none" ? QString()
			       : !e.sound.isEmpty() ? QString::fromStdString(st::alert_file_path(e.sound.toStdString()))
			       : !cfg.sound.isEmpty() ? cfg.sound
						      : QString::fromStdString(st::module_data_path(
							cfg.onyx ? "sounds/alert-hex.wav" : "sounds/alert-seal.wav"));
		auto pcm = cfg.a.sound ? sound(path) : nullptr;
		bool pet = pcm && cfg.a.pet_check && !cfg.test && !a.made_up && pet_speaks(cfg.pet, pet_kind(a.kind));
		if (pet)
			st::info("overlays: the pet answers this %s, so the alert plays no sound", a.kind.toUtf8().constData());
		if (obs_source_t *s = obs_weak_source_get_source(weak)) {
			audio_end = 0;
			if (pcm && !pet) {
				play(s, *pcm, cfg.a.volume * e.volume, &audio_end);
				st::info("alerts: '%s' plays its %s sound (%.2f s at %.0f%%)", obs_source_get_name(s),
					 a.kind.toUtf8().constData(), pcm->seconds(), cfg.a.volume * e.volume * 100);
			} else if (!pet) {
				st::info("alerts: '%s' plays no sound for this %s (%s)", obs_source_get_name(s),
					 a.kind.toUtf8().constData(),
					 !cfg.a.sound ? "alert sounds are off" : path.isEmpty() ? "set to none" : "its file couldn't be read");
			}
			obs_source_release(s);
		}
		if (e.tts && !a.blocked && !t.msg.isEmpty()) {
			QString said = spoken(t.msg);
			QString line = (cfg.a.tts_name ? spoken_name(a.name) + ": " : QString()) + said.left(cfg.a.tts_max);
			if (said.isEmpty())
				st::info("alerts: nothing to read out for this %s (only exclamation marks)", a.kind.toUtf8().constData());
			else if (!approve(a, t.msg, id, line))
				speak(id, line);
		} else if (e.tts)
			st::info("alerts: nothing to read out for this %s (%s)", a.kind.toUtf8().constData(),
				 a.blocked ? "a blocked word" : "no message shown");

		double stay = (e.hold > 0 ? e.hold : cfg.a.hold) + std::min(4.0, t.msg.size() / 30.0);
		stay = std::max(stay, std::min(30.0, video_ms_ / 1000.0)); // (a video plays to its end)
		out_after(id, (int)(stay * 1000));
	}

	// Text-to-Speech → Leave Out Exclamation Marks: a message, and a name, as the voice gets them
	QString spoken(const QString &text) const { return cfg.a.tts_no_exclaim ? st::spam::no_exclaim(text) : text; }
	QString spoken_name(QString name) const { return cfg.a.tts_no_exclaim ? name.remove('!') : name; }

	// The voice, made on a worker, then played after the sound; the alert stays while it speaks.
	void speak(int id, const QString &text)
	{
		said_who.clear(); // (an alert's voice between: the next chat line says its name again)
		std::weak_ptr<Ui> w = weak_from_this();
		QString voice = cfg.a.voice;
		double speed = cfg.a.tts_speed, pitch = cfg.a.tts_pitch;
		int g = gen;
		cp::run_bg(cp::Pool::Images, [w, text, voice, speed, pitch, id, g] {
			auto pcm = tts_render(text, voice, speed, pitch);
			cp::post_ui([w, pcm, id, g] {
				auto u = w.lock();
				if (!u)
					return;
				if (u->gen != g || u->show_id != id)
					st::info("alerts: the voice was ready after its alert had gone, so it isn't played");
				else if (pcm)
					u->play_voice(*pcm);
				else
					u->keep_until = 0; // (no voice: nothing keeps the alert up)
			});
		});
	}

	// Text-to-Speech → Wait for OBSPETS Auto Mod: the alert's voice only once Auto mod has left its
	// message. A chat line's (a cheer's, a Super Chat's) is the line's own verdict; any other text
	// (a resub's, a tip's, a redemption's) OBSPETS checks with the next chat lines. The alert stays up
	// while it waits. -> false: nothing to wait for (it's off, or Auto mod isn't running)
	bool approve(const Alert &a, const QString &msg, int id, const QString &line)
	{
		if (!cfg.a.tts_automod || a.made_up || cfg.test)
			return false;
		std::weak_ptr<Ui> w = weak_from_this();
		int g = gen;
		QByteArray kind = a.kind.toUtf8();
		auto done = [w, g, id, line, kind](am::Verdict v) {
			auto u = w.lock();
			if (!u)
				return;
			if (u->gen != g || u->show_id != id) {
				st::info("alerts: Auto mod answered after the %s alert had gone, so its message isn't read out",
					 kind.constData());
			} else if (v == am::Verdict::Left) {
				u->speak(id, line);
			} else {
				st::info("alerts: the %s alert's message isn't read out: %s", kind.constData(),
					 v == am::Verdict::Deleted ? "OBSPETS' Auto mod flagged it" : "OBSPETS' Auto mod didn't answer in time");
				u->keep_until = 0;
			}
		};
		bool asked;
		if (!a.msg_id.isEmpty() && am::checks(a.platform, a.platform == "kick" ? kk_on : tw_on)) {
			am::wait(a.msg_id, done);
			asked = true;
		} else {
			asked = am::check_text(a.platform, a.name, msg, done);
		}
		if (asked) {
			keep_until = gfx::now_ms() + (uint64_t)am::wait_s() * 1000 + 1000;
			st::info("alerts: the %s alert's message waits for OBSPETS' Auto mod before it's read out", kind.constData());
		}
		return asked;
	}

	// ---- chat read out (Text-to-Speech → Read Chat Messages): by a source in the program scene,
	//      once whichever live source gets the line first, between alerts

	// Why a chat line wasn't read out, in OBS's log (each reason at most once a minute per source)
	std::map<std::string, uint64_t> skip_logged;
	void skipped(const char *why)
	{
		uint64_t t = gfx::now_ms();
		auto &last = skip_logged[why];
		if (last && t - last < 60000)
			return;
		last = t;
		obs_source_t *s = obs_weak_source_get_source(weak);
		st::info("alerts: '%s' doesn't read a chat message out: %s", s ? obs_source_get_name(s) : "?", why);
		obs_source_release(s);
	}

	void chat_line(const cp::Msg &m, const QHash<QString, QString> *extra)
	{
		if (!cfg.a.tts_chat)
			return;
		if (cfg.test) {
			skipped("Made-up alerts is on in its properties");
			return;
		}
		qint64 sent = m.tag("tmi-sent-ts").toLongLong();
		if (m.has("historical") || (sent > 0 && QDateTime::currentMSecsSinceEpoch() - sent > 60000)) {
			skipped("it was sent over a minute ago (a reconnect catching up, or this PC's clock is off)");
			return;
		}
		// a channel-points message the redemption's alert reads out already
		if (m.has("custom-reward-id") && cfg.a.of("redeem").on && cfg.a.of("redeem").tts)
			return;
		QString name = m.tag("display-name");
		if (name.isEmpty())
			name = m.tag("login");
		if (name.isEmpty())
			name = m.nick;
		QString login = (m.tag("login").isEmpty() ? m.nick : m.tag("login")).toLower();
		chat_say(m.platform, m.tag("id"), name, login, m.text, m.kick() ? kk_on : tw_on, m.tag("emotes"), extra);
	}

	void chat_say(const QString &platform, const QString &id, const QString &name, const QString &login, QString text,
		      const QString &channel, const QString &emotes, const QHash<QString, QString> *extra)
	{
		if (cfg.a.tts_ignore.contains(login) || cfg.a.tts_ignore.contains(name.toLower())) {
			skipped("the chatter is on Don't Read These Chatters");
			return;
		}
		if (text.trimmed().isEmpty() || text.trimmed().startsWith('!') || CHAT_BOTS.contains(login) ||
		    has_blocked(name, cfg.a) || has_blocked(text, cfg.a)) {
			skipped("a command (!), a chat bot or a blocked word");
			return;
		}
		const st::spam::Rules &sp = cfg.a.spam;
		if (sp.on && sp.emotes) { // (before anything changes the text: the emotes tag counts its letters)
			text = no_emotes(text, platform, emotes, extra);
			if (text.isEmpty()) {
				skipped("Skip Chat Spam: it was only emotes");
				return;
			}
		}
		text = text.trimmed();
		if (cfg.a.hide_links)
			text = no_links(text);
		text = text.simplified();
		if (text.isEmpty())
			return;
		obs_source_t *s = obs_weak_source_get_source(weak);
		bool live = s && obs_source_active(s); // (only one in the program scene is heard on stream)
		obs_source_release(s);
		if (!live) {
			skipped("it isn't in the live scene (Program), so the stream wouldn't hear it");
			return;
		}
		if (!id.isEmpty() && !claim_line(platform + ":" + id))
			return; // (another live Sintools Alerts reads it)
		if (sp.on) {
			if (sp.junk && st::spam::no_words(text)) {
				skipped("Skip Chat Spam: it has no words (only symbols, numbers or emoji)");
				return;
			}
			if (sp.repeats)
				text = st::spam::shorten(text);
			if (const char *why = g_spam.check(platform + ":" + login, st::spam::same_key(text), gfx::now_ms(), sp)) {
				skipped(why);
				return;
			}
		}
		text = spoken(text);
		if (text.isEmpty()) {
			skipped("it was only exclamation marks");
			return;
		}
		QString line = text.left(cfg.a.tts_max), speaker = platform + ":" + login;
		if (cfg.a.tts_automod && !id.isEmpty() && am::checks(platform, channel)) {
			std::weak_ptr<Ui> w = weak_from_this();
			QByteArray who = name.toUtf8();
			am::wait(id, [w, line, who, speaker, name](am::Verdict v) {
				auto u = w.lock();
				if (!u)
					return;
				if (v == am::Verdict::Left)
					u->chat_voice(speaker, name, line);
				else
					st::info("alerts: %s's chat message isn't read out: %s", who.constData(),
						 v == am::Verdict::Deleted ? "OBSPETS' Auto mod deleted it"
									   : "OBSPETS' Auto mod didn't answer in time");
			});
			return;
		}
		chat_voice(speaker, name, line);
	}

	void chat_voice(const QString &who, const QString &name, const QString &text)
	{
		if (!cfg.a.tts_chat)
			return; // (switched off while it waited for Auto mod)
		voices.push_back({who, name, text, gfx::now_ms()});
		while (voices.size() > 5) // (a busy chat: the oldest go, so what's read out is still what's said now)
			voices.pop_front();
		pump();
	}

	// The next chat line, when no alert is up and nothing is being read out
	void pump()
	{
		if (voicing || busy)
			return;
		while (!voices.empty() && gfx::now_ms() - voices.front().at > 60000)
			voices.pop_front();
		if (voices.empty())
			return;
		Voice v = std::move(voices.front());
		voices.pop_front();
		uint64_t t_now = gfx::now_ms();
		bool same = !said_who.isEmpty() && v.who == said_who && t_now - said_at < 30000;
		QString text = (cfg.a.tts_name && !same ? spoken_name(v.name) + ": " : QString()) + v.text;
		said_who = v.who;
		said_at = t_now;
		voicing = true;
		int vg = ++voice_gen;
		std::weak_ptr<Ui> w = weak_from_this();
		QString voice = cfg.a.voice;
		double speed = cfg.a.tts_speed, pitch = cfg.a.tts_pitch;
		cp::run_bg(cp::Pool::Images, [w, text, voice, speed, pitch, vg] {
			auto pcm = tts_render(text, voice, speed, pitch);
			cp::post_ui([w, pcm, vg] {
				auto u = w.lock();
				if (!u || u->voice_gen != vg)
					return;
				uint64_t ms = 0;
				if (obs_source_t *s = pcm ? obs_weak_source_get_source(u->weak) : nullptr) {
					play(s, *pcm, u->cfg.a.tts_volume, &u->audio_end);
					st::info("alerts: '%s' reads out a chat message (%.2f s at %.0f%%)", obs_source_get_name(s),
						 pcm->seconds(), u->cfg.a.tts_volume * 100);
					obs_source_release(s);
					uint64_t t = os_gettime_ns();
					ms = u->audio_end > t ? (u->audio_end - t) / 1000000 : 0;
				}
				QTimer::singleShot((int)ms + 400, host(), [w, vg] {
					auto u = w.lock();
					if (u && u->voice_gen == vg)
						u->voice_done();
				});
			});
		});
	}

	void voice_done()
	{
		voicing = false;
		if (alert_waits) {
			alert_waits = false;
			next();
		} else {
			pump();
		}
	}

	void play_voice(const Pcm &pcm)
	{
		obs_source_t *s = obs_weak_source_get_source(weak);
		if (!s)
			return;
		play(s, pcm, cfg.a.tts_volume, &audio_end);
		st::info("alerts: '%s' reads out the message (%.2f s at %.0f%%)", obs_source_get_name(s), pcm.seconds(),
			 cfg.a.tts_volume * 100);
		obs_source_release(s);
		uint64_t left_ms = audio_end > os_gettime_ns() ? (audio_end - os_gettime_ns()) / 1000000 : 0;
		keep_until = gfx::now_ms() + left_ms + 600;
	}

	void out_after(int id, int ms)
	{
		std::weak_ptr<Ui> w = weak_from_this();
		int g = gen;
		QTimer::singleShot(std::max(0, ms), host(), [w, g, id] {
			auto u = w.lock();
			if (u && u->gen == g && u->show_id == id)
				u->out(id);
		});
	}

	// the alert on screen goes (unless a voice is still speaking), then the next comes
	void out(int id, bool force = false)
	{
		uint64_t t = gfx::now_ms();
		if (!force && keep_until > t) {
			out_after(id, (int)std::min<uint64_t>(keep_until - t, 500)); // (it may come sooner: Auto mod answered)
			return;
		}
		show_id++; // (its timers do nothing now)
		now.reset();
		push({Cmd::Out});
		std::weak_ptr<Ui> w = weak_from_this();
		int g = gen;
		QTimer::singleShot(out_ms(look()) + (int)(cfg.a.gap * 1000), host(), [w, g] {
			auto u = w.lock();
			if (u && u->gen == g) {
				u->stop_video();
				u->next();
			}
		});
	}

	void skip()
	{
		if (now)
			out(show_id, true);
	}

	void replay()
	{
		if (!last)
			return;
		q.push_front(*last);
		q.front().made_up = true; // (no min, no pet check: asked for)
		if (!busy)
			next();
	}

	// ---- what comes over chat (the page's onMessage)
	void on_msg(const cp::Msg &m, const QHash<QString, QString> *extra = nullptr)
	{
		static const QRegularExpression ANON("^an?anonymousgifter$", QRegularExpression::CaseInsensitiveOption);
		static const QRegularExpression CHEER("^[a-z]+\\d+$", QRegularExpression::CaseInsensitiveOption);
		QString who = m.tag("display-name");
		if (who.isEmpty())
			who = m.tag("login");
		if (who.isEmpty())
			who = m.nick;
		if (ANON.match(who).hasMatch())
			who = "Anonymous";
		Alert a;
		a.name = who;
		a.platform = m.platform;
		auto num = [](long long n) { return QLocale().toString(n); };
		if (m.kick()) {
			if (m.cmd == "PRIVMSG") {
				chat_line(m, extra);
				return;
			}
			if (m.cmd == "ROOMSTATE")
				return;
			if (m.cmd == "REDEEM") {
				a.kind = "redeem";
				a.v.insert("reward", m.tag("reward-title"));
				a.msg = m.text;
				add(std::move(a));
				return;
			}
			if (m.cmd == "KICKS") {
				a.kind = "kicks";
				a.n = m.tag("kicks").toLongLong();
				a.v.insert("amount", num(a.n));
				a.v.insert("gift", m.tag("gift-name"));
				a.msg = m.text;
				add(std::move(a));
				return;
			}
			if (m.cmd == "USERNOTICE" && m.tag("msg-id") == "raid") { // (Kick calls a raid a host)
				a.kind = "host";
				a.n = m.tag("msg-param-viewerCount").toLongLong();
				a.v.insert("viewers", num(a.n));
				a.msg = m.text;
				add(std::move(a));
				return;
			}
		}
		if (m.cmd == "USERNOTICE") {
			QString id = m.tag("msg-id");
			QString plan = m.tag("msg-param-sub-plan");
			a.v.insert("tier", plan == "Prime" ? "Prime" : plan == "2000" ? "Tier 2" : plan == "3000" ? "Tier 3" : "");
			if (id == "sub" || id == "resub") {
				int months = std::max(1, m.tag("msg-param-cumulative-months").toInt());
				a.kind = id == "resub" || months > 1 ? "resub" : "sub";
				a.n = months;
				a.v.insert("months", months > 1 ? num(months) : "");
				int streak = m.tag("msg-param-streak-months").toInt();
				a.v.insert("streak", streak > 1 ? num(streak) : "");
				a.msg = m.text;
			} else if (id == "submysterygift") {
				a.kind = "bomb";
				a.n = std::max(1, m.tag("msg-param-mass-gift-count").toInt());
				a.v.insert("count", num(a.n));
				int total = m.tag("msg-param-sender-count").toInt();
				a.v.insert("total", total > 0 ? num(total) : "");
				mass_gifts.insert(m.tag("msg-param-community-gift-id"));
			} else if (id == "subgift") {
				if (mass_gifts.contains(m.tag("msg-param-community-gift-id")))
					return;
				QString to = m.tag("msg-param-recipient-display-name");
				a.kind = "gift";
				a.n = 1;
				a.v.insert("recipient", to.isEmpty() ? "someone" : to);
			} else if (id == "giftpaidupgrade" || id == "anongiftpaidupgrade" || id == "primepaidupgrade") {
				a.kind = "sub";
				a.n = 1;
			} else if (id == "raid") {
				QString name = m.tag("msg-param-displayName");
				if (!name.isEmpty())
					a.name = name;
				a.kind = "raid";
				a.n = m.tag("msg-param-viewerCount").toLongLong();
				a.v.insert("viewers", num(a.n));
			} else {
				return;
			}
			add(std::move(a));
		} else if (m.cmd == "PRIVMSG" && m.has("bits")) {
			a.kind = "bits";
			a.msg_id = m.tag("id");
			a.n = m.tag("bits").toLongLong();
			a.v.insert("amount", num(a.n));
			QStringList words;
			for (const QString &w : m.text.split(' '))
				if (!CHEER.match(w).hasMatch())
					words << w;
			a.msg = words.join(' ').trimmed();
			add(std::move(a));
		} else if (m.cmd == "PRIVMSG") {
			chat_line(m, extra);
		}
	}

	// ---- what comes over EventSub (the signed-in Twitch channel's)
	void on_event(const QString &type, const QJsonObject &ev)
	{
		auto num = [](long long n) { return QLocale().toString(n); };
		Alert a;
		a.name = ev.value("user_name").toString();
		a.platform = "twitch";
		if (type == "channel.follow") {
			a.kind = "follow";
		} else if (type == "channel.channel_points_custom_reward_redemption.add") {
			QJsonObject r = ev.value("reward").toObject();
			a.kind = "redeem";
			a.n = r.value("cost").toInteger();
			a.v.insert("reward", r.value("title").toString());
			a.v.insert("cost", num(a.n));
			a.msg = ev.value("user_input").toString();
		} else if (type.startsWith("channel.hype_train.")) {
			QString phase = type.mid(19);
			int level = std::max(1, ev.value("level").toInt());
			QString id = ev.value("id").toString();
			if (phase == "progress" && id == hype_id && level <= hype_level)
				return; // only level-ups
			if (phase == "end") {
				hype_id.clear();
				hype_level = 0;
			} else {
				hype_id = id;
				hype_level = level;
			}
			a.kind = "hype";
			a.name = "Hype train";
			a.n = level;
			a.v.insert("status", phase == "begin" ? "started at" : phase == "progress" ? "reached" : "ended at");
			a.v.insert("level", num(level));
		} else if (type == "channel.bits.use") {
			QString t = ev.value("type").toString();
			QJsonObject p = ev.value("power_up").toObject();
			QString pt = p.value("type").toString();
			QString what = t == "custom_power_up" ? ev.value("custom_power_up").toObject().value("title").toString()
				       : t != "power_up"               ? QString()
				       : pt == "celebration"           ? "an On-screen Celebration"
				       : pt == "gigantify_an_emote"    ? "Gigantify"
				       : pt == "message_effect"        ? "a message effect"
								       : "a power-up";
			if (what.isEmpty())
				return; // cheers come over chat
			a.kind = "power";
			a.n = ev.value("bits").toInteger();
			a.v.insert("power", what);
			a.v.insert("amount", num(a.n));
			a.msg = ev.value("message").toObject().value("text").toString();
		} else if (type == "channel.charity_campaign.donate") {
			QJsonObject m = ev.value("amount").toObject();
			double n = m.value("value").toDouble() / std::pow(10.0, m.value("decimal_places").toInt());
			QString cur = m.value("currency").toString();
			QString sym = cur.isEmpty() || cur == "USD" ? "$" : cur == "EUR" ? QString::fromUtf8("\xE2\x82\xAC")
								 : cur == "GBP" ? QString::fromUtf8("\xC2\xA3")
										: cur + " ";
			a.kind = "charity";
			a.n = (long long)n;
			a.v.insert("amount", QLocale().toCurrencyString(n, sym));
			a.v.insert("charity", ev.value("charity_name").toString());
		} else if (type == "channel.shoutout.receive") {
			a.kind = "shoutout";
			a.name = ev.value("from_broadcaster_user_name").toString();
			a.n = ev.value("viewer_count").toInteger();
			a.v.insert("viewers", num(a.n));
		} else {
			return;
		}
		if (a.name.isEmpty())
			a.name = ev.value("user_login").toString();
		if (a.name.isEmpty())
			a.name = "Someone";
		add(std::move(a));
	}

	// ---- a tip from another site (tips/)
	void on_tip(const tips::Tip &t)
	{
		Alert a;
		a.kind = t.kind == "charity" ? "charity" : "tip";
		a.name = t.name;
		a.msg = t.msg;
		a.n = std::llround(t.usd);
		a.made_up = t.test;
		a.v.insert("amount", t.amount_text);
		a.v.insert("via", tips::service_name(t.service));
		a.v.insert("gift", t.gift);
		if (a.kind == "charity")
			a.v.insert("charity", t.charity);
		add(std::move(a));
	}

	// ---- YouTube's, from the YouTube reader (only what happens now: a chat that just started, or the
	//      reader catching up, also sends old lines)
	void on_youtube(const QString &call, const QJsonObject &args)
	{
		if (call != "youtube")
			return;
		qint64 now = QDateTime::currentMSecsSinceEpoch();
		for (auto v : args.value("lines").toArray()) {
			QJsonObject l = v.toObject();
			QString id = l.value("id").toString(), k = l.value("kind").toString();
			qint64 ts = (qint64)l.value("ts").toDouble();
			if (k == "chat") { // (read out, if that's on)
				if (cfg.a.tts_chat && !cfg.test && !id.isEmpty() && !l.value("old").toBool() && !(ts > 0 && now - ts > 60000)) {
					QString name = yt::plain_name(l.value("user").toString());
					chat_say("youtube", id, name, name.toLower(), l.value("text").toString(), QString(), QString(), nullptr);
				}
				continue;
			}
			if (k != "superchat" && k != "sticker" && k != "member" && k != "gifting")
				continue;
			if (id.isEmpty() || yt_seen.contains(id) || l.value("old").toBool() || (ts > 0 && now - ts > 120000))
				continue;
			yt_seen.insert(id);
			if (yt_seen.size() > 20000)
				yt_seen.clear();
			Alert a;
			a.name = yt::plain_name(l.value("user").toString());
			if (a.name.isEmpty())
				a.name = "Someone";
			a.platform = "youtube";
			QString text = l.value("text").toString();
			if (k == "superchat" || k == "sticker") {
				a.msg_id = id; // (Auto mod checks a Super Chat's line like any other)
				a.kind = "superchat";
				a.v.insert("what", k == "sticker" ? "Super Sticker" : "Super Chat");
				a.v.insert("amount", l.value("amount").toString());
				a.n = std::llround(tips::to_usd(l.value("micros").toDouble() / 1e6, l.value("currency").toString()));
				if (k == "superchat")
					a.msg = text;
			} else if (k == "member") {
				a.kind = "member";
				a.v.insert("level", l.value("level").toString());
			} else {
				static const QRegularExpression N("(\\d+)");
				a.kind = "ytgift";
				a.n = l.contains("count") ? (long long)l.value("count").toDouble()
							  : std::max(1LL, N.match(text).captured(1).toLongLong());
				a.v.insert("count", QLocale().toString(a.n));
				a.v.insert("level", l.value("level").toString());
			}
			add(std::move(a));
		}
	}

	// ---- made-up alerts, for placing it (the kinds that are on, in turn)
	void sample(const QString &kind = {})
	{
		if (!kind.isEmpty()) {
			Alert a = sample_of(kind);
			q.push_back(std::move(a));
			if (!busy)
				next();
			return;
		}
		for (size_t tries = 0; tries < st::ALERT_KIND_COUNT; tries++) {
			const char *k = st::ALERT_KINDS[test_i++ % st::ALERT_KIND_COUNT].id;
			if (cfg.a.of(k).on) {
				add(sample_of(k));
				return;
			}
		}
	}
};

std::vector<std::weak_ptr<Ui>> g_uis;

std::vector<std::shared_ptr<Ui>> live_uis()
{
	g_uis.erase(std::remove_if(g_uis.begin(), g_uis.end(), [](auto &w) { return w.expired(); }), g_uis.end());
	std::vector<std::shared_ptr<Ui>> out;
	for (auto &w : g_uis)
		if (auto u = w.lock())
			if (u->has_cfg)
				out.push_back(std::move(u));
	return out;
}

// ------------------------------------------------------------------ the graphics side

struct GLayer {
	AlertLayer::Kind kind;
	gs_texture_t *tex = nullptr;
	int x = 0, y = 0, w = 0, h = 0, bx = 0, bw = 0;
	std::vector<gs_texture_t *> frames; // Image: every frame (tex is the first)
	std::vector<int> ends_ms;
	int loop_ms = 0;
	WeakSrc video;                // Image: a video, drawn into `tr` every frame
	gs_texrender_t *tr = nullptr;
	bool has_frame = false;       // (nothing until its first frame is decoded)
};

struct GCard {
	bool onyx = false;
	int anim = 0;
	float speed = 1;
	std::vector<GLayer> layers;
	uint64_t t0 = 0, out0 = 0;
	~GCard()
	{
		for (auto &l : layers) {
			if (l.frames.empty())
				gfx::free_tex(l.tex);
			for (auto &f : l.frames)
				gfx::free_tex(f);
			gs_texrender_destroy(l.tr);
		}
	}
};

const float DEG = 3.14159265f / 180;

struct AlertSrc {
	obs_source_t *self;
	std::shared_ptr<Shared> sh = std::make_shared<Shared>();
	std::shared_ptr<Ui> ui = std::make_shared<Ui>();
	std::unique_ptr<GCard> card; // graphics thread
	obs_hotkey_id hk_skip = OBS_INVALID_HOTKEY_ID, hk_replay = OBS_INVALID_HOTKEY_ID, hk_pause = OBS_INVALID_HOTKEY_ID;

	AlertSrc(obs_data_t *s, obs_source_t *src) : self(src)
	{
		ui->sh = sh;
		ui->weak = obs_source_get_weak_source(src);
		std::weak_ptr<Ui> w = ui;
		on_ui([w] {
			if (w.lock())
				g_uis.push_back(w);
		});
		import_legacy(s);
		update(s);
		register_keys(src);
	}

	// Skip, replay and pause, in Settings -> Hotkeys under this source
	void register_keys(obs_source_t *src)
	{
		hk_skip = obs_hotkey_register_source(src, "sintools_alerts.skip", "Skip the alert on screen",
						     [](void *d, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
							     if (pressed)
								     static_cast<AlertSrc *>(d)->on_key(0);
						     },
						     this);
		hk_replay = obs_hotkey_register_source(src, "sintools_alerts.replay", "Replay the last alert",
						       [](void *d, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
							       if (pressed)
								       static_cast<AlertSrc *>(d)->on_key(1);
						       },
						       this);
		hk_pause = obs_hotkey_register_source(src, "sintools_alerts.pause", "Pause or resume alerts (every Sintools Alerts)",
						      [](void *d, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
							      if (pressed)
								      static_cast<AlertSrc *>(d)->on_key(2);
						      },
						      this);
	}

	void on_key(int what)
	{
		std::weak_ptr<Ui> w = ui;
		on_ui([w, what] {
			auto u = w.lock();
			if (!u)
				return;
			if (what == 0)
				u->skip();
			else if (what == 1)
				u->replay();
			else
				st::alerts_patch(u->cfg.a.paused ? "{\"paused\":false}" : "{\"paused\":true}");
		});
	}

	// Before the settings page had alerts, each source had its own hold, smallest cheer, sound
	// switch and follows switch: the first source with any moves them onto the page (once), and
	// every source drops its own.
	void import_legacy(obs_data_t *s)
	{
		const char *KEYS[] = {"hold", "minbits", "sound_on", "follows"};
		bool any = false;
		for (const char *k : KEYS)
			any = any || obs_data_has_user_value(s, k);
		if (!any)
			return;
		double hold = obs_data_has_user_value(s, "hold") ? obs_data_get_double(s, "hold") : 5;
		long long minbits = obs_data_has_user_value(s, "minbits") ? obs_data_get_int(s, "minbits") : 1;
		bool sound_on = !obs_data_has_user_value(s, "sound_on") || obs_data_get_bool(s, "sound_on");
		bool follows = !obs_data_has_user_value(s, "follows") || obs_data_get_bool(s, "follows");
		for (const char *k : KEYS)
			obs_data_erase(s, k);
		// (later, on the UI thread: this runs while OBS makes the source, and the import tells
		// every alert source)
		on_ui([hold, minbits, sound_on, follows] {
			if (!st::alerts_imported())
				st::alerts_import_legacy(std::clamp(hold, 1.0, 60.0), std::max(1ll, minbits), sound_on, follows);
		});
	}

	~AlertSrc()
	{
		for (obs_hotkey_id id : {hk_skip, hk_replay, hk_pause})
			if (id != OBS_INVALID_HOTKEY_ID)
				obs_hotkey_unregister(id);
		obs_enter_graphics();
		card.reset();
		obs_leave_graphics();
	}

	void update(obs_data_t *s)
	{
		Cfg c = read_cfg(s);
		sh->w = (uint32_t)c.width;
		sh->h = (uint32_t)c.height;
		std::weak_ptr<Ui> w = ui;
		on_ui([w, c] {
			if (auto u = w.lock())
				u->apply(c);
		});
	}

	void render()
	{
		std::vector<Cmd> cmds;
		{
			std::lock_guard<std::mutex> g(sh->mu);
			cmds.swap(sh->cmds);
		}
		uint64_t now = gfx::now_ms();
		for (Cmd &c : cmds) {
			if (c.k == Cmd::Clear) {
				card.reset();
			} else if (c.k == Cmd::Out) {
				if (card && !card->out0)
					card->out0 = now;
			} else if (c.card) {
				auto g = std::make_unique<GCard>();
				g->onyx = c.card->onyx;
				g->anim = c.anim;
				g->speed = (float)c.speed;
				g->t0 = now;
				for (auto &l : c.card->layers) {
					GLayer gl;
					gl.kind = l.kind;
					gl.x = l.x;
					gl.y = l.y;
					gl.w = l.img.width();
					gl.h = l.img.height();
					if (l.kind == AlertLayer::Image)
						gl.video = c.video;
					gl.bx = l.bx;
					gl.bw = l.bw;
					if (l.anim && l.anim->frames.size() > 1) {
						for (const QImage &f : l.anim->frames)
							gl.frames.push_back(gfx::upload(f));
						gl.ends_ms.assign(l.anim->ends_ms.begin(), l.anim->ends_ms.end());
						gl.loop_ms = std::max(1, l.anim->loop_ms);
						gl.tex = gl.frames[0];
					} else {
						gl.tex = gfx::upload(l.img);
					}
					g->layers.push_back(std::move(gl));
				}
				card = std::move(g);
			}
		}
		cmds.clear();
		if (!card)
			return;
		int gone = card->anim == 2 ? 0 : (int)(700 / card->speed);
		if (card->out0 && (int)(now - card->out0) >= gone) {
			card.reset();
			return;
		}
		for (GLayer &l : card->layers)
			if (l.video)
				draw_video(l);
		if (!gfx::begin())
			return;
		if (card->anim == 0)
			card->onyx ? draw_onyx(now) : draw_paper(now);
		else
			draw_plain(now);
		gfx::end();
	}

	// The video's current frame, fitted into the picture's place, premultiplied like the rest
	void draw_video(GLayer &l)
	{
		obs_source_t *v = obs_weak_source_get_source(l.video.get());
		if (!v)
			return;
		uint32_t vw = obs_source_get_width(v), vh = obs_source_get_height(v);
		if (vw && vh && l.w > 0 && l.h > 0) {
			if (!l.tr)
				l.tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
			gs_texrender_reset(l.tr);
			if (gs_texrender_begin(l.tr, (uint32_t)l.w, (uint32_t)l.h)) {
				vec4 clear;
				vec4_zero(&clear);
				gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
				gs_ortho(0.0f, (float)vw, 0.0f, (float)vh, -100.0f, 100.0f);
				bool srgb = gs_framebuffer_srgb_enabled();
				gs_enable_framebuffer_srgb(false);
				gs_blend_state_push();
				gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
				obs_source_video_render(v);
				gs_blend_state_pop();
				gs_enable_framebuffer_srgb(srgb);
				gs_texrender_end(l.tr);
				l.has_frame = true;
			}
		}
		obs_source_release(v);
	}

	gs_texture_t *frame_of(GLayer &l, uint64_t now)
	{
		if (l.video)
			return l.has_frame ? gs_texrender_get_texture(l.tr) : nullptr;
		if (l.frames.empty())
			return l.tex;
		int t = (int)((now - card->t0) % (uint64_t)l.loop_ms);
		for (size_t i = 0; i < l.ends_ms.size(); i++)
			if (t < l.ends_ms[i])
				return l.frames[i];
		return l.frames.back();
	}

	// "fade" and "none": every layer as it settles (the seal turned 2 degrees), faded in and out
	void draw_plain(uint64_t now)
	{
		float sp = card->speed;
		float op = 1;
		if (card->anim == 1) {
			float in = gfx::ease(gfx::clamp01((now - card->t0) * sp / 400.f));
			float out = card->out0 ? gfx::ease(gfx::clamp01((now - card->out0) * sp / 600.f)) : 0;
			op = in * (1 - out);
		}
		for (GLayer &l : card->layers) {
			if (l.kind == AlertLayer::Seal)
				gfx::draw_xf(l.tex, (float)l.x, (float)l.y, 1, 1, -2 * DEG, op);
			else
				gfx::draw(frame_of(l, now), (float)l.x, (float)l.y, op);
		}
	}

	void draw_paper(uint64_t now)
	{
		float t = (float)(now - card->t0) * card->speed;
		float out = card->out0 ? gfx::ease(gfx::clamp01((now - card->out0) * card->speed / 550.f)) : 0;
		float op = 1 - out, dy = -10 * out;
		for (GLayer &l : card->layers) {
			if (l.kind == AlertLayer::Seal) {
				// stamp: .5s; 0%: invisible, 1.6x, -9deg; 24%: .94x, -2deg; 42%: 1.02x, -2.5deg; 100%: 1x, -2deg
				float p = gfx::clamp01(t / 500);
				auto seg = [](float a, float b, float p) { return gfx::bezier(.3f, 0, .2f, 1, gfx::clamp01((p - a) / (b - a))); };
				float o, s, r;
				if (p < .24f) {
					float e = seg(0, .24f, p);
					o = e;
					s = gfx::lerp(1.6f, .94f, e);
					r = gfx::lerp(-9, -2, e);
				} else if (p < .42f) {
					float e = seg(.24f, .42f, p);
					o = 1;
					s = gfx::lerp(.94f, 1.02f, e);
					r = gfx::lerp(-2, -2.5f, e);
				} else {
					float e = seg(.42f, 1, p);
					o = 1;
					s = gfx::lerp(1.02f, 1, e);
					r = gfx::lerp(-2.5f, -2, e);
				}
				gfx::draw_xf(l.tex, (float)l.x, l.y + dy, s, s, r * DEG, o * op);
			} else if (l.kind == AlertLayer::Strip) {
				// wipe: 1.05s after .12s; a soft edge (a quarter of its width) going left to right
				float q = gfx::bezier(.35f, .1f, .25f, 1, gfx::clamp01((t - 120) / 1050));
				gfx::Wipe w;
				w.edge = -.3f + 1.6f * q;
				w.half_soft = .13f;
				w.u0 = (float)l.bx / l.w;
				w.inv_w = (float)l.w / std::max(1, l.bw);
				if (q >= 1)
					gfx::draw(l.tex, (float)l.x, l.y + dy, op);
				else
					gfx::draw(l.tex, (float)l.x, l.y + dy, op, &w);
			} else if (l.kind == AlertLayer::Image) {
				gfx::draw(frame_of(l, now), (float)l.x, l.y + dy, op * gfx::ease(gfx::clamp01(t / 400)));
			}
		}
	}

	void draw_onyx(uint64_t now)
	{
		float t = (float)(now - card->t0) * card->speed;
		float cin = gfx::ease(gfx::clamp01(t / 450));
		float out = card->out0 ? gfx::ease(gfx::clamp01((now - card->out0) * card->speed / 600.f)) : 0;
		float op = cin * (1 - out);
		auto fade = [&](float delay) { return gfx::ease(gfx::clamp01((t - delay) / 600)); };
		for (GLayer &l : card->layers) {
			switch (l.kind) {
			case AlertLayer::Scrim:
				gfx::draw(l.tex, (float)l.x, (float)l.y, op);
				break;
			case AlertLayer::Image:
				gfx::draw(frame_of(l, now), (float)l.x, (float)l.y, op);
				break;
			case AlertLayer::Name: { // settles: .7s, up 8px
				float e = gfx::bezier(.2f, .8f, .2f, 1, gfx::clamp01(t / 700));
				gfx::draw(l.tex, (float)l.x, l.y + 8 * (1 - e), op * e);
				break;
			}
			case AlertLayer::Rule: { // drawn out from the middle: .6s after .15s
				float e = gfx::bezier(.3f, .7f, .2f, 1, gfx::clamp01((t - 150) / 600));
				if (e > 0)
					gfx::draw_xf(l.tex, (float)l.x, (float)l.y, e, 1, 0, op);
				break;
			}
			case AlertLayer::What:
				gfx::draw(l.tex, (float)l.x, (float)l.y, op * fade(300));
				break;
			case AlertLayer::Msg:
				gfx::draw(l.tex, (float)l.x, (float)l.y, op * fade(450));
				break;
			default:
				break;
			}
		}
	}

	obs_properties_t *properties()
	{
		obs_properties_t *p = obs_properties_create();
		obs_properties_add_text(p, "note",
					"Native OBS alerts with audio on this source's fader. Configure text, sounds, images, "
					"TTS, colors, and placement in Tools → Sintools: Settings → Alerts.",
					OBS_TEXT_INFO);
		obs_properties_add_button2(p, "open", "Open Alert Settings",
					   [](obs_properties_t *, obs_property_t *, void *) {
						   st::open_settings("alerts");
						   return false;
					   },
					   nullptr);
		// The channels are the signed-in ones. A channel box shows only for a platform that isn't
		// signed in (then the alerts come from that channel's public chat: subs, bits, raids)
		ov::Account acct = ov::account();
		auto channel = [&](const char *on, const char *on_name, const char *key, const char *pf, const std::string &me) {
			obs_properties_add_bool(p, on, on_name);
			if (!me.empty()) {
				std::string note = std::string(pf) + " channel: " + me + " (the one you're signed in to)";
				obs_property_t *i = obs_properties_add_text(p, (std::string(key) + "_signed_in").c_str(),
									     note.c_str(), OBS_TEXT_INFO);
				obs_property_text_set_info_word_wrap(i, true);
			} else {
				obs_properties_add_text(p, key,
							(std::string(pf) + " Channel (used until you sign in to " + pf +
							 " under Settings → Accounts)").c_str(),
							OBS_TEXT_DEFAULT);
			}
		};
		channel("twitch_on", "Twitch Alerts", "channel", "Twitch", acct.twitch_login);
		channel("kick_on", "Kick Alerts", "kick", "Kick", acct.kick_login);
		obs_properties_add_bool(p, "youtube_on", "YouTube Alerts (Super Chats & Members)");
		obs_properties_add_bool(p, "tips_on", "Tips & Donations");
		obs_property_t *sty = obs_properties_add_list(p, "style", "Theme", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(sty, "Paper (red seal and paper strip)", "paper");
		obs_property_list_add_string(sty, "Onyx (centered serif name on dark scrim)", "onyx");
		obs_properties_add_path(p, "sound", "Override Alert Sound (empty: the settings page's)",
					OBS_PATH_FILE, "Sound (*.wav *.mp3 *.m4a *.flac *.ogg)", nullptr);
		obs_properties_add_text(p, "pet", "Pet Whose Reaction Replaces the Sound (empty: any in the live scene)",
					OBS_TEXT_DEFAULT);
		obs_properties_add_int(p, "width", "Width", 300, 4096, 10);
		obs_properties_add_int(p, "height", "Height", 100, 4096, 10);
		obs_properties_add_bool(p, "test", "Show Test Alerts");
		return p;
	}
};

void defaults(obs_data_t *s)
{
	obs_data_set_default_string(s, "channel", "");
	obs_data_set_default_string(s, "kick", "");
	obs_data_set_default_bool(s, "twitch_on", true);
	obs_data_set_default_bool(s, "kick_on", true);
	obs_data_set_default_bool(s, "youtube_on", true);
	obs_data_set_default_bool(s, "tips_on", true);
	// (new sources start with the settings page's look)
	obs_data_set_default_string(s, "style",
				    QJsonDocument::fromJson(QByteArray::fromStdString(st::alerts_json()))
						    .object()
						    .value("look")
						    .toString() == "paper"
					    ? "paper"
					    : "onyx");
	obs_data_set_default_string(s, "sound", "");
	obs_data_set_default_string(s, "pet", "");
	obs_data_set_default_int(s, "width", 1000);
	obs_data_set_default_int(s, "height", 320);
	obs_data_set_default_bool(s, "test", false);
}

// The size of the first Sintools Alerts source with this look (the preview's), else 1000 x 320
struct FindSize {
	bool onyx;
	int w = 0, h = 0;
};

} // namespace

namespace {

void register_alert_type(bool old)
{
	obs_source_info si = {};
	si.id = old ? OLD_ID : ID;
	si.type = OBS_SOURCE_TYPE_INPUT;
	si.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW | (old ? OBS_SOURCE_CAP_DISABLED : 0);
	si.icon_type = OBS_ICON_TYPE_TEXT;
	si.get_name = old ? +[](void *) { return "Sintools Alerts (old)"; } : +[](void *) { return "Sintools Alerts"; };
	si.create = [](obs_data_t *s, obs_source_t *src) -> void * { return new AlertSrc(s, src); };
	si.destroy = [](void *d) { delete static_cast<AlertSrc *>(d); };
	si.get_defaults = defaults;
	si.get_properties = [](void *d) -> obs_properties_t * {
		return d ? static_cast<AlertSrc *>(d)->properties() : obs_properties_create();
	};
	si.update = [](void *d, obs_data_t *s) { static_cast<AlertSrc *>(d)->update(s); };
	si.video_render = [](void *d, gs_effect_t *) { static_cast<AlertSrc *>(d)->render(); };
	si.get_width = [](void *d) { return static_cast<AlertSrc *>(d)->sh->w.load(); };
	si.get_height = [](void *d) { return static_cast<AlertSrc *>(d)->sh->h.load(); };
	obs_register_source(&si);
}

} // namespace

bool is_alert_id(const char *id)
{
	return id && (strcmp(id, ID) == 0 || strcmp(id, OLD_ID) == 0);
}

void register_alert_source()
{
	for (bool old : {false, true})
		register_alert_type(old);
}

void alert_sources_reapply()
{
	for (auto &u : live_uis())
		u->apply(u->cfg);
}

// ------------------------------------------------------------------ the settings page's side

std::string tts_voices_json()
{
	QJsonArray a;
	for (const QString &v : tts_voices())
		a.append(v);
	for (const auto &v : QJsonDocument::fromJson(QByteArray::fromStdString(tts::voices_json())).array())
		a.append(v); // the downloaded AI voices, as {"id","label","group"}
	return QJsonDocument(a).toJson(QJsonDocument::Compact).toStdString();
}

namespace {
// Every Sintools Alerts source, referenced (release each).
std::vector<obs_source_t *> alert_sources()
{
	std::vector<obs_source_t *> v;
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			if (is_alert_id(obs_source_get_unversioned_id(s)))
				if (obs_source_t *r = obs_source_get_ref(s))
					static_cast<std::vector<obs_source_t *> *>(p)->push_back(r);
			return true;
		},
		&v);
	return v;
}
} // namespace

std::string alert_looks_json()
{
	int paper = 0, onyx = 0;
	for (obs_source_t *s : alert_sources()) {
		obs_data_t *set = obs_source_get_settings(s);
		(st::str(set, "style") == "onyx" ? onyx : paper)++;
		obs_data_release(set);
		obs_source_release(s);
	}
	return "{\"paper\":" + std::to_string(paper) + ",\"onyx\":" + std::to_string(onyx) + "}";
}

void alerts_set_look(bool onyx)
{
	on_ui([onyx] {
		for (obs_source_t *s : alert_sources()) {
			obs_data_t *set = obs_source_get_settings(s);
			bool was = st::str(set, "style") == "onyx";
			obs_data_release(set);
			if (was != onyx) {
				obs_data_t *d = obs_data_create();
				obs_data_set_string(d, "style", onyx ? "onyx" : "paper");
				obs_source_update(s, d); // (saved with the scene collection)
				obs_data_release(d);
				st::info("alerts: '%s' takes the %s look", obs_source_get_name(s), onyx ? "Onyx" : "Paper");
			}
			obs_source_release(s);
		}
	});
}

// ------------------------------------------------------------------ is the sound heard?

namespace {
// The audio track (1-6) the stream uses: Advanced output's "Audio Track", else track 1.
int stream_track()
{
	config_t *c = obs_frontend_get_profile_config();
	if (!c)
		return 1;
	const char *mode = config_get_string(c, "Output", "Mode");
	if (mode && strcmp(mode, "Advanced") == 0) {
		int t = (int)config_get_int(c, "AdvOut", "TrackIndex");
		return t >= 1 && t <= MAX_AUDIO_MIXES ? t : 1;
	}
	return 1;
}

struct AudioTask {
	std::string fix; // "" (only look), "monitor", "unmute", "track"
	std::string json;
};

void audio_on_ui(void *p)
{
	auto *t = static_cast<AudioTask *>(p);
	int track = stream_track();
	QJsonArray srcs;
	for (obs_source_t *s : alert_sources()) {
		const char *name = obs_source_get_name(s);
		if (t->fix == "monitor" && obs_source_get_monitoring_type(s) != OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT) {
			obs_source_set_monitoring_type(s, OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT);
			st::info("alerts: '%s' monitored (Monitor and Output), from the settings page", name);
		} else if (t->fix == "unmute") {
			if (obs_source_muted(s))
				obs_source_set_muted(s, false);
			if (obs_source_get_volume(s) < 0.001f)
				obs_source_set_volume(s, 1.f);
			st::info("alerts: '%s' unmuted, from the settings page", name);
		} else if (t->fix == "track" && !(obs_source_get_audio_mixers(s) & (1u << (track - 1)))) {
			obs_source_set_audio_mixers(s, obs_source_get_audio_mixers(s) | (1u << (track - 1)));
			st::info("alerts: '%s' on track %d (the stream's), from the settings page", name, track);
		}
		obs_monitoring_type m = obs_source_get_monitoring_type(s);
		QJsonObject o;
		o["name"] = QString::fromUtf8(name);
		o["live"] = obs_source_active(s); // (in the program scene: only then is it in the stream's mix)
		o["muted"] = obs_source_muted(s);
		o["volume"] = (double)obs_source_get_volume(s);
		o["monitor"] = m == OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT ? "both"
			       : m == OBS_MONITORING_TYPE_MONITOR_ONLY    ? "me"
									  : "off";
		o["onTrack"] = (obs_source_get_audio_mixers(s) & (1u << (track - 1))) != 0;
		srcs.append(o);
		obs_source_release(s);
	}
	const char *dev_name = nullptr, *dev_id = nullptr;
	obs_get_audio_monitoring_device(&dev_name, &dev_id);
	QJsonObject j;
	j["sources"] = srcs;
	j["track"] = track;
	j["device"] = QString::fromUtf8(dev_id && strcmp(dev_id, "default") != 0 && dev_name ? dev_name : "Default");
	j["streaming"] = obs_frontend_streaming_active();
	t->json = QJsonDocument(j).toJson(QJsonDocument::Compact).toStdString();
}
} // namespace

std::string alert_audio_json(const std::string &fix)
{
	AudioTask t{fix, {}};
	obs_queue_task(OBS_TASK_UI, audio_on_ui, &t, true);
	return t.json.empty() ? "{\"sources\":[]}" : t.json;
}

std::string alert_preview_png(bool onyx, const std::string &kind, int w, int h)
{
	if (w < 300 || h < 100) {
		FindSize f{onyx};
		obs_enum_sources(
			[](void *p, obs_source_t *s) {
				auto *f = static_cast<FindSize *>(p);
				const char *id = obs_source_get_unversioned_id(s);
				if (!is_alert_id(id))
					return true;
				obs_data_t *set = obs_source_get_settings(s);
				bool o = st::str(set, "style") == "onyx";
				if (o == f->onyx) {
					f->w = (int)obs_data_get_int(set, "width");
					f->h = (int)obs_data_get_int(set, "height");
				}
				obs_data_release(set);
				return o != f->onyx;
			},
			&f);
		w = f.w ? f.w : 1000;
		h = f.h ? f.h : 320;
	}
	w = std::clamp(w, 300, 1920);
	h = std::clamp(h, 100, 1080);
	AlertCfg c = read_alerts();
	QString k = QString::fromStdString(kind);
	if (!c.ev.count(k))
		k = "follow";
	const EvCfg &e = c.of(k);
	auto img = load_alert_image(QString::fromStdString(st::alert_file_path(e.image.toStdString())), (int)(w * .6),
				    (int)(h * .5));
	auto card = paint_alert(text_of(sample_of(k), c), c.look(onyx).style, w, h, img);
	if (!card)
		return "";
	QImage still = alert_still(*card, w, h);
	QByteArray png;
	QBuffer buf(&png);
	buf.open(QIODevice::WriteOnly);
	if (!still.save(&buf, "PNG"))
		return "";
	return png.toStdString();
}

std::string alert_file_ext(bool image, const std::string &bytes)
{
	QByteArray b = QByteArray::fromStdString(bytes);
	if (!image)
		return sound_file_ext(b);
	VideoInfo vi;
	if (probe_video(b, vi))
		return b.startsWith("\x1A\x45\xDF\xA3") ? "webm" : "mp4";
	QBuffer buf(&b);
	buf.open(QIODevice::ReadOnly);
	QImageReader r(&buf);
	r.setAllocationLimit(128);
	QByteArray fmt = r.format().toLower();
	if (r.read().isNull())
		return "";
	return fmt == "png" ? "png" : fmt == "jpeg" || fmt == "jpg" ? "jpg" : fmt == "gif" ? "gif" : fmt == "webp" ? "webp" : "";
}

void alert_audio_stop()
{
	{
		std::lock_guard<std::mutex> g(feed_mu);
		feed_quit = true;
	}
	feed_cv.notify_all();
	if (feed_thread.joinable())
		feed_thread.join();
}

bool alerts_do(const std::string &what, const std::string &kind)
{
	if (what != "test" && what != "skip" && what != "replay" && what != "clear")
		return false;
	QString k = QString::fromStdString(kind);
	on_ui([what, k] {
		for (auto &u : live_uis()) {
			if (what == "test")
				u->sample(k);
			else if (what == "skip")
				u->skip();
			else if (what == "replay")
				u->replay();
			else
				u->clear(false);
		}
	});
	return true;
}

int alerts_show(const QString &kind, const QString &name, const QString &msg, const QHash<QString, QString> &vars)
{
	if (!st::ALERT_KIND_COUNT || kind.isEmpty())
		return 0;
	auto uis = live_uis();
	for (auto &u : uis) {
		Alert a;
		a.kind = kind;
		a.name = name.isEmpty() ? QString("Someone") : name;
		a.msg = msg;
		a.v = vars;
		a.made_up = true; // (asked for: no smallest amount, no pet check)
		u->q.push_back(std::move(a));
		if (!u->busy)
			u->next();
	}
	return (int)uis.size();
}

} // namespace ov
