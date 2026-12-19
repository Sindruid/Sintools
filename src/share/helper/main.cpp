// sintools-share.exe: the Share window's own process (see ../proto.hpp and ../share.hpp).
//
//   sintools-share.exe --map <name> --parent <OBS's pid>
//
// A window that shows what Sintools draws for it, and plays the share's sound to the device it's
// told. Discord (or any app that shares one window) takes this process's sound with the window, so
// nothing else OBS plays goes with it. It closes when OBS does, or when Sintools says so.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>

#include "../proto.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <thread>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

template<typename T> void rel(T *&p)
{
	if (p) {
		p->Release();
		p = nullptr;
	}
}

share::Shared *g_sh = nullptr;
share::Config g_cfg = {};
uint32_t g_cfg_seen = 0;
HWND g_hwnd = nullptr;
std::atomic<bool> g_quit{false};

std::wstring wide(const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
	std::wstring w(n > 0 ? n - 1 : 0, L'\0');
	if (n > 1)
		MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
	return w;
}

// a consistent copy of Sintools' settings (seqlock); false if it's being written right now
bool read_cfg(share::Config &out, uint32_t &seq)
{
	for (int i = 0; i < 50; i++) {
		uint32_t a = g_sh->cfg_seq.load(std::memory_order_acquire);
		if (a & 1) {
			Sleep(0);
			continue;
		}
		share::Config c;
		memcpy(&c, (const void *)&g_sh->cfg, sizeof c);
		std::atomic_thread_fence(std::memory_order_acquire);
		if (g_sh->cfg_seq.load(std::memory_order_relaxed) == a) {
			c.title[sizeof c.title - 1] = 0;
			c.device[sizeof c.device - 1] = 0;
			out = c;
			seq = a;
			return true;
		}
	}
	return false;
}

// ------------------------------------------------------------------ sound

