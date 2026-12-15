#include "view.hpp"
#include "images.hpp"

#include <QApplication>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace cp {

// ------------------------------------------------------------------ layout

struct Item {
	QRect r;
	int base = 0;            // text: the baseline's y
	uint8_t kind = 0;        // 0 text, 1 image, 2 Allow, 3 Deny
	Font font = F_BODY;
	QColor color;
	QString s;               // text, or the image's URL
	QString tip;             // image: its name
	int img_h = 0;           // image: the height asked for
	bool round = false, body = false, link = false;
	int run = -1;            // which run (for clicks), -1: none
	uint8_t src = 0;         // whose runs: 0 the line's, 1 its notice, 2 none (labels)
};

namespace {

const int PAD_X = 10;

struct FontSpec {
	int px;
	int weight;
	bool italic;
};
const FontSpec SPECS[F_COUNT] = {
	{13, QFont::Normal, false},   {13, QFont::Bold, false},   {12, QFont::Normal, false},
	{11, QFont::DemiBold, false}, {12, QFont::Normal, false}, {13, QFont::DemiBold, false},
	{13, QFont::Bold, false},     {10, QFont::Bold, false},   {12, QFont::Normal, false},
	{12, QFont::DemiBold, false}, {13, QFont::Normal, true},
};

int img_margin(int h)
{
	// as the page's CSS: emotes overlap the lines around them a little
	return h == 28 ? -5 : h == 84 ? 2 : h == 20 ? -3 : 0;
}

int g_waiting = 0; // images laid out as placeholders, still loading (layout_line reads it)

QSize img_size(const QString &url, int h, qreal zoom, qreal dpr)
{
	int hz = std::max(1, qRound(h * zoom));
	const Img *i = images::find(url, hz, dpr);
	if (i && !i->failed && !i->frames.isEmpty()) {
		QSize s = i->size();
		return QSize(std::min(s.width(), hz * 6), hz);
	}
	g_waiting++; // (loading, or failed and tried again later)
	return QSize(hz, hz); // (a square until it's here)
}

struct Row {
	std::vector<size_t> idx; // items on this row
	int img_h = 0;
};

} // namespace

const QFont &font_of(Font f, qreal zoom)
{
	static QFont cache[F_COUNT];
	static qreal cached_zoom[F_COUNT] = {};
	if (cached_zoom[f] != zoom) {
		QFont q("Segoe UI");
		q.setPixelSize(std::max(6, qRound(SPECS[f].px * zoom)));
		q.setWeight((QFont::Weight)SPECS[f].weight);
		q.setItalic(SPECS[f].italic);
		if (f == F_TS || f == F_AMT)
			q.setFeature(QFont::Tag("tnum"), 1);
		if (f == F_EK) {
			q.setCapitalization(QFont::AllUppercase);
			q.setLetterSpacing(QFont::AbsoluteSpacing, 0.5 * zoom);
		}
		cache[f] = q;
		cached_zoom[f] = zoom;
	}
	return cache[f];
}

