// The Activity dock (see dock.hpp and activity.hpp).
#include "dock.hpp"
#include "collect.hpp"
#include "engine.hpp"
#include "chat/icons.hpp"
#include "ears.hpp"
#include "images.hpp"
#include "overlay/alerts.hpp"
#include "settings.hpp"
#include "util.hpp"

#include <obs-frontend-api.h>

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollBar>
#include <QTextLayout>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <deque>
#include <memory>

namespace act {

namespace {

const char *EVENTS_FILE = "activity-events.json";

qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}

QColor mix(const QColor &a, const QColor &b, double t) // t of a, the rest b
{
	return QColor::fromRgbF(a.redF() * t + b.redF() * (1 - t), a.greenF() * t + b.greenF() * (1 - t),
				a.blueF() * t + b.blueF() * (1 - t));
}

QIcon svg_icon(const char *svg, qreal dpr)
{
	const cp::Img *g = cp::images::find(QString("svg:") + svg, 16, dpr);
	if (!g || g->frames.isEmpty())
		return {};
	QPixmap pm = QPixmap::fromImage(g->frames[0]);
	pm.setDevicePixelRatio(g->dpr);
	return QIcon(pm);
}

struct Item {
	Ev e;
	// the layout, for this width and these settings
	int w = -1, gen = -1, h = 0, line_h = 0;
	std::shared_ptr<QTextLayout> head, msg;
	int msg_shown = 0; // lines of the message drawn
	bool msg_cut = false;
};
using ItemP = std::shared_ptr<Item>;

class View;

} // namespace

// To Sintools Chat (the chats on stream with "Stream activity" on show it as a line of its own).
// What a viewer wrote with it goes too, unless chat shows it already (a cheer's, a redemption's).
static void to_chat(const Ev &e)
{
	const Kind *k = kind(e.kind);
	if (!k)
		return;
	ov::Activity a;
	a.kind = k->id;
	a.label = k->label;
	a.platform = e.platform.toStdString();
	a.name = e.name.toStdString();
	a.login = e.login.toStdString();
	QString text;
	for (auto &[s, bold] : describe(e))
		text += s;
	a.text = text.trimmed().toStdString();
	static const QStringList with_msg = {"sub", "resub", "gift", "bomb", "tip", "kicks", "charity", "shoutout"};
	if (with_msg.contains(e.kind))
		a.msg = e.msg.toStdString();
	ov::engine_activity(a);
}

struct Dock::Impl {
	Dock *w = nullptr;
	View *view = nullptr;
	QWidget *bar = nullptr;
	QLineEdit *search = nullptr;
	QToolButton *filter_btn = nullptr, *read_btn = nullptr, *pause_btn = nullptr, *gear = nullptr;

	Cfg cfg;
	int gen = 1; // the settings' generation: layouts made for an older one are made again
	std::deque<ItemP> items; // oldest first
	std::vector<Ev> held;    // while paused
	bool paused = false, ready = false, down = false;
	Collector col;
	QTimer save_timer, tick;
	qint64 last_sound = 0;

	void build();
	void restyle();
	void apply(const Cfg &c, bool save);
	void add(Ev e);
	void recipient(const QString &gift_id, const QString &name);
	bool shows(const Ev &e) const;
	bool highlighted(const Ev &e) const;
	void refilter();
	void counts();
	void mark_all_read();
	void clear();
	void save_soon();
	void save_now();
	void load_events();
	void open_settings();
	void page_do(const QString &what);
	void test_event();
	void play_sound(const Ev &e);
	void gear_menu(QMenu &m);
	void filter_menu(QMenu &m);
	void row_menu(const ItemP &it, const QPoint &global);
};

namespace {

// The list, drawn by hand: only the lines in view are painted, and each line is laid out once per
// width and settings.
class View : public QWidget {
public:
	Dock::Impl *d;
	QScrollBar *sb;
	std::vector<ItemP> rows; // shown, top to bottom
	std::vector<int> tops;   // each row's y in the content
	int total = 0;
	ItemP hover;
	int fresh = 0; // new lines out of view (scrolled away)
	QRect pill;

	View(Dock::Impl *impl, QWidget *parent) : QWidget(parent), d(impl)
	{
		setMouseTracking(true);
		setAttribute(Qt::WA_OpaquePaintEvent);
		setFocusPolicy(Qt::ClickFocus);
		sb = new QScrollBar(Qt::Vertical, this);
		sb->setSingleStep(24);
		QObject::connect(sb, &QScrollBar::valueChanged, [this](int) {
			if (at_newest())
				fresh = 0;
			hover = nullptr;
			update();
		});
	}