// Plays the ring to the device the settings name, at OBS's sample rate (Windows converts it to the
// device's). Volume is applied here, never to the audio session: Windows' process loopback (what
// Discord hears) takes the sound after the session's volume, so a quiet session is a quiet share.
void audio_thread()
{
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	IMMDeviceEnumerator *en = nullptr;
	CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void **)&en);
	HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);

	IAudioClient *ac = nullptr;
	IAudioRenderClient *rc = nullptr;
	std::string open_dev;
	uint32_t open_rate = 0;
	UINT32 buf_frames = 0;
	uint64_t rd = 0;
	bool priming = true;
	double retry_at = 0;
	double lat_avg = 0;

	auto close = [&] {
		if (ac)
			ac->Stop();
		rel(rc);
		rel(ac);
		open_dev.clear();
		open_rate = 0;
	};
	auto now_s = [] { return GetTickCount64() / 1000.0; };

	while (!g_quit) {
		share::Config c;
		uint32_t seq;
		if (!read_cfg(c, seq)) {
			Sleep(5);
			continue;
		}
		const uint32_t rate = g_sh->rate.load();
		const std::string want = c.audio ? std::string(c.device) : std::string();
		if (want != open_dev || rate != open_rate) {
			close();
			if (want.empty() || !rate) {
				g_sh->audio_state = c.audio ? share::AS_NO_DEVICE : share::AS_OFF;
				g_sh->audio_latency_ms = 0;
				Sleep(50);
				continue;
			}
			if (now_s() < retry_at) {
				Sleep(50);
				continue;
			}
			// open it
			HRESULT hr = E_FAIL;
			IMMDevice *dev = nullptr;
			if (want == "default")
				hr = en ? en->GetDefaultAudioEndpoint(eRender, eConsole, &dev) : E_FAIL;
			else
				hr = en ? en->GetDevice(wide(want.c_str()).c_str(), &dev) : E_FAIL;
			if (SUCCEEDED(hr))
				hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&ac);
			rel(dev);
			WAVEFORMATEX wf = {};
			wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
			wf.nChannels = 2;
			wf.nSamplesPerSec = rate;
			wf.wBitsPerSample = 32;
			wf.nBlockAlign = 8;
			wf.nAvgBytesPerSec = rate * 8;
			if (SUCCEEDED(hr))
				hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED,
						    AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
							    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
						    300000 /* 30 ms */, 0, &wf, nullptr);
			if (SUCCEEDED(hr))
				hr = ac->SetEventHandle(ev);
			if (SUCCEEDED(hr))
				hr = ac->GetBufferSize(&buf_frames);
			if (SUCCEEDED(hr))
				hr = ac->GetService(__uuidof(IAudioRenderClient), (void **)&rc);
			if (SUCCEEDED(hr)) {
				// its name in Windows' Volume Mixer
				IAudioSessionControl *sc = nullptr;
				if (SUCCEEDED(ac->GetService(__uuidof(IAudioSessionControl), (void **)&sc))) {
					sc->SetDisplayName(L"Sintools Share window", nullptr);
					sc->Release();
				}
				hr = ac->Start();
			}
			if (FAILED(hr)) {
				close();
				g_sh->error = (uint32_t)hr;
				g_sh->audio_state = share::AS_FAILED;
				retry_at = now_s() + 2.0;
				continue;
			}
			open_dev = want;
			open_rate = rate;
			priming = true;
			lat_avg = 0;
			g_sh->audio_state = share::AS_PLAYING;
		}

		WaitForSingleObject(ev, 20);
		if (!ac)
			continue;
		UINT32 pad = 0;
		HRESULT hr = ac->GetCurrentPadding(&pad);
		if (FAILED(hr)) { // (unplugged, or the format changed): open it again in a moment
			close();
			g_sh->error = (uint32_t)hr;
			g_sh->audio_state = share::AS_FAILED;
			retry_at = now_s() + 1.0;
			continue;
		}
		const UINT32 room = buf_frames > pad ? buf_frames - pad : 0;
		if (!room)
			continue;
		// OBS hands its sound over 1024 frames at a time, so keep about two of those queued
		const uint64_t target = std::max<uint64_t>(rate / 20, 2048); // 50 ms, at least 2048
		const uint64_t w = g_sh->audio_write.load(std::memory_order_acquire);
		if (w < rd || w - rd > share::RING_FRAMES - 4096 || w - rd > target * 4) {
			rd = w > target ? w - target : 0; // too far behind (or OBS started over): catch up
			priming = false;
		}
		uint64_t have_frames = w - rd;
		if (priming && have_frames >= target)
			priming = false;
		BYTE *p = nullptr;
		if (FAILED(rc->GetBuffer(room, &p)))
			continue;
		float *out = reinterpret_cast<float *>(p);
		const float gain = std::clamp(c.volume, 0, 200) / 100.0f;
		UINT32 n = priming ? 0 : (UINT32)std::min<uint64_t>(room, have_frames);
		for (UINT32 i = 0; i < n; i++) {
			const float *s = &g_sh->ring[((rd + i) % share::RING_FRAMES) * 2];
			out[i * 2] = s[0] * gain;
			out[i * 2 + 1] = s[1] * gain;
		}
		for (UINT32 i = n; i < room; i++)
			out[i * 2] = out[i * 2 + 1] = 0.0f;
		rc->ReleaseBuffer(room, 0);
		rd += n;
		if (n < room && !priming && have_frames < room)
			priming = true; // (ran dry: wait for a cushion again, rather than stutter)
		// its delay: what's queued here and on the device
		const double lat = ((double)(w - rd) + pad + room) * 1000.0 / rate;
		lat_avg = lat_avg ? lat_avg * 0.95 + lat * 0.05 : lat;
		g_sh->audio_latency_ms = (uint32_t)std::lround(lat_avg);
	}
	close();
	rel(en);
	CloseHandle(ev);
	CoUninitialize();
}

// ------------------------------------------------------------------ picture

ID3D11Device *g_dev = nullptr;
ID3D11DeviceContext *g_ctx = nullptr;
IDXGISwapChain1 *g_swap = nullptr;
UINT g_sw = 0, g_sh_h = 0; // the swap chain's size
ID3D11Texture2D *g_tex = nullptr;
IDXGIKeyedMutex *g_km = nullptr;
uint32_t g_tex_seen = 0;
uint32_t g_tex_w = 0, g_tex_h = 0;

