// Sintools Goal (sintools_goal): one goal (goals.hpp) on stream, drawn natively.
//
// The bar or ring itself is data/goals.effect: distance fields, so it's sharp at any size, with the
// fill's easing, shine, stripes, glow, ticks and the celebration's flash worked out on the GPU every
// frame. The texts (title, numbers, foot, legend, milestone labels, the "+5" popups) are drawn with
// Qt on OBS's UI thread when they change, and uploaded once; while the numbers count up after a
// change they're drawn again about 30 times a second, and never otherwise.
//
// A source shows one goal, chosen in its properties; its own settings are only the goal, its width
// and the made-up progress for placing it. Everything else is the goal's, on the settings page, so
// the same goal looks the same in every scene. Its height follows from the goal's look.
#include "goals.hpp"
#include "feed.hpp"
#include "gfx.hpp"
#include "overlay/audio.hpp"
#include "settings.hpp"
#include "util.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <QBuffer>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QRandomGenerator>
#include <QTimer>

#include <atomic>
#include <cmath>
#include <map>
#include <mutex>

namespace goals {

namespace gfx = ov::gfx;
using ov::load_wav;
using ov::Pcm;

namespace {

const char *ID = "sintools_goal";

// ------------------------------------------------------------------ what the UI side hands the graphics side

struct Text {
	QImage img;
	float x = 0, y = 0, alpha = 1;
};

struct Popup {
	QImage img;
	float x = 0, y = 0; // where its centre starts
};

struct Frame {
	int w = 800, h = 100;
	bool ring = false;
	float rect[4] = {}, ring_g[4] = {}, radius = 0, inset = 0;
	float track[4] = {}, fill_a[4] = {}, fill_b[4] = {}, pf[4][4] = {}, outline[4] = {}, outline_w = 0, glow = 0, glow_r = 0;
	float tick_c[4] = {};
	float fx[3] = {}; // shine, stripes, gloss
	bool panel = false;
	float panel_rect[4] = {}, panel_r = 0, panel_c[4] = {};
	float ticks[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
	std::vector<Text> texts;
	float prog = 0, ends[3] = {};
	float anim_ms = 1100;
	bool snap = false;
	int hide_ms = 0;
	bool wake = false; // a change: show it (hide when idle)
	bool preview = false;
	// celebrations
	float flash = 0; // start a flash this strong
	bool confetti = false;
	float conf_x = 0, conf_y = 0, conf_scale = 1;
	std::vector<QColor> conf_colors;
	std::vector<Popup> popups;
};

struct Shared {
	std::mutex mu;
	std::unique_ptr<Frame> next; // the newest (only it matters)
	bool texts_only = false;     // next only changes the texts (a count-up)
	std::atomic<uint32_t> w{800}, h{100};
};

// ------------------------------------------------------------------ drawing text

QFont font_of(const Goal &g, double px, int weight_add = 0)
{
	QFont f(g.font);
	f.setPixelSize(std::max(4, (int)std::lround(px)));
	f.setWeight(static_cast<QFont::Weight>(std::clamp(g.weight + weight_add, 100, 900)));
	f.setHintingPreference(QFont::PreferNoHinting);
	f.setStyleStrategy(QFont::PreferAntialias);
	f.setFeature(QFont::Tag("tnum"), 1); // (every digit as wide: the numbers hold still while they count)
	return f;
}

struct TImg {
	QImage img;
	float pad = 0, adv = 0, h = 0; // the text starts pad in; adv, h: its box
};

TImg text_img(const QString &t, const QFont &f, const QColor &c, bool shadow)
{
	TImg o;
	if (t.isEmpty())
		return o;
	QFontMetricsF fm(f);
	o.adv = (float)fm.horizontalAdvance(t);
	o.h = (float)fm.height();
	float sh = shadow ? std::max(1.f, std::round(f.pixelSize() / 20.f)) : 0;
	o.pad = std::ceil(2 + sh * 2);
	QImage img((int)std::ceil(o.adv + o.pad * 2), (int)std::ceil(o.h + o.pad * 2), QImage::Format_ARGB32_Premultiplied);
	img.fill(Qt::transparent);
	QPainter p(&img);
	p.setRenderHint(QPainter::TextAntialiasing);
	p.setRenderHint(QPainter::Antialiasing);
	p.setFont(f);
	QPointF base(o.pad, o.pad + fm.ascent());
	if (shadow) { // a tight, hard drop shadow (no soft halo): readable over a bright game, and crisp
		p.setPen(QColor(0, 0, 0, 150));
		p.drawText(base + QPointF(0, sh), t);
	}
	p.setPen(c);
	p.drawText(base, t);
	p.end();
	o.img = img;
	return o;
}

// Each platform's part, as "■ Twitch 34  ■ Kick 12"
TImg legend_img(const Goal &g, const State &s, const QFont &f, const QColor &text, bool shadow)
{
	struct Item {
		QColor c;
		QString t;
	};
	std::vector<Item> items;
	for (int p = 0; p < PF_COUNT; p++) {
		bool counted = false;
		if (p < 3)
			for (int k = 0; k < KIND_COUNT; k++)
				counted = counted || g.w[k][p] > 0;
		if (!counted && std::fabs(s.part[p]) < 1e-9)
			continue;
		items.push_back({g.pf_c[p], (p == MAN ? QString("Other") : pf_name(p)) + "  " + fmt(g, s.part[p])});
	}
	TImg o;
	if (items.empty())
		return o;
	QFontMetricsF fm(f);
	float dot = std::round(f.pixelSize() * 0.5f), gap = f.pixelSize() * 0.45f, sp = f.pixelSize() * 1.2f;
	float sh = shadow ? std::max(1.f, std::round(f.pixelSize() / 20.f)) : 0;
	float w = 0;
	for (auto &it : items)
		w += dot + gap + (float)fm.horizontalAdvance(it.t) + sp;
	w -= sp;
	o.adv = w;
	o.h = (float)fm.height();
	o.pad = shadow ? 6 : 2;
	QImage img((int)std::ceil(w + o.pad * 2), (int)std::ceil(o.h + o.pad * 2), QImage::Format_ARGB32_Premultiplied);
	img.fill(Qt::transparent);
	QPainter p(&img);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::TextAntialiasing);
	p.setFont(f);
	float x = o.pad, base = o.pad + (float)fm.ascent();
	for (auto &it : items) {
		float cy = base - (float)fm.capHeight() / 2; // (centred on the capitals, not the line's box)
		QRectF sw(std::round(x), std::round(cy - dot / 2), dot, dot);
		p.setPen(Qt::NoPen);
		if (shadow)
			p.fillRect(sw.translated(0, sh), QColor(0, 0, 0, 150));
		p.fillRect(sw, it.c);
		x += dot + gap;
		if (shadow) {
			p.setPen(QColor(0, 0, 0, 150));
			p.drawText(QPointF(x, base + sh), it.t);
		}
		p.setPen(text);
		p.drawText(QPointF(x, base), it.t);
		x += (float)fm.horizontalAdvance(it.t) + sp;
	}
	p.end();
	o.img = img;
	return o;
}

void rgba(float *o, const QColor &c, float a = 1)
{
	o[0] = (float)c.redF();
	o[1] = (float)c.greenF();
	o[2] = (float)c.blueF();
	o[3] = a;
}

// ------------------------------------------------------------------ the layout

struct Layout {
	Frame f;
	float bar_x0 = 0, bar_x1 = 0, bar_y = 0, bar_h = 0; // the fill's extent (bar), for popups
};

// The goal at `shown` (the counted-up number), `w` wide. `reached_msg`: the numbers say reached_text.
Layout layout(const Goal &g, const View &v, const State &s, double shown, int W, bool reached_msg)
{
	Layout L;
	Frame &f = L.f;
	const bool ring = g.style == "ring", inside = g.style == "inside", side = g.style == "side";
	const float fs = (float)g.text_size, T = (float)g.thickness;
	// the margin around it all: the glow fades out within it (glow_r), so it never ends in an edge
	const float glow_r = g.glow > 0 ? std::clamp(T * 2.f, 14.f, 80.f) : 0;
	const float M = std::max(6.f, glow_r + 2);
	const float pad = g.panel ? (float)g.panel_pad : 0;
	const float gap = std::round(fs * 0.32f);
	const bool sh = g.shadow;
	W = std::clamp(W, 80, 4096);
	f.w = W;
	f.ring = ring;

	View vs = v;
	vs.value = shown;
	QString title = fill_text(g, vs, s, g.t_title);
	QString numbers = reached_msg && !g.reached_text.isEmpty() ? g.reached_text : fill_text(g, vs, s, g.t_numbers);
	QString foot = fill_text(g, vs, s, g.t_foot);
	QFont fmain = font_of(g, fs), fnum = font_of(g, fs, 100), fsmall = font_of(g, fs * 0.62f), ffoot = font_of(g, fs * 0.78f);
	QColor tc = g.text;
	TImg ti = text_img(title, fmain, tc, sh);
	TImg ni = text_img(numbers, fnum, tc, sh);
	QColor footc = tc;
	footc.setAlphaF(0.82f);
	TImg fi = text_img(foot, ffoot, footc, sh);
	TImg li = g.legend ? legend_img(g, s, ffoot, footc, sh) : TImg();
	// the numbers' widest (for side: the bar mustn't move while they count)
	View wide = v;
	wide.value = std::max({v.value, v.target, shown});
	float num_reserve = text_img(fill_text(g, wide, s, g.t_numbers), fnum, tc, false).adv;
	num_reserve = std::max(num_reserve, ni.adv);

	const float lh = std::ceil(fs * 1.25f), lhs = std::ceil(fs * 0.62f * 1.3f), lhf = std::ceil(fs * 0.78f * 1.3f);
	const float x0 = M + pad, x1 = W - M - pad;
	float y = M + pad;
	auto put = [&](const TImg &t, float x, float row_y, float row_h, float alpha = 1) {
		if (t.img.isNull())
			return;
		f.texts.push_back({t.img, std::round(x - t.pad), std::round(row_y + (row_h - t.h) / 2 - t.pad), alpha});
	};
	auto left = [&](const TImg &t, float row_y, float row_h) { put(t, x0, row_y, row_h); };
	auto right = [&](const TImg &t, float row_y, float row_h) { put(t, x1 - t.adv, row_y, row_h); };
	auto centre = [&](const TImg &t, float row_y, float row_h) { put(t, (W - t.adv) / 2, row_y, row_h); };
	const bool popups_room = g.popups && (inside || side || ring);
	if (popups_room)
		y += std::ceil(fs * 0.9f);

	float bx = x0, bw = x1 - x0, bh = T, by = 0;
	if (ring) {
		float D = std::max(20.f, x1 - x0);
		float cx = W / 2.f, cy = y + D / 2;
		f.ring_g[0] = cx;
		f.ring_g[1] = cy;
		f.ring_g[2] = D / 2 - T / 2;
		f.ring_g[3] = T;
		// the numbers in the middle (smaller when they'd touch the band), the title under the ring
		float room = std::max(10.f, (D - 2 * T) * 0.84f);
		if (ni.adv > room)
			ni = text_img(numbers, font_of(g, std::max(8.f, fs * room / ni.adv), 100), tc, sh);
		put(ni, cx - ni.adv / 2, cy - lh / 2, lh);
		y += D;
		if (!ti.img.isNull()) {
			y += gap;
			centre(ti, y, lh);
			y += lh;
		}
		L.bar_x0 = L.bar_x1 = cx;
		L.bar_y = cy - D / 2;
	} else if (inside) {
		bh = std::max(T, std::ceil(lh * 1.2f));
		by = y;
		float px = std::min(bh * 0.45f, 40.f) + g.inset;
		if (g.align == 1) {
			QString both = title.isEmpty() ? numbers : numbers.isEmpty() ? title : title + "  ·  " + numbers;
			TImg bi = text_img(both, fnum, tc, sh);
			put(bi, (W - bi.adv) / 2, by, bh);
		} else {
			put(ti, bx + px, by, bh);
			put(ni, bx + bw - px - ni.adv, by, bh);
		}
		y += bh;
	} else if (side) {
		float rh = std::max(lh, T);
		by = y + (rh - T) / 2;
		left(ti, y, rh);
		float tw = ti.img.isNull() ? 0 : ti.adv + gap * 1.5f;
		float nw = ni.img.isNull() ? 0 : num_reserve + gap * 1.5f;
		bx = x0 + tw;
		bw = std::max(20.f, x1 - nw - bx);
		right(ni, y, rh);
		y += rh;
	} else { // bar
		bool top = !ti.img.isNull() || (!ni.img.isNull() && g.align == 0);
		if (top) {
			if (g.align == 1)
				centre(ti, y, lh);
			else {
				left(ti, y, lh);
				right(ni, y, lh);
			}
			y += lh + gap;
		}
		by = y;
		y += T;
	}
	if (!ring) {
		f.rect[0] = bx;
		f.rect[1] = by;
		f.rect[2] = bw;
		f.rect[3] = bh;
		L.bar_x0 = bx + g.inset;
		L.bar_x1 = bx + bw - g.inset;
		L.bar_y = by;
		L.bar_h = bh;
	}
	// the milestones' labels, under the bar
	if (!ring && g.ticks && g.tick_labels && !v.ticks.empty()) {
		y += std::round(gap * 0.5f);
		float last_end = -1e9f;
		for (size_t i = 0; i < v.ticks.size() && i < 8; i++) {
			const Milestone &m = g.milestones[v.tick_ms[i]];
			bool passed = v.value >= m.at;
			QString t = m.label.isEmpty() ? fmt(g, m.at) : m.label;
			QColor c = tc;
			c.setAlphaF(passed ? 1.f : 0.55f); // (passed: bright, still to come: dim)
			TImg li2 = text_img(t, fsmall, c, sh);
			float cx = L.bar_x0 + (float)v.ticks[i] * (L.bar_x1 - L.bar_x0);
			float lx = std::clamp(cx - li2.adv / 2, x0, x1 - li2.adv);
			if (lx < last_end + fs * 0.4f)
				continue; // (too close to the one before)
			put(li2, lx, y, lhs);
			last_end = lx + li2.adv;
		}
		y += lhs;
	}
	if (!ring && g.style == "bar" && g.align == 1 && !ni.img.isNull()) {
		y += gap;
		centre(ni, y, lh);
		y += lh;
	}
	// the foot and the legend
	bool centred = g.align == 1 || ring;
	if (!fi.img.isNull() || !li.img.isNull()) {
		y += gap;
		if (!centred && !fi.img.isNull() && !li.img.isNull() && fi.adv + li.adv + fs < x1 - x0) {
			left(fi, y, lhf);
			right(li, y, lhf);
			y += lhf;
		} else {
			for (const TImg *t : {&fi, &li}) {
				if (t->img.isNull())
					continue;
				if (centred)
					centre(*t, y, lhf);
				else
					left(*t, y, lhf);
				y += lhf + (t == &fi && !li.img.isNull() ? gap * 0.4f : 0);
			}
		}
	}
	f.h = (int)std::ceil(y + pad + M);

	// the look
	f.radius = g.radius / 100.f * (ring ? T : bh) / 2;
	f.inset = (float)g.inset;
	QColor tr = g.track;
	rgba(f.track, tr, g.track_a / 100.f);
	rgba(f.fill_a, g.fill, g.gradient ? 1 : 0);
	rgba(f.fill_b, g.gradient ? g.fill2 : g.fill);
	for (int p = 0; p < PF_COUNT; p++)
		rgba(f.pf[p], g.pf_c[p], p == 0 && g.split ? 1 : 0);
	rgba(f.outline, g.outline_c, g.outline_a / 100.f);
	f.outline_w = (float)g.outline;
	f.glow = g.glow / 100.f;
	f.glow_r = glow_r;
	rgba(f.tick_c, tc, g.ticks ? 0.45f : 0);
	f.fx[0] = g.shine ? 1 : 0;
	f.fx[1] = g.stripes ? 1 : 0;
	f.fx[2] = g.gloss ? 1 : 0;
	f.panel = g.panel;
	if (g.panel) {
		f.panel_rect[0] = M;
		f.panel_rect[1] = M;
		f.panel_rect[2] = W - 2 * M;
		f.panel_rect[3] = f.h - 2 * M;
		f.panel_r = (float)g.panel_radius;
		rgba(f.panel_c, g.panel_c, g.panel_a / 100.f);
	}
	for (size_t i = 0; i < v.ticks.size() && i < 8; i++)
		f.ticks[i] = g.ticks ? (float)v.ticks[i] : -1;
	f.prog = (float)v.frac;
	for (int p = 0; p < 3; p++)
		f.ends[p] = (float)v.ends[p];
	f.anim_ms = 1100.f * 100.f / g.speed;
	return L;
}

// ------------------------------------------------------------------ the UI side (UI thread only)

struct Cfg {
	QString goal;
	int width = 800;
	bool test = false, preview = false;
};

double ease_out(double t)
{
	t = std::clamp(t, 0.0, 1.0);
	return 1 - std::pow(1 - t, 4);
}

uint64_t g_last_sound_ms = 0; // (two sources showing one goal play its sound once)
QString g_last_sound_goal;

struct Ui : std::enable_shared_from_this<Ui> {
	std::weak_ptr<Shared> sh;
	obs_weak_source_t *weak = nullptr;
	Cfg cfg;
	std::optional<Goal> goal;
	State st;
	double test = 0;
	std::shared_ptr<Listener> listener;
	// the numbers' count-up
	double from_v = 0, to_v = 0;
	uint64_t t0 = 0;
	double dur = 1100;
	bool have = false;
	uint64_t reached_until = 0;
	QTimer *tick = nullptr, *demo = nullptr;
	State demo_st;
	int demo_i = 0;
	std::map<std::string, std::shared_ptr<Pcm>> sounds;

