// The Chat+ dock (see chat.hpp): native Qt (panel.cpp), no browser. The page's API below stays for
// the browser version of the page (data/chat/), which the dock no longer shows.
#include "chat.hpp"
#include "async.hpp"
#include "panel.hpp"
#include "server.hpp"
#include "settings.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"
#include "ws.hpp"

#include <sintools-docks.hpp>

#include <obs-frontend-api.h>

#include <QDockWidget>
#include <QJsonDocument>
#include <QPointer>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace st {

namespace {

QPointer<cp::Panel> panel;
std::atomic<bool> visible{false}, closing{false}, started{false};
std::mutex acct_mu;
std::string shown_accounts; // who was signed in when Chat+ last started

// Runs fn on OBS's UI thread (soon, not waiting for it).
void on_ui(std::function<void()> fn)
{
	auto *heap = new std::function<void()>(std::move(fn));
	obs_queue_task(
		OBS_TASK_UI,
		[](void *p) {
			std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()> *>(p));
			if (!closing)
				(*f)();
		},
		heap, false);
}

QDockWidget *dock_of(QWidget *w)
{
	for (; w; w = w->parentWidget())
		if (auto *d = qobject_cast<QDockWidget *>(w))
			return d;
	return nullptr;
}

// who is signed in: {"twitch":{"login":".."}|null,"kick":...}
std::string accounts_now()
{
	si::Service &s = si::Service::get();
	std::string out = "{";
	for (int pf = 0; pf < si::PF_COUNT; pf++) {
		out += std::string(pf ? "," : "") + jstr(si::pf_id(pf)) + ":";
		out += s.signed_in(pf) ? "{\"login\":" + jstr(s.login(pf).toStdString()) + "}" : "null";
	}
	return out + "}";
}

} // namespace

void chat_dock_create()
{
	auto *w = new cp::Panel();
	w->setObjectName("sintoolsChatPlus");
	if (!sintools::add_dock("chatplus", "Chat+", w)) {
		delete w;
		warn("couldn't add the Chat+ dock");
		return;
	}
	panel = w;
	if (QDockWidget *d = dock_of(w)) {
		visible = d->isVisible();
		QObject::connect(d, &QDockWidget::visibilityChanged, w, [](bool v) { visible = v; });
	}
}

void chat_loaded()
{
	if (!panel || closing)
		return;
	if (auto *d = dock_of(panel))
		visible = d->isVisible();
	cp::async_start();
	{
		std::lock_guard<std::mutex> g(acct_mu);
		shown_accounts = accounts_now();
	}
	started = true;
	panel->start();
	if (qEnvironmentVariable("SINTOOLS_CHAT_TEST") == "1")
		chat_dock_show(); // (trying it out: show the made-up chat)
}

void chat_exit()
{
	if (closing.exchange(true))
		return;
	// Everything stops now; the threads are waited for in chat_unload, once the sign-in's worker
	// (which a token wait may be on) has stopped too.
	if (panel)
		panel->shutdown();
	cp::ws_close_all();
	cp::async_stop();
}

void chat_unload()
{
	chat_exit();
	cp::async_join();
}

void chat_notify_settings()
{
	std::string js = chat_settings_json();
	on_ui([js] {
		if (panel && started)
			panel->settings_changed(QJsonDocument::fromJson(QByteArray::fromStdString(js)).object());
	});
}

void chat_account_changed()
{
	{
		std::lock_guard<std::mutex> g(acct_mu);
		std::string now = accounts_now();
		if (now == shown_accounts)
			return;
		shown_accounts = now;
	}
	on_ui([] {
		if (panel && started)
			panel->restart();
	});
}

bool chat_has_browser()
{
	return true; // (Chat+ needs no browser any more; the settings page asks)
}

bool chat_dock_visible()
{
	return visible;
}

void chat_dock_show()
{
	on_ui([] {
		if (QDockWidget *d = panel ? dock_of(panel) : nullptr) {
			d->setVisible(true);
			// A dock OBS has never placed floats at its minimum size: give it room for the chat.
			if (d->isFloating() && (d->width() < 300 || d->height() < 400))
				d->resize(std::max(d->width(), 380), std::max(d->height(), 640));
			d->raise();
		}
	});
}

// ------------------------------------------------------------------ the page

HttpResp chat_page(const std::string &html)
{
	std::string accounts;
	{
		std::lock_guard<std::mutex> g(acct_mu);
		accounts = shown_accounts = accounts_now();
	}
	std::string data = "{\"key\":" + jstr(server::key()) + ",\"version\":" + jstr(PLUGIN_VERSION) +
			   ",\"settings\":" + chat_settings_json() + ",\"accounts\":" + accounts + "}";
	// (inside <script>: no "</" may end it early)
	for (size_t at = 0; (at = data.find("</", at)) != std::string::npos; at += 3)
		data.replace(at, 2, "<\\/");
	HttpResp r;
	r.type = "text/html; charset=utf-8";
	r.body = html;
	const std::string MARK = "window.CHATPLUS = null;";
	size_t at = r.body.find(MARK);
	if (at != std::string::npos)
		r.body.replace(at, MARK.size(), "window.CHATPLUS = " + data + ";");
	return r;
}

namespace {

HttpResp json_resp(const std::string &body, int status = 200)
{
	HttpResp r;
	r.status = status;
	r.body = body;
	return r;
}

} // namespace

HttpResp chat_api(const HttpReq &r)
{
	const std::string &p = r.path;
	std::string pfs = r.q("pf");
	int pf = pfs == "kick" ? si::KICK : pfs == "twitch" ? si::TWITCH : -1;
	if (p == "/chat/api/token" && r.method == "GET") {
		if (pf < 0)
			return json_resp("{\"error\":\"platform\"}", 400);
		si::Service::Token t;
		auto res = si::Service::get().token(pf, r.q("stale"), t);
		if (res == si::Service::TokenResult::SignedOut)
			return json_resp("{\"error\":\"signed_out\"}", 401);
		if (res == si::Service::TokenResult::Later)
			return json_resp("{\"error\":\"later\"}", 503);
		return json_resp("{\"token\":" + jstr(t.access) + ",\"client_id\":" + jstr(t.client_id) +
				 ",\"login\":" + jstr(t.login) + ",\"user_id\":" + jstr(t.user_id) + "}");
	}
	if (r.method != "POST")
		return json_resp("{\"error\":\"method\"}", 405);
	if (p == "/chat/api/settings")
		return json_resp("{\"ok\":true,\"took\":" + chat_settings_patch(r.body) + "}");
	if (p == "/chat/api/chime") {
		bool ok = play_chime(r.q("file"), std::strtod(r.q("volume").c_str(), nullptr));
		return json_resp(ok ? "{\"ok\":true}" : "{\"error\":\"That sound is missing from the plugin.\"}", ok ? 200 : 404);
	}
	if (p == "/chat/api/open") {
		std::string what = r.q("what"), sec = r.q("s");
		bool sec_ok = sec.size() < 20 && sec.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos;
		if (what == "settings")
			on_ui([sec, sec_ok] { open_settings(sec_ok ? sec.c_str() : nullptr); });
		else if (what == "sign_in" && pf >= 0)
			si::Service::get().sign_in(pf);
		else
			return json_resp("{\"error\":\"unknown\"}", 404);
		return json_resp("{\"ok\":true}");
	}
	return json_resp("{\"error\":\"unknown\"}", 404);
}

} // namespace st
