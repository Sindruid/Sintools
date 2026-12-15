// The overlays' drawing (see gfx.hpp).
#include "gfx.hpp"
#include "util.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <cmath>

namespace ov::gfx {

namespace {

gs_effect_t *g_eff = nullptr;
gs_eparam_t *p_image = nullptr, *p_opacity = nullptr, *p_wipe = nullptr;
bool g_failed = false, g_srgb = false;

void set(gs_texture_t *t, float opacity, const Wipe *w)
{
	gs_effect_set_texture(p_image, t);
	gs_effect_set_float(p_opacity, opacity);
	vec4 v;
	vec4_set(&v, w ? w->edge : 0, w ? w->half_soft : 0, w ? w->u0 : 0, w ? w->inv_w : 0);
	gs_effect_set_vec4(p_wipe, &v);
}

} // namespace

gs_texture_t *upload(const QImage &img)
{
	if (img.isNull())
		return nullptr;
	QImage im = img.format() == QImage::Format_ARGB32_Premultiplied ? img : img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	const uint8_t *rows[1];
	if (im.bytesPerLine() == im.width() * 4) {
		rows[0] = im.constBits();
		return gs_texture_create(im.width(), im.height(), GS_BGRA, 1, rows, 0);
	}
	QImage packed = im.copy(); // (a tight copy: libobs reads width * 4 per row)
	rows[0] = packed.constBits();
	return gs_texture_create(packed.width(), packed.height(), GS_BGRA, 1, rows, 0);
}

void free_tex(gs_texture_t *&t)
{
	if (t)
		gs_texture_destroy(t);
	t = nullptr;
}

bool begin()
{
	if (!g_eff && !g_failed) {
		char *path = obs_module_file("overlay.effect");
		char *err = nullptr;
		g_eff = path ? gs_effect_create_from_file(path, &err) : nullptr;
		if (!g_eff) {
			g_failed = true;
			st::warn("overlays: couldn't load overlay.effect: %s", err ? err : "missing");
		} else {
			p_image = gs_effect_get_param_by_name(g_eff, "image");
			p_opacity = gs_effect_get_param_by_name(g_eff, "opacity");
			p_wipe = gs_effect_get_param_by_name(g_eff, "wipe");
		}
		bfree(err);
		bfree(path);
	}
	if (!g_eff)
		return false;
	g_srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(false);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	return true;
}

void end()
{
	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(g_srgb);
}

void draw(gs_texture_t *t, float x, float y, float opacity, const Wipe *wipe)
{
	if (!t || opacity <= 0.002f)
		return;
	gs_matrix_push();
	gs_matrix_translate3f(x, y, 0);
	set(t, opacity, wipe);
	while (gs_effect_loop(g_eff, "Draw"))
		gs_draw_sprite(t, 0, 0, 0);
	gs_matrix_pop();
}

void draw_rows(gs_texture_t *t, float x, float y, int row0, int rows, float opacity)
{
	if (!t || rows <= 0 || opacity <= 0.002f)
		return;
	gs_matrix_push();
	gs_matrix_translate3f(x, y + row0, 0);
	set(t, opacity, nullptr);
	while (gs_effect_loop(g_eff, "Draw"))
		gs_draw_sprite_subregion(t, 0, 0, row0, gs_texture_get_width(t), rows);
	gs_matrix_pop();
}

void draw_xf(gs_texture_t *t, float x, float y, float sx, float sy, float rot, float opacity)
{
	if (!t || opacity <= 0.002f)
		return;
	float w = (float)gs_texture_get_width(t), h = (float)gs_texture_get_height(t);
	gs_matrix_push();
	gs_matrix_translate3f(x + w / 2, y + h / 2, 0);
	if (rot != 0)
		gs_matrix_rotaa4f(0, 0, 1, rot);
	gs_matrix_scale3f(sx, sy, 1);
	gs_matrix_translate3f(-w / 2, -h / 2, 0);
	set(t, opacity, nullptr);
	while (gs_effect_loop(g_eff, "Draw"))
		gs_draw_sprite(t, 0, 0, 0);
	gs_matrix_pop();
}

void draw_sub(gs_texture_t *t, float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh, float opacity)
{
	if (!t || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || opacity <= 0.002f)
		return;
	gs_matrix_push();
	gs_matrix_translate3f(dx, dy, 0);
	gs_matrix_scale3f(dw / sw, dh / sh, 1);
	set(t, opacity, nullptr);
	while (gs_effect_loop(g_eff, "Draw"))
		gs_draw_sprite_subregion(t, 0, (uint32_t)sx, (uint32_t)sy, (uint32_t)sw, (uint32_t)sh);
	gs_matrix_pop();
}

void unload()
{
	if (!g_eff)
		return;
	obs_enter_graphics();
	gs_effect_destroy(g_eff);
	obs_leave_graphics();
	g_eff = nullptr;
}

float bezier(float x1, float y1, float x2, float y2, float t)
{
	t = clamp01(t);
	auto bx = [&](float s) { return ((1 - 3 * x2 + 3 * x1) * s + (3 * x2 - 6 * x1)) * s * s + 3 * x1 * s; };
	auto by = [&](float s) { return ((1 - 3 * y2 + 3 * y1) * s + (3 * y2 - 6 * y1)) * s * s + 3 * y1 * s; };
	auto dx = [&](float s) { return 3 * (1 - 3 * x2 + 3 * x1) * s * s + 2 * (3 * x2 - 6 * x1) * s + 3 * x1; };
	float s = t;
	for (int i = 0; i < 8; i++) { // Newton
		float d = dx(s);
		if (std::fabs(d) < 1e-5f)
			break;
		s -= (bx(s) - t) / d;
	}
	if (s < 0 || s > 1 || std::fabs(bx(s) - t) > 1e-3f) { // bisection when Newton wanders off
		float lo = 0, hi = 1;
		s = t;
		for (int i = 0; i < 24; i++) {
			float v = bx(s);
			if (std::fabs(v - t) < 1e-5f)
				break;
			(v < t ? lo : hi) = s;
			s = (lo + hi) / 2;
		}
	}
	return by(s);
}

uint64_t now_ms()
{
	return os_gettime_ns() / 1000000;
}

} // namespace ov::gfx