	~Ui()
	{
		delete tick;
		delete demo;
		obs_weak_source_release(weak);
	}

	const State &cur() const { return cfg.test ? demo_st : st; }

	double shown_now() const
	{
		double t = dur > 0 ? (double)(gfx::now_ms() - t0) / dur : 1;
		if (t >= 1)
			return to_v;
		double v = from_v + (to_v - from_v) * ease_out(t);
		// count in the steps the goal shows: whole numbers count as whole numbers
		auto whole = [](double x) { return std::fabs(x - std::round(x)) < 0.005; };
		double step = 1;
		if (goal && goal->decimals >= 0)
			step = std::pow(10.0, -goal->decimals);
		else if (!whole(from_v) || !whole(to_v))
			step = goal && goal->format == 1 ? 0.01 : 0.1;
		return std::round(v / step) * step;
	}

	void start()
	{
		std::weak_ptr<Ui> w = weak_from_this();
		listener = std::make_shared<Listener>();
		listener->on_change = [w](const Change &c) {
			if (auto u = w.lock())
				u->changed(c);
		};
		listen(listener);
		tick = new QTimer();
		tick->setInterval(33);
		QObject::connect(tick, &QTimer::timeout, [w] {
			if (auto u = w.lock())
				u->on_tick();
		});
	}

