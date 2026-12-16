// Tips and donations from other sites (see tips.hpp).
#include "tips.hpp"
#include "async.hpp"
#include "feed.hpp"
#include "util.hpp"
#include "ws.hpp"

#include <obs-module.h>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>
#include <vector>

namespace tips {

namespace {

const char *FILE_NAME = "tips.json";
const char *RELAY_SERVICES[] = {"kofi", "bmc", "fourthwall", "throne"};

std::string backend()
{
	const char *b = getenv("SINTOOLS_BACKEND");
	return b && *b ? b : "https://sindruid.com";
}

QJsonObject jobj(const std::string &b)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(b)).object();
}

QString jstrq(const QJsonValue &v) // a string or a number, as text
{
	if (v.isString())
		return v.toString();
	if (v.isDouble())
		return QString::number(v.toDouble(), 'f', 2);
	return {};
}

double jnum(const QJsonValue &v) // a number, or a number in a string ("5.00")
{
	if (v.isDouble())
		return v.toDouble();
	return v.toString().trimmed().remove(',').toDouble();
}

// ------------------------------------------------------------------ the settings (tips.json)

struct Cfg {
	bool sl_on = false, se_on = false, el_on = false;
	std::string sl_token, se_token; // (plain here; DPAPI on disk)
	std::string el_participant;
	std::map<std::string, bool> relay_on; // kofi, bmc, fourthwall, throne
	std::string kofi_verify;
	std::string relay_key;
};

struct Status {
	std::string state = "off"; // off | connecting | connected | waiting | error
	std::string error;
};

std::mutex g_mu; // g_cfg and g_status: the page (its server's threads) and the UI thread
Cfg g_cfg;
std::map<std::string, Status> g_status;
bool g_cfg_read = false;

std::string unprotect_str(const std::string &b64)
{
	std::string plain;
	return !b64.empty() && st::unprotect(b64, plain) ? plain : std::string();
}

void read_locked()
{
	if (g_cfg_read)
		return;
	g_cfg_read = true;
	st::Data d(obs_data_create_from_json_file_safe(st::config_path(FILE_NAME).c_str(), "bak"));
	if (!d)
		return;
	auto part = [&d](const char *k) { return st::Data(obs_data_get_obj(d.get(), k)); };
	st::Data sl = part("streamlabs"), se = part("streamelements"), el = part("extralife"), kofi = part("kofi");
	if (sl) {
		g_cfg.sl_on = obs_data_get_bool(sl.get(), "on");
		g_cfg.sl_token = unprotect_str(st::str(sl.get(), "token"));
	}
	if (se) {
		g_cfg.se_on = obs_data_get_bool(se.get(), "on");
		g_cfg.se_token = unprotect_str(st::str(se.get(), "token"));
	}
	if (el) {
		g_cfg.el_on = obs_data_get_bool(el.get(), "on");
		g_cfg.el_participant = st::str(el.get(), "participant");
	}
	for (const char *s : RELAY_SERVICES) {
		st::Data p = part(s);
		g_cfg.relay_on[s] = p && obs_data_get_bool(p.get(), "on");
	}
	if (kofi)
		g_cfg.kofi_verify = unprotect_str(st::str(kofi.get(), "verify"));
	g_cfg.relay_key = unprotect_str(st::str(d.get(), "relayKey"));
}

void save_locked()
{
	st::Data d = st::data_new();
	auto put = [&d](const char *k, bool on, std::initializer_list<std::pair<const char *, std::string>> strs) {
		st::Data p = st::data_new();
		obs_data_set_bool(p.get(), "on", on);
		for (auto &[sk, sv] : strs)
			if (!sv.empty())
				obs_data_set_string(p.get(), sk, sv.c_str());
		obs_data_set_obj(d.get(), k, p.get());
	};
	put("streamlabs", g_cfg.sl_on, {{"token", st::protect(g_cfg.sl_token)}});
	put("streamelements", g_cfg.se_on, {{"token", st::protect(g_cfg.se_token)}});
	put("extralife", g_cfg.el_on, {{"participant", g_cfg.el_participant}});
	for (const char *s : RELAY_SERVICES)
		put(s, g_cfg.relay_on[s], {});
	if (!g_cfg.kofi_verify.empty()) { // Ko-fi's verification token (checked here, never sent anywhere)
		st::Data k(obs_data_get_obj(d.get(), "kofi"));
		obs_data_set_string(k.get(), "verify", st::protect(g_cfg.kofi_verify).c_str());
	}
	if (!g_cfg.relay_key.empty())
		obs_data_set_string(d.get(), "relayKey", st::protect(g_cfg.relay_key).c_str());
	obs_data_save_json_safe(d.get(), st::config_path(FILE_NAME).c_str(), "tmp", "bak");
}

