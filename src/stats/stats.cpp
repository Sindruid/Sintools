// Sintools Stats (see stats.hpp): the numbers, the window on your screen, the settings page's side.
#include "stats.hpp"
#include "internal.hpp"

#include "activity/collect.hpp"
#include "async.hpp"
#include "chat/api.hpp"
#include "feed.hpp"
#include "settings.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"
#include "yt-web.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/platform.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QPainter>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <mutex>
#include <optional>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace stats {
namespace {

qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}

// ------------------------------------------------------------------ what any thread may read

std::mutex g_mu;
Cfg g_cfg;                            // (g_mu)
std::shared_ptr<const QImage> g_pic;  // (g_mu) the panel as the sources draw it
uint64_t g_gen = 1;                   // (g_mu)
std::atomic<bool> g_stream{true};
std::atomic<bool> g_alive{false};

Cfg cfg()
{
	std::lock_guard<std::mutex> l(g_mu);
	return g_cfg;
}

// ------------------------------------------------------------------ the numbers (UI thread)

struct LiveNow {
	bool live = false;
	long long viewers = -1;
	qint64 since = 0;          // ms since the epoch
	long long followers = -1;  // in total (Twitch, Kick)
};

struct Counts {
	double n[STAT_COUNT][PF_COUNT] = {}; // what's counted this stream (FOLLOWS, SUBS, BITS, RAIDS, TIPS, MESSAGES)
	double tips_other = 0;               // tips from other sites (Streamlabs, Ko-fi...): in the total only
	QSet<QString> chatters[PF_COUNT];
	double peak[PF_COUNT] = {}, peak_total = 0;
	qint64 started = 0;   // this stream's counting started
	qint64 last_live = 0; // OBS last streamed (for "30 min or more after")
};

struct Engine {
	LiveNow live[PF_COUNT];
	Counts c;
	bool dirty = false; // c changed since it was saved
	std::unique_ptr<act::Collector> col;
	std::unique_ptr<cp::Api> tw_api;
	QString tw_id; // the signed-in Twitch channel's id
	QTimer *tick = nullptr, *poll = nullptr;
	int polls = 0;
	bool busy[PF_COUNT] = {};
	bool streaming = false;
	QString key; // what's drawn now (paint_key)
	int sources = 0;
	qint64 sources_at = 0, page_at = 0; // when the sources were last counted; the page last asked
	bool loaded = false;
};
Engine *E = nullptr;
int g_chatters_before[PF_COUNT] = {}; // chatters counted before a restart (their names aren't kept)

void redraw(bool force = false);
void apply_window();

// set up: signed in, or a channel to look at
bool known(int pf)
{
	si::Service &sv = si::Service::get();
	if (pf == TW)
		return sv.signed_in(si::TWITCH);
	if (pf == KK)
		return !ov::channel_of("", "kick").isEmpty();
	return sv.signed_in(si::YOUTUBE);
}

Snap snap_now()
{
	Snap s;
	const Cfg c = cfg();
	if (!E)
		return s;
	const qint64 now = now_ms();
	for (int p = 0; p < PF_COUNT; p++) {
		s.known[p] = known(p);
		const LiveNow &L = E->live[p];
		s.live[p] = s.known[p] && L.live;
		s.v[VIEWERS][p] = s.live[p] ? (double)std::max(0LL, L.viewers) : -1;
		s.v[PEAK][p] = E->c.peak[p] > 0 ? E->c.peak[p] : s.v[VIEWERS][p];
		s.v[UPTIME][p] = s.live[p] && L.since > 0 ? (now - L.since) / 1000.0 : -1;
		s.v[FOLLOWERS][p] = STATS[FOLLOWERS].pf[p] ? (double)L.followers : -1;
		for (int st : {FOLLOWS, SUBS, BITS, RAIDS, TIPS, MESSAGES})
			s.v[st][p] = STATS[st].pf[p] ? E->c.n[st][p] : -1;
		s.v[CHATTERS][p] = (double)(E->c.chatters[p].size() + g_chatters_before[p]);
	}
	// all added up, over the platforms it shows
	for (int i = 0; i < STAT_COUNT; i++) {
		double t = -1;
		for (int p = 0; p < PF_COUNT; p++) {
			if (!c.pf_on[p] || !s.known[p] || s.v[i][p] < 0)
				continue;
			t = i == UPTIME ? std::max(t, s.v[i][p]) : std::max(0.0, t) + s.v[i][p];
		}
		s.total[i] = t;
	}
	if (c.pf_on[TW] || c.pf_on[KK] || c.pf_on[YT])
		s.total[TIPS] = std::max(0.0, s.total[TIPS]) + E->c.tips_other;
	s.total[PEAK] = std::max(E->c.peak_total, std::max(0.0, s.total[VIEWERS]));
	if (!s.any_live()) {
		s.total[VIEWERS] = -1;
		if (E->c.peak_total <= 0)
			s.total[PEAK] = -1;
	}
	return s;
}