int layout_runs(const QVector<Run> &runs, int x0, int y0, int w, qreal zoom, std::vector<Item> &out, int line_h)
{
	const int lh = qRound(line_h * zoom);
	const int right = x0 + std::max(20, w);
	const qreal dpr = qApp->devicePixelRatio();
	size_t first = out.size();
	std::vector<Row> rows(1);
	int x = x0;
	auto place = [&](Item it, int width, bool is_img, int eff_h) {
		it.r = QRect(x, 0, width, is_img ? it.img_h : 0);
		out.push_back(it);
		rows.back().idx.push_back(out.size() - 1);
		if (is_img)
			rows.back().img_h = std::max(rows.back().img_h, eff_h);
		x += width;
	};
	auto newline = [&] {
		rows.emplace_back();
		x = x0;
	};
	for (int ri = 0; ri < runs.size(); ri++) {
		const Run &r = runs[ri];
		if (r.kind == Run::Img && r.url.isEmpty())
			continue; // (an avatar still being looked up)
		if (r.kind == Run::Img) {
			QSize s = img_size(r.url, r.h, zoom, dpr);
			int m = qRound(img_margin(r.h) * zoom);
			if (x + s.width() > right && x > x0)
				newline();
			Item it;
			it.kind = 1;
			it.s = r.url;
			it.tip = r.text;
			it.img_h = s.height();
			it.round = r.round;
			it.body = r.body;
			it.run = ri;
			int hm = std::max(0, qRound(1 * zoom));
			if (r.h == 28 || r.h == 84 || r.h == 20)
				x += hm; // (emotes: 1px each side)
			place(it, s.width(), true, s.height() + 2 * m);
			x += (r.h == 28 || r.h == 84 || r.h == 20 ? hm : 0) + qRound(r.gap * zoom);
			continue;
		}
		const QFont &f = font_of(r.font, zoom);
		QFontMetrics fm(f);
		// words, each with the spaces after it
		QStringList toks;
		if (r.keep) {
			toks << r.text;
		} else {
			static const QRegularExpression sp("(?<= )(?=[^ ])");
			toks = r.text.split(sp);
		}
		for (const QString &tok : toks) {
			if (tok.isEmpty())
				continue;
			QString word = tok;
			while (word.endsWith(' '))
				word.chop(1);
			int ww = fm.horizontalAdvance(word);
			if (x + ww > right && x > x0)
				newline();
			if (x == x0 && word.isEmpty())
				continue; // (spaces at the start of a row)
			static const QRegularExpression non_space("[^ ]");
			QString piece = x == x0 ? tok.mid(tok.indexOf(non_space)) : tok;
			if (piece.isEmpty())
				continue;
			// a word wider than the whole row breaks anywhere
			while (fm.horizontalAdvance(piece.trimmed()) > right - x && piece.size() > 1) {
				int n = 1;
				while (n < piece.size() && fm.horizontalAdvance(piece.left(n + 1)) <= right - x)
					n++;
				if (n < piece.size() && piece[n - 1].isHighSurrogate())
					n = std::max(1, n - 1);
				if (n <= 1 && x > x0) {
					newline();
					continue;
				}
				Item it;
				it.font = r.font;
				it.color = r.color;
				it.s = piece.left(n);
				it.body = r.body;
				it.run = ri;
				it.link = r.kind == Run::Link || r.kind == Run::At;
				place(it, fm.horizontalAdvance(it.s), false, 0);
				piece = piece.mid(n);
				newline();
			}
			Item it;
			it.font = r.font;
			it.color = r.color;
			it.s = piece;
			it.body = r.body;
			it.run = ri;
			it.link = r.kind == Run::Link || r.kind == Run::At;
			place(it, fm.horizontalAdvance(piece), false, 0);
		}
		x += qRound(r.gap * zoom);
	}
	// rows: as tall as their tallest image (at least a line); everything centred on the row
	int y = y0;
	for (auto &row : rows) {
		if (row.idx.empty())
			continue;
		int rh = std::max(lh, row.img_h);
		for (size_t i : row.idx) {
			Item &it = out[i];
			if (it.kind == 1) {
				it.r.moveTop(y + (rh - it.img_h) / 2);
			} else {
				QFontMetrics fm(font_of(it.font, zoom));
				int text_h = fm.ascent() + fm.descent();
				it.r.setTop(y + (rh - lh) / 2);
				it.r.setHeight(lh);
				it.base = y + (rh - text_h) / 2 + fm.ascent();
			}
		}
		y += rh;
	}
	(void)first;
	return y - y0;
}

