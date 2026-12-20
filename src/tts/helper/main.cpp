// sintools-tts.exe: Sintools' AI voices (Supertonic, Kokoro, Piper) through sherpa-onnx, in a process
// of its own. A crashing or huge model can't take OBS down, and sherpa-onnx (Apache-2.0) and the
// onnxruntime in it stay out of the GPL plugin and away from any other plugin's onnxruntime.dll.
//
// Sintools starts it when a voice is first used and keeps it while voices are used (src/tts/tts.cpp).
// It reads one request a line on stdin, tab-separated (no tabs or newlines in the text):
//   speak <kind> <model dir> <lexicon dir> <voice> <speed> <accent> <dialect> <noise> <noise_w> <text>
//     kind:    supertonic | kokoro | piper
//     voice:   the speaker number in the model
//     speed:   1 = normal, 0.5..2
//     accent:  "-" none, "light" or "strong" (the Japanese-accent presets; not Piper)
//     dialect: us | gb (which dictionary: lexicon dir's en-us.lex/en-gb.lex, Kokoro's us/gb one)
//     noise, noise_w: Piper's, from its model card (0 = sherpa-onnx's own)
// and answers "ok <sample rate> <samples> <ms>\n" then the samples as float32, or "err <why>\n".
// "ping" answers "ok\n". stdin closing ends it.
//
// For trying it by hand:
//   sintools-tts say <kind> <dir> <lexdir> <voice> <speed> <accent> <dialect> <out.wav> <text...>
//   sintools-tts phon <kind> <dir> <lexdir> <accent> <dialect> <text...>   (prints what's spoken)
#include "frontend.hpp"

#include <sherpa-onnx/c-api/c-api.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

struct Req {
	std::string kind, dir, lexdir, accent = "-", dialect = "us", text;
	int voice = 0;
	float speed = 1, noise = 0, noise_w = 0;
};

std::string path(const std::string &dir, const char *name)
{
	std::string p = dir;
	if (!p.empty() && p.back() != '/' && p.back() != '\\')
		p += '/';
	return p + name;
}

bool exists(const std::string &p)
{
	std::ifstream f(p, std::ios::binary);
	return (bool)f;
}

// ------------------------------------------------------------------ models (two kept loaded)

struct Model {
	std::string key;
	const SherpaOnnxOfflineTts *tts = nullptr;
	~Model()
	{
		if (tts)
			SherpaOnnxDestroyOfflineTts(tts);
	}
};

std::list<std::unique_ptr<Model>> g_models;

// sherpa-onnx-c-api.dll is delay-loaded (CMakeLists.txt): it and onnxruntime.dll aren't installed with
// Sintools but downloaded with the first AI voice, and the plugin says where (serve --runtime <dir>).
// They're loaded here by full path first, so a missing one is an error message, not a crash. Without
// --runtime (a dev build, tools/tts/*.py) they're looked for beside this exe.
std::string g_dll_err = "the AI voices' runtime wasn't loaded";