// ---- counting what happens

void reset_counts()
{
	if (!E)
		return;
	qint64 last = E->c.last_live;
	E->c = Counts();
	for (int &n : g_chatters_before)
		n = 0;
	E->c.started = now_ms();
	E->c.last_live = last;
	E->dirty = true;
	redraw(true);
}

int pf_of(const QString &p)
{
	return p == "twitch" ? TW : p == "kick" ? KK : p == "youtube" ? YT : -1;
}

void on_ev(const act::Ev &e)
{
	if (!E || e.test)
		return;
	const int p = pf_of(e.platform);
	const QString &k = e.kind;
	auto add = [&](int stat, double v) {
		if (p >= 0 && STATS[stat].pf[p]) {
			E->c.n[stat][p] += v;
			E->dirty = true;
		}
	};
	if (k == "follow") {
		add(FOLLOWS, 1);
		if (p >= 0 && p != YT && E->live[p].followers >= 0)
			E->live[p].followers++; // (until the next total comes)
	} else if (k == "sub" || k == "resub" || k == "gift" || k == "member" || k == "milestone") {
		add(SUBS, 1);
	} else if (k == "bomb" || k == "gifting") {
		add(SUBS, (double)std::max(1LL, e.n));
	} else if (k == "bits" || k == "kicks") {
		add(BITS, (double)e.n);
	} else if (k == "raid" || k == "host") {
		add(RAIDS, (double)std::max(0LL, e.n));
	} else if (k == "superchat" || k == "sticker") {
		add(TIPS, (double)std::max(0LL, e.n));
	} else if (k == "tip" && e.platform == "tips") {
		E->c.tips_other += (double)std::max(0LL, e.n);
		E->dirty = true;
	}
	redraw();
}

void on_chat(const QString &platform, const QString &login)
{
	const int p = pf_of(platform);
	if (!E || p < 0)
		return;
	E->c.n[MESSAGES][p] += 1;
	if (!login.isEmpty() && E->c.chatters[p].size() < 200000)
		E->c.chatters[p].insert(login);
	E->dirty = true;
	// (redrawn by the next tick: a busy chat doesn't draw it again for every message)
}

void apply_collector()
{
	if (!E)
		return;
	act::Cfg c = act::default_cfg();
	c.twitch = c.kick = c.youtube = true;
	c.twitch_channel.clear();
	c.kick_channel.clear();
	for (auto &[id, kc] : c.kinds)
		kc.show = true; // (Kick's follows and other sites' tips are asked for only when shown)
	if (!E->col) {
		E->col = std::make_unique<act::Collector>();
		E->col->on_event = [](act::Ev e) { on_ev(e); };
		E->col->on_chat = [](const QString &p, const QString &l) { on_chat(p, l); };
	}
	E->col->apply(c);
}

// ---- saving the counts (stats-state.json), so a restart mid-stream keeps them

std::string state_path()
{
	return st::config_path("stats-state.json");
}