	const Cfg &cfg() const { return d->cfg; }
	QColor bg() const { return cfg().bg.isValid() ? cfg().bg : palette().color(QPalette::Base); }
	QColor fg() const { return cfg().text.isValid() ? cfg().text : palette().color(QPalette::Text); }
	QColor muted() const { return mix(fg(), bg(), .62); }
	int pad_y() const { return cfg().density == 0 ? 2 : cfg().density == 2 ? 8 : 5; }
	int content_w() const { return width() - (sb->isVisible() ? sb->width() : 0); }
	QFont base() const
	{
		QFont f = font();
		f.setPixelSize(cfg().text_size);
		return f;
	}
	QFont small(bool bold) const
	{
		QFont f = font();
		f.setPixelSize(std::max(8, cfg().text_size - 2));
		f.setBold(bold);
		if (bold)
			f.setLetterSpacing(QFont::AbsoluteSpacing, .4);
		return f;
	}

	// the columns before the text: [bar] time  icon  TAG
	int time_w() const
	{
		if (!cfg().time)
			return 0;
		QFontMetrics fm(small(false));
		int w = cfg().time == 3 ? fm.horizontalAdvance("88m") : fm.horizontalAdvance(cfg().time == 1 ? "88:88 PM" : "88:88");
		return std::max(w, cfg().time == 3 ? 0 : fm.horizontalAdvance("Dec 88")) + 6;
	}
	int icon_sz() const { return cfg().text_size + 2; }
	int tag_w() const
	{
		if (!cfg().tag)
			return 0;
		QFontMetrics fm(small(true));
		int w = 0;
		for (const Kind &k : KINDS)
			if (cfg().of(k.id).show)
				w = std::max(w, fm.horizontalAdvance(k.tag));
		return w ? w + 8 : 0;
	}
	int x0() const { return 8 + (cfg().bar ? 4 : 0); }
	int text_x() const { return x0() + time_w() + (cfg().icon ? icon_sz() + 6 : 0) + tag_w(); }

	QString when(qint64 at) const
	{
		QDateTime t = QDateTime::fromMSecsSinceEpoch(at);
		if (cfg().time == 3) {
			qint64 s = std::max<qint64>(0, (now_ms() - at) / 1000);
			return s < 60 ? "now" : s < 3600 ? QString("%1m").arg(s / 60) : s < 86400 ? QString("%1h").arg(s / 3600)
												: QString("%1d").arg(s / 86400);
		}
		if (t.date() != QDate::currentDate())
			return QLocale::c().toString(t.date(), "MMM d");
		return QLocale::c().toString(t.time(), cfg().time == 1 ? "h:mm AP" : "HH:mm");
	}

	QString msg_text(const Ev &e) const
	{
		if (e.kind == "bomb" && cfg().group_gifts && !e.recipients.isEmpty()) {
			QStringList r = e.recipients.mid(0, 30);
			QString s = "to " + r.join(", ");
			if (e.recipients.size() > r.size())
				s += QString(", +%1").arg(e.recipients.size() - r.size());
			return s;
		}
		return cfg().messages ? e.msg : QString();
	}

	void lay(Item &it, int w)
	{
		if (it.w == w && it.gen == d->gen)
			return;
		it.w = w;
		it.gen = d->gen;
		const Ev &e = it.e;
		QFontMetrics fm(base());
		it.line_h = std::max(fm.height(), cfg().icon ? icon_sz() : 0);
		if (e.kind == "_live") {
			it.head = nullptr;
			it.msg = nullptr;
			it.h = QFontMetrics(small(true)).height() + pad_y() * 2 + 8;
			return;
		}
		int tx = text_x(), avail = std::max(40, w - tx - 18);
		// the head: Name what amount
		QString text;
		QList<QTextLayout::FormatRange> fmts;
		auto put = [&](const QString &s, bool bold, bool faint = false) {
			if (s.isEmpty())
				return;
			QTextLayout::FormatRange r;
			r.start = text.size();
			r.length = s.size();
			if (bold)
				r.format.setFontWeight(QFont::Bold);
			if (faint)
				r.format.setForeground(muted());
			fmts << r;
			text += s;
		};
		if (!e.name.isEmpty())
			put(e.name + " ", true);
		for (auto &[s, bold] : describe(e))
			put(s, bold);
		if (e.test)
			put(" \xC2\xB7 test", false, true);
		it.head = std::make_shared<QTextLayout>(text, base());
		it.head->setFormats(fmts);
		QTextOption o;
		o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
		it.head->setTextOption(o);
		int y = 0;
		it.head->beginLayout();
		for (QTextLine l = it.head->createLine(); l.isValid(); l = it.head->createLine()) {
			l.setLineWidth(avail);
			l.setPosition(QPointF(0, y));
			y += (int)std::ceil(l.height());
		}
		it.head->endLayout();
		int h = std::max(y, it.line_h);
		// the message, at most msg_lines lines
		it.msg = nullptr;
		it.msg_shown = 0;
		it.msg_cut = false;
		QString m = msg_text(e);
		if (!m.isEmpty()) {
			it.msg = std::make_shared<QTextLayout>(m, base());
			it.msg->setTextOption(o);
			int my = 0, n = 0;
			it.msg->beginLayout();
			for (QTextLine l = it.msg->createLine(); l.isValid(); l = it.msg->createLine()) {
				l.setLineWidth(avail);
				l.setPosition(QPointF(0, my));
				if (cfg().msg_lines && n >= cfg().msg_lines) {
					it.msg_cut = true;
					continue;
				}
				my += (int)std::ceil(l.height());
				n++;
			}
			it.msg->endLayout();
			it.msg_shown = n;
			h += 1 + my;
		}
		it.h = h + pad_y() * 2;
	}

