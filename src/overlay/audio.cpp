// Sintools Alerts' sounds (see audio.hpp).
#include "audio.hpp"
#include "util.hpp"
#include "tts/tts.hpp"

#include <QFile>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sapi.h>
#include <shlwapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#endif

namespace ov {

namespace {

uint32_t le32(const uint8_t *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

} // namespace

std::shared_ptr<Pcm> decode_wav(const QByteArray &b)
{
	auto *d = reinterpret_cast<const uint8_t *>(b.constData());
	size_t n = (size_t)b.size();
	if (n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4))
		return nullptr;
	uint16_t tag = 0, ch = 0, bits = 0;
	uint32_t rate = 0;
	const uint8_t *data = nullptr;
	size_t data_n = 0;
	for (size_t at = 12; at + 8 <= n;) {
		uint32_t sz = le32(d + at + 4);
		const uint8_t *body = d + at + 8;
		size_t avail = std::min<size_t>(sz, n - at - 8);
		if (!memcmp(d + at, "fmt ", 4) && avail >= 16) {
			tag = le16(body);
			ch = le16(body + 2);
			rate = le32(body + 4);
			bits = le16(body + 14);
			if (tag == 0xFFFE && avail >= 26)
				tag = le16(body + 24);
		} else if (!memcmp(d + at, "data", 4)) {
			data = body;
			data_n = avail;
		}
		at += 8 + (size_t)sz + (sz & 1);
	}
	if (!data || !ch || rate < 8000 || rate > 384000 || (tag != 1 && tag != 3) || (tag == 3 && bits != 32) ||
	    (bits != 8 && bits != 16 && bits != 24 && bits != 32))
		return nullptr;
	size_t bps = bits / 8, frames = data_n / (bps * ch);
	if (!frames)
		return nullptr;
	auto out = std::make_shared<Pcm>();
	out->rate = rate;
	out->l.resize(frames);
	out->r.resize(frames);
	auto sample = [&](const uint8_t *p) -> float {
		if (tag == 3) {
			float v;
			memcpy(&v, p, 4);
			return std::isfinite(v) ? std::clamp(v, -1.f, 1.f) : 0.f;
		}
		switch (bits) {
		case 8:
			return (p[0] - 128) / 128.f;
		case 16:
			return (int16_t)le16(p) / 32768.f;
		case 24:
			return (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) / 2147483648.f;
		case 32:
			return (int32_t)le32(p) / 2147483648.f;
		}
		return 0;
	};
	for (size_t i = 0; i < frames; i++) {
		const uint8_t *fr = data + i * bps * ch;
		out->l[i] = sample(fr);
		out->r[i] = ch > 1 ? sample(fr + bps) : out->l[i];
	}
	return out;
}

std::shared_ptr<Pcm> load_wav(const QString &path)
{
	QFile f(path);
	if (path.isEmpty() || !f.open(QIODevice::ReadOnly) || f.size() > (64 << 20))
		return nullptr;
	return decode_wav(f.readAll());
}

std::shared_ptr<Pcm> load_sound(const QString &path)
{
	QFile f(path);
	if (path.isEmpty() || !f.open(QIODevice::ReadOnly) || f.size() > (64 << 20))
		return nullptr;
	QByteArray b = f.readAll();
	if (auto p = decode_wav(b))
		return p;
	return decode_media(b);
}

std::string sound_file_ext(const QByteArray &b)
{
	if (decode_wav(b))
		return "wav";
	auto at = [&](int i, const char *s) { return b.size() >= i + (int)strlen(s) && !memcmp(b.constData() + i, s, strlen(s)); };
	const auto *u = reinterpret_cast<const uint8_t *>(b.constData());
	std::string ext = at(0, "OggS")                                  ? "ogg"
			  : at(0, "fLaC")                                ? "flac"
			  : at(4, "ftyp")                                ? "m4a"
			  : at(0, "\x1A\x45\xDF\xA3")                    ? "webm"
			  : at(0, "ID3") || (b.size() > 2 && u[0] == 0xFF && (u[1] & 0xE0) == 0xE0) ? "mp3"
											 : "";
	// (the name is only a guess from the first bytes: Windows has to be able to play it)
	return !ext.empty() && decode_media(b) ? ext : "";
}

#ifdef _WIN32

namespace {

template<class T> struct Com {
	T *p = nullptr;
	~Com()
	{
		if (p)
			p->Release();
	}
	T **operator&() { return &p; }
	T *operator->() { return p; }
	explicit operator bool() const { return p != nullptr; }
};

struct ComInit {
	bool un;
	ComInit() { un = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
	~ComInit()
	{
		if (un)
			CoUninitialize();
	}
};

// The desktop voices, then the OneCore ones (Windows 10 and 11's), each name once
const wchar_t *VOICE_KEYS[] = {L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices",
			       L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices"};

// Calls `fn(name, token)` for every voice until it returns true.
template<class F> void each_voice(F fn)
{
	QStringList seen;
	for (const wchar_t *key : VOICE_KEYS) {
		Com<ISpObjectTokenCategory> cat;
		if (FAILED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_ISpObjectTokenCategory,
					    (void **)&cat)) ||
		    FAILED(cat->SetId(key, FALSE)))
			continue;
		Com<IEnumSpObjectTokens> en;
		ULONG count = 0;
		if (FAILED(cat->EnumTokens(nullptr, nullptr, &en)) || FAILED(en->GetCount(&count)))
			continue;
		for (ULONG i = 0; i < count; i++) {
			Com<ISpObjectToken> tok;
			if (FAILED(en->Item(i, &tok)))
				continue;
			WCHAR *desc = nullptr;
			if (FAILED(tok->GetStringValue(nullptr, &desc)) || !desc)
				continue;
			QString name = QString::fromWCharArray(desc);
			CoTaskMemFree(desc);
			if (name.isEmpty() || seen.contains(name))
				continue;
			seen << name;
			if (fn(name, tok.p))
				return;
		}
	}
}

} // namespace

QStringList tts_voices()
{
	static std::mutex mu;
	static QStringList voices;
	static bool asked = false;
	std::lock_guard<std::mutex> g(mu);
	if (!asked) {
		asked = true;
		ComInit com;
		each_voice([](const QString &name, ISpObjectToken *) {
			voices << name;
			return false;
		});
	}
	return voices;
}

std::shared_ptr<Pcm> tts_render(const QString &text, const QString &voice, double speed)
{
	if (text.trimmed().isEmpty())
		return nullptr;
	speed = std::clamp(std::isfinite(speed) ? speed : 1.0, 0.5, 2.0);
	if (tts::is_ai_voice(voice)) { // an AI voice (tts/); if it can't speak, Windows' default voice does
		if (auto p = tts::render(text, voice, speed))
			return p;
		return tts_render(text, QString(), speed);
	}
	ComInit com;
	Com<ISpVoice> v;
	HRESULT made = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void **)&v);
	if (FAILED(made)) {
		st::warn("alerts: Windows speech couldn't start (0x%08lx), so the voice is silent", (unsigned long)made);
		return nullptr;
	}
	if (!voice.isEmpty())
		each_voice([&](const QString &name, ISpObjectToken *tok) {
			if (name != voice)
				return false;
			if (FAILED(v->SetVoice(tok)))
				st::warn("alerts: couldn't use the voice %s; the default speaks", voice.toUtf8().constData());
			return true;
		});
	// (Windows' rate: 10 is about 3× normal, -10 a third, so 2× is about 6)
	v->SetRate(std::clamp((int)std::lround(10 * std::log(speed) / std::log(3.0)), -10, 10));
	v->SetVolume(100);
	Com<IStream> mem;
	if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)))
		return nullptr;
	Com<ISpStream> out;
	if (FAILED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_ISpStream, (void **)&out)))
		return nullptr;
	WAVEFORMATEX fmt = {};
	fmt.wFormatTag = WAVE_FORMAT_PCM;
	fmt.nChannels = 1;
	fmt.nSamplesPerSec = 48000;
	fmt.wBitsPerSample = 16;
	fmt.nBlockAlign = 2;
	fmt.nAvgBytesPerSec = 96000;
	if (FAILED(out->SetBaseStream(mem.p, SPDFID_WaveFormatEx, &fmt)) || FAILED(v->SetOutput(out.p, TRUE)))
		return nullptr;
	std::wstring w = text.toStdWString();
	// SPF_IS_NOT_XML: a viewer's "<volume level=...>" is read, not obeyed
	HRESULT hr = v->Speak(w.c_str(), SPF_IS_NOT_XML | SPF_PURGEBEFORESPEAK, nullptr);
	v->SetOutput(nullptr, FALSE);
	if (FAILED(hr)) {
		st::warn("alerts: the voice couldn't speak (0x%08lx)", (unsigned long)hr);
		return nullptr;
	}
	STATSTG stat = {};
	if (FAILED(mem->Stat(&stat, STATFLAG_NONAME)))
		return nullptr;
	size_t bytes = (size_t)std::min<ULONGLONG>(stat.cbSize.QuadPart, 96000ull * 120); // (2 minutes at most)
	LARGE_INTEGER zero = {};
	mem->Seek(zero, STREAM_SEEK_SET, nullptr);
	std::vector<int16_t> s(bytes / 2);
	ULONG got = 0;
	if (s.empty() || FAILED(mem->Read(s.data(), (ULONG)(s.size() * 2), &got))) {
		st::warn("alerts: the voice made no sound");
		return nullptr;
	}
	s.resize(got / 2);
	auto pcm = std::make_shared<Pcm>();
	pcm->rate = 48000;
	pcm->l.resize(s.size());
	// Voices come out at very different levels (some near full scale): each is brought to the
	// built-in alert sounds' peak, so the voice volume means the same with every voice.
	int peak = 1;
	for (int16_t v : s)
		peak = std::max(peak, std::abs((int)v));
	float k = .52f / (peak / 32768.f);
	for (size_t i = 0; i < s.size(); i++)
		pcm->l[i] = std::clamp(s[i] / 32768.f * k, -1.f, 1.f);
	pcm->r = pcm->l;
	return pcm;
}

