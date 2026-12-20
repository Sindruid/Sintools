// Sintools Hex Backdrop: the animated hex menu backdrop, native. A port of sources/menu-backdrop/index.html
// (itself Onyx2D-Small's menu_backdrop.rs + hex_grid.rs), drawn by data/hex/backdrop.effect:
//  - one full-screen pass: gradient, corner glows, the drifting lattice, the radar sweep and twinkling
//    cells, the light pools, film grain;
//  - one draw of up to 64 quads, added on top: the tracers' comets, landing nodes and rings.
// The tracers' paths are worked out here on the CPU, about 40 quads a frame.
//
// It costs nothing while it isn't on screen: no video_tick, and OBS calls video_render only while it
// shows. Its clock is OBS's frame time (hex.hpp), shared with the Hex Wave transition.
#include "hex.hpp"

#include "settings.hpp"
#include "themes/themes.hpp"

#include <graphics/vec2.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <util/platform.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <random>
#include <vector>

namespace hex {
namespace {

constexpr const char *ID = "sintools_hex_backdrop";
constexpr double SIZE = 48, SQRT3 = 1.7320508075688772, PI = 3.14159265358979;
constexpr int TRACER_COUNT = 10, MAX_PRIMS = 64, VERTS = MAX_PRIMS * 6;
constexpr double TRACER_START_RADIUS = 520, WALK_LIMIT = 640, LATTICE_PERIOD = 11;
constexpr double FADE_IN = 0.9;
constexpr double RING_SPAN0 = 0.64, RING_SPAN1 = 0.97;

using V2 = std::array<double, 2>;

// ---------------------------------------------------------------- palettes (as the page's PALETTES)

struct Rgb {
	double r, g, b;
};
struct Palette {
	Rgb fill[5], stroke[5];
	double fill_gain[5], stroke_gain[5]; // sweep teal / blue / violet, twinkle common / rare
	Rgb tracer_glow[3], tracer_core[3];
	double tracer_glow_gain;
	Rgb blob[3];
	double blob_a[3];
	Rgb bg[3];
	Rgb g1, g2;
	double g1_a, g2_a;
	Rgb line;
	double line_gain, grain, soft;
};

const Palette ONYX = {
	{{94, 224, 196}, {90, 170, 240}, {170, 130, 255}, {94, 224, 196}, {170, 130, 255}},
	{{140, 235, 225}, {130, 190, 255}, {190, 160, 255}, {140, 235, 225}, {190, 160, 255}},
	{1, 1, 1, 1, 1},
	{1, 1, 1, 1, 1},
	{{94, 224, 196}, {90, 160, 240}, {170, 130, 255}},
	{{255, 255, 255}, {255, 255, 255}, {255, 255, 255}},
	1,
	{{94, 224, 196}, {90, 150, 220}, {160, 130, 255}},
	{.11, .10, .06},
	{{10, 14, 20}, {6, 8, 12}, {4, 5, 7}},
	{94, 224, 196},
	{90, 140, 200},
	.028,
	.03,
	{170, 205, 230},
	1,
	0,
	0,
};

const Palette CRIMSON = {
	{{150, 16, 14}, {200, 30, 22}, {236, 222, 212}, {190, 24, 18}, {236, 222, 212}},
	{{214, 44, 32}, {255, 84, 58}, {246, 236, 226}, {255, 76, 52}, {246, 238, 230}},
	{2, 1.54, .125, 1.6, .14},
	{1.6, 1.6, 1.1, 1.2, 1},
	{{232, 44, 30}, {176, 20, 14}, {214, 38, 28}},
	{{255, 222, 208}, {255, 200, 180}, {248, 240, 232}},
	1.45,
	{{210, 28, 20}, {130, 10, 10}, {255, 80, 52}},
	{.16, .2, .07},
	{{12, 8, 9}, {6, 4, 5}, {2, 1, 1}},
	{170, 40, 28},
	{190, 18, 14},
	.04,
	.1,
	{200, 78, 64},
	1.36,
	0.045,
	1,
};

// ---------------------------------------------------------------- keyframes (hex_grid.rs)

struct Key {
	double at, v;
};
struct Keys {
	std::vector<Key> s;
	double e[4]; // cubic-bezier between keys; e[0] < 0: linear
};
const Keys LATTICE_KEYS = {{{0, .14}, {.45, .3}, {.72, .2}, {1, .14}}, {0.42, 0, 0.58, 1}};
const Keys TRACER_KEYS = {{{0, 16}, {.7, -100}, {1, -100}}, {0.45, 0.05, 0.55, 0.95}};
const Keys NODE_ALPHA_KEYS = {{{0, 0}, {.64, 0}, {.68, 1}, {.9, 0}, {1, 0}}, {0, 0, 0.58, 1}};
const Keys NODE_SCALE_KEYS = {{{0, .4}, {.64, .4}, {.68, 1.5}, {.9, .8}, {1, .8}}, {0, 0, 0.58, 1}};

double sample(const Keys &k, double p)
{
	for (size_t i = 1; i < k.s.size(); i++) {
		if (p <= k.s[i].at) {
			double span = k.s[i].at - k.s[i - 1].at;
			if (span <= 0)
				return k.s[i].v;
			double x = (p - k.s[i - 1].at) / span;
			double e = k.e[0] < 0 ? x : bezier(k.e[0], k.e[1], k.e[2], k.e[3], x);
			return k.s[i - 1].v + (k.s[i].v - k.s[i - 1].v) * e;
		}
	}
	return k.s.back().v;
}

double frac(double x)
{
	return x - std::floor(x);
}
double phase(double t, double dur, double delay)
{
	return frac((t - delay) / dur);
}
double round2(double n)
{
	return std::round(n * 100) / 100;
}
V2 axial(double q, double r)
{
	return {SIZE * SQRT3 * (q + r * 0.5), SIZE * 1.5 * r};
}
double rad(double d)
{
	return d * PI / 180;
}
double angle_dist(double a, double b)
{
	double d = std::fmod(std::fmod(a - b, 360.0) + 360.0, 360.0);
	return d > 180 ? 360 - d : d;
}

// ---------------------------------------------------------------- menu_backdrop.rs: the light pools

struct BlobDef {
	double box[4];
	int slot;
	double stop, dur, delay;
};
const BlobDef BLOBS[3] = {
	{{.08, .12, .52, .46}, 0, .68, 19, 0},
	{{.50, .50, .46, .40}, 1, .70, 23, -7},
	{{.38, .34, .34, .30}, 2, .72, 16, -4},
};
const double BLOB_KEYS[4][5] = {{0, 0, 0, 1, .7}, {.4, .08, -.06, 1.18, 1}, {.7, -.06, .05, .92, .55}, {1, 0, 0, 1, .7}};

std::array<double, 4> blob_pose(double t, double dur, double delay)
{
	double p = phase(t, dur, delay);
	for (int i = 1; i < 4; i++) {
		const double *k1 = BLOB_KEYS[i];
		if (p <= k1[0]) {
			const double *k0 = BLOB_KEYS[i - 1];
			double e = ease_in_out((p - k0[0]) / (k1[0] - k0[0]));
			return {k0[1] + (k1[1] - k0[1]) * e, k0[2] + (k1[2] - k0[2]) * e, k0[3] + (k1[3] - k0[3]) * e,
				k0[4] + (k1[4] - k0[4]) * e};
		}
	}
	return {0, 0, 1, .7};
}

// ---------------------------------------------------------------- the source

struct Settings {
	const Palette *pal = &ONYX;
	bool grain = true;
	uint32_t w = 1920, h = 1080;
	double freeze = 0;      // tests: a fixed clock (s), and the fade-in done
	bool tracers = true;    // tests: off, to compare with the page's ?tracers=0
};

struct Tracer {
	std::vector<V2> walk;
	int tint;
	double dur, delay;
	int64_t iter = 0;
};

struct Prim {
	double ring; // 0: a comet piece from a to b (a == b: a glowing dot); else a hex ring around a
	V2 a, b;
	double core, glow, ia, ib, white;
	int tint;
};

struct Backdrop {
	obs_source_t *source;
	std::mutex m;
	Settings set;

