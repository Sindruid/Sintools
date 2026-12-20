// Backgrounds & Transitions (themes.hpp): the page's themes, setup, sounds and the countdown.
#include "themes.hpp"

#include "settings.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <obs-frontend-api.h>
#include <graphics/vec2.h>
#include <util/platform.h>

#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <vector>

namespace themes {
namespace {

// ------------------------------------------------------------------ the menu scenes

enum Key { START, BRB, END, KEYS };
const char *KEY_IDS[KEYS] = {"start", "brb", "end"};
const char *SCENE_NAMES[KEYS] = {"Starting Soon", "Be Right Back", "Ending"};
const char *DEF_TITLES[KEYS] = {"Starting Soon", "Be Right Back", "Thanks for Watching"};
const char *DEF_SUBS[KEYS] = {"", "Don't Go Anywhere", "See You Next Stream"}; // ("" : your channel's name)

// ------------------------------------------------------------------ settings (themes.json)

struct Cfg {
	Look look;
	std::string titles[KEYS], subs[KEYS];
	bool spaced = true; // letter-spaced titles and subtitles, as the Onyx menus have them
	int auto_min = 5;   // the countdown starts by itself at this many minutes (0: never)
	std::string finished = "00:00";
	int64_t target = 0; // the countdown's end (epoch s); 0: none
	Cfg()
	{
		for (int k = 0; k < KEYS; k++) {
			titles[k] = DEF_TITLES[k];
			subs[k] = DEF_SUBS[k];
		}
	}
};

std::mutex g_mu;
Cfg g_cfg;
std::atomic<bool> g_alive{false};

enum Hk { HK_PLUS1, HK_MINUS1, HK_PLUS5, HK_R5, HK_R10, HK_R15, HK_STOP, HK_COUNT };
const char *HK_IDS[HK_COUNT] = {"sintools.countdown.plus1", "sintools.countdown.minus1", "sintools.countdown.plus5",
				"sintools.countdown.r5",    "sintools.countdown.r10",   "sintools.countdown.r15",
				"sintools.countdown.stop"};
const char *HK_NAMES[HK_COUNT] = {"Sintools: Countdown +1 min",       "Sintools: Countdown -1 min",
				  "Sintools: Countdown +5 min",       "Sintools: Countdown restart at 5 min",
				  "Sintools: Countdown restart at 10 min", "Sintools: Countdown restart at 15 min",
				  "Sintools: Countdown stop"};
obs_hotkey_id g_hk[HK_COUNT];
QJsonArray g_hk_saved[HK_COUNT];

std::string cfg_path()
{
	return st::config_path("themes.json");
}

Cfg cfg()
{
	std::lock_guard<std::mutex> l(g_mu);
	return g_cfg;
}

void save_cfg()
{
	Cfg c = cfg();
	QJsonObject o;
	o["palette"] = QString::fromStdString(c.look.palette);
	o["grain"] = c.look.grain;
	o["glow"] = c.look.glow;
	o["uiOut"] = c.look.ui_out;
	o["uiIn"] = c.look.ui_in;
	o["sound"] = c.look.sound;
	o["volume"] = c.look.volume;
	o["monitor"] = c.look.monitor;
	QJsonObject titles, subs;
	for (int k = 0; k < KEYS; k++) {
		titles[KEY_IDS[k]] = QString::fromStdString(c.titles[k]);
		subs[KEY_IDS[k]] = QString::fromStdString(c.subs[k]);
	}
	o["titles"] = titles;
	o["subs"] = subs;
	o["spaced"] = c.spaced;
	o["autoMin"] = c.auto_min;
	o["finished"] = QString::fromStdString(c.finished);
	o["target"] = (double)c.target;
	QJsonObject hk;
	for (int i = 0; i < HK_COUNT; i++) {
		if (g_hk[i] == OBS_INVALID_HOTKEY_ID) {
			hk[HK_IDS[i]] = g_hk_saved[i];
			continue;
		}
		obs_data_array_t *a = obs_hotkey_save(g_hk[i]);
		st::Data d = st::data_new();
		obs_data_set_array(d.get(), "a", a);
		obs_data_array_release(a);
		hk[HK_IDS[i]] = QJsonDocument::fromJson(obs_data_get_json(d.get())).object().value("a").toArray();
	}
	o["hotkeys"] = hk;
	QFile f(QString::fromStdString(cfg_path()));
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
}

double clampd(double v, double lo, double hi)
{
	return std::isfinite(v) ? std::min(hi, std::max(lo, v)) : lo;
}

// Reads the keys o has into c (the file, or a patch from the page).
void read_into(Cfg &c, const QJsonObject &o)
{
	if (o.contains("palette")) {
		QString p = o["palette"].toString();
		c.look.palette = p == "crimson" ? "crimson" : "onyx";
	}
	if (o.contains("grain"))
		c.look.grain = o["grain"].toBool();
	if (o.contains("glow"))
		c.look.glow = clampd(o["glow"].toDouble(), 0, 2);
	if (o.contains("uiOut"))
		c.look.ui_out = clampd(o["uiOut"].toDouble(), 0, 2);
	if (o.contains("uiIn"))
		c.look.ui_in = clampd(o["uiIn"].toDouble(), 0.05, 2);
	if (o.contains("sound"))
		c.look.sound = o["sound"].toBool();
	if (o.contains("volume"))
		c.look.volume = (int)clampd(o["volume"].toDouble(), 0, 200);
	if (o.contains("monitor"))
		c.look.monitor = o["monitor"].toBool();
	for (const char *which : {"titles", "subs"}) {
		if (!o[which].isObject())
			continue;
		QJsonObject t = o[which].toObject();
		for (int k = 0; k < KEYS; k++)
			if (t.contains(KEY_IDS[k]))
				(which[0] == 't' ? c.titles : c.subs)[k] =
					t[KEY_IDS[k]].toString().left(120).trimmed().toStdString();
	}
	if (o.contains("spaced"))
		c.spaced = o["spaced"].toBool();
	if (o.contains("autoMin"))
		c.auto_min = (int)clampd(o["autoMin"].toDouble(), 0, 240);
	if (o.contains("finished"))
		c.finished = o["finished"].toString().left(60).toStdString();
}

void load_cfg()
{
	QFile f(QString::fromStdString(cfg_path()));
	if (!f.open(QIODevice::ReadOnly))
		return;
	QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	std::lock_guard<std::mutex> l(g_mu);
	read_into(g_cfg, o);
	g_cfg.target = (int64_t)o["target"].toDouble();
	QJsonObject hk = o["hotkeys"].toObject();
	for (int i = 0; i < HK_COUNT; i++)
		g_hk_saved[i] = hk[HK_IDS[i]].toArray();
}

// ------------------------------------------------------------------ small OBS helpers (UI thread)

// (the plugin's data path can be relative to OBS's working folder)
std::string abs_path(const std::string &p)
{
	char *a = p.empty() ? nullptr : os_get_abs_path_ptr(p.c_str());
	std::string out = a ? a : p;
	bfree(a);
	return out;
}

bool has_filter_id(obs_source_t *src, const char *id)
{
	struct Ctx {
		const char *id;
		bool found;
	} c{id, false};
	obs_source_enum_filters(
		src,
		[](obs_source_t *, obs_source_t *f, void *p) {
			auto *c = static_cast<Ctx *>(p);
			if (strcmp(obs_source_get_unversioned_id(f), c->id) == 0)
				c->found = true;
		},
		&c);
	return c.found;
}

// A scene's sources (top level, and inside its groups).
std::vector<obs_source_t *> scene_sources(obs_source_t *scene_src)
{
	std::vector<obs_source_t *> out;
	obs_scene_t *scene = scene_src ? obs_scene_from_source(scene_src) : nullptr;
	if (!scene)
		return out;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *it, void *p) {
			auto *v = static_cast<std::vector<obs_source_t *> *>(p);
			obs_source_t *s = obs_sceneitem_get_source(it);
			v->push_back(s);
			if (obs_sceneitem_is_group(it))
				obs_sceneitem_group_enum_items(
					it,
					[](obs_scene_t *, obs_sceneitem_t *gi, void *q) {
						static_cast<std::vector<obs_source_t *> *>(q)->push_back(
							obs_sceneitem_get_source(gi));
						return true;
					},
					v);
			return true;
		},
		&out);
	return out; // (not referenced: use while the scene is held)
}

