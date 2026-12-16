// Sintools Goals: goal bars for multistreamers. Each goal counts what happens on Twitch, Kick and
// YouTube (when Sintools or OBSPETS reads YouTube) with a weight per kind and platform, keeps its progress
// across restarts, and is shown by any number of Sintools Goal sources (source.cpp) and the Goals
// dock (dock.cpp).
//
// The goals are edited on the settings page (Goals) and kept in goals.json in the config folder;
// their progress is goal-state.json. Counting opens nothing of its own: it listens to the sockets
// Sintools Alerts and the Activity dock use (activity/collect.hpp), and to the YouTube reader's
// lines and new subscribers over the chats' broadcast signal (youtube/youtube.hpp).
#pragma once

#include <QColor>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace goals {

// The platforms a goal counts, and the "manual" part (the dock, hotkeys and the page)
enum Pf { TW = 0, KK = 1, YT = 2, MAN = 3, PF_COUNT = 4 };

// What a goal can count. Each has a weight per platform (0: not counted).
enum Kind { FOLLOW, SUB, TIP, RAID, REDEEM, CHARITY, KIND_COUNT };
extern const char *KIND_IDS[KIND_COUNT]; // follow, sub, tip, raid, redeem, charity

struct Milestone {
	double at = 0;
	QString label;
};

struct Goal {
	QString id, name;
	// ---- what counts
	double w[KIND_COUNT][3] = {}; // weight per kind and platform (TW, KK, YT)
	bool resubs = true;          // resubs (and YouTube member milestones) count as subs
	int tiers = 0;               // a Tier 2 and 3 sub: 0 counts 1, 1 like sub points (2, 6), 2 like its price (2, 5)
	bool raid_viewers = false;   // a raid counts its viewers, not 1
	QString reward;              // redemptions: only rewards whose title has one of these (commas)
	bool follow_total = false;   // follows start from the channels' follower totals (kept in sync)
	bool live_only = false;      // count only while OBS is streaming
	// ---- the goal
	double target = 100;
	std::vector<Milestone> milestones; // below the target, ascending
	int bar_to = 0;   // 0: the bar is the whole goal, 1: it fills to the next milestone
	int at_end = 0;   // 0: stays full (keeps counting), 1: starts over
	int reset = 0;    // 0: never, 1: each stream (going live 30 min or more after the last)
	double step = 1;  // what the dock's and the hotkeys' + and - add
	// ---- numbers
	int format = 0;   // 0 a number, 1 money
	QString prefix, suffix;
	int decimals = -1; // -1: auto
	bool compact = false; // 1.2K
	// ---- look
	QString style = "bar"; // bar (texts above) | inside (texts in it) | side (one line) | ring
	QString font = "Segoe UI";
	int weight = 600;
	int text_size = 26;  // px
	int thickness = 12;  // px (the bar's height, or the ring's width)
	int radius = 0;      // % of half the thickness (a ring: 0 cuts its ends square)
	int inset = 0;       // px between the track and the fill
	int outline = 0;     // px
	// (the defaults are Sintools' own look: near-black, one orange, square corners, nothing glowing)
	QColor track = QColor(255, 255, 255), fill = QColor("#e24b1a"), fill2 = QColor("#f0602f"), text = QColor(255, 255, 255),
	       outline_c = QColor(255, 255, 255), panel_c = QColor("#0b0b0b");
	int track_a = 12; // %
	int outline_a = 30;
	bool gradient = false;
	bool split = false; // each platform's share in its own colour
	QColor pf_c[PF_COUNT] = {QColor("#9146ff"), QColor("#53fc18"), QColor("#ff0033"), QColor("#8a8f98")};
	bool panel = false;
	int panel_a = 70, panel_pad = 18, panel_radius = 0;
	bool shine = false, stripes = false, gloss = false; // (effects, all off unless asked for)
	int glow = 0;      // %
	bool ticks = true, tick_labels = true;
	bool shadow = true;
	int align = 0;     // the texts: 0 spread (title left, numbers right), 1 centred
	QString t_title = "Follower goal";
	QString t_numbers = "{current} / {target}";
	QString t_foot = "";
	bool legend = false; // each platform's part under the bar
	// ---- motion
	int speed = 100;       // %
	bool popups = true;    // "+5" rises from the bar
	int hide_idle = 0;     // s: shown only this long after a change (0: always)
	bool celebrate = true, confetti = false;
	bool milestone_fx = true; // a milestone celebrates too
	QString reached_text = "Goal reached";
	QString sound = "chime"; // none | chime | an uploaded file's name (in the config folder's goals/)
	int volume = 70;