	gs_effect_t *effect = nullptr;
	gs_vertbuffer_t *vb = nullptr;
	uint64_t created_ns;

	// graphics thread only
	std::mt19937 rng;
	std::vector<Tracer> tracers;
	std::vector<Prim> prims;

	double rnd() { return std::uniform_real_distribution<double>(0.0, 1.0)(rng); }

	Backdrop(obs_source_t *s, obs_data_t *settings) : source(s), created_ns(os_gettime_ns())
	{
		rng.seed((uint32_t)os_gettime_ns());
		for (int i = 0; i < TRACER_COUNT; i++) {
			double roll = rnd(), dur = round2(4.5 + rnd() * 4.5);
			Tracer tr;
			tr.walk = walk();
			tr.tint = roll < .22 ? 2 : roll < .5 ? 1 : 0;
			tr.dur = dur;
			tr.delay = round2(-rnd() * dur);
			tracers.push_back(std::move(tr));
		}
		prims.reserve(MAX_PRIMS);
		update(settings);

		char *file = obs_module_file("hex/backdrop.effect");
		obs_enter_graphics();
		char *err = nullptr;
		if (file)
			effect = gs_effect_create_from_file(file, &err);
		if (!effect)
			blog(LOG_WARNING, "[sintools] Hex Backdrop: couldn't load hex/backdrop.effect%s%s", err ? ": " : "",
			     err ? err : "");
		bfree(err);

		gs_vb_data *vbd = gs_vbdata_create();
		vbd->num = VERTS;
		vbd->points = (vec3 *)bzalloc(sizeof(vec3) * VERTS);
		vbd->num_tex = 5;
		vbd->tvarray = (gs_tvertarray *)bzalloc(sizeof(gs_tvertarray) * 5);
		for (int i = 0; i < 5; i++) {
			vbd->tvarray[i].width = 4;
			vbd->tvarray[i].array = bzalloc(sizeof(float) * 4 * VERTS);
		}
		vb = gs_vertexbuffer_create(vbd, GS_DYNAMIC);
		obs_leave_graphics();
		bfree(file);
	}