Cfg cfg_copy()
{
	std::lock_guard<std::mutex> l(g_mu);
	read_locked();
	return g_cfg;
}

void set_status(const std::string &svc, const std::string &state, const std::string &error = {})
{
	std::lock_guard<std::mutex> l(g_mu);
	Status &s = g_status[svc];
	if (s.state == state && s.error == error)
		return;
	s.state = state;
	s.error = error;
	if (!error.empty())
		st::info("tips: %s: %s", svc.c_str(), error.c_str());
}

std::string new_key()
{
	QByteArray b(32, 0);
	QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(b.data()), b.size() / 4);
	return b.toHex().toStdString();
}

// The webhook address's id: half of SHA-256 of the key (what sindruid.com files the tips under)
std::string hook_of(const std::string &key)
{
	return QCryptographicHash::hash(QByteArray::fromStdString(key), QCryptographicHash::Sha256)
		.toHex()
		.left(32)
		.toStdString();
}

std::string hook_url(const std::string &key, const char *svc)
{
	return key.empty() ? std::string() : backend() + "/streamtools/hooks/tips/" + hook_of(key) + "/" + svc;
}

// "12345", "https://www.extra-life.org/participant/12345" or "...?participantID=12345" -> "12345"
std::string participant_of(const std::string &typed)
{
	static const QRegularExpression ID("(?:participant(?:ID=|/))?(\\d{3,12})", QRegularExpression::CaseInsensitiveOption);
	auto m = ID.match(QString::fromStdString(typed));
	return m.hasMatch() ? m.captured(1).toStdString() : std::string();
}

// ------------------------------------------------------------------ handing tips out (UI thread)

bool g_loaded = false, g_closed = false;
std::vector<std::weak_ptr<TipLink>> g_links;
QSet<QString> g_seen; // service:id, this run
QTimer *g_sweep = nullptr;

bool has_links()
{
	g_links.erase(std::remove_if(g_links.begin(), g_links.end(), [](auto &w) { return w.expired(); }), g_links.end());
	return !g_links.empty();
}

void dispatch(Tip t)
{
	if (!t.test) {
		QString key = t.service + ":" + t.id;
		if (t.id.isEmpty() || g_seen.contains(key))
			return;
		g_seen.insert(key);
		if (g_seen.size() > 20000)
			g_seen.clear();
	}
	if (t.name.trimmed().isEmpty())
		t.name = "Anonymous";
	if (t.kind.isEmpty())
		t.kind = "tip";
	if (t.currency.isEmpty())
		t.currency = "USD";
	if (t.amount_text.isEmpty() && t.amount > 0)
		t.amount_text = money(t.amount, t.currency);
	t.usd = to_usd(t.amount, t.currency);
	st::info("tips: %s from %s (%s)", t.kind.toUtf8().constData(), service_name(t.service).toUtf8().constData(),
		 t.amount_text.toUtf8().constData());
	std::vector<std::shared_ptr<TipLink>> live;
	for (auto &w : g_links)
		if (auto l = w.lock())
			live.push_back(std::move(l));
	for (auto &l : live)
		if (l->on_tip)
			l->on_tip(t);
}

// ------------------------------------------------------------------ Streamlabs (socket.io)

struct Streamlabs {
	std::shared_ptr<cp::WebSocket> ws;
	std::string token;
	int gen = 0, wait = 5000;
	bool running = false, joined = false;
	QTimer *ping = nullptr;
} g_sl;

void sl_open();

void sl_stop()
{
	g_sl.gen++;
	g_sl.running = false;
	g_sl.joined = false;
	if (g_sl.ws)
		g_sl.ws->close();
	g_sl.ws = nullptr;
	if (g_sl.ping)
		g_sl.ping->stop();
}