bool is_menu_scene(obs_source_t *scene_src)
{
	for (obs_source_t *s : scene_sources(scene_src))
		if (strcmp(obs_source_get_unversioned_id(s), BACKDROP_ID) == 0)
			return true;
	return false;
}

std::string unique_name(const std::string &base)
{
	std::string name = base;
	for (int i = 2; obs_source_t *x = obs_get_source_by_name(name.c_str()); i++) {
		obs_source_release(x);
		name = base + " " + std::to_string(i);
	}
	return name;
}

// Hex Wave in OBS's transition list (referenced), or nullptr.
obs_source_t *listed_wave()
{
	obs_frontend_source_list list = {};
	obs_frontend_get_transitions(&list);
	obs_source_t *out = nullptr;
	for (size_t i = 0; i < list.sources.num && !out; i++)
		if (strcmp(obs_source_get_unversioned_id(list.sources.array[i]), WAVE_ID) == 0)
			out = obs_source_get_ref(list.sources.array[i]);
	obs_frontend_source_list_free(&list);
	return out;
}

bool transition_named(const std::string &name)
{
	obs_frontend_source_list list = {};
	obs_frontend_get_transitions(&list);
	bool found = false;
	for (size_t i = 0; i < list.sources.num; i++)
		found = found || name == obs_source_get_name(list.sources.array[i]);
	obs_frontend_source_list_free(&list);
	return found;
}

std::string tag_of(obs_source_t *s)
{
	obs_data_t *d = obs_source_get_settings(s);
	std::string t = d ? obs_data_get_string(d, "sintools_theme") : "";
	obs_data_release(d);
	return t;
}

// Every source made by Setup with this tag's role ("title", "subtitle", ...), as (key, source).
void each_tagged(const std::function<void(int key, const std::string &role, obs_source_t *)> &fn)
{
	std::vector<obs_source_t *> all;
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			static_cast<std::vector<obs_source_t *> *>(p)->push_back(obs_source_get_ref(s));
			return true;
		},
		&all);
	for (obs_source_t *s : all) {
		std::string t = tag_of(s);
		size_t c = t.find(':');
		if (c != std::string::npos) {
			std::string k = t.substr(0, c);
			for (int i = 0; i < KEYS; i++)
				if (k == KEY_IDS[i])
					fn(i, t.substr(c + 1), s);
		}
		obs_source_release(s);
	}
}

// The scene this collection already has for a key, or "": the one holding Setup's sources for it, else
// one with its name (yours, made by hand or by an older setup: Setup leaves it as it is, never makes a
// "Starting Soon 2" next to it).
std::string have_scene(int key, bool *by_setup = nullptr)
{
	const std::string want_tag = std::string(KEY_IDS[key]) + ":";
	const QString want_name = QString::fromUtf8(SCENE_NAMES[key]);
	std::string tagged, named;
	obs_frontend_source_list list = {};
	obs_frontend_get_scenes(&list);
	for (size_t i = 0; i < list.sources.num && tagged.empty(); i++) {
		obs_source_t *sc = list.sources.array[i];
		const char *n = obs_source_get_name(sc);
		if (named.empty() && QString::fromUtf8(n).trimmed().compare(want_name, Qt::CaseInsensitive) == 0)
			named = n;
		for (obs_source_t *s : scene_sources(sc))
			if (tag_of(s).rfind(want_tag, 0) == 0) {
				tagged = n;
				break;
			}
	}
	obs_frontend_source_list_free(&list);
	if (by_setup)
		*by_setup = !tagged.empty();
	return tagged.empty() ? named : tagged;
}

// ------------------------------------------------------------------ text and colours

// "Starting Soon" -> "S t a r t i n g   S o o n" (the subtitle in capitals too), as the Onyx menus.
std::string spaced_text(const std::string &plain, bool caps)
{
	QString in = QString::fromStdString(plain).simplified();
	if (caps)
		in = in.toUpper();
	QString out;
	for (int i = 0; i < in.size(); i++) {
		if (in[i] == ' ') {
			out += "   ";
			continue;
		}
		if (!out.isEmpty() && !out.endsWith(' '))
			out += ' ';
		out += in[i];
	}
	return out.toStdString();
}

std::string channel_name()
{
	si::Service &s = si::Service::get();
	for (int pf : {si::TWITCH, si::KICK, si::YOUTUBE}) {
		QString l = s.login(pf);
		if (!l.isEmpty())
			return l.toStdString();
	}
	return "";
}