void save_counts()
{
	if (!E || !E->dirty)
		return;
	E->dirty = false;
	QJsonObject o;
	QJsonArray n;
	for (int i = 0; i < STAT_COUNT; i++)
		for (int p = 0; p < PF_COUNT; p++)
			n.append(E->c.n[i][p]);
	o["n"] = n;
	o["tipsOther"] = E->c.tips_other;
	QJsonArray ch, pk;
	for (int p = 0; p < PF_COUNT; p++) {
		ch.append((int)E->c.chatters[p].size() + g_chatters_before[p]);
		pk.append(E->c.peak[p]);
	}
	o["chatters"] = ch; // (how many: the names aren't kept)
	o["peak"] = pk;
	o["peakTotal"] = E->c.peak_total;
	o["started"] = (double)E->c.started;
	o["lastLive"] = (double)E->c.last_live;
	QFile f(QString::fromStdString(state_path()));
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void load_counts()
{
	QFile f(QString::fromStdString(state_path()));
	if (!E || !f.open(QIODevice::ReadOnly))
		return;
	QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	QJsonArray n = o.value("n").toArray();
	if (n.size() == STAT_COUNT * PF_COUNT)
		for (int i = 0; i < STAT_COUNT; i++)
			for (int p = 0; p < PF_COUNT; p++)
				E->c.n[i][p] = std::max(0.0, n.at(i * PF_COUNT + p).toDouble());
	E->c.tips_other = std::max(0.0, o.value("tipsOther").toDouble());
	for (int p = 0; p < PF_COUNT; p++) {
		E->c.peak[p] = o.value("peak").toArray().at(p).toDouble();
		g_chatters_before[p] = o.value("chatters").toArray().at(p).toInt();
	}
	E->c.peak_total = o.value("peakTotal").toDouble();
	E->c.started = (qint64)o.value("started").toDouble();
	E->c.last_live = (qint64)o.value("lastLive").toDouble();
}

// ---- asking the platforms

qint64 iso_ms(QString t)
{
	if (t.isEmpty())
		return 0;
	if (!t.contains('T'))
		t.replace(' ', 'T');
	if (!t.endsWith('Z') && !QRegularExpression("[+-]\\d\\d:?\\d\\d$").match(t).hasMatch())
		t += 'Z'; // (kick.com's times are UTC, without saying so)
	QDateTime d = QDateTime::fromString(t, Qt::ISODate);
	return d.isValid() ? d.toMSecsSinceEpoch() : 0;
}

void took_viewers()
{
	if (!E)
		return;
	double sum = 0;
	for (int p = 0; p < PF_COUNT; p++)
		if (E->live[p].live && E->live[p].viewers >= 0) {
			E->c.peak[p] = std::max(E->c.peak[p], (double)E->live[p].viewers);
			sum += (double)E->live[p].viewers;
		}
	if (sum > E->c.peak_total) {
		E->c.peak_total = sum;
		E->dirty = true;
	}
	redraw();
}

void poll_twitch(bool followers)
{
	if (!E || E->busy[TW] || !known(TW))
		return;
	if (!E->tw_api)
		E->tw_api = std::make_unique<cp::Api>(cp::TW, true);
	E->busy[TW] = true;
	auto ask = [followers] {
		const QString id = E->tw_id;
		E->tw_api->call("GET", "streams?user_id=" + id, [](cp::Answer a) {
			if (!E)
				return;
			E->busy[TW] = false;
			if (!a.ok())
				return;
			QJsonObject s = a.json.value("data").toArray().at(0).toObject();
			LiveNow &L = E->live[TW];
			L.live = !s.isEmpty();
			L.viewers = L.live ? s.value("viewer_count").toInt() : -1;
			L.since = L.live ? iso_ms(s.value("started_at").toString()) : 0;
			took_viewers();
		});
		if (followers)
			E->tw_api->call("GET", "channels/followers?first=1&broadcaster_id=" + id, [](cp::Answer a) {
				if (E && a.ok() && a.json.contains("total")) {
					E->live[TW].followers = (long long)a.json.value("total").toDouble();
					redraw();
				}
			});
	};
	if (!E->tw_id.isEmpty()) {
		ask();
		return;
	}
	E->tw_api->who([ask](const cp::Me *me) {
		if (!E)
			return;
		if (!me || me->id.isEmpty()) {
			E->busy[TW] = false;
			return;
		}
		E->tw_id = me->id;
		ask();
	});
}

void poll_kick()
{
	if (!E || E->busy[KK])
		return;
	QString slug = ov::channel_of("", "kick");
	if (slug.isEmpty())
		return;
	E->busy[KK] = true;
	cp::get("https://kick.com/api/v2/channels/" + QUrl::toPercentEncoding(slug).toStdString(), [](st::HttpResult r) {
		if (!E)
			return;
		E->busy[KK] = false;
		if (!r.ok())
			return;
		QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(r.body)).object();
		if (o.isEmpty())
			return;
		LiveNow &L = E->live[KK];
		QJsonObject ls = o.value("livestream").toObject();
		L.live = !ls.isEmpty() && ls.value("is_live").toBool(true);
		L.viewers = L.live ? ls.value("viewer_count").toInt() : -1;
		QString t = ls.value("start_time").toString();
		if (t.isEmpty())
			t = ls.value("created_at").toString();
		L.since = L.live ? iso_ms(t) : 0;
		QJsonValue f = o.contains("followers_count") ? o.value("followers_count") : o.value("followersCount");
		if (f.isDouble())
			L.followers = (long long)f.toDouble();
		took_viewers();
	});
}

void poll_youtube()
{
	if (!E || E->busy[YT] || !known(YT))
		return;
	std::string login = si::Service::get().login(si::YOUTUBE).toStdString();
	E->busy[YT] = true;
	cp::run_bg(cp::Pool::Api, [login] {
		std::string video, why;
		long long viewers = -1, started = 0;
		ytweb::Live l = ytweb::find_live(login, &video, &why, &viewers, &started);
		cp::post_ui([l, viewers, started] {
			if (!E)
				return;
			E->busy[YT] = false;
			if (l == ytweb::Live::Failed)
				return; // (keeps what it had)
			LiveNow &L = E->live[YT];
			L.live = l == ytweb::Live::Yes;
			L.viewers = L.live ? std::max(0LL, viewers) : -1;
			L.since = L.live ? (qint64)started : 0;
			took_viewers();
		});
	});
}

// in use: a source shows it on stream, it's on your screen, or the settings page looks at it
bool in_use()
{
	if (!E)
		return false;
	const Cfg c = cfg();
	const qint64 now = now_ms();
	if (now - E->sources_at > 5000) {
		E->sources_at = now;
		E->sources = source_count();
	}
	return (c.stream && E->sources > 0) || c.screen || now - E->page_at < 120000;
}