void sl_retry()
{
	int gen = g_sl.gen, wait = g_sl.wait;
	g_sl.wait = std::min(g_sl.wait * 2, 300000);
	QTimer::singleShot(wait, ov::host(), [gen] {
		if (gen == g_sl.gen && g_sl.running)
			sl_open();
	});
}

void sl_event(const QJsonObject &e)
{
	QString type = e.value("type").toString();
	bool charity = type == "streamlabscharitydonation";
	if (type != "donation" && !charity)
		return; // (its Twitch, YouTube and merch events: Sintools reads those platforms itself)
	QJsonArray list = e.value("message").isArray() ? e.value("message").toArray() : QJsonArray{e.value("message")};
	for (auto v : list) {
		QJsonObject m = v.toObject();
		Tip t;
		t.service = "streamlabs";
		t.kind = charity ? "charity" : "tip";
		t.id = jstrq(m.value("_id"));
		if (t.id.isEmpty())
			t.id = jstrq(m.value("id"));
		if (t.id.isEmpty())
			t.id = e.value("event_id").toString();
		t.name = m.value("name").toString();
		if (t.name.isEmpty())
			t.name = m.value("from").toString();
		t.msg = m.value("message").toString();
		t.amount = jnum(m.value("amount"));
		t.currency = m.value("currency").toString().toUpper();
		t.amount_text = m.value("formatted_amount").toString();
		if (t.amount_text.isEmpty())
			t.amount_text = m.value("formattedAmount").toString();
		if (charity) {
			t.charity = m.value("charity").toObject().value("name").toString();
			if (t.charity.isEmpty())
				t.charity = m.value("campaign").toObject().value("display_name").toString();
			if (t.charity.isEmpty())
				t.charity = "Streamlabs Charity";
		}
		dispatch(std::move(t));
	}
}

void sl_open()
{
	int gen = g_sl.gen;
	set_status("streamlabs", "connecting");
	std::string url = "wss://sockets.streamlabs.com/socket.io/?EIO=3&transport=websocket&token=" +
			  QUrl::toPercentEncoding(QString::fromStdString(g_sl.token)).toStdString();
	auto self = std::make_shared<std::weak_ptr<cp::WebSocket>>();
	cp::WebSocket::Handlers h;
	h.on_text = [gen, self](const std::string &data) {
		if (gen != g_sl.gen || data.empty())
			return;
		auto me = self->lock();
		if (data[0] == '0') { // open: {"sid", "pingInterval", "pingTimeout"}
			int every = std::clamp(jobj(data.substr(1)).value("pingInterval").toInt(25000), 5000, 60000);
			g_sl.ping->start(every);
		} else if (data == "40") { // joined the namespace: the token was taken
			g_sl.joined = true;
			g_sl.wait = 5000;
			set_status("streamlabs", "connected");
		} else if (data[0] == '2' && me) { // (a newer server pings us)
			me->send("3");
		} else if (data.rfind("44", 0) == 0) { // refused
			set_status("streamlabs", "error", "Streamlabs refused the Socket API token.");
			g_sl.wait = 600000;
		} else if (data.rfind("42", 0) == 0) {
			QJsonArray a = QJsonDocument::fromJson(QByteArray::fromStdString(data.substr(2))).array();
			if (a.size() >= 2 && a.at(0).toString() == "event")
				sl_event(a.at(1).toObject());
		}
	};
	h.on_close = [gen, self] {
		auto me = self->lock();
		if (gen != g_sl.gen || !me || g_sl.ws != me)
			return;
		g_sl.ws = nullptr;
		g_sl.ping->stop();
		if (!g_sl.joined && g_sl.wait < 600000)
			set_status("streamlabs", "error", "Can't connect to Streamlabs. Check the Socket API token.");
		else if (g_sl.joined)
			set_status("streamlabs", "connecting");
		g_sl.joined = false;
		sl_retry();
	};
	g_sl.ws = cp::WebSocket::open(url, std::move(h));
	*self = g_sl.ws;
}