namespace {

bool show_act = true; // the activity feed is on

// a line laid out at width w: its items (in line coordinates) and height
void layout_line(Line &l, int w, qreal zoom)
{
	if (l.lw == w && l.items)
		return;
	auto items = std::make_shared<std::vector<Item>>();
	const bool ev = l.kind == Line::Ev;
	g_waiting = 0;
	int y = qRound((ev ? 2 : 3) * zoom);
	const int x = PAD_X, inner = w - 2 * PAD_X;
	for (auto &lab : l.labels) {
		if (lab.act && !show_act)
			continue;
		y += layout_runs({Run{Run::Text, F_LAB, lab.text, {}, lab.color}}, x, y, inner, zoom, *items, 15);
	}
	for (Item &it : *items)
		it.src = 2; // (the labels' runs are gone: nothing to click)
	if (!l.notice.isEmpty()) {
		size_t from = items->size();
		y += layout_runs(l.notice, x, y, inner, zoom, *items, 20);
		for (size_t i = from; i < items->size(); i++)
			(*items)[i].src = 1;
	}
	if (!l.reply.isEmpty()) {
		QFontMetrics fm(font_of(F_REPLY, zoom));
		Item it;
		it.font = F_REPLY;
		it.color = color::MUTED;
		it.s = fm.elidedText(l.reply, Qt::ElideRight, inner);
		it.body = true;
		it.src = 2;
		int lh = qRound(16 * zoom);
		it.r = QRect(x, y, fm.horizontalAdvance(it.s), lh);
		it.base = y + (lh - fm.ascent() - fm.descent()) / 2 + fm.ascent();
		items->push_back(it);
		y += lh;
	}
	if (!l.runs.isEmpty())
		y += layout_runs(l.runs, x, y, inner, zoom, *items, ev ? 18 : 20);
	if (l.kind == Line::Held && l.held_state < 2) {
		y += qRound(3 * zoom);
		int bh = qRound(22 * zoom), gap = qRound(4 * zoom), bw = (inner - gap) / 2;
		Item a, b;
		a.kind = 2;
		a.r = QRect(x, y, bw, bh);
		b.kind = 3;
		b.r = QRect(x + bw + gap, y, inner - bw - gap, bh);
		items->push_back(a);
		items->push_back(b);
		y += bh;
	}
	y += qRound((ev ? 2 : 3) * zoom);
	l.items = items;
	l.lw = w;
	l.h = y;
	l.img_wait = g_waiting > 0;
}

} // namespace

void paint_items(QPainter &p, const std::vector<Item> &items, const QVector<Run> &, const Line *line, qreal zoom,
		 qreal dpr, qint64 now, int *next_frame)
{
	const bool del = line && line->del;
	for (const Item &it : items) {
		if (it.kind == 1) {
			const Img *img = images::find(it.s, it.img_h, dpr);
			if (!img || img->failed || img->frames.isEmpty())
				continue;
			const QImage &f = img->frame(now);
			int nc = img->next_change(now);
			if (nc >= 0 && next_frame && (*next_frame < 0 || nc < *next_frame))
				*next_frame = nc;
			qreal op = p.opacity();
			if (del && it.body)
				p.setOpacity(op * 0.35);
			if (it.round) {
				p.save();
				QPainterPath path;
				path.addEllipse(QRectF(it.r));
				p.setClipPath(path);
				p.drawImage(it.r, f);
				p.restore();
			} else {
				p.drawImage(QRect(it.r.topLeft(), it.r.size()), f);
			}
			p.setOpacity(op);
			continue;
		}
		if (it.kind == 2 || it.kind == 3) {
			bool busy = line && line->held_state == 1;
			p.setPen(Qt::NoPen);
			p.setBrush(color::BTN);
			p.drawRoundedRect(it.r, 4 * zoom, 4 * zoom);
			p.setPen(busy ? color::FAINT : color::TEXT);
			p.setFont(font_of(F_BODY, zoom));
			p.drawText(it.r, Qt::AlignCenter, it.kind == 2 ? "Allow" : "Deny");
			continue;
		}
		QColor c = it.color.isValid() ? it.color : line ? line->text_color : color::TEXT;
		QFont f = font_of(it.font, zoom);
		if (del && it.body) {
			c = color::FAINT;
			f.setStrikeOut(true);
		}
		p.setFont(f);
		p.setPen(c);
		p.drawText(QPoint(it.r.left(), it.base), it.s);
	}
}

// ------------------------------------------------------------------ the view

struct ChatView::Impl {
	ChatView *v;
	qreal zoom = 1;
	int max = 150;
	bool alternate = false, hide_del = false, hover_pause = false;
	double speed = 2.5;
	QString only;
	bool held = false;  // a sheet is open
	bool shift = false, hover_held = false, inside = false;
	bool follow = true, programmatic = false;
	int unseen = 0;
	qint64 seq = 0;
	unsigned alt_n = 0;
	const Line *sel = nullptr;
	LineP hovered;
	QPoint mouse{-1, -1};
	QPoint press;

	std::vector<Line *> vis; // shown, oldest first
	std::vector<int> tops;   // their y
	int total = 0;

