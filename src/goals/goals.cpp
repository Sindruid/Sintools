// Sintools Goals: the goals, their progress and the counting (see goals.hpp).
#include "goals.hpp"
#include "activity/collect.hpp"
#include "async.hpp"
#include "chat/api.hpp"
#include "feed.hpp"
#include "overlay/audio.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/platform.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <cstring>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

namespace goals {

const char *KIND_IDS[KIND_COUNT] = {"follow", "sub", "tip", "raid", "redeem", "charity"};
static const char *PF_IDS[3] = {"twitch", "kick", "youtube"};

QString pf_name(int pf)
{
	return pf == TW ? "Twitch" : pf == KK ? "Kick" : pf == YT ? "YouTube" : "Added by hand";
}

// ------------------------------------------------------------------ JSON

namespace {

QString color_str(const QColor &c)
{
	return c.name(QColor::HexRgb);
}

QColor color_of(const QJsonObject &o, const char *k, const QColor &d)
{
	QColor c(o.value(k).toString());
	return c.isValid() ? c : d;
}

int clampi(const QJsonObject &o, const char *k, int d, int lo, int hi)
{
	return std::clamp(o.value(k).toInt(d), lo, hi);
}

double clampd(const QJsonObject &o, const char *k, double d, double lo, double hi)
{
	double v = o.value(k).toDouble(d);
	return std::isfinite(v) ? std::clamp(v, lo, hi) : d;
}

QString text_of(const QJsonObject &o, const char *k, const QString &d, int max)
{
	return o.contains(k) ? o.value(k).toString().left(max) : d;
}

qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}

} // namespace

QJsonObject Goal::to_json() const
{
	QJsonObject count;
	for (int k = 0; k < KIND_COUNT; k++) {
		QJsonObject row;
		for (int p = 0; p < 3; p++)
			row[PF_IDS[p]] = w[k][p];
		count[KIND_IDS[k]] = row;
	}
	QJsonArray ms;
	for (const Milestone &m : milestones)
		ms.append(QJsonObject{{"at", m.at}, {"label", m.label}});
	return QJsonObject{
		{"id", id},
		{"name", name},
		{"count", count},
		{"resubs", resubs},
		{"tiers", tiers},
		{"raidViewers", raid_viewers},
		{"reward", reward},
		{"followTotal", follow_total},
		{"liveOnly", live_only},
		{"target", target},
		{"milestones", ms},
		{"barTo", bar_to},
		{"atEnd", at_end},
		{"reset", reset},
		{"step", step},
		{"format", format},
		{"prefix", prefix},
		{"suffix", suffix},
		{"decimals", decimals},
		{"compact", compact},
		{"style", style},
		{"font", font},
		{"weight", weight},
		{"textSize", text_size},
		{"thickness", thickness},
		{"radius", radius},
		{"inset", inset},
		{"outline", outline},
		{"track", color_str(track)},
		{"trackA", track_a},
		{"fill", color_str(fill)},
		{"fill2", color_str(fill2)},
		{"gradient", gradient},
		{"text", color_str(text)},
		{"outlineC", color_str(outline_c)},
		{"outlineA", outline_a},
		{"split", split},
		{"twitchC", color_str(pf_c[TW])},
		{"kickC", color_str(pf_c[KK])},
		{"youtubeC", color_str(pf_c[YT])},
		{"manualC", color_str(pf_c[MAN])},
		{"panel", panel},
		{"panelC", color_str(panel_c)},
		{"panelA", panel_a},
		{"panelPad", panel_pad},
		{"panelRadius", panel_radius},
		{"shine", shine},
		{"stripes", stripes},
		{"gloss", gloss},
		{"glow", glow},
		{"ticks", ticks},
		{"tickLabels", tick_labels},
		{"shadow", shadow},
		{"align", align},
		{"title", t_title},
		{"numbers", t_numbers},
		{"foot", t_foot},
		{"legend", legend},
		{"speed", speed},
		{"popups", popups},
		{"hideIdle", hide_idle},
		{"celebrate", celebrate},
		{"confetti", confetti},
		{"milestoneFx", milestone_fx},
		{"reachedText", reached_text},
		{"sound", sound},
		{"volume", volume},
	};
}