std::string display_text(const Cfg &c, int key, bool sub)
{
	std::string t = sub ? c.subs[key] : c.titles[key];
	if (sub && key == START && t.empty())
		t = channel_name();
	if (sub && t.empty())
		t = "Stream starting soon";
	return c.spaced ? spaced_text(t, sub) : t;
}

// ABGR, as OBS keeps colours
uint32_t abgr(int r, int g, int b)
{
	return 0xFF000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

uint32_t role_color(const std::string &palette, const std::string &role)
{
	const bool crimson = palette == "crimson";
	if (role == "accent")
		return crimson ? abgr(196, 42, 31) : abgr(94, 224, 196);
	if (role == "subtitle")
		return crimson ? abgr(160, 147, 142) : abgr(138, 160, 172);
	return crimson ? abgr(230, 220, 214) : abgr(226, 236, 240); // title, countdown
}

// GDI+ text sees the fonts Sintools ships once they're added for this process (load()).
bool font_exists(const wchar_t *face)
{
	HDC dc = GetDC(nullptr);
	LOGFONTW lf = {};
	lf.lfCharSet = DEFAULT_CHARSET;
	wcsncpy_s(lf.lfFaceName, face, _TRUNCATE);
	bool found = false;
	EnumFontFamiliesExW(
		dc, &lf, [](const LOGFONTW *, const TEXTMETRICW *, DWORD, LPARAM p) -> int {
			*reinterpret_cast<bool *>(p) = true;
			return 0;
		},
		(LPARAM)&found, 0);
	ReleaseDC(nullptr, dc);
	return found;
}

std::string title_face()
{
	if (font_exists(L"Cormorant Garamond Light"))
		return "Cormorant Garamond Light";
	if (font_exists(L"Cormorant Garamond"))
		return "Cormorant Garamond";
	return "Georgia";
}

std::string ui_face(const wchar_t *want, const char *name)
{
	return font_exists(want) ? name : "Segoe UI";
}

// ------------------------------------------------------------------ applying the look (UI thread)

void apply_look()
{
	Cfg c = cfg();
	// every Hex Backdrop
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			if (strcmp(obs_source_get_unversioned_id(s), BACKDROP_ID) != 0)
				return true;
			const Cfg &c = *static_cast<Cfg *>(p);
			st::Data d = st::data_new();
			obs_data_set_string(d.get(), "palette", c.look.palette.c_str());
			obs_data_set_bool(d.get(), "grain", c.look.grain);
			obs_source_update(s, d.get());
			return true;
		},
		&c);
	// every Hex Wave in the transition list
	obs_frontend_source_list list = {};
	obs_frontend_get_transitions(&list);
	for (size_t i = 0; i < list.sources.num; i++) {
		obs_source_t *t = list.sources.array[i];
		if (strcmp(obs_source_get_unversioned_id(t), WAVE_ID) != 0)
			continue;
		obs_data_t *cur = obs_source_get_settings(t);
		const bool own_sources = strcmp(obs_data_get_string(cur, "sounds"), "sources") == 0;
		obs_data_release(cur);
		st::Data d = st::data_new();
		obs_data_set_string(d.get(), "palette", c.look.palette.c_str());
		obs_data_set_double(d.get(), "glow", c.look.glow);
		obs_data_set_double(d.get(), "ui_out", c.look.ui_out);
		obs_data_set_double(d.get(), "ui_in", c.look.ui_in);
		// (a transition set to play your own media sources keeps them, while sound is on)
		if (!c.look.sound)
			obs_data_set_string(d.get(), "sounds", "off");
		else if (!own_sources)
			obs_data_set_string(d.get(), "sounds", "builtin");
		obs_data_set_int(d.get(), "volume", c.look.volume);
		obs_data_set_bool(d.get(), "monitor", c.look.monitor);
		obs_source_update(t, d.get());
	}
	obs_frontend_source_list_free(&list);
	// the menu text Setup made: its colours follow the palette
	each_tagged([&](int, const std::string &role, obs_source_t *s) {
		st::Data d = st::data_new();
		obs_data_set_int(d.get(), "color", role_color(c.look.palette, role));
		obs_source_update(s, d.get());
	});
}

void apply_texts()
{
	Cfg c = cfg();
	each_tagged([&](int key, const std::string &role, obs_source_t *s) {
		if (role != "title" && role != "subtitle")
			return;
		st::Data d = st::data_new();
		obs_data_set_string(d.get(), "text", display_text(c, key, role == "subtitle").c_str());
		obs_source_update(s, d.get());
	});
}

// ------------------------------------------------------------------ sounds

std::mutex g_sfx_mu;
obs_source_t *g_sfx[2] = {nullptr, nullptr}; // (referenced)
int g_sfx_mon[2] = {-1, -1}; // monitoring as last set (OBS 33 logs a deprecation for each get or set)
obs_scene_t *g_sfx_scene = nullptr;
int g_sfx_ch = -1;
const char *SFX_FILES[2] = {"sounds/hex-cover.wav", "sounds/hex-reveal.wav"};

void sounds_release()
{
	std::lock_guard<std::mutex> l(g_sfx_mu);
	if (g_sfx_ch >= 0) {
		obs_source_t *on = obs_get_output_source(g_sfx_ch);
		if (on && g_sfx_scene && on == obs_scene_get_source(g_sfx_scene))
			obs_set_output_source(g_sfx_ch, nullptr);
		obs_source_release(on);
	}
	g_sfx_ch = -1;
	for (obs_source_t *&s : g_sfx) {
		obs_source_release(s);
		s = nullptr;
	}
	g_sfx_mon[0] = g_sfx_mon[1] = -1;
	obs_scene_release(g_sfx_scene);
	g_sfx_scene = nullptr;
}

// ------------------------------------------------------------------ the countdown

struct Countdown {
	obs_source_t *self;
	std::string last_written;
	std::string pending;
	double pending_since = 0;
	bool primed = false;
};

std::mutex g_cd_mu;
std::vector<std::pair<Countdown *, obs_weak_source_t *>> g_cds;
QPointer<QTimer> g_cd_timer;

int64_t now_epoch()
{
	return (int64_t)std::time(nullptr);
}

std::string cd_display(const Cfg &c, int64_t now)
{
	if (c.target <= 0)
		return "--:--";
	int64_t left = c.target - now;
	if (left <= 0)
		return c.finished;
	char b[32];
	int64_t h = left / 3600, m = (left / 60) % 60, s = left % 60;
	if (h > 0)
		snprintf(b, sizeof b, "%d:%02d:%02d", (int)h, (int)m, (int)s);
	else
		snprintf(b, sizeof b, "%02d:%02d", (int)m, (int)s);
	return b;
}