	QTimer flush_t, anim_t, shift_t;
	QPushButton *more = nullptr;
	QWidget *quick = nullptr;
	QPushButton *qbtn[3] = {};
	LineP quick_on;
	std::function<bool(const Line &, int)> quick_enabled;

	bool live() const { return follow && !shift && !hover_held && !held; }
	int width() const { return std::max(40, v->viewport()->width()); }

	void rebuild()
	{
		vis.clear();
		tops.clear();
		int y = qRound(4 * zoom);
		int w = width();
		for (auto &l : v->all) {
			if (!only.isEmpty() && l->uid != only)
				continue;
			if (hide_del && l->del && l->kind != Line::Held)
				continue;
			if (l->kind == Line::Ev && !show_act)
				continue;
			layout_line(*l, w, zoom);
			vis.push_back(l.get());
			tops.push_back(y);
			y += l->h;
		}
		total = y + qRound(6 * zoom);
		programmatic = true;
		v->verticalScrollBar()->setRange(0, std::max(0, total - v->viewport()->height()));
		v->verticalScrollBar()->setPageStep(v->viewport()->height());
		v->verticalScrollBar()->setSingleStep(qRound(20 * zoom));
		programmatic = false;
	}

	int top_of(const Line *l) const
	{
		for (size_t i = 0; i < vis.size(); i++)
			if (vis[i] == l)
				return tops[i];
		return -1;
	}

	// the line (and its index) at viewport y
	int index_at(int vy) const
	{
		int y = vy + v->verticalScrollBar()->value();
		auto it = std::upper_bound(tops.begin(), tops.end(), y);
		if (it == tops.begin())
			return -1;
		int i = (int)(it - tops.begin()) - 1;
		return y < tops[i] + vis[i]->h ? i : -1;
	}

	LineP shared_of(const Line *l) const
	{
		for (auto &x : v->all)
			if (x.get() == l)
				return x;
		return {};
	}

	void scroll_to(int y)
	{
		programmatic = true;
		v->verticalScrollBar()->setValue(y);
		programmatic = false;
	}
	void bottom() { scroll_to(v->verticalScrollBar()->maximum()); }

	// keeps what's at the top of the view in place while sizes above it change
	template<class F> void anchored(F change)
	{
		if (live() || vis.empty()) {
			change();
			if (live())
				bottom();
			return;
		}
		int i = index_at(0);
		const Line *a = i >= 0 ? vis[i] : nullptr;
		int off = a ? v->verticalScrollBar()->value() - tops[i] : 0;
		change();
		int t = a ? top_of(a) : -1;
		if (t >= 0)
			scroll_to(t + off);
	}

	void paused()
	{
		bool hover = follow && hover_held;
		QString n = unseen > 99 ? "99+" : QString::number(unseen);
		QString s = unseen == 1 ? "" : "s";
		more->setText(hover ? QString("Chat paused · %1 new message%2").arg(n, s)
			      : unseen ? QString("Chat paused · %1 new message%2 ↓").arg(n, s)
				       : QString("Chat paused due to scroll ↓"));
		more->setToolTip(hover ? "" : "Click to go back to live chat");
		more->setAttribute(Qt::WA_TransparentForMouseEvents, hover);
		more->adjustSize();
		place_more();
		more->show();
		more->raise();
	}
	void place_more()
	{
		QWidget *vp = v->viewport();
		more->move((vp->width() - more->width()) / 2, vp->height() - more->height() - 8);
	}

	void flush()
	{
		size_t n = v->pending.size();
		for (auto &l : v->pending)
			v->all.push_back(std::move(l));
		v->pending.clear();
		size_t keep = live() ? (size_t)max : (size_t)max * 4;
		int removed_h = 0;
		bool any_removed = false;
		while (v->all.size() > keep) {
			const Line *gone = v->all.front().get();
			if (gone == sel)
				sel = nullptr;
			if (hovered.get() == gone)
				hovered.reset();
			removed_h += top_of(gone) >= 0 ? gone->h : 0;
			v->all.pop_front();
			any_removed = true;
		}
		int val = v->verticalScrollBar()->value();
		rebuild();
		if (live()) {
			bottom();
		} else {
			if (any_removed)
				scroll_to(std::max(0, val - removed_h));
			unseen += (int)n;
			if (!follow || hover_held)
				paused();
		}
		v->viewport()->update();
		update_quick();
	}