Goal Goal::from_json(const QJsonObject &o, const Goal &b)
{
	Goal g = b;
	g.id = text_of(o, "id", b.id, 40);
	g.name = text_of(o, "name", b.name, 80).trimmed();
	QJsonObject count = o.value("count").toObject();
	for (int k = 0; k < KIND_COUNT; k++) {
		QJsonObject row = count.value(KIND_IDS[k]).toObject();
		for (int p = 0; p < 3; p++)
			g.w[k][p] = clampd(row, PF_IDS[p], b.w[k][p], 0, 1e6);
	}
	g.resubs = o.value("resubs").toBool(b.resubs);
	g.tiers = clampi(o, "tiers", b.tiers, 0, 2);
	g.raid_viewers = o.value("raidViewers").toBool(b.raid_viewers);
	g.reward = text_of(o, "reward", b.reward, 300);
	g.follow_total = o.value("followTotal").toBool(b.follow_total);
	g.live_only = o.value("liveOnly").toBool(b.live_only);
	g.target = clampd(o, "target", b.target, 0.01, 1e12);
	if (o.contains("milestones")) {
		g.milestones.clear();
		for (auto v : o.value("milestones").toArray()) {
			QJsonObject m = v.toObject();
			double at = clampd(m, "at", 0, 0, 1e12);
			if (at > 0 && g.milestones.size() < 12)
				g.milestones.push_back({at, m.value("label").toString().left(60)});
		}
	}
	std::sort(g.milestones.begin(), g.milestones.end(), [](const Milestone &x, const Milestone &y) { return x.at < y.at; });
	g.bar_to = clampi(o, "barTo", b.bar_to, 0, 1);
	g.at_end = clampi(o, "atEnd", b.at_end, 0, 1);
	g.reset = o.value("reset").isBool() ? (o.value("reset").toBool() ? 1 : 0) : clampi(o, "reset", b.reset, 0, 1);
	g.step = clampd(o, "step", b.step, 0.01, 1e9);
	g.format = clampi(o, "format", b.format, 0, 1);
	g.prefix = text_of(o, "prefix", b.prefix, 8);
	g.suffix = text_of(o, "suffix", b.suffix, 24);
	g.decimals = clampi(o, "decimals", b.decimals, -1, 2);
	g.compact = o.value("compact").toBool(b.compact);
	QString st = o.value("style").toString(b.style);
	g.style = st == "inside" || st == "side" || st == "ring" ? st : "bar";
	g.font = text_of(o, "font", b.font, 80).trimmed();
	if (g.font.isEmpty())
		g.font = "Segoe UI";
	g.weight = clampi(o, "weight", b.weight, 100, 900);
	g.text_size = clampi(o, "textSize", b.text_size, 8, 160);
	g.thickness = clampi(o, "thickness", b.thickness, 2, 240);
	g.radius = clampi(o, "radius", b.radius, 0, 100);
	g.inset = clampi(o, "inset", b.inset, 0, 30);
	g.outline = clampi(o, "outline", b.outline, 0, 12);
	g.track = color_of(o, "track", b.track);
	g.track_a = clampi(o, "trackA", b.track_a, 0, 100);
	g.fill = color_of(o, "fill", b.fill);
	g.fill2 = color_of(o, "fill2", b.fill2);
	g.gradient = o.value("gradient").toBool(b.gradient);
	g.text = color_of(o, "text", b.text);
	g.outline_c = color_of(o, "outlineC", b.outline_c);
	g.outline_a = clampi(o, "outlineA", b.outline_a, 0, 100);
	g.split = o.value("split").toBool(b.split);
	g.pf_c[TW] = color_of(o, "twitchC", b.pf_c[TW]);
	g.pf_c[KK] = color_of(o, "kickC", b.pf_c[KK]);
	g.pf_c[YT] = color_of(o, "youtubeC", b.pf_c[YT]);
	g.pf_c[MAN] = color_of(o, "manualC", b.pf_c[MAN]);
	g.panel = o.value("panel").toBool(b.panel);
	g.panel_c = color_of(o, "panelC", b.panel_c);
	g.panel_a = clampi(o, "panelA", b.panel_a, 0, 100);
	g.panel_pad = clampi(o, "panelPad", b.panel_pad, 0, 120);
	g.panel_radius = clampi(o, "panelRadius", b.panel_radius, 0, 200);
	g.shine = o.value("shine").toBool(b.shine);
	g.stripes = o.value("stripes").toBool(b.stripes);
	g.gloss = o.value("gloss").toBool(b.gloss);
	g.glow = clampi(o, "glow", b.glow, 0, 100);
	g.ticks = o.value("ticks").toBool(b.ticks);
	g.tick_labels = o.value("tickLabels").toBool(b.tick_labels);
	g.shadow = o.value("shadow").toBool(b.shadow);
	g.align = clampi(o, "align", b.align, 0, 1);
	g.t_title = text_of(o, "title", b.t_title, 200);
	g.t_numbers = text_of(o, "numbers", b.t_numbers, 200);
	g.t_foot = text_of(o, "foot", b.t_foot, 200);
	g.legend = o.value("legend").toBool(b.legend);
	g.speed = clampi(o, "speed", b.speed, 25, 400);
	g.popups = o.value("popups").toBool(b.popups);
	g.hide_idle = clampi(o, "hideIdle", b.hide_idle, 0, 3600);
	g.celebrate = o.value("celebrate").toBool(b.celebrate);
	g.confetti = o.value("confetti").toBool(b.confetti);
	g.milestone_fx = o.value("milestoneFx").toBool(b.milestone_fx);
	g.reached_text = text_of(o, "reachedText", b.reached_text, 120);
	g.sound = text_of(o, "sound", b.sound, 120);
	g.volume = clampi(o, "volume", b.volume, 0, 100);
	return g;
}

QJsonObject State::to_json() const
{
	return QJsonObject{{"twitch", part[TW]},       {"kick", part[KK]},          {"youtube", part[YT]},
			   {"manual", part[MAN]},      {"followsTwitch", follows[0]}, {"followsKick", follows[1]},
			   {"lastName", last_name},    {"lastPf", last_pf},          {"lastAmount", last_amount},
			   {"changed", (double)changed}, {"total", total()}};
}

State State::from_json(const QJsonObject &o)
{
	State s;
	auto d = [&o](const char *k) {
		double v = o.value(k).toDouble(0);
		return std::isfinite(v) ? v : 0.0;
	};
	s.part[TW] = d("twitch");
	s.part[KK] = d("kick");
	s.part[YT] = d("youtube");
	s.part[MAN] = d("manual");
	s.follows[0] = d("followsTwitch");
	s.follows[1] = d("followsKick");
	s.last_name = o.value("lastName").toString();
	s.last_pf = o.value("lastPf").toString();
	s.last_amount = d("lastAmount");
	s.changed = (qint64)d("changed");
	return s;
}

// ------------------------------------------------------------------ what the bar shows

View view_of(const Goal &g, const State &s, double test)
{
	View v;
	v.total = s.total() + test;
	double total = std::max(0.0, v.total);
	double target = std::max(0.01, g.target);
	v.target = target;
	if (g.at_end == 1) { // starts over
		v.laps = (int)std::min(1e6, std::floor(total / target + 1e-9));
		v.value = total - v.laps * target;
		v.reached = v.laps > 0;
	} else {
		v.value = total;
		v.reached = total >= target - 1e-9;
	}
	double shown = v.value;
	if (g.bar_to == 1 && g.at_end == 0) {
		for (size_t i = 0; i < g.milestones.size(); i++)
			if (g.milestones[i].at < target && shown < g.milestones[i].at) {
				v.target = g.milestones[i].at;
				v.next = (int)i;
				break;
			}
	} else {
		for (size_t i = 0; i < g.milestones.size(); i++)
			if (g.milestones[i].at < target && shown < g.milestones[i].at) {
				v.next = (int)i;
				break;
			}
	}
	v.frac = std::clamp(shown / v.target, 0.0, 1.0);
	for (size_t i = 0; i < g.milestones.size(); i++) {
		double at = g.milestones[i].at;
		if (at > 0 && at < v.target) {
			v.ticks.push_back(at / v.target);
			v.tick_ms.push_back((int)i);
		}
	}
	// each platform's share of what the bar shows, in order: Twitch, Kick, YouTube, by hand
	double pos[PF_COUNT], sum = 0;
	for (int p = 0; p < PF_COUNT; p++)
		sum += pos[p] = std::max(0.0, s.part[p] + (p == MAN ? test : 0));
	double at = 0;
	for (int p = 0; p < PF_COUNT; p++) {
		at += sum > 0 ? pos[p] / sum * v.frac : (p == MAN ? v.frac : 0);
		v.ends[p] = std::min(at, v.frac);
	}
	v.ends[MAN] = v.frac;
	return v;
}