void poll_all()
{
	if (!E || !in_use())
		return;
	const bool followers = E->polls++ % 10 == 0; // (about every 5 min while streaming)
	poll_twitch(followers);
	poll_kick();
	poll_youtube();
	if (E->streaming) {
		E->c.last_live = now_ms();
		E->dirty = true;
	}
	save_counts();
}

void set_poll_rate()
{
	if (E && E->poll)
		E->poll->setInterval(E->streaming ? 30000 : 120000);
}

// ------------------------------------------------------------------ the window on your screen (UI thread)

std::string g_capture = "off"; // on | failed | off
unsigned long g_capture_err = 0;

// A plain Windows window (not Qt's: a Qt see-through window is drawn with UpdateLayeredWindow, which
// Windows 10 won't leave out of captures). Layered with one alpha for it all, see-through per pixel
// by DWM, the pixels premultiplied and put on with BitBlt (as mirror.cpp's).
class Win {
public:
	Win()
	{
		static const wchar_t *cls = register_class();
		hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, cls,
				       L"Sintools: stream stats", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, module(), nullptr);
		if (!hwnd)
			return;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)this);
		SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
		MARGINS m = {-1, -1, -1, -1};
		DwmExtendFrameIntoClientArea(hwnd, &m);
	}
	~Win()
	{
		if (hwnd) {
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			DestroyWindow(hwnd);
		}
		free_dib();
	}
	Win(const Win &) = delete;
	Win &operator=(const Win &) = delete;

	bool visible() const { return hwnd && IsWindowVisible(hwnd); }
	void hide()
	{
		if (visible())
			ShowWindow(hwnd, SW_HIDE);
	}

	// shows `img` at (x, y) (physical px); moving: grabbable, with a frame
	void show(const QImage &img0, int x, int y, int opacity, bool hide_capture, bool moving)
	{
		if (!hwnd)
			return;
		QImage img = img0;
		if (moving) { // a frame and a hint around it, so there's something to grab
			const int m = 6;
			QImage f(img.width() + 2 * m, std::max(img.height(), 40) + 2 * m, QImage::Format_ARGB32_Premultiplied);
			f.fill(Qt::transparent);
			QPainter g(&f);
			g.setRenderHint(QPainter::Antialiasing);
			g.fillRect(f.rect(), QColor(0, 0, 0, 90));
			g.drawImage(m, m, img);
			QPen pen(QColor("#e24b1a"), 2, Qt::DashLine);
			g.setPen(pen);
			g.drawRect(QRectF(1, 1, f.width() - 2, f.height() - 2));
			g.end();
			img = f;
			x -= m;
			y -= m;
		}
		if (img.isNull()) {
			hide();
			return;
		}
		set_style(moving);
		SetLayeredWindowAttributes(hwnd, 0, (BYTE)std::clamp(opacity * 255 / 100, 26, 255), LWA_ALPHA);
		const bool was = visible();
		if (!was || hide_capture != excluded) {
			// left out of captures before anything of it is shown
			if (!affinity(hide_capture)) {
				if (hide_capture) {
					fail();
					hide();
					return;
				}
			}
		}
		if (img.size() != dsz && !make_dib(img.size()))
			return;
		put(img);
		SetWindowPos(hwnd, HWND_TOPMOST, x, y, img.width(), img.height(), SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		if (!was) {
			ShowWindow(hwnd, SW_SHOWNOACTIVATE);
			if (hide_capture && !affinity(true)) {
				hide();
				fail();
				return;
			}
		}
		g_capture = hide_capture ? "on" : "off";
		InvalidateRect(hwnd, nullptr, FALSE);
	}

	QPoint pos() const
	{
		RECT r{};
		GetWindowRect(hwnd, &r);
		return {r.left, r.top};
	}

	std::function<void(QPoint)> on_moved; // dragged to here (its top-left, physical px)
	std::function<void()> on_lock;        // double-clicked while moving

private:
	static HINSTANCE module()
	{
		HMODULE m = nullptr;
		GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				   (LPCWSTR)(void *)&Win::module, &m);
		return m;
	}
	static const wchar_t *register_class()
	{
		WNDCLASSEXW wc = {sizeof(wc)};
		wc.lpfnWndProc = proc;
		wc.hInstance = module();
		wc.hCursor = LoadCursor(nullptr, IDC_SIZEALL);
		wc.lpszClassName = L"SintoolsStats";
		RegisterClassExW(&wc);
		return L"SintoolsStats";
	}
	static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
	{
		auto *self = reinterpret_cast<Win *>(GetWindowLongPtrW(h, GWLP_USERDATA));
		switch (m) {
		case WM_PAINT: {
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(h, &ps);
			if (self && self->dib) {
				HDC mdc = CreateCompatibleDC(dc);
				HGDIOBJ old = SelectObject(mdc, self->dib);
				const RECT &r = ps.rcPaint;
				BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, mdc, r.left, r.top, SRCCOPY);
				SelectObject(mdc, old);
				DeleteDC(mdc);
			}
			EndPaint(h, &ps);
			return 0;
		}
		case WM_ERASEBKGND:
			return 1;
		case WM_MOUSEACTIVATE:
			return MA_NOACTIVATE;
		case WM_NCHITTEST: // (moving: the whole window drags it; else clicks go through)
			return self && self->moving ? HTCAPTION : HTTRANSPARENT;
		case WM_EXITSIZEMOVE:
			if (self && self->on_moved)
				self->on_moved(self->pos());
			return 0;
		case WM_NCLBUTTONDBLCLK:
			if (self && self->moving && self->on_lock)
				self->on_lock();
			return 0;
		case WM_CLOSE:
		case WM_DPICHANGED:
			return 0;
		default:
			return DefWindowProcW(h, m, w, l);
		}
	}

	void set_style(bool move)
	{
		if (move == moving)
			return;
		moving = move;
		LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
		ex = move ? (ex & ~WS_EX_TRANSPARENT) : (ex | WS_EX_TRANSPARENT);
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
		SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}

	bool affinity(bool hide_it)
	{
		const DWORD want = hide_it ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE;
		DWORD cur = 0;
		if (GetWindowDisplayAffinity(hwnd, &cur) && cur == want) {
			excluded = hide_it;
			return true;
		}
		if (SetWindowDisplayAffinity(hwnd, want)) {
			excluded = hide_it;
			return true;
		}
		last_err = GetLastError();
		return false;
	}

	void fail()
	{
		if (g_capture != "failed")
			st::warn("stream stats: Windows wouldn't leave the window out of captures (error %lu), so it stays hidden",
				 last_err);
		g_capture = "failed";
		g_capture_err = last_err;
	}

	bool make_dib(QSize sz)
	{
		free_dib();
		BITMAPINFO bi = {};
		bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bi.bmiHeader.biWidth = sz.width();
		bi.bmiHeader.biHeight = -sz.height();
		bi.bmiHeader.biPlanes = 1;
		bi.bmiHeader.biBitCount = 32;
		bi.bmiHeader.biCompression = BI_RGB;
		dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void **)&bits, nullptr, 0);
		if (!dib) {
			bits = nullptr;
			return false;
		}
		dsz = sz;
		return true;
	}
	void free_dib()
	{
		if (dib)
			DeleteObject(dib);
		dib = nullptr;
		bits = nullptr;
		dsz = QSize();
	}
	void put(const QImage &img0)
	{
		if (!bits)
			return;
		const QImage img = img0.format() == QImage::Format_ARGB32_Premultiplied
					   ? img0
					   : img0.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		GdiFlush();
		for (int y = 0; y < dsz.height() && y < img.height(); y++)
			memcpy(bits + (size_t)y * dsz.width(), img.constScanLine(y), (size_t)std::min(dsz.width(), img.width()) * 4);
	}

	HWND hwnd = nullptr;
	HBITMAP dib = nullptr;
	uint32_t *bits = nullptr;
	QSize dsz;
	DWORD last_err = 0;
	bool moving = false;
	bool excluded = false;
};