	void resume()
	{
		if (!follow || shift || hover_held || held)
			return;
		unseen = 0;
		more->hide();
		rebuild();
		bottom();
		v->viewport()->update();
	}

	void set_shift(bool on)
	{
		if (on == shift)
			return;
		shift = on;
		if (!on)
			resume();
		update_quick();
	}

	bool can_quick(const LineP &l) const
	{
		return l && !l->login.isEmpty() && l->kind == Line::Chat && l->clickable;
	}
	void update_quick()
	{
		LineP l = shift && inside && can_quick(hovered) ? hovered : nullptr;
		if (!l) {
			quick->hide();
			quick_on.reset();
			return;
		}
		int t = top_of(l.get());
		if (t < 0) {
			quick->hide();
			return;
		}
		quick_on = l;
		for (int i = 0; i < 3; i++)
			qbtn[i]->setEnabled(quick_enabled ? quick_enabled(*l, i) : true);
		quick->adjustSize();
		quick->move(v->viewport()->width() - quick->width() - 6, t - v->verticalScrollBar()->value() + 1);
		quick->show();
		quick->raise();
	}

	void hover_at(const QPoint &pos)
	{
		mouse = pos;
		int i = index_at(pos.y());
		LineP h = i >= 0 ? shared_of(vis[i]) : nullptr;
		if (h != hovered) {
			hovered = h;
			v->viewport()->update();
		}
		// the pointer on a link or an @name: the hand
		const Item *it = item_at(pos);
		bool hand = (it && (it->link || it->kind >= 2)) || (h && h->clickable && h->kind != Line::Sys && h->kind != Line::Held);
		v->viewport()->setCursor(hand ? Qt::PointingHandCursor : Qt::ArrowCursor);
		update_quick();
	}

	const Item *item_at(const QPoint &pos, int *line_index = nullptr) const
	{
		int i = index_at(pos.y());
		if (line_index)
			*line_index = i;
		if (i < 0 || !vis[i]->items)
			return nullptr;
		QPoint lp(pos.x(), pos.y() + v->verticalScrollBar()->value() - tops[i]);
		for (const Item &it : *vis[i]->items)
			if (it.r.adjusted(0, 0, 0, 0).contains(lp))
				return &it;
		return nullptr;
	}
};

ChatView::ChatView(QWidget *parent) : QAbstractScrollArea(parent), d(new Impl)
{
	d->v = this;
	setFrameShape(QFrame::NoFrame);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	viewport()->setMouseTracking(true);
	viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
	setFocusPolicy(Qt::ClickFocus);
	verticalScrollBar()->setObjectName("chatScroll");

	d->flush_t.setSingleShot(true);
	d->flush_t.setInterval(16); // new lines: once per frame
	connect(&d->flush_t, &QTimer::timeout, this, [this] { d->flush(); });
	d->anim_t.setSingleShot(true);
	connect(&d->anim_t, &QTimer::timeout, this, [this] { viewport()->update(); });
	// Shift without the dock having focus: asked while the pointer is on the list
	d->shift_t.setInterval(100);
	connect(&d->shift_t, &QTimer::timeout, this, [this] {
		d->set_shift(QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier);
	});

	d->more = new QPushButton(viewport());
	d->more->setObjectName("more");
	d->more->setCursor(Qt::PointingHandCursor);
	d->more->hide();
	connect(d->more, &QPushButton::clicked, this, [this] { to_bottom(); });

	d->quick = new QWidget(viewport());
	d->quick->setObjectName("quick");
	d->quick->setAttribute(Qt::WA_StyledBackground);
	auto *ql = new QHBoxLayout(d->quick);
	ql->setContentsMargins(2, 2, 2, 2);
	ql->setSpacing(3);
	const char *names[3] = {"Delete", "10m", "Reply"};
	const char *tips[3] = {"Delete this message", "Time them out for 10 minutes", "Reply to this message"};
	for (int i = 0; i < 3; i++) {
		d->qbtn[i] = new QPushButton(names[i], d->quick);
		d->qbtn[i]->setToolTip(tips[i]);
		d->qbtn[i]->setObjectName(i < 2 ? "quickBad" : "quickBtn");
		d->qbtn[i]->setCursor(Qt::PointingHandCursor);
		ql->addWidget(d->qbtn[i]);
		connect(d->qbtn[i], &QPushButton::clicked, this, [this, i] {
			if (d->quick_on && on_quick)
				on_quick(d->quick_on, i);
			d->update_quick();
		});
	}
	d->quick->hide();
}