bool d3d_init()
{
	IDXGIFactory2 *f = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), (void **)&f)))
		return false;
	const uint64_t luid = g_sh->luid.load();
	IDXGIAdapter1 *ad = nullptr, *pick = nullptr;
	for (UINT i = 0; f->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; i++) {
		DXGI_ADAPTER_DESC1 d;
		if (!pick && SUCCEEDED(ad->GetDesc1(&d)) &&
		    ((uint64_t)(uint32_t)d.AdapterLuid.HighPart << 32 | d.AdapterLuid.LowPart) == luid) {
			pick = ad;
			continue;
		}
		ad->Release();
	}
	const D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
	HRESULT hr = D3D11CreateDevice(pick, pick ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr,
				       D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 3, D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx);
	rel(pick);
	if (FAILED(hr)) {
		g_sh->error = (uint32_t)hr;
		rel(f);
		return false;
	}
	RECT rc;
	GetClientRect(g_hwnd, &rc);
	DXGI_SWAP_CHAIN_DESC1 sd = {};
	sd.Width = g_sw = (UINT)std::max<LONG>(rc.right, 16);
	sd.Height = g_sh_h = (UINT)std::max<LONG>(rc.bottom, 16);
	sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	sd.SampleDesc.Count = 1;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	sd.BufferCount = 2;
	sd.Scaling = DXGI_SCALING_STRETCH;
	sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
	hr = f->CreateSwapChainForHwnd(g_dev, g_hwnd, &sd, nullptr, nullptr, &g_swap);
	if (SUCCEEDED(hr))
		f->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
	rel(f);
	if (FAILED(hr)) {
		g_sh->error = (uint32_t)hr;
		return false;
	}
	return true;
}

void present_black()
{
	ID3D11Texture2D *bb = nullptr;
	if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb)))
		return;
	ID3D11RenderTargetView *rtv = nullptr;
	if (SUCCEEDED(g_dev->CreateRenderTargetView(bb, nullptr, &rtv))) {
		const float black[4] = {0, 0, 0, 1};
		g_ctx->ClearRenderTargetView(rtv, black);
		rtv->Release();
	}
	bb->Release();
	g_swap->Present(0, 0);
}

void open_texture()
{
	const uint32_t seq = g_sh->tex_seq.load(std::memory_order_acquire);
	if (seq == g_tex_seen)
		return;
	g_tex_seen = seq;
	rel(g_km);
	rel(g_tex);
	const uint32_t h = g_sh->tex_handle.load();
	if (!h)
		return;
	if (FAILED(g_dev->OpenSharedResource((HANDLE)(uintptr_t)h, __uuidof(ID3D11Texture2D), (void **)&g_tex)))
		return;
	if (FAILED(g_tex->QueryInterface(__uuidof(IDXGIKeyedMutex), (void **)&g_km))) {
		rel(g_tex);
		return;
	}
	D3D11_TEXTURE2D_DESC d;
	g_tex->GetDesc(&d);
	g_tex_w = d.Width;
	g_tex_h = d.Height;
}

// a new frame, if Sintools has one ready
void show_frame()
{
	open_texture();
	if (!g_km || g_km->AcquireSync(1, 0) != S_OK)
		return;
	if (g_sw != g_tex_w || g_sh_h != g_tex_h) {
		// the swap chain takes the picture's size (it's drawn at the window's), and stretches it
		// meanwhile when the window is being resized
		if (SUCCEEDED(g_swap->ResizeBuffers(0, g_tex_w, g_tex_h, DXGI_FORMAT_UNKNOWN, 0))) {
			g_sw = g_tex_w;
			g_sh_h = g_tex_h;
		}
	}
	ID3D11Texture2D *bb = nullptr;
	if (g_sw == g_tex_w && g_sh_h == g_tex_h &&
	    SUCCEEDED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb))) {
		g_ctx->CopyResource(bb, g_tex);
		bb->Release();
	}
	g_km->ReleaseSync(0);
	g_swap->Present(0, 0);
	g_sh->frames_shown.fetch_add(1);
}