	void relayout()
	{
		int w = content_w();
		tops.resize(rows.size());
		total = 0;
		for (size_t i = 0; i < rows.size(); i++) {
			lay(*rows[i], w);
			tops[i] = total;
			total += rows[i]->h;
		}
		bool need = total > height();
		if (need != sb->isVisible()) {
			sb->setVisible(need);
			w = content_w();
			total = 0;
			for (size_t i = 0; i < rows.size(); i++) {
				lay(*rows[i], w);
				tops[i] = total;
				total += rows[i]->h;
			}
		}
		sb->setGeometry(width() - sb->sizeHint().width(), 0, sb->sizeHint().width(), height());
		sb->setPageStep(height());
		sb->setRange(0, std::max(0, total - height()));
		update();
	}

	bool at_newest() const
	{
		return cfg().newest_top ? sb->value() <= 2 : sb->value() >= sb->maximum() - 2;
	}
	void to_newest()
	{
		sb->setValue(cfg().newest_top ? 0 : sb->maximum());
		fresh = 0;
		update();
	}

	// everything again (settings, filter, a clear)
	void reset(const std::vector<ItemP> &shown)
	{
		rows = shown;
		hover = nullptr;
		fresh = 0;
		relayout();
		to_newest();
	}

	// one more line, at the newest end; the view holds still if it was scrolled away
	void push(const ItemP &it)
	{
		bool stick = at_newest();
		int keep = sb->value();
		lay(*it, content_w());
		if (cfg().newest_top)
			rows.insert(rows.begin(), it);
		else
			rows.push_back(it);
		relayout();
		if (stick) {
			to_newest();
		} else {
			fresh++;
			sb->setValue(cfg().newest_top ? keep + it->h : keep);
		}
	}

	void drop(const ItemP &it) // a line goes (a remove, or past Keep)
	{
		auto i = std::find(rows.begin(), rows.end(), it);
		if (i == rows.end())
			return;
		size_t idx = i - rows.begin();
		int keep = sb->value();
		bool above = idx < tops.size() && tops[idx] + it->h <= keep;
		rows.erase(i);
		if (hover == it)
			hover = nullptr;
		relayout();
		if (above)
			sb->setValue(keep - it->h);
	}

	void relaid(const ItemP &it) // a line changed size (a gift bomb's recipients)
	{
		auto i = std::find(rows.begin(), rows.end(), it);
		if (i == rows.end())
			return;
		size_t idx = i - rows.begin();
		int keep = sb->value(), was = it->h;
		bool above = idx < tops.size() && tops[idx] < keep;
		it->w = -1;
		relayout();
		if (above)
			sb->setValue(keep + it->h - was);
	}

	ItemP at(int y) const
	{
		int cy = y + sb->value();
		auto i = std::upper_bound(tops.begin(), tops.end(), cy);
		if (i == tops.begin())
			return nullptr;
		size_t idx = (i - tops.begin()) - 1;
		return idx < rows.size() && cy < tops[idx] + rows[idx]->h ? rows[idx] : nullptr;
	}

protected:
	void resizeEvent(QResizeEvent *) override
	{
		bool stick = at_newest();
		relayout();
		if (stick)
			to_newest();
	}

	void wheelEvent(QWheelEvent *e) override { QApplication::sendEvent(sb, e); }