Win *g_win = nullptr;
bool g_moving = false;
obs_hotkey_id g_hk_toggle = OBS_INVALID_HOTKEY_ID, g_hk_move = OBS_INVALID_HOTKEY_ID;
QJsonArray g_hk_saved[2]; // (the hotkeys' bindings as stats.json had them, until they're registered)

double screen_scale()
{
	QScreen *s = QGuiApplication::primaryScreen();
	return s ? s->devicePixelRatio() : 1.0;
}

void save_cfg();

void apply_window()
{
	if (!E || !E->loaded)
		return;
	const Cfg c = cfg();
	if (!c.screen) {
		delete g_win;
		g_win = nullptr;
		g_moving = false;
		g_capture = "off";
		return;
	}
	const Snap s = c.test || (!snap_now().any_live() && g_moving) ? demo_snap() : snap_now();
	Cfg dc = c;
	if (g_moving)
		dc.offline = "show"; // (something to grab while it's placed)
	QImage img = paint(dc, s, c.win_scale / 100.0 * screen_scale());
	if (img.isNull() && !g_moving) {
		if (g_win)
			g_win->hide();
		return;
	}
	if (img.isNull())
		img = paint(dc, demo_snap(), c.win_scale / 100.0 * screen_scale());
	if (!g_win) {
		g_win = new Win();
		g_win->on_moved = [](QPoint p) {
			{
				std::lock_guard<std::mutex> l(g_mu);
				g_cfg.win_x = p.x() + (g_moving ? 6 : 0);
				g_cfg.win_y = p.y() + (g_moving ? 6 : 0);
			}
			save_cfg();
		};
		g_win->on_lock = [] {
			g_moving = false;
			{
				std::lock_guard<std::mutex> l(g_mu);
				g_cfg.win_locked = true;
			}
			save_cfg();
			apply_window();
		};
	}
	int x = c.win_x, y = c.win_y;
	if (x == -1 && y == -1) { // first time: the main screen's top right
		QScreen *sc = QGuiApplication::primaryScreen();
		const double dpr = sc ? sc->devicePixelRatio() : 1.0;
		QRect geo = sc ? sc->geometry() : QRect(0, 0, 1920, 1080);
		x = geo.x() + (int)std::lround(geo.width() * dpr) - img.width() - 40;
		y = geo.y() + 40;
	}
	g_win->show(img, x, y, c.win_opacity, c.win_hide_capture, g_moving);
}