QString fmt(const Goal &g, double v)
{
	int dec = g.decimals >= 0 ? g.decimals : g.format == 1 ? (std::fabs(v - std::round(v)) < 0.005 ? 0 : 2)
						 : (std::fabs(v - std::round(v)) < 0.05 ? 0 : 1);
	QLocale loc;
	QString n;
	double a = std::fabs(v);
	if (g.compact && a >= 1000) {
		const char *suf[] = {"K", "M", "B", "T"};
		int i = 0;
		a /= 1000;
		while (a >= 1000 && i < 3) {
			a /= 1000;
			i++;
		}
		n = loc.toString(a, 'f', a < 10 ? 1 : 0);
		if (n.endsWith(loc.decimalPoint() + QString("0")))
			n.chop(2);
		n += suf[i];
	} else {
		n = loc.toString(a, 'f', dec);
	}
	return (v < 0 ? "-" : "") + g.prefix + n + g.suffix;
}

QString fill_text(const Goal &g, const View &v, const State &s, const QString &tpl)
{
	if (tpl.isEmpty())
		return {};
	auto var = [&](const QString &k) -> QString {
		if (k == "current")
			return fmt(g, v.value);
		if (k == "target")
			return fmt(g, v.target);
		if (k == "goal")
			return fmt(g, g.target);
		if (k == "total")
			return fmt(g, v.total);
		if (k == "left")
			return fmt(g, std::max(0.0, v.target - v.value));
		if (k == "percent")
			return QString::number((int)std::floor(std::max(0.0, v.value) / std::max(0.01, v.target) * 100 + 1e-6));
		if (k == "laps")
			return v.laps > 0 ? QString::number(v.laps) : QString();
		if (k == "next")
			return v.next >= 0 ? g.milestones[v.next].label : QString();
		if (k == "nextAt")
			return v.next >= 0 ? fmt(g, g.milestones[v.next].at) : QString();
		if (k == "last")
			return s.last_name;
		if (k == "lastAmount")
			return s.last_name.isEmpty() ? QString() : fmt(g, s.last_amount);
		if (k == "twitch")
			return fmt(g, s.part[TW]);
		if (k == "kick")
			return fmt(g, s.part[KK]);
		if (k == "youtube")
			return fmt(g, s.part[YT]);
		if (k == "manual")
			return fmt(g, s.part[MAN]);
		return "{" + k + "}";
	};
	// {var} put in; [ ... ] left out when a {var} in it is empty
	QString out, seg;
	bool in_opt = false, empty_var = false;
	for (int i = 0; i < tpl.size(); i++) {
		QChar c = tpl[i];
		if (c == '[' && !in_opt) {
			in_opt = true;
			empty_var = false;
			seg.clear();
			continue;
		}
		if (c == ']' && in_opt) {
			in_opt = false;
			if (!empty_var)
				out += seg;
			continue;
		}
		if (c == '{') {
			int e = tpl.indexOf('}', i);
			if (e > i) {
				QString val = var(tpl.mid(i + 1, e - i - 1));
				if (val.isEmpty())
					empty_var = true;
				(in_opt ? seg : out) += val;
				i = e;
				continue;
			}
		}
		(in_opt ? seg : out) += c;
	}
	if (in_opt && !empty_var)
		out += seg;
	return out.trimmed();
}

// ------------------------------------------------------------------ the store

