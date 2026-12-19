// Share window: what Sintools (share.cpp, in OBS) and its helper (helper/main.cpp,
// sintools-share.exe) share. One block of shared memory, made by Sintools, named on the helper's
// command line, plus an event ("<name>-f") Sintools sets when a frame is ready.
//
// Why a second process: when Discord (or Zoom, Teams, ...) shares one window, it takes the sound
// of the app that owns that window (Windows' process loopback). OBS's own process plays your
// monitoring, Ears and chat sounds; the helper plays only the share's mix. And a process's loopback
// takes its sound whatever device it plays on, so the helper plays to one you don't listen to.
//
//  - Picture: a D3D11 texture shared with a keyed mutex (GS_SHARED_KM_TEX). Sintools draws a frame
//    at the window's own size, copies it in and releases key 1; the helper takes key 1, copies it
//    to its swap chain and releases key 0. Whoever can't take the key at once skips that frame.
//  - Sound: a ring of interleaved float stereo at OBS's sample rate. Sintools writes and moves
//    audio_write on; the helper reads behind it.
//  - Settings: a seqlock (cfg_seq odd while Sintools writes).
//
// Change both sides together, and bump VERSION.
#pragma once

#include <atomic>
#include <cstdint>

namespace share {

constexpr uint32_t MAGIC = 0x31524853; // "SHR1"
constexpr uint32_t VERSION = 1;
constexpr uint32_t RING_FRAMES = 1u << 16; // ~1.4 s at 48 kHz
constexpr uint32_t CHANNELS = 2;
constexpr uint32_t MAX_SIDE = 4096; // the most either side of the picture is (px)

static_assert(std::atomic<uint64_t>::is_always_lock_free, "shared atomics must be lock-free");

// helper's state
enum : uint32_t { HS_STARTING = 0, HS_UP = 1, HS_CLOSED = 2, HS_FAILED = 3 };
// its sound
enum : int32_t { AS_OFF = 0, AS_PLAYING = 1, AS_NO_DEVICE = 2, AS_FAILED = 3 };
// size presets the helper's menu asks for
enum : int32_t { SZ_NONE = 0, SZ_CANVAS = 1, SZ_1080 = 2, SZ_720 = 3 };

struct Config {
	char title[256];   // the window's title (UTF-8)
	char device[256];  // the sound's endpoint id (UTF-8); "" plays nothing
	int32_t audio;     // play sound at all
	int32_t volume;    // % (0..200)
	int32_t topmost;   // always on top
	int32_t borderless; // no title bar or frame
	int32_t hide_cursor; // no mouse pointer over it
	int32_t aspect_w, aspect_h; // keep the window this shape while resizing (0: any)
	int32_t size_w, size_h;     // set the picture area to this (physical px) when size_seq moves
	uint32_t size_seq;
	uint32_t raise_seq; // bring it to the front when this moves
	int32_t x, y, w, h; // where it opens: its picture area on screen (physical px); w 0: centred
};

struct Shared {
	uint32_t magic, version;

	// Sintools → helper
	std::atomic<uint32_t> cfg_seq;
	Config cfg;
	std::atomic<uint64_t> luid; // the GPU OBS draws on (LUID)
	std::atomic<uint32_t> tex_seq; // moves when there's a new texture (handle, size)
	std::atomic<uint32_t> tex_handle, tex_w, tex_h;
	std::atomic<uint32_t> rate;        // the sound's sample rate
	std::atomic<uint64_t> audio_write; // frames written into ring (ever)
	std::atomic<uint32_t> quit;

	// helper → Sintools
	std::atomic<uint32_t> state;
	std::atomic<uint32_t> helper_pid;
	std::atomic<uint32_t> client_w, client_h; // the picture area (physical px)
	std::atomic<int32_t> win_x, win_y, win_w, win_h; // its place, as Config's x, y, w, h
	std::atomic<int32_t> audio_state;
	std::atomic<uint32_t> audio_latency_ms; // its sound's delay: the ring behind audio_write + the device
	std::atomic<uint64_t> frames_shown;
	std::atomic<uint32_t> error; // HRESULT of what failed (state HS_FAILED, audio AS_FAILED)
	// the window's own menu: what was picked there, for Sintools to keep (menu_seq moves)
	std::atomic<uint32_t> menu_seq;
	std::atomic<int32_t> menu_topmost, menu_borderless, menu_hide_cursor, menu_size;

	float ring[RING_FRAMES * CHANNELS];
};

} // namespace share