void load_runtime(const std::wstring &dir)
{
#ifdef _WIN32
	std::wstring d = dir;
	if (!d.empty() && d.back() != L'\\' && d.back() != L'/')
		d += L'\\';
	for (const wchar_t *name : {L"onnxruntime.dll", L"sherpa-onnx-c-api.dll"}) {
		HMODULE h = d.empty() ? LoadLibraryW(name)
				      : LoadLibraryExW((d + name).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
		if (!h) {
			char n[64];
			WideCharToMultiByte(CP_UTF8, 0, name, -1, n, sizeof n, nullptr, nullptr);
			g_dll_err = std::string("couldn't load ") + n + " (error " + std::to_string(GetLastError()) +
				    "); download the voice again";
			return;
		}
	}
#endif
	g_dll_err.clear();
}

int threads()
{
	unsigned n = std::thread::hardware_concurrency();
	return (int)std::clamp(n ? n / 2 : 2u, 1u, 4u);
}

const SherpaOnnxOfflineTts *model(const Req &r, std::string &err)
{
	if (!g_dll_err.empty()) {
		err = g_dll_err;
		return nullptr;
	}
	std::string key = r.kind + "|" + r.dir + "|" + std::to_string(r.noise) + "|" + std::to_string(r.noise_w);
	for (auto it = g_models.begin(); it != g_models.end(); ++it)
		if ((*it)->key == key) {
			g_models.splice(g_models.begin(), g_models, it);
			return g_models.front()->tts;
		}
	SherpaOnnxOfflineTtsConfig c;
	std::memset(&c, 0, sizeof c);
	c.model.num_threads = threads();
	c.model.provider = "cpu";
	c.max_num_sentences = 1;
	// (the strings live until the model is made)
	std::vector<std::string> keep;
	auto P = [&](const char *name) -> const char * {
		keep.push_back(path(r.dir, name));
		return keep.back().c_str();
	};
	keep.reserve(16);
	const char *need = nullptr;
	if (r.kind == "supertonic") {
		auto &s = c.model.supertonic;
		s.duration_predictor = P("duration_predictor.int8.onnx");
		s.text_encoder = P("text_encoder.int8.onnx");
		s.vector_estimator = P("vector_estimator.int8.onnx");
		s.vocoder = P("vocoder.int8.onnx");
		s.tts_json = P("tts.json");
		s.unicode_indexer = P("unicode_indexer.bin");
		s.voice_style = P("voice.bin");
		need = s.vocoder;
	} else if (r.kind == "kokoro") {
		auto &k = c.model.kokoro;
		k.model = P("model.int8.onnx");
		k.voices = P("voices.bin");
		k.tokens = P("tokens.txt");
		k.length_scale = 1;
		need = k.model;
	} else if (r.kind == "piper") {
		auto &v = c.model.vits;
		v.model = P("model.onnx");
		v.tokens = P("tokens.txt");
		v.noise_scale = r.noise > 0 ? r.noise : 0.667f;
		v.noise_scale_w = r.noise_w > 0 ? r.noise_w : 0.8f;
		v.length_scale = 1;
		need = v.model;
	} else {
		err = "unknown engine " + r.kind;
		return nullptr;
	}
	if (!exists(need)) {
		err = "the voice's files are missing (" + std::string(need) + "); download it again";
		return nullptr;
	}
	const SherpaOnnxOfflineTts *t = SherpaOnnxCreateOfflineTts(&c);
	if (!t) {
		err = "the voice model couldn't load";
		return nullptr;
	}
	auto m = std::make_unique<Model>();
	m->key = key;
	m->tts = t;
	g_models.push_front(std::move(m));
	while (g_models.size() > 2)
		g_models.pop_back();
	return t;
}

// ------------------------------------------------------------------ dictionaries (loaded once each)

std::map<std::string, std::unique_ptr<fe::Lexicon>> g_lex;

const fe::Lexicon *lexicon(const std::string &file, std::string &err)
{
	auto it = g_lex.find(file);
	if (it != g_lex.end())
		return it->second.get();
	auto l = std::make_unique<fe::Lexicon>();
	if (!l->load(file)) {
		err = "the pronouncing dictionary is missing (" + file + ")";
		return nullptr;
	}
	return (g_lex[file] = std::move(l)).get();
}

// ------------------------------------------------------------------ text -> what the model is given

struct Input {
	std::string text, lang = "en";
	std::vector<std::u32string> sounds; // empty: the model reads `text`
};

bool prepare(const Req &r, Input &in, std::string &err)
{
	std::vector<fe::Tok> toks = fe::normalize(r.text);
	if (toks.empty())
		return true;
	bool gb = r.dialect == "gb";
	auto espeak = [&]() { return lexicon(path(r.lexdir, gb ? "en-gb.lex" : "en-us.lex"), err); };
	if (r.kind == "supertonic") {
		if (r.accent == "strong") {
			auto L = espeak();
			if (!L)
				return false;
			in.text = fe::katakana(toks, *L);
			in.lang = "ja";
		} else if (r.accent == "light") { // (Japanese words in hiragana: the model's in Japanese)
			auto L = espeak();
			if (!L)
				return false;
			in.text = fe::join(toks, L);
			in.lang = "ja";
		} else {
			in.text = fe::join(toks);
			in.lang = "en";
		}
		return true;
	}
	if (r.kind == "kokoro") {
		if (r.accent == "light" || r.accent == "strong") {
			auto L = espeak();
			if (!L)
				return false;
			in.sounds = fe::accent(toks, *L, r.accent == "strong");
			return true;
		}
		auto L = lexicon(path(r.dir, gb ? "lexicon-gb-en.txt" : "lexicon-us-en.txt"), err);
		if (!L)
			return false;
		in.sounds = fe::phonemes(toks, *L);
		return true;
	}
	auto L = espeak();
	if (!L)
		return false;
	in.sounds = fe::phonemes(toks, *L);
	return true;
}

// ------------------------------------------------------------------ speaking

struct Audio {
	std::vector<float> pcm;
	int rate = 0;
	double ms = 0;
};

// Every voice about as loud: speech at about -20 dBFS RMS, peaks at most -1 dBFS.
void level(std::vector<float> &a)
{
	double sum = 0;
	size_t n = 0;
	float peak = 0;
	for (float x : a) {
		float ax = std::fabs(x);
		peak = std::max(peak, ax);
		if (ax > 0.02f) {
			sum += (double)x * x;
			n++;
		}
	}
	if (!n || peak <= 0)
		return;
	double rms = std::sqrt(sum / n);
	double g = std::min(0.1 / rms, 8.0);
	g = std::min(g, 0.89 / peak);
	for (float &x : a)
		x = (float)(x * g);
}

// Alerts speak right away and don't drag: silence before the speech is cut to 40 ms, after it to
// 150 ms, and any pause inside to 350 ms (Supertonic leaves half a second at the start and long gaps
// between sentences). Each cut is faded over 5 ms, so it never clicks.
void tighten(std::vector<float> &a, int rate)
{
	const size_t hop = (size_t)std::max(1, rate / 100); // 10 ms
	const size_t frames = a.size() / hop;
	if (frames < 3)
		return;
	std::vector<bool> loud(frames);
	for (size_t f = 0; f < frames; f++) {
		double sum = 0;
		for (size_t i = f * hop; i < (f + 1) * hop; i++)
			sum += (double)a[i] * a[i];
		loud[f] = std::sqrt(sum / hop) > 0.003; // about -50 dBFS, after level()
	}
	size_t first = 0, last = frames;
	while (first < frames && !loud[first])
		first++;
	if (first == frames)
		return;
	while (last > first && !loud[last - 1])
		last--;
	const size_t lead = 4, tail = 15, gap = 35; // frames of 10 ms
	std::vector<float> out;
	out.reserve(a.size());
	auto copy = [&](size_t from, size_t to) { // samples
		to = std::min(to, a.size());
		if (from >= to)
			return;
		size_t at = out.size(), n = to - from, fade = std::min<size_t>(hop / 2, n / 2);
		out.insert(out.end(), a.begin() + from, a.begin() + to);
		for (size_t i = 0; i < fade; i++) {
			float k = (float)i / fade;
			out[at + i] *= k;
			out[at + n - 1 - i] *= k;
		}
	};
	size_t start = first > lead ? first - lead : 0; // the run being copied, in frames
	size_t f = first;
	while (f < last) {
		if (loud[f]) {
			f++;
			continue;
		}
		size_t q = f;
		while (q < last && !loud[q])
			q++;
		if (q - f > gap) { // keep half the pause's allowance at each end of it
			copy(start * hop, (f + gap / 2) * hop);
			start = q - gap / 2;
		}
		f = q;
	}
	size_t end = std::min(frames, last + tail);
	copy(start * hop, end == frames ? a.size() : end * hop);
	a.swap(out);
}

// The voices garble past about 1.3x their normal pace (Supertonic drops whole syllables at 2x), so
// they speak at most MODEL_FAST and the rest of a faster TTS Speed is a time-stretch that keeps the
// pitch: WSOLA, 30 ms Hann windows overlapped by half, each moved up to 8 ms to where it lines up
// best with the one before (so the voice doesn't warble).
constexpr float MODEL_FAST = 1.3f;
void stretch(std::vector<float> &a, int rate, double tempo)
{
	if (tempo < 1.01 || rate <= 0 || a.empty())
		return;
	const long n = std::max(64, rate * 3 / 100) & ~1L; // window, in samples
	const long hs = n / 2;                               // its hop in the output
	const double ha = hs * tempo;                        // its hop in the input
	const long tol = std::max(8, rate * 8 / 1000);
	const size_t len = a.size();
	a.insert(a.end(), (size_t)(n + tol), 0.f); // (so the last window reaches the end)
	const long last = (long)a.size() - n;
	const size_t frames = (size_t)(len / ha) + 2;
	std::vector<float> w((size_t)n);
	for (long i = 0; i < n; i++)
		w[i] = (float)(0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / n));
	std::vector<float> out(frames * hs + n, 0.f), norm(out.size(), 0.f);
	long prev = 0;
	for (size_t k = 0; k < frames; k++) {
		const long target = std::min((long)std::lround(k * ha), last);
		long best = target;
		if (k) {
			const long nat = std::min(prev + hs, last); // where the last window carries on
			double top = -1e300;
			for (long d = -tol; d <= tol; d++) {
				const long s = target + d;
				if (s < 0 || s > last)
					continue;
				double c = 0;
				for (long i = 0; i < hs; i += 3)
					c += (double)a[s + i] * a[nat + i];
				if (c > top) {
					top = c;
					best = s;
				}
			}
		}
		const size_t at = k * hs;
		for (long i = 0; i < n; i++) {
			out[at + i] += w[i] * a[best + i];
			norm[at + i] += w[i];
		}
		prev = best;
	}
	const size_t keep = std::min(out.size(), (size_t)std::lround(len / tempo));
	for (size_t i = 0; i < keep; i++)
		out[i] = norm[i] > 1e-6f ? out[i] / norm[i] : 0.f;
	out.resize(keep);
	a.swap(out);
}

