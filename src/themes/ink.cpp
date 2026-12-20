// Sintools Ink Reveal: a filter for text (and Color Source accents) that inks it in instead of fading
// it. The Hex Wave transition drives its "reveal" (0..1) on a menu scene's UI. Drawn by
// data/themes/ink-reveal.effect, the native port of filters/ink-text.shader (obs-shaderfilter).
//
// Cost: one pass over the source while it shows. With reveal at 1 and the idle effects off (sheen,
// motion, grain, brush, underprint) it still costs that one pass, like any filter.
#include "themes.hpp"

#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <util/platform.h>

#include <random>

namespace themes {
namespace {

struct Ink {
	obs_source_t *self;
	gs_effect_t *effect = nullptr;
	gs_eparam_t *p_interval = nullptr, *p_time = nullptr, *p_reveal = nullptr, *p_shape = nullptr,
		    *p_grain = nullptr, *p_brush = nullptr, *p_sheen = nullptr, *p_rough = nullptr,
		    *p_motion = nullptr, *p_color = nullptr, *p_offset = nullptr, *p_drips = nullptr,
		    *p_seed = nullptr;
	float reveal = 1, shape = 0, grain = 0, brush = 0, sheen = 0, rough = 0, motion = 1, offset = 0,
	      drips = 0, seed = 0;
	vec4 color;
	double elapsed = 0;

	Ink(obs_source_t *s, obs_data_t *settings) : self(s)
	{
		char *file = obs_module_file("themes/ink-reveal.effect");
		obs_enter_graphics();
		char *err = nullptr;
		if (file)
			effect = gs_effect_create_from_file(file, &err);
		if (effect) {
			auto p = [&](const char *n) { return gs_effect_get_param_by_name(effect, n); };
			p_interval = p("uv_pixel_interval");
			p_time = p("elapsed_time");
			p_reveal = p("u_reveal");
			p_shape = p("u_shape");
			p_grain = p("u_grain");
			p_brush = p("u_brush");
			p_sheen = p("u_sheen");
			p_rough = p("u_roughness");
			p_motion = p("u_motion");
			p_color = p("u_print_color");
			p_offset = p("u_print_offset");
			p_drips = p("u_drips");
			p_seed = p("u_seed");
		} else {
			blog(LOG_WARNING, "[sintools] Ink Reveal: couldn't load themes/ink-reveal.effect%s%s",
			     err ? ": " : "", err ? err : "");
		}
		bfree(err);
		obs_leave_graphics();
		bfree(file);
		// A new filter gets a seed of its own, so two texts don't ink in the same pattern.
		if (!obs_data_has_user_value(settings, "seed")) {
			std::random_device rd;
			obs_data_set_double(settings, "seed", (double)(rd() % 1000) / 10.0);
		}
		update(settings);
	}

	~Ink()
	{
		obs_enter_graphics();
		gs_effect_destroy(effect);
		obs_leave_graphics();
	}

	void update(obs_data_t *s)
	{
		reveal = (float)obs_data_get_double(s, "reveal");
		shape = (float)obs_data_get_int(s, "shape");
		grain = (float)obs_data_get_double(s, "grain");
		brush = (float)obs_data_get_double(s, "brush");
		sheen = (float)obs_data_get_double(s, "sheen");
		rough = (float)obs_data_get_double(s, "roughness");
		motion = (float)obs_data_get_double(s, "motion");
		offset = (float)obs_data_get_double(s, "print_offset");
		drips = (float)obs_data_get_double(s, "drips");
		seed = (float)obs_data_get_double(s, "seed");
		vec4_from_rgba(&color, (uint32_t)obs_data_get_int(s, "print_color"));
	}

