// WebSockets over WinHTTP (see ws.hpp). Blocking calls on the socket's own threads; closing the
// handles from any thread ends a receive or send that's waiting.
//
// close() says goodbye first: the sender sends a close frame and the reader waits for the server's
// (at most 2 s), so the server knows the socket is gone. Without it Twitch went on counting a closed
// EventSub socket for minutes, and refused new ones (it allows 3 per sign-in).
#include "ws.hpp"
#include "async.hpp"
#include "util.hpp"

#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>

namespace cp {

struct WebSocket::Impl : std::enable_shared_from_this<WebSocket::Impl> {
	std::string url, header;
	Handlers h;

	std::mutex m; // the handles, the send queue
	HINTERNET session = nullptr, connect = nullptr, request = nullptr, ws = nullptr;
	std::deque<std::string> outbox;
	std::condition_variable out_cv;
	std::atomic<bool> closed{false}, opened{false};
	std::atomic<bool> bye{false}; // closed by close(): the sender sends a close frame
	bool gone = false;            // the handles are closed (under m)
	std::condition_variable gone_cv;

	void close_handles() // (under m)
	{
		// the socket first: a receive waiting on it ends
		for (HINTERNET *p : {&ws, &request, &connect, &session}) {
			if (*p) {
				WinHttpCloseHandle(*p);
				*p = nullptr;
			}
		}
	}
	void shut()
	{
		closed = true;
		std::lock_guard<std::mutex> g(m);
		close_handles();
		gone = true;
		out_cv.notify_all();
		gone_cv.notify_all();
	}
	// Closed from here: a close frame, then the handles once the server answers (or after 2 s).
	// Not while Chat+ is stopping: its threads are being waited for.
	void leave()
	{
		if (closed)
			return;
		bye = true; // (before closed: a sender that wakes up sees both)
		if (closed.exchange(true))
			return;
		if (!opened || stopping()) {
			shut();
			return;
		}
		{
			std::lock_guard<std::mutex> g(m);
			out_cv.notify_all();
		}
		auto self = shared_from_this();
		track_thread([self] {
			std::unique_lock<std::mutex> g(self->m);
			self->gone_cv.wait_for(g, std::chrono::seconds(2), [&] { return self->gone; });
			g.unlock();
			self->shut();
		});
	}

