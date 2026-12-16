// The Activity dock (Docks → Sintools → Activity): follows, subs, gifts, raids, cheers, Kicks,
// redemptions, hype trains and the rest in a list of their own, away from chat. For channels whose
// chat moves too fast to spot them in Chat+'s activity feed.
//
// It takes its events from the sockets Sintools Alerts already uses (overlay/events.hpp and the
// shared chat feed), so it opens no connection of its own: Twitch's and Kick's chat (subs, gifts,
// raids, cheers, Kicks, hosts, Kick redemptions, watch streaks, first messages), Twitch's EventSub
// with the sign-in (follows, redemptions, emote unlocks, hype trains, power-ups, charity,
// shoutouts, ad breaks), Kick's follows through sindruid.com, and YouTube's live chat as Sintools'
// or OBSPETS' reader broadcasts it (youtube/: Super Chats, Super Stickers, members, milestones,
// gifted memberships, Jewels, new subscribers).
//
// Its settings are on the settings page (Activity dock), kept in activity.json in the config
// folder; the events it keeps are activity-events.json.
#pragma once

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace act {

struct Kind {
	const char *id, *label, *tag; // tag: the short capitals in the list
	const char *color;
	bool on;          // shown by default
	const char *unit; // what its amount counts (nullptr: it has none), for Min and Highlight
	int highlight;    // highlighted from this amount by default (0: never)
	const char *alert; // the Sintools Alerts kind it replays as (nullptr: none)
};
inline constexpr size_t KIND_COUNT = 25;
extern const Kind KINDS[KIND_COUNT];
const Kind *kind(const QString &id);

struct KindCfg {
	bool show = true, sound = false;
	QColor color;
	long long min = 0, highlight = 0;
};

struct Cfg {
	// feed
	bool twitch = true, kick = true, youtube = true;
	QString twitch_channel, kick_channel; // "" = the signed-in one
	bool newest_top = true;
	int keep = 500;
	bool persist = true;
	int on_live = 1; // 0 nothing, 1 a divider, 2 clear
	bool unread = true;
	bool group_gifts = true;
	// the dock's filter menu
	bool only_unread = false, only_highlight = false;
	// look
	int text_size = 12;
	int density = 1; // 0 compact, 1 normal, 2 roomy
	int time = 1;    // 0 off, 1 12-hour, 2 24-hour, 3 time ago
	bool icon = true, tag = true, bar = true, messages = true, alt_rows = false, toolbar = true;
	int msg_lines = 2; // 0 = all
	QColor bg, text;   // invalid = the OBS theme's
	// sound
	bool sound = false;
	QString sound_file = "chime"; // chime | low | a full path
	int volume = 60;
	double sound_gap = 1.0;

	std::map<QString, KindCfg> kinds;
	const KindCfg &of(const QString &id) const;
};

Cfg load_cfg(); // any thread
void save_cfg(const Cfg &c);
Cfg default_cfg();
std::string sound_path(const Cfg &c);

// The settings page's side (settings.cpp; any thread). The page edits activity.json; the dock
// hears about it through its hooks, on the UI thread.
//   page_json()        the settings as the page shows them (activity.json's keys, and soundName)
//   page_kinds_json()  the kinds: [{id, label, unit, color, alert}]
//   page_patch(json)   merges a patch of activity.json's keys ("kinds": {"raid": {"min": 50}});
//                      "soundPick": "chime" | "low" picks a built-in sound. -> page_json()
//   page_reset()       everything back to the defaults. -> page_json()
//   page_do(what)      "test", "clear", "read" (mark all read), "show" (the dock), "play" (the sound)
//   page_sound_file(b) a .wav upload becomes the sound. -> page_json(), or "" if it isn't a .wav
void set_dock_hooks(std::function<void()> changed, std::function<void(const QString &what)> act);
std::string page_json();
std::string page_kinds_json();
std::string page_patch(const std::string &patch);
std::string page_reset();
bool page_do(const std::string &what);
std::string page_sound_file(const std::string &bytes);

// One thing that happened
struct Ev {
	QString kind;     // a KINDS id, or "_live" (a divider)
	QString platform; // twitch | kick | youtube | tips (another site: v["via"] says which)
	QString name, login;
	QString msg;              // the viewer's message
	QHash<QString, QString> v; // its details (Sintools Alerts' {vars}: amount, months, viewers, ...)
	long long n = 0;           // what Min and Highlight compare
	qint64 at = 0;             // ms since the epoch
	QString gift_id;           // a gift bomb's, for its recipients
	QStringList recipients;
	bool unread = false, test = false;

	QJsonObject to_json() const;
	static Ev from_json(const QJsonObject &o);
};

// What comes after the name, in pieces: (text, bold)
std::vector<std::pair<QString, bool>> describe(const Ev &e);

} // namespace act