	QJsonObject to_json() const;
	static Goal from_json(const QJsonObject &o, const Goal &base);
};

// How far along a goal is
struct State {
	double part[PF_COUNT] = {};    // weighted, per platform (MAN: manual)
	double follows[2] = {};        // TW, KK: the follower totals counted in part[] (follow_total)
	QString last_name, last_pf;    // the last one who counted
	double last_amount = 0;
	qint64 changed = 0;            // ms since the epoch
	double total() const { return part[TW] + part[KK] + part[YT] + part[MAN]; }

	QJsonObject to_json() const;
	static State from_json(const QJsonObject &o);
};

// What the bar shows now (view_of)
struct View {
	double total = 0;  // everything counted (test included)
	double value = 0;  // the number shown as {current} (after a "starts over", the lap's)
	double target = 0; // the number the bar fills to
	double frac = 0;   // 0..1
	double ends[PF_COUNT] = {}; // where each platform's part ends on the bar (0..frac), TW first
	int laps = 0;
	bool reached = false;
	int next = -1;     // the next milestone (index), -1: the target
	std::vector<double> ticks; // milestones' places on the bar, 0..1
	std::vector<int> tick_ms;  // ... and which milestone each is
};
View view_of(const Goal &g, const State &s, double test = 0);

QString fmt(const Goal &g, double v);           // a number as the goal shows it
QString fill_text(const Goal &g, const View &v, const State &s, const QString &tpl); // {vars} put in
QString pf_name(int pf);

// ------------------------------------------------------------------ any thread

std::vector<Goal> list();
std::optional<Goal> goal(const QString &id);
State state(const QString &id);
double test_offset(const QString &id); // a test's made-up amount, while it shows
std::string sound_path(const Goal &g); // "" for none

// What happened to a goal, for the sources and the dock (UI thread)
struct Change {
	QString id;
	double amount = 0;   // added (0: something else changed: the goal's settings, a reset)
	int pf = MAN;
	QString name;
	bool test = false;
	bool reached = false;   // it just reached its target (or a lap)
	int milestone = -1;     // it just passed this milestone
	bool celebrate = false; // asked for (the page's Celebrate)
	bool gone = false;      // deleted
};
struct Listener {
	std::function<void(const Change &)> on_change; // UI thread
};
void listen(const std::shared_ptr<Listener> &l); // held weakly

// ------------------------------------------------------------------ UI thread

void loaded();          // OBS has finished loading (after the overlays): counting starts
void account_changed(); // a sign-in changed
void stream_started();
void stream_stopped();
void exit();            // OBS is closing
void unload();          // module unload

void add(const QString &id, double amount, int pf = MAN, const QString &name = {}); // manual: + or -
void set_value(const QString &id, double v);  // the manual part is set so the total is v
void reset(const QString &id);
void sync_follows(const QString &id = {});    // asks for the follower totals now

// ------------------------------------------------------------------ the settings page (any thread)
//   page_json()          {"twitch", "kick", "youtube", "twitchChannel", "kickChannel", "goals": [...],
//                         "state": {id: {...}}, "youtube_ok": bool}
//   page_patch(json)     {"goal": {"id": ..., keys}} for one goal, or the top-level keys
//   page_new(preset)     a new goal from a preset (follow | sub | tip | money | raid | custom): its id
//   page_delete(id), page_move(id, by)
//   page_do(id, what, n) "add" n, "set" n, "reset", "test", "celebrate", "sync", "dup"
//   page_sound(id, bytes) a .wav upload becomes that goal's sound
std::string page_json();
std::string page_patch(const std::string &patch);
std::string page_new(const std::string &preset);
bool page_delete(const std::string &id);
bool page_move(const std::string &id, int by);
bool page_do(const std::string &id, const std::string &what, double n);
std::string page_sound(const std::string &id, const std::string &bytes);
// The goal as a Sintools Goal source draws it right now, `w` wide: a PNG ("" if it couldn't).
std::string preview_png(const std::string &id, int w);

void register_source(); // source.cpp (module load)
void release_preview();  // source.cpp: the settings page's preview source goes (OBS is closing)

// The dock (dock.cpp) is told when the list of goals changes
void set_list_hook(std::function<void()> fn);

} // namespace goals
