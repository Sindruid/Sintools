// Sintools' AI voices: free text-to-speech models the settings page downloads on request (Alerts →
// Text-to-Speech → AI Voices), spoken by sintools-tts.exe (src/tts/helper/), a process of its own
// beside the plugin in tts/.
//
// - What's offered is data/tts/catalog.json (written by tools/tts/make-catalog.py from engines.json):
//   each engine's files (pinned links, sizes, SHA-256s), voices, measured speed and licence.
// - A download goes to plugin_config/sintools/tts/<engine>/, each file checked against its SHA-256
//   before it's kept. Then the engine's speed on this PC is measured once.
// - A voice is chosen like a Windows one, in the alerts' TTS Voice, as "st:<engine>:<voice>".
//   ov::tts_render() hands those here. The Japanese-accent preset is one choice for all AI voices
//   (tts/state.json), used by the engines that have it.
// - The helper starts when a voice first speaks, and stops after 10 minutes unused or when OBS closes.
#pragma once

#include "core/server.hpp"

#include <QString>

#include <memory>
#include <string>

namespace ov {
struct Pcm;
}

namespace tts {

void load();   // module load (UI thread): reads the catalog and what's installed; starts nothing
void unload(); // module unload: stops downloads and the helper

bool is_ai_voice(const QString &voice); // "st:..."
// `text` in an AI voice, at `speed` (× normal, 0.5..2: the alerts' TTS Speed). Null: not installed or it failed
// (logged). Slow: never on the UI or graphics thread.
std::shared_ptr<ov::Pcm> render(const QString &text, const QString &voice, double speed);

// The installed AI voices for the TTS Voice list: [{"id": "st:kokoro:af_heart", "label": "...", "group": "..."}]
std::string voices_json();

// /settings/api/tts and /settings/api/tts/... (any thread)
st::HttpResp api(const st::HttpReq &r);

} // namespace tts
