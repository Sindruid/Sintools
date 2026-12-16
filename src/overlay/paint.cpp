// Sintools' alerts' pictures (see paint.hpp). Sizes, colors and fonts are the page's
// (sources/alerts/), turned from CSS into pixels. The shared drawing kit is kit.hpp's.
#include "paint.hpp"
#include "images.hpp"
#include "util.hpp"

#include <obs-module.h>

#include <QDir>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QImageReader>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ov {

using namespace kit; // (rrect, shadow, font, grain ... : obs-shared/sintools-chat/kit.hpp)

// ------------------------------------------------------------------ alerts

namespace {

// up to two lines of `text` in `width`, the second cut with "…" (CSS -webkit-line-clamp: 2)
QStringList wrap2(const QString &text, const QFontMetricsF &fm, qreal width)
{
	QStringList words = text.simplified().split(' ', Qt::SkipEmptyParts), out;
	QString cur;
	int i = 0;
	for (; i < words.size(); i++) {
		QString next = cur.isEmpty() ? words[i] : cur + " " + words[i];
		if (!cur.isEmpty() && fm.horizontalAdvance(next) > width) {
			out << cur;
			cur.clear();
			if (out.size() == 1) {
				QString rest = QStringList(words.mid(i)).join(' ');
				out << fm.elidedText(rest, Qt::ElideRight, width);
				return out;
			}
		}
		cur = cur.isEmpty() ? words[i] : cur + " " + words[i];
	}
	if (!cur.isEmpty())
		out << fm.elidedText(cur, Qt::ElideRight, width);
	return out;
}

struct Seg {
	QString text;
	QFont font;
	QColor color;
};

qreal segs_width(const std::vector<Seg> &segs)
{
	qreal w = 0;
	for (auto &s : segs)
		w += QFontMetricsF(s.font).horizontalAdvance(s.text);
	return w;
}

void draw_segs(QPainter &g, const std::vector<Seg> &segs, qreal x, qreal base)
{
	for (auto &s : segs) {
		g.setFont(s.font);
		g.setPen(s.color);
		g.drawText(QPointF(x, base), s.text);
		x += QFontMetricsF(s.font).horizontalAdvance(s.text);
	}
}

qreal max_ascent(const std::vector<Seg> &segs)
{
	qreal a = 0;
	for (auto &s : segs)
		a = std::max(a, QFontMetricsF(s.font).ascent());
	return a;
}

void hints(QPainter &g)
{
	g.setRenderHint(QPainter::Antialiasing);
	g.setRenderHint(QPainter::TextAntialiasing);
	g.setRenderHint(QPainter::SmoothPixmapTransform);
}

QColor mix(const QColor &a, const QColor &b, double t)
{
	return QColor::fromRgbF((float)(a.redF() + (b.redF() - a.redF()) * t), (float)(a.greenF() + (b.greenF() - a.greenF()) * t),
				(float)(a.blueF() + (b.blueF() - a.blueF()) * t), (float)(a.alphaF() + (b.alphaF() - a.alphaF()) * t));
}

QStringList families(const QString &own, const QStringList &look)
{
	if (own.trimmed().isEmpty())
		return look;
	return QStringList{own.trimmed()} + look;
}

// Where the whole block (the picture above, then the card) goes in the source, by the alignment.
struct Place {
	int ox = 0, oy = 0, bw = 0;
	int halign = 1;
	int x(int w) const { return halign == 0 ? ox : halign == 2 ? ox + bw - w : ox + (bw - w) / 2; }
};
Place place(const AlertStyle &st, int W, int H, int blockW, int blockH)
{
	int m = (int)std::lround(28 * st.scale);
	Place p;
	p.bw = blockW;
	p.halign = st.halign;
	p.ox = st.halign == 0 ? m : st.halign == 2 ? W - m - blockW : (W - blockW) / 2;
	p.oy = st.valign == 0 ? m : st.valign == 2 ? H - m - blockH : (H - blockH) / 2;
	p.ox = std::max(0, p.ox); // (too big for the source: its start stays in, the rest is cut off)
	p.oy = std::max(0, p.oy);
	return p;
}

void image_layer(AlertCard &card, const std::shared_ptr<const Anim> &image, int x, int y)
{
	if (!image || image->frames.isEmpty())
		return;
	AlertLayer L{AlertLayer::Image, image->frames[0], x, y};
	if (image->frames.size() > 1)
		L.anim = image;
	card.layers.push_back(std::move(L));
}

std::shared_ptr<AlertCard> paper(const AlertText &a, const AlertStyle &st, int W, int H, const std::shared_ptr<const Anim> &image)
{
	const double s = st.scale;
	auto S = [s](double v) { return v * s; };
	const QColor PAPER = st.bg, INK = st.text, SUB = mix(st.text, st.bg, .42), RED = st.accent, BONE = st.bg.lighter(101);
	QFont nameF = font(families(st.font, BRUSH), S(58));
	std::vector<Seg> what;
	for (auto &[t, bold] : a.what)
		what.push_back({t.toUpper(),
				bold ? font(SERIF, S(22), QFont::DemiBold, false, S(22) * .12) : font(SERIF, S(22), QFont::Light, false, S(22) * .2),
				bold ? RED : SUB});
	QFont msgF = font(UI, S(21), QFont::DemiBold, true);
	QFontMetricsF nm(nameF), mm(msgF);

	// the seal: letters stacked upright, 34px, 14 10 padding (none when its text is empty)
	QFont sealF = font(SERIF, S(34), QFont::DemiBold);
	QString seal = a.seal.left(6);
	qreal step = S(34) - S(34) * .06;
	int sw = seal.isEmpty() ? 0 : (int)std::ceil(S(54)), sh = seal.isEmpty() ? 0 : (int)std::ceil(S(28) + seal.size() * step);
	int gapSeal = seal.isEmpty() ? 0 : (int)std::lround(S(26));

	// the strip: 18 40 20 34 padding, content at most 760 wide, and never wider than the source
	int m = (int)std::lround(S(28));
	qreal room = std::max<qreal>(S(120), W - 2 * m - sw - gapSeal - S(74) - 2);
	QString name = nm.elidedText(a.name, Qt::ElideRight, room);
	qreal nameW = nm.horizontalAdvance(name), whatW = segs_width(what);
	qreal msgW = a.msg.isEmpty() ? 0 : mm.horizontalAdvance(a.msg.simplified());
	qreal cw = std::min(room, std::max(nameW, std::min<qreal>(S(760), std::max(whatW, msgW))));
	QStringList msg = a.msg.isEmpty() ? QStringList() : wrap2(a.msg, mm, cw);
	qreal msgLH = S(21) * 1.35, whatLH = S(22) * 1.2;
	int bw = (int)std::ceil(cw + S(74));
	int bh = (int)std::ceil(S(18) + S(58) + S(8) + whatLH + (msg.isEmpty() ? 0 : S(10) + msg.size() * msgLH) + S(20));

	int cardW = sw + gapSeal + bw, cardH = std::max(sh, bh);
	int imgW = image && !image->frames.isEmpty() ? image->frames[0].width() : 0;
	int imgH = imgW ? image->frames[0].height() : 0;
	int gap = imgH ? (int)std::lround(S(14)) : 0;
	Place P = place(st, W, H, std::max(cardW, imgW), imgH + gap + cardH);
	int x0 = P.x(cardW), top = P.oy + imgH + gap;
	auto card = std::make_shared<AlertCard>();
	image_layer(*card, image, P.x(imgW), P.oy);

	if (sw) { // seal
		AlertLayer L{AlertLayer::Seal, blank(sw, sh), x0, top + (cardH - sh) / 2};
		QPainter g(&L.img);
		hints(g);
		QRectF r(0, 0, sw, sh);
		g.fillPath(rrect(r, S(5), S(3), S(6), S(4)), RED);
		g.fillPath(rrect(r.adjusted(S(3), S(3), -S(3), -S(3)), S(2), 0, S(3), S(1)), BONE);
		QPainterPath in6 = rrect(r.adjusted(S(6), S(6), -S(6), -S(6)), 0, 0, 0, 0);
		g.fillPath(in6, RED);
		g.save();
		g.setClipPath(in6);
		g.fillRect(r, QBrush(blotch()));
		g.restore();
		g.setFont(sealF);
		g.setPen(BONE);
		QFontMetricsF sm(sealF);
		for (int i = 0; i < seal.size(); i++) {
			QString c = seal.mid(i, 1);
			qreal cx = (sw - sm.horizontalAdvance(c)) / 2;
			qreal ctop = S(14) + i * step;
			g.drawText(QPointF(cx, ctop + (S(34) - (sm.ascent() + sm.descent())) / 2 + sm.ascent()), c);
		}
		card->layers.push_back(std::move(L));
	}
	{ // strip, with its shadow (0 4px 22px rgba(0,0,0,.38))
		const int MG = (int)std::ceil(S(36));
		int sx = x0 + sw + gapSeal, sy = top + (cardH - bh) / 2;
		AlertLayer L{AlertLayer::Strip, blank(bw + 2 * MG, bh + 2 * MG), sx - MG, sy - MG};
		L.bx = MG;
		L.bw = bw;
		QRectF box(MG, MG, bw, bh);
		QPainterPath path = rrect(box, S(3), S(10), S(4), S(8));
		QPainter g(&L.img);
		g.drawImage(0, 0, shadow(path, L.img.size(), QPointF(0, S(4)), (int)std::lround(S(22)), QColor(0, 0, 0, 97)));
		hints(g);
		g.fillPath(path, PAPER);
		g.save();
		g.setClipPath(path);
		g.fillRect(box, QBrush(grain()));
		g.restore();
		qreal x = MG + S(34), y = MG + S(18);
		g.setFont(nameF);
		g.setPen(INK);
		g.drawText(QPointF(x, y + (S(58) - (nm.ascent() + nm.descent())) / 2 + nm.ascent()), name);
		y += S(58) + S(8);
		qreal wa = max_ascent(what);
		draw_segs(g, what, x, y + (whatLH - wa * 1.25) / 2 + wa);
		y += whatLH;
		if (!msg.isEmpty()) {
			y += S(10);
			g.setFont(msgF);
			g.setPen(INK);
			for (auto &l : msg) {
				g.drawText(QPointF(x, y + (msgLH - (mm.ascent() + mm.descent())) / 2 + mm.ascent()), l);
				y += msgLH;
			}
		}
		card->layers.push_back(std::move(L));
	}
	return card;
}

std::shared_ptr<AlertCard> onyx(const AlertText &a, const AlertStyle &st, int W, int H, const std::shared_ptr<const Anim> &image)
{
	const double s = st.scale;
	auto S = [s](double v) { return v * s; };
	const QColor TEXT = st.text, MSG = mix(st.text, QColor(0, 0, 0), .12), DIM = mix(st.text, QColor(0, 0, 0), .36), RULE = st.accent;
	const QColor SHADOW(0, 0, 0, 179); // text-shadow 0 1px 2px rgba(0,0,0,.7)
	QFont nameF = font(families(st.font, {"Cormorant Garamond Light", "Cormorant Garamond", "Georgia"}), S(46), QFont::Light, false, S(46) * .03);
	std::vector<Seg> what;
	for (auto &[t, bold] : a.what)
		what.push_back({t.toUpper(),
				bold ? font(UI, S(12.5), QFont::DemiBold, false, S(12.5) * .26)
				     : font({"Segoe UI Semilight", "Segoe UI"}, S(12.5), QFont::Light, false, S(12.5) * .32),
				bold ? TEXT : DIM});
	QFont msgF = font(UI, S(17), QFont::Normal, true);
	QFontMetricsF nm(nameF), mm(msgF);
	qreal nameLH = S(46) * 1.05, whatLH = S(12.5) * 1.2, msgLH = S(17) * 1.4;
	int m = (int)std::lround(S(28));
	qreal room = std::max<qreal>(S(120), W - 2 * m - S(180) - 2);
	QString name = nm.elidedText(a.name, Qt::ElideRight, room);
	qreal nameW = nm.horizontalAdvance(name), whatW = std::min(room, segs_width(what));
	QStringList msg = a.msg.isEmpty() ? QStringList() : wrap2(a.msg, mm, std::min(room, S(560)));
	qreal msgW = 0;
	for (auto &l : msg)
		msgW = std::max(msgW, mm.horizontalAdvance(l));
	qreal cw = std::min<qreal>(std::min(room, S(760)), std::max({nameW, whatW, msgW}));
	int bw = (int)std::ceil(cw + S(180));
	qreal content = nameLH + S(12) + S(1.5) + S(11) + whatLH + (msg.isEmpty() ? 0 : S(10) + msg.size() * msgLH);
	int bh = (int)std::ceil(S(20) + content + S(24));
	int pad = (int)std::lround(S(10)); // the scrim reaches this far past the box, above and below
	int imgW = image && !image->frames.isEmpty() ? image->frames[0].width() : 0;
	int imgH = imgW ? image->frames[0].height() : 0;
	int gap = imgH ? (int)std::lround(S(6)) : 0;
	Place P = place(st, W, H, std::max(bw, imgW), imgH + gap + bh + 2 * pad);
	int sx = P.x(bw), sy = P.oy + imgH + gap + pad;
	qreal cx = sx + bw / 2.0;
	auto card = std::make_shared<AlertCard>();
	card->onyx = true;
	image_layer(*card, image, P.x(imgW), P.oy);

	if (st.scrim > 0) { // radial-gradient(closest-side, rgba(bg,.55), rgba(bg,.3) 55%, transparent); bg 050303 by default
		int h = bh + 2 * pad;
		double k = st.scrim / 100.0;
		AlertLayer L{AlertLayer::Scrim, blank(bw, h), sx, sy - pad};
		for (int y = 0; y < h; y++) {
			auto *row = reinterpret_cast<QRgb *>(L.img.scanLine(y));
			for (int x = 0; x < bw; x++) {
				double dx = (x + .5 - bw / 2.0) / (bw / 2.0), dy = (y + .5 - h / 2.0) / (h / 2.0);
				double r = std::sqrt(dx * dx + dy * dy);
				double al = r < .55 ? .55 + (.3 - .55) * (r / .55) : r < 1 ? .3 * (1 - (r - .55) / .45) : 0;
				al = std::min(1.0, al * k);
				row[x] = qRgba(qRound(st.bg.red() * al), qRound(st.bg.green() * al), qRound(st.bg.blue() * al), qRound(al * 255));
			}
		}
		card->layers.push_back(std::move(L));
	}
	const int MG = 4; // room for the text shadow
	auto text_layer = [&](AlertLayer::Kind k, qreal w, qreal h, qreal y, auto paint) {
		int iw = (int)std::ceil(w) + 2 * MG, ih = (int)std::ceil(h) + 2 * MG;
		AlertLayer L{k, blank(iw, ih), (int)std::lround(cx - w / 2) - MG, (int)std::lround(y) - MG};
		{
			QPainter g(&L.img);
			hints(g);
			paint(g, (qreal)MG, (qreal)MG);
		}
		L.img = with_text_shadow(L.img, QPointF(0, 1), 2, SHADOW);
		card->layers.push_back(std::move(L));
	};
	qreal y = sy + S(20);
	text_layer(AlertLayer::Name, nameW, nameLH, y, [&](QPainter &g, qreal x, qreal t) {
		g.setFont(nameF);
		g.setPen(TEXT);
		g.drawText(QPointF(x, t + (nameLH - (nm.ascent() + nm.descent())) / 2 + nm.ascent()), name);
	});
	y += nameLH + S(12);
	{
		int rw = (int)std::lround(S(36)), rh = std::max(2, (int)std::ceil(S(2)));
		AlertLayer L{AlertLayer::Rule, blank(rw, rh), (int)std::lround(cx - rw / 2.0), (int)std::lround(y)};
		QPainter g(&L.img);
		g.fillRect(QRectF(0, 0, rw, S(1.5)), RULE);
		card->layers.push_back(std::move(L));
	}
	y += S(1.5) + S(11);
	text_layer(AlertLayer::What, whatW, whatLH, y, [&](QPainter &g, qreal x, qreal t) {
		qreal wa = max_ascent(what);
		draw_segs(g, what, x, t + (whatLH - wa * 1.3) / 2 + wa);
	});
	y += whatLH;
	if (!msg.isEmpty()) {
		y += S(10);
		text_layer(AlertLayer::Msg, msgW, msg.size() * msgLH, y, [&](QPainter &g, qreal x, qreal t) {
			g.setFont(msgF);
			g.setPen(MSG);
			for (auto &l : msg) {
				qreal lx = x + (msgW - mm.horizontalAdvance(l)) / 2; // (centered)
				g.drawText(QPointF(lx, t + (msgLH - (mm.ascent() + mm.descent())) / 2 + mm.ascent()), l);
				t += msgLH;
			}
		});
	}
	return card;
}

} // namespace