namespace {

const char *CFG_FILE = "goals.json";
const char *STATE_FILE = "goal-state.json";

struct Store {
	std::mutex mu;
	bool loaded = false;
	bool twitch = true, kick = true, youtube = true;
	QString twitch_channel, kick_channel;
	std::vector<Goal> goals;
	std::map<QString, State> state;
	std::map<QString, std::pair<double, qint64>> test; // id -> (amount, until ms)
	qint64 last_live = 0; // the last time OBS was seen streaming (ms)
	bool state_dirty = false;
};
Store g;

std::vector<std::weak_ptr<Listener>> g_listeners; // UI thread
std::function<void()> g_list_hook;                 // UI thread

QJsonObject read_file(const char *name)
{
	st::Data d(obs_data_create_from_json_file_safe(st::config_path(name).c_str(), "bak"));
	if (!d)
		return {};
	const char *j = obs_data_get_json(d.get());
	return j ? QJsonDocument::fromJson(QByteArray(j)).object() : QJsonObject();
}

void write_file(const char *name, const QJsonObject &o)
{
	st::Data d = st::data_json(QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString());
	if (d)
		obs_data_save_json_safe(d.get(), st::config_path(name).c_str(), "tmp", "bak");
}

void load_locked()
{
	if (g.loaded)
		return;
	g.loaded = true;
	QJsonObject c = read_file(CFG_FILE);
	g.twitch = c.value("twitch").toBool(true);
	g.kick = c.value("kick").toBool(true);
	g.youtube = c.value("youtube").toBool(true);
	g.twitch_channel = c.value("twitchChannel").toString();
	g.kick_channel = c.value("kickChannel").toString();
	for (auto v : c.value("goals").toArray()) {
		Goal x = Goal::from_json(v.toObject(), Goal());
		if (!x.id.isEmpty())
			g.goals.push_back(x);
	}
	QJsonObject s = read_file(STATE_FILE);
	QJsonObject ids = s.value("goals").toObject();
	for (auto it = ids.begin(); it != ids.end(); ++it)
		g.state[it.key()] = State::from_json(it.value().toObject());
	g.last_live = (qint64)s.value("lastLive").toDouble(0);
}

void save_cfg_locked()
{
	QJsonArray a;
	for (const Goal &x : g.goals)
		a.append(x.to_json());
	write_file(CFG_FILE, QJsonObject{{"twitch", g.twitch},
					 {"kick", g.kick},
					 {"youtube", g.youtube},
					 {"twitchChannel", g.twitch_channel},
					 {"kickChannel", g.kick_channel},
					 {"goals", a}});
}

void save_state_locked()
{
	QJsonObject ids;
	for (const Goal &x : g.goals) {
		auto it = g.state.find(x.id);
		if (it == g.state.end())
			continue;
		QJsonObject o = it->second.to_json();
		if (o.value("lastPf").toString() == "youtube") { // (no YouTube viewer's name on disk, as the privacy policy says: only the totals)
			o.remove("lastName");
			o.remove("lastPf");
			o.remove("lastAmount");
		}
		ids[x.id] = o;
	}
	write_file(STATE_FILE, QJsonObject{{"goals", ids}, {"lastLive", (double)g.last_live}});
	g.state_dirty = false;
}

Goal *find_locked(const QString &id)
{
	for (Goal &x : g.goals)
		if (x.id == id)
			return &x;
	return nullptr;
}

// The state is saved at most a second after it changes, on the UI thread
void save_state_soon()
{
	ov::on_ui([] {
		static QTimer *t = nullptr;
		if (!t) {
			t = new QTimer(ov::host());
			t->setSingleShot(true);
			QObject::connect(t, &QTimer::timeout, [] {
				std::lock_guard<std::mutex> l(g.mu);
				if (g.state_dirty)
					save_state_locked();
			});
		}
		if (!t->isActive())
			t->start(1000);
	});
}

void notify(Change c)
{
	ov::on_ui([c] {
		g_listeners.erase(std::remove_if(g_listeners.begin(), g_listeners.end(), [](auto &w) { return w.expired(); }),
				  g_listeners.end());
		auto ls = g_listeners;
		for (auto &w : ls)
			if (auto l = w.lock())
				if (l->on_change)
					l->on_change(c);
	});
}

void list_changed()
{
	ov::on_ui([] {
		if (g_list_hook)
			g_list_hook();
	});
}

QString new_id()
{
	return QString::number(QRandomGenerator::global()->generate64() & 0xffffffffffull, 16);
}

// What adding `amount` to `pf` did: reached the target, passed a milestone
void crossed(const Goal &x, const View &before, const View &after, Change &c)
{
	if (after.laps > before.laps || (!before.reached && after.reached))
		c.reached = true;
	for (int i = (int)x.milestones.size() - 1; i >= 0; i--) {
		double at = x.milestones[i].at;
		if (at < x.target && before.total < at && after.total >= at) {
			c.milestone = i;
			break;
		}
	}
}

// Adds to a goal's state (locked). -> the change to tell
Change add_locked(Goal &x, double amount, int pf, const QString &name)
{
	State &s = g.state[x.id];
	View before = view_of(x, s);
	s.part[pf] += amount;
	if (!name.isEmpty() || pf != MAN) {
		s.last_name = name;
		s.last_pf = pf < 3 ? PF_IDS[pf] : "";
		s.last_amount = amount;
	}
	s.changed = now_ms();
	g.state_dirty = true;
	Change c;
	c.id = x.id;
	c.amount = amount;
	c.pf = pf;
	c.name = name;
	crossed(x, before, view_of(x, s), c);
	return c;
}

bool g_live = false;

// ------------------------------------------------------------------ counting

// What a Tier 2 or 3 sub counts as: `how` 1 = Twitch's sub points, 2 = its price ($9.99, $24.99)
double tier_points(const QString &tier, int how)
{
	if (how <= 0)
		return 1;
	return tier == "Tier 2" ? 2 : tier == "Tier 3" ? (how == 1 ? 6 : 5) : 1;
}

bool reward_ok(const Goal &x, const QString &title)
{
	if (x.reward.trimmed().isEmpty())
		return true;
	for (const QString &w : x.reward.split(',', Qt::SkipEmptyParts))
		if (title.contains(w.trimmed(), Qt::CaseInsensitive))
			return true;
	return false;
}

// One thing that happened, for every goal that counts it. `units` is what it counts (bits, subs,
// viewers, ...) before the goal's weight.
void count(int kind, int pf, double units, const QString &name, const QString &reward = {},
	   const QString &tier = {}, bool resub = false)
{
	if (units <= 0 || pf < 0 || pf > YT)
		return;
	std::vector<Change> out;
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		for (Goal &x : g.goals) {
			double w = x.w[kind][pf];
			if (w <= 0 || (x.live_only && !g_live))
				continue;
			if (kind == SUB && resub && !x.resubs)
				continue;
			if (kind == REDEEM && !reward_ok(x, reward))
				continue;
			double u = units;
			if (kind == SUB)
				u *= tier_points(tier, x.tiers);
			if (kind == RAID && !x.raid_viewers)
				u = 1;
			if (kind == FOLLOW && x.follow_total && pf < 2)
				g.state[x.id].follows[pf] += u * w;
			out.push_back(add_locked(x, u * w, pf, name));
		}
	}
	if (!out.empty())
		save_state_soon();
	for (auto &c : out)
		notify(c);
}

void on_ev(const act::Ev &e)
{
	if (e.test || e.platform == "youtube" || e.platform == "tips") // (YouTube's lines come to on_youtube; tips from other sites aren't counted yet)
		return;
	int pf = e.platform == "kick" ? KK : TW;
	const QString &k = e.kind;
	QString tier = e.v.value("tier");
	if (k == "follow")
		count(FOLLOW, pf, 1, e.name);
	else if (k == "sub")
		count(SUB, pf, 1, e.name, {}, tier);
	else if (k == "resub")
		count(SUB, pf, 1, e.name, {}, tier, true);
	else if (k == "gift")
		count(SUB, pf, std::max(1ll, e.n), e.name, {}, tier);
	else if (k == "bomb")
		count(SUB, pf, std::max(1ll, e.n), e.name, {}, tier);
	else if (k == "bits" || k == "power" || k == "kicks")
		count(TIP, pf, (double)e.n, e.name);
	else if (k == "raid" || k == "host")
		count(RAID, pf, std::max(1ll, e.n), e.name);
	else if (k == "redeem")
		count(REDEEM, pf, 1, e.name, e.v.value("reward"));
	else if (k == "charity")
		count(CHARITY, pf, std::max(1ll, e.n), e.name);
}

