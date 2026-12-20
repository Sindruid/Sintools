// The Chat+ dock's widgets: the strips on top, the chat list, the box to type in, and the viewer
// card, gear menu, command hint and status line laid over the list. What they do is the
// Session's (session.cpp, session_ui.cpp); a new Session starts when the settings or sign-ins change.
#include "panel_impl.hpp"
#include "async.hpp"
#include "images.hpp"
#include "icons.hpp"
#include "screen/screen.hpp"
#include "settings.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMenu>
#include <QScrollArea>
#include <QShortcut>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

namespace cp {

namespace {

const char *STYLE = R"(
#sintoolsChatPlus { background: #18181b; }
#sintoolsChatPlus QWidget { color: #efeff1; }
#sintoolsChatPlus QPushButton { color: #efeff1; background: #2f2f35; border: 0; border-radius: 4px; min-height: 26px;
  max-height: 26px; padding: 0 8px; }
#sintoolsChatPlus QPushButton:hover:!disabled { background: #3a3a42; }
#sintoolsChatPlus QPushButton:disabled { color: #6e6e78; }
#sintoolsChatPlus QPushButton[on="true"] { background: #a970ff; color: #000; }
#sintoolsChatPlus QPushButton[armed="true"] { background: #eb0400; }
#sintoolsChatPlus QPushButton#x { background: transparent; color: #adadb8; font-size: 16px; min-width: 26px; max-width: 26px; padding: 0; }
#sintoolsChatPlus QPushButton#x:hover { background: #2f2f35; color: #efeff1; }
#sintoolsChatPlus QPushButton#small { min-height: 22px; max-height: 22px; }
#sintoolsChatPlus QPushButton#gear, #sintoolsChatPlus QPushButton#target { background: transparent; min-height: 29px;
  max-height: 29px; padding: 0 6px; }
#sintoolsChatPlus QPushButton#gear { min-width: 29px; max-width: 29px; padding: 0; }
#sintoolsChatPlus QPushButton#gear:hover, #sintoolsChatPlus QPushButton#gear[open="true"],
#sintoolsChatPlus QPushButton#target:hover { background: #2f2f35; }
#sintoolsChatPlus QPushButton#replyx { background: transparent; color: #adadb8; min-height: 18px; max-height: 18px;
  min-width: 18px; max-width: 18px; padding: 0; }
#sintoolsChatPlus QLineEdit { background: #2a2a2f; color: #efeff1; border: 2px solid transparent; border-radius: 4px;
  padding: 0 7px; min-height: 25px; selection-background-color: #a970ff; }
#sintoolsChatPlus QLineEdit:hover { border-color: #46464d; }
#sintoolsChatPlus QLineEdit:focus { border-color: #a970ff; background: #000; }
#sintoolsChatPlus QLineEdit[bad="true"] { border-color: #eb0400; }
#sintoolsChatPlus QLineEdit:disabled { color: #6e6e78; }
#sintoolsChatPlus QLineEdit#warn:focus { border-color: #ff9d00; }
#sintoolsChatPlus QPushButton#warnsend { background: #8a5600; }
#sintoolsChatPlus QLabel#live { background: #1f1f23; border-bottom: 1px solid #2a2a30; color: #adadb8; font-size: 12px; padding: 2px 10px; }
#sintoolsChatPlus QLabel#modes { background: #26262c; color: #adadb8; font-size: 12px; padding: 2px 10px; }
#sintoolsChatPlus QWidget#only { background: #2a2140; }
#sintoolsChatPlus QLabel#onlytext { font-size: 12px; }
#sintoolsChatPlus QLabel#status { background: #3a1d1d; color: #ffb4b4; font-size: 12px; padding: 2px 10px; }
#sintoolsChatPlus QFrame#sheet { background: #1f1f23; border: 0; border-top: 1px solid #35353b; }
#sintoolsChatPlus QFrame#sheet QWidget#sheetbody { background: #1f1f23; }
#sintoolsChatPlus QScrollArea { background: transparent; border: 0; }
#sintoolsChatPlus QScrollBar:vertical { background: transparent; width: 6px; margin: 0; }
#sintoolsChatPlus QScrollBar::handle:vertical { background: #3a3a40; border-radius: 3px; min-height: 20px; }
#sintoolsChatPlus QScrollBar::add-line, #sintoolsChatPlus QScrollBar::sub-line { height: 0; }
#sintoolsChatPlus QScrollBar::add-page, #sintoolsChatPlus QScrollBar::sub-page { background: transparent; }
#sintoolsChatPlus QLabel#t { color: #adadb8; font-size: 12px; }
#sintoolsChatPlus QLabel#info { color: #adadb8; font-size: 12px; }
#sintoolsChatPlus QLabel#say { color: #adadb8; font-size: 12px; }
#sintoolsChatPlus QLabel#say[bad="true"] { color: #ff8080; }
#sintoolsChatPlus QLabel#menusay { color: #ff8080; font-size: 12px; }
#sintoolsChatPlus QLabel#sndnote { color: #ffb347; font-size: 12px; }
#sintoolsChatPlus QLabel#pct { color: #adadb8; font-size: 12px; }
#sintoolsChatPlus QFrame#quote { background: #18181b; border-radius: 4px; }
#sintoolsChatPlus QWidget#hist { border-top: 1px solid #35353b; }
#sintoolsChatPlus QFrame#hint { background: #1f1f23; border: 1px solid #35353b; border-radius: 5px; }
#sintoolsChatPlus QLabel#hintRow { color: #adadb8; font-size: 12px; padding: 2px 8px; }
#sintoolsChatPlus QLabel#hintRow:hover, #sintoolsChatPlus QLabel#hintRow[on="true"] { background: #2f2f35; }
#sintoolsChatPlus QLabel#replytext { color: #adadb8; font-size: 12px; }
#sintoolsChatPlus QLabel#muted { color: #adadb8; }
#sintoolsChatPlus QLabel#wait { color: #ffb347; }
#sintoolsChatPlus QSlider::groove:horizontal { height: 4px; background: #3a3a42; border-radius: 2px; }
#sintoolsChatPlus QSlider::sub-page:horizontal { background: #a970ff; border-radius: 2px; }
#sintoolsChatPlus QSlider::handle:horizontal { background: #efeff1; width: 12px; margin: -5px 0; border-radius: 6px; }
)";

