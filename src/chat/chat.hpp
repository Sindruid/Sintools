// The Chat+ dock: Twitch and Kick chat in OBS, native Qt (panel.hpp; no browser). This file gives it
// its life in OBS: made at module load, started once OBS has loaded, told when the settings or the
// sign-ins change, and stopped in two steps when OBS closes (chat_exit stops everything without
// waiting; chat_unload, after the sign-in's worker stopped, waits for Chat+'s threads).
//
// The page it replaced (data/chat/index.html) and its routes (chat_page, chat_api: /chat/...) are
// still here, unused by the dock.
#pragma once

namespace st {

void chat_dock_create(); // module load, UI thread: the dock (Docks → Sintools → Chat+), empty for now
void chat_loaded();      // OBS finished loading, UI thread: Chat+ connects to the chats
void chat_exit();        // OBS is closing, UI thread: Chat+ stops (twice is fine)
void chat_unload();      // module unload, after the sign-in's worker stopped: waits for Chat+'s threads

void chat_notify_settings(); // any thread: Chat+'s settings changed
void chat_account_changed(); // any thread: a sign-in may have changed (Chat+ starts over if it did)

bool chat_has_browser();  // any thread: the dock can show chat (always, now; the settings page asks)
bool chat_dock_visible(); // any thread
void chat_dock_show();    // any thread: opens the dock and brings it to the front

} // namespace st