// A YouTube Super Chat's amount as shown ("$5.00", "€5,00", "₩10,000") -> 5, 5, 10000
double parse_amount(const QString &s)
{
	static const QRegularExpression NUM("[0-9][0-9.,]*");
	QString n = NUM.match(s).captured(0);
	if (n.isEmpty())
		return 0;
	int dot = n.lastIndexOf('.'), comma = n.lastIndexOf(',');
	int dec = std::max(dot, comma);
	bool is_dec = dec >= 0 && (dot >= 0 && comma >= 0 ? true : n.size() - dec - 1 <= 2);
	QString whole = is_dec ? n.left(dec) : n, frac = is_dec ? n.mid(dec + 1) : QString();
	whole.remove('.');
	whole.remove(',');
	return (whole + (frac.isEmpty() ? "" : "." + frac)).toDouble();
}

QSet<QString> g_yt_seen; // UI thread

void on_youtube(const QJsonArray &lines)
{
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		if (!g.youtube)
			return;
	}
	qint64 now = now_ms();
	for (auto v : lines) {
		QJsonObject o = v.toObject();
		QString id = o.value("id").toString(), kind = o.value("kind").toString();
		qint64 ts = (qint64)o.value("ts").toDouble(0);
		if (id.isEmpty() || g_yt_seen.contains(id) || o.value("old").toBool() || (ts > 0 && now - ts > 120000))
			continue; // (seen, or from before: a chat that just started gets the last lines)
		g_yt_seen.insert(id);
		if (g_yt_seen.size() > 20000)
			g_yt_seen.clear();
		QString who = o.value("user").toString();
		if (kind == "superchat" || kind == "sticker") {
			count(TIP, YT, parse_amount(o.value("amount").toString()), who);
		} else if (kind == "member") {
			count(SUB, YT, 1, who);
		} else if (kind == "milestone") {
			count(SUB, YT, 1, who, {}, {}, true);
		} else if (kind == "gifting") {
			static const QRegularExpression N("(\\d+)");
			int n = std::max(1, N.match(o.value("text").toString()).captured(1).toInt());
			count(SUB, YT, n, who);
		}
	}
}

void on_broadcast_signal(void *, calldata_t *cd)
{
	const char *call = calldata_string(cd, "call");
	const char *args = calldata_string(cd, "args");
	if (!call || !args)
		return;
	if (strcmp(call, "youtube_follow") == 0) { // a new subscriber: YouTube's follow
		QJsonObject f = QJsonDocument::fromJson(QByteArray(args)).object();
		ov::on_ui([f] {
			{
				std::lock_guard<std::mutex> l(g.mu);
				load_locked();
				if (!g.youtube)
					return;
			}
			QString uid = f.value("uid").toString();
			if (uid.isEmpty() || g_yt_seen.contains("f" + uid))
				return;
			g_yt_seen.insert("f" + uid);
			QString who = f.value("user").toString();
			count(FOLLOW, YT, 1, who.startsWith('@') ? who.mid(1) : who);
		});
		return;
	}
	if (strcmp(call, "youtube") != 0)
		return;
	QJsonArray lines = QJsonDocument::fromJson(QByteArray(args)).object().value("lines").toArray();
	if (lines.isEmpty())
		return;
	ov::on_ui([lines] { on_youtube(lines); });
}

// ------------------------------------------------------------------ the engine (UI thread)

struct Engine {
	std::unique_ptr<act::Collector> col;
	QTimer *sync_t = nullptr, *live_t = nullptr;
	std::unique_ptr<cp::Api> tw_api;
	bool yt_connected = false;
	bool busy_sync[2] = {};
};
Engine *g_eng = nullptr;

void apply_collector()
{
	if (!g_eng)
		return;
	act::Cfg c = act::default_cfg();
	bool any_count = false, any_follow = false;
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		c.twitch = g.twitch;
		c.kick = g.kick;
		c.youtube = false; // (Goals reads YouTube's broadcasts itself: on_youtube)
		c.twitch_channel = g.twitch_channel;
		c.kick_channel = g.kick_channel;
		for (const Goal &x : g.goals)
			for (int k = 0; k < KIND_COUNT; k++)
				for (int p = 0; p < 2; p++)
					if (x.w[k][p] > 0) {
						any_count = true;
						if (k == FOLLOW && p == KK)
							any_follow = true;
					}
	}
	c.kinds["follow"].show = any_follow; // (Kick's follows are asked for every 10 s: only when counted)
	if (!any_count) {
		g_eng->col.reset();
		return;
	}
	if (!g_eng->col) {
		g_eng->col = std::make_unique<act::Collector>();
		g_eng->col->on_event = [](act::Ev e) { on_ev(e); };
	}
	g_eng->col->apply(c);
}

// A follower total came: the goals that start from it take it
void took_follows(int pf, long long total)
{
	std::vector<Change> out;
	{
		std::lock_guard<std::mutex> l(g.mu);
		for (Goal &x : g.goals) {
			double w = x.w[FOLLOW][pf];
			if (!x.follow_total || w <= 0)
				continue;
			State &s = g.state[x.id];
			double want = total * w, diff = want - s.follows[pf];
			if (std::fabs(diff) < 1e-9)
				continue;
			View before = view_of(x, s);
			s.part[pf] += diff;
			s.follows[pf] = want;
			s.changed = now_ms();
			g.state_dirty = true;
			Change c;
			c.id = x.id;
			c.pf = pf;
			crossed(x, before, view_of(x, s), c); // (no popup: a sync isn't one follow)
			out.push_back(c);
		}
	}
	if (!out.empty())
		save_state_soon();
	for (auto &c : out)
		notify(c);
}

bool wants_follow_total(int pf)
{
	std::lock_guard<std::mutex> l(g.mu);
	load_locked();
	if (pf == TW ? !g.twitch : !g.kick)
		return false;
	for (const Goal &x : g.goals)
		if (x.follow_total && x.w[FOLLOW][pf] > 0)
			return true;
	return false;
}