// ------------------------------------------------------------------ drawing it again

void redraw(bool force)
{
	if (!E)
		return;
	const Cfg c = cfg();
	const Snap real = snap_now();
	const Snap s = c.test ? demo_snap() : real;
	const QString key = paint_key(c, s);
	if (!force && key == E->key)
		return;
	E->key = key;
	auto img = std::make_shared<QImage>(paint(c, s));
	{
		std::lock_guard<std::mutex> l(g_mu);
		g_pic = img->isNull() ? nullptr : img;
		g_gen++;
	}
	apply_window();
}

// ------------------------------------------------------------------ settings (stats.json)

std::string cfg_path()
{
	return st::config_path("stats.json");
}

void save_cfg()
{
	QJsonObject o = cfg().to_json();
	QJsonArray hk[2];
	obs_hotkey_id ids[2] = {g_hk_toggle, g_hk_move};
	for (int i = 0; i < 2; i++) {
		if (ids[i] == OBS_INVALID_HOTKEY_ID) {
			hk[i] = g_hk_saved[i];
			continue;
		}
		obs_data_array_t *a = obs_hotkey_save(ids[i]);
		st::Data d = st::data_new();
		obs_data_set_array(d.get(), "a", a);
		obs_data_array_release(a);
		hk[i] = QJsonDocument::fromJson(obs_data_get_json(d.get())).object().value("a").toArray();
	}
	o["hotkeyToggle"] = hk[0];
	o["hotkeyMove"] = hk[1];
	QFile f(QString::fromStdString(cfg_path()));
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
}

void load_cfg()
{
	QFile f(QString::fromStdString(cfg_path()));
	if (!f.open(QIODevice::ReadOnly))
		return;
	QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	std::lock_guard<std::mutex> l(g_mu);
	g_cfg.read(o);
	g_hk_saved[0] = o.value("hotkeyToggle").toArray();
	g_hk_saved[1] = o.value("hotkeyMove").toArray();
	g_stream = g_cfg.stream;
}

void load_hotkey(obs_hotkey_id id, const QJsonArray &a)
{
	if (a.isEmpty())
		return;
	QJsonObject w{{"a", a}};
	st::Data d = st::data_json(QJsonDocument(w).toJson(QJsonDocument::Compact).toStdString());
	if (!d)
		return;
	obs_data_array_t *arr = obs_data_get_array(d.get(), "a");
	obs_hotkey_load(id, arr);
	obs_data_array_release(arr);
}

// ------------------------------------------------------------------ the settings page (UI thread)

template<typename F> std::optional<std::string> on_ui_wait(F fn)
{
	if (obs_in_task_thread(OBS_TASK_UI))
		return fn();
	auto pr = std::make_shared<std::promise<std::string>>();
	auto fut = pr->get_future();
	auto *heap = new std::function<void()>([pr, fn] { pr->set_value(fn()); });
	obs_queue_task(
		OBS_TASK_UI,
		[](void *p) {
			std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()> *>(p));
			(*f)();
		},
		heap, false);
	try {
		if (fut.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
			return std::nullopt;
		return fut.get();
	} catch (...) {
		return std::nullopt;
	}
}