using st::icons::GEAR_SVG;

// a label that does something when clicked (the modes strip)
class ClickLabel : public QLabel {
public:
	using QLabel::QLabel;
	std::function<void()> on_click;

protected:
	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && on_click)
			on_click();
	}
};

QPushButton *button(QWidget *parent, const QString &text, const char *name = nullptr, const QString &tip = {})
{
	auto *b = new QPushButton(text, parent);
	if (name)
		b->setObjectName(name);
	if (!tip.isEmpty())
		b->setToolTip(tip);
	b->setCursor(Qt::PointingHandCursor);
	b->setFocusPolicy(Qt::NoFocus);
	return b;
}

QLabel *label(QWidget *parent, const QString &text, const char *name = nullptr)
{
	auto *l = new QLabel(text, parent);
	if (name)
		l->setObjectName(name);
	l->setWordWrap(true);
	return l;
}

QHBoxLayout *row(QVBoxLayout *into, int top = 4)
{
	auto *r = new QHBoxLayout;
	r->setSpacing(4);
	r->setContentsMargins(0, top, 0, 0);
	into->addLayout(r);
	return r;
}

// a sheet over the list: a frame holding a scroll area holding the body
QFrame *sheet(QWidget *parent, QScrollArea *&scroll, QVBoxLayout *&body)
{
	auto *f = new QFrame(parent);
	f->setObjectName("sheet");
	auto *fl = new QVBoxLayout(f);
	fl->setContentsMargins(0, 1, 0, 0);
	scroll = new QScrollArea(f);
	scroll->setWidgetResizable(true);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *w = new QWidget;
	w->setObjectName("sheetbody");
	body = new QVBoxLayout(w);
	body->setContentsMargins(10, 8, 10, 10);
	body->setSpacing(0);
	scroll->setWidget(w);
	fl->addWidget(scroll);
	f->hide();
	return f;
}

int wanted_height(QScrollArea *s, int w)
{
	QLayout *l = s->widget()->layout();
	return (l->hasHeightForWidth() ? l->totalHeightForWidth(w) : l->totalSizeHint().height()) + 1;
}

QString plain(const QVector<Run> &runs) // a line's message, as text
{
	QString out;
	for (const Run &r : runs)
		if (r.body)
			out += r.text;
	return out.trimmed();
}

} // namespace

void set_on(QPushButton *b, bool on)
{
	if (b->property("on").toBool() == on)
		return;
	b->setProperty("on", on);
	b->style()->unpolish(b);
	b->style()->polish(b);
}

void clear_layout(QLayout *l)
{
	while (QLayoutItem *it = l->takeAt(0)) {
		if (QWidget *x = it->widget()) {
			x->hide();
			x->deleteLater();
		}
		delete it;
	}
}

// ------------------------------------------------------------------ the box to type in

bool SayBox::event(QEvent *e)
{
	if (e->type() == QEvent::KeyPress && on_key && on_key(static_cast<QKeyEvent *>(e)))
		return true;
	return QLineEdit::event(e);
}

void SayBox::focusInEvent(QFocusEvent *e)
{
	QLineEdit::focusInEvent(e);
	if (on_focus)
		on_focus(true);
}

void SayBox::focusOutEvent(QFocusEvent *e)
{
	QLineEdit::focusOutEvent(e);
	if (on_focus)
		on_focus(false);
}

