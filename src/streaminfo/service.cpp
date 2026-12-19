#include "service.hpp"
#include "net.hpp"
#include "loopback.hpp"
#include "secret.hpp"
#include "account.hpp" // (obs-shared/sintools-chat/: one sign-in for both plugins)

#include <obs-module.h>
#include <plugin-support.h>
#include <util/base.h>

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <map>
#include <random>

namespace si {

using st::http;
using st::net_abort;

static const char *HELIX = "https://api.twitch.tv/helix";
static const char *KICK1 = "https://api.kick.com/public/v1";
static const char *KICK2 = "https://api.kick.com/public/v2";
static const char *PRODUCT = "sintools"; // streamtools/backend/src/products.js
static const size_t SEARCH_MAX = 12;

const char *pf_id(int pf)
{
	return pf == KICK ? "kick" : pf == YOUTUBE ? "youtube" : "twitch";
}

QString pf_name(int pf)
{
	return pf == KICK ? "Kick" : pf == YOUTUBE ? "YouTube" : "Twitch";
}

int pf_of(const QString &id)
{
	return id == "kick" ? KICK : id == "twitch" ? TWITCH : id == "youtube" ? YOUTUBE : -1;
}

int title_max(int pf)
{
	return pf == YOUTUBE ? 100 : 140; // (Kick takes about as many as Twitch)
}

const std::string &youtube_api()
{
	static const std::string api = [] {
		const char *e = getenv("SINTOOLS_YOUTUBE_API");
		std::string a = e && *e ? e : "https://www.googleapis.com/youtube/v3";
		while (!a.empty() && a.back() == '/')
			a.pop_back();
		return a;
	}();
	return api;
}

static std::string backend()
{
	const char *b = getenv("SINTOOLS_BACKEND"); // (a local wrangler dev, for tests)
	return b && *b ? b : "https://sindruid.com";
}

static double wall()
{
	using namespace std::chrono;
	return duration<double>(system_clock::now().time_since_epoch()).count();
}

static QJsonObject jobj(const std::string &s)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(s)).object();
}