bool speak(const Req &r, Audio &out, std::string &err)
{
	auto t0 = std::chrono::steady_clock::now();
	Input in;
	if (!prepare(r, in, err))
		return false;
	const SherpaOnnxOfflineTts *tts = model(r, err);
	if (!tts)
		return false;
	out.rate = SherpaOnnxOfflineTtsSampleRate(tts);
	if (in.text.empty() && in.sounds.empty())
		return true;
	SherpaOnnxGenerationConfig g;
	std::memset(&g, 0, sizeof g);
	g.sid = r.voice;
	const float want = std::clamp(r.speed, 0.5f, 2.0f);
	g.speed = std::min(want, MODEL_FAST);
	g.silence_scale = 0.2f;
	std::string extra = "{\"lang\":\"" + in.lang + "\"}";
	if (r.kind == "supertonic")
		g.extra = extra.c_str();
	std::vector<int32_t> cps, lens;
	for (auto &s : in.sounds) {
		if (s.empty())
			continue;
		for (char32_t c : s)
			cps.push_back((int32_t)c);
		lens.push_back((int32_t)s.size());
	}
	if (!in.sounds.empty()) {
		if (cps.empty())
			return true;
		g.phoneme_codepoints = cps.data();
		g.phoneme_codepoints_lens = lens.data();
		g.phoneme_codepoints_num_sentences = (int32_t)lens.size();
	}
	const SherpaOnnxGeneratedAudio *a =
		SherpaOnnxOfflineTtsGenerateWithConfig(tts, in.sounds.empty() ? in.text.c_str() : "", &g, nullptr, nullptr);
	if (!a) {
		err = "the voice couldn't speak this";
		return false;
	}
	out.pcm.assign(a->samples, a->samples + a->n);
	out.rate = a->sample_rate;
	SherpaOnnxDestroyOfflineTtsGeneratedAudio(a);
	stretch(out.pcm, out.rate, (double)want / g.speed);
	level(out.pcm);
	tighten(out.pcm, out.rate);
	out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	return true;
}

