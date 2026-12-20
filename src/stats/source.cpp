// The Sintools Stats source (see stats.hpp): the panel on stream, as big as it draws.
#include "stats.hpp"

#include "gfx.hpp"
#include "settings.hpp"

#include <obs-module.h>

#include <cstring>

namespace stats {
namespace {

const char *ID = "sintools_stats";

struct Src {
	obs_source_t *self;
	gs_texture_t *tex = nullptr; // (graphics thread)
	uint64_t gen = 0;

	~Src()
	{
		obs_enter_graphics();
		ov::gfx::free_tex(tex);
		obs_leave_graphics();
	}

	void render()
	{
		uint64_t g = 0;
		auto pic = picture(&g);
		if (g != gen) {
			gen = g;
			ov::gfx::free_tex(tex);
			if (pic)
				tex = ov::gfx::upload(*pic);
		}
		if (!tex || !on_stream() || !ov::gfx::begin())
			return;
		ov::gfx::draw(tex, 0, 0, 1.f);
		ov::gfx::end();
	}
};

uint32_t size_of(bool w)
{
	auto pic = picture();
	if (!pic)
		return 0;
	return (uint32_t)(w ? pic->width() : pic->height());
}

} // namespace

void register_source()
{
	obs_source_info si = {};
	si.id = ID;
	si.type = OBS_SOURCE_TYPE_INPUT;
	si.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	si.icon_type = OBS_ICON_TYPE_TEXT;
	si.get_name = [](void *) { return "Sintools Stats"; };
	si.create = [](obs_data_t *, obs_source_t *src) -> void * { return new Src{src}; };
	si.destroy = [](void *d) { delete static_cast<Src *>(d); };
	si.get_properties = [](void *) -> obs_properties_t * {
		obs_properties_t *p = obs_properties_create();
		obs_properties_add_text(p, "about",
					"Your stream's numbers on Twitch, Kick and YouTube. What it shows and how it looks are "
					"on the settings page (Stream stats), for every Sintools Stats source and the window on "
					"your screen alike.",
					OBS_TEXT_INFO);
		obs_properties_add_button2(
			p, "open", "Open the stream stats settings",
			[](obs_properties_t *, obs_property_t *, void *) {
				st::open_settings("stats");
				return false;
			},
			nullptr);
		return p;
	};
	si.video_render = [](void *d, gs_effect_t *) { static_cast<Src *>(d)->render(); };
	si.get_width = [](void *) { return size_of(true); };
	si.get_height = [](void *) { return size_of(false); };
	obs_register_source(&si);
}

int source_count()
{
	int n = 0;
	obs_enum_sources(
		[](void *p, obs_source_t *s) {
			const char *id = obs_source_get_unversioned_id(s);
			if (id && strcmp(id, ID) == 0)
				++*static_cast<int *>(p);
			return true;
		},
		&n);
	return n;
}

} // namespace stats