	~Backdrop()
	{
		obs_enter_graphics();
		gs_vertexbuffer_destroy(vb); // (the effect is OBS's, cached by file: it stays loaded)
		obs_leave_graphics();
	}

	void update(obs_data_t *s)
	{
		Settings n;
		n.pal = strcmp(obs_data_get_string(s, "palette"), "crimson") == 0 ? &CRIMSON : &ONYX;
		n.grain = obs_data_get_bool(s, "grain");
		n.w = (uint32_t)std::clamp<long long>(obs_data_get_int(s, "width"), 16, 8192);
		n.h = (uint32_t)std::clamp<long long>(obs_data_get_int(s, "height"), 16, 8192);
		n.freeze = obs_data_get_double(s, "test_freeze");
		n.tracers = !obs_data_get_bool(s, "test_no_tracers");
		std::lock_guard<std::mutex> l(m);
		set = n;
	}

	uint32_t width()
	{
		std::lock_guard<std::mutex> l(m);
		return set.w;
	}
	uint32_t height()
	{
		std::lock_guard<std::mutex> l(m);
		return set.h;
	}

	// hex_grid.rs lattice_walk: a random path along the lattice's edges, turning back toward the
	// middle when it strays too far.
	std::vector<V2> walk()
	{
		static const double DIRS_A[3] = {90, 210, 330}, DIRS_B[3] = {30, 150, 270};
		V2 p{0, SIZE};
		bool found = false;
		for (int i = 0; i < 20 && !found; i++) {
			double q = std::round((rnd() * 2 - 1) * 8), r = std::round((rnd() * 2 - 1) * 6);
			V2 c = axial(q, r);
			if (c[0] * c[0] + c[1] * c[1] < TRACER_START_RADIUS * TRACER_START_RADIUS) {
				double a = rad(60 * 2 - 30);
				p = {c[0] + SIZE * std::cos(a), c[1] + SIZE * std::sin(a)};
				found = true;
			}
		}
		int steps = 7 + (int)std::floor(rnd() * 9);
		std::vector<V2> pts{p};
		double heading = rnd() * 360;
		int last = -1;
		bool set_a = true;
		for (int i = 0; i < steps; i++) {
			if (p[0] * p[0] + p[1] * p[1] > WALK_LIMIT * WALK_LIMIT)
				heading = std::atan2(-p[1], -p[0]) * 180 / PI;
			else
				heading += (rnd() - 0.5) * 40;
			const double *dirs = set_a ? DIRS_A : DIRS_B;
			std::vector<double> opts;
			for (int j = 0; j < 3; j++)
				if (last < 0 || (int)dirs[j] != (last + 180) % 360)
					opts.push_back(dirs[j]);
			std::stable_sort(opts.begin(), opts.end(), [&](double a, double b) {
				return angle_dist(a, heading) < angle_dist(b, heading);
			});
			double dir = rnd() < 0.78 ? opts.front() : opts.back();
			p = {p[0] + std::cos(rad(dir)) * SIZE, p[1] + std::sin(rad(dir)) * SIZE};
			pts.push_back(p);
			last = (int)dir;
			set_a = !set_a;
		}
		return pts;
	}