// ------------------------------------------------------------------ the pipe

std::vector<std::string> split_tabs(const std::string &line, size_t max)
{
	std::vector<std::string> f;
	size_t s = 0;
	while (f.size() + 1 < max) {
		size_t t = line.find('\t', s);
		if (t == std::string::npos)
			break;
		f.push_back(line.substr(s, t - s));
		s = t + 1;
	}
	f.push_back(line.substr(s));
	return f;
}

float num(const std::string &s)
{
	try {
		return std::stof(s);
	} catch (...) {
		return 0;
	}
}

bool parse(const std::vector<std::string> &f, size_t at, Req &r, bool with_voice)
{
	// kind dir lexdir [voice speed] accent dialect
	size_t need = at + (with_voice ? 7 : 5);
	if (f.size() < need)
		return false;
	r.kind = f[at];
	r.dir = f[at + 1];
	r.lexdir = f[at + 2];
	size_t k = at + 3;
	if (with_voice) {
		r.voice = (int)num(f[k++]);
		r.speed = num(f[k++]);
		if (r.speed <= 0)
			r.speed = 1;
	}
	r.accent = f[k++];
	r.dialect = f[k++];
	return true;
}

int serve()
{
#ifdef _WIN32
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
#endif
	std::string line;
	while (std::getline(std::cin, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line == "ping") {
			std::fwrite("ok\n", 1, 3, stdout);
			std::fflush(stdout);
			continue;
		}
		auto f = split_tabs(line, 11);
		Req r;
		std::string err;
		Audio a;
		bool ok = f.size() == 11 && f[0] == "speak" && parse(f, 1, r, true);
		if (ok) {
			r.noise = num(f[8]);
			r.noise_w = num(f[9]);
			r.text = f[10];
			ok = speak(r, a, err);
		} else
			err = "bad request";
		std::string head;
		if (ok) {
			head = "ok\t" + std::to_string(a.rate) + "\t" + std::to_string(a.pcm.size()) + "\t" +
			       std::to_string((int)a.ms) + "\n";
			std::fwrite(head.data(), 1, head.size(), stdout);
			if (!a.pcm.empty())
				std::fwrite(a.pcm.data(), sizeof(float), a.pcm.size(), stdout);
		} else {
			std::replace(err.begin(), err.end(), '\n', ' ');
			head = "err\t" + err + "\n";
			std::fwrite(head.data(), 1, head.size(), stdout);
		}
		std::fflush(stdout);
	}
	return 0;
}

