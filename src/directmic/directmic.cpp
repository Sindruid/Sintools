// Sintools Direct Mic: an audio source that takes the cleaned mic straight from AudioCleaner.
//
// AudioCleaner (a separate app, not released yet) cleans the mic and plays it into a virtual cable,
// which OBS records like any mic. That path costs the cable's output buffer and a Windows audio
// engine pass, and OBS stamps the audio when it arrives, not when it was said. AudioCleaner also
// publishes each cleaned block in shared memory, stamped with the moment it was spoken (the mic's
// own capture time less the cleaning's delay). This source reads that, so OBS gets the voice
// sooner and places it exactly in time.
//
// The shared memory is a contract with AudioCleaner's Core/DirectMicFeed.cs (its comment has the
// layout); change both together.
//
// Clocks: the mic runs on its own crystal, OBS on the PC's (QPC). OBS counts samples, so the voice
// would slowly drift from the timestamps. The reader keeps a running sample clock and, when it is
// more than 1 ms off the stamps, adds or drops a few samples: up to 24 a block (0.5 ms) in near
// silence, or one a block over speech once it is 5 ms off (a 0.2% stretch nobody hears).
//
// One reader thread serves every Direct Mic source (normally one). It waits on AudioCleaner's event,
// so it costs nothing between blocks.
#include "directmic.hpp"
#include "util.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dm {
namespace {

constexpr const wchar_t *MAP_NAME = L"Local\\AudioCleaner.DirectMic";
constexpr const wchar_t *EVENT_NAME = L"Local\\AudioCleaner.DirectMic.Data";
constexpr uint32_t MAGIC = 0x4D444341; // "ACDM"
constexpr uint32_t VERSION = 1;
constexpr size_t SLOT_HEAD = 32;

#pragma pack(push, 1)
struct Header {
	uint32_t magic, version, header_bytes, slot_count, slot_bytes, max_frames, pid, session;
	int64_t write_seq;
	int64_t heartbeat_100ns;
	uint32_t delay_us;
};
#pragma pack(pop)

constexpr int64_t HEARTBEAT_NS = 500'000'000;  // no block this long: AudioCleaner isn't feeding
constexpr double REANCHOR_MS = 60.0;           // further off than this: start the clock over
constexpr int QUIET_STEP = 24;                 // samples added or dropped per near-silent block
constexpr float QUIET_PEAK = 0.003f;           // about -50 dBFS

struct Reader {
	std::mutex mx; // the sources, and the status
	std::condition_variable cv;
	std::vector<obs_source_t *> sources;
	std::thread th;
	std::atomic<bool> stop{false};
	bool running = false;

	// shared memory
	HANDLE map = nullptr, ev = nullptr;
	const uint8_t *base = nullptr;
	uint32_t session = 0;
	int64_t read_seq = 0;

	// sample clock
	bool anchored = false;
	uint64_t anchor_ns = 0;
	uint64_t out_frames = 0;
	uint32_t rate = 0;
	double err_ms = 0;
	int64_t frames_in = 0, frames_fixed = 0;

	// status (under mx)
	bool connected = false;
	double late_ms = 0, clean_ms = 0;
	uint32_t st_rate = 0, pid = 0;
	uint64_t blocks = 0, torn = 0, reanchors = 0;

