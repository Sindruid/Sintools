// The plugin's settings (settings.json in its config folder) and the settings page's side
// (data/settings/, opened in the default browser).
//
// Chat+'s (which chats it shows, how it looks, the activity feed and the chat sound) and the chat
// overlays' look (the Sintools Chat sources' and Screen chat's). Stream Info and Multistream keep
// their own (streaminfo.json, targets.json), set in their docks. The page also shows the Twitch and Kick sign-in that Chat+, Stream Info and Ads share, and the
// Update card (core/updater.cpp).
//
// GET  /settings/api/state                    everything the page shows
// POST /settings/api/chat                     {"key": value, ...}: only the keys that changed
// POST /settings/api/chat/reset               Chat+'s settings back to the defaults
// POST /settings/api/account?do=sign_in|cancel|sign_out|open&pf=twitch|kick
// POST /settings/api/chime?file=tap|low&volume=0..200   hear the chat sound
// POST /settings/api/dock                     show the Chat+ dock
// POST /settings/api/overlay                  {"stream": {...}} | {"screen": {...}} | {"screenOwn": bool}
// POST /settings/api/screenchat?on=1|0        Screen chat's port open or closed (core/server.cpp)
// POST /settings/api/alerts                   a patch of Sintools Alerts' settings (alerts_json's shape)
// POST /settings/api/alerts/reset?part=all|paper|onyx
// POST /settings/api/alerts/file?kind=&slot=sound|image   the file as the body (24 MB at most)
// POST /settings/api/alerts/link?kind=&slot=sound|image   {"url": "https://..."}: the file, or the picture, video or sound a page shares
// POST /settings/api/alerts/do?what=test|skip|replay|pause|resume|clear&kind=
// GET  /settings/api/alerts/preview?look=paper|onyx&kind=&w=&h=   a PNG of that alert
// GET  /settings/api/tips                     the tip services (tips.hpp: page_json)
// POST /settings/api/tips                     a patch: {"streamlabs": {"on", "token"}, "kofi": {"on", "verify"}, ...}
// POST /settings/api/tips/do?what=test&service=|newurl   a made-up tip, or a new webhook address
// POST /settings/api/activity                 a patch of the Activity dock's settings (activity.hpp)
// POST /settings/api/activity/reset           its settings back to the defaults
// POST /settings/api/activity/do?what=test|clear|read|show|play
// POST /settings/api/activity/file            a .wav as the body: its sound
// GET  /settings/api/goals                    the goals and their progress (goals.hpp: page_json)
// POST /settings/api/goals                    {"goal": {"id": ..., keys}} | the top-level keys
// POST /settings/api/goals/new?preset=, /delete?id=, /move?id=&by=, /sound?id= (a .wav as the body)
// POST /settings/api/goals/do?id=&what=add|set|reset|test|celebrate|sync|dup&n=
// GET  /settings/api/goals/preview?id=&w=     a PNG of the goal as its source draws it now
#pragma once

#include "server.hpp"

#include <string>

namespace st {

void settings_load(); // module load (reads settings.json; settings from older plugins move in)

// Chat+'s settings as a JSON object, every key filled in (defaults where unset). Any thread.
std::string chat_settings_json();
// Merges `patch` (a JSON object) into Chat+'s settings: only known keys, with values that make
// sense; anything else is left out. Saves, and tells the Chat+ dock. -> what was taken, as JSON.
std::string chat_settings_patch(const std::string &patch);
void chat_settings_reset();

// The chat overlays' look: the Sintools Chat sources' (the ones set to take it from here) and
// Screen chat's, which is the same unless it has its own. Any thread.
struct OverlayLook {
	std::string look = "paper"; // paper | ink | bare (text only: Screen chat's own look only)
	int size = 22;              // text px
	int max = 14;               // messages on screen
	int fade = 0;               // s before a message fades out, 0 = never
	bool right = false, commands = false;
};
OverlayLook overlay_look(bool screen);
std::string overlay_look_json(bool screen); // the same, as the JSON the page and Screen chat read
std::string overlay_json();                 // {"stream": {...}, "screen": {...}, "screenOwn": bool}
// Merges `patch` (as overlay_json, any part of it; values checked). Saves, and the Sintools Chat
// sources take the stream's look. -> whether anything changed.
bool overlay_patch(const std::string &patch);
// The first time this PC runs a Sintools with the shared chat look: the older "On stream" look
// moves into it (module load).
void chat_look_seed();
std::string chat_look_state(); // {"look": {...}, "shared": "OBSPETS" | ""}

// Sintools Alerts' settings, the same for every Sintools Alerts source ("alerts" in settings.json):
//   what every alert does (hold, gap, queue, msgs, msgMax, hideLinks, blocked, sound, volume,
//   petCheck, tts*, paused), each look's colours, size, place and motion ("paper", "onyx"), and
//   each kind of alert's own ("ev": {"follow": {on, min, text, seal, sound, volume, hold, msg, tts,
//   image}, ...}). Uploaded sounds and pictures live in the config folder's alerts/.
// A kind's `text` is the line under the name: {var} is put in (bold), [ ... ] is left out when a
// {var} in it is empty, and {s} is "s" unless the number before it is 1.
struct AlertKind {
	const char *id, *label, *seal, *text;
	const char *min_label; // what "min" means for it (nullptr: it has none)
	bool on;
	int min;
	const char *vars; // the {vars} its text can use (besides name)
};
extern const AlertKind ALERT_KINDS[];
extern const size_t ALERT_KIND_COUNT;

std::string alerts_json();      // every key filled in. Any thread.
std::string alert_kinds_json(); // ALERT_KINDS for the page
// Merges `patch` (values checked). Saves, and every Sintools Alerts source reads it again.
bool alerts_patch(const std::string &patch);
bool alerts_reset(const std::string &part); // "all" (and the uploaded files go), "paper", "onyx"
// Saves an uploaded file as `kind`'s sound or image (the one before goes, unless another alert has
// it too). `label`: the file's own name, shown for a sound. -> the saved name, "" if not.
std::string alerts_save_file(const std::string &kind, const std::string &slot, const std::string &ext,
			     const std::string &bytes, const std::string &label = "");
// The kind's picture or sound from a link (https): the file itself, or the picture, video or sound a
// page shares (its og: tags: GIPHY, Imgur, ...). At most 24 MB. Blocks (the page server's thread).
// "" when it's saved, else what went wrong, for the page.
std::string alerts_from_link(const std::string &kind, const std::string &slot, const std::string &url);
std::string alert_file_path(const std::string &name); // the uploaded file's path ("" for "" or "none")
// Before the settings page had alerts, each source had its own hold, smallest cheer, sound switch
// and follows switch: the first source with any moves them onto the page, once.
void alerts_import_legacy(double hold, long long minbits, bool sound_on, bool follows);
bool alerts_imported();

// Plays the chat sound `file` ("tap" or "low") at `volume` (0..100, felt loudness: squared). Any thread.
bool play_chime(const std::string &file, double volume);

// Opens the settings page in the default browser (`section`: "chat", "account", ...). UI thread.
void open_settings(const char *section = nullptr);

} // namespace st
