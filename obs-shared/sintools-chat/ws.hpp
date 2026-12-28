// A WebSocket client (wss:// only) on Windows' own WinHTTP: OBS ships no Qt WebSockets and no TLS
// for Qt's network module. Each socket reads on its own thread and sends on another; what arrives
// comes back on OBS's UI thread (async.hpp's post_ui).
//
//   auto ws = WebSocket::open(url, {on_open, on_text, on_close});
//   ws->send("...");   // any thread; queued until it's open
//   ws->close();       // any thread: a close frame, then the handles; on_close still comes (unless
//                      // Chat+ is closing)
// on_close comes once, after the socket opened or failed to. No reconnecting here: the callers
// decide (each platform has its own backoff).
#pragma once

#include <functional>
#include <memory>
#include <string>

namespace cp {

class WebSocket {
public:
	struct Handlers {
		std::function<void()> on_open;
		std::function<void(const std::string &)> on_text; // one whole message (fragments joined)
		std::function<void()> on_close;
	};
	static std::shared_ptr<WebSocket> open(const std::string &url, Handlers h,
						const std::string &header = ""); // header: one more for the request ("Name: value")

	void send(const std::string &text);
	void close();
	bool is_open() const;

	struct Impl;
	~WebSocket();

private:
	std::shared_ptr<Impl> d;
};

void ws_close_all(); // OBS is closing: closes every socket (their threads end; async_join waits)

} // namespace cp
