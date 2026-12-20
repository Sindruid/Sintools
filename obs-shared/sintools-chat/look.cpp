// The chat's look (see look.hpp).
#include "look.hpp"
#include "account.hpp"
#include "util.hpp"

#include <algorithm>
#include <mutex>

namespace ov {

const char *DEFAULT_BOTS = "nightbot,streamelements,streamlabs,moobot,fossabot,wizebot,sery_bot,soundalerts,botrix,kickbot";

const char *ACTIVITY_KINDS = "follow:Follows,sub:Subs,resub:Resubs,gift:Gift subs,bomb:Gift bombs,raid:Raids,"
			     "bits:Cheers,kicks:Kicks,host:Hosts,redeem:Redemptions,unlock:Emote unlocks,hype:Hype trains,"
			     "power:Power-ups,charity:Charity,tip:Tips,shoutout:Shoutouts,streak:Watch streaks,ad:Ad breaks";

bool ChatLook::shows_activity(const std::string &kind) const
{
	if (!activity || kind.empty())
		return false;
	size_t at = 0;
	while (at <= activity_kinds.size()) {
		size_t end = activity_kinds.find(',', at);
		if (end == std::string::npos)
			end = activity_kinds.size();
		if (activity_kinds.compare(at, end - at, kind) == 0)
			return true;
		at = end + 1;
	}
	return false;
}

namespace {

bool has(obs_data_t *d, const char *k)
{
	return obs_data_has_user_value(d, k) || obs_data_has_default_value(d, k);
}

void rd(obs_data_t *d, const char *k, std::string &v, std::initializer_list<const char *> allowed = {})
{
	if (!has(d, k))
		return;
	std::string s = obs_data_get_string(d, k);
	if (allowed.size() && std::none_of(allowed.begin(), allowed.end(), [&](const char *a) { return s == a; }))
		return;
	v = s;
}
void rd(obs_data_t *d, const char *k, int &v, int lo, int hi)
{
	if (has(d, k))
		v = (int)std::clamp<long long>(obs_data_get_int(d, k), lo, hi);
}
void rd(obs_data_t *d, const char *k, bool &v)
{
	if (has(d, k))
		v = obs_data_get_bool(d, k);
}
void rd(obs_data_t *d, const char *k, uint32_t &v)
{
	if (has(d, k))
		v = (uint32_t)obs_data_get_int(d, k);
}

} // namespace

ChatLook ChatLook::defaults()
{
	ChatLook L;
	L.hide_users = DEFAULT_BOTS;
	return L;
}

void ChatLook::read(obs_data_t *d)
{
	if (!d)
		return;
	rd(d, "theme", theme, {"paper", "ink", "custom"});
	rd(d, "size", size, 8, 120);
	rd(d, "font", font);
	if (font.empty() || font.size() > 100)
		font = "Segoe UI";
	rd(d, "bold", bold);
	rd(d, "italic", italic);
	rd(d, "text_color", text_color);
	rd(d, "outline", outline, 0, 12);
	rd(d, "outline_color", outline_color);
	rd(d, "shadow", shadow);
	rd(d, "bg", bg, {"none", "box", "panel"});
	rd(d, "bg_color", bg_color);
	rd(d, "radius", radius, 0, 60);
	rd(d, "padding", padding, 0, 60);
	rd(d, "gap", gap, 0, 60);
	rd(d, "role_color", role_color);
	rd(d, "name_colors", name_colors, {"twitch", "one"});
	rd(d, "name_color", name_color);
	rd(d, "readable", readable);
	rd(d, "badges", badges);
	rd(d, "pronouns", pronouns);
	rd(d, "name_line", name_line);
	rd(d, "colon", colon);
	rd(d, "emotes_7tv", emotes_7tv);
	rd(d, "emotes_bttv", emotes_bttv);
	rd(d, "emotes_ffz", emotes_ffz);
	rd(d, "emote_scale", emote_scale, 50, 300);
	rd(d, "big_emotes", big_emotes);
	rd(d, "roles", roles);
	rd(d, "mentions", mentions);
	rd(d, "mention_color", mention_color);
	rd(d, "highlights", highlights);
	rd(d, "first", first);
	rd(d, "replies", replies);
	rd(d, "me_color", me_color);
	rd(d, "hide_users", hide_users);
	hide_users = st::lower(hide_users);
	rd(d, "hide_twitch", hide_twitch);
	hide_twitch = st::lower(hide_twitch);
	rd(d, "hide_kick", hide_kick);
	hide_kick = st::lower(hide_kick);
	rd(d, "hide_youtube", hide_youtube);
	hide_youtube = st::lower(hide_youtube);
	rd(d, "hide_commands", hide_commands);
	rd(d, "hide_links", hide_links);
	rd(d, "words", words);
	rd(d, "words_mode", words_mode, {"hide", "mask", "censor"});
	if (words_mode == "censor") // (OBSPETS Chat's older name for it)
		words_mode = "mask";
	rd(d, "max", max, 1, 100);
	rd(d, "fade", fade, 0, 3600);
	rd(d, "order", order, {"up", "down"});
	rd(d, "align", align, {"left", "right"});
	rd(d, "anim", anim, {"slide", "fade", "pop", "none"});
	rd(d, "history", history);
	rd(d, "automod_hold", automod_hold);
	rd(d, "activity", activity);
	rd(d, "activity_kinds", activity_kinds);
	activity_kinds.erase(std::remove(activity_kinds.begin(), activity_kinds.end(), ' '), activity_kinds.end());
	if (activity_kinds.size() > 400)
		activity_kinds.resize(400);
}

void ChatLook::write(obs_data_t *d) const
{
	obs_data_set_string(d, "theme", theme.c_str());
	obs_data_set_int(d, "size", size);
	obs_data_set_string(d, "font", font.c_str());
	obs_data_set_bool(d, "bold", bold);
	obs_data_set_bool(d, "italic", italic);
	obs_data_set_int(d, "text_color", text_color);
	obs_data_set_int(d, "outline", outline);
	obs_data_set_int(d, "outline_color", outline_color);
	obs_data_set_bool(d, "shadow", shadow);
	obs_data_set_string(d, "bg", bg.c_str());
	obs_data_set_int(d, "bg_color", bg_color);
	obs_data_set_int(d, "radius", radius);
	obs_data_set_int(d, "padding", padding);
	obs_data_set_int(d, "gap", gap);
	obs_data_set_int(d, "role_color", role_color);
	obs_data_set_string(d, "name_colors", name_colors.c_str());
	obs_data_set_int(d, "name_color", name_color);
	obs_data_set_bool(d, "readable", readable);
	obs_data_set_bool(d, "badges", badges);
	obs_data_set_bool(d, "pronouns", pronouns);
	obs_data_set_bool(d, "name_line", name_line);
	obs_data_set_bool(d, "colon", colon);
	obs_data_set_bool(d, "emotes_7tv", emotes_7tv);
	obs_data_set_bool(d, "emotes_bttv", emotes_bttv);
	obs_data_set_bool(d, "emotes_ffz", emotes_ffz);
	obs_data_set_int(d, "emote_scale", emote_scale);
	obs_data_set_bool(d, "big_emotes", big_emotes);
	obs_data_set_bool(d, "roles", roles);
	obs_data_set_bool(d, "mentions", mentions);
	obs_data_set_int(d, "mention_color", mention_color);
	obs_data_set_bool(d, "highlights", highlights);
	obs_data_set_bool(d, "first", first);
	obs_data_set_bool(d, "replies", replies);
	obs_data_set_bool(d, "me_color", me_color);
	obs_data_set_string(d, "hide_users", hide_users.c_str());
	obs_data_set_string(d, "hide_twitch", hide_twitch.c_str());
	obs_data_set_string(d, "hide_kick", hide_kick.c_str());
	obs_data_set_string(d, "hide_youtube", hide_youtube.c_str());
	obs_data_set_bool(d, "hide_commands", hide_commands);
	obs_data_set_bool(d, "hide_links", hide_links);
	obs_data_set_string(d, "words", words.c_str());
	obs_data_set_string(d, "words_mode", words_mode.c_str());
	obs_data_set_int(d, "max", max);
	obs_data_set_int(d, "fade", fade);
	obs_data_set_string(d, "order", order.c_str());
	obs_data_set_string(d, "align", align.c_str());
	obs_data_set_string(d, "anim", anim.c_str());
	obs_data_set_bool(d, "history", history);
	obs_data_set_bool(d, "automod_hold", automod_hold);
	obs_data_set_bool(d, "activity", activity);
	obs_data_set_string(d, "activity_kinds", activity_kinds.c_str());
}

void ChatLook::set_defaults(obs_data_t *d)
{
	ChatLook L = defaults();
	st::Data tmp = st::data_new();
	L.write(tmp.get());
	for (obs_data_item_t *it = obs_data_first(tmp.get()); it; obs_data_item_next(&it)) {
		const char *k = obs_data_item_get_name(it);
		switch (obs_data_item_gettype(it)) {
		case OBS_DATA_STRING:
			obs_data_set_default_string(d, k, obs_data_item_get_string(it));
			break;
		case OBS_DATA_NUMBER:
			obs_data_set_default_int(d, k, obs_data_item_get_int(it));
			break;
		case OBS_DATA_BOOLEAN:
			obs_data_set_default_bool(d, k, obs_data_item_get_bool(it));
			break;
		default:
			break;
		}
	}
}

std::string ChatLook::json() const
{
	st::Data d = st::data_new();
	write(d.get());
	return obs_data_get_json(d.get());
}

std::string ChatLook::paint_key() const
{
	ChatLook k = *this;
	// (these change which lines show, or how the list moves, not how a line is drawn)
	k.hide_users.clear();
	k.hide_twitch.clear();
	k.hide_kick.clear();
	k.hide_youtube.clear();
	k.hide_commands = k.hide_links = false;
	k.words.clear();
	k.max = k.fade = 0;
	k.order = k.anim = "";
	k.history = k.automod_hold = k.activity = false;
	k.activity_kinds.clear();
	return k.json();
}

// ------------------------------------------------------------------ the shared one

namespace {

std::mutex g_mu;
ChatLook g_look = ChatLook::defaults();
bool g_loaded = false;

std::string path()
{
	return st::shared_config_path("sintools-chat", "look.json");
}

void load_locked()
{
	g_look = ChatLook::defaults();
	std::string p = path();
	st::Data d(p.empty() ? nullptr : obs_data_create_from_json_file_safe(p.c_str(), "bak"));
	if (d)
		if (st::Data l{obs_data_get_obj(d.get(), "look")})
			g_look.read(l.get());
	g_loaded = true;
}

void save_locked()
{
	std::string p = path();
	if (p.empty())
		return;
	st::Data d = st::data_new(), l = st::data_new();
	g_look.write(l.get());
	obs_data_set_obj(d.get(), "look", l.get());
	obs_data_set_int(d.get(), "version", 1);
	if (!obs_data_save_json_safe(d.get(), p.c_str(), "tmp", "bak"))
		st::warn("Sintools Chat: couldn't save %s", p.c_str());
}

} // namespace

ChatLook shared_look()
{
	std::lock_guard<std::mutex> g(g_mu);
	if (!g_loaded)
		load_locked();
	return g_look;
}

std::string shared_look_json()
{
	return shared_look().json();
}

bool patch_shared_look(const std::string &patch)
{
	st::Data p = st::data_json(patch);
	if (!p)
		return false;
	{
		std::lock_guard<std::mutex> g(g_mu);
		if (!g_loaded)
			load_locked();
		ChatLook before = g_look;
		g_look.read(p.get());
		if (g_look == before && st::file_exists(path()))
			return true;
		save_locked();
	}
	broadcast("look_changed", "{}");
	return true;
}

void seed_shared_look(const std::string &patch_json)
{
	if (st::file_exists(path()))
		return;
	st::Data p = st::data_json(patch_json);
	std::lock_guard<std::mutex> g(g_mu);
	g_look = ChatLook::defaults();
	if (p)
		g_look.read(p.get());
	g_loaded = true;
	save_locked();
}

void reload_shared_look()
{
	std::lock_guard<std::mutex> g(g_mu);
	load_locked();
}

} // namespace ov