	static V2 path_at(const std::vector<V2> &w, double s)
	{
		int i = std::min(std::max(0, (int)std::floor(s / SIZE)), (int)w.size() - 2);
		double u = std::min(1.0, std::max(0.0, s / SIZE - i));
		const V2 &a = w[i], &b = w[i + 1];
		return {a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u};
	}

	void push(double ring, V2 a, V2 b, double core, double glow, double ia, double ib, int tint, double white)
	{
		if (prims.size() < MAX_PRIMS)
			prims.push_back({ring, a, b, core, glow, ia, ib, white, tint});
	}

	// Comets, landing nodes and rings for this frame, in hex view space (centre origin).
	void build_prims(double t)
	{
		prims.clear();
		for (Tracer &tr : tracers) {
			int64_t it = (int64_t)std::floor((t - tr.delay) / tr.dur);
			// Reroute on loop wrap, while the comet is parked off the end of its path.
			if (it != tr.iter) {
				tr.iter = it;
				tr.walk = walk();
			}
			double p = phase(t, tr.dur, tr.delay);
			// The comet spans 16 of the path's 100 units: brightest at the head, gone at the tail.
			double offset = sample(TRACER_KEYS, p);
			double len = (double)(tr.walk.size() - 1) * SIZE, k = len / 100, span = 16 * k, head = (16 - offset) * k;
			auto fade = [&](double s) { return std::pow(std::max(0.0, 1 - (head - s) / span), 1.7); };
			double s0 = std::max(0.0, -offset * k), s1 = std::min(head, len);
			if (offset > -100 && s1 > s0) {
				for (size_t i = 0; i + 1 < tr.walk.size(); i++) {
					double a0 = (double)i * SIZE, a1 = a0 + SIZE;
					if (a1 < s0 || a0 > s1)
						continue;
					double sa = std::max(s0, a0), sb = std::min(s1, a1);
					push(0, path_at(tr.walk, sa), path_at(tr.walk, sb), 0.75, 2.2, fade(sa), fade(sb), tr.tint, 0.75);
				}
				if (head <= len) {
					V2 h = path_at(tr.walk, head);
					push(0, h, h, 1.25, 4.5, 0.95, 0.95, tr.tint, 0.85);
				}
			}
			// Landing: a bright node, and a hex ring expanding from the corner.
			V2 end = tr.walk.back();
			double na = sample(NODE_ALPHA_KEYS, p);
			if (na > 0.001) {
				double sc = sample(NODE_SCALE_KEYS, p);
				push(0, end, end, 1.2 * sc, 3.6 * sc, na, na, tr.tint, 0.8);
			}
			if (p > RING_SPAN0 && p < RING_SPAN1) {
				double r = (p - RING_SPAN0) / (RING_SPAN1 - RING_SPAN0), grow = 1 - std::pow(1 - r, 3),
				       a = std::pow(1 - r, 1.6) * 0.8;
				push(3 + 26 * grow, end, end, 0.42, 1.6, a, a, tr.tint, 0.45);
			}
		}
	}