static std::string dump(const QJsonObject &o)
{
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

// Twitch's ids are strings, Kick's are numbers: both as text.
static QString jstr(const QJsonValue &v)
{
	if (v.isString())
		return v.toString();
	if (v.isDouble())
		return QString::number((qint64)v.toDouble());
	return {};
}

static QStringList jlist(const QJsonValue &v)
{
	QStringList out;
	for (const auto &x : v.toArray())
		if (x.isString())
			out << x.toString();
	return out;
}

static std::string enc(const QString &s)
{
	return QUrl::toPercentEncoding(s).toStdString();
}

static std::string qs(const QString &s)
{
	return s.toStdString();
}

static QString config_file(const char *name)
{
	char *p = obs_module_config_path(name);
	QString s = QString::fromUtf8(p ? p : "");
	bfree(p);
	return s;
}

// A short reason a platform's answer wasn't a success, for the dock's status line.
static QString why(const HttpResult &r)
{
	if (!r.status)
		return r.error == "closing" ? QString("OBS is closing")
					    : QString("couldn't connect (%1)").arg(QString::fromStdString(r.error));
	QJsonObject o = jobj(r.body);
	QString m = o.value("message").toString();
	if (m.isEmpty())
		m = o.value("error").toString();
	// Google's: {"error": {"code", "message", "errors": [{"reason"}]}}
	QJsonObject ge = o.value("error").toObject();
	if (!ge.isEmpty()) {
		QString reason = ge.value("errors").toArray().at(0).toObject().value("reason").toString();
		if (reason == "quotaExceeded" || reason == "rateLimitExceeded")
			return "today's YouTube allowance is used up. It comes back at midnight Pacific time";
		if (reason == "liveStreamingNotEnabled")
			return "live streaming isn't turned on for this channel in YouTube Studio";
		m = ge.value("message").toString();
	}
	m = m.simplified();
	if (m.size() > 120)
		m = m.left(117) + "…";
	if (r.status == 401)
		return m.isEmpty() ? QString("not signed in") : m;
	if (r.status == 403)
		return QString("not allowed%1. Sign out and in again to grant it.")
			.arg(m.isEmpty() ? QString() : QString(" (%1)").arg(m));
	if (r.status == 429)
		return "too many requests, try again in a minute";
	return m.isEmpty() ? QString("HTTP %1").arg(r.status) : m;
}

Service &Service::get()
{
	static Service s;
	return s;
}

// ---------------------------------------------------------------------------------------------
// Threads

void Service::load()
{
	bridge_ = new QObject();

	// account.json is {"protected": "<base64>"}: the sign-in's JSON, encrypted for this Windows user
	QFile f(config_file("account.json"));
	if (f.open(QIODevice::ReadOnly)) {
		std::string sealed = qs(QJsonDocument::fromJson(f.readAll()).object().value("protected").toString());
		std::string json = unprotect(sealed);
		if (!sealed.empty() && json.empty())
			obs_log(LOG_WARNING, "the saved sign-in is from another Windows user or PC, so it can't be read");
		QJsonObject o = jobj(json);
		std::lock_guard<std::mutex> g(m_);
		api_token_ = qs(o.value("api_token").toString());
		for (int pf = 0; pf < PF_COUNT; pf++) {
			QJsonObject p = o.value(pf_id(pf)).toObject();
			Plat &P = plat_[pf];
			P.access = qs(p.value("access_token").toString());
			P.refresh = qs(p.value("refresh_token").toString());
			P.user_id = qs(p.value("user_id").toString());
			P.login = qs(p.value("login").toString());
			P.client_id = qs(p.value("client_id").toString());
			P.expires_at = p.value("expires_at").toDouble();
			P.products = qs(p.value("products").toString());
		}
	}

	worker_ = std::thread([this] {
		for (;;) {
			std::function<void()> task;
			{
				std::unique_lock<std::mutex> l(qm_);
				qcv_.wait(l, [this] { return stop_ || !queue_.empty(); });
				if (stop_)
					return;
				task = std::move(queue_.front());
				queue_.pop_front();
			}
			task();
		}
	});

	// The sign-in thread sleeps until a sign-in is asked for (signin_gen_ moves past `done`).
	signin_thread_ = std::thread([this] {
		std::unique_lock<std::mutex> l(m_);
		uint64_t done = signin_gen_;
		for (;;) {
			signin_cv_.wait(l, [&] { return down_ || signin_gen_ != done; });
			if (down_)
				return;
			uint64_t gen = done = signin_gen_;
			int pf = signin_pf_;
			if (pf < 0)
				continue; // (cancelled)
			l.unlock();
			signin_run(pf, gen);
			l.lock();
		}
	});
}

void Service::shutdown()
{
	if (down_.exchange(true))
		return;
	net_abort();
	{
		std::lock_guard<std::mutex> g(qm_);
		stop_ = true;
		queue_.clear();
	}
	qcv_.notify_all();
	{
		std::lock_guard<std::mutex> g(m_); // (so the sign-in thread can't miss the wake-up)
	}
	signin_cv_.notify_all();
	if (worker_.joinable())
		worker_.join();
	if (signin_thread_.joinable())
		signin_thread_.join();
	delete bridge_; // (drops results still queued for the UI)
	bridge_ = nullptr;
}

void Service::post(std::function<void()> task)
{
	{
		std::lock_guard<std::mutex> g(qm_);
		if (stop_)
			return;
		queue_.push_back(std::move(task));
	}
	qcv_.notify_one();
}

void Service::to_ui(std::function<void()> fn)
{
	if (down_ || !bridge_)
		return;
	QMetaObject::invokeMethod(
		bridge_,
		[fn = std::move(fn)] {
			if (!Service::get().down_)
				fn();
		},
		Qt::QueuedConnection);
}

void Service::changed(const QString &msg, bool error, int fresh)
{
	to_ui([this, msg, error, fresh] {
		if (on_change)
			on_change(msg, error, fresh);
	});
}

// ---------------------------------------------------------------------------------------------
// The account

bool Service::signed_in(int pf)
{
	std::lock_guard<std::mutex> g(m_);
	return plat_[pf].on();
}

bool Service::borrowed(int pf)
{
	std::lock_guard<std::mutex> g(m_);
	return plat_[pf].on() && plat_[pf].borrowed;
}

bool Service::any_signed_in()
{
	std::lock_guard<std::mutex> g(m_);
	for (const Plat &P : plat_)
		if (P.on())
			return true;
	return false;
}

QString Service::login(int pf)
{
	std::lock_guard<std::mutex> g(m_);
	return QString::fromStdString(plat_[pf].login);
}

QString Service::user_id(int pf)
{
	std::lock_guard<std::mutex> g(m_);
	return QString::fromStdString(plat_[pf].user_id);
}

bool Service::signing_in(int *pf, QString *code)
{
	std::lock_guard<std::mutex> g(m_);
	if (pf)
		*pf = signin_pf_;
	if (code)
		*code = signin_direct_ ? QString() : signin_code_;
	return signin_pf_ >= 0;
}

// The sign-in sits in OBS's per-user plugin config, encrypted for this Windows user (DPAPI).
void Service::save()
{
	std::lock_guard<std::mutex> one(save_m_);
	QJsonObject o;
	bool any;
	{
		std::lock_guard<std::mutex> g(m_);
		any = !api_token_.empty();
		o["api_token"] = QString::fromStdString(api_token_);
		for (int pf = 0; pf < PF_COUNT; pf++) {
			const Plat &P = plat_[pf];
			if (!P.own()) // (a lent one comes from OBSPETS again next time)
				continue;
			any = true;
			o[pf_id(pf)] = QJsonObject{
				{"access_token", QString::fromStdString(P.access)},
				{"refresh_token", QString::fromStdString(P.refresh)},
				{"user_id", QString::fromStdString(P.user_id)},
				{"login", QString::fromStdString(P.login)},
				{"client_id", QString::fromStdString(P.client_id)},
				{"expires_at", P.expires_at},
				{"products", QString::fromStdString(P.products)},
			};
		}
	}
	QString path = config_file("account.json");
	if (!any) {
		QFile::remove(path);
		return;
	}
	std::string sealed = protect(dump(o));
	if (sealed.empty()) {
		obs_log(LOG_WARNING, "Windows couldn't encrypt the sign-in, so it isn't saved");
		return;
	}
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (f.open(QIODevice::WriteOnly)) {
		f.write(QJsonDocument(QJsonObject{{"protected", QString::fromStdString(sealed)}}).toJson());
		if (!f.commit())
			obs_log(LOG_WARNING, "couldn't save the sign-in");
	}
}

// One platform's sign-in is over: forget it, say why. The install's API token stays, so signing in
// with that platform again adds it back to the same install.
void Service::drop(int pf, const QString &why)
{
	bool own;
	{
		std::lock_guard<std::mutex> g(m_);
		own = plat_[pf].own();
		plat_[pf] = Plat();
	}
	obs_log(LOG_INFO, "%s: signed out (%s)", pf_id(pf), qs(why).c_str());
	save();
	changed(why, true);
	if (own) // (OBSPETS lets go of it too)
		ov::broadcast("signins_changed", "{\"from\":\"sintools\"}");
}

// The site no longer knows this OBS (signed out on the account page, or the account was deleted).
void Service::drop_all(const QString &why)
{
	{
		std::lock_guard<std::mutex> g(m_);
		api_token_.clear();
		for (auto &P : plat_)
			P = Plat();
	}
	obs_log(LOG_INFO, "signed out (%s)", qs(why).c_str());
	save();
	changed(why, true);
	ov::broadcast("signins_changed", "{\"from\":\"sintools\"}");
}

// Access tokens last a few hours. The backend holds the apps' secrets, so renewing goes through it.
// Only the worker thread renews, so two renewals never race. `stale` is the token that failed.
Service::Renew Service::renew(int pf, const std::string &stale)
{
	std::string tok, rt;
	bool lent;
	{
		std::lock_guard<std::mutex> g(m_);
		if (plat_[pf].access != stale)
			return plat_[pf].on() ? Renew::Ok : Renew::Gone;
		tok = api_token_;
		rt = plat_[pf].refresh;
		lent = plat_[pf].borrowed;
	}
	if (lent) { // OBSPETS' sign-in: it renews it
		ov::Lent l;
		ov::Borrow b = ov::borrow(pf_id(pf), stale, l);
		if (b == ov::Borrow::Later)
			return Renew::Later;
		std::lock_guard<std::mutex> g(m_);
		Plat &P = plat_[pf];
		if (!P.borrowed || P.access != stale)
			return P.on() ? Renew::Ok : Renew::Gone;
		if (b != ov::Borrow::Ok) {
			P = Plat();
			changed(QString("Signed out of %1 in OBSPETS.").arg(pf_name(pf)), false);
			return Renew::Gone;
		}
		P.access = l.access;
		P.client_id = l.client_id;
		P.expires_at = l.expires_at;
		return Renew::Ok;
	}
	if (tok.empty() || rt.empty()) {
		drop(pf, QString("%1's sign-in ran out. Sign in again.").arg(pf_name(pf)));
		return Renew::Gone;
	}
	HttpResult r = http("POST", backend() + "/streamtools/api/" + pf_id(pf) + "/refresh",
			    {"Content-Type: application/json", "Authorization: Bearer " + tok},
			    dump(QJsonObject{{"refresh_token", QString::fromStdString(rt)}}));
	QJsonObject o = jobj(r.body);
	std::string access = qs(o.value("access_token").toString());
	if (r.ok() && !access.empty()) {
		{
			std::lock_guard<std::mutex> g(m_);
			Plat &P = plat_[pf];
			if (P.access != stale)
				return P.on() ? Renew::Ok : Renew::Gone; // (signed out meanwhile)
			P.access = access;
			std::string nr = qs(o.value("refresh_token").toString());
			if (!nr.empty())
				P.refresh = nr; // (Kick hands out a new one each time)
			P.expires_at = wall() + o.value("expires_in").toDouble();
		}
		save();
		return Renew::Ok;
	}
	QString err = o.value("error").toString();
	if (r.status == 401 && err == "signed_out") {
		drop_all(o.value("account").toString() == "deleted"
				 ? "Your Stream Tools account was deleted, so this OBS is signed out."
				 : "This OBS was signed out on sindruid.com. Sign in again.");
		return Renew::Gone;
	}
	if (r.status == 401 || r.status == 403) {
		QString m = o.value("message").toString();
		drop(pf, m.isEmpty() ? QString("%1 ended this sign-in. Sign in again.").arg(pf_name(pf)) : m);
		return Renew::Gone;
	}
	obs_log(LOG_WARNING, "%s: couldn't renew the sign-in (%ld %s)", pf_id(pf), r.status, r.error.c_str());
	return Renew::Later; // (offline, or the platform is down for a moment: keep the sign-in)
}

// A call to Twitch's, Kick's or YouTube's API with the streamer's token. Renews the token first when it's about
// to run out, or once after a 401.
HttpResult Service::call(int pf, const std::string &method, const std::string &url, const std::string &body)
{
	HttpResult gone;
	gone.status = 401;
	gone.error = "signed out";
	bool renewed = false;
	for (;;) {
		std::string access, cid;
		double exp;
		{
			std::lock_guard<std::mutex> g(m_);
			if (!plat_[pf].on())
				return gone;
			access = plat_[pf].access;
			cid = plat_[pf].client_id;
			exp = plat_[pf].expires_at;
		}
		if (!renewed && exp > 0 && wall() > exp - 60) {
			renewed = true;
			Renew rr = renew(pf, access);
			if (rr == Renew::Gone)
				return gone;
			if (rr == Renew::Ok)
				continue;
		}
		std::vector<std::string> hs = {"Authorization: Bearer " + access, "Accept: application/json"};
		if (pf == TWITCH)
			hs.push_back("Client-Id: " + cid);
		if (!body.empty())
			hs.push_back("Content-Type: application/json");
		HttpResult r = http(method, url, hs, body);
		if (r.status == 401 && !renewed) {
			renewed = true;
			Renew rr = renew(pf, access);
			if (rr == Renew::Ok)
				continue;
			if (rr == Renew::Gone)
				return gone;
		}
		return r;
	}
}

// Chat+'s page asks for a token (see service.hpp). The renewal runs on the worker thread, like
// every other, so it never races one of Stream Info's.
Service::TokenResult Service::token(int pf, const std::string &stale, Token &out)
{
	if (down_)
		return TokenResult::Later;
	{
		std::lock_guard<std::mutex> g(m_);
		const Plat &P = plat_[pf];
		if (!P.on())
			return TokenResult::SignedOut;
		bool fresh = P.expires_at <= 0 || wall() < P.expires_at - 60;
		if (fresh && (stale.empty() || stale != P.access)) {
			out = {P.access, P.client_id, P.login, P.user_id};
			return TokenResult::Ok;
		}
	}
	auto done = std::make_shared<std::promise<TokenResult>>();
	std::future<TokenResult> f = done->get_future();
	post([this, pf, stale, done] {
		std::string access;
		double exp;
		{
			std::lock_guard<std::mutex> g(m_);
			access = plat_[pf].access;
			exp = plat_[pf].expires_at;
		}
		Renew rr = Renew::Ok;
		if (access.empty())
			rr = Renew::Gone;
		else if (access == stale || (exp > 0 && wall() > exp - 60))
			rr = renew(pf, access);
		done->set_value(rr == Renew::Gone ? TokenResult::SignedOut : TokenResult::Ok);
	});
	if (f.wait_for(std::chrono::seconds(20)) != std::future_status::ready)
		return TokenResult::Later; // (OBS is closing, or sindruid.com is slow)
	TokenResult r;
	try {
		r = f.get();
	} catch (...) { // (OBS began closing: the task was dropped before it ran)
		return TokenResult::Later;
	}
	std::lock_guard<std::mutex> g(m_);
	const Plat &P = plat_[pf];
	if (!P.on())
		return TokenResult::SignedOut;
	out = {P.access, P.client_id, P.login, P.user_id};
	// (a renewal that couldn't reach sindruid.com keeps the old token: the page tries again later)
	return r == TokenResult::SignedOut ? TokenResult::SignedOut : TokenResult::Ok;
}

// ---------------------------------------------------------------------------------------------
// Signing in: Stream Tools' device sign-in, as the "sintools" product. The browser shows the
// code and goes on to Twitch or Kick; this thread asks the backend every few seconds until it's done.

static std::string device_name()
{
	QString pc = qEnvironmentVariable("COMPUTERNAME");
	return qs("OBS on " + (pc.isEmpty() ? QString("this PC") : pc));
}

void Service::sign_in(int pf)
{
	{
		std::lock_guard<std::mutex> g(m_);
		signin_pf_ = pf;
		signin_code_.clear();
		signin_url_.clear();
		signin_proof_.clear();
		signin_direct_ = false;
		signin_gen_++;
	}
	signin_cv_.notify_all();
	changed(QString("Starting the %1 sign-in…").arg(pf_name(pf)), false);
}

void Service::cancel_sign_in()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (signin_pf_ < 0)
			return;
		signin_pf_ = -1;
		signin_code_.clear();
		signin_url_.clear();
		signin_proof_.clear();
		signin_direct_ = false;
		signin_gen_++; // (the waiting sign-in ends; the thread sees pf -1 and starts nothing)
	}
	signin_cv_.notify_all();
	changed("Sign-in cancelled.", false);
}