	void run();
	void sender();
};

namespace {
std::mutex all_mu;
std::list<std::weak_ptr<WebSocket::Impl>> all;
const DWORD WAIT_LONG_MS = 15 * 60 * 1000; // a receive may wait this long (callers keep their own watch)
} // namespace

void WebSocket::Impl::run()
{
	auto self = shared_from_this();
	auto fail = [&](const char *what) {
		if (!closed)
			st::info("Chat+: socket to %s: %s failed (%lu)", url.substr(0, url.find('?')).c_str(), what,
				 GetLastError());
	};
	URL_COMPONENTS uc{};
	uc.dwStructSize = sizeof(uc);
	wchar_t host[256] = {}, path[2048] = {};
	uc.lpszHostName = host;
	uc.dwHostNameLength = 255;
	uc.lpszUrlPath = path;
	uc.dwUrlPathLength = 2047;
	wchar_t extra[2048] = {};
	uc.lpszExtraInfo = extra;
	uc.dwExtraInfoLength = 2047;
	std::wstring wurl = st::widen(url);
	if (wurl.rfind(L"wss://", 0) == 0)
		wurl.replace(0, 3, L"https");
	else if (wurl.rfind(L"ws://", 0) == 0) // (plain: a local test server, SINTOOLS_CHAT_IRC)
		wurl.replace(0, 2, L"http");
	bool ok = WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc);
	if (ok) {
		std::lock_guard<std::mutex> g(m);
		if (!closed) {
			session = WinHttpOpen(st::widen(std::string(PLUGIN_NAME) + "/" + PLUGIN_VERSION).c_str(),
					      WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
					      WINHTTP_NO_PROXY_BYPASS, 0);
			if (session) {
				WinHttpSetTimeouts(session, 10000, 10000, 10000, WAIT_LONG_MS);
				connect = WinHttpConnect(session, host, uc.nPort, 0);
			}
			if (connect) {
				std::wstring p = std::wstring(path) + extra;
				request = WinHttpOpenRequest(connect, L"GET", p.c_str(), nullptr, WINHTTP_NO_REFERER,
							     WINHTTP_DEFAULT_ACCEPT_TYPES,
							     uc.nScheme == INTERNET_SCHEME_HTTP ? 0 : WINHTTP_FLAG_SECURE);
			}
			if (request)
				ok = WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
			else
				ok = false;
		} else {
			ok = false;
		}
	}
	HINTERNET req = nullptr;
	{
		std::lock_guard<std::mutex> g(m);
		req = request;
	}
	// (the handle stays valid until closed under m; a close from elsewhere makes these calls fail)
	const std::wstring more = st::widen(header);
	if (ok && !closed &&
	    !WinHttpSendRequest(req, more.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : more.c_str(), (DWORD)more.size(), nullptr, 0, 0, 0)) {
		fail("connecting");
		ok = false;
	}
	if (ok && !closed && !WinHttpReceiveResponse(req, nullptr)) {
		fail("the answer");
		ok = false;
	}
	if (ok && !closed) {
		DWORD status = 0, len = sizeof(status);
		WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &len,
				    nullptr);
		if (status != 101) {
			st::info("Chat+: socket to %s: HTTP %lu instead of a socket", url.substr(0, url.find('?')).c_str(),
				 status);
			ok = false;
		}
	}
	HINTERNET sock = nullptr;
	if (ok && !closed) {
		std::lock_guard<std::mutex> g(m);
		if (!closed && request) {
			ws = WinHttpWebSocketCompleteUpgrade(request, 0);
			if (ws) {
				WinHttpCloseHandle(request);
				request = nullptr;
				DWORD t = WAIT_LONG_MS;
				WinHttpSetOption(ws, WINHTTP_OPTION_RECEIVE_TIMEOUT, &t, sizeof(t));
			}
		}
		sock = ws;
		ok = sock != nullptr;
		if (!ok && !closed)
			fail("the upgrade");
	}
	if (ok && !closed) {
		opened = true;
		track_thread([self] { self->sender(); });
		post_ui([self] {
			if (!self->closed && self->h.on_open)
				self->h.on_open();
		});
		std::string msg;
		std::vector<char> buf(16384);
		for (;;) {
			DWORD got = 0;
			WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
			DWORD rc = WinHttpWebSocketReceive(sock, buf.data(), (DWORD)buf.size(), &got, &type);
			if (rc != NO_ERROR || closed) {
				if (!closed && rc != ERROR_WINHTTP_OPERATION_CANCELLED)
					st::info("Chat+: socket to %s ended (%lu)", url.substr(0, url.find('?')).c_str(), rc);
				break;
			}
			if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE)
				break;
			if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE ||
			    type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE) {
				msg.append(buf.data(), got);
				if (msg.size() > (8u << 20)) // no chat message is near this
					break;
				if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
					post_ui([self, text = std::move(msg)] {
						if (!self->closed && self->h.on_text)
							self->h.on_text(text);
					});
					msg.clear();
				}
			}
			// (binary messages: none of the chats sends any)
		}
	}
	bool by_us = closed;
	shut();
	if (!by_us || !stopping())
		post_ui([self] {
			if (self->h.on_close) {
				auto f = std::move(self->h.on_close);
				self->h = {};
				f();
			}
		});
}

void WebSocket::Impl::sender()
{
	auto self = shared_from_this();
	std::unique_lock<std::mutex> g(m);
	for (;;) {
		out_cv.wait(g, [this] { return closed || !outbox.empty(); });
		if (closed) {
			HINTERNET sock = ws;
			if (bye && sock) {
				g.unlock(); // (the reader gets the server's close frame, and ends)
				WinHttpWebSocketShutdown(sock, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
			}
			return;
		}
		std::string text = std::move(outbox.front());
		outbox.pop_front();
		HINTERNET sock = ws;
		if (!sock)
			return;
		g.unlock();
		DWORD rc = WinHttpWebSocketSend(sock, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, text.data(),
						(DWORD)text.size());
		g.lock();
		if (rc != NO_ERROR) {
			g.unlock();
			shut(); // the reader ends too, and on_close comes
			return;
		}
	}
}

std::shared_ptr<WebSocket> WebSocket::open(const std::string &url, Handlers h, const std::string &header)
{
	auto w = std::shared_ptr<WebSocket>(new WebSocket());
	w->d = std::make_shared<Impl>();
	w->d->url = url;
	w->d->header = header;
	w->d->h = std::move(h);
	if (stopping())
		return w;
	{
		std::lock_guard<std::mutex> g(all_mu);
		for (auto it = all.begin(); it != all.end();)
			it = it->expired() ? all.erase(it) : std::next(it);
		all.push_back(w->d);
	}
	auto d = w->d;
	track_thread([d] { d->run(); });
	return w;
}

void WebSocket::send(const std::string &text)
{
	std::lock_guard<std::mutex> g(d->m);
	if (d->closed)
		return;
	d->outbox.push_back(text);
	d->out_cv.notify_one();
}

void WebSocket::close()
{
	d->leave();
}

bool WebSocket::is_open() const
{
	return d->opened && !d->closed;
}

WebSocket::~WebSocket()
{
	// the owner let go: the socket goes too (its threads end on their own)
	if (d)
		d->leave();
}

void ws_close_all()
{
	std::lock_guard<std::mutex> g(all_mu);
	for (auto &w : all)
		if (auto d = w.lock())
			d->leave(); // (async_join waits for their goodbyes, at most 2 s)
	all.clear();
}

} // namespace cp
