#include "loopback.hpp"

#include <obs-module.h>
#include <plugin-support.h>
#include <util/base.h>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <map>

namespace si {

static std::string unescape(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == '+') {
			out += ' ';
		} else if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) &&
			   isxdigit((unsigned char)s[i + 2])) {
			out += (char)std::stoi(s.substr(i + 1, 2), nullptr, 16);
			i += 2;
		} else {
			out += s[i];
		}
	}
	return out;
}

static std::map<std::string, std::string> query(const std::string &q)
{
	std::map<std::string, std::string> out;
	size_t at = 0;
	while (at <= q.size()) {
		size_t amp = q.find('&', at);
		std::string kv = q.substr(at, amp == std::string::npos ? std::string::npos : amp - at);
		size_t eq = kv.find('=');
		if (eq != std::string::npos)
			out[unescape(kv.substr(0, eq))] = unescape(kv.substr(eq + 1));
		if (amp == std::string::npos)
			break;
		at = amp + 1;
	}
	return out;
}

bool Loopback::start(Back back)
{
	stop();
	WSADATA wd;
	if (WSAStartup(MAKEWORD(2, 2), &wd) != 0)
		return false;
	wsa_ = true;
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET) {
		stop();
		return false;
	}
	BOOL excl = TRUE; // (no other program can take the same port)
	setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof(excl));
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	a.sin_port = 0;
	int len = sizeof(a);
	if (bind(s, (sockaddr *)&a, sizeof(a)) != 0 || listen(s, 4) != 0 || getsockname(s, (sockaddr *)&a, &len) != 0) {
		closesocket(s);
		stop();
		return false;
	}
	sock_ = (uintptr_t)s;
	port_ = ntohs(a.sin_port);
	back_ = std::move(back);
	stop_ = false;
	thread_ = std::thread([this] { run(); });
	return true;
}

void Loopback::stop()
{
	stop_ = true;
	if (thread_.joinable())
		thread_.join();
	if (sock_ != ~(uintptr_t)0) {
		closesocket((SOCKET)sock_);
		sock_ = ~(uintptr_t)0;
	}
	if (wsa_) {
		WSACleanup();
		wsa_ = false;
	}
	port_ = 0;
}

void Loopback::run()
{
	SOCKET s = (SOCKET)sock_;
	while (!stop_) {
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		timeval tv{0, 200 * 1000}; // (checks stop_ five times a second)
		int n = select(0, &rd, nullptr, nullptr, &tv);
		if (n < 0)
			return;
		if (n == 0)
			continue;
		SOCKET c = accept(s, nullptr, nullptr);
		if (c == INVALID_SOCKET)
			continue;
		serve((uintptr_t)c);
		closesocket(c);
	}
}

static void send_all(SOCKET c, const std::string &d)
{
	size_t at = 0;
	while (at < d.size()) {
		int n = send(c, d.data() + at, (int)(d.size() - at), 0);
		if (n <= 0)
			return;
		at += (size_t)n;
	}
}

static void reply(SOCKET c, int status, const std::string &location, const std::string &html)
{
	std::string h = "HTTP/1.1 " + std::to_string(status) +
			(status == 302 ? " Found" : status == 404 ? " Not Found" : " Bad Request") +
			"\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n";
	if (!location.empty())
		h += "Location: " + location + "\r\n";
	h += "Content-Type: text/html; charset=utf-8\r\nContent-Length: " + std::to_string(html.size()) + "\r\n\r\n";
	send_all(c, h + html);
}

void Loopback::serve(uintptr_t cu)
{
	SOCKET c = (SOCKET)cu;
	DWORD ms = 3000; // (a client that connects and says nothing doesn't hold the server)
	setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
	std::string req;
	char buf[2048];
	while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
		int n = recv(c, buf, sizeof(buf), 0);
		if (n <= 0)
			return;
		req.append(buf, (size_t)n);
	}
	size_t eol = req.find("\r\n");
	std::string line = req.substr(0, eol);
	size_t sp1 = line.find(' '), sp2 = line.rfind(' ');
	if (sp1 == std::string::npos || sp2 <= sp1)
		return reply(c, 400, "", "");
	std::string method = line.substr(0, sp1), target = line.substr(sp1 + 1, sp2 - sp1 - 1);

	// Only a browser that came here by this address: not a page on another site that points its own
	// name at 127.0.0.1 (DNS rebinding).
	std::string host;
	for (size_t at = eol + 2; at < req.size();) {
		size_t e = req.find("\r\n", at);
		if (e == std::string::npos || e == at)
			break;
		std::string h = req.substr(at, e - at);
		size_t colon = h.find(':');
		if (colon != std::string::npos) {
			std::string k = h.substr(0, colon);
			std::transform(k.begin(), k.end(), k.begin(), [](unsigned char ch) { return (char)tolower(ch); });
			if (k == "host") {
				host = h.substr(colon + 1);
				host.erase(0, host.find_first_not_of(" \t"));
				host.erase(host.find_last_not_of(" \t") + 1);
			}
		}
		at = e + 2;
	}
	std::string p = ":" + std::to_string(port_);
	if (host != "127.0.0.1" + p && host != "localhost" + p)
		return reply(c, 400, "", "");

	size_t qm = target.find('?');
	std::string path = target.substr(0, qm);
	if (method != "GET" || path != "/streamtools/signed-in")
		return reply(c, 404, "", "");
	auto q = query(qm == std::string::npos ? "" : target.substr(qm + 1));
	std::string code = q["code"], n = q["n"];
	bool n_ok = !n.empty() && n.size() <= 128 &&
		    std::all_of(n.begin(), n.end(), [](char ch) { return isalnum((unsigned char)ch) || ch == '-' || ch == '_'; });
	std::string to = n_ok && back_ ? back_(code, n) : "";
	if (to.empty()) {
		obs_log(LOG_INFO, "the browser came back from a sign-in this OBS didn't start; ignored");
		return reply(c, 400, "",
			     "<!doctype html><meta charset=utf-8><title>Sintools</title>"
			     "<body style=\"font:16px system-ui;background:#0b0b0b;color:#ddd;padding:40px\">"
			     "<h1>This OBS didn't start that sign-in</h1>"
			     "<p>Nothing was signed in. If you didn't click <b>Sign in</b> in OBS yourself, someone may have "
			     "sent you their sign-in link: you can close this page.</p>");
	}
	reply(c, 302, to, "");
}

} // namespace si