// The browser, for signing in. SINTOOLS_NO_BROWSER=1 (tests) only logs the address instead.
static void open_browser(const std::string &url)
{
	const char *no = getenv("SINTOOLS_NO_BROWSER");
	if (no && *no && strcmp(no, "0") != 0) {
		blog(LOG_INFO, "[sintools] (no browser) sign-in page: %s", url.c_str());
		return;
	}
	QDesktopServices::openUrl(QUrl(QString::fromStdString(url)));
}

void Service::open_sign_in_page()
{
	std::string url;
	{
		std::lock_guard<std::mutex> g(m_);
		url = signin_url_;
	}
	if (!url.empty())
		open_browser(url);
}

void Service::signin_run(int pf, uint64_t gen)
{
	auto fail = [&](const QString &msg) {
		{
			std::lock_guard<std::mutex> g(m_);
			if (gen != signin_gen_)
				return; // (cancelled or replaced: nothing to say)
			signin_pf_ = -1;
			signin_code_.clear();
			signin_url_.clear();
			signin_proof_.clear();
			signin_direct_ = false;
		}
		obs_log(LOG_INFO, "%s: sign-in didn't finish (%s)", pf_id(pf), qs(msg).c_str());
		changed(msg, true);
	};

	// The browser's way back through this OBS, while this sign-in waits (as OBSPETS does it): the site
	// then goes straight to Twitch or Kick, with no code to compare, and the browser comes back here
	// with the sign-in's code and a one-time nonce. Only this OBS has the secret (proof) that finishes
	// it, so a sign-in link someone forwards can't sign their OBS in to your channel.
	std::string proof;
	{
		std::random_device rd; // (the OS's CSPRNG on MSVC)
		char hex[65];
		for (int i = 0; i < 32; i++)
			snprintf(hex + i * 2, 3, "%02x", (unsigned)(rd() & 0xFF));
		proof = hex;
	}
	Loopback lb; // (stops when this returns: the sign-in finished, failed or was cancelled)
	bool lb_on = lb.start([this, gen](const std::string &code, const std::string &n) -> std::string {
		std::lock_guard<std::mutex> g(m_);
		if (gen != signin_gen_ || !signin_direct_ || signin_proof_.empty() || code != qs(signin_code_))
			return "";
		return backend() + "/streamtools/link/finish?code=" + enc(QString::fromStdString(code)) +
		       "&n=" + enc(QString::fromStdString(n)) + "&proof=" + enc(QString::fromStdString(signin_proof_));
	});
	if (!lb_on)
		obs_log(LOG_WARNING, "couldn't listen on 127.0.0.1, so the sign-in page shows a code to compare");

	HttpResult r;
	for (int attempt = 0; attempt < 2; attempt++) {
		std::string tok;
		{
			std::lock_guard<std::mutex> g(m_);
			tok = api_token_;
		}
		std::vector<std::string> hs = {"Content-Type: application/json"};
		if (!tok.empty())
			hs.push_back("Authorization: Bearer " + tok); // (adds the platform to this install)
		QJsonObject body{{"product", PRODUCT}, {"platform", pf_id(pf)}, {"device_name", QString::fromStdString(device_name())}};
		// OBSPETS in this OBS: the sign-in is for it too (its permissions, and its install)
		ov::TheirSignins their = ov::their_signins();
		if (their.shared)
			body["also"] = QJsonArray{QJsonObject{{"product", "obspet"}, {"api_token", QString::fromStdString(their.api_token)}}};
		if (lb_on) {
			body["port"] = lb.port();
			body["proof"] = QString::fromStdString(proof);
		}
		r = http("POST", backend() + "/streamtools/api/device/start", hs, dump(body));
		if (r.status == 401 && !tok.empty()) {
			// this install was signed out on sindruid.com, or its account deleted: start afresh
			{
				std::lock_guard<std::mutex> g(m_);
				api_token_.clear();
				for (auto &P : plat_)
					P = Plat();
			}
			save();
			changed("", false); // (the dock shows both platforms signed out now)
			continue;
		}
		break;
	}
	QJsonObject d = jobj(r.body);
	if (!r.ok() || d.value("device_code").toString().isEmpty()) {
		QString m = d.value("message").toString();
		fail(!m.isEmpty() && r.status ? m
					      : QString("Couldn't reach sindruid.com to sign in (%1).")
							.arg(r.status ? QString("HTTP %1").arg(r.status)
								      : QString::fromStdString(r.error)));
		return;
	}
	std::string device = qs(d.value("device_code").toString());
	QString code = d.value("user_code").toString();
	std::string url = qs(d.value("verification_uri_complete").toString());
	double every = std::max(2.0, d.value("interval").toDouble());
	double until = wall() + std::max(60.0, d.value("expires_in").toDouble());
	bool direct = lb_on && d.value("loopback").toBool(); // (an older site: the code to compare)
	{
		std::lock_guard<std::mutex> g(m_);
		if (gen != signin_gen_)
			return;
		signin_code_ = code;
		signin_url_ = url;
		signin_direct_ = direct;
		signin_proof_ = direct ? proof : "";
	}
	if (!direct)
		lb.stop();
	to_ui([url] { open_browser(url); });
	changed(direct ? QString("Finish signing in to %1 in your browser.").arg(pf_name(pf))
		       : QString("Finish signing in to %1 in your browser. It shows the code %2.").arg(pf_name(pf), code),
		false);

	for (;;) {
		{
			std::unique_lock<std::mutex> l(m_);
			signin_cv_.wait_for(l, std::chrono::milliseconds((int)(every * 1000)),
					    [&] { return down_ || gen != signin_gen_; });
			if (down_ || gen != signin_gen_)
				return;
		}
		if (wall() > until) {
			fail("The sign-in took too long. Try again.");
			return;
		}
		HttpResult p = http("POST", backend() + "/streamtools/api/device/poll", {"Content-Type: application/json"},
				    dump(QJsonObject{{"device_code", QString::fromStdString(device)}}));
		QJsonObject o = jobj(p.body);
		if (o.isEmpty())
			continue; // offline for a moment: ask again
		QString err = o.value("error").toString();
		if (err == "authorization_pending")
			continue;
		if (err == "slow_down") {
			every += 2;
			continue;
		}
		if (err == "expired_token") {
			fail("The sign-in took too long. Try again.");
			return;
		}
		int got = pf_of(o.value("platform").toString());
		QJsonObject t = got >= 0 ? o.value(pf_id(got)).toObject() : QJsonObject();
		if (!err.isEmpty() || !p.ok() || t.value("access_token").toString().isEmpty()) {
			QString m = o.value("message").toString();
			fail(m.isEmpty() ? QString("The sign-in didn't finish. Try again.") : m);
			return;
		}
		QString who;
		{
			std::lock_guard<std::mutex> g(m_);
			if (gen != signin_gen_)
				return;
			std::string api = qs(o.value("api_token").toString());
			if (!api.empty() && api != api_token_) {
				for (auto &P : plat_) // a new install: its sign-ins start clean
					P = Plat();
				api_token_ = api;
			}
			Plat &P = plat_[got];
			P = Plat();
			P.access = qs(t.value("access_token").toString());
			P.refresh = qs(t.value("refresh_token").toString());
			P.user_id = qs(t.value("user_id").toString());
			P.login = qs(t.value("login").toString());
			P.client_id = qs(t.value("client_id").toString());
			P.expires_at = wall() + t.value("expires_in").toDouble();
			QStringList prods;
			for (const auto &v : o.value("products").toArray())
				prods << v.toString();
			P.products = qs(prods.join(","));
			who = t.value("display_name").toString();
			if (who.isEmpty())
				who = QString::fromStdString(P.login);
			signin_pf_ = -1;
			signin_code_.clear();
			signin_url_.clear();
			signin_proof_.clear();
			signin_direct_ = false;
		}
		obs_log(LOG_INFO, "%s: signed in as %s", pf_id(got), qs(who).c_str());
		save();
		// For OBSPETS too: it lets go of its own sign-in there and borrows this one (and takes the
		// install the site made for it, if it had none)
		QJsonObject also = o.value("also").toObject().value("obspet").toObject();
		QString note;
		if (o.value("also").toObject().contains("obspet")) {
			if (also.contains("error")) {
				note = " " + also.value("message").toString();
			} else {
				QJsonObject h{{"from", "sintools"}, {"to", "obspet"}, {"platform", pf_id(got)}};
				if (also.contains("api_token"))
					h["api_token"] = also.value("api_token");
				ov::broadcast("handoff", dump(h));
				note = " OBSPETS uses it too.";
			}
		}
		ov::broadcast("signins_changed", "{\"from\":\"sintools\"}");
		changed(QString("Signed in to %1 as %2.%3").arg(pf_name(got), who, note), false, got);
		return;
	}
}