AlertStyle default_alert_style(bool is_onyx)
{
	AlertStyle s;
	s.onyx = is_onyx;
	s.accent = is_onyx ? QColor(0xc4, 0x2a, 0x1f) : QColor(0xa8, 0x26, 0x1e);
	s.text = is_onyx ? QColor(0xec, 0xe4, 0xde) : QColor(0x15, 0x12, 0x13);
	s.bg = is_onyx ? QColor(0x05, 0x03, 0x03) : QColor(0xed, 0xe5, 0xd7);
	return s;
}

std::shared_ptr<AlertCard> paint_alert(const AlertText &a, const AlertStyle &st, int w, int h, const std::shared_ptr<const Anim> &image)
{
	return st.onyx ? onyx(a, st, w, h, image) : paper(a, st, w, h, image);
}

QImage alert_still(const AlertCard &card, int w, int h)
{
	QImage out = blank(w, h);
	QPainter g(&out);
	g.setRenderHint(QPainter::SmoothPixmapTransform);
	g.setRenderHint(QPainter::Antialiasing);
	for (const AlertLayer &l : card.layers) {
		if (l.kind == AlertLayer::Seal) { // (it settles turned 2 degrees)
			g.save();
			g.translate(l.x + l.img.width() / 2.0, l.y + l.img.height() / 2.0);
			g.rotate(-2);
			g.drawImage(QPointF(-l.img.width() / 2.0, -l.img.height() / 2.0), l.img);
			g.restore();
		} else {
			g.drawImage(l.x, l.y, l.img);
		}
	}
	return out;
}