void sl_start(const std::string &token)
{
	sl_stop();
	g_sl.running = true;
	g_sl.token = token;
	g_sl.wait = 5000;
	if (!g_sl.ping) {
		g_sl.ping = new QTimer(ov::host());
		QObject::connect(g_sl.ping, &QTimer::timeout, [] {
			if (g_sl.ws)
				g_sl.ws->send("2");
		});
	}
	sl_open();
}

// ------------------------------------------------------------------ StreamElements (Astro)

struct StreamElements {
	std::shared_ptr<cp::WebSocket> ws;
	std::string token;
	int gen = 0, wait = 1000;
	bool running = false, refused = false;
} g_se;

void se_open(const std::string &url);

void se_stop()
{
	g_se.gen++;
	g_se.running = false;
	if (g_se.ws)
		g_se.ws->close();
	g_se.ws = nullptr;
}

void se_retry()
{
	int gen = g_se.gen, wait = g_se.refused ? 600000 : g_se.wait;
	g_se.wait = std::min(g_se.wait * 2, 30000);
	QTimer::singleShot(wait, ov::host(), [gen] {
		if (gen == g_se.gen && g_se.running)
			se_open("wss://astro.streamelements.com");
	});
}

void se_tip(const QJsonObject &d)
{
	QString status = d.value("status").toString(), approved = d.value("approved").toString();
	if ((!status.isEmpty() && status != "success") || approved == "pending" || approved == "denied")
		return; // (held back by StreamElements' tip moderation, or not paid)
	QJsonObject don = d.value("donation").toObject();
	Tip t;
	t.service = "streamelements";
	t.id = d.value("_id").toString();
	if (t.id.isEmpty())
		t.id = d.value("transactionId").toString();
	t.name = don.value("user").toObject().value("username").toString();
	t.msg = don.value("message").toString();
	t.amount = jnum(don.value("amount"));
	t.currency = don.value("currency").toString().toUpper();
	dispatch(std::move(t));
}

void se_open(const std::string &url)
{
	int gen = g_se.gen;
	set_status("streamelements", "connecting");
	auto self = std::make_shared<std::weak_ptr<cp::WebSocket>>();
	cp::WebSocket::Handlers h;
	h.on_text = [gen, self](const std::string &data) {
		if (gen != g_se.gen)
			return;
		auto me = self->lock();
		QJsonObject m = jobj(data);
		QString type = m.value("type").toString();
		if (type == "welcome" && me) {
			if (g_se.token.empty())
				return;
			// A JWT has three dot-separated parts; anything else is an overlay token ("apikey").
			bool jwt = std::count(g_se.token.begin(), g_se.token.end(), '.') == 2;
			QJsonObject sub{{"type", "subscribe"},
					{"nonce", "sintools-tips"},
					{"data", QJsonObject{{"topic", "channel.tips"},
							     {"token", QString::fromStdString(g_se.token)},
							     {"token_type", jwt ? "jwt" : "apikey"}}}};
			me->send(QJsonDocument(sub).toJson(QJsonDocument::Compact).toStdString());
		} else if (type == "response") {
			QString err = m.value("error").toString();
			if (err.isEmpty()) {
				g_se.wait = 1000;
				g_se.refused = false;
				set_status("streamelements", "connected");
			} else if (err == "err_unauthorized") {
				g_se.refused = true;
				set_status("streamelements", "error",
					   "StreamElements refused the token. Copy the JWT again from its dashboard.");
				if (me)
					me->close();
			} else if (err != "rate_limit_exceeded") {
				set_status("streamelements", "error",
					   "StreamElements said: " + m.value("data").toObject().value("message").toString().toStdString());
			}
		} else if (type == "message" && m.value("topic").toString() == "channel.tips") {
			se_tip(m.value("data").toObject());
		} else if (type == "reconnect") {
			QString tok = m.value("data").toObject().value("reconnect_token").toString();
			if (!tok.isEmpty()) {
				auto old = me;
				g_se.ws = nullptr;
				se_open("wss://astro.streamelements.com/?reconnect_token=" + QUrl::toPercentEncoding(tok).toStdString());
				QTimer::singleShot(2000, ov::host(), [old] {
					if (old)
						old->close();
				});
			}
		}
	};
	h.on_close = [gen, self] {
		auto me = self->lock();
		if (gen != g_se.gen || !me || g_se.ws != me)
			return;
		g_se.ws = nullptr;
		if (!g_se.refused)
			set_status("streamelements", "connecting");
		se_retry();
	};
	g_se.ws = cp::WebSocket::open(url, std::move(h));
	*self = g_se.ws;
}