// ------------------------------------------------------------------ building

void Panel::Impl::build()
{
	w->setObjectName("sintoolsChatPlus");
	w->setAttribute(Qt::WA_StyledBackground);
	w->setFocusPolicy(Qt::ClickFocus); // (Escape closes what's open)
	w->setStyleSheet(STYLE);
	QFont f = w->font();
	f.setPixelSize(13);
	w->setFont(f);
	auto S_ = [this] { return s; }; // (the session now, or none)

	auto *v = new QVBoxLayout(w);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(0);

	status = label(w, "", "status");
	status->setAlignment(Qt::AlignCenter);
	status->hide();
	v->addWidget(status);

	live = label(w, "", "live");
	live->setWordWrap(false);
	live->setTextFormat(Qt::RichText);
	live->hide();
	v->addWidget(live);

	auto *ml = new ClickLabel(w);
	ml->setObjectName("modes");
	ml->setTextFormat(Qt::RichText);
	ml->setToolTip("Chat modes (click to change)");
	ml->setCursor(Qt::PointingHandCursor);
	ml->on_click = [S_] {
		if (auto s = S_())
			s->open_menu();
	};
	ml->hide();
	modes = ml;
	v->addWidget(modes);

	only_bar = new QWidget(w);
	only_bar->setObjectName("only");
	only_bar->setAttribute(Qt::WA_StyledBackground);
	{
		auto *h = new QHBoxLayout(only_bar);
		h->setContentsMargins(10, 3, 6, 3);
		h->setSpacing(6);
		only_text = label(only_bar, "", "onlytext");
		only_text->setWordWrap(false);
		only_text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		only_pop = button(only_bar, "Pop out ↗", "small",
				  "Twitch's viewer card, with their whole message history (opens in your browser)");
		only_x = button(only_bar, "×", "x", "Show everyone (Esc)");
		h->addWidget(only_text, 1);
		h->addWidget(only_pop);
		h->addWidget(only_x);
		QObject::connect(only_x, &QPushButton::clicked, w, [S_] {
			if (auto s = S_())
				s->show_only(nullptr);
		});
		QObject::connect(only_pop, &QPushButton::clicked, w, [S_] {
			if (auto s = S_(); s && s->only_line)
				s->pop_out(*s->only_line);
		});
	}
	only_bar->hide();
	v->addWidget(only_bar);

	view = new ChatView(w);
	v->addWidget(view, 1);

	// nothing to show: no sign-in and no channel picked
	welcome = new QWidget(w);
	{
		auto *wl = new QVBoxLayout(welcome);
		wl->setContentsMargins(18, 18, 18, 18);
		wl->setSpacing(8);
		wl->addStretch(1);
		auto *t = label(welcome, "<b style=\"font-size:16px\">Chat+</b>");
		t->setAlignment(Qt::AlignCenter);
		wl->addWidget(t);
		auto *p = label(welcome,
				"Sign in to see your chat here, with moderation and the activity feed. Or pick any channel in the settings.",
				"muted");
		p->setAlignment(Qt::AlignCenter);
		wl->addWidget(p);
		auto *r1 = new QHBoxLayout;
		r1->setSpacing(6);
		r1->addStretch(1);
		auto *tw = button(welcome, "Sign in with Twitch"), *kk = button(welcome, "Sign in with Kick"),
		     *yt = button(welcome, "Sign in with YouTube");
		r1->addWidget(tw);
		r1->addWidget(kk);
		r1->addWidget(yt);
		r1->addStretch(1);
		wl->addLayout(r1);
		auto *r2 = new QHBoxLayout;
		r2->addStretch(1);
		auto *set = button(welcome, "Settings ↗");
		r2->addWidget(set);
		r2->addStretch(1);
		wl->addLayout(r2);
		welcome_wait = label(welcome, "Finish signing in with your browser. Chat+ opens by itself once you have.", "wait");
		welcome_wait->setAlignment(Qt::AlignCenter);
		welcome_wait->hide();
		wl->addWidget(welcome_wait);
		wl->addStretch(1);
		auto sign_in = [this](int pf) {
			si::Service::get().sign_in(pf);
			welcome_wait->show();
		};
		QObject::connect(tw, &QPushButton::clicked, w, [sign_in] { sign_in(si::TWITCH); });
		QObject::connect(kk, &QPushButton::clicked, w, [sign_in] { sign_in(si::KICK); });
		QObject::connect(yt, &QPushButton::clicked, w, [sign_in] { sign_in(si::YOUTUBE); });
		QObject::connect(set, &QPushButton::clicked, w, [] { st::open_settings("chat"); });
	}
	welcome->hide();
	v->addWidget(welcome, 1);

	// the bar: replying to, then the gear, where it goes, and the box
	bar = new QWidget(w);
	{
		auto *bl = new QVBoxLayout(bar);
		bl->setContentsMargins(6, 5, 6, 6);
		bl->setSpacing(2);
		replying = new QWidget(bar);
		auto *rl = new QHBoxLayout(replying);
		rl->setContentsMargins(4, 0, 4, 0);
		rl->setSpacing(6);
		reply_text = label(replying, "", "replytext");
		reply_text->setWordWrap(false);
		reply_text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		reply_x = button(replying, "×", "replyx", "Cancel reply (Esc)");
		rl->addWidget(reply_text, 1);
		rl->addWidget(reply_x);
		replying->hide();
		bl->addWidget(replying);
		auto *in = new QHBoxLayout;
		in->setSpacing(4);
		gear = button(bar, "", "gear", "Settings: chat modes, activity feed, chat sound, all settings");
		if (const Img *g = images::find(QString("svg:") + GEAR_SVG, 16, w->devicePixelRatioF()); g && !g->frames.isEmpty()) {
			QPixmap pm = QPixmap::fromImage(g->frames[0]);
			pm.setDevicePixelRatio(g->dpr);
			gear->setIcon(QIcon(pm));
			gear->setIconSize(QSize(16, 16));
		} else {
			gear->setText("⚙");
		}
		target = button(bar, "", "target", "Where messages go (click to change)");
		target->hide();
		say = new SayBox(bar);
		say->setMaxLength(500);
		say->setPlaceholderText("Send a message");
		say->setToolTip("Tab completes names and emotes; / for commands");
		in->addWidget(gear);
		in->addWidget(target);
		in->addWidget(say, 1);
		bl->addLayout(in);
		QObject::connect(reply_x, &QPushButton::clicked, w, [S_] {
			if (auto s = S_())
				s->reply_to(nullptr);
		});
		QObject::connect(gear, &QPushButton::clicked, w, [this, S_] {
			if (auto s = S_())
				menu.sheet->isVisible() ? s->close_menu() : s->open_menu();
		});
		QObject::connect(target, &QPushButton::clicked, w, [S_] {
			if (auto s = S_())
				s->target_click();
		});
		say->on_key = [this, S_](QKeyEvent *e) {
			auto s = S_();
			if (!s)
				return false;
			if (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Backtab) {
				if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
					return false;
				s->complete(e->key() == Qt::Key_Backtab || (e->modifiers() & Qt::ShiftModifier));
				return true;
			}
			if (e->key() == Qt::Key_Up && say->text().isEmpty() && !s->last.isEmpty()) {
				say->setText(s->last);
				s->paint_hint();
				return true;
			}
			if (e->key() == Qt::Key_Escape) {
				say->clearFocus();
				return true;
			}
			if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)) {
				s->enter();
				return true;
			}
			return false;
		};
		say->on_focus = [this, S_](bool in) {
			auto s = S_();
			if (!s)
				return;
			if (!in) {
				s->comp.reset();
				hint->hide();
			} else {
				s->paint_hint();
			}
		};
		QObject::connect(say, &QLineEdit::textEdited, w, [S_] {
			if (auto s = S_()) {
				s->comp.reset();
				s->paint_hint();
			}
		});
	}
	v->addWidget(bar);

	// ---- between the list and the bar
	hint = new QFrame(w);
	hint->setObjectName("hint");
	hint_lay = new QVBoxLayout(hint);
	hint_lay->setContentsMargins(1, 3, 1, 3);
	hint_lay->setSpacing(0);
	hint->hide();
	v->insertWidget(v->indexOf(bar), hint);

	// the viewer card
	{
		Card &c = card;
		QVBoxLayout *b;
		c.sheet = sheet(w, c.scroll, b);
		QWidget *body = c.scroll->widget();
		auto *head = new QHBoxLayout;
		head->setSpacing(6);
		c.avatar = new RunsLabel(body);
		c.avatar->setFixedSize(34, 28);
		c.who = new RunsLabel(body);
		c.x = button(body, "×", "x", "Close (Esc)");
		head->addWidget(c.avatar, 0, Qt::AlignVCenter);
		head->addWidget(c.who, 1, Qt::AlignVCenter);
		head->addWidget(c.x, 0, Qt::AlignTop);
		b->addLayout(head);
		c.info = label(body, "", "info");
		c.info->setContentsMargins(0, 2, 0, 0);
		b->addWidget(c.info);
		c.quote_box = new QFrame(body);
		c.quote_box->setObjectName("quote");
		auto *ql = new QVBoxLayout(c.quote_box);
		ql->setContentsMargins(0, 2, 0, 2);
		c.quote = new RunsLabel(c.quote_box);
		ql->addWidget(c.quote);
		b->addSpacing(6);
		b->addWidget(c.quote_box);
		b->addSpacing(4);
		auto *r1 = row(b);
		c.del = button(body, "Delete");
		r1->addWidget(c.del);
		const char *tl[4] = {"1m", "10m", "1h", "24h"};
		for (int i = 0; i < 4; i++) {
			c.t[i] = button(body, tl[i]);
			r1->addWidget(c.t[i]);
		}
		auto *r2 = row(b);
		c.reply = button(body, "Reply");
		c.warn = button(body, "Warn");
		c.ban = button(body, "Ban");
		c.unban = button(body, "Unban");
		for (auto *x : {c.reply, c.warn, c.ban, c.unban})
			r2->addWidget(x);
		c.warnrow = new QWidget(body);
		auto *wr = new QHBoxLayout(c.warnrow);
		wr->setContentsMargins(0, 4, 0, 0);
		wr->setSpacing(4);
		c.warn_input = new QLineEdit(c.warnrow);
		c.warn_input->setObjectName("warn");
		c.warn_input->setMaxLength(500);
		c.warn_input->setPlaceholderText("Reason for the warning");
		c.warnsend = button(c.warnrow, "Send warning", "warnsend");
		wr->addWidget(c.warn_input, 1);
		wr->addWidget(c.warnsend);
		c.warnrow->hide();
		b->addWidget(c.warnrow);
		auto *r3 = row(b);
		c.hist = button(body, "History", nullptr, "Only their messages, here");
		c.pop = button(body, "Pop out ↗");
		r3->addWidget(c.hist);
		r3->addWidget(c.pop);
		c.say = label(body, "", "say");
		c.say->setContentsMargins(0, 6, 0, 0);
		b->addWidget(c.say);
		c.hist_box = new QWidget(body);
		c.hist_box->setObjectName("hist");
		c.hist_box->setAttribute(Qt::WA_StyledBackground);
		c.hist_lay = new QVBoxLayout(c.hist_box);
		c.hist_lay->setContentsMargins(0, 5, 0, 0);
		c.hist_lay->setSpacing(2);
		c.hist_box->hide();
		b->addSpacing(6);
		b->addWidget(c.hist_box);

		auto on = [this, S_](QPushButton *btn, QString a, int secs = 0) {
			QObject::connect(btn, &QPushButton::clicked, w, [S_, a, secs] {
				if (auto s = S_())
					s->card_action(a, secs);
			});
		};
		QObject::connect(c.x, &QPushButton::clicked, w, [S_] {
			if (auto s = S_())
				s->close_card();
		});
		on(c.del, "del");
		const int ts[4] = {60, 600, 3600, 86400};
		for (int i = 0; i < 4; i++)
			on(c.t[i], "t", ts[i]);
		on(c.reply, "reply");
		on(c.warn, "warn");
		on(c.ban, "ban");
		on(c.unban, "unban");
		on(c.warnsend, "warnsend");
		on(c.hist, "hist");
		on(c.pop, "pop");
		QObject::connect(c.warn_input, &QLineEdit::returnPressed, w, [S_] {
			if (auto s = S_())
				s->card_action("warnsend");
		});
		c.quote->on_at = [S_](const QString &login) {
			if (auto s = S_(); s && s->sel)
				s->open_user(login, s->sel->platform);
		};
		c.quote->on_link = [](const QString &u) { st::open_url(u.toStdString()); };
		b->addStretch(1);
		v->insertWidget(v->indexOf(hint), c.sheet);
	}

	// the gear menu
	{
		Menu &m = menu;
		QVBoxLayout *b;
		m.sheet = sheet(w, m.scroll, b);
		QWidget *body = m.scroll->widget();
		auto *head = new QHBoxLayout;
		head->setSpacing(6);
		head->addWidget(label(body, "<b>Settings</b>"), 1);
		m.allset = button(body, "All settings ↗", nullptr,
				  "Sintools' settings page, in your browser: channels, display, activity feed, chat sound, accounts");
		m.x = button(body, "×", "x", "Close (Esc)");
		head->addWidget(m.allset);
		head->addWidget(m.x);
		b->addLayout(head);

		m.modes = new QWidget(body);
		auto *ml = new QVBoxLayout(m.modes);
		ml->setContentsMargins(0, 0, 0, 0);
		ml->setSpacing(0);
		auto t = [](QWidget *p, QVBoxLayout *l, const QString &text, const QString &tip = {}) {
			auto *x = label(p, text, "t");
			x->setContentsMargins(0, 6, 0, 0);
			if (!tip.isEmpty())
				x->setToolTip(tip);
			l->addWidget(x);
			return x;
		};
		t(m.modes, ml, "Chat modes");
		auto *r = row(ml);
		const char *mn[3] = {"Emote-only", "Sub-only", "Unique chat"};
		for (int i = 0; i < 3; i++) {
			m.m[i] = button(m.modes, mn[i]);
			r->addWidget(m.m[i]);
		}
		t(m.modes, ml, "Slow mode");
		r = row(ml);
		const char *sn[6] = {"Off", "3s", "10s", "30s", "1m", "2m"};
		for (int i = 0; i < 6; i++) {
			m.slow[i] = button(m.modes, sn[i]);
			r->addWidget(m.slow[i]);
		}
		t(m.modes, ml, "Followers-only");
		r = row(ml);
		const char *fn[6] = {"Off", "Any", "10m", "1h", "1d", "1w"};
		for (int i = 0; i < 6; i++) {
			m.fol[i] = button(m.modes, fn[i]);
			r->addWidget(m.fol[i]);
		}
		b->addWidget(m.modes);
		m.kicknote = t(body, b, "Kick's chat modes can only be switched on kick.com (Kick has no API for them).");

		m.feed = new QWidget(body);
		auto *fl = new QVBoxLayout(m.feed);
		fl->setContentsMargins(0, 0, 0, 0);
		fl->setSpacing(0);
		t(m.feed, fl, "Activity feed (follows, hype trains, …)",
		  "Follows, hype trains, On-screen Celebrations, emote unlocks, charity and shoutouts as short lines in chat, "
		  "and cheers labeled (Twitch). Subs, gifts, raids and redemptions show either way.");
		r = row(fl);
		m.feed_on = button(m.feed, "On");
		m.feed_off = button(m.feed, "Off");
		r->addWidget(m.feed_on);
		r->addWidget(m.feed_off);
		b->addWidget(m.feed);

		t(body, b, "Custom Overlay Window (over your game, only you see it)",
		  "A window on your own screen, on top of your game: clicks go through it, and it's left out of your "
		  "stream and screenshots. It shows what Settings → Screen Overlay → Content says (chat by default). "
		  "Move it to place it; right-click it there to lock it.");
		r = row(b);
		m.scr_on = button(body, "On");
		m.scr_off = button(body, "Off");
		m.scr_move = button(body, "Move", nullptr, "Drag it where you want it, then right-click it to lock it");
		r->addWidget(m.scr_on);
		r->addWidget(m.scr_off);
		r->addWidget(m.scr_move);

		t(body, b, "Chat sound (only you hear it)",
		  "A soft chime when someone chats. It plays only on OBS's audio monitoring device (your headset), never on "
		  "stream or in recordings.");
		r = row(b);
		const char *sd[3] = {"Off", "After quiet", "Every message"};
		const char *st_[3] = {"", "Only the first message after chat was quiet for a while",
				      "Every message (at most one chime every 3 s)"};
		for (int i = 0; i < 3; i++) {
			m.snd[i] = button(body, sd[i], nullptr, st_[i]);
			r->addWidget(m.snd[i]);
		}
		m.sndq = new QWidget(body);
		auto *ql = new QVBoxLayout(m.sndq);
		ql->setContentsMargins(0, 0, 0, 0);
		ql->setSpacing(0);
		t(m.sndq, ql, "Chat quiet for at least");
		r = row(ql);
		const char *qn[5] = {"30s", "1m", "2m", "5m", "10m"};
		for (int i = 0; i < 5; i++) {
			m.quiet[i] = button(m.sndq, qn[i]);
			r->addWidget(m.quiet[i]);
		}
		b->addWidget(m.sndq);
		t(body, b, "Sound");
		r = row(b);
		m.file[0] = button(body, "Tap", nullptr, "One soft, muffled tap");
		m.file[1] = button(body, "Low ping", nullptr, "Two lower, muffled taps");
		r->addWidget(m.file[0]);
		r->addWidget(m.file[1]);
		t(body, b, "Volume");
		r = row(b);
		m.vol = new QSlider(Qt::Horizontal, body);
		m.vol->setRange(0, 200);
		m.vol->setSingleStep(5);
		m.vol->setPageStep(10);
		m.vol->setFocusPolicy(Qt::NoFocus);
		m.pct = label(body, "", "pct");
		m.pct->setWordWrap(false);
		m.pct->setFixedWidth(34);
		m.pct->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		m.test = button(body, "Test");
		r->addWidget(m.vol, 1);
		r->addWidget(m.pct);
		r->addWidget(m.test);
		m.sndnote = label(body, "", "sndnote");
		m.sndnote->setContentsMargins(0, 4, 0, 0);
		m.sndnote->hide();
		b->addWidget(m.sndnote);
		m.say = label(body, "", "menusay");
		m.say->setContentsMargins(0, 6, 0, 0);
		b->addWidget(m.say);
		b->addStretch(1);

		QObject::connect(m.x, &QPushButton::clicked, w, [S_] {
			if (auto s = S_())
				s->close_menu();
		});
		QObject::connect(m.allset, &QPushButton::clicked, w, [S_] {
			st::open_settings("chat");
			if (auto s = S_())
				s->close_menu();
		});
		auto on = [this, S_](QPushButton *btn, std::function<void(Session &)> fn) {
			QObject::connect(btn, &QPushButton::clicked, w, [S_, fn] {
				if (auto s = S_())
					fn(*s);
			});
		};
		for (int i = 0; i < 3; i++)
			on(m.m[i], [i](Session &s) { s.mode_click(0, i); });
		for (int i = 0; i < 6; i++) {
			on(m.slow[i], [i](Session &s) { s.mode_click(1, i); });
			on(m.fol[i], [i](Session &s) { s.mode_click(2, i); });
		}
		on(m.feed_on, [](Session &s) { s.feed_click(true); });
		on(m.feed_off, [](Session &s) { s.feed_click(false); });
		// (the Screen overlay is Sintools', not the session's: it works signed out too)
		auto scr_paint = [this] {
			set_on(menu.scr_on, scr::is_on());
			set_on(menu.scr_off, !scr::is_on());
		};
		QObject::connect(m.scr_on, &QPushButton::clicked, w, [scr_paint] {
			scr::show(true);
			scr_paint();
		});
		QObject::connect(m.scr_off, &QPushButton::clicked, w, [scr_paint] {
			scr::show(false);
			scr_paint();
		});
		QObject::connect(m.scr_move, &QPushButton::clicked, w, [this, S_, scr_paint] {
			scr::start_moving();
			scr_paint();
			if (auto s = S_())
				s->close_menu(); // (out of the way: it's the overlay you're after now)
		});
		for (int i = 0; i < 3; i++)
			on(m.snd[i], [i](Session &s) { s.sound_click(0, i); });
		for (int i = 0; i < 5; i++)
			on(m.quiet[i], [i](Session &s) { s.sound_click(1, i); });
		for (int i = 0; i < 2; i++)
			on(m.file[i], [i](Session &s) { s.sound_click(2, i); });
		on(m.test, [](Session &s) { s.sound_click(3, 0); });
		QSlider *vol = m.vol;
		QObject::connect(vol, &QSlider::valueChanged, w, [S_, vol](int x) {
			if (auto s = S_())
				s->vol_moved(x, !vol->isSliderDown());
		});
		QObject::connect(vol, &QSlider::sliderReleased, w, [S_, vol] {
			if (auto s = S_())
				s->vol_moved(vol->value(), true);
		});
		v->insertWidget(v->indexOf(hint), m.sheet);
	}

	// ---- the list's callbacks
	view->on_line = [S_](const LineP &l) {
		if (auto s = S_())
			s->line_click(l);
	};
	view->on_at = [S_](const QString &login, const LineP &l) {
		if (auto s = S_())
			s->open_user(login, l ? l->platform : QString("twitch"));
	};
	view->on_link = [](const QString &u) { st::open_url(u.toStdString()); };
	view->on_held = [S_](const LineP &l, bool allow) {
		if (auto s = S_())
			s->held_click(l, allow);
	};
	view->on_quick = [S_](const LineP &l, int which) {
		if (auto s = S_())
			s->quick(l, which);
	};
	view->set_quick_enabled([S_](const Line &l, int which) {
		auto s = S_();
		return s && s->quick_ok(l, which);
	});
	view->on_menu = [this, S_](const LineP &l, const QPoint &at) {
		if (!l)
			return;
		// (popup, not exec: no event loop inside this one, where Chat+ could restart or close)
		auto *m = new QMenu(w);
		m->setAttribute(Qt::WA_DeleteOnClose);
		QString text = plain(l->runs);
		if (text.isEmpty())
			for (const Run &r : l->runs)
				text += r.text;
		m->addAction("Copy message", [text] { QApplication::clipboard()->setText(text.trimmed()); });
		if (!l->login.isEmpty() && l->kind != Line::Sys)
			m->addAction("Copy name", [name = l->login] { QApplication::clipboard()->setText(name); });
		auto s = S_();
		if (s && l->kind == Line::Chat && !l->id.isEmpty())
			m->addAction("Reply", [S_, l] {
				if (auto s = S_())
					s->reply_to(l);
			});
		if (s && l->clickable && !l->login.isEmpty() && l->kind != Line::Sys && l->kind != Line::Held)
			m->addAction("Viewer card", [S_, l] {
				if (auto s = S_())
					s->open_card(l);
			});
		m->popup(at);
	};

	// Escape: the card, then the menu, then replying, then only one viewer
	auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), w);
	esc->setContext(Qt::WidgetWithChildrenShortcut);
	QObject::connect(esc, &QShortcut::activated, w, [this, S_] {
		auto s = S_();
		if (!s)
			return;
		if (card.sheet->isVisible())
			s->close_card();
		else if (menu.sheet->isVisible())
			s->close_menu();
		else if (s->reply)
			s->reply_to(nullptr);
		else if (!s->only_uid.isEmpty() || s->only_line)
			s->show_only(nullptr);
	});

	// what shows names and the platforms' messages: as text, never read as HTML
	for (QLabel *x : {only_text, reply_text, status, card.info, card.say, menu.say, menu.sndnote})
		x->setTextFormat(Qt::PlainText);

	// images loaded: their lines may be wider now (a placeholder is square), the card's too
	images::on_loaded([this] {
		view->images_loaded();
		if (card.sheet->isVisible()) {
			for (QWidget *x : card.sheet->findChildren<QWidget *>())
				if (auto *r = dynamic_cast<RunsLabel *>(x))
					r->images_loaded();
			place();
		}
	});
}