	// The quads, as vertices: each prim's box in view space, turned and scaled into the picture.
	void fill_vb(const Palette &pal, double cw, double ch, double ang, double vs)
	{
		gs_vb_data *d = gs_vertexbuffer_get_data(vb);
		float *t0 = (float *)d->tvarray[0].array, *t1 = (float *)d->tvarray[1].array,
		      *t2 = (float *)d->tvarray[2].array, *t3 = (float *)d->tvarray[3].array,
		      *t4 = (float *)d->tvarray[4].array;
		double c = std::cos(ang) * vs, s = std::sin(ang) * vs;
		size_t v = 0;
		static const int ORDER[6] = {0, 1, 2, 2, 1, 3};
		for (const Prim &p : prims) {
			double pad = p.core + p.glow * 3.2 + 1;
			V2 lo, hi;
			if (p.ring <= 0) {
				lo = {std::min(p.a[0], p.b[0]) - pad, std::min(p.a[1], p.b[1]) - pad};
				hi = {std::max(p.a[0], p.b[0]) + pad, std::max(p.a[1], p.b[1]) + pad};
			} else {
				double r = p.ring * 1.1547 + pad;
				lo = {p.a[0] - r, p.a[1] - r};
				hi = {p.a[0] + r, p.a[1] + r};
			}
			const Rgb &g = pal.tracer_glow[p.tint], &k = pal.tracer_core[p.tint];
			float gr = (float)(g.r / 255), gg = (float)(g.g / 255), gb = (float)(g.b / 255);
			float kr = (float)((g.r + (k.r - g.r) * p.white) / 255), kg = (float)((g.g + (k.g - g.g) * p.white) / 255),
			      kb = (float)((g.b + (k.b - g.b) * p.white) / 255);
			V2 corners[4] = {{lo[0], lo[1]}, {hi[0], lo[1]}, {lo[0], hi[1]}, {hi[0], hi[1]}};
			for (int j = 0; j < 6; j++, v++) {
				const V2 &q = corners[ORDER[j]];
				vec3_set(&d->points[v], (float)(cw * 0.5 + c * q[0] - s * q[1]), (float)(ch * 0.5 + s * q[0] + c * q[1]),
					 0.0f);
				float *a = t0 + v * 4;
				a[0] = (float)q[0], a[1] = (float)q[1], a[2] = (float)p.ring, a[3] = (float)p.core;
				a = t1 + v * 4;
				a[0] = (float)p.a[0], a[1] = (float)p.a[1], a[2] = (float)p.b[0], a[3] = (float)p.b[1];
				a = t2 + v * 4;
				a[0] = (float)p.glow, a[1] = (float)p.ia, a[2] = (float)p.ib, a[3] = 0;
				a = t3 + v * 4;
				a[0] = gr, a[1] = gg, a[2] = gb, a[3] = 0;
				a = t4 + v * 4;
				a[0] = kr, a[1] = kg, a[2] = kb, a[3] = 0;
			}
		}
		gs_vertexbuffer_flush(vb);
	}

	void set_f(const char *n, double v) { gs_effect_set_float(gs_effect_get_param_by_name(effect, n), (float)v); }
	void set_v2(const char *n, double x, double y)
	{
		vec2 v;
		vec2_set(&v, (float)x, (float)y);
		gs_effect_set_vec2(gs_effect_get_param_by_name(effect, n), &v);
	}
	void set_v4(const char *n, double x, double y, double z, double w)
	{
		vec4 v;
		vec4_set(&v, (float)x, (float)y, (float)z, (float)w);
		gs_effect_set_vec4(gs_effect_get_param_by_name(effect, n), &v);
	}
	void set_arr(const char *n, const float *v, size_t count4)
	{
		gs_effect_set_val(gs_effect_get_param_by_name(effect, n), v, sizeof(float) * 4 * count4);
	}