	void render()
	{
		obs_source_t *target = obs_filter_get_target(self);
		const uint32_t w = target ? obs_source_get_base_width(target) : 0;
		const uint32_t h = target ? obs_source_get_base_height(target) : 0;
		if (!effect || !w || !h || reveal <= 0.0005f) {
			// Nothing inked yet: draw nothing (and skip the pass).
			if (effect && w && h && reveal <= 0.0005f)
				return;
			obs_source_skip_video_filter(self);
			return;
		}
		if (!obs_source_process_filter_begin(self, GS_RGBA, OBS_NO_DIRECT_RENDERING))
			return;
		vec2 iv;
		vec2_set(&iv, 1.0f / (float)w, 1.0f / (float)h);
		gs_effect_set_vec2(p_interval, &iv);
		gs_effect_set_float(p_time, (float)elapsed);
		gs_effect_set_float(p_reveal, reveal);
		gs_effect_set_float(p_shape, shape);
		gs_effect_set_float(p_grain, grain);
		gs_effect_set_float(p_brush, brush);
		gs_effect_set_float(p_sheen, sheen);
		gs_effect_set_float(p_rough, rough);
		gs_effect_set_float(p_motion, motion);
		gs_effect_set_vec4(p_color, &color);
		gs_effect_set_float(p_offset, offset);
		gs_effect_set_float(p_drips, drips);
		gs_effect_set_float(p_seed, seed);
		obs_source_process_filter_end(self, effect, w, h);
	}
};

void defaults(obs_data_t *s)
{
	obs_data_set_default_double(s, "reveal", 1.0);
	obs_data_set_default_int(s, "shape", 0);
	obs_data_set_default_double(s, "grain", 0.0);
	obs_data_set_default_double(s, "brush", 0.0);
	obs_data_set_default_double(s, "sheen", 0.0);
	obs_data_set_default_double(s, "roughness", 0.0);
	obs_data_set_default_double(s, "motion", 1.0);
	obs_data_set_default_double(s, "print_offset", 0.0);
	obs_data_set_default_double(s, "drips", 0.0);
	obs_data_set_default_double(s, "seed", 0.0);
	obs_data_set_default_int(s, "print_color", 0xFF1A0FB3); // (ABGR) the red underprint
}

obs_properties_t *properties(void *)
{
	obs_properties_t *p = obs_properties_create();
	obs_property_t *sh = obs_properties_add_list(p, "shape", "Shape", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(sh, "Text (the source's own shape)", 0);
	obs_property_list_add_int(sh, "Brush stroke (use a Color Source)", 1);
	obs_property_list_add_int(sh, "Hairline (draws out from the centre)", 2);
	obs_properties_add_float_slider(p, "reveal", "Inked (the Hex Wave transition sets this)", 0, 1, 0.001);
	obs_properties_add_float_slider(p, "sheen", "Idle sheen", 0, 1, 0.01);
	obs_properties_add_float_slider(p, "motion", "Idle motion", 0, 2, 0.01);
	obs_properties_add_float_slider(p, "grain", "Print grain", 0, 1, 0.01);
	obs_properties_add_float_slider(p, "brush", "Brush ink", 0, 1, 0.01);
	obs_properties_add_float_slider(p, "roughness", "Edge roughness (px)", 0, 4, 0.05);
	obs_properties_add_float_slider(p, "print_offset", "Underprint offset (px, 0 = off)", 0, 20, 0.1);
	obs_properties_add_color_alpha(p, "print_color", "Underprint color");
	obs_properties_add_float_slider(p, "drips", "Underprint drips", 0, 1, 0.01);
	obs_properties_add_float_slider(p, "seed", "Pattern", 0, 100, 0.1);
	obs_properties_add_text(p, "about",
				"In a scene holding a Sintools Hex Backdrop, the Hex Wave transition inks this source in "
				"and out instead of fading it. Roughness and the underprint can reach past the letters "
				"and clip at the source's edges.",
				OBS_TEXT_INFO);
	return p;
}

} // namespace

void register_ink()
{
	obs_source_info si = {};
	si.id = INK_ID;
	si.type = OBS_SOURCE_TYPE_FILTER;
	si.output_flags = OBS_SOURCE_VIDEO;
	si.get_name = [](void *) { return "Sintools Ink Reveal"; };
	si.create = [](obs_data_t *s, obs_source_t *src) -> void * { return new Ink(src, s); };
	si.destroy = [](void *d) { delete static_cast<Ink *>(d); };
	si.update = [](void *d, obs_data_t *s) { static_cast<Ink *>(d)->update(s); };
	si.get_defaults = defaults;
	si.get_properties = properties;
	si.video_tick = [](void *d, float sec) {
		auto *k = static_cast<Ink *>(d);
		k->elapsed += sec;
		if (k->elapsed > 3600.0 * 6) // (keeps the shader's float precise; the idle motion just jumps once)
			k->elapsed = 0;
	};
	si.video_render = [](void *d, gs_effect_t *) { static_cast<Ink *>(d)->render(); };
	obs_register_source(&si);
}

} // namespace themes
