// Sintools Alerts' sounds: .wav, .mp3, .m4a, .flac and .ogg files read into stereo float, and messages read out with a
// Windows voice (SAPI, the voices in Settings -> Time & language -> Speech), into the same.
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <memory>
#include <string>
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
// Any sound Windows can play (Media Foundation): MP3, M4A/AAC, FLAC, the sound of an MP4, and Ogg
// or WebM where Windows has their codecs. Any thread (it sets up COM itself). Null: not one.
std::shared_ptr<Pcm> decode_media(const QByteArray &bytes);
std::shared_ptr<Pcm> load_sound(const QString &path); // a .wav, else decode_media (64 MB at most)
// The file name ending for a sound file's bytes ("wav", "mp3", "m4a", "flac", "ogg", "webm"), or ""
// when it isn't one this PC can play.
std::string sound_file_ext(const QByteArray &bytes);

// The Windows voices' names (the desktop ones and the newer "OneCore" ones). Any thread; asked once.
QStringList tts_voices();
// `text` read out by `voice` ("" or unknown: the default) at `speed` (× normal, 0.5..2) and `pitch`
// (semitones, -12..12, its speed kept). Slow (as long as the speech takes to make): never on the UI or
// graphics thread. Viewers' text is never read as SAPI XML.
std::shared_ptr<Pcm> tts_render(const QString &text, const QString &voice, double speed, double pitch = 0);
// `semitones` higher (or lower), as long as it was: any voice, Windows' or an AI one
void pitch_shift(Pcm &p, double semitones);

} // namespace ov
