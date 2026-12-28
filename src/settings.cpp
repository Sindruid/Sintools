// The plugin's settings and the settings page's side (see settings.hpp).
#include "settings.hpp"
#include "screen/screen.hpp"
#include "share/share.hpp"
#include "tts/tts.hpp"
#include "chat/chat.hpp"
#include "ears.hpp"
#include "net.hpp"
#include "activity/activity.hpp"
#include "goals/goals.hpp"
#include "stats/stats.hpp"
#include "themes/themes.hpp"
#include "directmic/directmic.hpp"
#include "overlay/alerts.hpp"
#include "overlay/sources.hpp"
#include "engine.hpp"
#include "look.hpp"
#include "mirror.hpp"
#include "account.hpp"
#include "streaminfo/service.hpp"
#include "updater.hpp"
#include "util.hpp"
#include "youtube/youtube.hpp"
#include "tips/tips.hpp"

#include <obs-frontend-api.h>
#include <util/platform.h>

#include <algorithm>
#include <curl/curl.h>

#include <QByteArray>
#include <QRegularExpression>
#include <QUrl>

#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace st {

// {id, label, seal, text, min_label, on, min, vars}
const AlertKind ALERT_KINDS[] = {
	{"follow", "Follow", "NEW", "followed", nullptr, true, 0, ""},
	{"sub", "Sub", "SUB", "subscribed[ \xC2\xB7 {tier}]", nullptr, true, 0, "tier"},
	{"resub", "Resub", "SUB", "resubscribed[ \xC2\xB7 {tier}][ \xC2\xB7 {months} months]", "Fewest Months", true, 0, "tier, months, streak"},
	{"gift", "Gift Sub", "GIFT", "gifted a sub to {recipient}", nullptr, true, 0, "recipient, tier"},
	{"bomb", "Gift Bomb", "GIFT", "gifted {count} sub{s} to chat", "Fewest Subs", true, 1, "count, tier, total"},
	{"raid", "Raid", "RAID", "raiding with {viewers} viewer{s}", "Fewest Viewers", true, 0, "viewers"},
	{"bits", "Cheer", "BITS", "cheered {amount} bit{s}", "Fewest Bits", true, 1, "amount"},
	{"kicks", "Kicks (Kick)", "KICKS", "sent {amount} Kick{s}[ \xC2\xB7 {gift}]", "Fewest Kicks", true, 1, "amount, gift"},
	{"host", "Host (Kick)", "HOST", "hosting with {viewers} viewer{s}", "Fewest Viewers", true, 0, "viewers"},
	{"redeem", "Channel Points", "REDEEM", "redeemed {reward}", "Fewest Points", false, 0, "reward, cost"},
	{"hype", "Hype Train", "HYPE", "{status} level {level}", "Lowest Level", true, 1, "status, level"},
	{"charity", "Charity", "GIVE", "gave {amount}[ to {charity}]", nullptr, true, 0, "amount, charity"},
	{"shoutout", "Shoutout", "SHOUT", "shouted you out to {viewers} viewer{s}", nullptr, true, 0, "viewers"},
	{"power", "Power-Up", "POWER", "used {power}[ \xC2\xB7 {amount} bits]", "Fewest Bits", true, 0, "power, amount"},
	// tips from other sites (tips/): Streamlabs, StreamElements, Ko-fi, Buy Me a Coffee, Fourthwall, Throne
	{"tip", "Tip", "TIP", "tipped {amount}[ \xC2\xB7 {gift}][ on {via}]", "Smallest Tip ($)", true, 0, "amount, via, gift"},
	// YouTube's (youtube/): Super Chats and Super Stickers, new members, gifted memberships
	{"superchat", "Super Chat (YouTube)", "SUPER", "sent a {what} \xC2\xB7 {amount}", "Smallest Amount ($)", true, 0, "what, amount"},
	{"member", "Member (YouTube)", "MEMBER", "became a member[ \xC2\xB7 {level}]", nullptr, true, 0, "level"},
	{"ytgift", "Gifted Memberships (YouTube)", "GIFT", "gifted {count} membership{s}", "Fewest Gifts", true, 1, "count, level"},
};
const size_t ALERT_KIND_COUNT = std::size(ALERT_KINDS);

