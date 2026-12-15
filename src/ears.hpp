// Ears: sounds only the streamer hears (OBS's audio monitoring device, never the stream or
// recordings, nothing in the Audio Mixer). See ears.cpp.
#pragma once

#include <string>

namespace ears {

// Plays `file` (a full path) at `volume` (0..1) through its private, monitored source. Any thread.
void play(const std::string &file, float volume);
void post_load(); // obs_module_post_load: offers "Play" to obs-websocket ("ears" vendor)
void unload();    // obs_module_unload

} // namespace ears
