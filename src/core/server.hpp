// A tiny HTTP server on 127.0.0.1 for the plugin's two pages: the settings page (data/settings/),
// opened in the default browser from OBS's Tools menu or Chat+'s gear menu, and Chat+ itself
// (data/chat/), which the Chat+ dock shows.
//
// Every request under /settings/api/ or /chat/api/, and Chat+'s page itself (it carries the key),
// needs the key the page got in its address, so another web page open on this PC can't talk to
// it. One thread accepts; each connection gets a short-lived thread of its own. (From Valorant Map
// Cover's, with its own port, key and files: the plugins can run in the same OBS.)
//
// Screen chat (when it's on): a second port, so a second origin, for data/screenchat/, the chat
// only the streamer sees, for an app that shows a web page over a game (Transparent Twitch Chat
// Overlay's Custom URL, say). Its link has no key and it serves only public things: the page, the
// chat scripts and which channels Chat+ shows (/config). Being another origin, nothing on it can
// read the settings page's API (not even /settings/open, which needs no key), so a script that got
// into the page through chat could reach neither the key nor the sign-in. Like the first port, it
// answers only 127.0.0.1: a leaked link opens nothing on any other PC.
//
// Moderating from Screen chat (off by default, its own switch): a second link, the first one with
// ?mod=<its own key>. The page then sends POST /mod with that key in a header (X-Sintools-Mod),
// which no other site can send here without asking (CORS) and being told no. /mod takes only the
// viewer card's actions (src/screen/mod.cpp), on the chats the page shows, with the token kept in
// OBS: the key lets a page moderate those chats, and nothing more. "New link" makes a new key.
#pragma once

#include <map>
#include <string>

namespace st {

struct HttpReq {
	std::string method, path, body;
	std::string host; // the Host header, lower case
	std::map<std::string, std::string> query;
	std::string q(const char *key) const
	{
		auto it = query.find(key);
		return it == query.end() ? std::string() : it->second;
	}
};

struct HttpResp {
	int status = 200;
	std::string type = "application/json; charset=utf-8";
	std::string body;
	std::string location; // a redirect (302)
	std::string csp;      // more Content-Security-Policy, after frame-ancestors 'none'
};

// settings.cpp: every /settings/api/... request with the right key (any thread)
HttpResp settings_api(const HttpReq &r);
// chat.cpp: every /chat/api/... request with the right key, and Chat+'s page (any thread)
HttpResp chat_api(const HttpReq &r);
HttpResp chat_page(const std::string &html);
// settings.cpp: Screen chat's /config, {"twitch":"login"|"","kick":{...}|null,...} (any thread)
std::string screenchat_config();

namespace server {
bool start(); // once; later calls return whether it runs
void start_if_wanted(); // module load: start() if the settings page was used before or Screen chat is on
// Where OBS is: the settings API answers 503 {"error": "starting"|"switching"|"closing"} unless Up
// (the Update card's /settings/api/self-update always answers)
enum class Phase { Starting, Up, Switching, Closing };
void set_phase(Phase p);
void stop();
bool is_stopping();
int port();
const std::string &key();
std::string base_url(); // http://127.0.0.1:<port>

// Screen chat's port: on (opens it, the port it had before if it's free) or off (closes it). Saved
// for the next OBS. -> whether it's as asked. The server must be running.
bool set_screen_chat(bool on);
bool screen_chat_on();
std::string screen_chat_url(); // http://127.0.0.1:<port>/, or "" while it's off
// Moderating from it: on or off, and a new key (the old link stops working). Saved.
bool set_screen_mod(bool on, bool new_link);
bool screen_mod_on();
std::string screen_mod_url(); // the link with ?mod=<key>, or "" while either is off
} // namespace server

} // namespace st