void se_start(const std::string &token)
{
	se_stop();
	g_se.running = true;
	g_se.token = token;
	g_se.wait = 1000;
	g_se.refused = false;
	se_open("wss://astro.streamelements.com");
}

// ------------------------------------------------------------------ Extra Life (DonorDrive)

struct ExtraLife {
	std::string participant;
	int gen = 0;
	bool running = false, seeded = false;
} g_el;

void el_tick(int gen);

void el_again(int gen, int ms)
{
	QTimer::singleShot(ms, ov::host(), [gen] {
		if (gen == g_el.gen && g_el.running)
			el_tick(gen);
	});
}

void el_tick(int gen)
{
	// (DonorDrive moved the API from www. to dd.extra-life.org; www. only redirects there)
	std::string url = "https://dd.extra-life.org/api/participants/" + g_el.participant + "/donations?limit=20";
	cp::fetch("GET", url, {"Accept: application/json"}, "", [gen](cp::HttpResult r) {
		if (gen != g_el.gen)
			return;
		if (r.status == 404) {
			set_status("extralife", "error", "Extra Life has no participant " + g_el.participant + ".");
			el_again(gen, 600000);
			return;
		}
		if (r.status == 429) { // (DonorDrive's rate limit: ask less for a while)
			el_again(gen, 120000);
			return;
		}
		if (!r.ok()) {
			set_status("extralife", "error", "Can't reach Extra Life right now.");
			el_again(gen, 60000);
			return;
		}
		QJsonArray list = QJsonDocument::fromJson(QByteArray::fromStdString(r.body)).array();
		// oldest first, so a burst shows in order; the first answer only learns what's there already
		for (int i = list.size() - 1; i >= 0; i--) {
			QJsonObject o = list.at(i).toObject();
			Tip t;
			t.service = "extralife";
			t.kind = "charity";
			t.charity = "Extra Life";
			t.id = jstrq(o.value("donationID"));
			t.name = o.value("displayName").toString();
			t.msg = o.value("message").toString();
			t.amount = o.value("amount").toDouble();
			t.currency = "USD";
			if (!g_el.seeded) {
				g_seen.insert("extralife:" + t.id);
				continue;
			}
			dispatch(std::move(t));
		}
		g_el.seeded = true;
		set_status("extralife", "connected");
		el_again(gen, 30000);
	});
}

void el_start(const std::string &participant)
{
	g_el.gen++;
	g_el.running = true;
	g_el.seeded = false;
	g_el.participant = participant;
	set_status("extralife", "connecting");
	el_tick(g_el.gen);
}

void el_stop()
{
	g_el.gen++;
	g_el.running = false;
}

// ------------------------------------------------------------------ the webhook services (sindruid.com)

struct Relay {
	std::string key;
	std::map<std::string, bool> on;
	std::string kofi_verify;
	QString cursor;
	bool has_cursor = false, running = false, told_verify = false;
	int gen = 0;
} g_rl;

void rl_status(const std::string &state, const std::string &error = {})
{
	for (const char *s : RELAY_SERVICES)
		set_status(s, g_rl.on[s] ? state : "off", g_rl.on[s] ? error : std::string());
}

void rl_tick(int gen);

void rl_again(int gen, int ms)
{
	QTimer::singleShot(ms, ov::host(), [gen] {
		if (gen == g_rl.gen && g_rl.running)
			rl_tick(gen);
	});
}