	void apply(const Cfg &c)
	{
		bool snap = !have || c.goal != cfg.goal || c.test != cfg.test;
		cfg = c;
		if (cfg.test && !demo) {
			std::weak_ptr<Ui> w = weak_from_this();
			demo = new QTimer();
			demo->setInterval(2200);
			QObject::connect(demo, &QTimer::timeout, [w] {
				if (auto u = w.lock())
					u->demo_step();
			});
			demo_st = State();
			demo->start();
		} else if (!cfg.test && demo) {
			delete demo;
			demo = nullptr;
		}
		reload(snap);
	}

	void reload(bool snap)
	{
		goal = goals::goal(cfg.goal);
		st = state(cfg.goal);
		test = test_offset(cfg.goal);
		if (!goal) {
			push_empty();
			return;
		}
		View v = view_of(*goal, cur(), cfg.test ? 0 : test);
		if (snap || !have) {
			from_v = to_v = v.value;
			t0 = 0;
			have = true;
		} else if (std::fabs(v.value - to_v) > 1e-9) {
			from_v = shown_now();
			to_v = v.value;
			t0 = gfx::now_ms();
			dur = 1100.0 * 100 / goal->speed;
			tick->start();
		}
		push(snap, true, nullptr);
	}

	void push_empty()
	{
		auto f = std::make_unique<Frame>();
		QFont font("Segoe UI");
		font.setPixelSize(22);
		TImg t = text_img("Pick a goal in this source's properties", font, QColor(255, 255, 255, 200), true);
		f->w = cfg.width;
		f->h = 60;
		f->texts.push_back({t.img, 10, 10, 1});
		f->snap = true;
		f->prog = 0;
		f->fx[0] = f->fx[1] = f->fx[2] = 0;
		f->track[3] = 0;
		f->preview = cfg.preview;
		send(std::move(f), false);
	}

