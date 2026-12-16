// HTTP over libcurl. Everything here blocks: call it from a worker thread, never from OBS's
// graphics or UI thread.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace st {

struct HttpResult {
	long status = 0; // 0 = no answer (offline, timeout)
	std::string body, error;
	bool ok() const { return status >= 200 && status < 300; }
};

// `cancel`: set it (from any thread) to end the request early.
HttpResult http(const std::string &method, const std::string &url, const std::vector<std::string> &headers = {},
		const std::string &body = "", long timeout_s = 15, const std::atomic<bool> *cancel = nullptr);

// GETs `url` into the file `path` (UTF-8), reporting progress (bytes so far, total or 0 if unknown).
// `progress` returning false cancels. A failed or refused download leaves no file behind; the
// result's body holds the server's answer only when it wasn't a success.
HttpResult http_download(const std::string &url, const std::vector<std::string> &headers, const std::string &path,
			 const std::function<bool(int64_t, int64_t)> &progress, long timeout_s = 600);

// A GET whose answer keeps coming (a server-streaming API, like YouTube's live chat): each piece of a
// 2xx answer goes to `chunk` as it arrives (any other answer is kept in the result's body instead).
// It ends when the server ends it, when `chunk` returns false, when `keep_going` returns false
// (asked a few times a second), or after `idle_s` with nothing coming in. The result's error is
// "stopped" when the caller ended it.
HttpResult http_stream(const std::string &url, const std::vector<std::string> &headers,
		       const std::function<bool(const char *, size_t)> &chunk, const std::function<bool()> &keep_going,
		       long idle_s);

void net_init();
void net_abort(); // ends every request in flight, and fails new ones (OBS is closing)
void net_shutdown();

} // namespace st