	std::vector<float> in, out;
};

Reader &R()
{
	static Reader r;
	return r;
}

void close_map(Reader &r)
{
	if (r.base)
		UnmapViewOfFile(r.base);
	if (r.map)
		CloseHandle(r.map);
	if (r.ev)
		CloseHandle(r.ev);
	r.base = nullptr;
	r.map = r.ev = nullptr;
	r.anchored = false;
}

const Header *hdr(Reader &r)
{
	return reinterpret_cast<const Header *>(r.base);
}

int64_t load64(const void *p)
{
	return reinterpret_cast<const std::atomic<int64_t> *>(p)->load(std::memory_order_acquire);
}

bool open_map(Reader &r)
{
	r.map = OpenFileMappingW(FILE_MAP_READ, FALSE, MAP_NAME);
	if (!r.map)
		return false;
	r.base = static_cast<const uint8_t *>(MapViewOfFile(r.map, FILE_MAP_READ, 0, 0, 0));
	if (!r.base) {
		close_map(r);
		return false;
	}
	const Header *h = hdr(r);
	MEMORY_BASIC_INFORMATION mbi{};
	VirtualQuery(r.base, &mbi, sizeof mbi);
	size_t need = (size_t)h->header_bytes + (size_t)h->slot_count * h->slot_bytes;
	if (h->magic != MAGIC || h->version != VERSION || h->slot_count == 0 ||
	    h->slot_bytes < SLOT_HEAD + (size_t)h->max_frames * 8 || mbi.RegionSize < need) {
		st::warn("Direct Mic: AudioCleaner's feed is a different version (%u); update AudioCleaner or Sintools",
			 h->version);
		close_map(r);
		return false;
	}
	r.ev = OpenEventW(SYNCHRONIZE, FALSE, EVENT_NAME);
	r.session = h->session;
	r.read_seq = load64(&h->write_seq);
	r.anchored = false;
	st::info("Direct Mic: reading AudioCleaner's feed (process %u)", h->pid);
	return true;
}

// Linear interpolation of a stereo block from n to m frames.
void stretch(const float *x, size_t n, float *y, size_t m)
{
	if (n == m || n < 2 || m < 2) {
		for (size_t i = 0; i < m * 2; i++)
			y[i] = x[std::min(i / 2, n - 1) * 2 + (i & 1)];
		return;
	}
	double step = (double)(n - 1) / (double)(m - 1);
	for (size_t i = 0; i < m; i++) {
		double p = i * step;
		size_t k = std::min((size_t)p, n - 2);
		float f = (float)(p - k);
		y[2 * i] = x[2 * k] + f * (x[2 * k + 2] - x[2 * k]);
		y[2 * i + 1] = x[2 * k + 1] + f * (x[2 * k + 3] - x[2 * k + 1]);
	}
}

void emit(Reader &r, const float *data, uint32_t frames, uint32_t rate, int64_t ts_100ns)
{
	uint64_t spoken_ns = (uint64_t)ts_100ns * 100;
	if (r.anchored && rate != r.rate)
		r.anchored = false;
	uint64_t expect_ns = r.anchor_ns + (uint64_t)((double)r.out_frames * 1e9 / rate);
	double err = r.anchored ? ((double)spoken_ns - (double)expect_ns) / 1e6 : 0;
	if (!r.anchored || std::fabs(err) > REANCHOR_MS) {
		if (r.anchored) {
			r.reanchors++;
			st::info("Direct Mic: the clock was %.1f ms off; starting it over", err);
		}
		r.anchored = true;
		r.rate = rate;
		r.anchor_ns = spoken_ns;
		r.out_frames = 0;
		r.err_ms = 0;
		r.frames_in = r.frames_fixed = 0;
		expect_ns = spoken_ns;
		err = 0;
	}
	r.err_ms = 0.9 * r.err_ms + 0.1 * err;

	float peak = 0;
	for (uint32_t i = 0; i < frames * 2; i++)
		peak = std::max(peak, std::fabs(data[i]));
	bool quiet = peak < QUIET_PEAK;

	// Positive: the stamps run ahead of the samples (the mic's clock is slow), so add samples.
	int delta = 0;
	double per = 1000.0 / rate;
	if (std::fabs(r.err_ms) > 1.0) {
		int want = (int)std::lround(r.err_ms / per);
		if (quiet)
			delta = std::clamp(want, -QUIET_STEP, QUIET_STEP);
		else if (std::fabs(r.err_ms) > 5.0)
			delta = want > 0 ? 1 : -1;
		delta = std::clamp(delta, -(int)frames / 4, (int)frames / 4);
		r.err_ms -= delta * per;
	}

	uint32_t m = (uint32_t)((int)frames + delta);
	const float *outp = data;
	if (delta != 0) {
		if (r.out.size() < (size_t)m * 2)
			r.out.resize((size_t)m * 2);
		stretch(data, frames, r.out.data(), m);
		outp = r.out.data();
	}
	r.frames_in += frames;
	r.frames_fixed += delta;

	obs_source_audio a = {};
	a.data[0] = reinterpret_cast<const uint8_t *>(outp);
	a.frames = m;
	a.speakers = SPEAKERS_STEREO;
	a.format = AUDIO_FORMAT_FLOAT;
	a.samples_per_sec = rate;
	a.timestamp = expect_ns;
	r.out_frames += m;

	std::lock_guard<std::mutex> lk(r.mx);
	for (obs_source_t *s : r.sources)
		obs_source_output_audio(s, &a);
	r.blocks++;
	r.st_rate = rate;
	uint64_t now = os_gettime_ns();
	double block_end_ms = ((double)spoken_ns + (double)frames * 1e9 / rate) / 1e6;
	r.late_ms = 0.95 * r.late_ms + 0.05 * ((double)now / 1e6 - block_end_ms);
}

void run()
{
	Reader &r = R();
	uint64_t next_try = 0;
	while (!r.stop) {
		{
			std::unique_lock<std::mutex> lk(r.mx);
			r.cv.wait(lk, [&] { return r.stop || !r.sources.empty(); });
		}
		if (r.stop)
			break;

		if (!r.base) {
			uint64_t now = os_gettime_ns();
			if (now >= next_try) {
				next_try = now + 500'000'000;
				open_map(r);
			}
			if (!r.base) {
				{
					std::lock_guard<std::mutex> lk(r.mx);
					r.connected = false;
				}
				Sleep(100);
				continue;
			}
		}

		if (r.ev)
			WaitForSingleObject(r.ev, 20);
		else
			Sleep(2);

		const Header *h = hdr(r);
		if (h->session != r.session) {
			// AudioCleaner restarted its stream: start from what it writes next
			r.session = h->session;
			r.read_seq = load64(&h->write_seq);
			r.anchored = false;
			if (!r.ev)
				r.ev = OpenEventW(SYNCHRONIZE, FALSE, EVENT_NAME);
		}
		int64_t ws = load64(&h->write_seq);
		if (ws < r.read_seq || ws - r.read_seq > (int64_t)h->slot_count - 2) {
			r.read_seq = std::max<int64_t>(0, ws - 2); // fell behind (or the writer started over)
			r.anchored = false;
		}
		for (; r.read_seq < ws && !r.stop; r.read_seq++) {
			const uint8_t *slot = r.base + h->header_bytes + (size_t)(r.read_seq % h->slot_count) * h->slot_bytes;
			if (load64(slot + 8) != r.read_seq)
				break;
			int64_t ts = *reinterpret_cast<const int64_t *>(slot + 16);
			uint32_t frames = *reinterpret_cast<const uint32_t *>(slot + 24);
			uint32_t rate = *reinterpret_cast<const uint32_t *>(slot + 28);
			if (frames == 0 || frames > h->max_frames || rate < 8000 || rate > 384000)
				continue;
			if (r.in.size() < (size_t)frames * 2)
				r.in.resize((size_t)frames * 2);
			std::memcpy(r.in.data(), slot + SLOT_HEAD, (size_t)frames * 8);
			std::atomic_thread_fence(std::memory_order_acquire);
			if (load64(slot) != r.read_seq) { // overwritten while we copied
				std::lock_guard<std::mutex> lk(r.mx);
				r.torn++;
				r.anchored = false;
				continue;
			}
			emit(r, r.in.data(), frames, rate, ts);
		}

		int64_t hb = load64(&h->heartbeat_100ns);
		bool live = hb > 0 && (int64_t)os_gettime_ns() - hb * 100 < HEARTBEAT_NS;
		std::lock_guard<std::mutex> lk(r.mx);
		if (live != r.connected)
			st::info(live ? "Direct Mic: AudioCleaner is feeding" : "Direct Mic: AudioCleaner stopped feeding");
		r.connected = live;
		r.clean_ms = h->delay_us / 1000.0;
		r.pid = h->pid;
		if (!live)
			r.anchored = false;
	}
	close_map(r);
}

void ensure_thread()
{
	Reader &r = R();
	if (r.running)
		return;
	r.running = true;
	r.stop = false;
	r.th = std::thread(run);
}

// ------------------------------------------------------------------ the source

const char *get_name(void *)
{
	return "Sintools Direct Mic";
}

void *create(obs_data_t *, obs_source_t *source)
{
	Reader &r = R();
	{
		std::lock_guard<std::mutex> lk(r.mx);
		r.sources.push_back(source);
	}
	r.cv.notify_all();
	ensure_thread();
	return source;
}

void destroy(void *data)
{
	Reader &r = R();
	std::lock_guard<std::mutex> lk(r.mx);
	r.sources.erase(std::remove(r.sources.begin(), r.sources.end(), static_cast<obs_source_t *>(data)),
			r.sources.end());
}

std::string status_text()
{
	Reader &r = R();
	std::lock_guard<std::mutex> lk(r.mx);
	if (!r.connected)
		return "Waiting for AudioCleaner.";
	char buf[256];
	snprintf(buf, sizeof buf,
		 "Live at %u Hz. Your voice reaches OBS %.0f ms after you speak (%.0f ms of it is the cleaning).",
		 r.st_rate, std::max(0.0, r.late_ms), r.clean_ms);
	return buf;
}

obs_properties_t *get_properties(void *)
{
	obs_properties_t *p = obs_properties_create();
	obs_property_t *s = obs_properties_add_text(p, "status", status_text().c_str(), OBS_TEXT_INFO);
	obs_property_text_set_info_word_wrap(s, true);
	obs_property_t *i = obs_properties_add_text(
		p, "about",
		"Your mic from AudioCleaner (not released yet), straight into OBS. Setup: Tools → Sintools: Settings → "
		"Direct Mic.",
		OBS_TEXT_INFO);
	obs_property_text_set_info_word_wrap(i, true);
	return p;
}

} // namespace