void rl_tick(int gen)
{
	std::string url = backend() + "/streamtools/api/tips/relay" +
			  (g_rl.has_cursor ? "?after=" + QUrl::toPercentEncoding(g_rl.cursor).toStdString() : "");
	cp::fetch("GET", url, {"Authorization: Bearer " + g_rl.key}, "", [gen](cp::HttpResult r) {
		if (gen != g_rl.gen)
			return;
		QJsonObject j = jobj(r.body);
		int wait = 8000;
		if (r.ok()) {
			if (g_rl.has_cursor) {
				for (auto v : j.value("tips").toArray()) {
					QJsonObject o = v.toObject();
					std::string svc = o.value("service").toString().toStdString();
					if (!g_rl.on[svc])
						continue;
					if (svc == "kofi" && !g_rl.kofi_verify.empty() &&
					    o.value("verify").toString().toStdString() != g_rl.kofi_verify) {
						if (!g_rl.told_verify) {
							g_rl.told_verify = true;
							set_status("kofi", "error",
								   "A Ko-fi tip had the wrong verification token, so it was skipped.");
						}
						continue;
					}
					Tip t;
					t.service = QString::fromStdString(svc);
					t.id = jstrq(o.value("id"));
					t.kind = o.value("kind").toString();
					t.name = o.value("name").toString();
					t.msg = o.value("message").toString();
					t.amount = jnum(o.value("amount"));
					t.currency = o.value("currency").toString().toUpper();
					t.gift = o.value("gift").toString();
					dispatch(std::move(t));
				}
			}
			if (j.contains("cursor") && !j.value("cursor").isNull()) {
				g_rl.cursor = j.value("cursor").toVariant().toString();
				g_rl.has_cursor = true;
			}
			if (!g_rl.told_verify)
				rl_status("waiting");
		} else if (r.status && r.status < 500) {
			rl_status("error", j.value("message").toString().isEmpty()
						   ? "sindruid.com refused (" + std::to_string(r.status) + ")."
						   : j.value("message").toString().toStdString());
			wait = 300000;
		} else {
			rl_status("error", "Can't reach sindruid.com right now.");
			wait = 30000;
		}
		rl_again(gen, wait);
	});
}

void rl_stop()
{
	g_rl.gen++;
	g_rl.running = false;
}

void rl_start(const Cfg &c)
{
	rl_stop();
	g_rl.running = true;
	g_rl.key = c.relay_key;
	g_rl.on = c.relay_on;
	g_rl.kofi_verify = c.kofi_verify;
	g_rl.has_cursor = false; // (from now on, not what came while off)
	g_rl.told_verify = false;
	rl_status("connecting");
	rl_tick(g_rl.gen);
}

// ------------------------------------------------------------------ which services run (UI thread)

void check()
{
	if (!g_loaded || g_closed)
		return;
	bool want = has_links();
	Cfg c = cfg_copy();

	bool sl = want && c.sl_on && !c.sl_token.empty();
	if (sl && (!g_sl.running || g_sl.token != c.sl_token))
		sl_start(c.sl_token);
	else if (!sl && g_sl.running)
		sl_stop();
	if (!sl)
		set_status("streamlabs", "off");

	bool se = want && c.se_on && !c.se_token.empty();
	if (se && (!g_se.running || g_se.token != c.se_token))
		se_start(c.se_token);
	else if (!se && g_se.running)
		se_stop();
	if (!se)
		set_status("streamelements", "off");

	std::string pid = participant_of(c.el_participant);
	bool el = want && c.el_on && !pid.empty();
	if (el && (!g_el.running || g_el.participant != pid))
		el_start(pid);
	else if (!el && g_el.running)
		el_stop();
	if (!el)
		set_status("extralife", "off");

	bool any = false;
	for (auto &[k, on] : c.relay_on)
		any = any || on;
	bool rl = want && any && !c.relay_key.empty();
	if (rl && (!g_rl.running || g_rl.key != c.relay_key || g_rl.on != c.relay_on || g_rl.kofi_verify != c.kofi_verify))
		rl_start(c);
	else if (!rl && g_rl.running)
		rl_stop();
	if (!rl)
		for (const char *s : RELAY_SERVICES)
			set_status(s, "off");
}

void sweep()
{
	check();
	if (!has_links() && g_sweep)
		g_sweep->stop();
}

void sweep_soon()
{
	if (!g_sweep) {
		g_sweep = new QTimer(ov::host());
		g_sweep->setInterval(5000);
		QObject::connect(g_sweep, &QTimer::timeout, sweep);
	}
	if (!g_sweep->isActive())
		g_sweep->start();
}