void set_target(int64_t t)
{
	{
		std::lock_guard<std::mutex> l(g_mu);
		g_cfg.target = t;
	}
	save_cfg();
}

// Typed into the countdown's text: "10" (minutes), "10m", "90s", "1h30", "7:30pm", "19:30", "7pm".
std::optional<int64_t> parse_time(const std::string &text, int64_t now)
{
	std::string s;
	for (char ch : text)
		if (!isspace((unsigned char)ch))
			s += (char)tolower((unsigned char)ch);
	if (s.empty())
		return std::nullopt;
	std::smatch m;
	if (std::regex_match(s, m, std::regex(R"((\d+(?:\.\d*)?)(?:m|min|mins)?)")))
		return now + (int64_t)std::llround(std::stod(m[1]) * 60);
	if (std::regex_match(s, m, std::regex(R"((\d+)s)")))
		return now + std::stoll(m[1]);
	if (std::regex_match(s, m, std::regex(R"((\d+)h(\d*)m?)")))
		return now + std::stoll(m[1]) * 3600 + (m[2].length() ? std::stoll(m[2]) : 0) * 60;
	if (std::regex_match(s, m, std::regex(R"((\d\d?):?(\d\d)?([ap])?m?)")) &&
	    (m[3].matched || s.find(':') != std::string::npos)) {
		int hh = std::stoi(m[1]), mm = m[2].matched ? std::stoi(m[2]) : 0;
		if (hh > 23 || mm > 59)
			return std::nullopt;
		time_t tn = (time_t)now;
		tm lt;
		localtime_s(&lt, &tn);
		auto at = [&](int hour) {
			tm x = lt;
			x.tm_hour = hour;
			x.tm_min = mm;
			x.tm_sec = 0;
			x.tm_isdst = -1;
			time_t e = mktime(&x);
			if (e <= tn) {
				x.tm_mday += 1;
				e = mktime(&x);
			}
			return (int64_t)e;
		};
		if (m[3].matched)
			return at(hh % 12 + (m[3] == "p" ? 12 : 0));
		if (hh >= 13 || hh == 0)
			return at(hh);
		return std::min(at(hh % 12), at(hh % 12 + 12)); // "7:30": the next one
	}
	return std::nullopt;
}

std::string text_of(obs_source_t *src)
{
	obs_data_t *d = obs_source_get_settings(src);
	std::string t = obs_data_get_string(d, "text");
	obs_data_release(d);
	return t;
}

void write_text(obs_source_t *src, const std::string &text)
{
	st::Data d = st::data_new();
	obs_data_set_string(d.get(), "text", text.c_str());
	obs_source_update(src, d.get());
}

// UI thread, 4 times a second: every countdown's text.
void cd_tick()
{
	std::vector<obs_source_t *> filters;
	{
		std::lock_guard<std::mutex> l(g_cd_mu);
		for (auto &p : g_cds)
			if (obs_source_t *f = obs_weak_source_get_source(p.second))
				filters.push_back(f);
	}
	const int64_t now = now_epoch();
	Cfg c = cfg();
	const std::string disp = cd_display(c, now);
	for (obs_source_t *f : filters) {
		auto *cd = static_cast<Countdown *>(obs_obj_get_data(f));
		obs_source_t *parent = obs_filter_get_parent(f);
		if (cd && parent && obs_source_enabled(f)) {
			std::string text = text_of(parent);
			if (!cd->primed) {
				cd->primed = true;
				cd->last_written = text; // (what it shows at start-up is ours, not a new time)
			}
			if (text != cd->last_written && text != disp) {
				// Typed in: once it hasn't changed for a second, read it as a time.
				const double t = st::now_s();
				if (text != cd->pending) {
					cd->pending = text;
					cd->pending_since = t;
				} else if (t - cd->pending_since >= 1.0) {
					cd->pending.clear();
					if (auto when = parse_time(text, now)) {
						set_target(*when);
						c = cfg();
					}
					cd->last_written.clear(); // (rewrite it: the time, or what it showed)
				}
			} else {
				cd->pending.clear();
				const std::string want = cd_display(c, now);
				if (text != want) {
					write_text(parent, want);
					cd->last_written = want;
				}
			}
		}
		obs_source_release(f);
	}
}

bool scene_has_countdown(obs_source_t *scene_src)
{
	for (obs_source_t *s : scene_sources(scene_src))
		if (has_filter_id(s, COUNTDOWN_ID))
			return true;
	return false;
}

// A scene holding a countdown went on air (or the stream started on one): start it, unless one runs.
void maybe_auto_start()
{
	Cfg c = cfg();
	if (c.auto_min <= 0 || (c.target > now_epoch()))
		return;
	obs_source_t *cur = obs_frontend_get_current_scene();
	const bool has = cur && scene_has_countdown(cur);
	obs_source_release(cur);
	if (has)
		set_target(now_epoch() + (int64_t)c.auto_min * 60);
}

void countdown_add(int minutes)
{
	Cfg c = cfg();
	const int64_t now = now_epoch();
	int64_t base = c.target > now ? c.target : now;
	int64_t t = base + (int64_t)minutes * 60;
	set_target(t <= now ? now : t);
}

void on_hotkey(void *p, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	switch ((int)(intptr_t)p) {
	case HK_PLUS1:
		countdown_add(1);
		break;
	case HK_MINUS1:
		countdown_add(-1);
		break;
	case HK_PLUS5:
		countdown_add(5);
		break;
	case HK_R5:
		set_target(now_epoch() + 5 * 60);
		break;
	case HK_R10:
		set_target(now_epoch() + 10 * 60);
		break;
	case HK_R15:
		set_target(now_epoch() + 15 * 60);
		break;
	case HK_STOP:
		set_target(0);
		break;
	}
}

void load_hotkey(obs_hotkey_id id, const QJsonArray &a)
{
	if (a.isEmpty())
		return;
	QJsonObject w{{"a", a}};
	st::Data d = st::data_json(QJsonDocument(w).toJson(QJsonDocument::Compact).toStdString());
	if (!d)
		return;
	obs_data_array_t *arr = obs_data_get_array(d.get(), "a");
	obs_hotkey_load(id, arr);
	obs_data_array_release(arr);
}

