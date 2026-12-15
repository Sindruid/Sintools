// The Onyx hex handoff, native (no browser, no Lua): Sintools Hex Backdrop (backdrop.cpp, the animated
// hex menu backdrop) and the Hex Wave transition (wave.cpp, which also drives the handoff: UI fades,
// sounds, carrying a wave over when you switch mid-way). The shaders are data/hex/*.effect.
//
// Both draw the same drifting lattice, on one clock: OBS's frame time. So the transition's cells land
// exactly on the backdrop's lines, frame for frame.
//
// Idle cost: neither has a video_tick that does work while the hexes aren't on screen. The backdrop
// does everything in video_render, which OBS only calls while it shows. The transition's tick returns at
// once unless a handoff is running or a fade is still finishing.
#pragma once

#include <obs-module.h>

#include <cmath>
#include <cstdint>

namespace hex {

void register_sources();

constexpr double DRIFT_DUR = 46.0;   // s, one drift there and back
constexpr double DRIFT_PAD = 1.16;   // the lattice covers the canvas plus 16%
constexpr double VIEW_W = 1600.0, VIEW_H = 900.0;

// Seconds on the shared clock at a frame time (ns).
inline double clock_at(uint64_t frame_ns)
{
	return (double)frame_ns / 1e9;
}

// cubic-bezier(x1, y1, x2, y2) at x, by bisection (as the page and the Onyx2D client do it).
inline double bezier(double x1, double y1, double x2, double y2, double x)
{
	if (x <= 0)
		return 0;
	if (x >= 1)
		return 1;
	auto b = [](double t, double a, double c) {
		return 3 * a * t * (1 - t) * (1 - t) + 3 * c * t * t * (1 - t) + t * t * t;
	};
	double lo = 0, hi = 1, t = x;
	for (int i = 0; i < 20; i++) {
		t = (lo + hi) / 2;
		if (b(t, x1, x2) < x)
			lo = t;
		else
			hi = t;
	}
	return b(t, y1, y2);
}

inline double ease_in_out(double x)
{
	return bezier(0.42, 0, 0.58, 1, x);
}

struct Drift {
	double angle; // rad
	double scale;
};

// The backdrop's drift (menu_backdrop.rs drift_pose) at clock t.
inline Drift drift_at(double t)
{
	double p = t / DRIFT_DUR;
	p -= std::floor(p);
	double e = ease_in_out(p < 0.5 ? p * 2 : (p - 0.5) * 2);
	double a0 = p < 0.5 ? -2.4 : 3.2, a1 = p < 0.5 ? 3.2 : -2.4;
	double s0 = p < 0.5 ? 1.04 : 1.1, s1 = p < 0.5 ? 1.1 : 1.04;
	return {(a0 + (a1 - a0) * e) * 3.14159265358979 / 180.0, s0 + (s1 - s0) * e};
}

// px per view unit (the drift's scale excluded) for a w x h picture: a cover-fit 1600x900 view, padded.
inline double view_k(double w, double h)
{
	double kx = w * DRIFT_PAD / VIEW_W, ky = h * DRIFT_PAD / VIEW_H;
	return kx > ky ? kx : ky;
}

} // namespace hex