void sync_twitch()
{
	if (!g_eng || g_eng->busy_sync[0] || !wants_follow_total(TW))
		return;
	si::Service &sv = si::Service::get();
	if (!sv.signed_in(si::TWITCH))
		return; // (Helix's follower total needs a token)
	if (!g_eng->tw_api)
		g_eng->tw_api = std::make_unique<cp::Api>(cp::TW, true);
	g_eng->busy_sync[0] = true;
	g_eng->tw_api->who([](const cp::Me *me) {
		if (!g_eng)
			return;
		if (!me || me->id.isEmpty()) {
			g_eng->busy_sync[0] = false;
			return;
		}
		QString ch;
		{
			std::lock_guard<std::mutex> l(g.mu);
			ch = g.twitch_channel.trimmed().toLower();
		}
		auto ask = [](const QString &id) {
			g_eng->tw_api->call("GET", "channels/followers?first=1&broadcaster_id=" + id, [](cp::Answer a) {
				if (!g_eng)
					return;
				g_eng->busy_sync[0] = false;
				if (a.ok() && a.json.contains("total"))
					took_follows(TW, (long long)a.json.value("total").toDouble());
				else
					st::warn("goals: couldn't get the Twitch follower total: %s", a.error.toUtf8().constData());
			});
		};
		if (ch.isEmpty() || ch == me->login) {
			ask(me->id);
			return;
		}
		g_eng->tw_api->call("GET", "users?login=" + QUrl::toPercentEncoding(ch), [ask](cp::Answer a) {
			if (!g_eng)
				return;
			QString id = a.json.value("data").toArray().at(0).toObject().value("id").toString();
			if (id.isEmpty()) {
				g_eng->busy_sync[0] = false;
				return;
			}
			ask(id);
		});
	});
}

void sync_kick()
{
	if (!g_eng || g_eng->busy_sync[1] || !wants_follow_total(KK))
		return;
	QString ch;
	{
		std::lock_guard<std::mutex> l(g.mu);
		ch = g.kick_channel;
	}
	QString slug = ov::channel_of(ch, "kick");
	if (slug.isEmpty())
		return;
	g_eng->busy_sync[1] = true;
	cp::get("https://kick.com/api/v2/channels/" + QUrl::toPercentEncoding(slug).toStdString(), [](st::HttpResult r) {
		if (!g_eng)
			return;
		g_eng->busy_sync[1] = false;
		QJsonObject o = r.ok() ? QJsonDocument::fromJson(QByteArray::fromStdString(r.body)).object() : QJsonObject();
		QJsonValue n = o.contains("followers_count") ? o.value("followers_count") : o.value("followersCount");
		if (n.isDouble())
			took_follows(KK, (long long)n.toDouble());
		else
			st::info("goals: kick.com didn't give the follower total (HTTP %d); Kick follows count one by one",
				 (int)r.status);
	});
}

void live_tick()
{
	std::lock_guard<std::mutex> l(g.mu);
	g.last_live = now_ms();
	g.state_dirty = true;
	save_state_locked();
}

} // namespace

// ------------------------------------------------------------------ any thread

std::vector<Goal> list()
{
	std::lock_guard<std::mutex> l(g.mu);
	load_locked();
	return g.goals;
}

std::optional<Goal> goal(const QString &id)
{
	std::lock_guard<std::mutex> l(g.mu);
	load_locked();
	if (Goal *x = find_locked(id))
		return *x;
	return std::nullopt;
}

State state(const QString &id)
{
	std::lock_guard<std::mutex> l(g.mu);
	load_locked();
	auto it = g.state.find(id);
	return it == g.state.end() ? State() : it->second;
}

double test_offset(const QString &id)
{
	std::lock_guard<std::mutex> l(g.mu);
	auto it = g.test.find(id);
	return it == g.test.end() || it->second.second < now_ms() ? 0 : it->second.first;
}

std::string sound_path(const Goal &x)
{
	if (x.sound.isEmpty() || x.sound == "none")
		return "";
	if (x.sound == "chime")
		return st::module_data_path("sounds/goal-reached.wav");
	if (x.sound.contains('/') || x.sound.contains('\\') || x.sound.contains(".."))
		return "";
	std::string p = st::config_path(("goals/" + x.sound.toStdString()).c_str());
	return st::file_exists(p) ? p : "";
}

void listen(const std::shared_ptr<Listener> &l)
{
	g_listeners.push_back(l);
}

void set_list_hook(std::function<void()> fn)
{
	g_list_hook = std::move(fn);
}

// ------------------------------------------------------------------ UI thread

void loaded()
{
	if (g_eng)
		return;
	g_eng = new Engine;
	apply_collector();
	signal_handler_t *sh = obs_get_signal_handler();
	signal_handler_connect(sh, "sintools_chat_broadcast", on_broadcast_signal, nullptr);
	g_eng->yt_connected = true;
	g_eng->sync_t = new QTimer(ov::host());
	QObject::connect(g_eng->sync_t, &QTimer::timeout, [] {
		sync_twitch();
		sync_kick();
	});
	g_eng->sync_t->start(3 * 60 * 1000);
	QTimer::singleShot(4000, ov::host(), [] {
		sync_twitch();
		sync_kick();
	});
	g_eng->live_t = new QTimer(ov::host());
	QObject::connect(g_eng->live_t, &QTimer::timeout, [] { live_tick(); });
	if (obs_frontend_streaming_active())
		stream_started();
}

void account_changed()
{
	if (!g_eng)
		return;
	g_eng->tw_api.reset(); // (the next sync asks who's signed in again)
	apply_collector();
	QTimer::singleShot(3000, ov::host(), [] {
		sync_twitch();
		sync_kick();
	});
}

void stream_started()
{
	if (g_live)
		return;
	g_live = true;
	std::vector<Change> out;
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		// a new stream: OBS wasn't seen streaming for 30 min (a restart or a dropped stream isn't one)
		bool fresh = now_ms() - g.last_live > 30 * 60 * 1000;
		if (fresh) {
			for (Goal &x : g.goals) {
				if (x.reset != 1)
					continue;
				State &s = g.state[x.id];
				double keep[2] = {s.follows[0], s.follows[1]};
				s = State();
				if (x.follow_total) { // (a follower total stays: it's the channel's, not this stream's)
					s.part[TW] = s.follows[0] = keep[0];
					s.part[KK] = s.follows[1] = keep[1];
				}
				s.changed = now_ms();
				Change c;
				c.id = x.id;
				out.push_back(c);
			}
		}
		g.last_live = now_ms();
		save_state_locked();
	}
	for (auto &c : out)
		notify(c);
	if (g_eng && g_eng->live_t)
		g_eng->live_t->start(60 * 1000);
}

