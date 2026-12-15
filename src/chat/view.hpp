// The chat list, drawn by hand: each line is laid out once per width (word wrap, emotes inline) and
// only the lines in view are painted. Like the page it replaces: follows the newest line, holds
// still when scrolled up (or with the pointer on it, a setting, or Shift held), and keeps at most
// `max` lines (4x while held).
#pragma once

#include <QAbstractScrollArea>
#include <QColor>
#include <QString>
#include <QVector>

#include <deque>
#include <functional>
#include <memory>

class QPushButton;

namespace cp {

namespace color {
const QColor BG(0x18, 0x18, 0x1b), HOVER(0x26, 0x26, 0x2c), SEL(0x33, 0x33, 0x3b), ALT(0x1d, 0x1d, 0x21),
	CARD(0x1f, 0x1f, 0x23), LINE(0x35, 0x35, 0x3b), BTN(0x2f, 0x2f, 0x35), TEXT(0xef, 0xef, 0xf1),
	MUTED(0xad, 0xad, 0xb8), FAINT(0x6e, 0x6e, 0x78), ACCENT(0xa9, 0x70, 0xff), BAD(0xeb, 0x04, 0x00),
	GOOD(0x00, 0xc2, 0x6f), LINK(0xbf, 0x94, 0xff);
}

enum Font : uint8_t {
	F_BODY,   // 13px
	F_NAME,   // 13px bold
	F_TS,     // 12px, muted, tabular
	F_LAB,    // 11px semi-bold (labels above a line)
	F_REPLY,  // 12px
	F_AT,     // 13px semi-bold (an @name)
	F_BOLD,   // 13px bold (cheer amounts, notices)
	F_EK,     // 10px bold capitals (the activity feed's kind)
	F_EV,     // 12px (activity feed text)
	F_AMT,    // 12px semi-bold
	F_ITALIC, // 13px italic (/me)
	F_COUNT
};

struct Run {
	enum Kind : uint8_t { Text, Img, Link, At };
	Kind kind = Text;
	Font font = F_BODY;
	QString text; // Text/Link/At: what's shown; Img: its name (the tooltip)
	QString url;  // Img: the image; Link: where it goes; At: the login
	QColor color; // invalid: the line's text color
	int h = 0;    // Img: drawn height (px at text size 13)
	bool round = false;   // Img: a circle (avatars)
	bool body = false;    // part of the message itself (struck through when deleted)
	int gap = 0;          // space after it, px
	bool keep = false;    // Text: never broken at spaces (names)
};

struct Item; // (a laid-out piece, view.cpp)

struct Line {
	enum Kind : uint8_t { Chat, Sys, Ev, Held };
	Kind kind = Chat;
	QString platform = "twitch", id, uid, login, held_id, months;
	QColor edge;   // the bar on the left (invalid: none)
	int edge_w = 0;
	QColor bg;     // invalid: none
	QColor text_color = color::TEXT;
	bool del = false, alt = false, clickable = true, fx = false; // fx: a message effect (a gradient)
	struct Label {
		QString text;
		QColor color;
		bool act = false; // the activity feed's (hidden while it's off)
	};
	QVector<Label> labels;   // small lines above it
	QVector<Run> notice;     // a bold line above it (subs, raids, announcements)
	QString reply;           // "↪ Replying to @x: ..." (one line, cut short)
	QVector<Run> runs;       // time, marks, badges, name, the message
	QString name;            // shown name (the card's), and its color
	QColor name_color;
	QString del_by;          // "Deleted by x" (tooltip)
	int held_state = 0;      // AutoMod: 0 waiting, 1 asking, 2 decided
	QString held_note;       // AutoMod: what the label says
	bool note_wrap = true;
	qint64 seq = 0;          // (the view's)

	// layout cache (the view's)
	int lw = -1, h = 0;
	bool img_wait = false; // laid out with an image still loading (a square for now)
	std::shared_ptr<std::vector<Item>> items;
};
using LineP = std::shared_ptr<Line>;

// Lays runs out from (x, y) within width w; -> the height. zoom: text size / 13.
int layout_runs(const QVector<Run> &runs, int x, int y, int w, qreal zoom, std::vector<Item> &out, int line_h = 20);
void paint_items(class QPainter &p, const std::vector<Item> &items, const QVector<Run> &runs, const Line *line,
		 qreal zoom, qreal dpr, qint64 now, int *next_frame_ms);
const class QFont &font_of(Font f, qreal zoom);

class ChatView : public QAbstractScrollArea {
public:
	explicit ChatView(QWidget *parent);
	~ChatView() override;

	void add(LineP l);                 // shows up within a frame
	void clear();                      // every line gone (Chat+ starts over)
	void changed(const Line *l = nullptr); // a line's look changed (struck through, decided, ...)
	void relayout();                   // sizes changed (the text size)
	void images_loaded();              // images came in: the lines that were waiting for one
	void set_zoom(qreal z);
	void set_max(int n);
	void set_alternate(bool on);
	void set_hide_deleted(bool on);
	void set_hover_pause(bool on);
	void set_scroll_speed(double s);
	void set_only(const QString &uid); // "" = everyone
	void set_held(bool held);          // a sheet is open: chat holds still
	void set_activity(bool on);        // the activity feed's lines and labels shown
	bool following() const;
	void to_bottom();
	void set_selected(const Line *l);
	void set_quick_enabled(std::function<bool(const Line &, int which)> enabled);

	// every line still here, oldest first
	const std::deque<LineP> &lines() const;
	template<class F> void for_each(F f)
	{
		for (auto &l : all)
			f(*l);
		for (auto &l : pending)
			f(*l);
	}

	// what the user did (UI thread)
	std::function<void(const LineP &)> on_line;                  // clicked a line
	std::function<void(const QString &login, const LineP &)> on_at; // clicked an @name
	std::function<void(const QString &url)> on_link;
	std::function<void(const LineP &, bool allow)> on_held;      // AutoMod's Allow / Deny
	std::function<void(const LineP &, int which)> on_quick;      // Shift: 0 delete, 1 10m, 2 reply
	std::function<void(const LineP &, const QPoint &global)> on_menu; // right-click

	struct Impl;

protected:
	void paintEvent(QPaintEvent *) override;
	void resizeEvent(QResizeEvent *) override;
	void scrollContentsBy(int dx, int dy) override;
	void mouseMoveEvent(QMouseEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;
	void leaveEvent(QEvent *) override;
	void enterEvent(QEnterEvent *) override;
	void wheelEvent(QWheelEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void keyReleaseEvent(QKeyEvent *) override;
	void focusOutEvent(QFocusEvent *) override;
	bool viewportEvent(QEvent *) override;

private:
	Impl *d;
	std::deque<LineP> all, pending;
};

// A few runs drawn the same way, wrapping to the widget's width (the viewer card's quote and history).
class RunsLabel : public QWidget {
public:
	explicit RunsLabel(QWidget *parent);
	~RunsLabel() override;
	void set(QVector<Run> runs, bool struck = false);
	void images_loaded(); // images came in: laid out and drawn again
	bool empty() const { return runs.isEmpty(); }
	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int w) const override;
	QSize sizeHint() const override;
	QSize minimumSizeHint() const override;
	std::function<void(const QString &login)> on_at;
	std::function<void(const QString &url)> on_link;

protected:
	void paintEvent(QPaintEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;
	void mouseMoveEvent(QMouseEvent *) override;

private:
	QVector<Run> runs;
	Line look;
	mutable int last_w = -1, last_h = 0;
	mutable std::vector<Item> items;
	int pad = 0;
};

} // namespace cp
