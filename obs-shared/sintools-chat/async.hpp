// Chat+'s threads: work off OBS's UI thread (HTTP, images, token waits) and results back on it.
//
// Everything that runs elsewhere comes back through post_ui(), which queues onto one bridge
// object; async_stop() deletes the bridge, so nothing queued runs after OBS starts closing. Then
// async_join() waits for the workers (and the sockets' threads, ws.hpp), so none is left
// running in this DLL when OBS unloads it.
#pragma once

#include "net.hpp" // (core/)

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace cp {

void async_start(); // UI thread, before anything else here
void async_stop();  // UI thread (OBS is closing): drops queued results, cancels requests. No waiting.
void async_join();  // UI thread, after async_stop: waits for every thread (at most a few seconds)
bool stopping();

// Runs fn on OBS's UI thread soon (any thread). Dropped once stopping.
void post_ui(std::function<void()> fn);

// The worker pools: API calls (and the sign-in's token waits), and images (their own, so a page of
// emotes never holds up a ban).
enum class Pool { Api, Images };
void run_bg(Pool pool, std::function<void()> work);

// Set while stopping: pass it to st::http so a request in flight ends at once.
const std::atomic<bool> *cancel_flag();

using st::HttpResult;
// HTTP on the API pool; done runs on the UI thread.
void fetch(const std::string &method, const std::string &url, std::vector<std::string> headers, std::string body,
	   std::function<void(HttpResult)> done, long timeout_s = 15);
inline void get(const std::string &url, std::function<void(HttpResult)> done, long timeout_s = 15)
{
	fetch("GET", url, {}, "", std::move(done), timeout_s);
}

// Threads started elsewhere in Chat+ (the sockets' own), joined by async_join.
void track_thread(std::function<void()> body);

} // namespace cp