	void send(std::unique_ptr<Frame> f, bool texts_only)
	{
		auto s = sh.lock();
		if (!s)
			return;
		s->w = (uint32_t)f->w;
		s->h = (uint32_t)f->h;
		std::lock_guard<std::mutex> g(s->mu);
		if (s->next && !s->texts_only) { // a full one waits: it keeps what it asked for
			if (texts_only) {
				s->next->texts = std::move(f->texts);
				return;
			}
			f->wake = f->wake || s->next->wake;
			f->snap = f->snap || s->next->snap;
			f->flash = std::max(f->flash, s->next->flash);
			if (!f->confetti && s->next->confetti) {
				f->confetti = true;
				f->conf_x = s->next->conf_x;
				f->conf_y = s->next->conf_y;
				f->conf_colors = s->next->conf_colors;
				f->conf_scale = s->next->conf_scale;
			}
			f->popups.insert(f->popups.begin(), s->next->popups.begin(), s->next->popups.end());
		}
		s->texts_only = texts_only;
		s->next = std::move(f);
	}

	// Lays it out and hands it over. `events`: the change that came (popup, celebration).
	void push(bool snap, bool full, const Change *c)
	{
		if (!goal)
			return;
		const Goal &g = *goal;
		View v = view_of(g, cur(), cfg.test ? 0 : test);
		uint64_t now = gfx::now_ms();
		Layout L = layout(g, v, cur(), shown_now(), cfg.width, now < reached_until);
		auto f = std::make_unique<Frame>(std::move(L.f));
		f->snap = snap;
		f->hide_ms = g.hide_idle * 1000;
		f->preview = cfg.preview;
		f->wake = c != nullptr;
		if (c && g.popups && c->amount > 0) {
			QString t = "+" + fmt(g, c->amount);
			if (!c->name.isEmpty())
				t += "  " + c->name;
			QFont pf = font_of(g, g.text_size * 0.8, 100);
			TImg pi = text_img(t, pf, g.text, true);
			Popup p;
			p.img = pi.img;
			if (f->ring) {
				p.x = f->ring_g[0];
				p.y = f->ring_g[1] - f->ring_g[2] - f->ring_g[3] / 2 - pi.h * 0.6f;
			} else {
				p.x = L.bar_x0 + (float)v.frac * (L.bar_x1 - L.bar_x0);
				p.y = L.bar_y - pi.h * 0.45f;
			}
			p.x = std::clamp(p.x, pi.adv / 2 + 4, f->w - pi.adv / 2 - 4);
			f->popups.push_back(p);
		}
		bool big = c && (c->reached || c->celebrate);
		bool mile = c && c->milestone >= 0 && g.milestone_fx;
		if ((big || mile) && (g.celebrate || (c && c->celebrate))) {
			f->flash = big ? 1.f : 0.55f;
			if (g.confetti && big) {
				f->confetti = true;
				if (f->ring) {
					f->conf_x = f->ring_g[0];
					f->conf_y = f->ring_g[1] - f->ring_g[2];
				} else {
					f->conf_x = L.bar_x0 + (float)std::max(v.frac, 0.5) * (L.bar_x1 - L.bar_x0);
					f->conf_y = L.bar_y + L.bar_h / 2;
				}
				f->conf_scale = std::max(0.6f, g.text_size / 26.f);
				f->conf_colors = {g.fill, g.gradient ? g.fill2 : g.fill.lighter(140), QColor(255, 255, 255), QColor("#ffd166")};
				if (g.split)
					for (int p = 0; p < 3; p++)
						f->conf_colors.push_back(g.pf_c[p]);
			}
		}
		send(std::move(f), !full);
	}

	void on_tick()
	{
		if (!goal) {
			tick->stop();
			return;
		}
		uint64_t now = gfx::now_ms();
		bool counting = now < t0 + (uint64_t)dur + 40;
		bool reached_msg = reached_until && now < reached_until + 40;
		if (!counting && !reached_msg) {
			tick->stop();
			if (reached_until) {
				reached_until = 0;
				push(false, true, nullptr); // (the numbers come back)
			}
			return;
		}
		push(false, false, nullptr);
	}

