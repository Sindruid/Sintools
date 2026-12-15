// The overlays' drawing on OBS's graphics thread: pictures drawn with Qt uploaded once, then drawn
// as quads (moved, scaled, turned, faded, wiped) with data/overlay.effect. Graphics thread only,
// inside the graphics context (a source's video_render, or obs_enter_graphics).
#pragma once

#include <graphics/graphics.h>

#include <QImage>

#include <cstdint>

namespace ov::gfx {

gs_texture_t *upload(const QImage &img); // premultiplied ARGB -> GS_BGRA
void free_tex(gs_texture_t *&t);

// Call around a source's drawing: premultiplied blending, the effect. False: no effect (draw nothing).
bool begin();
void end();

struct Wipe {
	float edge = 0, half_soft = 0; // in box widths
	float u0 = 0, inv_w = 0;       // the box within the texture (u); inv_w 0: no wipe
};

// The whole texture, or rows [v0, v1) of it, at (x, y) in its own pixels.
void draw(gs_texture_t *t, float x, float y, float opacity, const Wipe *wipe = nullptr);
void draw_rows(gs_texture_t *t, float x, float y, int row0, int rows, float opacity);
// turned (radians) and scaled (sx, sy) about its center
void draw_xf(gs_texture_t *t, float x, float y, float sx, float sy, float rot, float opacity);
// the part (sx, sy, sw, sh) of it, stretched over (dx, dy, dw, dh): a nine-slice panel's pieces
void draw_sub(gs_texture_t *t, float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh,
	      float opacity);

void unload(); // module unload: frees the effect

// CSS timing functions
float bezier(float x1, float y1, float x2, float y2, float t);
inline float ease(float t) { return bezier(.25f, .1f, .25f, 1.f, t); }
inline float clamp01(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

uint64_t now_ms(); // the overlays' clock

} // namespace ov::gfx