// ------------------------------------------------------------------ other sound files (Media Foundation)

namespace {

const size_t MAX_SECONDS = 600; // (an alert sound; a longer file is cut here)

// Everything the reader gives, as stereo float at the file's own rate (OBS resamples)
std::shared_ptr<Pcm> read_all(IMFSourceReader *rd)
{
	const DWORD AUDIO = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
	rd->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
	if (FAILED(rd->SetStreamSelection(AUDIO, TRUE)))
		return nullptr;
	Com<IMFMediaType> want;
	if (FAILED(MFCreateMediaType(&want)) || FAILED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
	    FAILED(want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float)) || FAILED(rd->SetCurrentMediaType(AUDIO, nullptr, want.p)))
		return nullptr;
	Com<IMFMediaType> got;
	if (FAILED(rd->GetCurrentMediaType(AUDIO, &got)))
		return nullptr;
	UINT32 ch = MFGetAttributeUINT32(got.p, MF_MT_AUDIO_NUM_CHANNELS, 0);
	UINT32 rate = MFGetAttributeUINT32(got.p, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
	if (!ch || rate < 8000 || rate > 384000)
		return nullptr;
	auto out = std::make_shared<Pcm>();
	out->rate = rate;
	const size_t most = MAX_SECONDS * rate;
	while (out->l.size() < most) {
		DWORD flags = 0;
		Com<IMFSample> smp;
		if (FAILED(rd->ReadSample(AUDIO, 0, nullptr, &flags, nullptr, &smp)) || (flags & MF_SOURCE_READERF_ERROR))
			return nullptr;
		if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
			break;
		if (!smp)
			continue;
		Com<IMFMediaBuffer> buf;
		if (FAILED(smp->ConvertToContiguousBuffer(&buf)))
			return nullptr;
		BYTE *p = nullptr;
		DWORD n = 0;
		if (FAILED(buf->Lock(&p, nullptr, &n)))
			return nullptr;
		const float *f = reinterpret_cast<const float *>(p);
		size_t frames = std::min(n / (sizeof(float) * ch), most - out->l.size());
		for (size_t i = 0; i < frames; i++) {
			float l = f[i * ch], r = ch > 1 ? f[i * ch + 1] : l;
			out->l.push_back(std::isfinite(l) ? std::clamp(l, -1.f, 1.f) : 0.f);
			out->r.push_back(std::isfinite(r) ? std::clamp(r, -1.f, 1.f) : 0.f);
		}
		buf->Unlock();
	}
	return out->l.empty() ? nullptr : out;
}

struct MfInit {
	ComInit com;
	bool ok;
	MfInit() { ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)); }
	~MfInit()
	{
		if (ok)
			MFShutdown();
	}
};

} // namespace

std::shared_ptr<Pcm> decode_media(const QByteArray &bytes)
{
	if (bytes.isEmpty() || bytes.size() > (64 << 20))
		return nullptr;
	MfInit mf;
	if (!mf.ok)
		return nullptr;
	Com<IStream> mem;
	mem.p = SHCreateMemStream(reinterpret_cast<const BYTE *>(bytes.constData()), (UINT)bytes.size());
	Com<IMFByteStream> bs;
	Com<IMFSourceReader> rd;
	if (!mem || FAILED(MFCreateMFByteStreamOnStream(mem.p, &bs)) ||
	    FAILED(MFCreateSourceReaderFromByteStream(bs.p, nullptr, &rd)))
		return nullptr;
	return read_all(rd.p);
}

#else

std::shared_ptr<Pcm> decode_media(const QByteArray &)
{
	return nullptr;
}

QStringList tts_voices()
{
	return {};
}

std::shared_ptr<Pcm> tts_render(const QString &, const QString &, double)
{
	return nullptr;
}

#endif

} // namespace ov