	void mouseMoveEvent(QMouseEvent *e) override
	{
		ItemP h = pill.contains(e->pos()) ? nullptr : at(e->pos().y());
		setCursor(pill.contains(e->pos()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
		if (h != hover) {
			hover = h;
			update();
		}
	}

	void leaveEvent(QEvent *) override
	{
		hover = nullptr;
		update();
	}

	void mousePressEvent(QMouseEvent *e) override
	{
		if (e->button() != Qt::LeftButton)
			return;
		if (fresh && pill.contains(e->pos())) {
			to_newest();
			return;
		}
		if (ItemP it = at(e->pos().y()); it && it->e.unread) {
			it->e.unread = false;
			d->counts();
			d->save_soon();
			update();
		}
	}

	void contextMenuEvent(QContextMenuEvent *e) override
	{
		if (ItemP it = at(e->pos().y()); it && it->e.kind != "_live") {
			d->row_menu(it, e->globalPos());
			return;
		}
		QMenu m(this);
		d->gear_menu(m);
		m.exec(e->globalPos());
	}

	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		QColor b = bg(), f = fg(), mu = muted();
		int cw = content_w();
		p.fillRect(QRect(0, 0, cw, height()), b);
		if (rows.empty()) {
			p.setPen(mu);
			p.setFont(base());
			p.drawText(QRect(0, 0, cw, height()), Qt::AlignCenter, d->items.empty() ? "No activity yet" : "Nothing matches");
			pill = {};
			return;
		}
		int off = sb->value();
		auto first = std::upper_bound(tops.begin(), tops.end(), off);
		size_t i = first == tops.begin() ? 0 : (first - tops.begin()) - 1;
		const qreal dpr = devicePixelRatioF();
		int tw = time_w(), isz = icon_sz(), tx = text_x(), py = pad_y();
		QFont sm = small(false), smb = small(true);
		for (; i < rows.size(); i++) {
			int y = tops[i] - off;
			if (y >= height())
				break;
			const Item &it = *rows[i];
			const Ev &e = it.e;
			QRect r(0, y, cw, it.h);
			if (e.kind == "_live") {
				p.setFont(smb);
				QString t = "LIVE \xC2\xB7 " + QLocale::c().toString(QDateTime::fromMSecsSinceEpoch(e.at),
											  cfg().time == 2 ? "MMM d HH:mm" : "MMM d h:mm AP");
				QFontMetrics fm(smb);
				int tws = fm.horizontalAdvance(t) + 16, cy = y + it.h / 2;
				p.setPen(QPen(mix(f, b, .25), 1));
				p.drawLine(8, cy, (cw - tws) / 2, cy);
				p.drawLine((cw + tws) / 2, cy, cw - 8, cy);
				p.setPen(mu);
				p.drawText(r, Qt::AlignCenter, t);
				continue;
			}
			const KindCfg &kc = cfg().of(e.kind);
			QColor kcol = kc.color.isValid() ? kc.color : f;
			bool hi = d->highlighted(e);
			if (hi) {
				QColor t = kcol;
				t.setAlpha(46);
				p.fillRect(r, t);
			} else if (cfg().alt_rows && (i % 2)) {
				p.fillRect(r, mix(f, b, .04));
			}
			if (rows[i] == hover)
				p.fillRect(r, QColor(f.red(), f.green(), f.blue(), 18));
			if (cfg().bar)
				p.fillRect(QRect(0, y, hi ? 4 : 3, it.h), kcol);
			int ly = y + py, lh = it.line_h;
			if (it.head && it.head->lineCount())
				lh = std::max(lh, (int)std::ceil(it.head->lineAt(0).height()));
			int x = x0();
			if (tw) {
				p.setFont(sm);
				p.setPen(mu);
				p.drawText(QRect(x, ly, tw, lh), Qt::AlignLeft | Qt::AlignVCenter, when(e.at));
				x += tw;
			}
			if (cfg().icon) {
				const char *svg = e.platform == "kick"      ? st::icons::KICK_SVG
						  : e.platform == "youtube" ? st::icons::YOUTUBE_SVG
						  : e.platform == "tips"    ? st::icons::TIP_SVG
									    : st::icons::TWITCH_SVG;
				if (const cp::Img *g = cp::images::find(QString("svg:") + svg, isz, dpr); g && !g->frames.isEmpty()) {
					QSize s = g->size();
					p.drawImage(QRect(x, ly + (lh - s.height()) / 2, s.width(), s.height()), g->frames[0]);
				}
				x += isz + 6;
			}
			if (cfg().tag) {
				const Kind *k = kind(e.kind);
				p.setFont(smb);
				p.setPen(kcol);
				p.drawText(QRect(x, ly, tag_w(), lh), Qt::AlignLeft | Qt::AlignVCenter, k ? k->tag : "");
			}
			if (it.head) {
				p.setPen(f);
				it.head->draw(&p, QPointF(tx, ly));
			}
			if (it.msg && it.msg_shown) {
				int my = ly + (it.head ? (int)std::ceil(it.head->boundingRect().height()) : lh) + 1;
				p.setPen(mix(f, b, .78));
				p.setFont(base());
				for (int n = 0; n < it.msg_shown; n++) {
					QTextLine l = it.msg->lineAt(n);
					if (n == it.msg_shown - 1 && it.msg_cut) {
						QString rest = it.msg->text().mid(l.textStart()).simplified();
						QString el = QFontMetrics(base()).elidedText(rest, Qt::ElideRight, (int)l.width());
						p.drawText(QPointF(tx, my + l.y() + l.ascent()), el);
					} else {
						l.draw(&p, QPointF(tx, my));
					}
				}
			}
			if (cfg().unread && e.unread) {
				p.setRenderHint(QPainter::Antialiasing);
				p.setPen(Qt::NoPen);
				p.setBrush(kcol);
				p.drawEllipse(QPointF(cw - 9, ly + lh / 2.0), 3.2, 3.2);
				p.setRenderHint(QPainter::Antialiasing, false);
				p.setBrush(Qt::NoBrush);
			}
		}
		// "N new": lines that came while scrolled away
		pill = {};
		if (fresh && !at_newest()) {
			p.setFont(small(true));
			QString t = QString("%1 new").arg(fresh);
			QFontMetrics fm(p.font());
			int pw = fm.horizontalAdvance(t) + 20, ph = fm.height() + 8;
			pill = QRect((cw - pw) / 2, cfg().newest_top ? 6 : height() - ph - 6, pw, ph);
			p.setRenderHint(QPainter::Antialiasing);
			p.setPen(Qt::NoPen);
			p.setBrush(palette().color(QPalette::Highlight));
			p.drawRoundedRect(pill, ph / 2.0, ph / 2.0);
			p.setPen(palette().color(QPalette::HighlightedText));
			p.drawText(pill, Qt::AlignCenter, t);
		}
	}
};

QToolButton *tool(QWidget *parent, const char *svg, const QString &tip, qreal dpr)
{
	auto *b = new QToolButton(parent);
	b->setToolTip(tip);
	b->setFocusPolicy(Qt::NoFocus);
	b->setAutoRaise(true);
	b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	QIcon ic = svg_icon(svg, dpr);
	if (ic.isNull())
		b->setText("·");
	else {
		b->setIcon(ic);
		b->setIconSize(QSize(16, 16));
	}
	return b;
}

} // namespace

// ------------------------------------------------------------------ building

void Dock::Impl::build()
{
	w->setObjectName("sintoolsActivity");
	auto *v = new QVBoxLayout(w);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(0);

	bar = new QWidget(w);
	auto *h = new QHBoxLayout(bar);
	h->setContentsMargins(4, 4, 4, 4);
	h->setSpacing(4);
	qreal dpr = w->devicePixelRatioF();
	search = new QLineEdit(bar);
	search->setPlaceholderText("Search");
	search->setClearButtonEnabled(true);
	search->setFocusPolicy(Qt::ClickFocus);
	filter_btn = tool(bar, st::icons::FILTER_SVG, "Filter", dpr);
	read_btn = tool(bar, st::icons::CHECKS_SVG, "Mark all read", dpr);
	pause_btn = tool(bar, st::icons::PAUSE_SVG, "Pause", dpr);
	pause_btn->setCheckable(true);
	gear = tool(bar, st::icons::GEAR_SVG, "Settings", dpr);
	h->addWidget(search, 1);
	h->addWidget(filter_btn);
	h->addWidget(read_btn);
	h->addWidget(pause_btn);
	h->addWidget(gear);
	v->addWidget(bar);

	view = new View(this, w);
	v->addWidget(view, 1);

	QObject::connect(search, &QLineEdit::textChanged, [this](const QString &) { refilter(); });
	QObject::connect(read_btn, &QToolButton::clicked, [this] { mark_all_read(); });
	QObject::connect(pause_btn, &QToolButton::toggled, [this](bool on) {
		paused = on;
		pause_btn->setToolTip(on ? "Resume" : "Pause");
		if (!on) {
			auto h = std::move(held);
			held.clear();
			for (Ev &e : h)
				add(std::move(e));
		}
		counts();
	});
	QObject::connect(filter_btn, &QToolButton::clicked, [this] {
		QMenu m(w);
		filter_menu(m);
		m.exec(filter_btn->mapToGlobal(QPoint(0, filter_btn->height())));
	});
	QObject::connect(gear, &QToolButton::clicked, [this] {
		QMenu m(w);
		gear_menu(m);
		m.exec(gear->mapToGlobal(QPoint(0, gear->height())));
	});

	save_timer.setSingleShot(true);
	save_timer.setInterval(3000);
	QObject::connect(&save_timer, &QTimer::timeout, [this] { save_now(); });
	tick.setInterval(30000); // "3m ago" moves on
	QObject::connect(&tick, &QTimer::timeout, [this] {
		if (cfg.time == 3 && view->isVisible())
			view->update();
	});
	tick.start();

	col.on_event = [this](Ev e) {
		if (!down)
			to_chat(e);
		add(std::move(e));
	};
	col.on_recipient = [this](const QString &id, const QString &name) { recipient(id, name); };
	restyle();
}

void Dock::Impl::restyle()
{
	bar->setVisible(cfg.toolbar);
	view->update();
}

// ------------------------------------------------------------------ events

bool Dock::Impl::highlighted(const Ev &e) const
{
	const Kind *k = kind(e.kind);
	const KindCfg &kc = cfg.of(e.kind);
	return k && k->unit && kc.highlight > 0 && e.n >= kc.highlight;
}

bool Dock::Impl::shows(const Ev &e) const
{
	if (e.kind == "_live")
		return search->text().isEmpty() && !cfg.only_unread && !cfg.only_highlight;
	const Kind *k = kind(e.kind);
	const KindCfg &kc = cfg.of(e.kind);
	if (!k || !kc.show)
		return false;
	if ((e.platform == "kick" && !cfg.kick) || (e.platform == "twitch" && !cfg.twitch) ||
	    (e.platform == "youtube" && !cfg.youtube))
		return false;
	if (k->unit && e.n < kc.min && !e.test)
		return false;
	if (cfg.only_unread && !e.unread)
		return false;
	if (cfg.only_highlight && !highlighted(e))
		return false;
	QString q = search->text().trimmed();
	if (!q.isEmpty()) {
		QString all = e.name + " " + e.login + " " + e.msg + " " + e.recipients.join(" ");
		for (auto &[s, b] : describe(e))
			all += s;
		if (!all.contains(q, Qt::CaseInsensitive))
			return false;
	}
	return true;
}

void Dock::Impl::refilter()
{
	std::vector<ItemP> shown;
	for (auto &it : items)
		if (shows(it->e))
			shown.push_back(it);
	if (cfg.newest_top)
		std::reverse(shown.begin(), shown.end());
	// (a divider with nothing under it says nothing)
	view->reset(shown);
	counts();
}

void Dock::Impl::counts()
{
	int unread = 0;
	for (auto &it : items)
		if (it->e.unread && shows(it->e))
			unread++;
	read_btn->setEnabled(unread > 0);
	read_btn->setText(cfg.unread && unread ? QString::number(unread) : QString());
	read_btn->setVisible(cfg.unread);
	pause_btn->setText(held.empty() ? QString() : QString("+%1").arg(held.size()));
	for (QToolButton *b : {read_btn, pause_btn, filter_btn})
		b->setToolButtonStyle(b->text().isEmpty() ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
	filter_btn->setText(cfg.only_unread || cfg.only_highlight ? "\xE2\x80\xA2" : QString());
}

void Dock::Impl::add(Ev e)
{
	if (down)
		return;
	if (paused && e.kind != "_live") {
		held.push_back(std::move(e));
		counts();
		return;
	}
	if (e.kind != "_live")
		e.unread = cfg.unread;
	auto it = std::make_shared<Item>();
	it->e = std::move(e);
	items.push_back(it);
	while ((int)items.size() > cfg.keep) {
		view->drop(items.front());
		items.pop_front();
	}
	if (shows(it->e)) {
		view->push(it);
		play_sound(it->e);
	}
	counts();
	save_soon();
}

void Dock::Impl::recipient(const QString &gift_id, const QString &name)
{
	for (auto i = items.rbegin(); i != items.rend(); ++i) {
		if ((*i)->e.gift_id == gift_id) {
			(*i)->e.recipients << (name.isEmpty() ? QString("someone") : name);
			if (cfg.group_gifts)
				view->relaid(*i);
			save_soon();
			return;
		}
	}
}

void Dock::Impl::play_sound(const Ev &e)
{
	if (!cfg.sound || e.kind == "_live" || !cfg.of(e.kind).sound)
		return;
	qint64 t = now_ms();
	if (t - last_sound < (qint64)(cfg.sound_gap * 1000))
		return;
	last_sound = t;
	std::string path = sound_path(cfg);
	if (path.empty())
		return;
	double v = cfg.volume / 100.0;
	ears::play(path, (float)(v * v));
}

void Dock::Impl::mark_all_read()
{
	for (auto &it : items)
		it->e.unread = false;
	counts();
	view->update();
	save_soon();
}

void Dock::Impl::clear()
{
	items.clear();
	held.clear();
	refilter();
	save_soon();
}

void Dock::Impl::test_event()
{
	std::vector<const char *> on;
	for (const Kind &k : KINDS)
		if (cfg.of(k.id).show)
			on.push_back(k.id);
	if (on.empty())
		on.push_back("follow");
	Ev e = Collector::sample(on[QRandomGenerator::global()->bounded((int)on.size())]);
	bool was = paused;
	paused = false; // (asked for: shown at once)
	to_chat(e);
	add(std::move(e));
	paused = was;
}

// ------------------------------------------------------------------ saving

void Dock::Impl::save_soon()
{
	if (cfg.persist && !down && !save_timer.isActive()) // (at most 3 s late, even in a busy chat)
		save_timer.start();
}

void Dock::Impl::save_now()
{
	save_timer.stop();
	QJsonArray a;
	if (cfg.persist)
		for (auto &it : items)
			if (!it->e.test && it->e.platform != "youtube") // (YouTube's data stays in memory: the privacy policy says so)
				a.append(it->e.to_json());
	QJsonObject o{{"events", a}};
	st::Data dd = st::data_json(QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString());
	if (dd)
		obs_data_save_json_safe(dd.get(), st::config_path(EVENTS_FILE).c_str(), "tmp", "bak");
}

void Dock::Impl::load_events()
{
	if (!cfg.persist)
		return;
	st::Data dd(obs_data_create_from_json_file_safe(st::config_path(EVENTS_FILE).c_str(), "bak"));
	if (!dd)
		return;
	const char *j = obs_data_get_json(dd.get());
	QJsonArray a = j ? QJsonDocument::fromJson(QByteArray(j)).object().value("events").toArray() : QJsonArray();
	for (auto v : a) {
		auto it = std::make_shared<Item>();
		it->e = Ev::from_json(v.toObject());
		if (!it->e.kind.isEmpty() && it->e.platform != "youtube")
			items.push_back(it);
	}
	while ((int)items.size() > cfg.keep)
		items.pop_front();
}

// ------------------------------------------------------------------ settings and menus

void Dock::Impl::apply(const Cfg &c, bool save)
{
	bool relink = c.twitch != cfg.twitch || c.kick != cfg.kick || c.youtube != cfg.youtube ||
		      c.twitch_channel != cfg.twitch_channel ||
		      c.kick_channel != cfg.kick_channel || c.of("follow").show != cfg.of("follow").show;
	bool persist_off = cfg.persist && !c.persist;
	cfg = c;
	gen++;
	if (save)
		save_cfg(cfg);
	while ((int)items.size() > cfg.keep)
		items.pop_front();
	if (!cfg.unread)
		for (auto &it : items)
			it->e.unread = false;
	if (relink && ready)
		col.apply(cfg);
	if (persist_off)
		save_now(); // (an empty file: nothing kept)
	restyle();
	refilter();
}

void Dock::Impl::open_settings()
{
	st::open_settings("activity");
}

// what the settings page asks for (UI thread)
void Dock::Impl::page_do(const QString &what)
{
	if (down)
		return;
	if (what == "test") {
		test_event();
	} else if (what == "clear") {
		clear();
	} else if (what == "read") {
		mark_all_read();
	} else if (what == "show") {
		if (QWidget *dock = w->parentWidget()) {
			dock->show();
			dock->raise();
		}
	}
}

void Dock::Impl::filter_menu(QMenu &m)
{
	for (const Kind &k : KINDS) {
		QAction *a = m.addAction(k.label);
		a->setCheckable(true);
		a->setChecked(cfg.of(k.id).show);
		QString id = k.id;
		QObject::connect(a, &QAction::toggled, [this, id](bool on) {
			Cfg c = cfg;
			c.kinds[id].show = on;
			apply(c, true);
		});
	}
	m.addSeparator();
	QAction *u = m.addAction("Only unread");
	u->setCheckable(true);
	u->setChecked(cfg.only_unread);
	u->setEnabled(cfg.unread);
	QObject::connect(u, &QAction::toggled, [this](bool on) {
		Cfg c = cfg;
		c.only_unread = on;
		apply(c, true);
	});
	QAction *hl = m.addAction("Only highlighted");
	hl->setCheckable(true);
	hl->setChecked(cfg.only_highlight);
	QObject::connect(hl, &QAction::toggled, [this](bool on) {
		Cfg c = cfg;
		c.only_highlight = on;
		apply(c, true);
	});
	m.addSeparator();
	QObject::connect(m.addAction("Show all"), &QAction::triggered, [this] {
		Cfg c = cfg;
		for (auto &[id, k] : c.kinds)
			k.show = true;
		c.only_unread = c.only_highlight = false;
		apply(c, true);
	});
}

void Dock::Impl::gear_menu(QMenu &m)
{
	QObject::connect(m.addAction("Settings\xE2\x80\xA6"), &QAction::triggered, [this] { open_settings(); });
	QMenu *f = m.addMenu("Filter");
	filter_menu(*f);
	m.addSeparator();
	QObject::connect(m.addAction("Test event"), &QAction::triggered, [this] { test_event(); });
	QAction *r = m.addAction("Mark all read");
	r->setEnabled(cfg.unread);
	QObject::connect(r, &QAction::triggered, [this] { mark_all_read(); });
	QObject::connect(m.addAction("Clear"), &QAction::triggered, [this] { clear(); });
	m.addSeparator();
	QObject::connect(m.addAction("Sign-in\xE2\x80\xA6"), &QAction::triggered, [] { st::open_settings("account"); });
}

void Dock::Impl::row_menu(const ItemP &it, const QPoint &global)
{
	QMenu m(w);
	const Ev &e = it->e;
	const Kind *k = kind(e.kind);
	QAction *rp = m.addAction("Replay alert");
	rp->setEnabled(k && k->alert);
	QObject::connect(rp, &QAction::triggered, [e, k] {
		if (!k || !k->alert)
			return;
		QHash<QString, QString> v = e.v;
		if (e.kind == "bomb" && !v.contains("total"))
			v.insert("total", "");
		QString name = e.kind == "hype" ? QString("Hype train") : e.name;
		if (!ov::alerts_show(k->alert, name, e.msg, v))
			st::info("Activity: no Sintools Alerts source to replay the alert on");
	});
	QAction *ur = m.addAction(e.unread ? "Mark read" : "Mark unread");
	ur->setEnabled(cfg.unread);
	QObject::connect(ur, &QAction::triggered, [this, it] {
		it->e.unread = !it->e.unread;
		counts();
		view->update();
		save_soon();
	});
	m.addSeparator();
	QAction *cn = m.addAction("Copy name");
	cn->setEnabled(!e.name.isEmpty());
	QObject::connect(cn, &QAction::triggered, [e] { QApplication::clipboard()->setText(e.name); });
	QObject::connect(m.addAction("Copy line"), &QAction::triggered, [e] {
		QString t = e.name.isEmpty() ? QString() : e.name + " ";
		for (auto &[s, b] : describe(e))
			t += s;
		if (!e.msg.isEmpty())
			t += ": " + e.msg;
		QApplication::clipboard()->setText(t.trimmed());
	});
	QAction *oc = m.addAction("Open channel");
	oc->setEnabled(e.platform == "youtube" ? !e.v.value("uid").isEmpty() : !e.login.isEmpty());
	QObject::connect(oc, &QAction::triggered, [e] {
		if (e.platform == "youtube") {
			QDesktopServices::openUrl(QUrl("https://www.youtube.com/channel/" + QUrl::toPercentEncoding(e.v.value("uid"))));
			return;
		}
		QString base = e.platform == "kick" ? "https://kick.com/" : "https://www.twitch.tv/";
		QDesktopServices::openUrl(QUrl(base + QUrl::toPercentEncoding(e.login)));
	});
	m.addSeparator();
	QObject::connect(m.addAction("Remove"), &QAction::triggered, [this, it] {
		auto i = std::find(items.begin(), items.end(), it);
		if (i != items.end())
			items.erase(i);
		view->drop(it);
		counts();
		save_soon();
	});
	m.exec(global);
}

// ------------------------------------------------------------------ the dock

Dock::Dock() : d(new Impl)
{
	d->w = this;
	d->cfg = load_cfg();
	d->build();
	d->load_events();
	d->refilter();
	QPointer<Dock> self(this);
	set_dock_hooks(
		[self] {
			if (self && self->d && !self->d->down)
				self->d->apply(load_cfg(), false);
		},
		[self](const QString &what) {
			if (self && self->d)
				self->d->page_do(what);
		});
}

Dock::~Dock()
{
	if (d && !d->down)
		shutdown();
	delete d;
	d = nullptr;
}

void Dock::obs_ready()
{
	if (d->ready || d->down)
		return;
	d->ready = true;
	d->col.apply(d->cfg);
	// SINTOOLS_ACTIVITY_TEST: the dock floats open; "1" adds a made-up event every 1.5 s
	const QString test = qEnvironmentVariable("SINTOOLS_ACTIVITY_TEST");
	if (!test.isEmpty())
		if (QWidget *dock = parentWidget()) {
			dock->setProperty("floating", true);
			dock->resize(380, 560);
			dock->show();
		}
	if (test == "1") {
		auto *t = new QTimer(this);
		QObject::connect(t, &QTimer::timeout, [this] { d->test_event(); });
		t->start(1500);
	}
}

void Dock::account_changed()
{
	if (d->ready && !d->down)
		d->col.apply(d->cfg);
}

void Dock::stream_started()
{
	if (d->down || !d->cfg.on_live)
		return;
	if (d->cfg.on_live == 2) {
		d->clear();
		return;
	}
	if (!d->items.empty() && d->items.back()->e.kind == "_live")
		return;
	Ev e;
	e.kind = "_live";
	e.at = now_ms();
	d->add(std::move(e));
}

void Dock::shutdown()
{
	if (d->down)
		return;
	if (d->cfg.persist && d->save_timer.isActive())
		d->save_now();
	d->down = true;
	d->save_timer.stop();
	d->tick.stop();
	d->col.stop();
	set_dock_hooks(nullptr, nullptr);
}

void Dock::changeEvent(QEvent *e)
{
	QWidget::changeEvent(e);
	if (d && d->view && (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange)) {
		d->gen++;
		d->view->relayout();
	}
}

} // namespace act