void Service::sign_out(int pf)
{
	Plat old;
	std::string tok;
	{
		std::lock_guard<std::mutex> g(m_);
		old = plat_[pf];
	}
	if (old.borrowed) {
		// OBSPETS' sign-in: it signs out of it (both do), on the worker (it may take a moment)
		{
			std::lock_guard<std::mutex> g(m_);
			plat_[pf] = Plat();
		}
		obs_log(LOG_INFO, "%s: signed out (in OBSPETS too)", pf_id(pf));
		changed(QString("Signed out of %1.").arg(pf_name(pf)), false);
		post([pf] { ov::ask_sign_out(pf_id(pf)); });
		return;
	}
	{
		std::lock_guard<std::mutex> g(m_);
		old = plat_[pf];
		plat_[pf] = Plat();
		bool others = false;
		for (const Plat &P : plat_)
			others |= P.on();
		if (!others) { // the last one: this install signs out on sindruid.com too
			tok = api_token_;
			api_token_.clear();
		}
	}
	save(); // now, not on the worker: OBS closing drops what's still queued
	obs_log(LOG_INFO, "%s: signed out", pf_id(pf));
	changed(QString("Signed out of %1.").arg(pf_name(pf)), false);
	ov::broadcast("signins_changed", "{\"from\":\"sintools\"}"); // (OBSPETS, which borrowed it, too)
	post([pf, old, tok] {
		// Best effort: the tokens stop working at once, rather than when they run out.
		if (pf == TWITCH && old.on())
			http("POST", "https://id.twitch.tv/oauth2/revoke", {"Content-Type: application/x-www-form-urlencoded"},
			     "client_id=" + enc(QString::fromStdString(old.client_id)) +
				     "&token=" + enc(QString::fromStdString(old.access)));
		if (pf == KICK && old.on())
			http("POST",
			     "https://id.kick.com/oauth/revoke?token=" + enc(QString::fromStdString(old.access)) +
				     "&token_hint_type=access_token",
			     {});
		// (YouTube's never: Google's revoke would end every token of the grant, another OBS's too,
		// OBSPETS' included. Signing out deletes it here; it runs out within the hour.)
		if (!tok.empty())
			http("POST", backend() + "/streamtools/api/device/signout",
			     {"Authorization: Bearer " + tok, "Content-Type: application/json"}, "{}");
	});
}

