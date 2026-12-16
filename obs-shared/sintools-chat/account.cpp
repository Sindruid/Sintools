// Providers and broadcasts between the plugins (see account.hpp).
//
// Both go through OBS's global signal handler, never its global procs: a signal handler can be
// disconnected when a plugin unloads, a global proc can't. Each question has its own signal
// ("sintools_chat_ask_<what>"), so a provider that takes a while (badges, on a worker) never holds
// up a quick one (the account, asked on the UI thread). Each plugin writes its answer under its own
// key ("answer_<plugin>") in the signal's calldata.
#include "account.hpp"
#include "util.hpp"

#include <obs.h>
#include <callback/signal.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace ov {

namespace {

std::string g_plugin;
Provider g_provider;
std::function<void(const std::string &, const std::string &)> g_on_broadcast;
const char *const WHATS[] = {"account", "badges", "youtube_recent"};
const char *const PLUGINS[] = {"sintools", "obspet"};
bool g_connected = false;

std::mutex g_acct_mu;
Account g_acct;
double g_acct_at = -1;

void on_ask(void *data, calldata_t *cd)
{
	const char *what = static_cast<const char *>(data);
	if (!g_provider)
		return;
	const char *args = calldata_string(cd, "args");
	std::string a;
	try {
		a = g_provider(what, args ? args : "{}");
	} catch (...) {
		return;
	}
	if (!a.empty())
		calldata_set_string(cd, ("answer_" + g_plugin).c_str(), a.c_str());
}

void on_signal_broadcast(void *, calldata_t *cd)
{
	const char *call = calldata_string(cd, "call");
	const char *args = calldata_string(cd, "args");
	if (call && strcmp(call, "account_changed") == 0) {
		std::lock_guard<std::mutex> g(g_acct_mu);
		g_acct_at = -1;
	}
	if (call && g_on_broadcast)
		g_on_broadcast(call, args ? args : "{}");
}

std::string sig_ask(const std::string &what)
{
	return "sintools_chat_ask_" + what;
}

void declare()
{
	signal_handler_t *sh = obs_get_signal_handler();
	if (!sh)
		return;
	for (const char *w : WHATS)
		signal_handler_add(sh, ("void " + sig_ask(w) + "(string args)").c_str());
	signal_handler_add(sh, "void sintools_chat_broadcast(string call, string args)");
}

} // namespace

void set_provider(const char *plugin, Provider p)
{
	g_plugin = plugin;
	g_provider = std::move(p);
	declare();
	signal_handler_t *sh = obs_get_signal_handler();
	if (!sh || g_connected)
		return;
	g_connected = true;
	for (const char *w : WHATS)
		signal_handler_connect(sh, sig_ask(w).c_str(), on_ask, (void *)w);
	signal_handler_connect(sh, "sintools_chat_broadcast", on_signal_broadcast, nullptr);
}

const std::string &plugin_name()
{
	return g_plugin;
}

std::string other_name()
{
	return g_plugin == "sintools" ? "obspet" : "sintools";
}

std::string other_title()
{
	return g_plugin == "sintools" ? "OBSPETS" : "Sintools";
}

bool other_loaded()
{
	return obs_get_module(other_name().c_str()) != nullptr;
}

// Asks every provider; `take` gets each plugin's answer (nullptr: none) while the calldata lives
static void ask(const std::string &what, const std::string &args, const std::function<void(calldata_t *)> &take)
{
	signal_handler_t *sh = obs_get_signal_handler();
	if (!sh)
		return;
	calldata_t cd;
	calldata_init(&cd);
	calldata_set_string(&cd, "args", args.c_str());
	signal_handler_signal(sh, sig_ask(what).c_str(), &cd);
	take(&cd);
	calldata_free(&cd);
}