void stream_stopped()
{
	if (!g_live)
		return;
	g_live = false;
	if (g_eng && g_eng->live_t)
		g_eng->live_t->stop();
	live_tick();
}

void exit()
{
	if (!g_eng)
		return;
	if (g_eng->yt_connected)
		signal_handler_disconnect(obs_get_signal_handler(), "sintools_chat_broadcast", on_broadcast_signal, nullptr);
	if (g_live)
		live_tick();
	{
		std::lock_guard<std::mutex> l(g.mu);
		if (g.state_dirty)
			save_state_locked();
	}
	delete g_eng->sync_t;
	delete g_eng->live_t;
	g_eng->col.reset();
	g_eng->tw_api.reset();
	delete g_eng;
	g_eng = nullptr;
	g_listeners.clear();
	g_list_hook = nullptr;
}

void unload()
{
	if (g_eng) // (exit didn't run)
		signal_handler_disconnect(obs_get_signal_handler(), "sintools_chat_broadcast", on_broadcast_signal, nullptr);
}

void add(const QString &id, double amount, int pf, const QString &name)
{
	if (amount == 0 || !std::isfinite(amount))
		return;
	Change c;
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		Goal *x = find_locked(id);
		if (!x)
			return;
		c = add_locked(*x, amount, pf, name);
	}
	save_state_soon();
	notify(c);
}

void set_value(const QString &id, double v)
{
	double diff;
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		if (!find_locked(id))
			return;
		diff = v - g.state[id].total();
	}
	if (std::fabs(diff) > 1e-9)
		add(id, diff, MAN);
}

void reset(const QString &id)
{
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		Goal *x = find_locked(id);
		if (!x)
			return;
		State &s = g.state[id];
		s = State();
		s.changed = now_ms();
		g.state_dirty = true;
	}
	save_state_soon();
	Change c;
	c.id = id;
	notify(c);
	QTimer::singleShot(500, ov::host(), [] { // (a follower total comes back)
		sync_twitch();
		sync_kick();
	});
}

void sync_follows(const QString &)
{
	sync_twitch();
	sync_kick();
}

// ------------------------------------------------------------------ the settings page

namespace {

std::string json_of(const QJsonObject &o)
{
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

Goal preset(const std::string &p)
{
	Goal x;
	x.id = new_id();
	auto all = [&x](int k, double v, bool yt = true) {
		x.w[k][TW] = x.w[k][KK] = v;
		x.w[k][YT] = yt ? v : 0;
	};
	if (p == "sub") {
		x.name = x.t_title = "Sub goal";
		all(SUB, 1);
		x.target = 50;
	} else if (p == "tip") {
		x.name = x.t_title = "Bits and Kicks goal";
		x.w[TIP][TW] = x.w[TIP][KK] = 1;
		x.target = 10000;
		x.compact = true;
	} else if (p == "money") {
		x.name = x.t_title = "Support goal";
		x.format = 1;
		x.prefix = "$";
		x.w[SUB][TW] = 2.5;
		x.w[SUB][KK] = 4.75;
		x.w[SUB][YT] = 3.49;
		x.tiers = 2;
		x.w[TIP][TW] = 0.01;
		x.w[TIP][KK] = 0.01;
		x.w[TIP][YT] = 1;
		x.w[CHARITY][TW] = 1;
		x.target = 500;
		x.split = true; // (each platform in its colour, and their parts under the bar)
		x.legend = true;
	} else if (p == "raid") {
		x.name = x.t_title = "Raid goal";
		x.w[RAID][TW] = x.w[RAID][KK] = 1;
		x.raid_viewers = true;
		x.t_numbers = "{current} / {target} raiders";
		x.target = 500;
	} else if (p == "custom") {
		x.name = x.t_title = "Goal";
		x.target = 10;
	} else { // follow
		x.name = x.t_title = "Follower goal";
		x.w[FOLLOW][TW] = x.w[FOLLOW][KK] = x.w[FOLLOW][YT] = 1;
		x.target = 100;
	}
	return x;
}

QJsonObject page_obj_locked()
{
	QJsonArray a;
	QJsonObject st;
	for (const Goal &x : g.goals) {
		a.append(x.to_json());
		State s;
		auto it = g.state.find(x.id);
		if (it != g.state.end())
			s = it->second;
		QJsonObject so = s.to_json();
		View v = view_of(x, s);
		so["value"] = v.value;
		so["target"] = v.target;
		so["frac"] = v.frac;
		so["laps"] = v.laps;
		so["shown"] = fmt(x, v.value) + " / " + fmt(x, v.target);
		so["ownSound"] = x.sound != "chime" && x.sound != "none" && !x.sound.isEmpty();
		st[x.id] = so;
	}
	return QJsonObject{{"twitch", g.twitch},
			   {"kick", g.kick},
			   {"youtube", g.youtube},
			   {"twitchChannel", g.twitch_channel},
			   {"kickChannel", g.kick_channel},
			   {"live", g_live},
			   {"goals", a},
			   {"state", st}};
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

void after_cfg_change(const QString &id)
{
	ov::on_ui([] { apply_collector(); });
	if (!id.isEmpty()) {
		Change c;
		c.id = id;
		notify(c);
	}
	list_changed();
}

} // namespace

std::string page_json()
{
	std::lock_guard<std::mutex> l(g.mu);
	load_locked();
	return json_of(page_obj_locked());
}

std::string page_patch(const std::string &patch)
{
	QJsonObject p = QJsonDocument::fromJson(QByteArray::fromStdString(patch)).object();
	QString changed;
	bool follow_now = false;
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		if (p.contains("goal")) {
			QJsonObject gp = p.value("goal").toObject();
			Goal *x = find_locked(gp.value("id").toString());
			if (x) {
				bool was_total = x->follow_total;
				Goal n = Goal::from_json(merge(x->to_json(), gp), *x);
				n.id = x->id;
				if (n.name.isEmpty())
					n.name = x->name;
				*x = n;
				changed = x->id;
				if (x->follow_total && !was_total)
					follow_now = true;
				if (!x->follow_total && was_total) { // (the synced followers go; counted ones stay counted)
					State &s = g.state[x->id];
					s.part[TW] -= s.follows[0];
					s.part[KK] -= s.follows[1];
					s.follows[0] = s.follows[1] = 0;
					save_state_locked();
				}
			}
		}
		auto b = [&p](const char *k, bool &v) {
			if (p.contains(k))
				v = p.value(k).toBool(v);
		};
		b("twitch", g.twitch);
		b("kick", g.kick);
		b("youtube", g.youtube);
		if (p.contains("twitchChannel"))
			g.twitch_channel = p.value("twitchChannel").toString().trimmed().left(100);
		if (p.contains("kickChannel"))
			g.kick_channel = p.value("kickChannel").toString().trimmed().left(100);
		save_cfg_locked();
	}
	after_cfg_change(changed);
	if (follow_now)
		ov::on_ui([] { sync_follows(); });
	return page_json();
}

std::string page_new(const std::string &p)
{
	Goal x = preset(p);
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		if (g.goals.size() >= 50)
			return "";
		g.goals.push_back(x);
		save_cfg_locked();
	}
	after_cfg_change(x.id);
	return x.id.toStdString();
}