// ---------------------------------------------------------------------------------------------
// One sign-in for both plugins (see service.hpp and obs-shared/sintools-chat/account.hpp)

void Service::shared_start()
{
	ov::add_broadcast_listener([this](const std::string &call, const std::string &args) {
		if (call != "signins_changed" && call != "handoff")
			return;
		QJsonObject a = jobj(args);
		if (a.value("from").toString() == "sintools")
			return; // (its own)
		if (call == "handoff") {
			if (a.value("to").toString() == "sintools")
				post([this, args] { handoff(args); });
			return;
		}
		post([this] { sync_borrowed(); });
	});
	post([this] { sync_borrowed(); });
	ov::broadcast("signins_changed", "{\"from\":\"sintools\"}"); // (OBSPETS looks now, too)
	// and now and then: OBSPETS may have been updated, or lent a token that runs out
	auto *t = new QTimer(bridge_);
	QObject::connect(t, &QTimer::timeout, bridge_, [this] { post([this] { sync_borrowed(); }); });
	t->start(60 * 1000);
}

void Service::sync_borrowed()
{
	ov::TheirSignins their = ov::their_signins();
	bool any_change = false;
	for (int pf = 0; pf < PF_COUNT; pf++) {
		bool own;
		{
			std::lock_guard<std::mutex> g(m_);
			own = plat_[pf].own();
		}
		const auto &t = their.pf[pf];
		bool usable = their.shared && t.on && ov::covers(t.products, "obspet", pf_id(pf), "sintools");
		QString theirs = their.shared && t.on && !usable && !own ? QString::fromStdString(t.name.empty() ? t.login : t.name) : QString();
		if (own) {
			std::lock_guard<std::mutex> g(m_);
			their_[pf].clear();
			continue;
		}
		ov::Lent l;
		ov::Borrow b = usable ? ov::borrow(pf_id(pf), "", l) : ov::Borrow::None;
		if (b == ov::Borrow::Later)
			continue;
		std::lock_guard<std::mutex> g(m_);
		Plat &P = plat_[pf];
		if (P.own())
			continue; // (signed in here meanwhile)
		if (their_[pf] != theirs) {
			their_[pf] = theirs;
			any_change = true;
		}
		if (b != ov::Borrow::Ok) {
			if (P.borrowed) {
				P = Plat();
				obs_log(LOG_INFO, "%s: OBSPETS no longer lends its sign-in", pf_id(pf));
				any_change = true;
			}
			continue;
		}
		bool fresh = !P.borrowed || P.user_id != l.user_id;
		P.access = l.access;
		P.client_id = l.client_id;
		P.user_id = l.user_id;
		P.login = l.login;
		P.expires_at = l.expires_at;
		P.products = l.products;
		P.borrowed = true;
		if (fresh) {
			obs_log(LOG_INFO, "%s: using OBSPETS' sign-in (%s)", pf_id(pf), l.login.c_str());
			any_change = true;
		}
	}
	{
		std::lock_guard<std::mutex> g(m_);
		any_change |= shares_ != their.shared;
		shares_ = their.shared;
	}
	if (any_change)
		changed("", false);
}

