// How Sintools Chat looks and what it shows: one look shared by every chat overlay in OBS, whichever
// plugin draws it (Sintools or OBSPETS), saved in plugin_config/sintools-chat/look.json. Both
// plugins' settings pages change it; a source with "follow" off keeps a look of its own in its own
// settings, under the same keys.
//
// Colors are OBS colors (0xAABBGGRR), so the sources' properties can edit them as they are.
#pragma once

#include <obs-data.h>

#include <cstdint>
#include <string>

namespace ov {

struct ChatLook {
	// paper: ink text on paper chips; ink: bone text on dark chips; custom: everything below
	std::string theme = "ink"; // (the default: the minimal dark one, like Onyx alerts)
	int size = 22; // text px

	// custom only
	std::string font = "Segoe UI";
	bool bold = false, italic = false;
	uint32_t text_color = 0xFFDEE4EC;
	int outline = 3; // px
	uint32_t outline_color = 0xFF050303;
	bool shadow = true;
	std::string bg = "none"; // none | box (behind each message) | panel (one behind them all)
	uint32_t bg_color = 0xB0140F0F;
	int radius = 8, padding = 8;
	uint32_t role_color = 0xFF3C48E0;

	// every theme
	int gap = 6;                       // px between messages (custom; the chips keep their own)
	std::string name_colors = "twitch"; // twitch (each chatter's own) | one (name_color for all)
	uint32_t name_color = 0xFFDBC1A6;
	bool readable = true; // chatters' colors kept readable against the text
	bool badges = true, pronouns = false, name_line = false, colon = false;
	bool emotes_7tv = true, emotes_bttv = true, emotes_ffz = true;
	int emote_scale = 100; // %
	bool big_emotes = true; // a message of only emotes: twice as big
	bool roles = true;      // a mark beside the broadcaster, mods and VIPs
	bool mentions = true;   // messages that name the channel stand out
	uint32_t mention_color = 0xFF3CB4F0;
	bool highlights = true, first = true, replies = true, me_color = true;
	std::string hide_users; // comma separated, lowercase: on every platform
	std::string hide_twitch, hide_kick, hide_youtube; // the same, on that platform only
	bool hide_commands = true, hide_links = false;
	std::string words, words_mode = "hide"; // hide | mask
	int max = 14;  // messages on screen
	int fade = 0;  // s before one fades out, 0 = never
	std::string order = "up";  // up: newest at the bottom; down: newest at the top
	std::string align = "left";
	std::string anim = "slide"; // slide | fade | pop | none
	bool history = false;       // the last messages when it starts
	bool automod_hold = false;  // OBSPETS' Auto mod: a new line waits for its check
	// Stream activity (follows, subs, raids...) as lines of their own among the messages. Off by
	// default. activity_kinds: which ones, comma separated (Sintools' Activity kinds, ACTIVITY_KINDS)
	bool activity = false;
	std::string activity_kinds = "follow,sub,resub,gift,bomb,raid,bits,kicks,host,redeem,hype,charity,tip";
	bool shows_activity(const std::string &kind) const;

	static ChatLook defaults();
	// Reads every key `d` has (the rest stay as they are). Out-of-range values are clamped.
	void read(obs_data_t *d);
	void write(obs_data_t *d) const;
	std::string json() const;
	static void set_defaults(obs_data_t *d); // obs_data defaults: a source's own look
	bool custom() const { return theme == "custom"; }
	bool ink() const { return theme == "ink"; }
	bool operator==(const ChatLook &o) const { return json() == o.json(); }
	bool operator!=(const ChatLook &o) const { return !(*this == o); }
	// what changes how a message is drawn (a new one: the lines on screen are drawn again)
	std::string paint_key() const;
};

extern const char *DEFAULT_BOTS;
// Every kind of activity a chat can show, in the settings pages' order: "id:Label,..."
extern const char *ACTIVITY_KINDS;

// The one look every following chat uses. Any thread.
ChatLook shared_look();
std::string shared_look_json();
// Merges `patch` (a JSON object of look keys) into it, saves it and tells every chat in OBS, in
// either plugin. False: not JSON.
bool patch_shared_look(const std::string &patch);
// The first time a PC runs this (no look.json yet): a plugin's older settings, as look keys.
void seed_shared_look(const std::string &patch_json);
// look.json changed in this OBS (another plugin saved it): read it again.
void reload_shared_look();

} // namespace ov