bool page_delete(const std::string &id_s)
{
	QString id = QString::fromStdString(id_s);
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		auto it = std::find_if(g.goals.begin(), g.goals.end(), [&](const Goal &x) { return x.id == id; });
		if (it == g.goals.end())
			return false;
		QString snd = it->sound;
		g.goals.erase(it);
		g.state.erase(id);
		save_cfg_locked();
		save_state_locked();
		if (snd != "chime" && snd != "none" && !snd.isEmpty() && !snd.contains('/') && !snd.contains('\\'))
			QFile::remove(QString::fromStdString(st::config_path(("goals/" + snd.toStdString()).c_str())));
	}
	Change c;
	c.id = id;
	c.gone = true;
	notify(c);
	after_cfg_change({});
	return true;
}

bool page_move(const std::string &id_s, int by)
{
	QString id = QString::fromStdString(id_s);
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		auto it = std::find_if(g.goals.begin(), g.goals.end(), [&](const Goal &x) { return x.id == id; });
		if (it == g.goals.end())
			return false;
		int i = (int)(it - g.goals.begin()), j = std::clamp(i + by, 0, (int)g.goals.size() - 1);
		if (i == j)
			return true;
		Goal x = *it;
		g.goals.erase(it);
		g.goals.insert(g.goals.begin() + j, x);
		save_cfg_locked();
	}
	list_changed();
	return true;
}

bool page_do(const std::string &id_s, const std::string &what, double n)
{
	QString id = QString::fromStdString(id_s);
	std::optional<Goal> x = goal(id);
	if (!x)
		return false;
	if (what == "add") {
		ov::on_ui([id, n] { add(id, n); });
	} else if (what == "set") {
		ov::on_ui([id, n] { set_value(id, n); });
	} else if (what == "reset") {
		ov::on_ui([id] { reset(id); });
	} else if (what == "sync") {
		ov::on_ui([] { sync_follows(); });
	} else if (what == "celebrate") {
		Change c;
		c.id = id;
		c.celebrate = c.test = true;
		notify(c);
	} else if (what == "test") {
		// a made-up contribution the sources show for a few seconds, never saved
		static const char *NAMES[] = {"PixelPanda", "moss_witch", "TurboGoose", "lunarlatte", "Crumbsworth"};
		static int i = 0;
		double amt = std::max(x->step, std::round(x->target * (0.06 + 0.04 * (i % 3)) / x->step) * x->step);
		int pf = (int)(i % 3);
		QString name = NAMES[i++ % 5];
		{
			std::lock_guard<std::mutex> l(g.mu);
			auto &t = g.test[id];
			if (t.second < now_ms())
				t.first = 0;
			State s = g.state[id];
			View before = view_of(*x, s, t.first);
			t.first += amt;
			t.second = now_ms() + 5000;
			Change c;
			c.id = id;
			c.amount = amt;
			c.pf = pf;
			c.name = name;
			c.test = true;
			crossed(*x, before, view_of(*x, s, t.first), c);
			notify(c);
		}
		ov::on_ui([id] {
			QTimer::singleShot(5200, ov::host(), [id] {
				{
					std::lock_guard<std::mutex> l(g.mu);
					auto it = g.test.find(id);
					if (it == g.test.end() || it->second.second > now_ms())
						return; // (another test since)
					g.test.erase(it);
				}
				Change c;
				c.id = id;
				c.test = true;
				notify(c);
			});
		});
	} else if (what == "dup") {
		Goal d = *x;
		d.id = new_id();
		d.name = x->name + " (copy)";
		if (d.sound != "chime" && d.sound != "none")
			d.sound = "chime";
		{
			std::lock_guard<std::mutex> l(g.mu);
			g.goals.push_back(d);
			save_cfg_locked();
		}
		after_cfg_change(d.id);
	} else {
		return false;
	}
	return true;
}

std::string page_sound(const std::string &id_s, const std::string &bytes)
{
	if (!ov::decode_wav(QByteArray::fromStdString(bytes)))
		return "";
	QString id = QString::fromStdString(id_s);
	QString old;
	{
		std::lock_guard<std::mutex> l(g.mu);
		load_locked();
		Goal *x = find_locked(id);
		if (!x)
			return "";
		old = x->sound;
	}
	QDir().mkpath(QString::fromStdString(st::config_path("goals")));
	QString name = id + "-" + QString::number(now_ms() % 100000) + ".wav";
	QFile f(QString::fromStdString(st::config_path(("goals/" + name.toStdString()).c_str())));
	if (!f.open(QIODevice::WriteOnly) || f.write(bytes.data(), (qint64)bytes.size()) != (qint64)bytes.size())
		return "";
	f.close();
	if (old != "chime" && old != "none" && !old.isEmpty() && !old.contains('/') && !old.contains('\\'))
		QFile::remove(QString::fromStdString(st::config_path(("goals/" + old.toStdString()).c_str())));
	return page_patch(json_of(QJsonObject{{"goal", QJsonObject{{"id", id}, {"sound", name}}}}));
}

} // namespace goals
