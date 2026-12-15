// Sintools Alerts' sounds: .wav files read into stereo float, and messages read out with a
// Windows voice (SAPI, the voices in Settings -> Time & language -> Speech), into the same.
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

namespace ov {

struct Pcm {
	std::vector<float> l, r;
	uint32_t rate = 48000;
	double seconds() const { return rate ? (double)l.size() / rate : 0; }
};

// A .wav (PCM 8/16/24/32-bit or 32-bit float, mono or more channels) -> stereo float (null: not one)
std::shared_ptr<Pcm> decode_wav(const QByteArray &bytes);
std::shared_ptr<Pcm> load_wav(const QString &path); // (64 MB at most)

// The Windows voices' names (the desktop ones and the newer "OneCore" ones). Any thread; asked once.
QStringList tts_voices();
// `text` read out by `voice` ("" or unknown: the default) at `rate` (-10..10). Slow (as long as the
// speech takes to make): never on the UI or graphics thread. Viewers' text is never read as SAPI XML.
std::shared_ptr<Pcm> tts_render(const QString &text, const QString &voice, int rate);

} // namespace ov