	void changed(const Change &c)
	{
		if (c.id != cfg.goal)
			return;
		if (c.gone) {
			goal.reset();
			push_empty();
			return;
		}
		if (cfg.test && !c.celebrate)
			return; // (made-up progress: the real one waits)
		goal = goals::goal(cfg.goal);
		st = state(cfg.goal);
		test = test_offset(cfg.goal);
		if (!goal)
			return;
		View v = view_of(*goal, cur(), cfg.test ? 0 : test);
		if (std::fabs(v.value - to_v) > 1e-9) {
			from_v = shown_now();
			to_v = v.value;
			t0 = gfx::now_ms();
			dur = 1100.0 * 100 / goal->speed;
		}
		if ((c.reached || c.celebrate) && !goal->reached_text.isEmpty() && goal->celebrate)
			reached_until = gfx::now_ms() + (uint64_t)dur + 3500;
		if (c.reached || c.celebrate || (c.milestone >= 0 && goal->milestone_fx))
			play_sound(c);
		tick->start();
		push(false, true, &c);
	}

	void play_sound(const Change &c)
	{
		if (!goal || !(goal->celebrate || c.celebrate) || goal->volume <= 0)
			return;
		obs_source_t *src = obs_weak_source_get_source(weak);
		if (!src)
			return;
		bool active = obs_source_active(src) || cfg.preview;
		uint64_t now = gfx::now_ms();
		if (active && !cfg.preview && !(g_last_sound_goal == c.id && now - g_last_sound_ms < 1500)) {
			std::string path = sound_path(*goal);
			std::shared_ptr<Pcm> pcm;
			if (!path.empty()) {
				auto it = sounds.find(path);
				if (it == sounds.end())
					it = sounds.emplace(path, load_wav(QString::fromStdString(path))).first;
				pcm = it->second;
			}
			if (pcm) {
				g_last_sound_goal = c.id;
				g_last_sound_ms = now;
				double v = goal->volume / 100.0;
				double gain = v * v * (c.reached || c.celebrate ? 1.0 : 0.7);
				obs_source_audio a = {};
				a.speakers = SPEAKERS_STEREO;
				a.format = AUDIO_FORMAT_FLOAT_PLANAR;
				a.samples_per_sec = pcm->rate;
				uint64_t ts = os_gettime_ns();
				const size_t CHUNK = 1024;
				std::vector<float> l(CHUNK), r(CHUNK);
				for (size_t off = 0; off < pcm->l.size(); off += CHUNK) {
					size_t n = std::min(CHUNK, pcm->l.size() - off);
					for (size_t i = 0; i < n; i++) {
						l[i] = std::clamp(pcm->l[off + i] * (float)gain, -1.f, 1.f);
						r[i] = std::clamp(pcm->r[off + i] * (float)gain, -1.f, 1.f);
					}
					a.data[0] = reinterpret_cast<const uint8_t *>(l.data());
					a.data[1] = reinterpret_cast<const uint8_t *>(r.data());
					a.frames = (uint32_t)n;
					a.timestamp = ts + (uint64_t)off * 1000000000ull / pcm->rate;
					obs_source_output_audio(src, &a);
				}
			}
		}
		obs_source_release(src);
	}

	// Made-up progress, for placing the source: someone counts every 2.2 s until the goal is
	// reached, then it starts over.
	void demo_step()
	{
		if (!goal)
			return;
		static const char *NAMES[] = {"PixelPanda", "moss_witch", "TurboGoose", "lunarlatte", "Crumbsworth", "velvetfox"};
		View before = view_of(*goal, demo_st);
		if (before.reached && goal->at_end == 0) {
			demo_st = State();
			Change c;
			c.id = cfg.goal;
			View v = view_of(*goal, demo_st);
			from_v = shown_now();
			to_v = v.value;
			t0 = gfx::now_ms();
			tick->start();
			push(false, true, &c);
			return;
		}
		double amt = std::max(goal->step, std::round(goal->target * (0.07 + 0.05 * (demo_i % 3)) / goal->step) * goal->step);
		int pf = demo_i % 3;
		demo_st.part[pf] += amt;
		demo_st.last_name = NAMES[demo_i % 6];
		demo_st.last_amount = amt;
		demo_i++;
		Change c;
		c.id = cfg.goal;
		c.amount = amt;
		c.pf = pf;
		c.name = demo_st.last_name;
		View after = view_of(*goal, demo_st);
		if (after.laps > before.laps || (!before.reached && after.reached))
			c.reached = true;
		from_v = shown_now();
		to_v = after.value;
		t0 = gfx::now_ms();
		dur = 1100.0 * 100 / goal->speed;
		if (c.reached && !goal->reached_text.isEmpty() && goal->celebrate)
			reached_until = gfx::now_ms() + (uint64_t)dur + 3500;
		tick->start();
		push(false, true, &c);
	}
};

// ------------------------------------------------------------------ the graphics side

struct GText {
	gs_texture_t *tex = nullptr;
	float x = 0, y = 0, alpha = 1;
};

struct GPopup {
	gs_texture_t *tex = nullptr;
	float x = 0, y = 0, w = 0, h = 0;
	uint64_t t0 = 0;
};

struct Piece {
	float x, y, vx, vy, rot, vr, w, h;
	int color;
	uint64_t t0;
};

struct GoalSrc {
	obs_source_t *self;
	std::shared_ptr<Shared> sh = std::make_shared<Shared>();
	std::shared_ptr<Ui> ui = std::make_shared<Ui>();
	obs_hotkey_id hk[3] = {OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID};

	// graphics thread
	gs_effect_t *eff = nullptr;
	Frame cur;
	bool has = false;
	std::vector<GText> texts;
	std::vector<GPopup> popups;
	std::vector<Piece> pieces;
	std::vector<gs_texture_t *> conf_tex;
	float prog_from = 0, prog_to = 0, ends_from[3] = {}, ends_to[3] = {};
	uint64_t anim_t0 = 0, flash_t0 = 0, last_ms = 0, wake_ms = 0;
	float flash_amt = 0, vis = 1;