namespace {

const char *SETTINGS_FILE = "settings.json";

// one line: control characters (newlines, tabs) out, spaces at the ends trimmed
std::string clean_line(const std::string &v)
{
	std::string out;
	for (unsigned char c : v)
		if (c >= 32 && c != 127)
			out += (char)c;
	return trim(out);
}

// a file the page uploaded into the alerts folder: <kind>-<sound|image>-<n>.<ext>
bool alert_file_name_ok(const std::string &v)
{
	if (v.empty() || v.size() > 80 || v.find("..") != std::string::npos)
		return false;
	for (char c : v)
		if (!(isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.'))
			return false;
	return true;
}

// Chat+'s settings. Every value the page or the dock sends is checked against this list.
enum Kind { BOOL, INT, NUM, TEXT, CHOICE };
struct Key {
	const char *name;
	Kind kind;
	const char *def; // the default, as JSON
	double lo, hi;   // INT and NUM: the range; TEXT: the most characters (hi)
	const char *choices; // CHOICE: "a,b,c"; TEXT: what it is ("channel", "kick", "names", "kinds", "words")
};
const Key KEYS[] = {
	{"twitch", BOOL, "true", 0, 0, nullptr},          // show Twitch chat
	{"twitchChannel", TEXT, "\"\"", 0, 25, "channel"}, // "" = the signed-in channel
	{"kick", BOOL, "true", 0, 0, nullptr},            // show Kick chat
	{"kickChannel", TEXT, "\"\"", 0, 25, "kick"},      // "" = the signed-in channel
	{"youtube", BOOL, "true", 0, 0, nullptr},         // show YouTube chat (the channel Sintools or OBSPETS reads)
	{"timestamps", BOOL, "true", 0, 0, nullptr},
	{"clock24", BOOL, "false", 0, 0, nullptr},         // 21:04 instead of 9:04
	{"alternate", BOOL, "false", 0, 0, nullptr},       // every other line a shade lighter
	{"deleted", CHOICE, "\"strike\"", 0, 0, "strike,hide"}, // deleted messages: struck through, or gone
	{"hoverPause", BOOL, "false", 0, 0, nullptr},      // chat holds still while the mouse is over it
	{"liveStats", BOOL, "false", 0, 0, nullptr},       // viewers and uptime above chat (asks once a minute)
	{"highlights", TEXT, "\"\"", 0, 500, "words"},     // words that highlight a line
	{"history", BOOL, "true", 0, 0, nullptr},          // the last messages from before it opened
	{"thirdPartyEmotes", BOOL, "true", 0, 0, nullptr}, // 7TV, BTTV, FFZ
	{"animatedEmotes", BOOL, "true", 0, 0, nullptr},
	{"textSize", INT, "13", 11, 18, nullptr},
	{"hide", TEXT, "\"\"", 0, 1000, "names"},          // users whose messages don't show, on any platform
	{"hideTwitch", TEXT, "\"\"", 0, 1000, "names"},    // ... on that platform only
	{"hideKick", TEXT, "\"\"", 0, 1000, "names"},
	{"hideYoutube", TEXT, "\"\"", 0, 1000, "names"},
	{"maxLines", INT, "150", 20, 1000, nullptr},
	{"scroll", NUM, "2.5", 0.5, 10, nullptr},
	{"activity", BOOL, "false", 0, 0, nullptr},        // the activity feed
	{"activityKinds", TEXT, "\"follow,cheer,hype,power,unlock,charity,shoutout\"", 0, 200, "kinds"},
	{"kickFollows", BOOL, "true", 0, 0, nullptr},      // Kick follows (through sindruid.com)
	{"sound", CHOICE, "\"quiet\"", 0, 0, "off,quiet,all"},
	{"soundQuiet", CHOICE, "120", 0, 0, "30,60,120,300,600"},
	{"soundFile", CHOICE, "\"tap\"", 0, 0, "tap,low"},
	{"soundVolume", INT, "80", 0, 200, nullptr}, // up to 200%: 4x gain (felt loudness: squared)
	{"soundAutomod", BOOL, "false", 0, 0, nullptr}, // a chat line chimes once OBSPETS' Auto mod left it (automod.hpp)
};
const char *KINDS = "follow,cheer,hype,power,unlock,charity,shoutout";

// The chat overlays' look: the Sintools Chat sources' ("stream") and Screen chat's own ("screen",
// used only while "screenOwn" is on; else Screen chat looks like the stream). Text only ("bare")
// is Screen chat's alone: the source draws chips.
const Key LOOK_STREAM[] = {
	{"look", CHOICE, "\"paper\"", 0, 0, "paper,ink"},
	{"size", INT, "22", 12, 40, nullptr},             // text px
	{"max", INT, "14", 3, 30, nullptr},               // messages on screen
	{"fade", CHOICE, "0", 0, 0, "0,30,60,120,300"},   // s before a message fades out (0 = never)
	{"align", CHOICE, "\"left\"", 0, 0, "left,right"},
	{"commands", BOOL, "false", 0, 0, nullptr},       // messages starting with "!"
};
const Key LOOK_SCREEN[] = {
	{"look", CHOICE, "\"ink\"", 0, 0, "paper,ink,bare"},
	{"size", INT, "18", 12, 40, nullptr},
	{"max", INT, "12", 3, 30, nullptr},
	{"fade", CHOICE, "0", 0, 0, "0,30,60,120,300"},
	{"align", CHOICE, "\"left\"", 0, 0, "left,right"},
	{"commands", BOOL, "false", 0, 0, nullptr},
};

// Sintools Alerts: what every alert does ("alerts" in settings.json)...
const Key ALERT_KEYS[] = {
	{"hold", NUM, "5", 1, 60, nullptr},         // s an alert stays (a long message adds up to 4 s)
	{"gap", NUM, "0.5", 0, 10, nullptr},        // s between two alerts
	{"queue", INT, "50", 1, 200, nullptr},      // alerts waiting, at most (the oldest go)
	{"msgs", BOOL, "true", 0, 0, nullptr},      // the viewer's message under the alert
	{"msgMax", INT, "200", 0, 500, nullptr},    // its most characters (0 = no message)
	{"hideLinks", BOOL, "true", 0, 0, nullptr}, // links in it left out
	{"blocked", TEXT, "\"\"", 0, 1000, "words"}, // a name or message with one: "Someone", no message, no voice
	{"sound", BOOL, "true", 0, 0, nullptr},
	{"volume", INT, "80", 0, 100, nullptr},     // every alert's sound (felt loudness: squared)
	{"petCheck", BOOL, "true", 0, 0, nullptr},  // no sound when an OBSPETS pet answers the alert
	{"ttsVoice", TEXT, "\"\"", 0, 200, "line"}, // a Windows voice's name ("" = the default)
	{"ttsSpeed", NUM, "1", 0.5, 2, nullptr},    // × the voice's normal pace
	{"ttsPitch", NUM, "0", -12, 12, nullptr},   // semitones from the voice's own (its pace kept)
	{"ttsVolume", INT, "60", 0, 100, nullptr},
	{"ttsMax", INT, "150", 10, 500, nullptr},   // characters read out, at most
	{"ttsName", BOOL, "true", 0, 0, nullptr},   // "<name> says" first
	{"ttsNoExclaim", BOOL, "true", 0, 0, nullptr}, // "!" isn't given to the voice: some trip over it (overlay/tts-spam.hpp)
	{"ttsChat", BOOL, "false", 0, 0, nullptr},  // chat messages read out too (not commands or bots)
	{"ttsAutomod", BOOL, "false", 0, 0, nullptr}, // every voice waits for OBSPETS' Auto mod to leave its text (automod.hpp)
	{"ttsIgnore", TEXT, "\"\"", 0, 1000, "words"}, // chatters whose messages aren't read out (names, comma-separated)
	{"ttsSpam", BOOL, "true", 0, 0, nullptr},        // chat read out: Skip Chat Spam, the rules below (overlay/tts-spam.hpp)
	{"ttsSpamEmotes", BOOL, "true", 0, 0, nullptr},  // emotes not read (only emotes: not read)
	{"ttsSpamRepeats", BOOL, "true", 0, 0, nullptr}, // "lol lol lol lol" -> "lol lol lol", "noooooo" -> "nooo"
	{"ttsSpamJunk", BOOL, "true", 0, 0, nullptr},    // no letters ("????", "1111", only emoji): not read
	{"ttsSpamSame", INT, "60", 0, 300, nullptr},     // s: the same message again isn't read (0 = off)
	{"ttsSpamCooldown", INT, "0", 0, 120, nullptr}, // s: one message per chatter (0 = off)
	{"paused", BOOL, "false", 0, 0, nullptr},   // alerts wait in the queue
	{"look", CHOICE, "\"onyx\"", 0, 0, "paper,onyx"}, // every source's look (the page sets them all; new ones start with it)
};
// ...each look's ("paper", "onyx")...
const Key ALERT_LOOK_PAPER[] = {
	{"accent", TEXT, "\"#a8261e\"", 0, 7, "color"}, // the seal
	{"text", TEXT, "\"#151213\"", 0, 7, "color"},
	{"bg", TEXT, "\"#ede5d7\"", 0, 7, "color"},     // the strip
	{"scrim", INT, "100", 0, 100, nullptr},
	{"scale", INT, "100", 50, 200, nullptr},          // %
	{"halign", CHOICE, "\"center\"", 0, 0, "left,center,right"},
	{"valign", CHOICE, "\"top\"", 0, 0, "top,middle,bottom"},
	{"anim", CHOICE, "\"full\"", 0, 0, "full,fade,none"},
	{"speed", INT, "100", 25, 300, nullptr},          // %: 200 = twice as fast
	{"font", TEXT, "\"\"", 0, 80, "line"},          // the name's font ("" = the look's own)
};
const Key ALERT_LOOK_ONYX[] = {
	{"accent", TEXT, "\"#c42a1f\"", 0, 7, "color"}, // the rule
	{"text", TEXT, "\"#ece4de\"", 0, 7, "color"},
	{"bg", TEXT, "\"#050303\"", 0, 7, "color"},     // the scrim
	{"scrim", INT, "100", 0, 100, nullptr},
	{"scale", INT, "100", 50, 200, nullptr},
	{"halign", CHOICE, "\"center\"", 0, 0, "left,center,right"},
	{"valign", CHOICE, "\"middle\"", 0, 0, "top,middle,bottom"},
	{"anim", CHOICE, "\"full\"", 0, 0, "full,fade,none"},
	{"speed", INT, "100", 25, 300, nullptr},
	{"font", TEXT, "\"\"", 0, 80, "line"},
};
// ...and each kind of alert's ("ev": {"follow": {...}, ...}; the defaults differ by kind).
std::vector<std::vector<Key>> &alert_event_keys()
{
	static std::vector<std::vector<Key>> all;
	static std::vector<std::unique_ptr<std::string>> store; // (the defaults' JSON, kept alive)
	if (!all.empty())
		return all;
	auto keep = [](std::string v) {
		store.push_back(std::make_unique<std::string>(std::move(v)));
		return store.back()->c_str();
	};
	for (size_t i = 0; i < ALERT_KIND_COUNT; i++) {
		const AlertKind &k = ALERT_KINDS[i];
		all.push_back({
			{"on", BOOL, k.on ? "true" : "false", 0, 0, nullptr},
			{"min", INT, keep(std::to_string(k.min)), 0, 1000000, nullptr}, // (what min_label says)
			{"text", TEXT, keep(jstr(k.text)), 0, 200, "line"},           // the line under the name
			{"seal", TEXT, keep(jstr(k.seal)), 0, 24, "line"},            // Paper's seal (6 letters)
			{"sound", TEXT, "\"\"", 0, 80, "file"},                       // "" the look's, "none", or uploaded
			{"soundName", TEXT, "\"\"", 0, 80, "line"},                  // the uploaded sound's own file name (shown)
			{"volume", INT, "100", 0, 200, nullptr},                      // % of the alerts' volume
			{"hold", NUM, "0", 0, 60, nullptr},                           // s (0 = the alerts' own)
			{"msg", BOOL, "true", 0, 0, nullptr},                         // the viewer's message
			{"tts", BOOL, "false", 0, 0, nullptr},                        // read the message out
			{"image", TEXT, "\"\"", 0, 80, "file"},                       // a picture or GIF above it
		});
	}
	return all;
}

std::mutex mu;
Data saved; // settings.json: "chat" holds Chat+'s keys above that aren't the default; "overlay"
            // {"stream": {...}, "screen": {...}, "screenOwn": bool} the overlays' look

bool in_list(const char *list, const std::string &v)
{
	for (auto &c : split(list, ','))
		if (c == v)
			return true;
	return false;
}

// a Twitch login (4-25 letters, digits, _) or a Kick slug (also -); "" is fine (= the signed-in one)
std::string clean_channel(std::string v, bool kick)
{
	v = lower(trim(v));
	while (!v.empty() && (v[0] == '#' || v[0] == '@'))
		v.erase(0, 1);
	for (const char *pre : {"https://www.twitch.tv/", "https://twitch.tv/", "twitch.tv/", "https://kick.com/", "kick.com/"})
		if (v.rfind(pre, 0) == 0)
			v = v.substr(strlen(pre));
	v = v.substr(0, v.find_first_of("/?#"));
	for (char c : v)
		if (!(isalnum((unsigned char)c) || c == '_' || (kick && c == '-')))
			return "\x01"; // (not a channel name)
	return v.size() > 25 ? "\x01" : v;
}

// "GG, the Cat ,,gg" -> "gg,the cat": each at most 40 characters, no repeats
std::string clean_words(const std::string &v)
{
	std::string out;
	std::set<std::string> seen;
	for (auto &w : split(lower(v), ',')) {
		size_t n = std::min<size_t>(w.size(), 40);
		while (n < w.size() && n > 0 && ((unsigned char)w[n] & 0xC0) == 0x80)
			n--; // (never half a letter)
		std::string c = w.substr(0, n);
		if (c.empty() || !seen.insert(c).second)
			continue;
		out += (out.empty() ? "" : ",") + c;
	}
	return out;
}

// "a, b,,C" -> "a,b,c" (logins only)
std::string clean_names(const std::string &v)
{
	std::string out;
	std::set<std::string> seen;
	for (auto &n : split(lower(v), ',')) {
		std::string c = clean_channel(n, true);
		if (c.empty() || c == "\x01" || !seen.insert(c).second)
			continue;
		out += (out.empty() ? "" : ",") + c;
	}
	return out;
}

std::string clean_kinds(const std::string &v)
{
	std::string out;
	for (auto &k : split(KINDS, ',')) // (in this order, each once)
		for (auto &w : split(lower(v), ','))
			if (w == k) {
				out += (out.empty() ? "" : ",") + k;
				break;
			}
	return out;
}

// A value from the page or the dock, checked: -> its JSON, or "" if it doesn't fit.
std::string checked(const Key &k, obs_data_item_t *it)
{
	enum obs_data_type t = obs_data_item_gettype(it);
	switch (k.kind) {
	case BOOL:
		return t == OBS_DATA_BOOLEAN ? (obs_data_item_get_bool(it) ? "true" : "false") : "";
	case INT:
	case NUM: {
		if (t != OBS_DATA_NUMBER)
			return "";
		double v = obs_data_item_numtype(it) == OBS_DATA_NUM_INT ? (double)obs_data_item_get_int(it)
									: obs_data_item_get_double(it);
		if (!std::isfinite(v))
			return "";
		v = std::min(k.hi, std::max(k.lo, v));
		if (k.kind == INT)
			return std::to_string((long long)std::llround(v));
		char b[32];
		snprintf(b, sizeof b, "%.2f", v);
		return b;
	}
	case CHOICE: {
		std::string v;
		if (t == OBS_DATA_STRING)
			v = obs_data_item_get_string(it);
		else if (t == OBS_DATA_NUMBER)
			v = std::to_string((long long)std::llround(obs_data_item_numtype(it) == OBS_DATA_NUM_INT
									   ? (double)obs_data_item_get_int(it)
									   : obs_data_item_get_double(it)));
		if (!in_list(k.choices, v))
			return "";
		bool numeric = !v.empty() && v.find_first_not_of("0123456789") == std::string::npos;
		return numeric ? v : jstr(v);
	}
	case TEXT: {
		if (t != OBS_DATA_STRING)
			return "";
		std::string v = obs_data_item_get_string(it), what = k.choices ? k.choices : "";
		if (what == "channel" || what == "kick") {
			v = clean_channel(v, what == "kick");
			if (v == "\x01")
				return "";
		} else if (what == "names") {
			v = clean_names(v);
		} else if (what == "kinds") {
			v = clean_kinds(v);
		} else if (what == "words") {
			v = clean_words(v);
		} else if (what == "color") { // #rrggbb
			v = lower(trim(v));
			if (v.size() == 6 && v[0] != '#')
				v = "#" + v;
			if (v.size() != 7 || v[0] != '#' || v.find_first_not_of("0123456789abcdef", 1) != std::string::npos)
				return "";
		} else if (what == "line") { // one line of text: no control characters
			v = clean_line(v);
		} else if (what == "file") { // "" (the built-in one), "none", or a file in the alerts folder
			if (!v.empty() && v != "none" && !alert_file_name_ok(v))
				return "";
		}
		return v.size() > (size_t)k.hi ? "" : jstr(v);
	}
	}
	return "";
}

// `obj`'s values for `keys`, as a JSON object: every key, the default where unset or unfit
std::string keys_json(obs_data_t *obj, const Key *keys, size_t n)
{
	std::string out = "{";
	for (size_t i = 0; i < n; i++) {
		const Key &k = keys[i];
		std::string v;
		if (obj) {
			obs_data_item_t *it = obs_data_item_byname(obj, k.name);
			if (it) {
				v = checked(k, it);
				obs_data_item_release(&it);
			}
		}
		out += std::string(i ? "," : "") + jstr(k.name) + ":" + (v.empty() ? k.def : v);
	}
	return out + "}";
}

// Sets into `obj` the values of `patch` that are `keys` and fit them. -> what was taken, as JSON
std::string keys_patch(obs_data_t *obj, const Key *keys, size_t n, obs_data_t *patch)
{
	std::string took = "{";
	bool any = false;
	for (obs_data_item_t *it = patch ? obs_data_first(patch) : nullptr; it; obs_data_item_next(&it)) {
		const char *name = obs_data_item_get_name(it);
		const Key *k = nullptr;
		for (size_t i = 0; i < n && !k; i++)
			if (strcmp(keys[i].name, name) == 0)
				k = &keys[i];
		std::string v = k ? checked(*k, it) : "";
		if (v.empty())
			continue;
		// stored through JSON, so each keeps its type
		Data one = data_json("{\"v\":" + v + "}");
		obs_data_item_t *src = one ? obs_data_item_byname(one.get(), "v") : nullptr;
		if (!src)
			continue;
		if (obs_data_item_gettype(src) == OBS_DATA_BOOLEAN)
			obs_data_set_bool(obj, k->name, obs_data_item_get_bool(src));
		else if (obs_data_item_gettype(src) == OBS_DATA_STRING)
			obs_data_set_string(obj, k->name, obs_data_item_get_string(src));
		else if (obs_data_item_numtype(src) == OBS_DATA_NUM_INT)
			obs_data_set_int(obj, k->name, obs_data_item_get_int(src));
		else
			obs_data_set_double(obj, k->name, obs_data_item_get_double(src));
		obs_data_item_release(&src);
		took += std::string(any ? "," : "") + jstr(k->name) + ":" + v;
		any = true;
	}
	return took + "}";
}

void save_locked()
{
	os_mkdirs(config_path("").c_str());
	if (!obs_data_save_json_safe(saved.get(), config_path(SETTINGS_FILE).c_str(), "tmp", "bak"))
		warn("couldn't save %s", SETTINGS_FILE);
}

// Stream Info and Multistream were plugins of their own, with their own config folders: their
// settings move in the first time (the sign-in doesn't: Chat+ needs more permissions, so it's a
// new sign-in). Each file is copied once, only if this plugin has none yet.
void move_in_old_settings()
{
	std::string mine = config_path("");
	while (!mine.empty() && (mine.back() == '/' || mine.back() == '\\'))
		mine.pop_back();
	size_t cut = mine.find_last_of("/\\");
	if (cut == std::string::npos)
		return;
	std::string parent = mine.substr(0, cut);
	struct Move {
		const char *from, *to;
	} moves[] = {
		{"streaminfo/settings.json", "streaminfo.json"},
		{"multistream/targets.json", "targets.json"},
	};
	for (auto &m : moves) {
		std::string from = parent + "/" + m.from, to = config_path(m.to);
		if (!file_exists(from) || file_exists(to))
			continue;
		os_mkdirs(mine.c_str());
		if (os_copyfile(from.c_str(), to.c_str()) == 0)
			info("moved in %s from the older plugin", m.to);
	}
}

HttpResp json_resp(const std::string &body, int status = 200)
{
	HttpResp r;
	r.status = status;
	r.body = body;
	return r;
}

std::string accounts_json()
{
	si::Service &s = si::Service::get();
	int pending = -1;
	QString code;
	s.signing_in(&pending, &code);
	std::string out = "{";
	for (int pf = 0; pf < si::PF_COUNT; pf++) {
		// shared: OBSPETS' sign-in, lent. theirs: OBSPETS is signed in but made it for itself only
		out += std::string(pf ? "," : "") + jstr(si::pf_id(pf)) + ":{\"signed_in\":" +
		       (s.signed_in(pf) ? "true" : "false") + ",\"login\":" + jstr(s.login(pf).toStdString()) +
		       ",\"shared\":" + (s.borrowed(pf) ? "true" : "false") + ",\"theirs\":" + jstr(s.their_login(pf).toStdString()) +
		       ",\"waiting\":" + (pending == pf ? "true" : "false") + "}";
	}
	// both: a sign-in here is for OBSPETS too
	out += ",\"both\":" + std::string(s.shares_with_other() ? "true" : "false") + ",\"code\":" + jstr(code.toStdString()) + "}";
	return out;
}

// YouTube's chat: whose it is, which plugin reads it (Sintools, or OBSPETS when it's signed in to
// the same channel) and how it's going
std::string youtube_json()
{
	si::Service &s = si::Service::get();
	ov::Account a = ov::account();
	std::string mine = yt::state();
	bool signed_in = s.signed_in(si::YOUTUBE);
	std::string reader = !mine.empty()                               ? "sintools"
			     : !a.yt_login.empty() && !a.yt_state.empty() ? "obspet"
			     : signed_in                                  ? "sintools"
									  : "";
	return "{\"login\":" + jstr(a.yt_login) + ",\"reader\":" + jstr(reader) + ",\"state\":" + jstr(a.yt_state) +
	       ",\"signedIn\":" + (signed_in ? "true" : "false") + "}";
}

} // namespace

// ------------------------------------------------------------------ the settings

void settings_load()
{
	move_in_old_settings();
	std::lock_guard<std::mutex> g(mu);
	saved.reset(obs_data_create_from_json_file_safe(config_path(SETTINGS_FILE).c_str(), "bak"));
	if (!saved)
		saved = data_new();
	// TTS Speed was Windows' rate (-10..10), which the AI voices took as 1.07^rate: now it's × normal
	Data a(obs_data_get_obj(saved.get(), "alerts"));
	if (a && obs_data_has_user_value(a.get(), "ttsRate") && !obs_data_has_user_value(a.get(), "ttsSpeed")) {
		double r = std::clamp((double)obs_data_get_int(a.get(), "ttsRate"), -10.0, 10.0);
		obs_data_set_double(a.get(), "ttsSpeed", std::clamp(std::round(std::pow(1.07, r) * 20) / 20, 0.5, 2.0));
		obs_data_erase(a.get(), "ttsRate");
	}
}

std::string chat_settings_json()
{
	std::lock_guard<std::mutex> g(mu);
	Data chat(saved ? obs_data_get_obj(saved.get(), "chat") : nullptr);
	return keys_json(chat.get(), KEYS, std::size(KEYS));
}

std::string chat_settings_patch(const std::string &patch)
{
	Data p = data_json(patch);
	std::string took;
	{
		std::lock_guard<std::mutex> g(mu);
		if (!saved)
			saved = data_new();
		Data chat(obs_data_get_obj(saved.get(), "chat"));
		if (!chat)
			chat = data_new();
		took = keys_patch(chat.get(), KEYS, std::size(KEYS), p.get());
		if (took != "{}") {
			obs_data_set_obj(saved.get(), "chat", chat.get());
			save_locked();
		}
	}
	if (took != "{}")
		chat_notify_settings();
	return took;
}

void chat_settings_reset()
{
	{
		std::lock_guard<std::mutex> g(mu);
		if (!saved)
			saved = data_new();
		Data empty = data_new();
		obs_data_set_obj(saved.get(), "chat", empty.get());
		save_locked();
	}
	chat_notify_settings();
}

// ------------------------------------------------------------------ the chat overlays' look

namespace {

// (under mu) settings.json's "overlay" object, and its "stream" or "screen"
Data overlay_locked()
{
	return Data(saved ? obs_data_get_obj(saved.get(), "overlay") : nullptr);
}

Data look_locked(const char *which)
{
	Data ov = overlay_locked();
	return Data(ov ? obs_data_get_obj(ov.get(), which) : nullptr);
}

bool screen_own_locked()
{
	Data ov = overlay_locked();
	return ov && obs_data_get_bool(ov.get(), "screenOwn");
}

// The shared chat look (obs-shared/sintools-chat/look.hpp) in the older page's keys, for Screen chat
// when it looks like the stream: look (paper | ink | bare), size, max, fade, align, commands.
std::string stream_compat_json()
{
	ov::ChatLook L = ov::shared_look();
	std::string look = L.theme == "custom" ? (L.bg == "none" ? "bare" : "ink") : L.theme;
	return "{\"look\":" + jstr(look) + ",\"size\":" + std::to_string(std::clamp(L.size, 12, 40)) +
	       ",\"max\":" + std::to_string(std::clamp(L.max, 3, 30)) + ",\"fade\":" + std::to_string(L.fade) +
	       ",\"align\":" + jstr(L.align) + ",\"commands\":" + (L.hide_commands ? "false" : "true") + "}";
}

// The older page's stream keys -> the shared look's (a patch for it)
std::string stream_to_look(obs_data_t *in)
{
	Data out = data_new();
	if (obs_data_has_user_value(in, "look")) {
		std::string l = str(in, "look");
		obs_data_set_string(out.get(), "theme", l == "ink" ? "ink" : "paper");
	}
	for (const char *k : {"size", "max", "fade"})
		if (obs_data_has_user_value(in, k))
			obs_data_set_int(out.get(), k, obs_data_get_int(in, k));
	if (obs_data_has_user_value(in, "align"))
		obs_data_set_string(out.get(), "align", str(in, "align") == "right" ? "right" : "left");
	if (obs_data_has_user_value(in, "commands"))
		obs_data_set_bool(out.get(), "hide_commands", !obs_data_get_bool(in, "commands"));
	return obs_data_get_json(out.get());
}

} // namespace

// for the page: the shared look, who shares it, and every chat in OBS (those with a look of their own
// carry it): {look, shared: "OBSPETS" | "", sources: [...]}
std::string chat_look_state()
{
	return "{\"look\":" + ov::shared_look_json() + ",\"shared\":" +
	       jstr(ov::other_loaded() ? ov::other_title() : std::string()) + ",\"sources\":" + ov::chat_sources_json() +
	       "}";
}

void chat_look_seed()
{
	std::string patch;
	{
		std::lock_guard<std::mutex> g(mu);
		Data st = look_locked("stream");
		if (st)
			patch = stream_to_look(st.get());
	}
	ov::seed_shared_look(patch.empty() ? "{}" : patch);
}

std::string overlay_json()
{
	std::lock_guard<std::mutex> g(mu);
	Data sc = look_locked("screen");
	return "{\"stream\":" + stream_compat_json() +
	       ",\"screen\":" + keys_json(sc.get(), LOOK_SCREEN, std::size(LOOK_SCREEN)) +
	       ",\"screenOwn\":" + (screen_own_locked() ? "true" : "false") + "}";
}

std::string overlay_look_json(bool screen)
{
	std::lock_guard<std::mutex> g(mu);
	if (screen && screen_own_locked()) {
		Data sc = look_locked("screen");
		return keys_json(sc.get(), LOOK_SCREEN, std::size(LOOK_SCREEN));
	}
	return stream_compat_json();
}

OverlayLook overlay_look(bool screen)
{
	OverlayLook L;
	Data d = data_json(overlay_look_json(screen));
	if (!d)
		return L;
	L.look = str(d.get(), "look");
	L.size = (int)obs_data_get_int(d.get(), "size");
	L.max = (int)obs_data_get_int(d.get(), "max");
	L.fade = (int)obs_data_get_int(d.get(), "fade");
	L.right = str(d.get(), "align") == "right";
	L.commands = obs_data_get_bool(d.get(), "commands");
	return L;
}

bool overlay_patch(const std::string &patch)
{
	Data p = data_json(patch);
	if (!p)
		return false;
	bool changed = false;
	// "stream": the shared chat look now (every Sintools Chat, OBSPETS' too)
	if (Data in{obs_data_get_obj(p.get(), "stream")}) {
		std::string look = stream_to_look(in.get());
		if (look.size() > 2)
			changed = ov::patch_shared_look(look);
	}
	std::lock_guard<std::mutex> g(mu);
	if (!saved)
		saved = data_new();
	Data ov = overlay_locked();
	if (!ov)
		ov = data_new();
	bool mine = false;
	if (Data in{obs_data_get_obj(p.get(), "screen")}) {
		Data cur(obs_data_get_obj(ov.get(), "screen"));
		if (!cur)
			cur = data_new();
		if (keys_patch(cur.get(), LOOK_SCREEN, std::size(LOOK_SCREEN), in.get()) != "{}") {
			obs_data_set_obj(ov.get(), "screen", cur.get());
			mine = true;
		}
	}
	obs_data_item_t *own = obs_data_item_byname(p.get(), "screenOwn");
	if (own) {
		if (obs_data_item_gettype(own) == OBS_DATA_BOOLEAN) {
			obs_data_set_bool(ov.get(), "screenOwn", obs_data_item_get_bool(own));
			mine = true;
		}
		obs_data_item_release(&own);
	}
	if (mine) {
		obs_data_set_obj(saved.get(), "overlay", ov.get());
		save_locked();
	}
	return changed || mine;
}

bool play_chime(const std::string &file, double volume)
{
	const char *name = file == "low" ? "sounds/chat-sound-low.wav" : file == "tap" ? "sounds/chat-sound.wav" : nullptr;
	std::string path = name ? module_data_path(name) : "";
	if (!file_exists(path) || !std::isfinite(volume))
		return false;
	double v = std::min(200.0, std::max(0.0, volume)) / 100.0; // 0..200%
	ears::play(path, (float)(v * v));
	return true;
}

// ------------------------------------------------------------------ Sintools Alerts

namespace {

// Every Sintools Alerts source reads its settings again (and with them alerts_json()).
void restyle_alert_sources()
{
	obs_enum_sources(
		[](void *, obs_source_t *s) {
			const char *id = obs_source_get_unversioned_id(s);
			if (ov::is_alert_id(id))
				obs_source_update(s, nullptr);
			return true;
		},
		nullptr);
}

const AlertKind *alert_kind(const std::string &id)
{
	for (auto &k : ALERT_KINDS)
		if (id == k.id)
			return &k;
	return nullptr;
}

// (under mu) settings.json's "alerts", made if missing
Data alerts_locked()
{
	if (!saved)
		saved = data_new();
	Data a(obs_data_get_obj(saved.get(), "alerts"));
	if (!a)
		a = data_new();
	return a;
}

std::string alerts_json_locked()
{
	Data a(saved ? obs_data_get_obj(saved.get(), "alerts") : nullptr);
	std::string out = keys_json(a.get(), ALERT_KEYS, std::size(ALERT_KEYS));
	out.pop_back();
	for (const char *look : {"paper", "onyx"}) {
		Data l(a ? obs_data_get_obj(a.get(), look) : nullptr);
		bool onyx = look[0] == 'o';
		out += std::string(",\"") + look + "\":" +
		       (onyx ? keys_json(l.get(), ALERT_LOOK_ONYX, std::size(ALERT_LOOK_ONYX))
			     : keys_json(l.get(), ALERT_LOOK_PAPER, std::size(ALERT_LOOK_PAPER)));
	}
	Data ev(a ? obs_data_get_obj(a.get(), "ev") : nullptr);
	auto &keys = alert_event_keys();
	out += ",\"ev\":{";
	for (size_t i = 0; i < ALERT_KIND_COUNT; i++) {
		Data one(ev ? obs_data_get_obj(ev.get(), ALERT_KINDS[i].id) : nullptr);
		out += std::string(i ? "," : "") + jstr(ALERT_KINDS[i].id) + ":" + keys_json(one.get(), keys[i].data(), keys[i].size());
	}
	return out + "}}";
}

// the file a kind's sound or image now has ("" = none uploaded)
std::string alert_file_locked(const std::string &kind, const char *slot)
{
	Data a(saved ? obs_data_get_obj(saved.get(), "alerts") : nullptr);
	Data ev(a ? obs_data_get_obj(a.get(), "ev") : nullptr);
	Data one(ev ? obs_data_get_obj(ev.get(), kind.c_str()) : nullptr);
	std::string v = one ? str(one.get(), slot) : "";
	return alert_file_name_ok(v) && v != "none" ? v : "";
}

} // namespace

std::string alerts_json()
{
	std::lock_guard<std::mutex> g(mu);
	return alerts_json_locked();
}

std::string alert_kinds_json()
{
	std::string out = "[";
	for (size_t i = 0; i < ALERT_KIND_COUNT; i++) {
		const AlertKind &k = ALERT_KINDS[i];
		out += std::string(i ? "," : "") + "{\"id\":" + jstr(k.id) + ",\"label\":" + jstr(k.label) +
		       ",\"min\":" + (k.min_label ? jstr(k.min_label) : "null") + ",\"vars\":" + jstr(k.vars) + "}";
	}
	return out + "]";
}

// The sounds that come with Sintools, offered for any alert ("builtin-<id>" in its "sound"). Their
// files are in the plugin's data/sounds/alerts/ and are never deleted. Sources: audio/SOURCES.md.
const struct BuiltinSound {
	const char *id, *label;
} BUILTIN_SOUNDS[] = {
	{"builtin-chime", "Chime"},
	{"builtin-musicbox", "Music box"},
	{"builtin-musicbox-low", "Music box (low)"},
	{"builtin-kalimba", "Kalimba"},
	{"builtin-ringtone", "Xylophone"},
	{"builtin-flute", "Flute"},
	{"builtin-levelup", "Level up"},
};

bool is_builtin_sound(const std::string &name)
{
	for (const auto &b : BUILTIN_SOUNDS)
		if (name == b.id)
			return true;
	return false;
}

std::string alert_sounds_json()
{
	std::string out = "[";
	for (const auto &b : BUILTIN_SOUNDS)
		out += std::string(out.size() > 1 ? "," : "") + "{\"id\":" + jstr(b.id) + ",\"label\":" + jstr(b.label) + "}";
	return out + "]";
}

std::string alert_file_path(const std::string &name)
{
	if (is_builtin_sound(name))
		return module_data_path(("sounds/alerts/" + name.substr(8) + ".wav").c_str());
	return alert_file_name_ok(name) && name != "none" ? config_path(("alerts/" + name).c_str()) : "";
}

namespace {
// an uploaded file's path, to delete it ("" for a built-in sound, "" or "none")
std::string uploaded_file_path(const std::string &name)
{
	return is_builtin_sound(name) ? "" : alert_file_path(name);
}
} // namespace

bool alerts_patch(const std::string &patch)
{
	Data p = data_json(patch);
	if (!p)
		return false;
	bool changed = false;
	{
		std::lock_guard<std::mutex> g(mu);
		Data a = alerts_locked();
		changed = keys_patch(a.get(), ALERT_KEYS, std::size(ALERT_KEYS), p.get()) != "{}";
		for (const char *look : {"paper", "onyx"}) {
			Data in(obs_data_get_obj(p.get(), look));
			if (!in)
				continue;
			Data cur(obs_data_get_obj(a.get(), look));
			if (!cur)
				cur = data_new();
			bool onyx = look[0] == 'o';
			if (keys_patch(cur.get(), onyx ? ALERT_LOOK_ONYX : ALERT_LOOK_PAPER,
				       onyx ? std::size(ALERT_LOOK_ONYX) : std::size(ALERT_LOOK_PAPER), in.get()) == "{}")
				continue;
			obs_data_set_obj(a.get(), look, cur.get());
			changed = true;
		}
		Data evin(obs_data_get_obj(p.get(), "ev"));
		std::vector<std::string> dropped;
		if (evin) {
			Data ev(obs_data_get_obj(a.get(), "ev"));
			if (!ev)
				ev = data_new();
			auto &keys = alert_event_keys();
			for (size_t i = 0; i < ALERT_KIND_COUNT; i++) {
				Data in(obs_data_get_obj(evin.get(), ALERT_KINDS[i].id));
				if (!in)
					continue;
				Data cur(obs_data_get_obj(ev.get(), ALERT_KINDS[i].id));
				if (!cur)
					cur = data_new();
				std::string old_sound = str(cur.get(), "sound"), old_image = str(cur.get(), "image");
				if (keys_patch(cur.get(), keys[i].data(), keys[i].size(), in.get()) == "{}")
					continue;
				for (auto [slot, old] : {std::pair<const char *, std::string>{"sound", old_sound}, {"image", old_image}})
					if (str(cur.get(), slot) != old && !uploaded_file_path(old).empty())
						dropped.push_back(old);
				obs_data_set_obj(ev.get(), ALERT_KINDS[i].id, cur.get());
				changed = true;
			}
			obs_data_set_obj(a.get(), "ev", ev.get());
			// a file no alert uses any more goes (one sound can be several alerts')
			for (const std::string &f : dropped) {
				bool used = false;
				for (size_t i = 0; i < ALERT_KIND_COUNT && !used; i++) {
					Data one(obs_data_get_obj(ev.get(), ALERT_KINDS[i].id));
					used = one && (str(one.get(), "sound") == f || str(one.get(), "image") == f);
				}
				if (!used)
					os_unlink(uploaded_file_path(f).c_str());
			}
		}
		if (changed) {
			obs_data_set_obj(saved.get(), "alerts", a.get());
			save_locked();
		}
	}
	if (changed)
		restyle_alert_sources();
	return changed;
}

bool alerts_reset(const std::string &part)
{
	{
		std::lock_guard<std::mutex> g(mu);
		Data a = alerts_locked();
		if (part == "all") {
			Data ev(obs_data_get_obj(a.get(), "ev"));
			for (size_t i = 0; ev && i < ALERT_KIND_COUNT; i++)
				for (const char *slot : {"sound", "image"}) {
					std::string f = alert_file_locked(ALERT_KINDS[i].id, slot);
					if (!f.empty())
						os_unlink(uploaded_file_path(f).c_str()); // (a shared one: the second try finds it gone)
				}
			a = data_new();
			obs_data_set_bool(a.get(), "imported", true);
		} else if (part == "paper" || part == "onyx") {
			Data empty = data_new();
			obs_data_set_obj(a.get(), part.c_str(), empty.get());
		} else {
			return false;
		}
		obs_data_set_obj(saved.get(), "alerts", a.get());
		save_locked();
	}
	restyle_alert_sources();
	return true;
}

std::string alerts_save_file(const std::string &kind, const std::string &slot, const std::string &ext,
			     const std::string &bytes, const std::string &label)
{
	if (!alert_kind(kind) || (slot != "sound" && slot != "image"))
		return "";
	static std::atomic<unsigned> n{0};
	char stamp[32];
	snprintf(stamp, sizeof stamp, "%llx%x", (unsigned long long)(now_s() * 1000), n++ & 0xfff);
	std::string name = kind + "-" + slot + "-" + stamp + "." + ext;
	std::string path = alert_file_path(name);
	os_mkdirs(config_path("alerts").c_str());
	{
		FILE *f = os_fopen(path.c_str(), "wb");
		if (!f)
			return "";
		bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
		ok = fclose(f) == 0 && ok;
		if (!ok) {
			os_unlink(path.c_str());
			return "";
		}
	}
	// (through the patch: the old file goes, and the sources hear of it)
	std::string shown = clean_line(label);
	if (shown.size() > 80) { // (at a letter's start, so the UTF-8 stays whole)
		size_t n = 80;
		while (n > 0 && ((unsigned char)shown[n] & 0xC0) == 0x80)
			n--;
		shown.resize(n);
	}
	alerts_patch("{\"ev\":{" + jstr(kind) + ":{" + jstr(slot) + ":" + jstr(name) +
		     (slot == "sound" ? ",\"soundName\":" + jstr(shown) : std::string()) + "}}}");
	return name;
}

namespace {

const int64_t MOST_FROM_LINK = 24ll << 20; // (as the page's own uploads)

// GET `url` (https only, following up to 5 redirects that stay on https) into memory, at most
// MOST_FROM_LINK. "" and `err` set when it can't.
std::string download_small(const std::string &url, std::string &err)
{
	QUrl u(QString::fromStdString(url));
	if (!u.isValid() || u.scheme() != "https" || u.host().isEmpty()) {
		err = "Paste a link that starts with https://";
		return "";
	}
	struct Sink {
		std::string body;
		bool too_big = false;
	} sink;
	CURL *c = curl_easy_init();
	if (!c) {
		err = "Couldn't reach that site.";
		return "";
	}
	std::string full = u.toString(QUrl::FullyEncoded).toStdString();
	curl_easy_setopt(c, CURLOPT_URL, full.c_str());
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(c, CURLOPT_USERAGENT, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Sintools");
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)MOST_FROM_LINK);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char *p, size_t sz, size_t n, void *ud) -> size_t {
		auto *s = static_cast<Sink *>(ud);
		if ((int64_t)(s->body.size() + sz * n) > MOST_FROM_LINK) {
			s->too_big = true;
			return 0;
		}
		s->body.append(p, sz * n);
		return sz * n;
	});
	CURLcode rc = curl_easy_perform(c);
	long status = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
	curl_easy_cleanup(c);
	if (sink.too_big || rc == CURLE_FILESIZE_EXCEEDED)
		err = "That file is over 24 MB.";
	else if (rc == CURLE_TOO_MANY_REDIRECTS || rc == CURLE_UNSUPPORTED_PROTOCOL)
		err = "That link redirects too often, or away from https. Open it and copy where it ends up.";
	else if (rc != CURLE_OK)
		err = "Couldn't reach that site.";
	else if (status < 200 || status >= 300)
		err = "That link gave error " + std::to_string(status) + ".";
	else if (sink.body.empty())
		err = "That link gave an empty file.";
	else
		return std::move(sink.body);
	return "";
}