std::vector<std::string> ask_all(const std::string &what, const std::string &args)
{
	std::vector<std::string> out;
	ask(what, args, [&](calldata_t *cd) {
		auto take = [&](const std::string &p) {
			const char *a = calldata_string(cd, ("answer_" + p).c_str());
			if (a && *a)
				out.push_back(a);
		};
		take(g_plugin); // (this plugin's first)
		for (const char *p : PLUGINS)
			if (p != g_plugin)
				take(p);
	});
	return out;
}

std::string ask_one(const std::string &plugin, const std::string &what, const std::string &args)
{
	std::string out;
	ask(what, args, [&](calldata_t *cd) {
		const char *a = calldata_string(cd, ("answer_" + plugin).c_str());
		if (a)
			out = a;
	});
	return out;
}

std::string ask_first(const std::string &what, const std::string &args)
{
	for (auto &a : ask_all(what, args))
		if (a.size() > 2)
			return a;
	return "";
}

Account account()
{
	{
		std::lock_guard<std::mutex> g(g_acct_mu);
		if (g_acct_at >= 0 && st::now_s() - g_acct_at < 1.0)
			return g_acct;
	}
	Account a;
	for (const std::string &j : ask_all("account")) {
		st::Data d = st::data_json(j);
		if (!d)
			continue;
		auto s = [&](std::string &v, const char *k) {
			if (v.empty())
				v = st::lower(st::trim(st::str(d.get(), k)));
		};
		auto raw = [&](std::string &v, const char *k) {
			if (v.empty())
				v = st::str(d.get(), k);
		};
		auto n = [&](long long &v, const char *k) {
			if (!v)
				v = obs_data_get_int(d.get(), k);
		};
		s(a.twitch_login, "twitch_login");
		s(a.kick_login, "kick_login");
		raw(a.kick_key, "kick_key");
		raw(a.kick_cluster, "kick_cluster");
		n(a.kick_channel_id, "kick_channel_id");
		n(a.kick_chatroom_id, "kick_chatroom_id");
		n(a.kick_user_id, "kick_user_id");
		s(a.yt_login, "yt_login");
		raw(a.yt_name, "yt_name");
		raw(a.yt_state, "yt_state");
		if (st::Data am{obs_data_get_obj(d.get(), "automod")}) {
			a.hold_twitch |= obs_data_get_bool(am.get(), "twitch");
			a.hold_kick |= obs_data_get_bool(am.get(), "kick");
			a.hold_youtube |= obs_data_get_bool(am.get(), "youtube");
		}
		if (obs_data_has_user_value(d.get(), "hold_max"))
			a.hold_max = std::max<int>(a.hold_max, (int)obs_data_get_int(d.get(), "hold_max"));
	}
	std::lock_guard<std::mutex> g(g_acct_mu);
	g_acct = a;
	g_acct_at = st::now_s();
	return a;
}

void account_dirty()
{
	{
		std::lock_guard<std::mutex> g(g_acct_mu);
		g_acct_at = -1;
	}
	broadcast("account_changed", "{}");
}

void broadcast(const char *call, const std::string &args)
{
	signal_handler_t *sh = obs_get_signal_handler();
	if (!sh)
		return;
	calldata_t cd;
	calldata_init(&cd);
	calldata_set_string(&cd, "call", call);
	calldata_set_string(&cd, "args", args.c_str());
	signal_handler_signal(sh, "sintools_chat_broadcast", &cd);
	calldata_free(&cd);
}

void on_broadcast(std::function<void(const std::string &, const std::string &)> fn)
{
	g_on_broadcast = std::move(fn);
}

void account_unload()
{
	signal_handler_t *sh = obs_get_signal_handler();
	if (sh && g_connected) {
		for (const char *w : WHATS)
			signal_handler_disconnect(sh, sig_ask(w).c_str(), on_ask, (void *)w);
		signal_handler_disconnect(sh, "sintools_chat_broadcast", on_signal_broadcast, nullptr);
	}
	g_connected = false;
	g_provider = nullptr;
	g_on_broadcast = nullptr;
}

} // namespace ov