	GoalSrc(obs_data_t *s, obs_source_t *src) : self(src)
	{
		ui->sh = sh;
		ui->weak = obs_source_get_weak_source(src);
		char *file = obs_module_file("goals.effect");
		obs_enter_graphics();
		char *err = nullptr;
		if (file)
			eff = gs_effect_create_from_file(file, &err);
		if (!eff)
			st::warn("goals: couldn't load goals.effect%s%s", err ? ": " : "", err ? err : "");
		obs_leave_graphics();
		bfree(err);
		bfree(file);
		std::weak_ptr<Ui> w = ui;
		ov::on_ui([w] {
			if (auto u = w.lock())
				u->start();
		});
		update(s);
		register_keys(src);
	}

	~GoalSrc()
	{
		for (obs_hotkey_id id : hk)
			if (id != OBS_INVALID_HOTKEY_ID)
				obs_hotkey_unregister(id);
		obs_enter_graphics();
		clear_tex();
		for (auto &t : conf_tex)
			gfx::free_tex(t);
		obs_leave_graphics();
		// (the Ui goes on the UI thread: its timers are there)
		auto u = std::move(ui);
		ov::on_ui([u]() mutable { u.reset(); });
	}

	void clear_tex()
	{
		for (auto &t : texts)
			gfx::free_tex(t.tex);
		texts.clear();
		for (auto &p : popups)
			gfx::free_tex(p.tex);
		popups.clear();
	}

	void register_keys(obs_source_t *src)
	{
		struct K {
			const char *name, *desc;
			int what;
		};
		const K keys[] = {{"sintools_goal.add", "Goal: add one step", 0},
				  {"sintools_goal.take", "Goal: take one step off", 1},
				  {"sintools_goal.reset", "Goal: start it over (back to 0)", 2}};
		for (int i = 0; i < 3; i++) {
			hk[i] = obs_hotkey_register_source(src, keys[i].name, keys[i].desc,
							   [](void *d, obs_hotkey_id id, obs_hotkey_t *, bool pressed) {
								   if (!pressed)
									   return;
								   auto *gs = static_cast<GoalSrc *>(d);
								   int what = id == gs->hk[0] ? 0 : id == gs->hk[1] ? 1 : 2;
								   std::weak_ptr<Ui> w = gs->ui;
								   ov::on_ui([w, what] {
									   auto u = w.lock();
									   if (!u || !u->goal)
										   return;
									   if (what == 2)
										   reset(u->cfg.goal);
									   else
										   add(u->cfg.goal, what == 0 ? u->goal->step : -u->goal->step);
								   });
							   },
							   this);
		}
	}

	void update(obs_data_t *s)
	{
		Cfg c;
		c.goal = QString::fromStdString(st::str(s, "goal"));
		c.width = (int)std::clamp<long long>(obs_data_get_int(s, "width"), 80, 4096);
		c.test = obs_data_get_bool(s, "test");
		c.preview = obs_data_get_bool(s, "preview");
		std::weak_ptr<Ui> w = ui;
		ov::on_ui([w, c] {
			if (auto u = w.lock())
				u->apply(c);
		});
	}

	void set_f(const char *n, float v) { gs_effect_set_float(gs_effect_get_param_by_name(eff, n), v); }
	void set_v2(const char *n, float x, float y)
	{
		vec2 v;
		vec2_set(&v, x, y);
		gs_effect_set_vec2(gs_effect_get_param_by_name(eff, n), &v);
	}
	void set_v4(const char *n, const float *a)
	{
		vec4 v;
		vec4_set(&v, a[0], a[1], a[2], a[3]);
		gs_effect_set_vec4(gs_effect_get_param_by_name(eff, n), &v);
	}
	void set_v4(const char *n, float x, float y, float z, float w)
	{
		float a[4] = {x, y, z, w};
		set_v4(n, a);
	}

	float eased(uint64_t now)
	{
		float t = cur.anim_ms > 0 ? (float)(now - anim_t0) / cur.anim_ms : 1;
		t = gfx::clamp01(t);
		return 1 - std::pow(1 - t, 4.f);
	}

	void take(uint64_t now)
	{
		std::unique_ptr<Frame> nf;
		bool texts_only = false;
		{
			std::lock_guard<std::mutex> g(sh->mu);
			nf = std::move(sh->next);
			texts_only = sh->texts_only;
			sh->texts_only = false;
		}
		if (!nf)
			return;
		// the texts
		for (auto &t : texts)
			gfx::free_tex(t.tex);
		texts.clear();
		for (auto &t : nf->texts) {
			GText g;
			g.tex = gfx::upload(t.img);
			g.x = t.x;
			g.y = t.y;
			g.alpha = t.alpha;
			texts.push_back(g);
		}
		nf->texts.clear();
		if (texts_only && has) {
			return; // (a count-up: only the numbers moved)
		}
		// the fill: from where it is now
		float e = has ? eased(now) : 1;
		float p_now = prog_from + (prog_to - prog_from) * e;
		float en[3];
		for (int i = 0; i < 3; i++)
			en[i] = ends_from[i] + (ends_to[i] - ends_from[i]) * e;
		bool snap = nf->snap || !has;
		if (snap) {
			prog_from = prog_to = nf->prog;
			for (int i = 0; i < 3; i++)
				ends_from[i] = ends_to[i] = nf->ends[i];
		} else if (std::fabs(nf->prog - prog_to) > 1e-5f || std::fabs(nf->ends[0] - ends_to[0]) > 1e-5f ||
			   std::fabs(nf->ends[1] - ends_to[1]) > 1e-5f || std::fabs(nf->ends[2] - ends_to[2]) > 1e-5f) {
			prog_from = p_now;
			prog_to = nf->prog;
			for (int i = 0; i < 3; i++) {
				ends_from[i] = en[i];
				ends_to[i] = nf->ends[i];
			}
			anim_t0 = now;
		}
		if (nf->wake || !has)
			wake_ms = now;
		if (nf->flash > 0) {
			flash_t0 = now;
			flash_amt = nf->flash;
		}
		for (auto &p : nf->popups) {
			GPopup g;
			g.tex = gfx::upload(p.img);
			g.w = (float)p.img.width();
			g.h = (float)p.img.height();
			g.x = p.x;
			g.y = p.y;
			g.t0 = now + (uint64_t)(popups.size() > 0 ? 120 : 0);
			popups.push_back(g);
		}
		nf->popups.clear();
		if (nf->confetti) {
			for (auto &t : conf_tex)
				gfx::free_tex(t);
			conf_tex.clear();
			for (const QColor &c : nf->conf_colors) {
				QImage img(8, 8, QImage::Format_ARGB32_Premultiplied);
				img.fill(c);
				conf_tex.push_back(gfx::upload(img));
			}
			auto *rng = QRandomGenerator::global();
			for (int i = 0; i < 70; i++) {
				Piece p;
				double a = (-90 + (rng->generateDouble() - .5) * 150) * 3.14159265 / 180;
				double sp = (380 + rng->generateDouble() * 520) * nf->conf_scale;
				p.x = nf->conf_x + (float)((rng->generateDouble() - .5) * 30);
				p.y = nf->conf_y;
				p.vx = (float)(std::cos(a) * sp);
				p.vy = (float)(std::sin(a) * sp);
				p.rot = (float)(rng->generateDouble() * 6.28);
				p.vr = (float)((rng->generateDouble() - .5) * 14);
				p.w = (float)(7 + rng->generateDouble() * 5) * nf->conf_scale;
				p.h = p.w * 0.45f;
				p.color = (int)(rng->generate() % std::max<size_t>(1, conf_tex.size()));
				p.t0 = now + (uint64_t)(rng->generateDouble() * 120);
				pieces.push_back(p);
			}
		}
		cur = std::move(*nf);
		has = true;
	}