// OBSPETS signed in for both: Sintools lets go of its own sign-in on that platform (it borrows the
// new one), and takes the install the site made for it.
void Service::handoff(const std::string &args)
{
	QJsonObject a = jobj(args);
	int pf = pf_of(a.value("platform").toString());
	std::string api = qs(a.value("api_token").toString());
	Plat old;
	{
		std::lock_guard<std::mutex> g(m_);
		if (!api.empty())
			api_token_ = api;
		if (pf >= 0 && plat_[pf].own()) {
			old = plat_[pf];
			plat_[pf] = Plat();
		}
	}
	if (old.on())
		obs_log(LOG_INFO, "%s: signed in again in OBSPETS, for both: using that one", pf_id(pf));
	if (!api.empty() || old.on())
		save();
	// (the old tokens stop working now; never YouTube's: Google would end the new grant too)
	if (pf == TWITCH && old.on())
		http("POST", "https://id.twitch.tv/oauth2/revoke", {"Content-Type: application/x-www-form-urlencoded"},
		     "client_id=" + enc(QString::fromStdString(old.client_id)) + "&token=" + enc(QString::fromStdString(old.access)));
	sync_borrowed();
	changed("", false);
}

std::string Service::signins_json()
{
	std::lock_guard<std::mutex> g(m_);
	QJsonObject o{{"shared", 1}, {"api_token", QString::fromStdString(api_token_)}};
	for (int pf = 0; pf < PF_COUNT; pf++) {
		const Plat &P = plat_[pf];
		if (!P.own())
			continue;
		o[pf_id(pf)] = QJsonObject{{"login", QString::fromStdString(P.login)},
					   {"user_id", QString::fromStdString(P.user_id)},
					   {"products", QString::fromStdString(P.products.empty() ? std::string(PRODUCT) : P.products)}};
	}
	return dump(o);
}

std::string Service::lend_json(const std::string &args)
{
	QJsonObject a = jobj(args);
	int pf = pf_of(a.value("platform").toString());
	if (pf < 0)
		return "";
	{
		std::lock_guard<std::mutex> g(m_);
		if (!plat_[pf].own())
			return "{\"signed_out\":true}";
	}
	Token t;
	TokenResult r = token(pf, qs(a.value("stale").toString()), t);
	if (r == TokenResult::Later)
		return "{\"later\":true}";
	std::lock_guard<std::mutex> g(m_);
	const Plat &P = plat_[pf];
	if (r == TokenResult::SignedOut || !P.own())
		return "{\"signed_out\":true}";
	return dump(QJsonObject{{"access", QString::fromStdString(P.access)},
				{"client_id", QString::fromStdString(P.client_id)},
				{"user_id", QString::fromStdString(P.user_id)},
				{"login", QString::fromStdString(P.login)},
				{"name", QString::fromStdString(P.login)},
				{"expires_at", P.expires_at},
				{"products", QString::fromStdString(P.products.empty() ? std::string(PRODUCT) : P.products)}});
}

void Service::sign_out_lent(const std::string &platform)
{
	int pf = pf_of(QString::fromStdString(platform));
	if (pf < 0)
		return;
	{
		std::lock_guard<std::mutex> g(m_);
		if (!plat_[pf].own())
			return;
	}
	to_ui([this, pf] { sign_out(pf); });
}

QString Service::their_login(int pf)
{
	std::lock_guard<std::mutex> g(m_);
	return plat_[pf].on() ? QString() : their_[pf]; // (signed in here meanwhile: the next look clears it)
}

bool Service::shares_with_other()
{
	std::lock_guard<std::mutex> g(m_);
	return shares_;
}

// ---------------------------------------------------------------------------------------------
// Twitch and Kick

Info Service::fetch_now(int pf)
{
	if (pf == YOUTUBE)
		return youtube_fetch(nullptr, nullptr);
	Info i;
	HttpResult r;
	if (pf == TWITCH) {
		std::string uid;
		{
			std::lock_guard<std::mutex> g(m_);
			uid = plat_[pf].user_id;
		}
		r = call(pf, "GET", std::string(HELIX) + "/channels?broadcaster_id=" + uid);
		QJsonObject c = jobj(r.body).value("data").toArray().at(0).toObject();
		if (r.ok() && !c.isEmpty()) {
			i.ok = true;
			i.title = c.value("title").toString();
			i.category = c.value("game_name").toString();
			i.category_id = jstr(c.value("game_id"));
			i.tags = jlist(c.value("tags"));
		}
	} else {
		r = call(pf, "GET", std::string(KICK1) + "/channels"); // (no filter: your own channel)
		QJsonObject c = jobj(r.body).value("data").toArray().at(0).toObject();
		if (r.ok() && !c.isEmpty()) {
			i.ok = true;
			i.title = c.value("stream_title").toString();
			QJsonObject cat = c.value("category").toObject();
			i.category = cat.value("name").toString();
			i.category_id = jstr(cat.value("id"));
			i.tags = jlist(c.value("stream").toObject().value("custom_tags"));
			if (i.tags.isEmpty())
				i.tags = jlist(c.value("custom_tags"));
		}
	}
	if (!i.ok)
		i.error = r.ok() ? QString("no channel found") : why(r);
	return i;
}