bool looks_html(const std::string &b)
{
	size_t i = b.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
	return i != std::string::npos && b[i] == '<' &&
	       QByteArray::fromStdString(b.substr(0, 4096)).toLower().contains("<html");
}

// A page's own picture, video or sound (its og: and twitter: tags): what sharing the link would show
std::string page_media(const std::string &html, const std::string &slot)
{
	QString h = QString::fromUtf8(html.data(), (int)std::min<size_t>(html.size(), 512 * 1024));
	std::map<QString, QString> meta;
	static const QRegularExpression TAG("<meta\\s[^>]*>", QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression KEY("(?:property|name)\\s*=\\s*[\"']([^\"']+)[\"']", QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression VAL("content\\s*=\\s*[\"']([^\"']*)[\"']", QRegularExpression::CaseInsensitiveOption);
	for (auto it = TAG.globalMatch(h); it.hasNext();) {
		QString t = it.next().captured(0);
		auto k = KEY.match(t), v = VAL.match(t);
		if (k.hasMatch() && v.hasMatch() && !meta.count(k.captured(1).toLower()))
			meta[k.captured(1).toLower()] = v.captured(1).replace("&amp;", "&").trimmed();
	}
	auto get = [&](std::initializer_list<const char *> keys) {
		for (const char *k : keys) {
			auto it = meta.find(k);
			if (it != meta.end() && it->second.startsWith("https://"))
				return it->second.toStdString();
		}
		return std::string();
	};
	if (slot == "sound")
		return get({"og:audio:secure_url", "og:audio", "og:audio:url", "og:video:secure_url", "og:video", "og:video:url"});
	// a picture: an animated GIF or WebP first (GIPHY's), else the page's video (Imgur's), else its picture
	std::string img = get({"og:image:secure_url", "og:image", "og:image:url", "twitter:image"});
	QString path = QUrl(QString::fromStdString(img)).path().toLower();
	if (!img.empty() && (path.endsWith(".gif") || path.endsWith(".webp")))
		return img;
	std::string vid = get({"og:video:secure_url", "og:video", "og:video:url", "twitter:player:stream"});
	return !vid.empty() ? vid : img;
}

} // namespace

std::string alerts_from_link(const std::string &kind, const std::string &slot, const std::string &url)
{
	if (!alert_kind(kind) || (slot != "sound" && slot != "image"))
		return "That alert isn't there.";
	std::string err, bytes = download_small(url, err);
	if (bytes.empty())
		return err;
	if (looks_html(bytes)) {
		std::string media = page_media(bytes, slot);
		if (media.empty())
			return slot == "image" ? "No picture or video found there. Link to the file itself."
					       : "No sound found there. Link to the file itself.";
		bytes = download_small(media, err);
		if (bytes.empty())
			return err;
	}
	std::string ext = ov::alert_file_ext(slot == "image", bytes);
	if (ext.empty())
		return slot == "image" ? "That isn't a picture or video Sintools can read (PNG, JPEG, GIF, WebP, WebM or MP4)."
				       : "That isn't a sound this PC can play (WAV, MP3, M4A, FLAC or Ogg).";
	std::string label = QUrl(QString::fromStdString(url)).fileName().toStdString();
	if (alerts_save_file(kind, slot, ext, bytes, label).empty())
		return "Couldn't save that file.";
	info("alerts: took the %s %s from a link", kind.c_str(), slot.c_str());
	return "";
}

void alerts_import_legacy(double hold, long long minbits, bool sound_on, bool follows)
{
	std::string patch;
	{
		std::lock_guard<std::mutex> g(mu);
		Data a = alerts_locked();
		if (obs_data_get_bool(a.get(), "imported"))
			return;
		obs_data_set_bool(a.get(), "imported", true);
		obs_data_set_obj(saved.get(), "alerts", a.get());
		save_locked();
		char b[64];
		snprintf(b, sizeof b, "%.2f", hold);
		patch = std::string("{\"hold\":") + b + ",\"sound\":" + (sound_on ? "true" : "false") +
			",\"ev\":{\"bits\":{\"min\":" + std::to_string(minbits) + "},\"kicks\":{\"min\":" + std::to_string(minbits) +
			"},\"follow\":{\"on\":" + (follows ? "true" : "false") + "}}}";
	}
	info("alerts: took this source's hold, smallest cheer and sound switch onto the settings page");
	alerts_patch(patch);
}

bool alerts_imported()
{
	std::lock_guard<std::mutex> g(mu);
	Data a(saved ? obs_data_get_obj(saved.get(), "alerts") : nullptr);
	return a && obs_data_get_bool(a.get(), "imported");
}

// ------------------------------------------------------------------ Screen chat

namespace {

// Kick's ids for a channel, from kick.com, once per channel. The page asks kick.com itself too; these
// are for when the app it's shown in can't (kick.js's opts.info). -> JSON, or "null". A miss is
// asked again two minutes later at the earliest.
std::mutex kick_mu;
std::map<std::string, std::string> kick_ids;
std::map<std::string, double> kick_missed;

std::string kick_info(const std::string &slug)
{
	{
		std::lock_guard<std::mutex> g(kick_mu);
		auto it = kick_ids.find(slug);
		if (it != kick_ids.end())
			return it->second;
		auto m = kick_missed.find(slug);
		if (m != kick_missed.end() && now_s() - m->second < 120)
			return "null";
	}
	// (4 s at most: this runs on a page server connection, which OBS waits 6 s for when it closes)
	HttpResult res = http("GET", "https://kick.com/api/v2/channels/" + slug, {"Accept: application/json"}, "", 4);
	Data c = res.ok() ? data_json(res.body) : Data();
	Data room(c ? obs_data_get_obj(c.get(), "chatroom") : nullptr);
	long long chatroom = room ? obs_data_get_int(room.get(), "id") : 0;
	std::lock_guard<std::mutex> g(kick_mu);
	if (!chatroom) {
		kick_missed[slug] = now_s();
		return "null";
	}
	std::string out = "{\"slug\":" + jstr(slug) + ",\"channelId\":" + std::to_string(obs_data_get_int(c.get(), "id")) +
			  ",\"userId\":" + std::to_string(obs_data_get_int(c.get(), "user_id")) +
			  ",\"chatroomId\":" + std::to_string(chatroom) + "}";
	kick_ids[slug] = out;
	return out;
}

std::string screen_chat_json()
{
	return "{\"on\":" + std::string(server::screen_chat_on() ? "true" : "false") +
	       ",\"url\":" + jstr(server::screen_chat_url()) +
	       ",\"mod\":" + std::string(server::screen_mod_on() ? "true" : "false") +
	       ",\"modUrl\":" + jstr(server::screen_mod_url()) + "}";
}

} // namespace

// The chats Chat+ shows (its setting's channel, else the signed-in one), what it hides, and Screen
// chat's look. Only public things: this goes to a page with no key.
std::string screenchat_config()
{
	Data s = data_json(chat_settings_json());
	si::Service &sv = si::Service::get();
	auto channel = [&](const char *on, const char *name, int pf) -> std::string {
		if (!s || !obs_data_get_bool(s.get(), on))
			return "";
		std::string c = str(s.get(), name);
		if (c.empty() && sv.signed_in(pf))
			c = sv.login(pf).toStdString();
		c = clean_channel(c, pf == si::KICK);
		return c == "\x01" ? "" : c;
	};
	std::string tw = channel("twitch", "twitchChannel", si::TWITCH), k = channel("kick", "kickChannel", si::KICK);
	bool emotes = s && obs_data_get_bool(s.get(), "thirdPartyEmotes");
	return "{\"twitch\":" + jstr(tw) + ",\"kick\":" + jstr(k) + ",\"kickInfo\":" + (k.empty() ? "null" : kick_info(k)) +
	       ",\"emotes\":" + (emotes ? "true" : "false") + ",\"hide\":" + jstr(s ? str(s.get(), "hide") : "") +
	       ",\"hideTwitch\":" + jstr(s ? str(s.get(), "hideTwitch") : "") +
	       ",\"hideKick\":" + jstr(s ? str(s.get(), "hideKick") : "") +
	       ",\"hideYoutube\":" + jstr(s ? str(s.get(), "hideYoutube") : "") +
	       ",\"look\":" + overlay_look_json(true) + "}";
}

void open_settings(const char *section)
{
	if (!server::start())
		return;
	std::string url = server::base_url() + "/settings/?k=" + server::key();
	if (section && *section)
		url += std::string("#") + section;
	open_url(url);
}

// ------------------------------------------------------------------ the page's API

HttpResp settings_api(const HttpReq &r)
{
	const std::string &p = r.path;
	if (p == "/settings/api/tts" || p.rfind("/settings/api/tts/", 0) == 0) // AI voices (tts/)
		return tts::api(r);
	if (p == "/settings/api/state" && r.method == "GET") {
		return json_resp("{\"version\":" + jstr(PLUGIN_VERSION) + ",\"chat\":" + chat_settings_json() +
				 ",\"accounts\":" + accounts_json() + ",\"youtube\":" + youtube_json() +
				 ",\"browser\":" + (chat_has_browser() ? "true" : "false") +
				 ",\"dock\":" + (chat_dock_visible() ? "true" : "false") +
				 ",\"screenChat\":" + screen_chat_json() + ",\"overlay\":" + overlay_json() +
				 ",\"chatLook\":" + chat_look_state() +
				 ",\"alerts\":" + alerts_json() + ",\"alertLooks\":" + ov::alert_looks_json() +
				 ",\"alertKinds\":" + alert_kinds_json() + ",\"alertSounds\":" + alert_sounds_json() +
				 ",\"voices\":" + ov::tts_voices_json() + ",\"activity\":" + act::page_json() +
				 ",\"activityKinds\":" + act::page_kinds_json() + ",\"goals\":" + goals::page_json() +
				 ",\"tips\":" + tips::page_json() + "}");
	}
	if (p == "/settings/api/goals" && r.method == "GET") // the goals and their progress (polled while shown)
		return json_resp("{\"ok\":true,\"goals\":" + goals::page_json() + "}");
	if (p == "/settings/api/goals/preview" && r.method == "GET") { // ?id=&w=: the goal as its source draws it now
		HttpResp out;
		out.type = "image/png";
		out.body = goals::preview_png(r.q("id"), std::atoi(r.q("w").c_str()));
		if (out.body.empty())
			return json_resp("{\"error\":\"Couldn't draw that goal.\"}", 500);
		return out;
	}
	if (p == "/settings/api/alerts/preview" && r.method == "GET") { // ?look=paper|onyx&kind=&w=&h=
		HttpResp out;
		out.type = "image/png";
		out.body = ov::alert_preview_png(r.q("look") == "onyx", r.q("kind"), std::atoi(r.q("w").c_str()),
						 std::atoi(r.q("h").c_str()));
		if (out.body.empty())
			return json_resp("{\"error\":\"Couldn't draw that alert.\"}", 500);
		return out;
	}
	if (p == "/settings/api/chatlook/preview" && r.method == "GET") { // ?w=&h=&look=<JSON keys to try>
		std::string png;
		bool pending = false;
		if (!ov::chat_preview_png(r.q("look"), std::atoi(r.q("w").c_str()), std::atoi(r.q("h").c_str()), png, pending))
			return json_resp("{\"error\":\"Couldn't draw the chat.\"}", 500);
		return json_resp("{\"png\":" + jstr(QByteArray::fromStdString(png).toBase64().toStdString()) +
				 ",\"pending\":" + (pending ? "true" : "false") + "}");
	}
	if (p == "/settings/api/alerts/audio") { // GET: is the alerts' sound heard; POST ?fix=monitor|unmute|track
		std::string fix = r.method == "POST" ? r.q("fix") : "";
		if (!fix.empty() && fix != "monitor" && fix != "unmute" && fix != "track")
			return json_resp("{\"error\":\"unknown fix\"}", 400);
		return json_resp(ov::alert_audio_json(fix));
	}
	if (p == "/settings/api/directmic" && r.method == "GET") // Direct Mic's live state (directmic/)
		return json_resp(dm::status_json());
	if (p == "/settings/api/directmic/mixer" && r.method == "POST") { // put it in the audio mixer
		std::string j = dm::add_to_mixer();
		return json_resp(j, j.rfind("{\"error\"", 0) == 0 ? 409 : 200);
	}
	if (p == "/settings/api/tips" && r.method == "GET") // the tip services and how each is doing (polled while shown)
		return json_resp("{\"ok\":true,\"tips\":" + tips::page_json() + "}");
	if (p == "/settings/api/chatlook/sources" && r.method == "GET")
		return json_resp(ov::chat_sources_json());
	// Your stream's pets and chat on your screen too (obs-shared/sintools-chat/mirror): GET its state; POST a patch
	if (p == "/settings/api/screenmirror")
		return json_resp("{\"ok\":true,\"mirror\":" + (r.method == "POST" ? ov::mirror::patch(r.body) : ov::mirror::state_json()) + "}");
	// Share window (share/share.cpp): GET its state; POST a patch, or ?do=raise|canvas|1080|720
	if (p == "/settings/api/share") {
		if (r.method == "POST" && !r.q("do").empty()) {
			if (!share::action(r.q("do")))
				return json_resp("{\"error\":\"Open the Share Window first.\"}", 409);
			return json_resp("{\"ok\":true,\"share\":" + share::state_json() + "}");
		}
		return json_resp("{\"ok\":true,\"share\":" + (r.method == "POST" ? share::patch(r.body) : share::state_json()) + "}");
	}
	// Screen overlay (screen/screen.cpp): GET its state; POST a patch, or ?do=look|center
	if (p == "/settings/api/screenoverlay") {
		if (r.method == "POST" && !r.q("do").empty()) {
			if (!scr::action(r.q("do")))
				return json_resp("{\"error\":\"Turn on the Custom Overlay Window first.\"}", 409);
			return json_resp("{\"ok\":true,\"screenOverlay\":" + scr::state_json() + "}");
		}
		return json_resp("{\"ok\":true,\"screenOverlay\":" + (r.method == "POST" ? scr::patch(r.body) : scr::state_json()) + "}");
	}
	if (p == "/settings/api/themes" && r.method == "GET") // Backgrounds & Transitions: the look, setup state, countdown
		return json_resp(themes::page_json());
	if (p == "/settings/api/stats" && r.method == "GET") // stream stats: its settings and what it sees
		return json_resp(stats::page_json());
	if (p == "/settings/api/stats/preview") { // the panel as it draws now (PNG, base64)
		std::string png = stats::preview_png();
		if (png.empty())
			return json_resp("{\"png\":\"\"}");
		return json_resp("{\"png\":" + jstr(QByteArray::fromStdString(png).toBase64().toStdString()) + "}");
	}
	if (r.method != "POST")
		return json_resp("{\"error\":\"method\"}", 405);
	if (p == "/settings/api/chatlook" && !r.q("src").empty()) { // ?src=<a chat with its own look>[&do=share|follow|size]
		std::string src = r.q("src"), what = r.q("do");
		bool ok = what == "size"     ? ov::patch_source_size(src, r.body) // (any chat: {width, height, scale})
			  : what == "share"  ? ov::source_follow(src, true)
			  : what == "follow" ? ov::source_follow(src, false)
			  : r.body == "reset" ? ov::reset_source_look(src)
					      : ov::patch_source_look(src, r.body);
		if (!ok)
			return json_resp("{\"error\":\"That chat isn't in OBS any more.\"}", 404);
		return json_resp("{\"ok\":true,\"chatLook\":" + chat_look_state() + "}");
	}
	if (p == "/settings/api/chatlook") { // look keys (look.hpp), any of them
		if (r.body == "reset") {
			ov::patch_shared_look(ov::ChatLook::defaults().json());
		} else if (!ov::patch_shared_look(r.body)) {
			return json_resp("{\"error\":\"Not JSON.\"}", 400);
		}
		return json_resp("{\"ok\":true,\"chatLook\":" + chat_look_state() + "}");
	}
	if (p == "/settings/api/chat")
		return json_resp("{\"ok\":true,\"took\":" + chat_settings_patch(r.body) + "}");
	if (p == "/settings/api/chat/reset") {
		chat_settings_reset();
		return json_resp("{\"ok\":true}");
	}
	if (p == "/settings/api/chime") {
		bool ok = play_chime(r.q("file"), std::strtod(r.q("volume").c_str(), nullptr));
		return json_resp(ok ? "{\"ok\":true}" : "{\"error\":\"That sound is missing.\"}", ok ? 200 : 404);
	}
	if (p == "/settings/api/account") {
		std::string what = r.q("do"), pfs = r.q("pf");
		int pf = si::pf_of(QString::fromStdString(pfs));
		si::Service &s = si::Service::get();
		if (what == "sign_in" && pf >= 0)
			s.sign_in(pf);
		else if (what == "sign_out" && pf >= 0)
			s.sign_out(pf);
		else if (what == "cancel")
			s.cancel_sign_in();
		else if (what == "open")
			obs_queue_task(OBS_TASK_UI, [](void *) { si::Service::get().open_sign_in_page(); }, nullptr, false);
		else
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true,\"accounts\":" + accounts_json() + "}");
	}
	if (p == "/settings/api/overlay") { // {"stream": {...}} | {"screen": {...}} | {"screenOwn": bool}
		overlay_patch(r.body);
		return json_resp("{\"ok\":true,\"overlay\":" + overlay_json() + "}");
	}
	if (p == "/settings/api/screenchat" && !r.q("mod").empty()) { // ?mod=1|0[&new=1]: moderating from it
		if (r.method != "POST")
			return json_resp("{\"error\":\"method\"}", 405);
		if (!server::set_screen_mod(r.q("mod") == "1", r.q("new") == "1"))
			return json_resp("{\"error\":\"The page server isn't running.\"}", 500);
		return json_resp("{\"ok\":true,\"screenChat\":" + screen_chat_json() + "}");
	}
	if (p == "/settings/api/screenchat") { // ?on=1|0: Screen chat's port open or closed
		bool on = r.q("on") == "1";
		if (!server::set_screen_chat(on))
			return json_resp("{\"error\":\"Couldn't open a port for the External Chat URL.\",\"screenChat\":" + screen_chat_json() + "}", 500);
		return json_resp("{\"ok\":true,\"screenChat\":" + screen_chat_json() + "}");
	}
	if (p == "/settings/api/alerts") { // a patch: {"hold": 6, "paper": {...}, "ev": {"follow": {...}}}
		alerts_patch(r.body);
		Data d(obs_data_create_from_json(r.body.c_str()));
		if (d && obs_data_has_user_value(d.get(), "look")) // the look is every source's: they all take it
			ov::alerts_set_look(str(d.get(), "look") == "onyx");
		return json_resp("{\"ok\":true,\"alerts\":" + alerts_json() + "}");
	}
	if (p == "/settings/api/alerts/reset") { // ?part=all|paper|onyx
		if (!alerts_reset(r.q("part")))
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true,\"alerts\":" + alerts_json() + "}");
	}
	if (p == "/settings/api/alerts/file") { // ?kind=&slot=sound|image&name=<its own file name>, the file as the body
		std::string slot = r.q("slot"), ext = ov::alert_file_ext(slot == "image", r.body);
		if (ext.empty())
			return json_resp(slot == "image" ? "{\"error\":\"That isn't a picture or video Sintools can read (PNG, JPEG, GIF, WebP, WebM or MP4).\"}"
							 : "{\"error\":\"That isn't a sound this PC can play (WAV, MP3, M4A, FLAC or Ogg).\"}",
					 400);
		if (alerts_save_file(r.q("kind"), slot, ext, r.body, r.q("name")).empty())
			return json_resp("{\"error\":\"Couldn't save that file.\"}", 500);
		return json_resp("{\"ok\":true,\"alerts\":" + alerts_json() + "}");
	}
	if (p == "/settings/api/alerts/link") { // ?kind=&slot=sound|image, {"url": "https://..."}: the file from a link
		Data d(obs_data_create_from_json(r.body.c_str()));
		std::string err = alerts_from_link(r.q("kind"), r.q("slot"), d ? str(d.get(), "url") : "");
		if (!err.empty())
			return json_resp("{\"error\":" + jstr(err) + "}", 400);
		return json_resp("{\"ok\":true,\"alerts\":" + alerts_json() + "}");
	}
	if (p == "/settings/api/alerts/do") { // ?what=test|skip|replay|pause|resume|clear&kind=
		std::string what = r.q("what");
		if (what == "pause" || what == "resume")
			alerts_patch(what == "pause" ? "{\"paused\":true}" : "{\"paused\":false}");
		else if (!ov::alerts_do(what, r.q("kind")))
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true,\"alerts\":" + alerts_json() + "}");
	}
	if (p == "/settings/api/tips") // a patch: {"streamlabs": {"on": true, "token": "..."}, ...} (tips.hpp)
		return json_resp("{\"ok\":true,\"tips\":" + tips::page_patch(r.body) + "}");
	if (p == "/settings/api/tips/do") { // ?what=test&service= | ?what=newurl
		std::string what = r.q("what");
		if (what == "newurl")
			return json_resp("{\"ok\":true,\"tips\":" + tips::page_new_relay() + "}");
		if (what != "test" || !tips::page_test(r.q("service")))
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true}");
	}
	if (p == "/settings/api/activity") // the Activity dock: a patch of activity.json's keys
		return json_resp("{\"ok\":true,\"activity\":" + act::page_patch(r.body) + "}");
	if (p == "/settings/api/activity/reset")
		return json_resp("{\"ok\":true,\"activity\":" + act::page_reset() + "}");
	if (p == "/settings/api/activity/do") { // ?what=test|clear|read|show|play
		if (!act::page_do(r.q("what")))
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true}");
	}
	if (p == "/settings/api/activity/file") { // a .wav as the body: the Activity dock's sound
		std::string j = r.body.size() <= 24u * 1024 * 1024 ? act::page_sound_file(r.body) : "";
		if (j.empty())
			return json_resp("{\"error\":\"That isn't a .wav file OBS can read.\"}", 400);
		return json_resp("{\"ok\":true,\"activity\":" + j + "}");
	}
	if (p == "/settings/api/goals") // {"goal": {"id": ..., keys}} or the top-level keys (goals.hpp)
		return json_resp("{\"ok\":true,\"goals\":" + goals::page_patch(r.body) + "}");
	if (p == "/settings/api/goals/new") { // ?preset=follow|sub|tip|money|raid|custom
		std::string id = goals::page_new(r.q("preset"));
		if (id.empty())
			return json_resp("{\"error\":\"That's 50 goals already.\"}", 409);
		return json_resp("{\"ok\":true,\"id\":" + jstr(id) + ",\"goals\":" + goals::page_json() + "}");
	}
	if (p == "/settings/api/goals/delete") {
		if (!goals::page_delete(r.q("id")))
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true,\"goals\":" + goals::page_json() + "}");
	}
	if (p == "/settings/api/goals/move") { // ?id=&by=-1|1
		if (!goals::page_move(r.q("id"), std::atoi(r.q("by").c_str())))
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true,\"goals\":" + goals::page_json() + "}");
	}
	if (p == "/settings/api/goals/do") { // ?id=&what=add|set|reset|test|celebrate|sync|dup&n=
		if (!goals::page_do(r.q("id"), r.q("what"), std::strtod(r.q("n").c_str(), nullptr)))
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true}");
	}
	if (p == "/settings/api/goals/sound") { // ?id=, a .wav as the body
		std::string j = goals::page_sound(r.q("id"), r.body);
		if (j.empty())
			return json_resp("{\"error\":\"That isn't a .wav Sintools can read (PCM or float).\"}", 400);
		return json_resp("{\"ok\":true,\"goals\":" + j + "}");
	}
	if (p == "/settings/api/themes" && r.method == "POST") // a patch of the look and texts
		return json_resp(themes::page_patch(r.body));
	if (p == "/settings/api/themes/do") { // ?what=setup|transition|backdrop|props|count|add|stop, a JSON body
		std::string j = themes::page_do(r.q("what"), r.body);
		return json_resp(j, j.rfind("{\"error\"", 0) == 0 ? 409 : 200);
	}
	if (p == "/settings/api/stats" && r.method == "POST") // a patch of its settings
		return json_resp(stats::page_patch(r.body));
	if (p == "/settings/api/stats/do") { // ?what=add|reset|move|lock|center|defaults
		std::string j = stats::page_do(r.q("what"));
		return json_resp(j, j.rfind("{\"error\"", 0) == 0 ? 409 : 200);
	}
	if (p == "/settings/api/dock") { // show the Chat+ dock (it may be closed)
		chat_dock_show();
		return json_resp("{\"ok\":true}");
	}
	return json_resp("{\"error\":\"unknown\"}", 404);
}

} // namespace st