Tip sample(const QString &svc)
{
	static int i = 0;
	static const char *NAMES[] = {"MossGarden", "Inkwell", "paperlantern", "Kurobune", "DryWash"};
	static const char *MSGS[] = {"for the brush font", "gg, that clutch", "coffee's on me", "", "keep it comfy"};
	Tip t;
	t.service = svc;
	t.test = true;
	t.id = "test";
	t.name = NAMES[i % std::size(NAMES)];
	t.msg = MSGS[i % std::size(MSGS)];
	i++;
	t.amount = svc == "throne" ? 24.99 : 5;
	t.currency = "USD";
	if (svc == "throne") {
		t.gift = "Desk plant";
		t.msg = "for the stream setup";
	}
	if (svc == "extralife") {
		t.kind = "charity";
		t.charity = "Extra Life";
		t.amount = 25;
	}
	return t;
}

} // namespace

// ------------------------------------------------------------------ public

QString service_name(const QString &s)
{
	if (s == "streamlabs")
		return "Streamlabs";
	if (s == "streamelements")
		return "StreamElements";
	if (s == "extralife")
		return "Extra Life";
	if (s == "kofi")
		return "Ko-fi";
	if (s == "bmc")
		return "Buy Me a Coffee";
	if (s == "fourthwall")
		return "Fourthwall";
	if (s == "throne")
		return "Throne";
	return s;
}

// What a tip is worth in US dollars, roughly (for minimums). A currency not listed counts as dollars.
double to_usd(double amount, const QString &cur)
{
	static const std::pair<const char *, double> USD_PER[] = {
		{"USD", 1},      {"EUR", 1.08},     {"GBP", 1.27},    {"CAD", 0.73},     {"AUD", 0.66},  {"NZD", 0.6},
		{"CHF", 1.12},   {"JPY", 0.0066},   {"KRW", 0.00073}, {"INR", 0.012},    {"IDR", 0.000063}, {"PHP", 0.017},
		{"THB", 0.028},  {"VND", 0.00004},  {"TWD", 0.031},   {"HKD", 0.128},    {"SGD", 0.74},  {"MYR", 0.21},
		{"BRL", 0.18},   {"MXN", 0.055},    {"ARS", 0.001},   {"CLP", 0.0011},   {"COP", 0.00025}, {"PEN", 0.27},
		{"PLN", 0.25},   {"SEK", 0.095},    {"NOK", 0.093},   {"DKK", 0.145},    {"CZK", 0.043}, {"HUF", 0.0027},
		{"TRY", 0.03},   {"RUB", 0.011},    {"UAH", 0.024},   {"ZAR", 0.054},    {"SAR", 0.27},  {"AED", 0.27},
		{"ILS", 0.27},   {"EGP", 0.02},     {"NGN", 0.00065},
	};
	double rate = 1;
	for (auto &[c, r] : USD_PER)
		if (cur == c)
			rate = r;
	return amount * rate;
}

QString money(double amount, const QString &cur)
{
	QString c = cur.toUpper();
	QString sym = c.isEmpty() || c == "USD"  ? "$"
		      : c == "EUR"                ? QString::fromUtf8("\xE2\x82\xAC")
		      : c == "GBP"                ? QString::fromUtf8("\xC2\xA3")
		      : c == "JPY"                ? QString::fromUtf8("\xC2\xA5")
		      : c == "CAD"                ? "CA$"
		      : c == "AUD"                ? "A$"
		      : c == "BRL"                ? "R$"
						  : QString();
	bool whole = c == "JPY" || c == "KRW" || c == "IDR" || c == "VND" || c == "HUF" || c == "CLP";
	QString n = QLocale().toString(amount, 'f', whole ? 0 : 2);
	return sym.isEmpty() ? n + " " + c : sym + n;
}

void want_tips(const std::shared_ptr<TipLink> &link)
{
	if (!link)
		return;
	std::weak_ptr<TipLink> wl = link;
	ov::on_ui([wl] {
		if (wl.expired() || g_closed)
			return;
		g_links.push_back(wl);
		check();
		sweep_soon();
	});
}

void tips_loaded()
{
	if (g_loaded || g_closed)
		return;
	g_loaded = true;
	check();
}

