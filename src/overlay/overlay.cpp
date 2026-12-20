// The overlays' life in OBS (see overlay.hpp).
#include "overlay.hpp"
#include "alerts.hpp"
#include "engine.hpp"
#include "events.hpp"
#include "provider.hpp"
#include "sources.hpp"
#include "settings.hpp"
#include "tips/tips.hpp"

namespace ov {

void register_sources()
{
	EngineHost h;
	h.plugin = "sintools";
	h.provider = sintools_provider;
	h.owns_async = false; // (Chat+ starts and stops cp::async: chat/chat.cpp)
	h.open_look_settings = [] { st::open_settings("overlay"); };
	h.look_settings_name = "Sintools' settings (Tools → Sintools: Settings)";
	engine_load(std::move(h));
	st::chat_look_seed(); // (the first time: the look the older settings page set)
	engine_register(CHAT_ID, "Sintools Chat", false, false, "Sintools Chat (OBSPETS)");
	engine_register(OLD_SINTOOLS_ID, "Sintools Chat (old)", true, false); // (0.3.0's, as Sintools: hidden)
	register_alert_source();
}

void loaded()
{
	engine_loaded();
	events_loaded();
	tips::tips_loaded();
	alert_sources_reapply();
}

void account_changed()
{
	engine_account_changed();
	events_account_changed();
	on_ui([] { alert_sources_reapply(); });
}

void exit()
{
	events_exit(); // (before the feed: its timers are the feed's host()'s children)
	tips::tips_exit(); // (the same)
	engine_exit();
}

void unload()
{
	alert_audio_stop();
	engine_unload();
}

} // namespace ov