ChatView::~ChatView()
{
	delete d;
}

void ChatView::add(LineP l)
{
	if (d->alternate && (d->alt_n++ & 1))
		l->alt = true;
	l->seq = ++d->seq;
	pending.push_back(std::move(l));
	if (pending.size() > (size_t)d->max)
		pending.pop_front();
	if (!d->flush_t.isActive())
		d->flush_t.start();
}

void ChatView::changed(const Line *l)
{
	if (l) {
		const_cast<Line *>(l)->lw = -1;
	}
	d->anchored([this] { d->rebuild(); });
	viewport()->update();
	d->update_quick();
}

void ChatView::clear()
{
	all.clear();
	pending.clear();
	d->sel = nullptr;
	d->hovered.reset();
	d->quick_on.reset();
	d->quick->hide();
	d->unseen = 0;
	d->follow = true;
	d->more->hide();
	d->rebuild();
	viewport()->update();
}

void ChatView::relayout()
{
	for (auto &l : all)
		l->lw = -1;
	d->anchored([this] { d->rebuild(); });
	viewport()->update();
	d->update_quick();
}

void ChatView::images_loaded()
{
	bool any = false;
	for (auto &l : all)
		if (l->img_wait) {
			l->lw = -1;
			any = true;
		}
	if (any) {
		d->anchored([this] { d->rebuild(); });
		d->update_quick();
	}
	viewport()->update(); // (an image that kept its size is drawn now too)
}

void ChatView::set_zoom(qreal z)
{
	if (qFuzzyCompare(z, d->zoom))
		return;
	d->zoom = z;
	relayout();
}

void ChatView::set_max(int n)
{
	d->max = std::max(20, n);
}

void ChatView::set_alternate(bool on)
{
	d->alternate = on;
}

void ChatView::set_hide_deleted(bool on)
{
	if (on == d->hide_del)
		return;
	d->hide_del = on;
	d->anchored([this] { d->rebuild(); });
	viewport()->update();
}

void ChatView::set_hover_pause(bool on)
{
	d->hover_pause = on;
}

void ChatView::set_scroll_speed(double s)
{
	d->speed = std::max(0.5, s);
}

void ChatView::set_only(const QString &uid)
{
	d->only = uid;
	d->rebuild();
	to_bottom();
}

void ChatView::set_held(bool held)
{
	if (held == d->held)
		return;
	d->held = held;
	if (!held)
		d->resume();
}

void ChatView::set_activity(bool on)
{
	if (on == show_act)
		return;
	show_act = on;
	for (auto &l : all)
		l->lw = -1;
	d->anchored([this] { d->rebuild(); });
	viewport()->update();
}

bool ChatView::following() const
{
	return d->follow;
}

void ChatView::to_bottom()
{
	d->follow = true;
	d->unseen = 0;
	d->more->hide();
	d->rebuild();
	d->bottom();
	viewport()->update();
}

void ChatView::set_selected(const Line *l)
{
	d->sel = l;
	viewport()->update();
}

void ChatView::set_quick_enabled(std::function<bool(const Line &, int)> enabled)
{
	d->quick_enabled = std::move(enabled);
}

const std::deque<LineP> &ChatView::lines() const
{
	return all;
}