namespace {

// ---- WebM (Matroska): EBML elements, walked down to Info (its length) and the video track (its size)

struct Ebml {
	const uint8_t *p;
	size_t n;
	// a variable-length number at `at`: its value (`keep`: with the length marker, as IDs are) and length
	bool vint(size_t at, uint64_t &v, int &len, bool keep) const
	{
		if (at >= n || !p[at])
			return false;
		len = 1;
		while (!(p[at] & (0x80 >> (len - 1))))
			len++;
		if (len > 8 || at + len > n)
			return false;
		v = keep ? p[at] : p[at] & (0xFF >> len);
		for (int i = 1; i < len; i++)
			v = v << 8 | p[at + i];
		if (!keep && v == (1ull << (7 * len)) - 1)
			v = UINT64_MAX; // unknown size: to the end
		return true;
	}
	uint64_t uint(size_t at, size_t len) const
	{
		uint64_t v = 0;
		for (size_t i = 0; i < len && i < 8; i++)
			v = v << 8 | p[at + i];
		return v;
	}
	double flt(size_t at, size_t len) const
	{
		uint64_t b = uint(at, len);
		if (len == 4) {
			uint32_t u = (uint32_t)b;
			float f;
			memcpy(&f, &u, 4);
			return f;
		}
		double d;
		memcpy(&d, &b, 8);
		return len == 8 ? d : 0;
	}
};

void walk_webm(const Ebml &e, size_t at, size_t end, VideoInfo &vi, uint64_t &scale, double &dur, int depth)
{
	while (at < end && depth < 6) {
		uint64_t id, size;
		int il, sl;
		if (!e.vint(at, id, il, true) || !e.vint(at + il, size, sl, false))
			return;
		size_t body = at + il + sl;
		size_t stop = size == UINT64_MAX || body + size > end ? end : body + (size_t)size;
		switch (id) {
		case 0x18538067: // Segment
		case 0x1549A966: // Info
		case 0x1654AE6B: // Tracks
		case 0xAE:       // TrackEntry
		case 0xE0:       // Video
			walk_webm(e, body, stop, vi, scale, dur, depth + 1);
			break;
		case 0x2AD7B1: // TimecodeScale (ns per tick)
			scale = e.uint(body, stop - body);
			break;
		case 0x4489: // Duration (ticks)
			dur = e.flt(body, stop - body);
			break;
		case 0xB0: // PixelWidth
			if (!vi.w)
				vi.w = (int)e.uint(body, stop - body);
			break;
		case 0xBA: // PixelHeight
			if (!vi.h)
				vi.h = (int)e.uint(body, stop - body);
			break;
		case 0x1F43B675: // Cluster: the frames, past everything wanted
			if (vi.w && vi.h)
				return;
			break;
		}
		at = stop;
	}
}

// ---- MP4: boxes, walked down to mvhd (its length) and the first tkhd with a size (the video track)

uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

void walk_mp4(const uint8_t *p, size_t at, size_t end, VideoInfo &vi, int depth)
{
	while (at + 8 <= end && depth < 6) {
		uint64_t size = be32(p + at);
		size_t head = 8;
		if (size == 1 && at + 16 <= end) {
			size = (uint64_t)be32(p + at + 8) << 32 | be32(p + at + 12);
			head = 16;
		} else if (size == 0) {
			size = end - at;
		}
		if (size < head || at + size > end)
			return;
		const uint8_t *t = p + at + 4, *b = p + at + head;
		size_t bn = (size_t)size - head;
		if (!memcmp(t, "moov", 4) || !memcmp(t, "trak", 4)) {
			walk_mp4(p, at + head, at + (size_t)size, vi, depth + 1);
		} else if (!memcmp(t, "mvhd", 4) && bn >= 32) {
			bool v1 = b[0] == 1;
			uint32_t scale = be32(b + (v1 ? 20 : 12));
			uint64_t d = v1 ? (uint64_t)be32(b + 24) << 32 | be32(b + 28) : be32(b + 16);
			if (scale && d < (1ull << 40))
				vi.ms = (int)std::min<uint64_t>(d * 1000 / scale, 3600000);
		} else if (!memcmp(t, "tkhd", 4) && bn >= 84 && !vi.w) {
			int w = (int)(be32(b + bn - 8) >> 16), h = (int)(be32(b + bn - 4) >> 16);
			if (w > 0 && h > 0) {
				vi.w = w;
				vi.h = h;
			}
		}
		at += (size_t)size;
	}
}

} // namespace