// ---------------------------------------------------------------------------------------------
// YouTube: the stream is a video (the live broadcast, or else the next one coming up). Its title,
// tags and category are the video's snippet. The API has no say over the game (YouTube Studio picks
// it), so the category is one of YouTube's few, mapped from Twitch's and Kick's names.

static const struct {
	const char *id, *name;
} YT_CATS[] = {
	{"20", "Gaming"},          {"22", "People & Blogs"},        {"24", "Entertainment"},
	{"10", "Music"},           {"17", "Sports"},                {"26", "Howto & Style"},
	{"27", "Education"},       {"28", "Science & Technology"},  {"23", "Comedy"},
	{"1", "Film & Animation"}, {"2", "Autos & Vehicles"},       {"15", "Pets & Animals"},
	{"19", "Travel & Events"}, {"25", "News & Politics"},       {"29", "Nonprofits & Activism"},
};

static QString yt_cat_name(const QString &id)
{
	for (auto &c : YT_CATS)
		if (id == c.id)
			return c.name;
	return {};
}

// Twitch's and Kick's non-game categories, as YouTube's (anything else is a game: Gaming)
static QString yt_cat_for(const QString &name)
{
	QString n = name.trimmed().toCaseFolded();
	for (auto &c : YT_CATS)
		if (n == QString(c.name).toCaseFolded())
			return c.id;
	static const struct {
		const char *word, *id;
	} MAP[] = {
		{"just chatting", "22"}, {"irl", "22"},          {"pools, hot tubs", "22"}, {"asmr", "24"},
		{"talk shows", "24"},    {"podcast", "24"},      {"special events", "24"},  {"music", "10"},
		{"dj", "10"},            {"sports", "17"},       {"fitness", "17"},         {"art", "26"},
		{"makers", "26"},        {"crafting", "26"},     {"food", "26"},            {"beauty", "26"},
		{"software", "28"},      {"science", "28"},      {"technology", "28"},      {"travel", "19"},
		{"outdoors", "19"},      {"politics", "25"},     {"animals", "15"},         {"education", "27"},
		{"co-working", "27"},    {"writing", "27"},      {"movies", "1"},           {"cars", "2"},
	};
	// (whole words: "art" isn't "Smart Kitty", "irl" isn't "Girl")
	for (auto &m : MAP) {
		QString w = m.word;
		for (int at = n.indexOf(w); at >= 0; at = n.indexOf(w, at + 1)) {
			bool start = at == 0 || !n[at - 1].isLetterOrNumber();
			bool end = at + w.size() >= n.size() || !n[at + w.size()].isLetterOrNumber();
			if (start && end)
				return m.id;
		}
	}
	return "20";
}

// The broadcast to set: the live one, else the next one coming up (YouTube's default stream is one
// that's always "upcoming" while you're offline). "" and `err` when there's none.
static QString yt_broadcast(const std::function<HttpResult(const std::string &)> &get, QString *err)
{
	for (const char *status : {"active", "upcoming"}) {
		HttpResult r = get(youtube_api() + "/liveBroadcasts?part=id&broadcastType=all&maxResults=5&broadcastStatus=" + status);
		if (!r.ok()) {
			*err = why(r);
			return {};
		}
		QString id = jobj(r.body).value("items").toArray().at(0).toObject().value("id").toString();
		if (!id.isEmpty())
			return id;
	}
	*err = "no live or scheduled stream on YouTube yet. Go live, or schedule one in YouTube Studio";
	return {};
}

Info Service::youtube_fetch(QJsonObject *snippet, QString *video_id)
{
	Info i;
	auto get = [this](const std::string &url) { return call(YOUTUBE, "GET", url); };
	QString id = yt_broadcast(get, &i.error);
	if (id.isEmpty())
		return i;
	HttpResult r = get(youtube_api() + "/videos?part=snippet&id=" + enc(id));
	QJsonObject sn = jobj(r.body).value("items").toArray().at(0).toObject().value("snippet").toObject();
	if (!r.ok() || sn.isEmpty()) {
		i.error = r.ok() ? QString("YouTube didn't find the stream's video") : why(r);
		return i;
	}
	i.ok = true;
	i.title = sn.value("title").toString();
	i.category_id = sn.value("categoryId").toString();
	i.category = yt_cat_name(i.category_id);
	i.tags = jlist(sn.value("tags"));
	if (snippet)
		*snippet = sn;
	if (video_id)
		*video_id = id;
	return i;
}

Outcome Service::youtube_apply(const Update &u)
{
	Outcome o;
	o.pf = YOUTUBE;
	QJsonObject sn;
	QString id;
	Info was = youtube_fetch(&sn, &id);
	if (!was.ok) {
		o.error = was.error;
		return o;
	}
	// videos.update replaces the whole snippet: send back everything it has, changed where asked
	QJsonObject out;
	for (const char *k : {"title", "description", "tags", "categoryId", "defaultLanguage", "defaultAudioLanguage"})
		if (sn.contains(k))
			out[k] = sn.value(k);
	QStringList notes;
	if (!u.title.isEmpty()) {
		QString t = u.title;
		t.remove('<').remove('>'); // (YouTube refuses them)
		t = t.trimmed();
		if (t.size() > title_max(YOUTUBE)) {
			t = t.left(title_max(YOUTUBE)).trimmed();
			notes << QString("kept the first %1 characters of the title").arg(title_max(YOUTUBE));
			o.notes.push_back({"title_cut", notes.back()});
		}
		out["title"] = t;
	}
	if (!u.category.isEmpty()) {
		QString cat = u.category_id[YOUTUBE].isEmpty() ? yt_cat_for(u.category) : u.category_id[YOUTUBE];
		out["categoryId"] = cat;
		if (yt_cat_name(cat).compare(u.category, Qt::CaseInsensitive) != 0) {
			notes << QString("set %1 (YouTube Studio picks the game)").arg(yt_cat_name(cat));
			o.notes.push_back({"yt_category", notes.back()});
		}
	}
	if (out.value("categoryId").toString().isEmpty())
		out["categoryId"] = "20";
	if (u.set_tags) {
		QJsonArray tags;
		int len = 0;
		for (const QString &t0 : u.tags) {
			QString t = t0.trimmed();
			t.remove('<').remove('>');
			// (YouTube counts 500 characters for them all: a comma between, quotes round one with a space)
			int add = t.size() + (t.contains(' ') ? 2 : 0) + (tags.isEmpty() ? 0 : 1);
			if (t.isEmpty() || len + add > 500)
				continue;
			len += add;
			tags.append(t);
		}
		out["tags"] = tags;
	}
	QJsonObject body{{"id", id}, {"snippet", out}};
	HttpResult r = call(YOUTUBE, "PUT", youtube_api() + "/videos?part=snippet", dump(body));
	if (!r.ok()) {
		o.error = why(r);
		obs_log(LOG_WARNING, "youtube: update refused (%ld): %s", r.status, qs(o.error).c_str());
		return o;
	}
	o.ok = true;
	o.error = notes.join("; ");
	QJsonObject now = jobj(r.body).value("snippet").toObject();
	if (now.isEmpty())
		now = out;
	o.now.ok = true;
	o.now.title = now.value("title").toString();
	o.now.category_id = now.value("categoryId").toString();
	o.now.category = yt_cat_name(o.now.category_id);
	o.now.tags = jlist(now.value("tags"));
	return o;
}

