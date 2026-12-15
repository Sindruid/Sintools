// Sintools Direct Mic: the mic from AudioCleaner straight into OBS, through shared memory instead of
// a virtual cable. See directmic.cpp.
#pragma once

#include <string>

namespace dm {

void register_source();
void unload();

// For the settings page: {"sources":n,"connected":bool,"rate":..,"cleanMs":..,"lateMs":..,"driftPpm":..}
std::string status_json();

} // namespace dm
