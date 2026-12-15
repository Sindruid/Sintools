// Sintools Direct Mic: the mic from AudioCleaner straight into OBS, through shared memory instead of
// a virtual cable. See directmic.cpp.
#pragma once

#include <string>

namespace dm {

void register_source();
void unload();

// For the settings page: {"sources":n,"mixer":channel or 0,"mixerName":..,"connected":bool,"rate":..,"cleanMs":..,"lateMs":..,"driftPpm":..}
std::string status_json();

// Puts a Direct Mic in a free Mic/Aux slot (Settings → Audio), so it's in the audio mixer without being
// in any scene. Reuses an existing Direct Mic. Returns status_json(), or {"error":..}. Any thread.
std::string add_to_mixer();

} // namespace dm