// The sheets and the hint sit between the list and the bar (the list gives them room): their
// heights. (Laid over the list, OBS's dock didn't show them: they're in the layout instead.)
void Panel::Impl::place()
{
	const int W = w->width();
	int avail = w->height(); // what the list, the sheets and the hint share
	for (QWidget *x : {(QWidget *)status, (QWidget *)live, (QWidget *)modes, only_bar, bar})
		if (x->isVisible())
			avail -= x->sizeHint().height();
	for (QFrame *f : {card.sheet, menu.sheet}) {
		if (!f->isVisible())
			continue;
		QScrollArea *sc = f == card.sheet ? card.scroll : menu.scroll;
		f->setFixedHeight(std::max(60, std::min(wanted_height(sc, W), int(avail * 0.8))));
	}
	if (hint->isVisible())
		hint->setFixedHeight(std::min(hint_lay->totalSizeHint().height() + 2, avail / 2));
}

void Panel::Impl::new_session()
{
	s.reset(); // (the old one's sockets close and its timers stop; whatever it had going finds it gone)
	for (QVBoxLayout *l : {card.hist_lay, hint_lay})
		clear_layout(l);
	card.sheet->hide();
	menu.sheet->hide();
	hint->hide();
	status->hide();
	live->hide();
	modes->hide();
	only_bar->hide();
	replying->hide();
	welcome->hide();
	welcome_wait->hide();
	bar->show();
	view->show();
	view->clear();
	view->set_only({});
	view->set_selected(nullptr);
	view->set_held(false);
	say->clear();
	say->setEnabled(true);
	say->setProperty("bad", false);
	gear->setProperty("open", false);
	s = std::make_shared<Session>(this);
	s->start();
	place();
}