// ------------------------------------------------------------------ the window

const wchar_t *CLASS_NAME = L"SintoolsShareWindow";
enum { ID_TOP = 1, ID_BORDER, ID_CURSOR, ID_CANVAS, ID_1080, ID_720, ID_CLOSE };

DWORD style_for(bool borderless)
{
	return borderless ? (WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU)
			  : (WS_OVERLAPPEDWINDOW);
}

// the window's rect for a picture area (client rect) in screen px
RECT outer_for(const RECT &client, bool borderless)
{
	RECT r = client;
	if (!borderless)
		AdjustWindowRectExForDpi(&r, style_for(false), FALSE, 0, GetDpiForWindow(g_hwnd));
	return r;
}

void report_place()
{
	RECT rc;
	if (!g_hwnd || IsIconic(g_hwnd) || !GetClientRect(g_hwnd, &rc))
		return;
	POINT tl = {0, 0};
	ClientToScreen(g_hwnd, &tl);
	g_sh->client_w = (uint32_t)std::max<LONG>(rc.right, 0);
	g_sh->client_h = (uint32_t)std::max<LONG>(rc.bottom, 0);
	if (IsZoomed(g_hwnd))
		return; // (maximized: its place stays the one it goes back to)
	g_sh->win_x = tl.x;
	g_sh->win_y = tl.y;
	g_sh->win_w = rc.right;
	g_sh->win_h = rc.bottom;
}