	void render()
	{
		uint64_t now = gfx::now_ms();
		take(now);
		if (!has || !eff)
			return;
		float dt = last_ms ? std::min(0.1f, (now - last_ms) / 1000.f) : 0;
		last_ms = now;
		// shown only a while after a change (hide when idle)
		float want = 1;
		if (cur.hide_ms > 0 && !cur.preview && now > wake_ms + (uint64_t)cur.hide_ms)
			want = 0;
		vis += (want - vis) * std::min(1.f, dt * (want > vis ? 7.f : 4.f));
		if (want == 1 && vis > 0.995f)
			vis = 1;
		if (vis < 0.003f && popups.empty() && pieces.empty())
			return;

		float e = eased(now);
		float prog = prog_from + (prog_to - prog_from) * e;
		float ends[3];
		for (int i = 0; i < 3; i++)
			ends[i] = ends_from[i] + (ends_to[i] - ends_from[i]) * e;
		float flash = 0;
		if (flash_t0) {
			float t = (now - flash_t0) / 1400.f;
			flash = t < 1 ? flash_amt * (1 - t) * (1 - t) : 0;
			if (t >= 1)
				flash_t0 = 0;
		}

		if (!gfx::begin())
			return;
		float W = (float)cur.w, H = (float)cur.h;
		// (set before each pass: a technique's end clears every parameter, so the panel's pass
		// would leave the bar's with whatever size the last goal drawn had)
		auto common = [&] {
			set_v2("u_size", W, H);
			set_f("u_time", (float)((now % 3400000ull) / 1000.0));
		};
		if (cur.panel) {
			common();
			set_v4("u_rect", cur.panel_rect);
			set_f("u_radius", cur.panel_r);
			set_v4("u_track", cur.panel_c);
			set_v4("u_fx", 0, 0, 0, vis);
			while (gs_effect_loop(eff, "Box"))
				gs_draw_sprite(nullptr, 0, cur.w, cur.h);
		}
		common();
		set_v4("u_rect", cur.rect);
		set_v4("u_ring", cur.ring_g);
		set_f("u_radius", cur.radius);
		set_f("u_inset", cur.inset);
		set_v4("u_track", cur.track);
		set_v4("u_fillA", cur.fill_a);
		set_v4("u_fillB", cur.fill_b);
		set_v4("u_pf0", cur.pf[0]);
		set_v4("u_pf1", cur.pf[1]);
		set_v4("u_pf2", cur.pf[2]);
		set_v4("u_pf3", cur.pf[3]);
		set_v4("u_ends", ends[0], ends[1], ends[2], 0);
		set_f("u_prog", prog);
		set_v4("u_outline", cur.outline);
		set_f("u_outlineW", cur.outline_w);
		set_f("u_glow", cur.glow);
		set_f("u_glowR", cur.glow_r);
		set_f("u_flash", flash);
		set_v4("u_fx", cur.fx[0], cur.fx[1], cur.fx[2], vis);
		set_v4("u_ticks0", cur.ticks);
		set_v4("u_ticks1", cur.ticks + 4);
		set_v4("u_tickC", cur.tick_c);
		if (cur.rect[2] > 0 || cur.ring)
			while (gs_effect_loop(eff, cur.ring ? "Ring" : "Bar"))
				gs_draw_sprite(nullptr, 0, cur.w, cur.h);

		for (auto &t : texts)
			gfx::draw(t.tex, t.x, t.y, t.alpha * vis);

		// "+5": rises and fades
		for (auto it = popups.begin(); it != popups.end();) {
			float t = now < it->t0 ? 0 : (now - it->t0) / 1900.f;
			if (t >= 1) {
				gfx::free_tex(it->tex);
				it = popups.erase(it);
				continue;
			}
			float rise = gfx::bezier(.2f, .7f, .3f, 1, t) * it->h * 1.4f;
			float op = t < .12f ? t / .12f : t > .6f ? 1 - (t - .6f) / .4f : 1;
			float sc = 0.85f + 0.15f * gfx::ease(gfx::clamp01(t * 5));
			gfx::draw_xf(it->tex, it->x - it->w / 2, it->y - it->h / 2 - rise, sc, sc, 0, op * std::max(vis, 0.6f));
			++it;
		}
		// confetti
		if (!pieces.empty() && !conf_tex.empty()) {
			for (auto it = pieces.begin(); it != pieces.end();) {
				if (now < it->t0) {
					++it;
					continue;
				}
				float age = (now - it->t0) / 1000.f;
				if (age > 2.2f) {
					it = pieces.erase(it);
					continue;
				}
				it->vy += 1100 * dt;
				it->vx *= 1 - std::min(1.f, 1.6f * dt);
				it->vy *= 1 - std::min(1.f, 0.9f * dt);
				it->x += it->vx * dt;
				it->y += it->vy * dt;
				it->rot += it->vr * dt;
				float op = age > 1.6f ? 1 - (age - 1.6f) / 0.6f : 1;
				float flip = std::fabs(std::cos(it->rot * 1.7f));
				gs_texture_t *t = conf_tex[it->color % conf_tex.size()];
				gfx::draw_xf(t, it->x - 4, it->y - 4, it->w / 8, it->h / 8 * (0.3f + 0.7f * flip), it->rot, op);
				++it;
			}
		}
		gfx::end();
	}

