// Enhanced Broadcasting (multitrack video) for a destination, the way OBS does it for its own stream
// (frontend/utility/MultitrackVideoOutput.cpp in OBS 31): OBS asks the platform which qualities to
// encode (GetClientConfiguration, with the stream key and this PC's GPU, CPU and canvas), encodes
// every one on this PC, and sends them all in one enhanced-RTMP connection. The platform then serves
// them to viewers as they are, with no transcode of its own.
#pragma once

#include <obs.h>

#include <cstdint>
#include <string>
#include <vector>

namespace ms::mt {

// Where to ask for the tracks, for a destination's server; null when the platform doesn't do
// Enhanced Broadcasting (only Twitch, for now).
const char *config_url(const std::string &server);

struct Video {
	std::string type; // encoder id, e.g. "obs_nvenc_h264_tex"
	uint32_t width = 0, height = 0;
	uint32_t fps_num = 0, fps_den = 0; // 0: the canvas's
	obs_scale_type scale = OBS_SCALE_BICUBIC;
	video_format format = VIDEO_FORMAT_NV12;
	video_colorspace colorspace = VIDEO_CS_709;
	video_range_type range = VIDEO_RANGE_PARTIAL;
	std::string settings; // the encoder's settings, JSON
};

struct Audio {
	uint32_t channels = 2;
	std::string settings; // JSON
};

struct Config {
	std::string config_id;
	std::string server, key; // where to send it: the ingest the platform picked, and the key with its query
	std::vector<Video> video;
	std::vector<Audio> audio;
	std::string warning; // the platform's own warning, when it still gave tracks
};

// The request body. On OBS's UI thread (it reads OBS's video, audio and encoder lists).
std::string request_body(const std::string &key, int max_tracks, int max_kbps);

// Asks the platform. Blocks (HTTP): call it on a worker thread. False with a short reason the dock
// can show; the stream key never appears in the log or in `err`.
bool fetch(const std::string &url, const std::string &body, const std::string &key, const std::string &user_server,
	   Config &out, std::string &err);

// "1080p60 · 720p60 · 480p30, 9.5 Mb/s in all"
std::string describe(const Config &c);

} // namespace ms::mt