std::vector<Category> Service::search_now(int pf, const QString &q)
{
	std::vector<Category> out;
	if (pf == YOUTUBE) { // (YouTube's own few: the ones whose name has what was typed)
		for (auto &c : YT_CATS)
			if (QString(c.name).contains(q.trimmed(), Qt::CaseInsensitive) && out.size() < SEARCH_MAX) {
				Category k;
				k.name = c.name;
				k.id[pf] = c.id;
				out.push_back(k);
			}
		return out;
	}
	auto take = [&](const HttpResult &r) {
		for (const auto &v : jobj(r.body).value("data").toArray()) {
			QJsonObject c = v.toObject();
			Category k;
			k.name = c.value("name").toString();
			k.id[pf] = jstr(c.value("id"));
			if (!k.name.isEmpty() && !k.id[pf].isEmpty() && out.size() < SEARCH_MAX)
				out.push_back(k);
		}
	};
	if (pf == TWITCH) {
		HttpResult r = call(pf, "GET", std::string(HELIX) + "/search/categories?first=10&query=" + enc(q));
		if (r.ok())
			take(r);
	} else {
		// v2 looks up by name (3 characters or more); v1's search is deprecated but finds more
		if (q.size() >= 3) {
			HttpResult r = call(pf, "GET", std::string(KICK2) + "/categories?limit=10&name=" + enc(q));
			if (r.ok())
				take(r);
		}
		if (out.empty()) {
			HttpResult r = call(pf, "GET", std::string(KICK1) + "/categories?q=" + enc(q));
			if (r.ok())
				take(r);
		}
	}
	return out;
}

// A category's id on a platform, from its name (as typed, any case). "" = it has none by that name.
QString Service::resolve(int pf, const QString &name)
{
	if (pf == YOUTUBE)
		return yt_cat_for(name);
	if (pf == TWITCH) {
		HttpResult r = call(pf, "GET", std::string(HELIX) + "/games?name=" + enc(name));
		QJsonObject g = jobj(r.body).value("data").toArray().at(0).toObject();
		if (r.ok() && !g.isEmpty())
			return jstr(g.value("id"));
	}
	for (auto &c : search_now(pf, name))
		if (c.name.compare(name, Qt::CaseInsensitive) == 0)
			return c.id[pf];
	return {};
}

Outcome Service::apply_now(int pf, const Update &u)
{
	if (pf == YOUTUBE)
		return youtube_apply(u);
	Outcome o;
	o.pf = pf;
	QJsonObject body;
	QString note;
	if (!u.title.isEmpty())
		body[pf == TWITCH ? "title" : "stream_title"] = u.title;
	if (!u.category.isEmpty()) {
		QString id = u.category_id[pf];
		if (id.isEmpty())
			id = resolve(pf, u.category);
		if (id.isEmpty())
			note = QString("has no category “%1”").arg(u.category);
		else if (pf == TWITCH)
			body["game_id"] = id;
		else
			body["category_id"] = id.toLongLong();
	}
	if (u.set_tags)
		body[pf == TWITCH ? "tags" : "custom_tags"] = QJsonArray::fromStringList(u.tags);
	if (body.isEmpty()) {
		o.error = note.isEmpty() ? QString("nothing to change") : note;
		return o;
	}
	std::string url;
	if (pf == TWITCH) {
		std::lock_guard<std::mutex> g(m_);
		url = std::string(HELIX) + "/channels?broadcaster_id=" + plat_[pf].user_id;
	} else {
		url = std::string(KICK1) + "/channels";
	}
	HttpResult r = call(pf, "PATCH", url, dump(body));
	if (!r.ok()) {
		o.error = why(r);
		obs_log(LOG_WARNING, "%s: update refused (%ld): %s", pf_id(pf), r.status, qs(o.error).c_str());
		return o;
	}
	o.ok = true;
	o.error = note;
	if (!note.isEmpty())
		o.notes.push_back({"no_category", note});
	o.now = fetch_now(pf); // what it has now (platforms can tidy what they're sent)
	return o;
}

void Service::fetch(int pf, std::function<void(Info)> done)
{
	post([this, pf, done] {
		Info i = fetch_now(pf);
		to_ui([done, i] { done(i); });
	});
}

void Service::search(const QString &q, std::vector<int> pfs, std::function<void(std::vector<Category>)> done)
{
	uint64_t gen = ++search_gen_;
	post([this, q, pfs, done, gen] {
		std::vector<Category> lists[PF_COUNT];
		for (int pf : pfs) {
			if (gen != search_gen_)
				return; // (a newer search is queued)
			lists[pf] = search_now(pf, q);
		}
		if (gen != search_gen_)
			return;
		// One list: each platform's best first, in turns; a name both have is one entry with both ids.
		std::vector<Category> out;
		std::map<QString, size_t> at;
		for (size_t i = 0; out.size() < SEARCH_MAX; i++) {
			bool more = false;
			for (int pf : pfs) {
				if (i >= lists[pf].size())
					continue;
				more = true;
				const Category &c = lists[pf][i];
				QString key = c.name.toCaseFolded();
				auto it = at.find(key);
				if (it != at.end()) {
					out[it->second].id[pf] = c.id[pf];
				} else if (out.size() < SEARCH_MAX) {
					at[key] = out.size();
					out.push_back(c);
				}
			}
			if (!more)
				break;
		}
		to_ui([done, out] { done(out); });
	});
}

void Service::apply(const Update &u, std::function<void(std::vector<Outcome>)> done)
{
	post([this, u, done] {
		std::vector<Outcome> out;
		for (int pf = 0; pf < PF_COUNT; pf++)
			if (u.on[pf] && signed_in(pf))
				out.push_back(apply_now(pf, u));
		to_ui([done, out] { done(out); });
	});
}

} // namespace si
