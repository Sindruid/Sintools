// Text-to-Speech → Read Chat Messages → Skip Chat Spam: what keeps a chat that's read out from being
// annoying. Each rule has its own setting, and the master one off reads every message as it is.
// The text rules are plain functions; Memory is what was read lately (UI thread).
#pragma once

#include <QHash>
#include <QString>

#include <cstdint>

namespace st::spam {

struct Rules {
	bool on = true;      // ttsSpam: off = every message, as it is
	bool emotes = true;  // ttsSpamEmotes: emotes aren't read (a message of only emotes isn't either)
	bool repeats = true; // ttsSpamRepeats: "lol lol lol lol lol" -> "lol lol lol", "noooooo" -> "nooo"
	bool junk = true;    // ttsSpamJunk: a message with no words ("????", "1111", only emoji) isn't read
	int same_s = 60;     // ttsSpamSame: the same message again within this many s isn't read (0 = off)
	int cooldown_s = 0;  // ttsSpamCooldown: one message per chatter every this many s (0 = off)
};

// A run of the same letter, the same few letters, or the same few words, cut to `keep` of it:
// "noooooo" -> "nooo", "hahahahaha" -> "hahaha", "lol lol lol lol" -> "lol lol lol",
// "😂😂😂😂😂" -> "😂😂😂". Numbers stay as they are ("1000000").
QString shorten(const QString &text, int keep = 3);

// No letters at all: symbols, numbers or emoji ("????", "1111", "😂😂", "<3"). A short number answer
// isn't junk: "7", "100", "10/10", "2+2" (at most 8 characters, no number over 3 digits).
bool no_words(const QString &text);

// Without exclamation marks, which some voices trip over (ttsNoExclaim; alerts too, not only chat): one
// that ends something becomes a full stop, so the pause stays ("Hey!!! You" -> "Hey. You",
// "what!?" -> "what?"); any other just goes ("!discord" -> "discord", "!!!" -> "").
QString no_exclaim(const QString &text);

// What makes two messages "the same": not case, spaces, punctuation or how much is repeated
// ("LOL!!", "lol", "lol lol lol" are one)
QString same_key(const QString &text);

// What was read out lately, for the two rules with a time
class Memory {
public:
	// nullptr: read it out (and it's remembered as read); else why not, for OBS's log
	const char *check(const QString &who, const QString &key, int64_t now_ms, const Rules &r);
	void clear()
	{
		said.clear();
		by.clear();
	}

private:
	QHash<QString, int64_t> said; // same_key -> when it was last read out
	QHash<QString, int64_t> by;   // chatter -> when one of theirs was last read out
	int64_t swept = 0;
};

} // namespace st::spam