bool probe_video(const QByteArray &bytes, VideoInfo &out)
{
	out = VideoInfo();
	const auto *p = reinterpret_cast<const uint8_t *>(bytes.constData());
	size_t n = (size_t)bytes.size();
	if (n >= 4 && !memcmp(p, "\x1A\x45\xDF\xA3", 4)) {
		Ebml e{p, n};
		uint64_t scale = 1000000;
		double dur = 0;
		walk_webm(e, 0, n, out, scale, dur, 0);
		if (dur > 0 && scale)
			out.ms = (int)std::min(dur * (double)scale / 1e6, 3600000.0);
	} else if (n >= 12 && !memcmp(p + 4, "ftyp", 4)) {
		walk_mp4(p, 0, n, out, 0);
	} else {
		return false;
	}
	return out.w > 0 && out.h > 0 && out.w <= 8192 && out.h <= 8192;
}

bool is_video_file(const QString &path)
{
	return path.endsWith(".webm", Qt::CaseInsensitive) || path.endsWith(".mp4", Qt::CaseInsensitive);
}

std::shared_ptr<const Anim> load_alert_video(const QString &path, int max_w, int max_h, bool still, VideoInfo *info)
{
	QFile f(path);
	if (path.isEmpty() || !f.open(QIODevice::ReadOnly) || f.size() > (64 << 20))
		return nullptr;
	VideoInfo vi;
	if (!probe_video(f.readAll(), vi))
		return nullptr;
	if (info)
		*info = vi;
	QSize to(vi.w, vi.h);
	if (to.width() > max_w || to.height() > max_h)
		to = to.scaled(std::max(1, max_w), std::max(1, max_h), Qt::KeepAspectRatio);
	QImage fr(to.expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
	fr.fill(Qt::transparent);
	if (still) {
		QPainter g(&fr);
		g.setRenderHint(QPainter::Antialiasing);
		g.setPen(Qt::NoPen);
		g.setBrush(QColor(20, 20, 24, 200));
		g.drawRoundedRect(QRectF(0, 0, to.width(), to.height()), 6, 6);
		double r = std::min(to.width(), to.height()) * .16;
		QPointF c(to.width() / 2.0, to.height() / 2.0);
		QPainterPath tri;
		tri.moveTo(c + QPointF(-r * .7, -r));
		tri.lineTo(c + QPointF(r, 0));
		tri.lineTo(c + QPointF(-r * .7, r));
		tri.closeSubpath();
		g.setBrush(QColor(255, 255, 255, 220));
		g.drawPath(tri);
	}
	auto a = std::make_shared<Anim>();
	a->frames.push_back(std::move(fr));
	a->ends_ms.push_back(100);
	return a;
}

std::shared_ptr<const Anim> load_alert_image(const QString &path, int max_w, int max_h)
{
	if (path.isEmpty())
		return nullptr;
	if (is_video_file(path))
		return load_alert_video(path, max_w, max_h, true);
	QImageReader r(path);
	r.setAllocationLimit(128);
	QSize full = r.size();
	if (!r.canRead())
		return nullptr;
	auto a = std::make_shared<Anim>();
	qint64 bytes = 0;
	int t = 0;
	while (true) {
		QImage f = r.read();
		if (f.isNull())
			break;
		if (!full.isValid())
			full = f.size();
		QSize to = f.size();
		if (to.width() > max_w || to.height() > max_h)
			to = to.scaled(std::max(1, max_w), std::max(1, max_h), Qt::KeepAspectRatio);
		QImage fr = (to == f.size() ? f : f.scaled(to, Qt::IgnoreAspectRatio, Qt::SmoothTransformation))
				    .convertToFormat(QImage::Format_ARGB32_Premultiplied);
		bytes += fr.sizeInBytes();
		int d = r.nextImageDelay();
		t += d > 10 ? d : 100;
		a->frames.push_back(std::move(fr));
		a->ends_ms.push_back(t);
		// (read() has moved on to the next frame already)
		if (!r.supportsAnimation() || a->frames.size() >= 300 || bytes > (96ll << 20) || !r.canRead())
			break;
	}
	if (a->frames.isEmpty())
		return nullptr;
	a->loop_ms = a->frames.size() > 1 ? t : 0;
	return a;
}


} // namespace ov
