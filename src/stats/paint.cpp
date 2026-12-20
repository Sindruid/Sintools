// Sintools Stats' panel, drawn with Qt (see stats.hpp): one picture for the sources and the window.
#include "internal.hpp"
#include "kit.hpp"

#include <QFontMetricsF>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <vector>

namespace stats {

const char *PF_IDS[PF_COUNT] = {"twitch", "kick", "youtube"};

const StatInfo STATS[STAT_COUNT] = {
	{"viewers", "Viewers", "Viewers", {true, true, true}},
	{"peak", "Peak viewers", "Peak", {true, true, true}},
	{"uptime", "Live for", "Live", {true, true, true}},
	{"followers", "Followers", "Followers", {true, true, false}},
	{"follows", "New followers", "New follows", {true, true, true}},
	{"subs", "New subs", "Subs", {true, true, true}},
	{"bits", "Bits and Kicks", "Bits", {true, true, false}},
	{"raids", "Raiders", "Raiders", {true, true, false}},
	{"tips", "Tips", "Tips", {false, false, true}}, // (other sites' tips are in the total only)
	{"messages", "Chat messages", "Messages", {true, true, true}},
	{"chatters", "Chatters", "Chatters", {true, true, true}},
};

Snap::Snap()
{
	for (auto &r : v)
		for (double &x : r)
			x = -1;
	for (double &x : total)
		x = -1;
}

Snap demo_snap()
{
	Snap s;
	const double d[STAT_COUNT][PF_COUNT] = {
		{1284, 342, 97}, {1530, 401, 120}, {8160, 8040, 7920}, {48213, 9120, -1}, {37, 12, 5}, {14, 3, 2},
		{4500, 1200, -1}, {212, 40, -1}, {-1, -1, 25}, {2841, 612, 180}, {412, 133, 61},
	};
	for (int i = 0; i < STAT_COUNT; i++)
		for (int p = 0; p < PF_COUNT; p++)
			s.v[i][p] = d[i][p];
	for (bool &l : s.live)
		l = true;
	for (bool &k : s.known)
		k = true;
	for (int i = 0; i < STAT_COUNT; i++) {
		double t = -1;
		for (int p = 0; p < PF_COUNT; p++)
			if (s.v[i][p] >= 0)
				t = i == UPTIME ? std::max(t, s.v[i][p]) : std::max(0.0, t) + s.v[i][p];
		s.total[i] = t;
	}
	s.total[PEAK] = 1990;
	s.total[TIPS] = 60; // (with other sites' tips)
	return s;
}

namespace {

// ------------------------------------------------------------------ the look

struct Look {
	QColor text, label, accent, bg, border;
	QString bg_kind; // none | panel | cards
	int radius;
	bool shadow;
	bool text_shadow; // (no background: the text keeps a shadow of its own, to read over anything)
};

Look resolve(const Cfg &c)
{
	Look L;
	L.accent = c.accent;
	L.radius = c.radius;
	L.shadow = c.shadow;
	L.border = Qt::transparent;
	const bool cards = c.layout == "cards";
	if (c.theme == "glass") {
		L.text = QColor(255, 255, 255);
		L.label = QColor(255, 255, 255, 185);
		L.bg = QColor(255, 255, 255, 30);
		L.border = QColor(255, 255, 255, 46);
		L.bg_kind = cards ? "cards" : "panel";
	} else if (c.theme == "clean") {
		L.text = QColor(255, 255, 255);
		L.label = QColor(255, 255, 255, 205);
		L.bg = Qt::transparent;
		L.bg_kind = "none";
		L.shadow = true;
	} else if (c.theme == "custom") {
		L.text = c.text;
		L.label = c.label;
		L.bg = c.bg;
		L.bg.setAlpha(std::clamp(c.bg_a, 0, 100) * 255 / 100);
		L.bg_kind = c.bg_kind;
	} else { // ink
		L.text = QColor("#f4f4f5");
		L.label = QColor("#a1a1aa");
		L.bg = QColor(11, 11, 11, 214);
		L.bg_kind = cards ? "cards" : "panel";
	}
	L.text_shadow = L.bg_kind == "none" && L.shadow;
	return L;
}

const char *STAT_COLORS[STAT_COUNT] = {"#ef4444", "#f97316", "#38bdf8", "#a78bfa", "#e879f9", "#facc15",
				       "#c084fc", "#2fc5ff", "#22c55e", "#60a5fa", "#34d399"};

// ------------------------------------------------------------------ numbers

QString count_text(double v, bool compact)
{
	if (!compact || v < 1000)
		return QLocale(QLocale::English).toString((qlonglong)std::llround(v));
	auto one = [](double x, const char *u) {
		QString s = QString::number(x, 'f', x < 10 ? 1 : 0);
		if (s.endsWith(".0"))
			s.chop(2);
		return s + u;
	};
	if (v < 1e6)
		return one(std::floor(v / 100) / 10, "K");
	return one(std::floor(v / 1e5) / 10, "M");
}

QString value_text(const Cfg &c, int stat, double v)
{
	if (v < 0)
		return QString::fromUtf8("\xE2\x80\x94"); // (not known)
	if (stat == UPTIME) {
		long long s = (long long)v, h = s / 3600, m = (s / 60) % 60;
		if (c.seconds)
			return QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'));
		return h ? QString("%1h %2m").arg(h).arg(m) : QString("%1m").arg(m);
	}
	if (stat == TIPS)
		return "$" + count_text(v, c.compact);
	return count_text(v, c.compact);
}

// ------------------------------------------------------------------ pictures

// a stat's picture in a box of `s` px at (x, y)
void draw_icon(QPainter &g, int stat, QRectF r, QColor col)
{
	const qreal s = r.width(), x = r.x(), y = r.y();
	auto P = [&](qreal u, qreal v) { return QPointF(x + u * s, y + v * s); };
	g.save();
	QPen pen(col, std::max<qreal>(1.2, s * .1), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	g.setPen(pen);
	g.setBrush(Qt::NoBrush);
	QPainterPath p;
	switch (stat) {
	case VIEWERS: { // an eye
		p.moveTo(P(.06, .5));
		p.quadTo(P(.5, .08), P(.94, .5));
		p.quadTo(P(.5, .92), P(.06, .5));
		g.drawPath(p);
		g.setBrush(col);
		g.setPen(Qt::NoPen);
		g.drawEllipse(P(.5, .5), s * .15, s * .15);
		break;
	}
	case PEAK: { // a line going up
		p.moveTo(P(.08, .78));
		p.lineTo(P(.36, .5));
		p.lineTo(P(.56, .64));
		p.lineTo(P(.9, .26));
		g.drawPath(p);
		QPainterPath a;
		a.moveTo(P(.64, .24));
		a.lineTo(P(.92, .22));
		a.lineTo(P(.9, .5));
		g.drawPath(a);
		break;
	}
	case UPTIME: // a clock
		g.drawEllipse(QRectF(P(.1, .1), P(.9, .9)));
		p.moveTo(P(.5, .27));
		p.lineTo(P(.5, .5));
		p.lineTo(P(.67, .61));
		g.drawPath(p);
		break;
	case FOLLOWERS: // a person
		g.drawEllipse(P(.5, .32), s * .17, s * .17);
		p.moveTo(P(.16, .9));
		p.cubicTo(P(.16, .58), P(.84, .58), P(.84, .9));
		g.drawPath(p);
		break;
	case FOLLOWS: { // a heart
		g.setBrush(col);
		g.setPen(Qt::NoPen);
		p.moveTo(P(.5, .88));
		p.cubicTo(P(.12, .62), P(.02, .4), P(.14, .24));
		p.cubicTo(P(.26, .08), P(.46, .12), P(.5, .3));
		p.cubicTo(P(.54, .12), P(.74, .08), P(.86, .24));
		p.cubicTo(P(.98, .4), P(.88, .62), P(.5, .88));
		g.drawPath(p);
		break;
	}
	case SUBS: { // a star
		g.setBrush(col);
		g.setPen(Qt::NoPen);
		for (int i = 0; i < 10; i++) {
			const qreal a = -3.14159265358979 / 2 + i * 3.14159265358979 / 5, rr = i % 2 ? .2 : .46;
			QPointF q = P(.5 + rr * std::cos(a), .53 + rr * std::sin(a));
			if (i)
				p.lineTo(q);
			else
				p.moveTo(q);
		}
		p.closeSubpath();
		g.drawPath(p);
		break;
	}
	case BITS: // a gem
		g.setBrush(col);
		g.setPen(Qt::NoPen);
		p.moveTo(P(.5, .06));
		p.lineTo(P(.88, .44));
		p.lineTo(P(.5, .94));
		p.lineTo(P(.12, .44));
		p.closeSubpath();
		g.drawPath(p);
		break;
	case RAIDS: // a bolt
		g.setBrush(col);
		g.setPen(Qt::NoPen);
		p.moveTo(P(.58, .04));
		p.lineTo(P(.18, .56));
		p.lineTo(P(.46, .56));
		p.lineTo(P(.38, .96));
		p.lineTo(P(.82, .4));
		p.lineTo(P(.54, .4));
		p.closeSubpath();
		g.drawPath(p);
		break;
	case TIPS: { // a coin
		g.drawEllipse(QRectF(P(.1, .1), P(.9, .9)));
		QFont f = ov::kit::font({"Segoe UI"}, s * .56, QFont::Bold);
		g.setFont(f);
		g.drawText(r, Qt::AlignCenter, "$");
		break;
	}
	case MESSAGES: // a speech bubble
		p.addRoundedRect(QRectF(P(.08, .14), P(.92, .7)), s * .16, s * .16);
		p.moveTo(P(.3, .7));
		p.lineTo(P(.24, .9));
		p.lineTo(P(.48, .7));
		g.drawPath(p.simplified());
		break;
	case CHATTERS: // two people
		g.drawEllipse(P(.36, .34), s * .13, s * .13);
		g.drawEllipse(P(.7, .38), s * .11, s * .11);
		p.moveTo(P(.08, .88));
		p.cubicTo(P(.08, .6), P(.64, .6), P(.64, .88));
		p.moveTo(P(.6, .62));
		p.cubicTo(P(.86, .58), P(.94, .7), P(.94, .86));
		g.drawPath(p);
		break;
	default:
		break;
	}
	g.restore();
}

// a platform's logo in a box of `s` px (their own marks' shapes: chat/icons.hpp's SVGs)
void draw_mark(QPainter &g, int pf, QRectF r)
{
	const qreal k = r.width() / 16.0;
	g.save();
	g.translate(r.topLeft());
	g.scale(k, k);
	g.setPen(Qt::NoPen);
	if (pf == TW) {
		QPainterPath p;
		p.setFillRule(Qt::OddEvenFill);
		p.addPolygon(QPolygonF({{3, 1}, {1.5, 4}, {1.5, 14}, {5, 14}, {5, 16}, {7, 16}, {9, 14}, {12, 14}, {15, 11}, {15, 1}}));
		p.closeSubpath();
		p.addPolygon(QPolygonF({{13.5, 10.3}, {11.5, 12.3}, {8.3, 12.3}, {6.3, 14.3}, {6.3, 12.3}, {4, 12.3}, {4, 2.5}, {13.5, 2.5}}));
		p.closeSubpath();
		g.setBrush(QColor("#a970ff"));
		g.drawPath(p);
		g.drawRect(QRectF(10, 4.5, 1.5, 4.5));
		g.drawRect(QRectF(6.5, 4.5, 1.5, 4.5));
	} else if (pf == KK) {
		g.setBrush(QColor("#53fc18"));
		g.drawRoundedRect(QRectF(0, 0, 16, 16), 3, 3);
		g.setBrush(Qt::black);
		g.drawPolygon(QPolygonF({{4, 3}, {7, 3}, {7, 6}, {8, 6}, {8, 5}, {9, 5}, {9, 3}, {12, 3}, {12, 7}, {11, 7}, {11, 8},
					 {10, 8}, {11, 8}, {11, 9}, {12, 9}, {12, 13}, {9, 13}, {9, 11}, {8, 11}, {8, 10}, {7, 10},
					 {7, 13}, {4, 13}}));
	} else {
		g.setBrush(QColor("#ff0033"));
		g.drawRoundedRect(QRectF(0, 2.5, 16, 11), 3.2, 3.2);
		g.setBrush(Qt::white);
		g.drawPolygon(QPolygonF({{6.5, 5.4}, {6.5, 10.6}, {10.8, 8}}));
	}
	g.restore();
}

// ------------------------------------------------------------------ the layout

struct Item {
	int stat;
	QString value, label;
};
struct Group {
	int pf = -1; // -1: all of them added up
	std::vector<int> marks; // the logos it starts with
	QString name;           // its heading (column and cards layouts)
	std::vector<Item> items;
};

std::vector<Group> groups_of(const Cfg &c, const Snap &s)
{
	std::vector<int> pfs;
	const bool live = s.any_live();
	for (int p = 0; p < PF_COUNT; p++)
		if (c.pf_on[p] && s.known[p] && (!c.live_only || !live || s.live[p]))
			pfs.push_back(p);
	std::vector<Group> out;
	auto items = [&](int pf) {
		std::vector<Item> v;
		for (int i = 0; i < STAT_COUNT; i++) {
			if (!c.has(i) || (pf >= 0 && !STATS[i].pf[pf]))
				continue;
			double x = pf >= 0 ? s.v[i][pf] : s.total[i];
			if (pf >= 0 && i == UPTIME && !s.live[pf])
				x = -1;
			v.push_back({i, value_text(c, i, x), c.layout == "column" ? STATS[i].label : STATS[i].short_label});
		}
		return v;
	};
	static const char *NAMES[PF_COUNT] = {"Twitch", "Kick", "YouTube"};
	const bool each = c.split == "each" || c.split == "both";
	if (each)
		for (int p : pfs) {
			Group g;
			g.pf = p;
			g.marks = {p};
			g.name = NAMES[p];
			g.items = items(p);
			if (!g.items.empty())
				out.push_back(std::move(g));
		}
	if (c.split == "total" || (c.split == "both" && pfs.size() > 1) || (each && out.empty() && pfs.empty())) {
		Group g;
		g.marks = pfs;
		g.name = c.split == "both" ? "All together" : "";
		g.items = items(-1);
		if (!g.items.empty())
			out.push_back(std::move(g));
	}
	return out;
}

} // namespace

QString paint_key(const Cfg &c, const Snap &s)
{
	QString k = QString::fromUtf8(QJsonDocument(c.to_json()).toJson(QJsonDocument::Compact));
	for (const Group &g : groups_of(c, s)) {
		k += "|" + QString::number(g.pf);
		for (int m : g.marks)
			k += QString::number(m);
		for (const Item &i : g.items)
			k += ";" + i.value;
	}
	k += s.any_live() ? "L" : "O";
	return k;
}

QImage paint(const Cfg &c, const Snap &s, double scale)
{
	const bool live = s.any_live();
	if (!live && c.offline == "hide" && !c.test)
		return {};
	const std::vector<Group> groups = groups_of(c, s);
	if (groups.empty())
		return {};
	const Look L = resolve(c);
	const qreal S = std::clamp(c.size, 10, 120) * scale; // the numbers' px
	const qreal gap = std::max(0, c.gap) * scale;
	const qreal pad = L.bg_kind == "panel" ? std::max(0, c.padding) * scale : 0;
	const qreal margin = (L.shadow ? std::ceil(S * .5) : 2); // (room for the shadow)
	const QFont vf = ov::kit::font({c.font, "Segoe UI"}, S, c.bold ? QFont::Bold : QFont::Normal);
	const QFont lf = ov::kit::font({c.font, "Segoe UI"}, S * .46, QFont::DemiBold, false, S * .03);
	const QFont tf = ov::kit::font({c.font, "Segoe UI"}, S * .55, QFont::Bold, false, S * .04);
	const QFontMetricsF vm(vf), lm(lf), tm(tf);
	const qreal I = c.icons ? S * .74 : 0, M = c.marks ? S * .8 : 0;
	const qreal line_h = std::max(vm.height(), I);

	// one stat's width in each layout
	auto label_text = [](const Item &i) { return i.label.toUpper(); };
	auto item_w_row = [&](const Item &i) {
		return (I ? I + S * .28 : 0) + vm.horizontalAdvance(i.value) + (c.labels ? S * .26 + lm.horizontalAdvance(label_text(i)) : 0);
	};
	const qreal tile_pad = S * .42;
	auto tile_w = [&](const Item &i) {
		qreal head = (I ? I * .7 + S * .2 : 0) + (c.labels ? lm.horizontalAdvance(label_text(i)) : 0);
		return std::max(head, vm.horizontalAdvance(i.value)) + tile_pad * 2;
	};
	const qreal tile_h = tile_pad * 2 + std::max(c.labels ? lm.height() : 0.0, I ? I * .7 : 0.0) + S * .18 + vm.height();
	auto marks_w = [&](const Group &g) {
		if (!M || g.marks.empty())
			return 0.0;
		return M + (g.marks.size() - 1) * M * 1.12 + S * .38;
	};

	// ---- measure: each group's box
	struct Placed {
		const Group *g;
		qreal w, h;
		int cols = 1;
		qreal cell_w = 0;
	};
	std::vector<Placed> placed;
	qreal W = 0, H = 0;
	const bool heads = c.layout != "row" && groups.size() > 1;
	const qreal head_h = heads ? std::max(lm.height(), M * .8) + S * .25 : 0;
	for (const Group &g : groups) {
		Placed p{&g, 0, 0};
		if (c.layout == "row") {
			qreal w = marks_w(g);
			for (size_t k = 0; k < g.items.size(); k++)
				w += item_w_row(g.items[k]) + (k ? gap : 0);
			p.w = w;
			p.h = line_h;
		} else if (c.layout == "column") {
			qreal lw = 0, vw = 0;
			for (const Item &i : g.items) {
				lw = std::max(lw, (I ? I + S * .3 : 0) + (c.labels ? lm.horizontalAdvance(label_text(i)) : 0));
				vw = std::max(vw, vm.horizontalAdvance(i.value));
			}
			p.w = std::max(lw + S * .8 + vw, heads ? M + S * .3 + lm.horizontalAdvance(g.name.toUpper()) : 0.0);
			if (!heads && M && !g.marks.empty())
				p.w = std::max(p.w, marks_w(g));
			p.h = head_h + (!heads && M && !g.marks.empty() ? M + S * .3 : 0) + g.items.size() * line_h * 1.12 +
			      (g.items.empty() ? 0 : (g.items.size() - 1) * gap * .35);
		} else { // cards
			qreal cw = 0;
			for (const Item &i : g.items)
				cw = std::max(cw, tile_w(i));
			int n = (int)g.items.size();
			p.cols = std::clamp(c.cols > 0 ? c.cols : std::min(n, 4), 1, std::max(1, n));
			int rows = (n + p.cols - 1) / p.cols;
			p.cell_w = cw;
			p.w = p.cols * cw + (p.cols - 1) * gap * .5;
			p.h = head_h + (!heads && M && !g.marks.empty() ? M + S * .3 : 0) + rows * tile_h + (rows - 1) * gap * .5;
		}
		W = std::max(W, p.w);
		H += p.h;
		placed.push_back(p);
	}
	const qreal group_gap = c.layout == "row" ? S * .32 : gap;
	H += (placed.size() - 1) * group_gap;
	qreal title_h = 0;
	if (!c.title.trimmed().isEmpty()) {
		title_h = tm.height() + S * .3;
		W = std::max(W, tm.horizontalAdvance(c.title.trimmed().toUpper()));
		H += title_h;
	}
	const int iw = (int)std::ceil(W + 2 * pad + 2 * margin), ih = (int)std::ceil(H + 2 * pad + 2 * margin);
	if (iw <= 0 || ih <= 0 || iw > 8000 || ih > 8000)
		return {};

	QImage content = ov::kit::blank(iw, ih);
	QPainter g(&content);
	g.setRenderHint(QPainter::Antialiasing);
	g.setRenderHint(QPainter::TextAntialiasing);
	const QRectF panel(margin, margin, W + 2 * pad, H + 2 * pad);
	const qreal rad = std::clamp<qreal>(L.radius * scale, 0, std::min(panel.width(), panel.height()) / 2);
	if (L.bg_kind == "panel" && L.bg.alpha() > 0) {
		QPainterPath pp = ov::kit::rrect(panel, rad);
		if (L.shadow)
			g.drawImage(0, 0, ov::kit::shadow(pp, content.size(), QPointF(0, S * .08), (int)std::ceil(S * .35), QColor(0, 0, 0, 120)));
		g.fillPath(pp, L.bg);
		if (L.border.alpha())
			g.strokePath(pp, QPen(L.border, std::max<qreal>(1, scale)));
	}
	auto icon_col = [&](int stat) { return c.color_icons ? QColor(STAT_COLORS[stat]) : L.accent; };
	auto draw_marks = [&](const Group &gr, qreal x, qreal cy) {
		if (!M)
			return x;
		// side by side, a little apart
		for (int k = (int)gr.marks.size() - 1; k >= 0; k--)
			draw_mark(g, gr.marks[k], QRectF(x + k * M * 1.12, cy - M / 2, M, M));
		return gr.marks.empty() ? x : x + M + (gr.marks.size() - 1) * M * 1.12 + S * .38;
	};
	auto baseline = [&](qreal cy, const QFontMetricsF &fm) { return cy + (fm.ascent() - fm.descent()) / 2; };

	qreal y = margin + pad;
	const qreal x0 = margin + pad;
	if (title_h) {
		g.setFont(tf);
		g.setPen(L.accent);
		g.drawText(QPointF(x0, y + tm.ascent()), c.title.trimmed().toUpper());
		y += title_h;
	}
	for (const Placed &p : placed) {
		const Group &gr = *p.g;
		if (c.layout == "row") {
			const qreal cy = y + line_h / 2;
			qreal x = draw_marks(gr, x0, cy);
			for (size_t k = 0; k < gr.items.size(); k++) {
				const Item &i = gr.items[k];
				if (k)
					x += gap;
				if (I) {
					draw_icon(g, i.stat, QRectF(x, cy - I / 2, I, I), icon_col(i.stat));
					x += I + S * .28;
				}
				g.setFont(vf);
				g.setPen(L.text);
				g.drawText(QPointF(x, baseline(cy, vm)), i.value);
				x += vm.horizontalAdvance(i.value);
				if (c.labels) {
					x += S * .26;
					g.setFont(lf);
					g.setPen(L.label);
					g.drawText(QPointF(x, baseline(cy, vm)), label_text(i));
					x += lm.horizontalAdvance(label_text(i));
				}
			}
		} else {
			qreal yy = y;
			if (heads) {
				const qreal cy = yy + (head_h - S * .25) / 2;
				qreal x = x0;
				if (M && gr.pf >= 0) {
					draw_mark(g, gr.pf, QRectF(x, cy - M * .4, M * .8, M * .8));
					x += M * .8 + S * .3;
				}
				g.setFont(lf);
				g.setPen(L.label);
				g.drawText(QPointF(x, baseline(cy, lm)), gr.name.toUpper());
				yy += head_h;
			} else if (M && !gr.marks.empty()) {
				draw_marks(gr, x0, yy + M / 2);
				yy += M + S * .3;
			}
			if (c.layout == "column") {
				for (const Item &i : gr.items) {
					const qreal cy = yy + line_h * 1.12 / 2;
					qreal x = x0;
					if (I) {
						draw_icon(g, i.stat, QRectF(x, cy - I / 2, I, I), icon_col(i.stat));
						x += I + S * .3;
					}
					if (c.labels) {
						g.setFont(lf);
						g.setPen(L.label);
						g.drawText(QPointF(x, baseline(cy, lm)), label_text(i));
					}
					g.setFont(vf);
					g.setPen(L.text);
					g.drawText(QPointF(x0 + W - vm.horizontalAdvance(i.value), baseline(cy, vm)), i.value);
					yy += line_h * 1.12 + gap * .35;
				}
			} else { // cards
				const qreal tile_r = std::min<qreal>(rad, tile_h / 2);
				for (size_t k = 0; k < gr.items.size(); k++) {
					const Item &i = gr.items[k];
					const int col = (int)k % p.cols, row = (int)k / p.cols;
					const QRectF t(x0 + col * (p.cell_w + gap * .5), yy + row * (tile_h + gap * .5), p.cell_w, tile_h);
					if (L.bg_kind == "cards" && L.bg.alpha() > 0) {
						QPainterPath tp = ov::kit::rrect(t, tile_r);
						if (L.shadow)
							g.drawImage(0, 0, ov::kit::shadow(tp, content.size(), QPointF(0, S * .06), (int)std::ceil(S * .25),
										      QColor(0, 0, 0, 100)));
						g.fillPath(tp, L.bg);
						if (L.border.alpha())
							g.strokePath(tp, QPen(L.border, std::max<qreal>(1, scale)));
					}
					qreal x = t.x() + tile_pad;
					const qreal hy = t.y() + tile_pad + std::max(c.labels ? lm.height() : 0.0, I ? I * .7 : 0.0) / 2;
					if (I) {
						draw_icon(g, i.stat, QRectF(x, hy - I * .35, I * .7, I * .7), icon_col(i.stat));
						x += I * .7 + S * .2;
					}
					if (c.labels) {
						g.setFont(lf);
						g.setPen(L.label);
						g.drawText(QPointF(x, baseline(hy, lm)), label_text(i));
					}
					g.setFont(vf);
					g.setPen(L.text);
					g.drawText(QPointF(t.x() + tile_pad, t.bottom() - tile_pad - vm.descent()), i.value);
				}
			}
		}
		y += p.h + group_gap;
	}
	g.end();
	if (L.text_shadow)
		content = ov::kit::with_text_shadow(content, QPointF(0, S * .06), (int)std::ceil(S * .18), QColor(0, 0, 0, 230));
	if (!live && c.offline == "dim" && !c.test) {
		QImage dim = ov::kit::blank(iw, ih);
		QPainter d(&dim);
		d.setOpacity(.45);
		d.drawImage(0, 0, content);
		d.end();
		return dim;
	}
	return content;
}

// ------------------------------------------------------------------ the settings

QJsonObject Cfg::to_json() const
{
	QJsonObject o;
	o["stream"] = stream;
	o["screen"] = screen;
	o["stats"] = QJsonArray::fromStringList(stats);
	o["split"] = split;
	o["twitch"] = pf_on[TW];
	o["kick"] = pf_on[KK];
	o["youtube"] = pf_on[YT];
	o["liveOnly"] = live_only;
	o["offline"] = offline;
	o["test"] = test;
	o["layout"] = layout;
	o["cols"] = cols;
	o["theme"] = theme;
	o["font"] = font;
	o["bold"] = bold;
	o["size"] = size;
	o["labels"] = labels;
	o["icons"] = icons;
	o["marks"] = marks;
	o["compact"] = compact;
	o["seconds"] = seconds;
	o["title"] = title;
	o["text"] = text.name();
	o["label"] = label.name();
	o["accent"] = accent.name();
	o["bg"] = bg.name();
	o["bgAlpha"] = bg_a;
	o["bgKind"] = bg_kind;
	o["radius"] = radius;
	o["padding"] = padding;
	o["gap"] = gap;
	o["shadow"] = shadow;
	o["colorIcons"] = color_icons;
	o["winScale"] = win_scale;
	o["winOpacity"] = win_opacity;
	o["winHideCapture"] = win_hide_capture;
	o["winX"] = win_x;
	o["winY"] = win_y;
	o["winLocked"] = win_locked;
	return o;
}

void Cfg::read(const QJsonObject &o)
{
	auto b = [&](const char *k, bool &v) {
		if (o.value(k).isBool())
			v = o.value(k).toBool();
	};
	auto n = [&](const char *k, int &v, int lo, int hi) {
		if (o.value(k).isDouble())
			v = std::clamp((int)std::lround(o.value(k).toDouble()), lo, hi);
	};
	auto s = [&](const char *k, QString &v, std::initializer_list<const char *> allowed) {
		if (!o.value(k).isString())
			return;
		QString x = o.value(k).toString();
		if (std::any_of(allowed.begin(), allowed.end(), [&](const char *a) { return x == a; }))
			v = x;
	};
	auto col = [&](const char *k, QColor &v) {
		QColor x(o.value(k).toString());
		if (o.value(k).isString() && x.isValid())
			v = x;
	};
	b("stream", stream);
	b("screen", screen);
	if (o.value("stats").isArray()) {
		QStringList l;
		for (auto v : o.value("stats").toArray())
			for (const StatInfo &i : STATS)
				if (v.toString() == i.id && !l.contains(i.id))
					l << i.id;
		stats = l;
	}
	s("split", split, {"total", "each", "both"});
	b("twitch", pf_on[TW]);
	b("kick", pf_on[KK]);
	b("youtube", pf_on[YT]);
	b("liveOnly", live_only);
	s("offline", offline, {"show", "dim", "hide"});
	b("test", test);
	s("layout", layout, {"row", "column", "cards"});
	n("cols", cols, 0, 12);
	s("theme", theme, {"ink", "glass", "clean", "custom"});
	if (o.value("font").isString()) {
		QString f = o.value("font").toString().trimmed();
		font = f.isEmpty() || f.size() > 100 ? QString("Segoe UI") : f;
	}
	b("bold", bold);
	n("size", size, 10, 120);
	b("labels", labels);
	b("icons", icons);
	b("marks", marks);
	b("compact", compact);
	b("seconds", seconds);
	if (o.value("title").isString())
		title = o.value("title").toString().left(80);
	col("text", text);
	col("label", label);
	col("accent", accent);
	col("bg", bg);
	n("bgAlpha", bg_a, 0, 100);
	s("bgKind", bg_kind, {"none", "panel", "cards"});
	n("radius", radius, 0, 60);
	n("padding", padding, 0, 80);
	n("gap", gap, 0, 120);
	b("shadow", shadow);
	b("colorIcons", color_icons);
	n("winScale", win_scale, 25, 400);
	n("winOpacity", win_opacity, 10, 100);
	b("winHideCapture", win_hide_capture);
	n("winX", win_x, -100000, 100000);
	n("winY", win_y, -100000, 100000);
	b("winLocked", win_locked);
}

bool Cfg::has(int stat) const
{
	return stats.contains(STATS[stat].id);
}

} // namespace stats