void ChatView::paintEvent(QPaintEvent *e)
{
	QPainter p(viewport());
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	p.setRenderHint(QPainter::TextAntialiasing);
	p.fillRect(e->rect(), color::BG);
	const int sy = verticalScrollBar()->value(), vh = viewport()->height(), w = viewport()->width();
	const qreal dpr = devicePixelRatioF();
	const qint64 now = images::clock_ms();
	int next = -1;
	auto first = std::upper_bound(d->tops.begin(), d->tops.end(), sy);
	size_t i = first == d->tops.begin() ? 0 : (size_t)(first - d->tops.begin()) - 1;
	for (; i < d->vis.size(); i++) {
		Line *l = d->vis[i];
		int top = d->tops[i] - sy;
		if (top > vh)
			break;
		if (top + l->h < 0)
			continue;
		if (l->lw != w - 0 && l->lw != std::max(40, w))
			layout_line(*l, std::max(40, w), d->zoom);
		QRect r(0, top, w, l->h);
		if (l->alt && !l->bg.isValid())
			p.fillRect(r, color::ALT);
		if (l->bg.isValid())
			p.fillRect(r, l->bg);
		if (l->fx) {
			QLinearGradient g(r.topLeft(), r.topRight());
			g.setColorAt(0, QColor(169, 112, 255, 56));
			g.setColorAt(1, QColor(0, 214, 214, 31));
			p.fillRect(r, g);
		}
		bool hover = d->hovered.get() == l && l->clickable && l->kind != Line::Sys && l->kind != Line::Held;
		if (d->sel == l)
			p.fillRect(r, color::SEL);
		else if (hover)
			p.fillRect(r, color::HOVER);
		if (l->edge.isValid() && l->edge_w > 0)
			p.fillRect(QRect(0, top, qRound(l->edge_w * d->zoom), l->h), l->edge);
		p.save();
		p.translate(0, top);
		paint_items(p, *l->items, l->runs, l, d->zoom, dpr, now, &next);
		p.restore();
	}
	if (next >= 0)
		d->anim_t.start(std::max(15, next));
}

void ChatView::resizeEvent(QResizeEvent *e)
{
	QAbstractScrollArea::resizeEvent(e);
	bool was_live = d->live();
	d->anchored([this] { d->rebuild(); });
	if (was_live)
		d->bottom();
	if (d->more->isVisible())
		d->place_more();
	d->update_quick();
}

void ChatView::scrollContentsBy(int, int)
{
	viewport()->update();
	d->update_quick();
	if (d->programmatic || d->held)
		return;
	QScrollBar *sb = verticalScrollBar();
	bool at_end = sb->maximum() - sb->value() < 24;
	if (at_end && !d->follow) {
		d->follow = true;
		d->unseen = 0;
		d->more->hide();
	} else if (!at_end && d->follow) {
		d->follow = false;
		d->paused();
	}
}

void ChatView::mouseMoveEvent(QMouseEvent *e)
{
	d->set_shift(e->modifiers() & Qt::ShiftModifier);
	d->hover_at(e->pos());
	const Item *it = d->item_at(e->pos());
	if (it && it->kind == 1 && !it->tip.isEmpty())
		QToolTip::showText(e->globalPosition().toPoint(), it->tip, viewport());
	else
		QToolTip::hideText();
}

void ChatView::mousePressEvent(QMouseEvent *e)
{
	d->press = e->pos();
	if (e->button() == Qt::RightButton) {
		int i = d->index_at(e->pos().y());
		if (i >= 0 && on_menu)
			on_menu(d->shared_of(d->vis[i]), e->globalPosition().toPoint());
	}
}

void ChatView::mouseReleaseEvent(QMouseEvent *e)
{
	if (e->button() != Qt::LeftButton || (e->pos() - d->press).manhattanLength() > 6)
		return;
	int li = -1;
	const Item *it = d->item_at(e->pos(), &li);
	if (li < 0)
		return;
	LineP l = d->shared_of(d->vis[li]);
	if (!l)
		return;
	if (it && (it->kind == 2 || it->kind == 3)) {
		if (l->held_state == 0 && on_held)
			on_held(l, it->kind == 2);
		return;
	}
	const QVector<Run> *src = it && it->src == 0 ? &l->runs : it && it->src == 1 ? &l->notice : nullptr;
	if (it && it->link && src && it->run >= 0 && it->run < src->size()) {
		const Run r = (*src)[it->run]; // (a copy: what's clicked may change the line)
		if (r.kind == Run::At && on_at)
			on_at(r.url, l);
		else if (r.kind == Run::Link && on_link)
			on_link(r.url);
		return;
	}
	if (!l->clickable || l->kind == Line::Sys || l->kind == Line::Held || l->login.isEmpty())
		return;
	if (on_line)
		on_line(l);
}