std::string page_json_ui()
{
	if (E)
		E->page_at = now_ms();
	const Snap s = snap_now();
	QJsonObject o;
	o["cfg"] = cfg().to_json();
	QJsonObject pf;
	for (int p = 0; p < PF_COUNT; p++) {
		QJsonObject x;
		x["known"] = s.known[p];
		x["live"] = s.live[p];
		if (s.live[p])
			x["viewers"] = s.v[VIEWERS][p];
		pf[PF_IDS[p]] = x;
	}
	o["platforms"] = pf;
	o["sources"] = E ? (E->sources = source_count(), E->sources) : 0;
	o["capture"] = QString::fromStdString(g_capture);
	o["captureError"] = (double)g_capture_err;
	o["moving"] = g_moving;
	o["showing"] = g_win && g_win->visible();
	o["streaming"] = E && E->streaming;
	o["since"] = E ? (double)E->c.started : 0.0;
	QJsonArray st;
	for (const StatInfo &i : STATS) {
		QJsonArray pfs;
		for (int p = 0; p < PF_COUNT; p++)
			if (i.pf[p])
				pfs.append(PF_IDS[p]);
		st.append(QJsonObject{{"id", i.id}, {"label", i.label}, {"platforms", pfs}});
	}
	o["stats"] = st;
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

// a Sintools Stats source in the scene you're on
std::string add_to_scene()
{
	obs_source_t *scene_src = obs_frontend_preview_program_mode_active() ? obs_frontend_get_current_preview_scene()
								       : obs_frontend_get_current_scene();
	if (!scene_src)
		return "No active scene to add the source to.";
	obs_scene_t *scene = obs_scene_from_source(scene_src);
	std::string out;
	// one already in this scene: nothing to do
	bool there = false;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *it, void *p) {
			const char *id = obs_source_get_unversioned_id(obs_sceneitem_get_source(it));
			if (id && strcmp(id, "sintools_stats") == 0)
				*static_cast<bool *>(p) = true;
			return !*static_cast<bool *>(p);
		},
		&there);
	if (there) {
		obs_source_release(scene_src);
		return "Sintools Stats is already in this scene.";
	}
	// the one you have elsewhere (the same source in each scene), else a new one
	obs_source_t *src = obs_get_source_by_name("Stream stats");
	if (src && strcmp(obs_source_get_unversioned_id(src), "sintools_stats") != 0) {
		obs_source_release(src);
		src = nullptr;
	}
	if (!src) {
		std::string name = "Stream stats";
		for (int i = 2; obs_source_t *x = obs_get_source_by_name(name.c_str()); i++) {
			obs_source_release(x);
			name = "Stream stats " + std::to_string(i);
		}
		src = obs_source_create("sintools_stats", name.c_str(), nullptr, nullptr);
	}
	if (!src) {
		obs_source_release(scene_src);
		return "Failed to create Sintools Stats source.";
	}
	obs_sceneitem_t *item = obs_scene_add(scene, src);
	if (item) {
		obs_video_info ovi;
		const uint32_t w = obs_source_get_width(src);
		if (obs_get_video_info(&ovi)) {
			vec2 pos;
			vec2_set(&pos, (float)std::max<int>(0, (int)ovi.base_width - (int)w - 40), 40.f);
			obs_sceneitem_set_pos(item, &pos);
		}
	} else {
		out = "Failed to add Sintools Stats to the scene.";
	}
	obs_source_release(src);
	obs_source_release(scene_src);
	if (E)
		E->sources_at = 0;
	{
		std::lock_guard<std::mutex> l(g_mu);
		g_cfg.stream = true;
	}
	g_stream = true;
	save_cfg();
	return out;
}

std::string page_do_ui(const std::string &what)
{
	std::string err;
	if (what == "add") {
		err = add_to_scene();
		if (err == "It's in this scene already.")
			return "{\"ok\":true,\"note\":" + st::jstr(err) + ",\"stats\":" + page_json_ui() + "}";
	} else if (what == "reset") {
		reset_counts();
	} else if (what == "move" || what == "lock") {
		const bool move = what == "move";
		{
			std::lock_guard<std::mutex> l(g_mu);
			if (move)
				g_cfg.screen = true;
			g_cfg.win_locked = !move;
		}
		g_moving = move;
		save_cfg();
		apply_window();
	} else if (what == "center") {
		{
			std::lock_guard<std::mutex> l(g_mu);
			g_cfg.win_x = g_cfg.win_y = -1;
		}
		save_cfg();
		apply_window();
	} else if (what == "defaults") {
		{
			std::lock_guard<std::mutex> l(g_mu);
			Cfg d;
			d.stream = g_cfg.stream;
			d.screen = g_cfg.screen;
			d.stats = g_cfg.stats;
			d.win_x = g_cfg.win_x;
			d.win_y = g_cfg.win_y;
			g_cfg = d;
		}
		save_cfg();
		redraw(true);
	} else {
		return "{\"error\":\"unknown\"}";
	}
	if (!err.empty())
		return "{\"error\":" + st::jstr(err) + "}";
	return "{\"ok\":true,\"stats\":" + page_json_ui() + "}";
}

std::string page_patch_ui(const std::string &json)
{
	QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
	if (o.isEmpty())
		return page_json_ui();
	{
		std::lock_guard<std::mutex> l(g_mu);
		g_cfg.read(o);
		g_stream = g_cfg.stream;
		if (o.contains("winLocked") && g_cfg.win_locked)
			g_moving = false;
	}
	save_cfg();
	redraw(true);
	return page_json_ui();
}

