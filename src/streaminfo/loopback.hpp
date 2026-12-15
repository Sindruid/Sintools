#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

namespace si {

// The browser's way back from a sign-in: a tiny HTTP server on 127.0.0.1, on a port Windows picks,
// that runs only while a sign-in waits. It answers one path, GET /streamtools/signed-in?code=&n=,
// where sindruid.com sends the browser after Twitch or Kick. `back(code, n)` says where to send it
// on (sindruid.com's /link/finish with this OBS's secret), or "" when this OBS didn't start that
// sign-in. Because the browser comes back through this OBS, the site skips the page with the code
// to compare (streamtools/backend/src/index.js, stash()).
class Loopback {
public:
	using Back = std::function<std::string(const std::string &code, const std::string &n)>;

	~Loopback() { stop(); }
	bool start(Back back); // false: no server (the sign-in shows the code to compare instead)
	int port() const { return port_; }
	void stop(); // joins the thread

private:
	Back back_;
	std::thread thread_;
	std::atomic<bool> stop_{false};
	uintptr_t sock_ = ~(uintptr_t)0;
	int port_ = 0;
	bool wsa_ = false;

	void run();
	void serve(uintptr_t c);
};

} // namespace si
