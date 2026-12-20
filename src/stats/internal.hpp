// Sintools Stats' own parts (see stats.hpp): the settings, the numbers, the painter.
#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cstdint>

namespace stats {

enum Pf { TW = 0, KK = 1, YT = 2, PF_COUNT = 3 };
extern const char *PF_IDS[PF_COUNT]; // twitch, kick, youtube

// What it can show, in the order it shows them
enum Stat { VIEWERS, PEAK, UPTIME, FOLLOWERS, FOLLOWS, SUBS, BITS, RAIDS, TIPS, MESSAGES, CHATTERS, STAT_COUNT };
struct StatInfo {
	const char *id, *label, *short_label;
	bool pf[PF_COUNT]; // which platforms have it
};
extern const StatInfo STATS[STAT_COUNT];

struct Cfg {
	// where
	bool stream = true;  // Sintools Stats sources draw it
	bool screen = false; // the window over your game
	// what
	QStringList stats = {"viewers", "uptime", "follows", "subs"};
	QString split = "total";  // total (all added up) | each (a line per platform) | both
	bool pf_on[PF_COUNT] = {true, true, true};
	bool live_only = true;    // each platform's line only while it's live
	QString offline = "dim";  // show | dim | hide (nothing is live)
	bool test = false;        // made-up numbers (to place and design it)
	// look
	QString layout = "row";   // row | column | cards
	int cols = 0;             // cards per row (0: as many as fit in 4)
	QString theme = "ink";    // ink | glass | clean | custom
	QString font = "Segoe UI";
	bool bold = true;
	int size = 26;            // the numbers' px
	bool labels = true, icons = true, marks = true; // the stats' names, their pictures, the platforms' logos
	bool compact = true;      // 12.3K
	bool seconds = false;     // live for 1:23:45 (else 1h 23m)
	QString title;            // a line above it all ("" none)
	QColor text = QColor("#f4f4f5"), label = QColor("#a1a1aa"), accent = QColor("#e24b1a"), bg = QColor("#0b0b0b");
	int bg_a = 80;            // %
	QString bg_kind = "panel"; // none | panel | cards (custom: a panel behind it all, or one per stat)
	int radius = 10, padding = 14, gap = 18;
	bool shadow = true;
	bool color_icons = true;  // each stat's picture in its own color (else the accent)
	// the window on your screen
	int win_scale = 100;      // %
	int win_opacity = 100;    // %
	bool win_hide_capture = true;
	int win_x = -1, win_y = -1; // physical px on the virtual desktop (-1: the main screen's top right)
	bool win_locked = true;

	QJsonObject to_json() const;
	void read(const QJsonObject &o); // keys it has, checked
	bool has(int stat) const;
};

// The numbers now (Stat x platform; -1: not known)
struct Snap {
	double v[STAT_COUNT][PF_COUNT];
	bool live[PF_COUNT] = {};
	bool known[PF_COUNT] = {}; // set up: signed in, or a channel to look at
	double total[STAT_COUNT]; // all added up (-1: none known)
	Snap();
	bool any_live() const { return live[TW] || live[KK] || live[YT]; }
};
Snap demo_snap(); // made-up numbers

// The panel, `scale` times as big. Null: nothing to show.
QImage paint(const Cfg &c, const Snap &s, double scale = 1.0);
// what paint() would draw (when it changes, it's drawn again)
QString paint_key(const Cfg &c, const Snap &s);

} // namespace stats