std::string preview_ui()
{
	if (E)
		E->page_at = now_ms();
	const Cfg c = cfg();
	const Snap real = snap_now();
	Cfg pc = c;
	pc.offline = "show";
	QImage img = paint(pc, c.test || !real.any_live() ? demo_snap() : real);
	if (img.isNull())
		return "";
	QByteArray png;
	QBuffer buf(&png);
	buf.open(QIODevice::WriteOnly);
	if (!img.save(&buf, "PNG", 1))
		return "";
	return png.toStdString();
}

void on_toggle(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	obs_queue_task(
		OBS_TASK_UI,
		[](void *) {
			if (!g_alive)
				return;
			{
				std::lock_guard<std::mutex> l(g_mu);
				g_cfg.screen = !g_cfg.screen;
			}
			save_cfg();
			apply_window();
		},
		nullptr, false);
}

void on_move(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	obs_queue_task(
		OBS_TASK_UI, [](void *) { if (g_alive) page_do_ui(g_moving ? "lock" : "move"); }, nullptr, false);
}

} // namespace

// ------------------------------------------------------------------ the plugin's side

void load()
{
	g_alive = true;
	load_cfg();
	register_source();
	g_hk_toggle = obs_hotkey_register_frontend("sintools.stats.toggle", "Sintools: show or hide Stream Stats on your screen",
						   on_toggle, nullptr);
	g_hk_move = obs_hotkey_register_frontend("sintools.stats.move", "Sintools: move Stream Stats on your screen (again: lock)",
						 on_move, nullptr);
	load_hotkey(g_hk_toggle, g_hk_saved[0]);
	load_hotkey(g_hk_move, g_hk_saved[1]);
}

void loaded()
{
	if (E)
		return;
	E = new Engine();
	E->loaded = true;
	E->streaming = obs_frontend_streaming_active();
	load_counts();
	if (!E->c.started)
		E->c.started = now_ms();
	apply_collector();
	E->tick = new QTimer(ov::host());
	E->tick->setInterval(1000);
	QObject::connect(E->tick, &QTimer::timeout, [] { redraw(); });
	E->tick->start();
	E->poll = new QTimer(ov::host());
	QObject::connect(E->poll, &QTimer::timeout, [] { poll_all(); });
	set_poll_rate();
	E->poll->start();
	QTimer::singleShot(1500, ov::host(), [] { poll_all(); });
	redraw(true);
}

void account_changed()
{
	if (!E)
		return;
	E->tw_api.reset();
	E->tw_id.clear();
	E->polls = 0;
	apply_collector();
	QTimer::singleShot(1500, ov::host(), [] { poll_all(); });
}

void stream_started()
{
	if (!E)
		return;
	E->streaming = true;
	if (now_ms() - E->c.last_live > 30 * 60000LL)
		reset_counts(); // (a new stream: 30 min or more since the last one)
	E->c.last_live = now_ms();
	E->dirty = true;
	set_poll_rate();
	QTimer::singleShot(20000, ov::host(), [] { poll_all(); }); // (the platforms take a moment to say it's live)
}

void stream_stopped()
{
	if (!E)
		return;
	E->streaming = false;
	E->c.last_live = now_ms();
	E->dirty = true;
	save_counts();
	set_poll_rate();
}

void exit()
{
	g_alive = false;
	if (E) {
		save_counts();
		delete E->tick;
		delete E->poll;
		E->col.reset();
		E->tw_api.reset();
		delete E;
		E = nullptr;
	}
	delete g_win;
	g_win = nullptr;
	save_cfg();
	{
		std::lock_guard<std::mutex> l(g_mu);
		g_pic = nullptr;
		g_gen++;
	}
}

void unload()
{
	if (g_hk_toggle != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hk_toggle);
	if (g_hk_move != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(g_hk_move);
	g_hk_toggle = g_hk_move = OBS_INVALID_HOTKEY_ID;
}

std::shared_ptr<const QImage> picture(uint64_t *gen)
{
	std::lock_guard<std::mutex> l(g_mu);
	if (gen)
		*gen = g_gen;
	return g_pic;
}

bool on_stream()
{
	return g_stream;
}

std::string page_json()
{
	if (!g_alive)
		return "{}";
	auto r = on_ui_wait([] { return page_json_ui(); });
	return r ? *r : "{}";
}

std::string page_patch(const std::string &json)
{
	if (!g_alive)
		return "{}";
	auto r = on_ui_wait([json] { return page_patch_ui(json); });
	return r ? *r : "{}";
}

std::string page_do(const std::string &what)
{
	if (!g_alive)
		return "{\"error\":\"OBS is closing\"}";
	auto r = on_ui_wait([what] { return page_do_ui(what); });
	return r ? *r : "{\"error\":\"OBS is busy\"}";
}

std::string preview_png()
{
	if (!g_alive)
		return "";
	auto r = on_ui_wait([] { return preview_ui(); });
	return r ? *r : "";
}

} // namespace stats