// The Countdown filter: nothing to draw; cd_tick writes its source's text.
void register_countdown()
{
	obs_source_info si = {};
	si.id = COUNTDOWN_ID;
	si.type = OBS_SOURCE_TYPE_FILTER;
	si.output_flags = OBS_SOURCE_VIDEO;
	si.get_name = [](void *) { return "Sintools Countdown"; };
	si.create = [](obs_data_t *, obs_source_t *src) -> void * {
		auto *cd = new Countdown{src};
		std::lock_guard<std::mutex> l(g_cd_mu);
		g_cds.push_back({cd, obs_source_get_weak_source(src)});
		return cd;
	};
	si.destroy = [](void *d) {
		auto *cd = static_cast<Countdown *>(d);
		{
			std::lock_guard<std::mutex> l(g_cd_mu);
			for (auto it = g_cds.begin(); it != g_cds.end(); ++it)
				if (it->first == cd) {
					obs_weak_source_release(it->second);
					g_cds.erase(it);
					break;
				}
		}
		delete cd;
	};
	si.get_properties = [](void *) {
		obs_properties_t *p = obs_properties_create();
		obs_properties_add_text(p, "about",
					"This Text source shows the countdown: one for all of them, set on the settings page "
					"(Backgrounds & Transitions), with hotkeys (Settings → Hotkeys: Sintools: Countdown), "
					"or by typing a time as the source's text: 10 (minutes), 90s, 1h30, 7:30pm or 19:30. It "
					"starts by itself when a scene holding it goes on air.",
					OBS_TEXT_INFO);
		obs_properties_add_button(p, "open", "Countdown settings", [](obs_properties_t *, obs_property_t *, void *) {
			st::open_settings("themes");
			return false;
		});
		return p;
	};
	si.video_render = [](void *d, gs_effect_t *) { obs_source_skip_video_filter(static_cast<Countdown *>(d)->self); };
	obs_register_source(&si);
}

// ------------------------------------------------------------------ setup (UI thread)

obs_source_t *find_backdrop() // (referenced) the first Hex Backdrop, else a new one
{
	obs_source_t *out = nullptr;
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			if (strcmp(obs_source_get_unversioned_id(s), BACKDROP_ID) != 0)
				return true;
			*static_cast<obs_source_t **>(p) = obs_source_get_ref(s);
			return false;
		},
		&out);
	if (out)
		return out;
	Look lk = look();
	st::Data d = st::data_new();
	obs_data_set_string(d.get(), "palette", lk.palette.c_str());
	obs_data_set_bool(d.get(), "grain", lk.grain);
	return obs_source_create(BACKDROP_ID, unique_name("Hex Backdrop").c_str(), d.get(), nullptr);
}

void add_ink(obs_source_t *src, int shape, double sheen, double motion)
{
	st::Data d = st::data_new();
	obs_data_set_int(d.get(), "shape", shape);
	obs_data_set_double(d.get(), "sheen", sheen);
	obs_data_set_double(d.get(), "motion", motion);
	obs_source_t *f = obs_source_create_private(INK_ID, "Ink Reveal", d.get());
	if (f) {
		obs_source_filter_add(src, f);
		obs_source_release(f);
	}
}

obs_source_t *make_text(const std::string &name, const std::string &text, const std::string &face, int size,
			uint32_t color, const std::string &tag)
{
	st::Data d = st::data_new();
	obs_data_set_string(d.get(), "text", text.c_str());
	st::Data font = st::data_new();
	obs_data_set_string(font.get(), "face", face.c_str());
	obs_data_set_string(font.get(), "style", "Regular");
	obs_data_set_int(font.get(), "size", size);
	obs_data_set_int(font.get(), "flags", 0);
	obs_data_set_obj(d.get(), "font", font.get());
	obs_data_set_int(d.get(), "color", color);
	obs_data_set_string(d.get(), "align", "center");
	obs_data_set_string(d.get(), "valign", "center");
	obs_data_set_string(d.get(), "sintools_theme", tag.c_str());
	const char *id = obs_get_latest_input_type_id("text_gdiplus");
	return obs_source_create(id ? id : "text_gdiplus", unique_name(name).c_str(), d.get(), nullptr);
}

void place(obs_scene_t *scene, obs_source_t *src, double x, double y, double k)
{
	obs_sceneitem_t *it = obs_scene_add(scene, src);
	if (!it)
		return;
	obs_sceneitem_set_alignment(it, 0); // (centre: the position is the source's middle)
	vec2 p, s;
	vec2_set(&p, (float)x, (float)y);
	vec2_set(&s, (float)k, (float)k);
	obs_sceneitem_set_pos(it, &p);
	obs_sceneitem_set_scale(it, &s);
}

// One menu scene, as the Onyx menus: the backdrop, a title, a hairline, (a countdown,) a subtitle.
std::string build_scene(int key, obs_source_t *backdrop)
{
	Cfg c = cfg();
	obs_video_info ovi;
	const bool have = obs_get_video_info(&ovi);
	const double W = have ? ovi.base_width : 1920, H = have ? ovi.base_height : 1080;
	const double k = H / 1080.0, cx = W / 2;

	const std::string name = unique_name(SCENE_NAMES[key]);
	obs_scene_t *scene = obs_scene_create(name.c_str());
	if (!scene)
		return "";
	obs_sceneitem_t *bi = obs_scene_add(scene, backdrop);
	if (bi) {
		vec2 b;
		vec2_set(&b, (float)W, (float)H);
		obs_sceneitem_set_bounds_type(bi, OBS_BOUNDS_STRETCH);
		obs_sceneitem_set_bounds(bi, &b);
	}
	const std::string prefix = key == START ? "Starting" : key == BRB ? "BRB" : "Ending";
	const std::string tag = KEY_IDS[key];
	const std::string &pal = c.look.palette;
	const bool start = key == START;

	obs_source_t *title = make_text(prefix + " Title", display_text(c, key, false), title_face(), 128,
					role_color(pal, "title"), tag + ":title");
	if (title) {
		add_ink(title, 0, 1.0, 0.4);
		place(scene, title, cx, (start ? 415 : 470) * k, k);
		obs_source_release(title);
	}

	st::Data ad = st::data_new();
	obs_data_set_int(ad.get(), "color", role_color(pal, "accent"));
	obs_data_set_int(ad.get(), "width", 220);
	obs_data_set_int(ad.get(), "height", 2);
	obs_data_set_string(ad.get(), "sintools_theme", (tag + ":accent").c_str());
	const char *cid = obs_get_latest_input_type_id("color_source");
	obs_source_t *accent = obs_source_create(cid ? cid : "color_source", unique_name(prefix + " Accent").c_str(),
						 ad.get(), nullptr);
	if (accent) {
		add_ink(accent, 2, 0.0, 0.5);
		place(scene, accent, cx, (start ? 518 : 575) * k, k);
		obs_source_release(accent);
	}

	if (start) {
		obs_source_t *count = make_text("Starting Countdown", cd_display(c, now_epoch()),
						ui_face(L"Segoe UI Light", "Segoe UI Light"), 88,
						role_color(pal, "countdown"), tag + ":countdown");
		if (count) {
			add_ink(count, 0, 0.6, 0.4);
			obs_source_t *f = obs_source_create_private(COUNTDOWN_ID, "Sintools Countdown", nullptr);
			if (f) {
				obs_source_filter_add(count, f);
				obs_source_release(f);
			}
			place(scene, count, cx, 610 * k, k);
			obs_source_release(count);
		}
	}

	obs_source_t *sub = make_text(prefix + " Subtitle", display_text(c, key, true),
				      ui_face(L"Segoe UI Semilight", "Segoe UI Semilight"), 28,
				      role_color(pal, "subtitle"), tag + ":subtitle");
	if (sub) {
		add_ink(sub, 0, 0.0, 1.0);
		place(scene, sub, cx, (start ? 700 : 640) * k, k);
		obs_source_release(sub);
	}
	obs_scene_release(scene);
	return name;
}