	void render()
	{
		if (!effect || !vb)
			return;
		Settings s;
		{
			std::lock_guard<std::mutex> l(m);
			s = set;
		}
		const Palette &pal = *s.pal;
		const uint64_t fns = obs_get_video_frame_time();
		const bool frozen = s.freeze > 0;
		const double t = frozen ? s.freeze : clock_at(fns);
		const double since = frozen ? 10 : (fns > created_ns ? (double)(fns - created_ns) / 1e9 : 0);
		const double cw = s.w, ch = s.h;

		const Drift dp = drift_at(t);
		const double fade = bezier(0.25, 0.1, 0.25, 1, std::min(1.0, since / FADE_IN));
		const double k = view_k(cw, ch);
		const double lattice_a = sample(LATTICE_KEYS, phase(t, LATTICE_PERIOD, 0));
		const bool linear = gs_get_color_space() != GS_CS_SRGB;

		const bool prev_srgb = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(false); // (the shader writes sRGB values itself, or linear ones: u_linear)

		// ---- the full-screen pass
		set_v2("u_css", cw, ch);
		const double ci = std::cos(-dp.angle) / dp.scale, si = std::sin(-dp.angle) / dp.scale;
		set_v4("u_drift", ci, si, -si, ci);
		set_f("u_latticeA", lattice_a * fade);
		set_f("u_k", k);
		set_v2("u_box", cw * DRIFT_PAD * 0.5 / k, ch * DRIFT_PAD * 0.5 / k);
		// Wraps on a whole number of 8 s sweeps, so the shader's float keeps it precise.
		set_f("u_time", std::fmod(t, 2400.0));
		set_f("u_cells", fade);
		set_f("u_reveal", since);
		float blob[24], blob_k[12];
		for (int i = 0; i < 3; i++) {
			const BlobDef &b = BLOBS[i];
			auto ps = blob_pose(t, b.dur, b.delay);
			double w = b.box[2] * cw, h = b.box[3] * ch;
			const Rgb &c = pal.blob[b.slot];
			float *o = blob + i * 8;
			o[0] = (float)(b.box[0] * cw + w * (0.5 + ps[0]));
			o[1] = (float)(b.box[1] * ch + h * (0.5 + ps[1]));
			o[2] = (float)(w / 2), o[3] = (float)(h / 2);
			o[4] = (float)(c.r / 255), o[5] = (float)(c.g / 255), o[6] = (float)(c.b / 255);
			o[7] = (float)(pal.blob_a[b.slot] * ps[3]);
			float *q = blob_k + i * 4;
			q[0] = (float)(1 / ps[2]), q[1] = (float)(b.stop * std::hypot(w, h) / 2), q[2] = 0, q[3] = 0;
		}
		set_arr("u_blob", blob, 6);
		set_arr("u_blobK", blob_k, 3);
		float bg[12], fill[20], stroke[20];
		for (int i = 0; i < 3; i++) {
			bg[i * 4] = (float)(pal.bg[i].r / 255), bg[i * 4 + 1] = (float)(pal.bg[i].g / 255);
			bg[i * 4 + 2] = (float)(pal.bg[i].b / 255), bg[i * 4 + 3] = 0;
		}
		for (int i = 0; i < 5; i++) {
			fill[i * 4] = (float)(pal.fill[i].r / 255), fill[i * 4 + 1] = (float)(pal.fill[i].g / 255);
			fill[i * 4 + 2] = (float)(pal.fill[i].b / 255), fill[i * 4 + 3] = (float)pal.fill_gain[i];
			stroke[i * 4] = (float)(pal.stroke[i].r / 255), stroke[i * 4 + 1] = (float)(pal.stroke[i].g / 255);
			stroke[i * 4 + 2] = (float)(pal.stroke[i].b / 255), stroke[i * 4 + 3] = (float)pal.stroke_gain[i];
		}
		set_arr("u_bg", bg, 3);
		set_arr("u_fill", fill, 5);
		set_arr("u_stroke", stroke, 5);
		set_v4("u_g1", pal.g1.r / 255, pal.g1.g / 255, pal.g1.b / 255, pal.g1_a);
		set_v4("u_g2", pal.g2.r / 255, pal.g2.g / 255, pal.g2.b / 255, pal.g2_a);
		set_v4("u_line", pal.line.r / 255, pal.line.g / 255, pal.line.b / 255, pal.line_gain);
		set_v2("u_grain", s.grain ? pal.grain : 0.0, std::fmod((double)fns / 1e6 * 0.06, 97.0));
		set_f("u_soft", pal.soft);
		set_f("u_linear", linear ? 1 : 0);
		while (gs_effect_loop(effect, "Draw"))
			gs_draw_sprite(nullptr, 0, s.w, s.h);

		// ---- the tracers: additive light over the opaque backdrop, in the drifting lattice frame
		if (s.tracers) {
			build_prims(t);
			if (fade > 0 && !prims.empty()) {
				const double vs = dp.scale * k;
				fill_vb(pal, cw, ch, dp.angle, vs);
				gs_blend_state_push();
				gs_enable_blending(true);
				gs_blend_function(GS_BLEND_ONE, GS_BLEND_ONE);
				set_v2("u_css", cw, ch);
				set_f("u_pxPerView", vs);
				set_f("u_fade", fade);
				set_f("u_glowGain", pal.tracer_glow_gain);
				set_f("u_linear", linear ? 1 : 0);
				gs_load_vertexbuffer(vb);
				gs_load_indexbuffer(nullptr);
				while (gs_effect_loop(effect, "Prims"))
					gs_draw(GS_TRIS, 0, (uint32_t)(prims.size() * 6));
				gs_load_vertexbuffer(nullptr);
				gs_blend_state_pop();
			}
		}

		gs_enable_framebuffer_srgb(prev_srgb);
	}
};

const char *get_name(void *)
{
	return "Sintools Hex Backdrop";
}

void defaults(obs_data_t *s)
{
	obs_video_info ovi;
	bool have = obs_get_video_info(&ovi);
	const themes::Look lk = themes::look(); // (what the settings page set)
	obs_data_set_default_string(s, "palette", lk.palette.c_str());
	obs_data_set_default_bool(s, "grain", lk.grain);
	obs_data_set_default_int(s, "width", have ? ovi.base_width : 1920);
	obs_data_set_default_int(s, "height", have ? ovi.base_height : 1080);
}

obs_properties_t *properties(void *)
{
	obs_properties_t *p = obs_properties_create();
	obs_properties_add_button(p, "page", "Backgrounds & Transitions settings", [](obs_properties_t *, obs_property_t *, void *) {
		st::open_settings("themes");
		return false;
	});
	obs_property_t *pal = obs_properties_add_list(p, "palette", "Palette", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(pal, "Onyx (teal, blue, violet)", "onyx");
	obs_property_list_add_string(pal, "Crimson (black and red)", "crimson");
	obs_properties_add_bool(p, "grain", "Film grain (Crimson)");
	obs_properties_add_int(p, "width", "Width", 16, 8192, 1);
	obs_properties_add_int(p, "height", "Height", 16, 8192, 1);
	obs_properties_add_text(p, "about",
				"An animated hex backdrop. With the Hex Wave transition, a scene holding it is a menu scene: "
				"hex cells cover the change into it and spin away out of it, and everything stacked above "
				"the backdrop fades (or inks) out and in.",
				OBS_TEXT_INFO);
	return p;
}

} // namespace

void register_backdrop()
{
	obs_source_info si = {};
	si.id = ID;
	si.type = OBS_SOURCE_TYPE_INPUT;
	si.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	si.icon_type = OBS_ICON_TYPE_COLOR;
	si.get_name = get_name;
	si.create = [](obs_data_t *s, obs_source_t *src) -> void * {
		auto *b = new Backdrop(src, s);
		if (!b->effect) {
			delete b;
			return nullptr;
		}
		return b;
	};
	si.destroy = [](void *d) { delete static_cast<Backdrop *>(d); };
	si.update = [](void *d, obs_data_t *s) { static_cast<Backdrop *>(d)->update(s); };
	si.get_defaults = defaults;
	si.get_properties = [](void *) { return properties(nullptr); };
	si.video_render = [](void *d, gs_effect_t *) { static_cast<Backdrop *>(d)->render(); };
	si.get_width = [](void *d) { return static_cast<Backdrop *>(d)->width(); };
	si.get_height = [](void *d) { return static_cast<Backdrop *>(d)->height(); };
	si.video_get_color_space = [](void *, size_t, const gs_color_space *) { return GS_CS_SRGB; };
	obs_register_source(&si);
}

} // namespace hex
