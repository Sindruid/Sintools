// What Sintools Chat needs from the plugin it's built into, and from the other one when both are
// installed. Sintools and OBSPETS each build this engine in. When both are there, Sintools' copy
// draws the chats and OBSPETS' copy only keeps its old "OBSPETS Chat" sources working. Either
// way, each copy can use what both plugins know:
//
//  - Providers. A plugin answers questions about its sign-ins, its Kick key, YouTube, Auto mod and
//    Twitch badges (set_provider). The answer is also published as a global proc
//    ("sintools_chat_provider_<plugin>"), so the other plugin's copy can ask too. A question goes to
//    this plugin first, then the other.
//  - Broadcasts. One global signal ("sintools_chat_broadcast") reaches every chat in OBS, whichever
//    plugin draws it. It carries Auto mod's verdicts, YouTube's lines, a changed look and changed
//    sign-ins.
//
// All of it is JSON through obs_data, so neither plugin needs the other's headers. A newer copy
// adds keys and an older one ignores them.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ov {

// One plugin's answers: what -> args JSON -> answer JSON ("" = it doesn't know). Any thread: it may
// block a little (a worker asks for badges), never on OBS's UI thread.
//
//   "account" -> {twitch_login, kick_login, kick_key, kick_cluster, kick_channel_id, kick_chatroom_id,
//                 kick_user_id, yt_login, yt_name, yt_state, automod: {twitch, kick, youtube}, hold_max}
//                (every key optional; yt_state: on_air | looking | idle | quota | not_enabled | error)
//   "badges"  {channel, room_id} -> {"set/version": "https://...png", ...} (Twitch, needs a sign-in)
//   "youtube_recent" -> {lines: [...]} (the last YouTube lines, for a chat that just started)
//   "automod_check" {platform, user, text} -> {id} (OBSPETS after 1.0.0, while its Auto mod runs):
//                text no chat shows, checked with the next chat lines. Its verdict is broadcast like
//                a line's: "checked" with the id, or "strike" (nothing is deleted for it anywhere).
//   (Whichever plugin reads YouTube answers yt_state and youtube_recent; only one reads a channel.
//   OBSPETS 0.17.3 and newer also send "yt_follows": true: it broadcasts new subscribers too.)
using Provider = std::function<std::string(const std::string &what, const std::string &args)>;

// The plugin this copy is built into: "sintools" or "obspet". Call once, at module load.
void set_provider(const char *plugin, Provider p);
const std::string &plugin_name();
// The other plugin, if it's loaded in this OBS: "obspet" for Sintools, "sintools" for OBSPETS, ""
bool other_loaded();
std::string other_name();       // "sintools" | "obspet"
std::string other_title();      // "Sintools" | "OBSPETS"

// Every provider's answer, this plugin's first (missing ones left out). Any thread but the UI
// thread for "badges".
std::vector<std::string> ask_all(const std::string &what, const std::string &args = "{}");
std::string ask_first(const std::string &what, const std::string &args = "{}"); // the first non-empty
// One plugin's answer only ("sintools" | "obspet"; "" when it isn't loaded or doesn't know)
std::string ask_one(const std::string &plugin, const std::string &what, const std::string &args = "{}");

struct Account {
	std::string twitch_login, kick_login;
	std::string kick_key, kick_cluster;
	long long kick_channel_id = 0, kick_chatroom_id = 0, kick_user_id = 0;
	std::string yt_login, yt_name, yt_state;
	bool hold_twitch = false, hold_kick = false, hold_youtube = false;
	int hold_max = 30;
	bool signed_in_twitch() const { return !twitch_login.empty(); }
};
// Both plugins' "account", merged key by key (this plugin's wins). Cached for a second. Any thread.
Account account();
void account_dirty(); // a sign-in changed here: ask again next time (and tell the other plugin)

// To every chat engine in OBS (both plugins'), on the caller's thread. Calls: "look_changed",
// "account_changed", "strike" {id, hide, keep}, "checked" {ids: [..]}, "youtube" {lines: [...]},
// "youtube_gone" {id, uid}, "youtube_follow" {user, uid, ts} (a new subscriber).
void broadcast(const char *call, const std::string &args);
// What this copy does with one (any thread). Set once by the engine.
void on_broadcast(std::function<void(const std::string &call, const std::string &args)> fn);

// ---------------------------------------------------------------- one sign-in for both plugins
//
// Each platform's sign-in belongs to one plugin: the one it was made in. It renews the tokens (Kick
// takes each refresh token once, so only one plugin may hold it) and lends the access token to the
// other, which keeps no copy on disk. A sign-in made in one plugin while the other is installed asks
// the platform for both plugins' permissions (the site's device/start `also`), so either can use it.
//
// A plugin answers only for the sign-ins it made (never one it borrowed):
//   "signins" -> {"shared": 1, "api_token": "streamtools_...", "twitch": {"login", "user_id", "name",
//                "products": "sintools,obspet"}, "kick": {...}, "youtube": {...}}
//   "token" {platform, stale} -> {"access", "client_id", "user_id", "login", "name", "expires_at",
//                "products", "channel_id", "chatroom_id"} | {"signed_out": true} | {"later": true}
//                (renewed first when it's about to run out, or is `stale`: blocks, never call it on
//                OBS's UI thread)
//   "signin" {do: "sign_out", platform} -> {"ok": true}
// and broadcasts "signins_changed" {from} when they change, and "handoff" {from, to, platform,
// api_token?} after a sign-in made for both: `to` drops its own sign-in on that platform (it borrows
// this one now) and takes the API token if it has none.

// The platforms, in the order both plugins keep them
const char *const SIGNIN_PLATFORMS[] = {"twitch", "kick", "youtube"};

// Whether `who` may use a sign-in made for `products` ("sintools,obspet"; "" = the plugin it's in,
// `owner`). YouTube's permissions are the same for both plugins, so any YouTube sign-in will do.
bool covers(const std::string &products, const std::string &owner, const std::string &platform, const std::string &who);

struct Lent {
	std::string access, client_id, user_id, login, name, products, channel_id, chatroom_id;
	double expires_at = 0; // wall clock (s since epoch), 0 = unknown
};
enum class Borrow { Ok, None, Later };
// A token from the other plugin's own sign-in on `platform` (`stale`: the one that stopped working).
// None: it has none (or it's an older plugin). Later: it couldn't renew it right now.
Borrow borrow(const std::string &platform, const std::string &stale, Lent &out);

struct TheirSignins {
	bool shared = false; // a plugin that shares its sign-ins (an older one doesn't answer)
	std::string api_token;
	struct One {
		bool on = false;
		std::string login, user_id, name, products;
	} pf[3]; // SIGNIN_PLATFORMS' order
};
TheirSignins their_signins(); // the other plugin's own sign-ins (any thread)
// Asks the other plugin to sign out of `platform` (its own sign-in, which this one borrows)
void ask_sign_out(const std::string &platform);

// Another listener for broadcasts (the sign-in's), next to the engine's (any thread)
void add_broadcast_listener(std::function<void(const std::string &call, const std::string &args)> fn);

void account_unload(); // module unload: the global proc and signal handlers go

} // namespace ov