void register_source()
{
	obs_source_info si = {};
	si.id = "sintools_direct_mic";
	si.type = OBS_SOURCE_TYPE_INPUT;
	si.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE;
	si.icon_type = OBS_ICON_TYPE_AUDIO_INPUT;
	si.get_name = get_name;
	si.create = create;
	si.destroy = destroy;
	si.get_properties = get_properties;
	obs_register_source(&si);
}

void unload()
{
	Reader &r = R();
	if (!r.running)
		return;
	r.stop = true;
	r.cv.notify_all();
	if (r.th.joinable())
		r.th.join();
	r.running = false;
}

// ------------------------------------------------------------------ the audio mixer

namespace {

constexpr const char *ID = "sintools_direct_mic";

// OBS's global audio slots: channels 1-2 are Desktop Audio, 3-6 Mic/Auxiliary Audio (Settings → Audio).
// A source in one of them is in the mixer without being in any scene, and OBS saves it with the
// scene collection (as DesktopAudioDevice1..2 / AuxAudioDevice1..4).
constexpr int FIRST_AUX = 3, LAST_CHANNEL = 6;

int find_channel(std::string *name = nullptr) // the slot holding a Direct Mic (and its name), or 0
{
	for (int ch = 1; ch <= LAST_CHANNEL; ch++) {
		obs_source_t *s = obs_get_output_source(ch);
		bool ours = s && strcmp(obs_source_get_unversioned_id(s), ID) == 0;
		if (ours && name)
			*name = obs_source_get_name(s) ? obs_source_get_name(s) : "";
		obs_source_release(s);
		if (ours)
			return ch;
	}
	return 0;
}

std::string json_string(const std::string &v)
{
	std::string o = "\"";
	for (unsigned char c : v) {
		if (c == '"' || c == '\\')
			o += '\\', o += (char)c;
		else if (c < 0x20) {
			char b[8];
			snprintf(b, sizeof b, "\\u%04x", c);
			o += b;
		} else
			o += (char)c;
	}
	return o + "\"";
}

struct MixerTask {
	int channel = 0;
	bool full = false;
};

void add_on_ui(void *p)
{
	auto *t = static_cast<MixerTask *>(p);
	if ((t->channel = find_channel()))
		return;
	int free_ch = 0;
	for (int ch = FIRST_AUX; ch <= LAST_CHANNEL && !free_ch; ch++) {
		obs_source_t *s = obs_get_output_source(ch);
		if (!s)
			free_ch = ch;
		obs_source_release(s);
	}
	if (!free_ch) {
		t->full = true;
		return;
	}
	// A Direct Mic already in a scene is reused: two sources on one feed would play the voice twice.
	obs_source_t *src = nullptr;
	obs_enum_sources(
		[](void *out, obs_source_t *s) {
			if (strcmp(obs_source_get_unversioned_id(s), ID) != 0)
				return true;
			*static_cast<obs_source_t **>(out) = obs_source_get_ref(s);
			return false;
		},
		&src);
	if (!src) {
		std::string name = "Direct Mic";
		for (int n = 2; obs_source_t *taken = obs_get_source_by_name(name.c_str()); n++) {
			obs_source_release(taken);
			name = "Direct Mic " + std::to_string(n);
		}
		src = obs_source_create(ID, name.c_str(), nullptr, nullptr);
	}
	if (!src)
		return;
	obs_set_output_source(free_ch, src);
	obs_source_release(src);
	t->channel = free_ch;
	blog(LOG_INFO, "[sintools] Direct Mic: added to the audio mixer (Mic/Aux %d)", free_ch - FIRST_AUX + 1);
}

} // namespace

