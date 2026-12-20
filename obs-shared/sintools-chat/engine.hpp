// Sintools Chat: Twitch, Kick and YouTube chat on stream as a native OBS source, drawn without a
// browser. Sintools and OBSPETS both build this folder in (obs-shared/sintools-chat/; OBSPETS has a
// copy, tools/sync-shared-chat.py), so both ship the same chat:
//
//  - With Sintools installed, Sintools registers "sintools_chat" when it loads: "Sintools Chat", or
//    "Sintools Chat (OBSPETS)" while OBSPETS is loaded too.
//  - OBSPETS registers it only after every plugin has loaded, and only if nothing else did:
//    "Sintools Chat (OBSPETS)". So there's one chat in Add Source either way.
//  - OBSPETS also keeps "obspet_chat", its old browser chat's id, hidden from Add Source, so chats
//    already in scenes keep working (drawn by this engine now, with their old look as their own).
//  - Pets talk to any of them through the source's proc "sintools_chat" (pet-link.hpp), whichever
//    plugin draws it.
//
// How it draws: a message is drawn once with Qt (chat-paint.cpp) on OBS's UI thread when it arrives,
// and uploaded once as a texture. After that, each frame only moves and fades a few quads on the
// GPU (gfx.cpp, data/overlay.effect). Animated emotes are textures of their own, one per frame,
// shared by every line that shows them. While chat is quiet nothing is drawn again.
//
// Threads: sources are made and changed on whatever thread asks (the UI thread, or obs-websocket's),
// chat arrives on the UI thread, drawing happens on OBS's graphics thread, and pets call in from
// theirs. The UI side hands the graphics side whole lines through a queue under a mutex; textures
// are made and freed on the graphics side only, never while that mutex is held.
#pragma once

#include "account.hpp"

#include <functional>
#include <string>

namespace ov {

struct EngineHost {
	const char *plugin = "";  // "sintools" | "obspet" (account.hpp's providers)
	Provider provider;        // this plugin's answers
	bool owns_async = true;   // false: the plugin starts and stops cp::async itself (Sintools' Chat+)
	// opens the settings page where the shared look is changed (UI thread)
	std::function<void()> open_look_settings;
	std::string look_settings_name; // "Sintools' settings" | "OBSPETS Settings"
};

void engine_load(EngineHost host); // module load (UI thread): before engine_register
// One source type. `legacy`: OBSPETS' old "obspet_chat" (hidden, its old defaults, own look).
// name_with_obspets: its name while OBSPETS is loaded too (so it's clear the pets use it), if given
void engine_register(const char *id, const char *name, bool hidden, bool legacy, const char *name_with_obspets = nullptr);
bool engine_type_registered(const char *id); // any plugin registered `id` already
void engine_loaded();                         // OBS has finished loading: the chats connect
void engine_account_changed();                // a sign-in of this plugin changed (any thread)
void engine_exit();                           // OBS is closing (UI thread)
void engine_unload();                         // module unload

// Stream activity, for chats with "activity" on in their look (a line of its own among the
// messages, for the kinds they show). Sent to every chat in OBS, both plugins'. Any thread. When
// both plugins are loaded, Sintools sends them (its Activity dock's events) and OBSPETS doesn't.
struct Activity {
	std::string kind;     // look.hpp's ACTIVITY_KINDS: follow, sub, resub, gift, bomb, raid, bits, ...
	std::string label;    // the little label before the name ("Raid")
	std::string platform; // twitch | kick | youtube | tips
	std::string name, login, color; // color "#rrggbb" or ""
	std::string text;     // what happened, after the name ("raided with 12 viewers")
	std::string msg;      // what they wrote with it ("" none)
};
void engine_activity(const Activity &a);

extern const char *const CHAT_ID;    // "sintools_chat"
extern const char *const LEGACY_ID;  // "obspet_chat"
extern const char *const OLD_SINTOOLS_ID; // "sindruid_chat": Sintools 0.3.0's (as Sindruid Tools); its keys are this engine's
bool is_chat(const char *source_id); // any of the three

// For the settings pages (any thread but the UI thread: it waits for it, at most 3 s). The look as
// JSON (look.hpp's keys) drawn as a still of made-up chat, `w` x `h`, as PNG. pending: some
// pictures are still loading (ask again in a moment).
bool chat_preview_png(const std::string &look_json, int w, int h, std::string &png, bool &pending);
// Every Sintools Chat in OBS, either plugin's: [{name, id, follow, active, showing, status, look}]. `look`
// (its own look's keys) only when it doesn't follow the shared look; `status` only for this plugin's.
std::string chat_sources_json();
// A chat with a look of its own ("follow" off), by its source name: `patch` (look keys) into it; its
// own look back to its defaults; or it uses the shared look from now on, with `take_its_look` making
// its look the shared one first (every chat that follows changes to it). False: no such chat.
bool patch_source_look(const std::string &name, const std::string &patch);
// Any chat's size, by its source name (with or without a look of its own): `patch` {width, height,
// scale (%)}, any of them. False: no such chat.
bool patch_source_size(const std::string &name, const std::string &patch);
bool reset_source_look(const std::string &name);
bool source_follow(const std::string &name, bool take_its_look);

} // namespace ov
