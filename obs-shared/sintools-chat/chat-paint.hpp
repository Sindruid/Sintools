// Sintools Chat's messages, each drawn once with Qt on OBS's UI thread (the emote cache, cp::images,
// lives there). What comes out is premultiplied ARGB, which the graphics thread uploads as it is
// and draws with premultiplied blending.
#pragma once

#include "feed.hpp"
#include "kit.hpp"
#include "look.hpp"
#include "msg.hpp"

#include <QImage>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>
#include <optional>
#include <vector>

namespace ov {

// One message, ready to draw: its pieces with every picture's URL.
struct ChatParts {
	struct Part {
		QString text;  // text, or the emote's name
		QString emote; // image URL, "" for text
	};
	QString platform; // twitch | kick | youtube | test
	QString id, user, login, name, color; // user: the chatter's id ("k..." Kick, "y..." YouTube); color "#rrggbb" or ""
	QString room;                         // the channel's id (its room-id: "k..." on Kick), "" if not known
	bool action = false, host = false, mod = false, vip = false, sub = false;
	bool highlight = false, first = false, mention = false, big = false;
	QStringList badges; // picture URLs ("svg:..." too)
	QStringList tags;   // little labels before the name: "first chat", a Super Chat's amount
	bool want_pronoun = false;
	QString reply_name, reply_body;
	QVector<Part> parts;
	qint64 ts = 0; // ms since the epoch, when it was sent
	// what happened to it on stream
	bool struck = false;   // Auto mod deleted it: crossed out, waiting for a pet
	bool redacted = false; // ... and its text is a bar (nobody can read it)
	bool role() const { return host || mod || vip; }
	QString plain(int max_chars = 0) const; // the text, emotes as their names
};

// What a chat compares messages with: the channels it shows (a message that names one is a mention)
struct Mine {
	QStringList logins; // lowercase
	QRegularExpression mention;
	void set(const QStringList &logins);
};

// The filters and the look: a chat message -> what to draw, or nothing (hidden).
struct Filter {
	QSet<QString> hide_users;                           // every platform
	QSet<QString> hide_twitch, hide_kick, hide_youtube; // that platform only
	// platform: the message's ("twitch", "kick", "youtube"; "test", the made-up chat, counts as Twitch)
	bool hides(const QString &platform, const QString &login, const QString &name) const;
	QRegularExpression words;
	bool mask = false;
	void set(const ChatLook &L);
};
std::optional<ChatParts> chat_parts(const cp::Msg &m, const Room &room, const ChatLook &L, const Filter &f,
				    const Mine &mine);

// True once every picture of `p` has loaded or failed, and its pronouns are known (asks for what
// isn't asked for yet).
bool chat_ready(const ChatParts &p, const ChatLook &L);

struct ChatLine {
	QImage img; // the message, its box, shadow and marks
	int ox = 0, oy = 0; // where the message's box starts in img
	int bw = 0, bh = 0; // the box
	struct Piece { // a moving emote, drawn over img
		int x, y, w, h;
		std::shared_ptr<const Anim> anim;
	};
	std::vector<Piece> pieces;
};

struct PaintOpts {
	bool one_line = false; // no wrapping (the strip a pet flings)
	int max_chars = 0;     // the text cut to this, an emote counting as 2 (0: all of it)
	bool no_reply = false, no_head_extras = false; // no reply line; no badges, labels or pronouns
};
// `width`: the source's width (the message wraps inside it)
std::shared_ptr<ChatLine> paint_chat(const ChatParts &p, const ChatLook &L, int width, const PaintOpts &o = {});

// the side margin and the space between messages, in px, as each look draws them
int chat_side(const ChatLook &L);
int chat_gap(const ChatLook &L);
int chat_edge(const ChatLook &L); // space above the top and below the bottom message

// The panel behind every message (bg "panel"): a rounded box, drawn in nine pieces
QImage panel_tile(const ChatLook &L, int &corner);

} // namespace ov