// Hex Wave into OBS's transition list (it has no API for that: its own "+" does it, which asks for a
// name, answered here, and opens the Properties, closed here), then the current transition.
std::string use_transition(bool &added)
{
	added = false;
	obs_source_t *t = listed_wave();
	if (!t) {
		auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
		const int idx = main ? main->metaObject()->indexOfMethod("AddTransition(const char*)") : -1;
		if (idx < 0)
			return "Couldn't add Hex Wave to OBS's transitions. Add it by hand: the + under Scene Transitions → Sintools Hex Wave.";
		// (an older Hex Wave, the obs-shaderfilter one, may have the name)
		std::string name = transition_named("Hex Wave") ? "Sintools Hex Wave" : "Hex Wave";
		for (int i = 2; transition_named(name); i++)
			name = "Sintools Hex Wave " + std::to_string(i);
		QString qn = QString::fromStdString(name);
		QTimer::singleShot(0, [qn] {
			if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
				if (auto *le = d->findChild<QLineEdit *>())
					le->setText(qn);
				d->accept();
			}
		});
		const char *id = WAVE_ID;
		void *args[] = {nullptr, (void *)&id};
		QMetaObject::metacall(main, QMetaObject::InvokeMetaMethod, idx, args);
		for (QWidget *w : QApplication::topLevelWidgets())
			if (w->isVisible() && strcmp(w->metaObject()->className(), "OBSBasicProperties") == 0)
				w->close();
		t = listed_wave();
		if (!t)
			return "Couldn't add Hex Wave to OBS's transitions. Add it by hand: the + under Scene Transitions → Sintools Hex Wave.";
		added = true;
	}
	obs_frontend_set_current_transition(t);
	obs_frontend_set_transition_duration(WAVE_MS);
	obs_source_release(t);
	apply_look();
	return "";
}

// ------------------------------------------------------------------ the page (UI thread)

template<typename F> std::optional<std::string> on_ui_wait(F fn)
{
	if (obs_in_task_thread(OBS_TASK_UI))
		return fn();
	auto pr = std::make_shared<std::promise<std::string>>();
	auto fut = pr->get_future();
	auto *heap = new std::function<void()>([pr, fn] { pr->set_value(fn()); });
	obs_queue_task(
		OBS_TASK_UI,
		[](void *p) {
			std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()> *>(p));
			(*f)();
		},
		heap, false);
	try {
		if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
			return std::nullopt;
		return fut.get();
	} catch (...) {
		return std::nullopt;
	}
}

QJsonObject cfg_json(const Cfg &c)
{
	QJsonObject o;
	o["palette"] = QString::fromStdString(c.look.palette);
	o["grain"] = c.look.grain;
	o["glow"] = c.look.glow;
	o["uiOut"] = c.look.ui_out;
	o["uiIn"] = c.look.ui_in;
	o["sound"] = c.look.sound;
	o["volume"] = c.look.volume;
	o["monitor"] = c.look.monitor;
	QJsonObject titles, subs;
	for (int k = 0; k < KEYS; k++) {
		titles[KEY_IDS[k]] = QString::fromStdString(c.titles[k]);
		subs[KEY_IDS[k]] = QString::fromStdString(c.subs[k]);
	}
	o["titles"] = titles;
	o["subs"] = subs;
	o["spaced"] = c.spaced;
	o["autoMin"] = c.auto_min;
	o["finished"] = QString::fromStdString(c.finished);
	return o;
}