// ------------------------------------------------------------------ the dock

Panel::Panel(QWidget *parent) : QWidget(parent), d(new Impl)
{
	d->w = this;
	d->build();
}

Panel::~Panel()
{
	shutdown();
	// the widgets go after d (QWidget's destructor): nothing they still call may reach it
	d->say->on_key = nullptr;
	d->say->on_focus = nullptr;
	ChatView *v = d->view;
	v->on_line = nullptr;
	v->on_at = nullptr;
	v->on_held = nullptr;
	v->on_quick = nullptr;
	v->on_menu = nullptr;
	v->set_quick_enabled(nullptr);
	for (QWidget *x : findChildren<QWidget *>())
		if (auto *r = dynamic_cast<RunsLabel *>(x))
			r->on_at = nullptr;
	delete d;
	d = nullptr;
}

void Panel::start()
{
	d->started = true;
	d->S = QJsonDocument::fromJson(QByteArray::fromStdString(st::chat_settings_json())).object();
	d->new_session();
}

// The sound, the activity feed's switch, deleted messages and the text size apply at once;
// anything else starts Chat+ over.
void Panel::settings_changed(const QJsonObject &next)
{
	if (!d->started) {
		d->S = next;
		return;
	}
	static const QStringList LIVE = {"sound", "soundQuiet", "soundFile", "soundVolume", "soundAutomod", "activity", "textSize", "deleted"};
	QStringList changed;
	QSet<QString> keys;
	for (const QString &k : next.keys())
		keys.insert(k);
	for (const QString &k : d->S.keys())
		keys.insert(k);
	for (const QString &k : keys)
		if (next.value(k) != d->S.value(k))
			changed << k;
	if (changed.isEmpty())
		return;
	d->S = next;
	bool live = true;
	for (const QString &k : changed)
		if (!LIVE.contains(k))
			live = false;
	if (live && d->s)
		d->s->apply_live(next, changed);
	else
		d->new_session();
}

void Panel::restart()
{
	if (d->started)
		d->new_session();
}

void Panel::shutdown()
{
	d->started = false;
	d->s.reset();
	images::clear();
}

void Panel::resizeEvent(QResizeEvent *e)
{
	QWidget::resizeEvent(e);
	if (d)
		d->place();
}

// shown again: the viewers and uptime, if they're old (they aren't asked for while hidden)
void Panel::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	if (d && d->s &&d->s->live_t->isActive() && QDateTime::currentMSecsSinceEpoch() - d->s->live_polled > 60000)
		d->s->poll_live();
}

} // namespace cp