	obs_properties_t *properties()
	{
		obs_properties_t *p = obs_properties_create();
		obs_properties_add_text(p, "note",
					"A goal bar drawn by Sintools (no browser). Make and style your goals on the settings "
					"page (Tools → Sintools: Settings → Goals): what counts on Twitch, Kick and YouTube, the "
					"target, milestones, colours and celebration. The same goal looks the same in every "
					"scene. The Goals dock adds to a goal by hand.",
					OBS_TEXT_INFO);
		obs_property_t *l = obs_properties_add_list(p, "goal", "Goal", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		for (const Goal &g : list())
			obs_property_list_add_string(l, g.name.toUtf8().constData(), g.id.toUtf8().constData());
		obs_properties_add_button2(p, "open", "Edit goals on the settings page",
					   [](obs_properties_t *, obs_property_t *, void *) {
						   st::open_settings("goals");
						   return false;
					   },
					   nullptr);
		obs_properties_add_int(p, "width", "Width (the height follows the goal's look)", 80, 4096, 10);
		obs_properties_add_bool(p, "test", "Made-up progress (for placing it; real progress waits)");
		return p;
	}
};

void defaults(obs_data_t *s)
{
	obs_data_set_default_string(s, "goal", "");
	obs_data_set_default_int(s, "width", 800);
	obs_data_set_default_bool(s, "test", false);
	obs_data_set_default_bool(s, "preview", false);
}

// The settings page's preview: a private source, rendered on request
std::mutex g_prev_mu;
obs_source_t *g_prev = nullptr;

} // namespace

void register_source()
{
	obs_source_info si = {};
	si.id = ID;
	si.type = OBS_SOURCE_TYPE_INPUT;
	si.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW;
	si.icon_type = OBS_ICON_TYPE_TEXT;
	si.get_name = [](void *) { return "Sintools Goal"; };
	si.create = [](obs_data_t *s, obs_source_t *src) -> void * {
		// a new source shows the first goal (one is made if there's none)
		if (st::str(s, "goal").empty() && !obs_obj_is_private(src)) {
			auto all = list();
			std::string id = all.empty() ? page_new("follow") : all.front().id.toStdString();
			obs_data_set_string(s, "goal", id.c_str());
		}
		// Its only sound is the goal's own (the goal's volume): kept out of the Audio Mixer, once,
		// so a few goal bars don't crowd it. Unhiding it there sticks.
		if (!obs_obj_is_private(src)) {
			obs_data_t *ps = obs_source_get_private_settings(src);
			if (!obs_data_get_bool(ps, "sintools_mixer_set")) {
				obs_data_set_bool(ps, "mixer_hidden", true);
				obs_data_set_bool(ps, "sintools_mixer_set", true);
			}
			obs_data_release(ps);
		}
		auto *g = new GoalSrc(s, src);
		if (!g->eff) {
			delete g;
			return nullptr;
		}
		return g;
	};
	si.destroy = [](void *d) { delete static_cast<GoalSrc *>(d); };
	si.get_defaults = defaults;
	si.get_properties = [](void *d) -> obs_properties_t * {
		return d ? static_cast<GoalSrc *>(d)->properties() : obs_properties_create();
	};
	si.update = [](void *d, obs_data_t *s) { static_cast<GoalSrc *>(d)->update(s); };
	si.video_render = [](void *d, gs_effect_t *) { static_cast<GoalSrc *>(d)->render(); };
	si.get_width = [](void *d) { return static_cast<GoalSrc *>(d)->sh->w.load(); };
	si.get_height = [](void *d) { return static_cast<GoalSrc *>(d)->sh->h.load(); };
	obs_register_source(&si);
}

void release_preview()
{
	std::lock_guard<std::mutex> l(g_prev_mu);
	if (g_prev)
		obs_source_release(g_prev);
	g_prev = nullptr;
}

std::string preview_png(const std::string &id, int w)
{
	w = std::clamp(w, 120, 1600);
	std::lock_guard<std::mutex> l(g_prev_mu);
	st::Data s = st::data_new();
	obs_data_set_string(s.get(), "goal", id.c_str());
	obs_data_set_int(s.get(), "width", w);
	obs_data_set_bool(s.get(), "preview", true);
	if (!g_prev)
		g_prev = obs_source_create_private(ID, "Sintools Goal (settings preview)", s.get());
	else {
		obs_data_t *cur = obs_source_get_settings(g_prev);
		bool same = st::str(cur, "goal") == id && obs_data_get_int(cur, "width") == w;
		obs_data_release(cur);
		if (!same)
			obs_source_update(g_prev, s.get());
	}
	if (!g_prev)
		return "";
	uint32_t W = obs_source_get_width(g_prev), H = obs_source_get_height(g_prev);
	if (!W || !H)
		return "";
	QImage img((int)W, (int)H, QImage::Format_RGBA8888_Premultiplied);
	bool ok = false;
	obs_enter_graphics();
	gs_texrender_t *tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	gs_stagesurf_t *ss = gs_stagesurface_create(W, H, GS_RGBA);
	if (tr && ss && gs_texrender_begin(tr, W, H)) {
		vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0, (float)W, 0, (float)H, -100, 100);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		obs_source_video_render(g_prev);
		gs_blend_state_pop();
		gs_texrender_end(tr);
		gs_stage_texture(ss, gs_texrender_get_texture(tr));
		uint8_t *data = nullptr;
		uint32_t line = 0;
		if (gs_stagesurface_map(ss, &data, &line)) {
			for (uint32_t y = 0; y < H; y++)
				memcpy(img.scanLine((int)y), data + (size_t)y * line, (size_t)W * 4);
			gs_stagesurface_unmap(ss);
			ok = true;
		}
	}
	gs_stagesurface_destroy(ss);
	gs_texrender_destroy(tr);
	obs_leave_graphics();
	if (!ok)
		return "";
	QByteArray png;
	QBuffer buf(&png);
	buf.open(QIODevice::WriteOnly);
	if (!img.save(&buf, "PNG", 1))
		return "";
	return png.toStdString();
}

} // namespace goals