void write_wav(const std::string &file, const Audio &a)
{
	std::ofstream f(file, std::ios::binary);
	auto u32 = [&](uint32_t v) { f.write((const char *)&v, 4); };
	auto u16 = [&](uint16_t v) { f.write((const char *)&v, 2); };
	uint32_t bytes = (uint32_t)a.pcm.size() * 2;
	f.write("RIFF", 4);
	u32(36 + bytes);
	f.write("WAVEfmt ", 8);
	u32(16);
	u16(1);
	u16(1);
	u32(a.rate);
	u32(a.rate * 2);
	u16(2);
	u16(16);
	f.write("data", 4);
	u32(bytes);
	for (float x : a.pcm) {
		int16_t s = (int16_t)std::lround(std::clamp(x, -1.f, 1.f) * 32767);
		f.write((const char *)&s, 2);
	}
}

std::string rest(int argc, char **argv, int from)
{
	std::string t;
	for (int i = from; i < argc; i++) {
		if (i > from)
			t += ' ';
		t += argv[i];
	}
	return t;
}

} // namespace

int main(int argc, char **argv)
{
#ifdef _WIN32
	// arguments as UTF-8 (the console's code page would mangle "ジ")
	int wn = 0;
	LPWSTR *w = CommandLineToArgvW(GetCommandLineW(), &wn);
	std::vector<std::string> args;
	for (int i = 0; i < wn; i++) {
		int n = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, nullptr, 0, nullptr, nullptr);
		std::string s(n > 0 ? n - 1 : 0, '\0');
		WideCharToMultiByte(CP_UTF8, 0, w[i], -1, s.data(), n, nullptr, nullptr);
		args.push_back(s);
	}
	LocalFree(w);
	std::vector<char *> av;
	for (auto &s : args)
		av.push_back(s.data());
	argc = (int)av.size();
	argv = av.data();
	SetConsoleOutputCP(CP_UTF8);
#endif
	// --runtime <dir>, anywhere: where the DLLs are
	std::wstring runtime;
	for (int i = 1; i + 1 < argc; i++)
		if (std::strcmp(argv[i], "--runtime") == 0) {
			int n = MultiByteToWideChar(CP_UTF8, 0, argv[i + 1], -1, nullptr, 0);
			runtime.assign(n > 0 ? n - 1 : 0, L'\0');
			MultiByteToWideChar(CP_UTF8, 0, argv[i + 1], -1, runtime.data(), n);
			std::copy(argv + i + 2, argv + argc, argv + i);
			argc -= 2;
			break;
		}
	load_runtime(runtime);
	std::string cmd = argc > 1 ? argv[1] : "serve";
	if (cmd == "serve")
		return serve();
	std::vector<std::string> f(argv + 1, argv + argc);
	Req r;
	std::string err;
	if (cmd == "say" && argc >= 11 && parse(f, 1, r, true)) {
		r.text = rest(argc, argv, 10);
		Audio a;
		if (!speak(r, a, err)) {
			std::fprintf(stderr, "error: %s\n", err.c_str());
			return 1;
		}
		write_wav(argv[9], a);
		double secs = a.rate ? (double)a.pcm.size() / a.rate : 0;
		std::printf("%s: %.2f s of speech in %.0f ms (%.1fx real time)\n", argv[9], secs, a.ms,
			    a.ms > 0 ? secs * 1000 / a.ms : 0);
		return 0;
	}
	if (cmd == "phon" && argc >= 8 && parse(f, 1, r, false)) {
		r.text = rest(argc, argv, 7);
		Input in;
		if (!prepare(r, in, err)) {
			std::fprintf(stderr, "error: %s\n", err.c_str());
			return 1;
		}
		if (!in.text.empty())
			std::printf("[%s] %s\n", in.lang.c_str(), in.text.c_str());
		for (auto &s : in.sounds)
			std::printf("%s\n", fe::u8(s).c_str());
		return 0;
	}
	std::fprintf(stderr, "usage: sintools-tts [serve]\n"
			     "       sintools-tts say <kind> <dir> <lexdir> <voice> <speed> <accent> <dialect> <out.wav> <text>\n"
			     "       sintools-tts phon <kind> <dir> <lexdir> <accent> <dialect> <text>\n");
	return 2;
}
