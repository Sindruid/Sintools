// Sintools Alerts' source (alert-source.cpp), for overlay.cpp. The chat source is the shared engine's
// (obs-shared/sintools-chat/engine.hpp).
#pragma once

namespace ov {

void register_alert_source();
bool is_alert_id(const char *source_id); // sintools_alerts, or 0.3.0's sindruid_alerts
void alert_sources_reapply(); // UI thread

} // namespace ov
