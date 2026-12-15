// A pet's side of Sintools Chat (header-only): what OBSPETS' pets ask a chat source, whichever
// plugin draws it. Everything goes through the source's proc "sintools_chat" as JSON, so this
// needs nothing from the engine. Any thread.
//
//   layout                    -> {ok, top, h, seq, hide}   where the messages are: their top in px up
//                                                          from the source's bottom, its height, how
//                                                          many it has shown, the chatters it hides
//   yank {req, id, user, strike}                           a pet is about to rip a line out: find it
//   yank_reply {req}          -> {ready, found, fx, fy, page_w, text, img}
//                                                          where it is (fractions of the source), its
//                                                          text, its picture (base64 PNG)
//   yank_done {req, took}                                  took: the pet has it, so the line goes
//   strike {id, hide}                                      cross one out on this chat only (a test)
//   test_line {user, text, color} -> {id}                  show a made-up line now
//   status                    -> {text}                    what it shows, in words
//   hit {x, y}                -> {found, id, user, login, name, platform, room, text, struck, x, y, w, h}
//                                                          the line at a point (source px from the top
//                                                          left), for a click on it (Sintools' Screen
//                                                          overlay moderates from it)
#pragma once

#include <obs.h>
#include <callback/calldata.h>
#include <callback/proc.h>

#include <cstring>
#include <string>

namespace ov::pet_link {

inline bool is_chat(obs_source_t *s)
{
	const char *id = s ? obs_source_get_unversioned_id(s) : nullptr;
	return id && (strcmp(id, "sintools_chat") == 0 || strcmp(id, "obspet_chat") == 0 || strcmp(id, "sindruid_chat") == 0);
}

// "" if it isn't a Sintools Chat
inline std::string call(obs_source_t *s, const char *what, const std::string &args = "{}")
{
	if (!s)
		return "";
	proc_handler_t *ph = obs_source_get_proc_handler(s);
	if (!ph)
		return "";
	calldata_t cd;
	calldata_init(&cd);
	calldata_set_string(&cd, "call", what);
	calldata_set_string(&cd, "args", args.c_str());
	std::string out;
	if (proc_handler_call(ph, "sintools_chat", &cd)) {
		const char *r = calldata_string(&cd, "result");
		out = r ? r : "";
		if (out.empty())
			out = "{}";
	}
	calldata_free(&cd);
	return out;
}

} // namespace ov::pet_link