std::string page_json_ui()
{
	Cfg c = cfg();
	QJsonObject o;
	o["cfg"] = cfg_json(c);
	o["channel"] = QString::fromStdString(channel_name());

	// the themes: one so far (the page draws the gallery from this)
	QJsonArray themes;
	themes.append(QJsonObject{
		{"id", "hex"},
		{"name", "Hex"},
		{"desc", "A drifting hex lattice with a radar sweep, twinkling cells and tracers. Hex cells pop in to cover a "
			 "scene change and spin away to reveal the next."},
		{"palettes", QJsonArray{QJsonObject{{"id", "onyx"}, {"name", "Onyx"}, {"hint", "Teal, blue and violet"}},
					QJsonObject{{"id", "crimson"}, {"name", "Crimson"}, {"hint", "Black and red"}}}},
	});
	o["themes"] = themes;

	QJsonObject s;
	// the transition
	obs_source_t *cur = obs_frontend_get_current_transition();
	obs_source_t *lw = listed_wave();
	s["transition"] = cur && strcmp(obs_source_get_unversioned_id(cur), WAVE_ID) == 0 ? "current"
			  : lw                                                            ? "listed"
											  : "none";
	s["transitionName"] = cur ? obs_source_get_name(cur) : "";
	obs_source_release(cur);
	obs_source_release(lw);
	// the scenes
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	QJsonArray menus, all;
	for (size_t i = 0; i < scenes.sources.num; i++) {
		obs_source_t *sc = scenes.sources.array[i];
		const char *n = obs_source_get_name(sc);
		all.append(n);
		if (is_menu_scene(sc))
			menus.append(n);
	}
	obs_frontend_source_list_free(&scenes);
	s["menuScenes"] = menus;
	s["scenes"] = all;
	QJsonObject made, have;
	for (int k = 0; k < KEYS; k++) {
		const std::string n = have_scene(k);
		made[KEY_IDS[k]] = !n.empty();
		have[KEY_IDS[k]] = QString::fromStdString(n);
	}
	s["made"] = made;
	s["have"] = have;
	obs_source_t *now_scene = obs_frontend_get_current_scene();
	s["currentScene"] = now_scene ? obs_source_get_name(now_scene) : "";
	s["currentIsMenu"] = now_scene && is_menu_scene(now_scene);
	obs_source_release(now_scene);
	int backdrops = 0;
	obs_enum_sources(
		[](void *p, obs_source_t *src) {
			if (strcmp(obs_source_get_unversioned_id(src), BACKDROP_ID) == 0)
				++*static_cast<int *>(p);
			return true;
		},
		&backdrops);
	s["backdrops"] = backdrops;
	s["live"] = obs_frontend_streaming_active() || obs_frontend_recording_active();
	// the countdown
	const int64_t now = now_epoch();
	QJsonObject cd;
	cd["running"] = c.target > now;
	cd["left"] = (double)std::max<int64_t>(0, c.target - now);
	cd["text"] = QString::fromStdString(cd_display(c, now));
	{
		std::lock_guard<std::mutex> l(g_cd_mu);
		cd["sources"] = (int)g_cds.size();
	}
	s["countdown"] = cd;
	o["state"] = s;
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

std::string with_note(const std::string &note, bool error = false)
{
	std::string j = page_json_ui();
	if (note.empty())
		return j;
	j.pop_back();
	return j + ",\"" + (error ? "error" : "note") + "\":" + st::jstr(note) + "}";
}

std::string page_do_ui(const std::string &what, const std::string &body)
{
	QJsonObject b = QJsonDocument::fromJson(QByteArray::fromStdString(body)).object();
	if (what == "setup") {
		std::set<std::string> want;
		for (const QJsonValue &v : b.value("scenes").toArray())
			want.insert(v.toString().toStdString());
		if (!b.contains("scenes"))
			want = {"start", "brb", "end"};
		obs_source_t *backdrop = find_backdrop();
		if (!backdrop)
			return "{\"error\":\"Couldn't create the Hex Backdrop.\"}";
		// (OBS puts each new scene right under the current one: made last to first, they list in order)
		std::vector<std::string> made, kept;
		for (int k = KEYS - 1; k >= 0; k--) {
			if (!want.count(KEY_IDS[k]))
				continue;
			// (never a second one: a scene you have under that name, or made by Setup, stays as it is)
			bool by_setup = false;
			if (std::string have = have_scene(k, &by_setup); !have.empty()) {
				if (!by_setup)
					kept.insert(kept.begin(), have);
				continue;
			}
			std::string n = build_scene(k, backdrop);
			if (!n.empty())
				made.insert(made.begin(), n);
		}
		obs_source_release(backdrop);
		bool added = false;
		std::string err = use_transition(added);
		apply_look();
		auto list = [](const std::vector<std::string> &v) {
			std::string out;
			for (size_t i = 0; i < v.size(); i++)
				out += (i ? (i + 1 == v.size() ? " and " : ", ") : "") + std::string("“") + v[i] + "”";
			return out;
		};
		std::string note = made.empty() ? "Hex Wave is your transition." : "Made " + list(made) + ", and Hex Wave is your transition.";
		if (!kept.empty())
			note += " You already had " + list(kept) + ": left as " + (kept.size() > 1 ? "they are." : "it is.");
		if (!err.empty())
			return with_note(err, true);
		return with_note(note);
	}
	if (what == "transition") {
		bool added = false;
		std::string err = use_transition(added);
		return err.empty() ? with_note("Hex Wave is your transition.") : with_note(err, true);
	}
	if (what == "backdrop") {
		obs_source_t *sc = obs_frontend_preview_program_mode_active() ? obs_frontend_get_current_preview_scene()
									       : obs_frontend_get_current_scene();
		if (!sc)
			return with_note("No scene to add it to.", true);
		std::string note;
		if (is_menu_scene(sc)) {
			note = std::string("“") + obs_source_get_name(sc) + "” already has a Hex Backdrop.";
		} else {
			obs_source_t *bd = find_backdrop();
			obs_sceneitem_t *it = bd ? obs_scene_add(obs_scene_from_source(sc), bd) : nullptr;
			if (it) {
				obs_video_info ovi;
				if (obs_get_video_info(&ovi)) {
					vec2 sz;
					vec2_set(&sz, (float)ovi.base_width, (float)ovi.base_height);
					obs_sceneitem_set_bounds_type(it, OBS_BOUNDS_STRETCH);
					obs_sceneitem_set_bounds(it, &sz);
				}
				obs_sceneitem_set_order(it, OBS_ORDER_MOVE_BOTTOM);
				note = std::string("Added the Hex Backdrop to “") + obs_source_get_name(sc) +
				       "”, under everything: it's a menu scene now.";
			} else {
				note = "Couldn't add the Hex Backdrop.";
			}
			obs_source_release(bd);
		}
		obs_source_release(sc);
		apply_look();
		return with_note(note);
	}
	if (what == "props") {
		obs_source_t *t = listed_wave();
		if (!t)
			return with_note("Set up Hex Wave first.", true);
		obs_frontend_open_source_properties(t);
		obs_source_release(t);
		return with_note("");
	}
	if (what == "count") {
		int m = (int)clampd(b["minutes"].toDouble(5), 0, 600);
		set_target(now_epoch() + (int64_t)m * 60);
		cd_tick();
		return with_note("");
	}
	if (what == "add") {
		countdown_add((int)clampd(b["minutes"].toDouble(1), -600, 600));
		cd_tick();
		return with_note("");
	}
	if (what == "stop") {
		set_target(0);
		cd_tick();
		return with_note("");
	}
	return "{\"error\":\"unknown\"}";
}

} // namespace

// ------------------------------------------------------------------ public

void register_sources()
{
	register_ink();
	register_countdown();
}

Look look()
{
	std::lock_guard<std::mutex> l(g_mu);
	return g_cfg.look;
}