void tips_exit()
{
	if (g_closed)
		return;
	g_closed = true;
	sl_stop();
	se_stop();
	el_stop();
	rl_stop();
	g_links.clear();
	delete g_sweep; // (before the feed's host() goes, and these timers with it)
	g_sweep = nullptr;
	delete g_sl.ping;
	g_sl.ping = nullptr;
}

std::string page_json()
{
	std::lock_guard<std::mutex> l(g_mu);
	read_locked();
	auto status = [](const char *svc) {
		auto it = g_status.find(svc);
		Status s = it == g_status.end() ? Status() : it->second;
		return ",\"state\":" + st::jstr(s.state) + ",\"error\":" + st::jstr(s.error);
	};
	auto b = [](bool v) { return std::string(v ? "true" : "false"); };
	std::string out = "{\"services\":{";
	out += "\"streamlabs\":{\"on\":" + b(g_cfg.sl_on) + ",\"set\":" + b(!g_cfg.sl_token.empty()) + status("streamlabs") + "}";
	out += ",\"streamelements\":{\"on\":" + b(g_cfg.se_on) + ",\"set\":" + b(!g_cfg.se_token.empty()) +
	       status("streamelements") + "}";
	out += ",\"extralife\":{\"on\":" + b(g_cfg.el_on) + ",\"participant\":" + st::jstr(g_cfg.el_participant) +
	       status("extralife") + "}";
	for (const char *s : RELAY_SERVICES) {
		out += std::string(",\"") + s + "\":{\"on\":" + b(g_cfg.relay_on[s]) + ",\"url\":" +
		       st::jstr(hook_url(g_cfg.relay_key, s)) + status(s);
		if (!strcmp(s, "kofi"))
			out += ",\"verifySet\":" + b(!g_cfg.kofi_verify.empty());
		out += "}";
	}
	return out + "}}";
}

std::string page_patch(const std::string &patch)
{
	QJsonObject p = jobj(patch);
	{
		std::lock_guard<std::mutex> l(g_mu);
		read_locked();
		auto secret = [](const QJsonObject &o, const char *k, std::string &into) {
			if (!o.contains(k))
				return;
			std::string v = st::trim(o.value(k).toString().toStdString());
			if (v == "-")
				into.clear();
			else if (!v.empty() && v.size() <= 4096)
				into = v;
		};
		auto on = [](const QJsonObject &o, bool &into) {
			if (o.contains("on"))
				into = o.value("on").toBool();
		};
		QJsonObject sl = p.value("streamlabs").toObject(), se = p.value("streamelements").toObject(),
			    el = p.value("extralife").toObject();
		on(sl, g_cfg.sl_on);
		secret(sl, "token", g_cfg.sl_token);
		on(se, g_cfg.se_on);
		secret(se, "token", g_cfg.se_token);
		on(el, g_cfg.el_on);
		if (el.contains("participant"))
			g_cfg.el_participant = st::trim(el.value("participant").toString().left(200).toStdString());
		for (const char *s : RELAY_SERVICES) {
			QJsonObject o = p.value(s).toObject();
			if (o.contains("on"))
				g_cfg.relay_on[s] = o.value("on").toBool();
			if (!strcmp(s, "kofi"))
				secret(o, "verify", g_cfg.kofi_verify);
		}
		bool any = false;
		for (auto &[k, v] : g_cfg.relay_on)
			any = any || v;
		if (any && g_cfg.relay_key.empty())
			g_cfg.relay_key = new_key();
		save_locked();
	}
	ov::on_ui([] { check(); });
	return page_json();
}

bool page_test(const std::string &service)
{
	static const QSet<QString> KNOWN = {"streamlabs", "streamelements", "extralife", "kofi", "bmc", "fourthwall", "throne"};
	QString s = QString::fromStdString(service);
	if (!KNOWN.contains(s))
		return false;
	ov::on_ui([s] {
		if (!g_closed)
			dispatch(sample(s));
	});
	return true;
}

std::string page_new_relay()
{
	{
		std::lock_guard<std::mutex> l(g_mu);
		read_locked();
		g_cfg.relay_key = new_key();
		save_locked();
	}
	ov::on_ui([] { check(); });
	return page_json();
}

} // namespace tips
