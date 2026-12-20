// Waiting for OBSPETS' Auto mod before Sintools makes a sound about a message: the chat sound (Chat
// → Chat Sound → Wait for OBSPETS Auto Mod) and text-to-speech (Alerts → Text-to-Speech → Wait for
// OBSPETS Auto Mod).
//
// - OBSPETS checks every line of its signed-in channels' chats, and tells both plugins which lines
//   it left ("checked") and which it deleted ("strike"). Those are the broadcasts Sintools Chat's
//   "Hold Messages for OBSPETS Auto Mod" waits for (obs-shared/sintools-chat/account.hpp).
// - Text Auto mod never sees in chat, such as a resub's or a tip's message, is asked about with
//   OBSPETS' "automod_check" question (OBSPETS after 1.0.0). OBSPETS checks it with the next
//   chat lines and never deletes anything for it.
// - All of it only while Auto mod is running. When it isn't, or OBSPETS is older or not installed,
//   nothing waits.
#pragma once

#include <QString>

#include <functional>

namespace am {

enum class Verdict {
	Left,     // Auto mod checked it and left it
	Deleted,  // Auto mod deleted it (or would have, for text that isn't in chat)
	NoAnswer, // no answer in time (wait_s())
};

void load();   // module load: listens for the verdicts
void unload(); // module unload (UI thread)

// Whether Auto mod is checking the chat of `channel` on `platform` ("twitch" | "kick" | "youtube";
// the channel doesn't matter for YouTube) right now. UI thread.
bool checks(const QString &platform, const QString &channel);

// Auto mod's verdict on the chat message `id`. `done` runs once, on the UI thread, never inside this
// call. A verdict that came before this call counts.
void wait(const QString &id, std::function<void(Verdict)> done);

// Asks Auto mod about text it never saw in chat (`platform` "" when it came from none, like a tip).
// false: it can't be asked (Auto mod isn't running, or OBSPETS is older or not installed), and `done`
// never runs. UI thread.
bool check_text(const QString &platform, const QString &user, const QString &text, std::function<void(Verdict)> done);

int wait_s(); // the longest a wait lasts: a little over the time between two of Auto mod's checks

} // namespace am