void ChatView::leaveEvent(QEvent *e)
{
	QAbstractScrollArea::leaveEvent(e);
	d->inside = false;
	d->hovered.reset();
	d->mouse = QPoint(-1, -1);
	d->shift_t.stop();
	d->hover_held = false;
	d->shift = false;
	d->resume();
	d->update_quick();
	viewport()->update();
}

void ChatView::enterEvent(QEnterEvent *e)
{
	QAbstractScrollArea::enterEvent(e);
	d->inside = true;
	d->hover_held = d->hover_pause;
	d->shift_t.start();
}

bool ChatView::viewportEvent(QEvent *e)
{
	// (the quick buttons and the pill are on the viewport: leaving into them isn't leaving the list)
	if (e->type() == QEvent::Leave) {
		QPoint p = viewport()->mapFromGlobal(QCursor::pos());
		if (viewport()->rect().contains(p))
			return true;
	}
	return QAbstractScrollArea::viewportEvent(e);
}

void ChatView::wheelEvent(QWheelEvent *e)
{
	if (e->modifiers() & Qt::ControlModifier) {
		e->ignore();
		return;
	}
	int dy = e->pixelDelta().y();
	if (!dy)
		dy = qRound(e->angleDelta().y() / 120.0 * 40 * d->speed * d->zoom);
	verticalScrollBar()->setValue(verticalScrollBar()->value() - dy);
	e->accept();
}

void ChatView::keyPressEvent(QKeyEvent *e)
{
	if (e->key() == Qt::Key_Shift)
		d->set_shift(true);
	QAbstractScrollArea::keyPressEvent(e);
}

void ChatView::keyReleaseEvent(QKeyEvent *e)
{
	if (e->key() == Qt::Key_Shift)
		d->set_shift(false);
	QAbstractScrollArea::keyReleaseEvent(e);
}

void ChatView::focusOutEvent(QFocusEvent *e)
{
	QAbstractScrollArea::focusOutEvent(e);
}

// ------------------------------------------------------------------ RunsLabel

RunsLabel::RunsLabel(QWidget *parent) : QWidget(parent)
{
	setMouseTracking(true);
	setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
	QSizePolicy sp = sizePolicy();
	sp.setHeightForWidth(true);
	setSizePolicy(sp);
}

RunsLabel::~RunsLabel() = default;

void RunsLabel::images_loaded()
{
	last_w = -1;
	updateGeometry();
	update();
}

void RunsLabel::set(QVector<Run> r, bool struck)
{
	runs = std::move(r);
	look.del = struck;
	last_w = -1;
	updateGeometry();
	update();
}

int RunsLabel::heightForWidth(int w) const
{
	if (w != last_w) {
		items.clear();
		last_h = runs.isEmpty() ? 0 : layout_runs(runs, 0, 0, std::max(20, w), 1.0, items, 20);
		last_w = w;
	}
	return last_h;
}

QSize RunsLabel::sizeHint() const
{
	int w = width() > 0 ? width() : 300;
	return QSize(w, heightForWidth(w));
}

QSize RunsLabel::minimumSizeHint() const
{
	return QSize(0, heightForWidth(std::max(20, width())));
}

void RunsLabel::paintEvent(QPaintEvent *)
{
	heightForWidth(width());
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	paint_items(p, items, runs, &look, 1.0, devicePixelRatioF(), images::clock_ms(), nullptr);
}

void RunsLabel::mouseMoveEvent(QMouseEvent *e)
{
	bool hand = false;
	for (auto &it : items)
		if (it.link && it.r.contains(e->pos()))
			hand = true;
	setCursor(hand ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void RunsLabel::mouseReleaseEvent(QMouseEvent *e)
{
	for (auto &it : items) {
		if (!it.link || !it.r.contains(e->pos()) || it.run < 0 || it.run >= runs.size())
			continue;
		// copies: a click can open another viewer's card, which replaces or deletes this label
		const Run r = runs[it.run];
		auto at = on_at;
		auto link = on_link;
		if (r.kind == Run::At && at)
			at(r.url);
		else if (r.kind == Run::Link && link)
			link(r.url);
		return;
	}
}

} // namespace cp