void set_client_size(int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	if (IsZoomed(g_hwnd))
		ShowWindow(g_hwnd, SW_RESTORE);
	RECT rc;
	GetClientRect(g_hwnd, &rc);
	POINT tl = {0, 0};
	ClientToScreen(g_hwnd, &tl);
	RECT want = {tl.x, tl.y, tl.x + w, tl.y + h};
	RECT o = outer_for(want, g_cfg.borderless != 0);
	SetWindowPos(g_hwnd, nullptr, o.left, o.top, o.right - o.left, o.bottom - o.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

void apply_style()
{
	// keeps the picture area where it is
	RECT rc;
	GetClientRect(g_hwnd, &rc);
	POINT tl = {0, 0};
	ClientToScreen(g_hwnd, &tl);
	SetWindowLongPtrW(g_hwnd, GWL_STYLE, (LONG_PTR)(style_for(g_cfg.borderless != 0) | WS_VISIBLE));
	RECT want = {tl.x, tl.y, tl.x + rc.right, tl.y + rc.bottom};
	RECT o = outer_for(want, g_cfg.borderless != 0);
	SetWindowPos(g_hwnd, nullptr, o.left, o.top, o.right - o.left, o.bottom - o.top,
		     SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void apply_cfg(const share::Config &c, bool first)
{
	const share::Config old = g_cfg;
	g_cfg = c;
	if (first || strcmp(old.title, c.title))
		SetWindowTextW(g_hwnd, wide(c.title[0] ? c.title : "Sintools Share").c_str());
	if (first || old.topmost != c.topmost)
		SetWindowPos(g_hwnd, c.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
			     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	if (!first && old.borderless != c.borderless)
		apply_style();
	if (!first && old.size_seq != c.size_seq)
		set_client_size(c.size_w, c.size_h);
	if (!first && old.raise_seq != c.raise_seq) {
		if (IsIconic(g_hwnd))
			ShowWindow(g_hwnd, SW_RESTORE);
		SetForegroundWindow(g_hwnd);
	}
}

void menu_pick(int32_t topmost, int32_t borderless, int32_t cursor, int32_t size)
{
	g_sh->menu_topmost = topmost;
	g_sh->menu_borderless = borderless;
	g_sh->menu_hide_cursor = cursor;
	g_sh->menu_size = size;
	g_sh->menu_seq.fetch_add(1);
}

void context_menu(POINT at)
{
	HMENU m = CreatePopupMenu();
	AppendMenuW(m, MF_STRING | (g_cfg.topmost ? MF_CHECKED : 0), ID_TOP, L"Always on top");
	AppendMenuW(m, MF_STRING | (g_cfg.borderless ? MF_CHECKED : 0), ID_BORDER, L"No title bar");
	AppendMenuW(m, MF_STRING | (g_cfg.hide_cursor ? MF_CHECKED : 0), ID_CURSOR, L"Hide the mouse pointer here");
	AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(m, MF_STRING, ID_CANVAS, L"Size: same as OBS's canvas");
	AppendMenuW(m, MF_STRING, ID_1080, L"Size: 1920 × 1080");
	AppendMenuW(m, MF_STRING, ID_720, L"Size: 1280 × 720");
	AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(m, MF_STRING, ID_CLOSE, L"Close");
	int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, g_hwnd, nullptr);
	DestroyMenu(m);
	// Sintools keeps the choice and sends it back as settings; show it at once meanwhile
	share::Config c = g_cfg;
	switch (id) {
	case ID_TOP:
		c.topmost = !c.topmost;
		apply_cfg(c, false);
		menu_pick(c.topmost, c.borderless, c.hide_cursor, share::SZ_NONE);
		break;
	case ID_BORDER:
		c.borderless = !c.borderless;
		apply_cfg(c, false);
		menu_pick(c.topmost, c.borderless, c.hide_cursor, share::SZ_NONE);
		break;
	case ID_CURSOR:
		c.hide_cursor = !c.hide_cursor;
		apply_cfg(c, false);
		menu_pick(c.topmost, c.borderless, c.hide_cursor, share::SZ_NONE);
		break;
	case ID_CANVAS:
		menu_pick(c.topmost, c.borderless, c.hide_cursor, share::SZ_CANVAS);
		break;
	case ID_1080:
		set_client_size(1920, 1080);
		menu_pick(c.topmost, c.borderless, c.hide_cursor, share::SZ_1080);
		break;
	case ID_720:
		set_client_size(1280, 720);
		menu_pick(c.topmost, c.borderless, c.hide_cursor, share::SZ_720);
		break;
	case ID_CLOSE:
		PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
		break;
	default:
		break;
	}
}

// keeps the picture area at the shape of what it shows while dragging an edge
void keep_shape(WPARAM edge, RECT *r)
{
	if (g_cfg.aspect_w <= 0 || g_cfg.aspect_h <= 0)
		return;
	RECT frame = {0, 0, 0, 0};
	if (!g_cfg.borderless)
		AdjustWindowRectExForDpi(&frame, style_for(false), FALSE, 0, GetDpiForWindow(g_hwnd));
	const LONG fw = frame.right - frame.left, fh = frame.bottom - frame.top;
	LONG cw = std::max<LONG>(r->right - r->left - fw, 32), ch = std::max<LONG>(r->bottom - r->top - fh, 18);
	const double a = (double)g_cfg.aspect_w / g_cfg.aspect_h;
	const bool by_height = edge == WMSZ_TOP || edge == WMSZ_BOTTOM;
	if (by_height)
		cw = (LONG)std::lround(ch * a);
	else
		ch = (LONG)std::lround(cw / a);
	// the corner (or edge) opposite the one dragged stays put
	if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT)
		r->left = r->right - cw - fw;
	else
		r->right = r->left + cw + fw;
	if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT)
		r->top = r->bottom - ch - fh;
	else
		r->bottom = r->top + ch + fh;
}

LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_NCCALCSIZE:
		if (wp && g_cfg.borderless) {
			// no frame at all, but still a thick-frame window (resizable, snaps)
			if (IsZoomed(h)) { // (maximized windows hang over the screen's edge by the frame)
				auto *p = reinterpret_cast<NCCALCSIZE_PARAMS *>(lp);
				const int f = GetSystemMetricsForDpi(SM_CXSIZEFRAME, GetDpiForWindow(h)) +
					      GetSystemMetricsForDpi(SM_CXPADDEDBORDER, GetDpiForWindow(h));
				p->rgrc[0].left += f;
				p->rgrc[0].top += f;
				p->rgrc[0].right -= f;
				p->rgrc[0].bottom -= f;
			}
			return 0;
		}
		break;
	case WM_NCHITTEST:
		if (g_cfg.borderless) {
			POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
			RECT r;
			GetWindowRect(h, &r);
			const int e = MulDiv(8, (int)GetDpiForWindow(h), 96);
			const bool l = pt.x < r.left + e, rt = pt.x >= r.right - e, t = pt.y < r.top + e, b = pt.y >= r.bottom - e;
			if (!IsZoomed(h)) {
				if (t && l)
					return HTTOPLEFT;
				if (t && rt)
					return HTTOPRIGHT;
				if (b && l)
					return HTBOTTOMLEFT;
				if (b && rt)
					return HTBOTTOMRIGHT;
				if (l)
					return HTLEFT;
				if (rt)
					return HTRIGHT;
				if (t)
					return HTTOP;
				if (b)
					return HTBOTTOM;
			}
			return HTCAPTION; // drag it anywhere
		}
		break;
	case WM_NCRBUTTONUP:
		if (g_cfg.borderless && wp == HTCAPTION) { // (the whole window is "caption" now)
			context_menu({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
			return 0;
		}
		break;
	case WM_CONTEXTMENU: {
		POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
		if (pt.x == -1 && pt.y == -1) {
			pt = {0, 0};
			ClientToScreen(h, &pt);
		}
		context_menu(pt);
		return 0;
	}
	case WM_SETCURSOR:
		if (g_cfg.hide_cursor && (LOWORD(lp) == HTCLIENT || (LOWORD(lp) == HTCAPTION && g_cfg.borderless))) {
			SetCursor(nullptr);
			return TRUE;
		}
		break;
	case WM_SIZING:
		keep_shape(wp, reinterpret_cast<RECT *>(lp));
		return TRUE;
	case WM_GETMINMAXINFO: {
		auto *mm = reinterpret_cast<MINMAXINFO *>(lp);
		mm->ptMinTrackSize.x = 160;
		mm->ptMinTrackSize.y = 90;
		return 0;
	}
	case WM_MOVE:
	case WM_SIZE:
		report_place();
		break;
	case WM_DPICHANGED: {
		const RECT *r = reinterpret_cast<const RECT *>(lp);
		SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
			     SWP_NOZORDER | SWP_NOACTIVATE);
		return 0;
	}
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT: {
		PAINTSTRUCT ps;
		BeginPaint(h, &ps);
		EndPaint(h, &ps);
		return 0;
	}
	case WM_CLOSE:
		g_sh->state = share::HS_CLOSED; // (Sintools turns it off)
		DestroyWindow(h);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	default:
		break;
	}
	return DefWindowProcW(h, msg, wp, lp);
}

bool create_window(HINSTANCE inst)
{
	WNDCLASSEXW wc = {sizeof wc};
	wc.style = CS_DBLCLKS;
	wc.lpfnWndProc = wndproc;
	wc.hInstance = inst;
	wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
	if (!wc.hIcon)
		wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
	wc.lpszClassName = CLASS_NAME;
	if (!RegisterClassExW(&wc))
		return false;

	// where: its last place, if that's still on a screen; else 1280 × 720 in the middle of the main one
	RECT client = {g_cfg.x, g_cfg.y, g_cfg.x + g_cfg.w, g_cfg.y + g_cfg.h};
	bool placed = g_cfg.w >= 160 && g_cfg.h >= 90;
	if (placed) {
		HMONITOR mon = MonitorFromRect(&client, MONITOR_DEFAULTTONULL);
		placed = mon != nullptr;
	}
	if (!placed) {
		HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
		MONITORINFO mi = {sizeof mi};
		GetMonitorInfoW(mon, &mi);
		const RECT &wa = mi.rcWork;
		LONG w = std::min<LONG>(1280, (wa.right - wa.left) * 2 / 3), hh = w * 9 / 16;
		if (g_cfg.aspect_w > 0 && g_cfg.aspect_h > 0)
			hh = (LONG)std::lround((double)w * g_cfg.aspect_h / g_cfg.aspect_w);
		client.left = wa.left + (wa.right - wa.left - w) / 2;
		client.top = wa.top + (wa.bottom - wa.top - hh) / 2;
		client.right = client.left + w;
		client.bottom = client.top + hh;
	}
	const DWORD style = style_for(g_cfg.borderless != 0);
	RECT o = client;
	if (!g_cfg.borderless) {
		HMONITOR mon = MonitorFromRect(&client, MONITOR_DEFAULTTOPRIMARY);
		UINT dx = 96, dy = 96;
		(void)dy;
		using GetDpiForMonitorFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
		if (HMODULE shc = LoadLibraryW(L"shcore.dll")) {
			if (auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shc, "GetDpiForMonitor")))
				fn(mon, 0, &dx, &dy);
		}
		AdjustWindowRectExForDpi(&o, style, FALSE, 0, dx);
	}
	g_hwnd = CreateWindowExW(0, CLASS_NAME, L"Sintools Share", style, o.left, o.top, o.right - o.left,
				 o.bottom - o.top, nullptr, nullptr, inst, nullptr);
	return g_hwnd != nullptr;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	int argc = 0;
	wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::wstring map;
	DWORD parent_pid = 0;
	for (int i = 1; argv && i + 1 < argc; i++) {
		if (!wcscmp(argv[i], L"--map"))
			map = argv[++i];
		else if (!wcscmp(argv[i], L"--parent"))
			parent_pid = (DWORD)_wtoi(argv[++i]);
	}
	LocalFree(argv);
	if (map.empty())
		return 2;
	HANDLE fm = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, map.c_str());
	if (!fm)
		return 3;
	g_sh = static_cast<share::Shared *>(MapViewOfFile(fm, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(share::Shared)));
	if (!g_sh || g_sh->magic != share::MAGIC || g_sh->version != share::VERSION)
		return 4;
	HANDLE frame_ev = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, (map + L"-f").c_str());
	HANDLE parent = parent_pid ? OpenProcess(SYNCHRONIZE, FALSE, parent_pid) : nullptr;
	if (!frame_ev || !parent)
		return 5;
	g_sh->helper_pid = GetCurrentProcessId();

	for (int i = 0; i < 100 && !read_cfg(g_cfg, g_cfg_seen); i++)
		Sleep(10);
	if (!create_window(inst) || !d3d_init()) {
		g_sh->state = share::HS_FAILED;
		return 6;
	}
	apply_cfg(g_cfg, true);
	ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
	present_black();
	report_place();
	g_sh->state = share::HS_UP;

	std::thread audio(audio_thread);
	bool running = true;
	while (running) {
		HANDLE hs[2] = {frame_ev, parent};
		DWORD r = MsgWaitForMultipleObjectsEx(2, hs, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
		if (r == WAIT_OBJECT_0 + 1)
			break; // OBS is gone
		MSG m;
		while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
			if (m.message == WM_QUIT) {
				running = false;
				break;
			}
			TranslateMessage(&m);
			DispatchMessageW(&m);
		}
		if (!running || g_sh->quit)
			break;
		share::Config c;
		uint32_t seq;
		if (g_sh->cfg_seq.load(std::memory_order_acquire) != g_cfg_seen && read_cfg(c, seq)) {
			g_cfg_seen = seq;
			apply_cfg(c, false);
		}
		show_frame();
	}
	g_quit = true;
	audio.join();
	if (g_hwnd && IsWindow(g_hwnd))
		DestroyWindow(g_hwnd);
	rel(g_km);
	rel(g_tex);
	rel(g_swap);
	rel(g_ctx);
	rel(g_dev);
	UnmapViewOfFile(g_sh);
	CloseHandle(fm);
	CloseHandle(frame_ev);
	CloseHandle(parent);
	return 0;
}