void load()
{
	load_cfg();
	// The fonts Sintools ships, for this process's GDI+ text (the menu titles use Cormorant Garamond).
	for (const char *f : {"fonts/CormorantGaramond-Variable.ttf"}) {
		std::string p = abs_path(st::module_data_path(f));
		if (!p.empty() && AddFontResourceExW(st::widen(p).c_str(), FR_PRIVATE, nullptr) == 0)
			st::warn("couldn't add %s for text sources", f);
	}
	for (int i = 0; i < HK_COUNT; i++) {
		g_hk[i] = obs_hotkey_register_frontend(HK_IDS[i], HK_NAMES[i], on_hotkey, (void *)(intptr_t)i);
		load_hotkey(g_hk[i], g_hk_saved[i]);
	}
	g_alive = true;
}

void loaded()
{
	if (!g_cd_timer) {
		g_cd_timer = new QTimer();
		g_cd_timer->setInterval(250);
		QObject::connect(g_cd_timer, &QTimer::timeout, [] { cd_tick(); });
		g_cd_timer->start();
	}
	sounds_prepare();
	maybe_auto_start(); // (OBS opened on Starting Soon: it counts, as on switching to it)
}

void scene_changed()
{
	maybe_auto_start();
}

void stream_started()
{
	maybe_auto_start();
}

void collection_changed()
{
	{
		std::lock_guard<std::mutex> l(g_sfx_mu);
		g_sfx_ch = -1; // (OBS cleared every channel)
	}
	sounds_prepare();
}

void exit()
{
	g_alive = false;
	save_cfg();
	delete g_cd_timer.data();
	sounds_release();
}

void unload()
{
	for (obs_hotkey_id &id : g_hk) {
		if (id != OBS_INVALID_HOTKEY_ID)
			obs_hotkey_unregister(id);
		id = OBS_INVALID_HOTKEY_ID;
	}
	sounds_release();
}

// ---- sounds

void sounds_prepare()
{
	std::lock_guard<std::mutex> l(g_sfx_mu);
	if (!g_alive)
		return;
	if (!g_sfx_scene) {
		g_sfx_scene = obs_scene_create_private("Sintools transition sounds");
		for (int i = 0; i < 2; i++) {
			st::Data d = st::data_new();
			obs_data_set_bool(d.get(), "is_local_file", true);
			obs_data_set_string(d.get(), "local_file", abs_path(st::module_data_path(SFX_FILES[i])).c_str());
			obs_data_set_bool(d.get(), "looping", false);
			obs_data_set_bool(d.get(), "restart_on_activate", true); // (not playing until shown, then stopped)
			obs_data_set_bool(d.get(), "close_when_inactive", false);
			obs_data_set_bool(d.get(), "clear_on_media_end", true);
			obs_data_set_bool(d.get(), "hw_decode", false);
			g_sfx[i] = obs_source_create_private("ffmpeg_source", i ? "Sintools Hex Reveal" : "Sintools Hex Cover",
							     d.get());
			if (g_sfx[i]) {
				obs_source_set_volume(g_sfx[i], 0.0f); // (silent until a wave plays it)
				obs_scene_add(g_sfx_scene, g_sfx[i]);
			}
		}
	}
	if (!g_sfx_scene)
		return;
	obs_source_t *ss = obs_scene_get_source(g_sfx_scene);
	if (g_sfx_ch >= 0) {
		obs_source_t *on = obs_get_output_source(g_sfx_ch);
		obs_source_release(on);
		if (on == ss)
			return;
	}
	// A spare output channel, from the top (OBS's own are 0 to 6; others' plugins start low).
	g_sfx_ch = -1;
	for (int ch = MAX_CHANNELS - 1; ch >= 8 && g_sfx_ch < 0; ch--) {
		obs_source_t *on = obs_get_output_source(ch);
		if (!on)
			g_sfx_ch = ch;
		obs_source_release(on);
	}
	if (g_sfx_ch < 0) {
		st::warn("Hex Wave: no spare output channel for its sounds");
		return;
	}
	for (obs_source_t *s : g_sfx)
		if (s)
			obs_source_set_volume(s, 0.0f);
	obs_set_output_source(g_sfx_ch, ss);
	for (obs_source_t *s : g_sfx)
		if (s)
			obs_source_media_stop(s);
}

void sound_play(int which, double late, int volume, bool monitor)
{
	std::lock_guard<std::mutex> l(g_sfx_mu);
	obs_source_t *src = which >= 0 && which < 2 ? g_sfx[which] : nullptr;
	if (!src || g_sfx_ch < 0)
		return;
	const double len = (double)obs_source_media_get_duration(src) / 1000;
	if (len > 0 && late > len - 0.1)
		return; // (entered so late the sound would already be over)
	if (g_sfx_mon[which] != (int)monitor) {
		obs_source_set_monitoring_type(src, monitor ? OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT : OBS_MONITORING_TYPE_NONE);
		g_sfx_mon[which] = (int)monitor;
	}
	obs_source_set_volume(src, (float)(std::max(0, volume) / 100.0));
	obs_source_media_restart(src);
	if (late > 0.03)
		obs_source_media_set_time(src, (int64_t)(late * 1000));
}

void sounds_stop()
{
	std::lock_guard<std::mutex> l(g_sfx_mu);
	for (obs_source_t *s : g_sfx)
		if (s)
			obs_source_media_stop(s);
}

// ---- the page

std::string page_json()
{
	if (!g_alive)
		return "{}";
	auto r = on_ui_wait([] { return page_json_ui(); });
	return r ? *r : "{\"error\":\"OBS is busy\"}";
}

std::string page_patch(const std::string &json)
{
	if (!g_alive)
		return "{}";
	auto r = on_ui_wait([json] {
		QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
		{
			std::lock_guard<std::mutex> l(g_mu);
			read_into(g_cfg, o);
		}
		save_cfg();
		apply_look();
		if (o.contains("titles") || o.contains("subs") || o.contains("spaced"))
			apply_texts();
		return page_json_ui();
	});
	return r ? *r : "{\"error\":\"OBS is busy\"}";
}

std::string page_do(const std::string &what, const std::string &body)
{
	if (!g_alive)
		return "{\"error\":\"OBS is closing\"}";
	auto r = on_ui_wait([what, body] { return page_do_ui(what, body); });
	return r ? *r : "{\"error\":\"OBS is busy\"}";
}

} // namespace themes