std::string add_to_mixer()
{
	MixerTask t;
	obs_queue_task(OBS_TASK_UI, add_on_ui, &t, true);
	if (t.full)
		return "{\"error\":\"All four Mic/Aux slots in Settings → Audio are in use. Set one to Disabled, then try again.\"}";
	if (!t.channel)
		return "{\"error\":\"OBS couldn't make the source.\"}";
	return status_json();
}

std::string status_json()
{
	std::string mixer_name;
	int ch = find_channel(&mixer_name);
	Reader &r = R();
	std::lock_guard<std::mutex> lk(r.mx);
	char buf[320];
	double ppm = r.frames_in > 0 ? (double)r.frames_fixed / (double)r.frames_in * 1e6 : 0;
	snprintf(buf, sizeof buf,
		 "{\"sources\":%zu,\"mixer\":%d,\"connected\":%s,\"rate\":%u,\"cleanMs\":%.1f,\"lateMs\":%.1f,\"driftPpm\":%.0f,"
		 "\"blocks\":%llu,\"restarts\":%llu}",
		 r.sources.size(), ch, r.connected ? "true" : "false", r.st_rate, r.clean_ms, std::max(0.0, r.late_ms), ppm,
		 (unsigned long long)r.blocks, (unsigned long long)r.reanchors);
	std::string j = buf;
	j.insert(j.size() - 1, ",\"mixerName\":" + json_string(mixer_name));
	return j;
}

} // namespace dm
