#include "tts.hpp"

#include "overlay/audio.hpp"
#include "overlay/tts-spam.hpp"
#include "async.hpp"
#include "util.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <curl/curl.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace tts {
namespace {

// ------------------------------------------------------------------ the catalog (data/tts/catalog.json)

struct File {
	std::string name, url, sha256;
	int64_t size = 0;
};
struct Voice {
	std::string id, label, dialect;
	int sid = 0;
};
struct Engine {
	std::string id, kind, name, by, blurb, license, license_url, credit;
	double speed = 0, noise = 0, noise_w = 0;
	int64_t bytes = 0;
	std::vector<std::string> accents;
	std::vector<Voice> voices;
	std::vector<File> files;
	bool has_accent(const std::string &a) const
	{
		return std::find(accents.begin(), accents.end(), a) != accents.end();
	}
};

std::vector<Engine> g_engines;
std::string g_speed_ref;

// What every engine runs on: the voice process's two DLLs (sherpa-onnx, ONNX Runtime) and the English
// dictionaries (en-us.lex, en-gb.lex), about 33 MB.
// They're not in the installer (that would take it past what the site can serve); the first voice
// downloaded brings them, into a folder named for their version.
struct Runtime {
	std::string id;
	std::vector<File> files;
	int64_t bytes = 0;
};
Runtime g_runtime;
QJsonArray g_accents_json; // the presets, as the page shows them

const char *SPEED_LINE = "Thanks for the follow, Pixel Wizard forty two! We're at three out of five wins tonight, so let's go.";

std::string s(const QJsonObject &o, const char *k)
{
	return o.value(k).toString().toStdString();
}

void read_catalog()
{
	QFile f(QString::fromStdString(st::module_data_path("tts/catalog.json")));
	if (!f.open(QIODevice::ReadOnly)) {
		st::warn("tts: data/tts/catalog.json is missing, so no AI voices are offered");
		return;
	}
	QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
	g_speed_ref = s(root, "speedRef");
	g_accents_json = root.value("accents").toArray();
	QJsonObject rt = root.value("runtime").toObject();
	g_runtime.id = s(rt, "id");
	for (const auto &fv : rt.value("files").toArray()) {
		QJsonObject x = fv.toObject();
		g_runtime.files.push_back({s(x, "name"), s(x, "url"), s(x, "sha256"), (int64_t)x.value("size").toDouble()});
		g_runtime.bytes += g_runtime.files.back().size;
	}
	if (g_runtime.id.empty() || g_runtime.files.empty()) {
		st::warn("tts: data/tts/catalog.json has no runtime, so no AI voices are offered");
		return;
	}
	for (const auto &ev : root.value("engines").toArray()) {
		QJsonObject o = ev.toObject();
		Engine e;
		e.id = s(o, "id");
		e.kind = s(o, "kind");
		e.name = s(o, "name");
		e.by = s(o, "by");
		e.blurb = s(o, "blurb");
		e.license = s(o, "license");
		e.license_url = s(o, "licenseUrl");
		e.credit = s(o, "credit");
		e.speed = o.value("speed").toDouble();
		e.noise = o.value("noise").toDouble();
		e.noise_w = o.value("noiseW").toDouble();
		e.bytes = (int64_t)o.value("bytes").toDouble();
		for (const auto &a : o.value("accents").toArray())
			e.accents.push_back(a.toString().toStdString());
		for (const auto &vv : o.value("voices").toArray()) {
			QJsonObject v = vv.toObject();
			e.voices.push_back({s(v, "id"), s(v, "label"), s(v, "dialect"), v.value("sid").toInt()});
		}
		for (const auto &fv : o.value("files").toArray()) {
			QJsonObject x = fv.toObject();
			e.files.push_back({s(x, "name"), s(x, "url"), s(x, "sha256"), (int64_t)x.value("size").toDouble()});
		}
		if (!e.id.empty() && !e.files.empty() && !e.voices.empty())
			g_engines.push_back(std::move(e));
	}
}

const Engine *engine(const std::string &id)
{
	for (auto &e : g_engines)
		if (e.id == id)
			return &e;
	return nullptr;
}

// ------------------------------------------------------------------ where things are

// (OBS can give paths relative to its own folder, which the helper, in another folder, can't use)
std::string absolute(const std::string &p)
{
	return QFileInfo(QString::fromStdString(p)).absoluteFilePath().toStdString();
}

std::string root_dir()
{
	std::string r = absolute(st::config_path("tts"));
	while (!r.empty() && (r.back() == '/' || r.back() == '\\'))
		r.pop_back();
	return r;
}
std::string engine_dir(const Engine &e)
{
	return root_dir() + "/" + e.id;
}
std::string runtime_dir()
{
	return root_dir() + "/" + g_runtime.id;
}
std::string lexicon_dir()
{
	std::string d = absolute(st::module_data_path("tts"));
	while (!d.empty() && (d.back() == '/' || d.back() == '\\'))
		d.pop_back();
	return d;
}
std::string helper_exe()
{
	const char *bin = obs_get_module_binary_path(obs_current_module());
	std::string p = bin ? absolute(bin) : "";
	size_t cut = p.find_last_of("/\\");
	if (cut == std::string::npos)
		return {};
	// sintools/tts/ (OBS 33 loads sintools/sintools.dll; OBS 32 its copy in sintools/bin/64bit/)
	std::string dir = p.substr(0, cut + 1);
	for (const char *up : {"", "../../"})
		if (st::file_exists(dir + up + "tts/sintools-tts.exe"))
			return dir + up + "tts/sintools-tts.exe";
	return dir + "tts/sintools-tts.exe";
}

// ------------------------------------------------------------------ what's installed, and the choices

std::mutex g_mu; // everything below
std::string g_accent; // "", "light", "strong"
std::map<std::string, double> g_my_speed; // engine -> measured on this PC

struct Job {
	std::atomic<bool> cancel{false};
	std::atomic<int64_t> done{0};
	int64_t total = 0;
	bool busy = false;
	std::string error, stage;
};
std::map<std::string, std::shared_ptr<Job>> g_jobs;
std::atomic<bool> g_quit{false};

void save_state()
{
	QJsonObject o, sp;
	o["accent"] = QString::fromStdString(g_accent);
	for (auto &[k, v] : g_my_speed)
		sp[QString::fromStdString(k)] = std::round(v * 10) / 10;
	o["speeds"] = sp;
	os_mkdirs(root_dir().c_str());
	QFile f(QString::fromStdString(root_dir() + "/state.json"));
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		f.write(QJsonDocument(o).toJson());
}

void load_state()
{
	QFile f(QString::fromStdString(root_dir() + "/state.json"));
	if (!f.open(QIODevice::ReadOnly))
		return;
	QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	g_accent = s(o, "accent");
	if (g_accent != "light" && g_accent != "strong")
		g_accent.clear();
	QJsonObject sp = o.value("speeds").toObject();
	for (auto it = sp.begin(); it != sp.end(); ++it)
		g_my_speed[it.key().toStdString()] = it.value().toDouble();
}

// installed.json: the SHA-256 of each file as it was checked when downloaded
QJsonObject marker(const std::string &dir)
{
	QFile f(QString::fromStdString(dir + "/installed.json"));
	if (!f.open(QIODevice::ReadOnly))
		return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

bool file_ok(const std::string &dir, const File &x, const QJsonObject &m)
{
	QFileInfo fi(QString::fromStdString(dir + "/" + x.name));
	return fi.exists() && fi.size() == x.size && m.value(QString::fromStdString(x.name)).toString().toStdString() == x.sha256;
}

bool all_ok(const std::string &dir, const std::vector<File> &files)
{
	QJsonObject m = marker(dir);
	if (m.isEmpty())
		return false;
	for (auto &x : files)
		if (!file_ok(dir, x, m))
			return false;
	return true;
}

bool runtime_ok()
{
	return all_ok(runtime_dir(), g_runtime.files);
}

// what downloading this engine fetches now: its files, and the runtime if that isn't here yet
int64_t download_bytes(const Engine &e)
{
	return e.bytes + (runtime_ok() ? 0 : g_runtime.bytes);
}

// "ok": every file there and checked, the runtime too; "update": there, but the catalog has newer
// files, or the runtime is missing (it came with the installer before 1.0.0); "": not there
std::string install_state(const Engine &e)
{
	std::string dir = engine_dir(e);
	QJsonObject m = marker(dir);
	if (m.isEmpty())
		return "";
	for (auto &x : e.files)
		if (!file_ok(dir, x, m))
			return "update";
	return runtime_ok() ? "ok" : "update";
}

// ------------------------------------------------------------------ the helper process

struct Helper {
	std::mutex mu; // one request at a time
	HANDLE proc = nullptr, in = nullptr, out = nullptr, job = nullptr;
	std::atomic<HANDLE> kill_me{nullptr}; // the watchdog's copy of proc
	std::atomic<int64_t> busy_since{0}, last_used{0};
	std::thread watchdog;
};
Helper g_h;

int64_t now_ms()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
		.count();
}

void helper_stop_locked()
{
	g_h.kill_me = nullptr;
	if (g_h.in) {
		CloseHandle(g_h.in); // its stdin ends: it exits
		g_h.in = nullptr;
	}
	if (g_h.proc) {
		if (WaitForSingleObject(g_h.proc, 1500) == WAIT_TIMEOUT)
			TerminateProcess(g_h.proc, 1);
		CloseHandle(g_h.proc);
		g_h.proc = nullptr;
	}
	if (g_h.out) {
		CloseHandle(g_h.out);
		g_h.out = nullptr;
	}
}

void watchdog_loop()
{
	while (!g_quit) {
		std::this_thread::sleep_for(std::chrono::milliseconds(250));
		int64_t busy = g_h.busy_since, t = now_ms();
		HANDLE p = g_h.kill_me;
		if (busy && p && t - busy > 60000) {
			st::warn("tts: a voice took over a minute, so its process was stopped");
			TerminateProcess(p, 1); // the waiting read fails, and the request ends
			g_h.kill_me = nullptr;
		} else if (!busy && p && t - g_h.last_used > 10 * 60000) {
			std::unique_lock<std::mutex> lk(g_h.mu, std::try_to_lock);
			if (lk.owns_lock() && g_h.proc && !g_h.busy_since) {
				helper_stop_locked();
				st::info("tts: unused for 10 minutes, the voice process was closed (it starts again when needed)");
			}
		}
	}
}

bool helper_start_locked(std::string &err)
{
	if (g_h.proc && WaitForSingleObject(g_h.proc, 0) == WAIT_TIMEOUT)
		return true;
	helper_stop_locked();
	std::string exe = helper_exe();
	if (exe.empty() || !st::file_exists(exe)) {
		err = "tts\\sintools-tts.exe is missing from the Sintools folder. Install Sintools again.";
		return false;
	}
	if (!runtime_ok()) {
		err = "The AI voices' runtime isn't downloaded. Download the voice again (Sintools settings → Alerts → AI Voices).";
		return false;
	}
	SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
	HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr;
	if (!CreatePipe(&in_r, &in_w, &sa, 0) || !CreatePipe(&out_r, &out_w, &sa, 1 << 20)) {
		err = "Windows couldn't start the voice process (pipes).";
		return false;
	}
	SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
	HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
	STARTUPINFOEXW si{};
	si.StartupInfo.cb = sizeof si;
	si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	si.StartupInfo.hStdInput = in_r;
	si.StartupInfo.hStdOutput = out_w;
	si.StartupInfo.hStdError = nul;
	// It inherits its three handles and nothing else of OBS's (a download being written, say, which
	// it would otherwise hold open, so the finished file couldn't be renamed).
	HANDLE pass[3] = {in_r, out_w, nul};
	DWORD npass = nul == INVALID_HANDLE_VALUE ? 2 : 3;
	SIZE_T attr_size = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
	std::vector<char> attr_buf(attr_size);
	auto attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
	bool listed = InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) &&
		      UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, npass * sizeof(HANDLE),
						nullptr, nullptr);
	if (listed)
		si.lpAttributeList = attrs;
	PROCESS_INFORMATION pi{};
	std::wstring w = st::widen(exe);
	// (it loads its DLLs from the runtime's folder)
	std::wstring rt = st::widen(runtime_dir());
	std::replace(rt.begin(), rt.end(), L'/', L'\\');
	std::wstring cmd = L"\"" + w + L"\" serve --runtime \"" + rt + L"\"";
	std::wstring dir = w.substr(0, w.find_last_of(L"\\/"));
	BOOL ok = CreateProcessW(w.c_str(), cmd.data(), nullptr, nullptr, TRUE,
				 CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED |
					 (listed ? EXTENDED_STARTUPINFO_PRESENT : 0),
				 nullptr, dir.c_str(), &si.StartupInfo, &pi);
	DWORD why = GetLastError();
	if (listed)
		DeleteProcThreadAttributeList(attrs);
	CloseHandle(in_r);
	CloseHandle(out_w);
	if (nul != INVALID_HANDLE_VALUE)
		CloseHandle(nul);
	if (!ok) {
		CloseHandle(in_w);
		CloseHandle(out_r);
		err = "Couldn't start sintools-tts.exe (error " + std::to_string(why) + ").";
		return false;
	}
	// it goes when OBS goes, even if OBS crashes
	if (!g_h.job) {
		g_h.job = CreateJobObjectW(nullptr, nullptr);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		if (g_h.job)
			SetInformationJobObject(g_h.job, JobObjectExtendedLimitInformation, &li, sizeof li);
	}
	if (g_h.job)
		AssignProcessToJobObject(g_h.job, pi.hProcess);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	g_h.proc = pi.hProcess;
	g_h.in = in_w;
	g_h.out = out_r;
	g_h.kill_me = pi.hProcess;
	if (!g_h.watchdog.joinable())
		g_h.watchdog = std::thread(watchdog_loop);
	st::info("tts: the voice process started");
	return true;
}

bool read_n(HANDLE h, char *p, size_t n)
{
	while (n) {
		DWORD got = 0;
		if (!ReadFile(h, p, (DWORD)std::min<size_t>(n, 1 << 20), &got, nullptr) || !got)
			return false;
		p += got;
		n -= got;
	}
	return true;
}

bool read_line(HANDLE h, std::string &line)
{
	line.clear();
	char c;
	while (line.size() < 4096) {
		if (!read_n(h, &c, 1))
			return false;
		if (c == '\n')
			return true;
		line += c;
	}
	return false;
}

struct Spoken {
	std::vector<float> pcm;
	int rate = 0, ms = 0;
};

// One request to the helper (any thread but the UI's; one at a time). Restarts it once if it died.
bool ask(const std::string &line, Spoken &out, std::string &err)
{
	std::lock_guard<std::mutex> g(g_h.mu);
	for (int attempt = 0; attempt < 2; attempt++) {
		if (g_quit) {
			err = "OBS is closing";
			return false;
		}
		if (!helper_start_locked(err))
			return false;
		g_h.busy_since = now_ms();
		DWORD wrote = 0;
		bool sent = WriteFile(g_h.in, line.data(), (DWORD)line.size(), &wrote, nullptr) && wrote == line.size();
		std::string head;
		bool ok = sent && read_line(g_h.out, head);
		if (ok) {
			auto f = st::split(head, '\t');
			if (f.size() >= 2 && f[0] == "err") {
				err = f[1];
				g_h.busy_since = 0;
				g_h.last_used = now_ms();
				return false;
			}
			if (f.size() >= 4 && f[0] == "ok") {
				out.rate = std::atoi(f[1].c_str());
				size_t n = (size_t)std::strtoull(f[2].c_str(), nullptr, 10);
				out.ms = std::atoi(f[3].c_str());
				out.pcm.resize(n);
				ok = n < (size_t)(1u << 28) && (n == 0 || read_n(g_h.out, (char *)out.pcm.data(), n * sizeof(float)));
				if (ok) {
					g_h.busy_since = 0;
					g_h.last_used = now_ms();
					return true;
				}
			} else
				ok = false;
		}
		g_h.busy_since = 0;
		helper_stop_locked(); // it died, hung (the watchdog stopped it) or answered nonsense
		if (!sent && attempt == 0)
			continue; // it had died since last time: start it again
		err = "the voice process stopped while speaking";
		return false;
	}
	return false;
}

std::string request(const Engine &e, const Voice &v, double speed, const std::string &accent, std::string text)
{
	for (char &c : text)
		if (c == '\t' || c == '\r' || c == '\n')
			c = ' ';
	if (text.size() > 2000)
		text.resize(2000);
	char sp[32], nz[32], nw[32];
	std::snprintf(sp, sizeof sp, "%.3f", speed);
	std::snprintf(nz, sizeof nz, "%.3f", e.noise);
	std::snprintf(nw, sizeof nw, "%.3f", e.noise_w);
	return "speak\t" + e.kind + "\t" + engine_dir(e) + "\t" + runtime_dir() + "\t" + std::to_string(v.sid) + "\t" + sp +
	       "\t" + (accent.empty() ? "-" : accent) + "\t" + (v.dialect.empty() ? "us" : v.dialect) + "\t" + nz + "\t" +
	       nw + "\t" + text + "\n";
}

// ------------------------------------------------------------------ downloading

struct Sha {
	BCRYPT_ALG_HANDLE alg = nullptr;
	BCRYPT_HASH_HANDLE h = nullptr;
	Sha()
	{
		if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
			BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
	}
	~Sha()
	{
		if (h)
			BCryptDestroyHash(h);
		if (alg)
			BCryptCloseAlgorithmProvider(alg, 0);
	}
	void add(const void *p, size_t n) { BCryptHashData(h, (PUCHAR)p, (ULONG)n, 0); }
	std::string hex()
	{
		unsigned char d[32];
		if (BCryptFinishHash(h, d, sizeof d, 0) != 0)
			return "";
		static const char *X = "0123456789abcdef";
		std::string o;
		for (unsigned char c : d) {
			o += X[c >> 4];
			o += X[c & 15];
		}
		return o;
	}
};

struct Sink {
	FILE *f = nullptr;
	Sha sha;
	Job *job = nullptr;
	int64_t got = 0;
};

bool download(const File &x, const std::string &dest, Job &job, std::string &err)
{
	std::string part = dest + ".part";
	Sink sk;
	sk.job = &job;
	sk.f = _wfopen(st::widen(part).c_str(), L"wbN"); // (N: no process inherits it)
	if (!sk.f) {
		err = "Couldn't write to " + part;
		return false;
	}
	CURL *c = curl_easy_init();
	if (!c) {
		std::fclose(sk.f);
		err = "Couldn't start the download.";
		return false;
	}
	curl_easy_setopt(c, CURLOPT_URL, x.url.c_str());
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(c, CURLOPT_USERAGENT, "Sintools (OBS plugin)");
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L); // under 1 KB/s for a minute: give up
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 60L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)(x.size + 1));
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sk);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char *p, size_t sz, size_t n, void *ud) -> size_t {
		auto *k = static_cast<Sink *>(ud);
		size_t b = sz * n;
		if (std::fwrite(p, 1, b, k->f) != b)
			return 0;
		k->sha.add(p, b);
		k->got += (int64_t)b;
		k->job->done += (int64_t)b;
		return b;
	});
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &job);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION,
			 +[](void *ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
				 auto *j = static_cast<Job *>(ud);
				 return (j->cancel || g_quit || cp::stopping()) ? 1 : 0;
			 });
	CURLcode rc = curl_easy_perform(c);
	long status = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
	curl_easy_cleanup(c);
	std::fclose(sk.f);
	std::string got = sk.sha.hex();
	bool ok = false;
	if (rc == CURLE_ABORTED_BY_CALLBACK)
		err = "cancelled";
	else if (rc != CURLE_OK)
		err = std::string("The download failed (") + curl_easy_strerror(rc) + "). Check your internet and try again.";
	else if (status < 200 || status >= 300)
		err = "The download failed (the server said " + std::to_string(status) + "). Try again later.";
	else if (sk.got != x.size || got != x.sha256)
		err = "A downloaded file wasn't what it should be (" + x.name + "), so it wasn't kept. Try again.";
	else
		ok = true;
	std::wstring wp = st::widen(part), wd = st::widen(dest);
	if (ok && !MoveFileExW(wp.c_str(), wd.c_str(), MOVEFILE_REPLACE_EXISTING)) {
		err = "Couldn't save " + x.name + " (is it open in another program?)";
		ok = false;
	}
	if (!ok)
		DeleteFileW(wp.c_str());
	return ok;
}

double measure(const Engine &e)
{
	std::string err;
	Spoken a;
	const Voice &v = e.voices.front();
	double best = 0;
	for (int i = 0; i < 3; i++) { // (the first loads the model: not counted)
		if (!ask(request(e, v, 1, "", i ? SPEED_LINE : "Warm up."), a, err)) {
			st::warn("tts: %s couldn't speak to measure its speed: %s", e.name.c_str(), err.c_str());
			return best;
		}
		if (i && a.rate && a.ms > 0)
			best = std::max(best, (double)a.pcm.size() / a.rate * 1000.0 / a.ms);
	}
	return best;
}

// Downloads what of files isn't in dir yet, checked, and notes each in dir/installed.json.
bool fetch(const std::string &dir, const std::vector<File> &files, Job &job, std::string &err)
{
	os_mkdirs(dir.c_str());
	QJsonObject m = marker(dir), done;
	for (auto &x : files) {
		if (file_ok(dir, x, m)) {
			done[QString::fromStdString(x.name)] = QString::fromStdString(x.sha256);
			continue;
		}
		{
			std::lock_guard<std::mutex> g(g_mu);
			job.stage = "Downloading";
		}
		if (!download(x, dir + "/" + x.name, job, err))
			return false;
		done[QString::fromStdString(x.name)] = QString::fromStdString(x.sha256);
		// (written after each file, so a cancelled download goes on from there next time)
		QFile f(QString::fromStdString(dir + "/installed.json"));
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
			f.write(QJsonDocument(done).toJson());
	}
	QFile f(QString::fromStdString(dir + "/installed.json"));
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		f.write(QJsonDocument(done).toJson());
	return true;
}

int64_t have_bytes(const std::string &dir, const std::vector<File> &files)
{
	QJsonObject m = marker(dir);
	int64_t n = 0;
	for (auto &x : files)
		if (file_ok(dir, x, m))
			n += x.size;
	return n;
}

std::mutex g_runtime_mu; // two voices downloading at once fetch the runtime once

void install_thread(const Engine &e, std::shared_ptr<Job> job)
{
	std::string err;
	std::string dir = engine_dir(e);
	{
		// the helper may have this engine's files (or the runtime's) open
		std::lock_guard<std::mutex> g(g_h.mu);
		helper_stop_locked();
	}
	bool need_rt = !runtime_ok();
	job->done = have_bytes(dir, e.files) + (need_rt ? have_bytes(runtime_dir(), g_runtime.files) : 0);
	bool ok = true;
	if (need_rt) {
		std::lock_guard<std::mutex> g(g_runtime_mu);
		ok = fetch(runtime_dir(), g_runtime.files, *job, err);
		if (ok)
			st::info("tts: the AI voices' runtime (%s) downloaded", g_runtime.id.c_str());
	}
	ok = ok && fetch(dir, e.files, *job, err);
	if (ok) {
		st::info("tts: %s downloaded (%.0f MB)", e.name.c_str(), e.bytes / 1e6);
		{
			std::lock_guard<std::mutex> g(g_mu);
			job->stage = "Testing speed";
		}
		double sp = measure(e);
		std::lock_guard<std::mutex> g(g_mu);
		if (sp > 0) {
			g_my_speed[e.id] = sp;
			save_state();
			st::info("tts: %s speaks %.1fx real time on this PC", e.name.c_str(), sp);
		}
	} else if (err != "cancelled")
		st::warn("tts: downloading %s failed: %s", e.name.c_str(), err.c_str());
	std::lock_guard<std::mutex> g(g_mu);
	job->busy = false;
	job->stage.clear();
	job->error = ok || err == "cancelled" ? "" : err;
}

// ------------------------------------------------------------------ the page's JSON

QJsonObject engine_json(const Engine &e)
{
	QJsonObject o;
	o["id"] = QString::fromStdString(e.id);
	o["name"] = QString::fromStdString(e.name);
	o["by"] = QString::fromStdString(e.by);
	o["blurb"] = QString::fromStdString(e.blurb);
	o["license"] = QString::fromStdString(e.license);
	o["licenseUrl"] = QString::fromStdString(e.license_url);
	o["credit"] = QString::fromStdString(e.credit);
	o["speed"] = e.speed;
	o["bytes"] = (double)download_bytes(e);
	QJsonArray acc;
	for (auto &a : e.accents)
		acc.append(QString::fromStdString(a));
	o["accents"] = acc;
	QJsonArray vs;
	std::string pv = lexicon_dir() + "/previews/";
	for (auto &v : e.voices) {
		QJsonObject x;
		x["id"] = QString::fromStdString("st:" + e.id + ":" + v.id);
		x["label"] = QString::fromStdString(v.label);
		std::string file = e.id + "-" + v.id + ".mp3";
		if (st::file_exists(pv + file))
			x["preview"] = QString::fromStdString(file);
		vs.append(x);
	}
	o["voices"] = vs;
	QJsonObject ap;
	for (auto &a : e.accents) {
		std::string file = e.id + "-accent-" + a + ".mp3";
		if (st::file_exists(pv + file))
			ap[QString::fromStdString(a)] = QString::fromStdString(file);
	}
	o["accentPreviews"] = ap;
	std::string inst = install_state(e);
	o["installed"] = inst == "ok";
	o["outdated"] = inst == "update";
	auto it = g_my_speed.find(e.id);
	o["mySpeed"] = it == g_my_speed.end() ? 0.0 : std::round(it->second * 10) / 10;
	auto j = g_jobs.find(e.id);
	if (j != g_jobs.end()) {
		QJsonObject jo;
		jo["busy"] = j->second->busy;
		jo["done"] = (double)j->second->done.load();
		jo["total"] = (double)j->second->total;
		jo["error"] = QString::fromStdString(j->second->error);
		jo["stage"] = QString::fromStdString(j->second->stage);
		o["job"] = jo;
	}
	return o;
}

std::string state_json()
{
	std::lock_guard<std::mutex> g(g_mu);
	QJsonObject o;
	QJsonArray es;
	for (auto &e : g_engines)
		es.append(engine_json(e));
	o["engines"] = es;
	o["accent"] = QString::fromStdString(g_accent);
	o["accents"] = g_accents_json;
	o["speedRef"] = QString::fromStdString(g_speed_ref);
	o["ready"] = st::file_exists(helper_exe());
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

st::HttpResp json(const std::string &body, int status = 200)
{
	st::HttpResp r;
	r.status = status;
	r.body = body;
	return r;
}
st::HttpResp error(const std::string &why, int status = 400)
{
	return json("{\"error\":" + st::jstr(why) + "}", status);
}

std::string wav(const ov::Pcm &p)
{
	std::string b;
	auto u32 = [&](uint32_t v) { b.append((const char *)&v, 4); };
	auto u16 = [&](uint16_t v) { b.append((const char *)&v, 2); };
	uint32_t n = (uint32_t)p.l.size(), bytes = n * 2;
	b += "RIFF";
	u32(36 + bytes);
	b += "WAVEfmt ";
	u32(16);
	u16(1);
	u16(1);
	u32(p.rate);
	u32(p.rate * 2);
	u16(2);
	u16(16);
	b += "data";
	u32(bytes);
	for (uint32_t i = 0; i < n; i++) {
		float x = std::clamp((p.l[i] + (i < p.r.size() ? p.r[i] : p.l[i])) * 0.5f, -1.f, 1.f);
		int16_t v = (int16_t)std::lround(x * 32767);
		b.append((const char *)&v, 2);
	}
	return b;
}

bool safe_name(const std::string &f)
{
	if (f.empty() || f.size() > 80 || f.find("..") != std::string::npos)
		return false;
	return std::all_of(f.begin(), f.end(), [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
	});
}

} // namespace

// ------------------------------------------------------------------ the module's face

void load()
{
	read_catalog();
	// runtimes of other versions, left by an older Sintools
	if (!g_runtime.id.empty())
		for (const QString &d : QDir(QString::fromStdString(root_dir())).entryList({"runtime-*"}, QDir::Dirs))
			if (d.toStdString() != g_runtime.id)
				QDir(QString::fromStdString(root_dir() + "/" + d.toStdString())).removeRecursively();
	std::lock_guard<std::mutex> g(g_mu);
	load_state();
	std::string have;
	for (auto &e : g_engines)
		if (install_state(e) == "ok")
			have += (have.empty() ? "" : ", ") + e.name;
	st::info("tts: %zu AI voice engine(s) offered; downloaded: %s", g_engines.size(), have.empty() ? "none" : have.c_str());
}

void unload()
{
	g_quit = true;
	{
		std::lock_guard<std::mutex> g(g_mu);
		for (auto &[k, j] : g_jobs)
			j->cancel = true;
	}
	if (HANDLE p = g_h.kill_me.exchange(nullptr))
		TerminateProcess(p, 0); // a voice being made ends now
	{
		std::lock_guard<std::mutex> g(g_h.mu);
		helper_stop_locked();
		if (g_h.job) {
			CloseHandle(g_h.job);
			g_h.job = nullptr;
		}
	}
	if (g_h.watchdog.joinable())
		g_h.watchdog.join();
}

bool is_ai_voice(const QString &voice)
{
	return voice.startsWith("st:");
}

std::shared_ptr<ov::Pcm> render(const QString &text, const QString &voice, double speed)
{
	QStringList parts = voice.split(':');
	if (parts.size() != 3)
		return nullptr;
	const Engine *e = engine(parts[1].toStdString());
	if (!e)
		return nullptr;
	auto v = std::find_if(e->voices.begin(), e->voices.end(), [&](const Voice &x) { return x.id == parts[2].toStdString(); });
	if (v == e->voices.end())
		return nullptr;
	std::string accent;
	{
		std::lock_guard<std::mutex> g(g_mu);
		if (install_state(*e) != "ok") {
			st::warn("tts: %s isn't downloaded (Sintools settings → Alerts → AI Voices), so Windows' voice speaks",
				 e->name.c_str());
			return nullptr;
		}
		if (e->has_accent(g_accent))
			accent = g_accent;
	}
	// (the helper speaks up to 1.3× itself and time-stretches the rest: the voices garble faster)
	speed = std::clamp(speed, 0.5, 2.0);
	Spoken a;
	std::string err;
	if (!ask(request(*e, *v, speed, accent, text.toStdString()), a, err)) {
		st::warn("tts: %s couldn't speak: %s", e->name.c_str(), err.c_str());
		return nullptr;
	}
	if (a.pcm.empty() || !a.rate)
		return nullptr;
	auto p = std::make_shared<ov::Pcm>();
	p->rate = (uint32_t)a.rate;
	p->l = a.pcm;
	p->r = std::move(a.pcm);
	return p;
}

std::string voices_json()
{
	std::lock_guard<std::mutex> g(g_mu);
	QJsonArray a;
	for (auto &e : g_engines) {
		if (install_state(e) != "ok")
			continue;
		for (auto &v : e.voices) {
			QJsonObject o;
			o["id"] = QString::fromStdString("st:" + e.id + ":" + v.id);
			o["label"] = QString::fromStdString(v.label);
			o["group"] = QString::fromStdString(e.name);
			a.append(o);
		}
	}
	return QJsonDocument(a).toJson(QJsonDocument::Compact).toStdString();
}

st::HttpResp api(const st::HttpReq &r)
{
	std::string p = r.path.substr(std::string("/settings/api/tts").size());
	if (p.empty() && r.method == "GET")
		return json(state_json());
	if (p == "/install" && r.method == "POST") {
		const Engine *e = engine(r.q("engine"));
		if (!e)
			return error("no such voice");
		std::lock_guard<std::mutex> g(g_mu);
		auto &j = g_jobs[e->id];
		if (j && j->busy)
			return json("{\"ok\":true}");
		j = std::make_shared<Job>();
		j->busy = true;
		j->total = download_bytes(*e);
		j->stage = "Starting";
		auto job = j;
		cp::track_thread([e, job] { install_thread(*e, job); });
		st::info("tts: downloading %s (%.0f MB)", e->name.c_str(), e->bytes / 1e6);
		return json("{\"ok\":true}");
	}
	if (p == "/cancel" && r.method == "POST") {
		std::lock_guard<std::mutex> g(g_mu);
		auto j = g_jobs.find(r.q("engine"));
		if (j != g_jobs.end())
			j->second->cancel = true;
		return json("{\"ok\":true}");
	}
	if (p == "/remove" && r.method == "POST") {
		const Engine *e = engine(r.q("engine"));
		if (!e)
			return error("no such voice");
		{
			std::lock_guard<std::mutex> g(g_mu);
			auto j = g_jobs.find(e->id);
			if (j != g_jobs.end() && j->second->busy)
				return error("It's downloading. Cancel it first.", 409);
		}
		{
			std::lock_guard<std::mutex> g(g_h.mu);
			helper_stop_locked(); // (it may have the files open)
		}
		bool ok = QDir(QString::fromStdString(engine_dir(*e))).removeRecursively();
		// the runtime goes with the last voice
		if (ok && std::none_of(g_engines.begin(), g_engines.end(),
				       [](const Engine &x) { return !marker(engine_dir(x)).isEmpty(); }))
			QDir(QString::fromStdString(runtime_dir())).removeRecursively();
		std::lock_guard<std::mutex> g(g_mu);
		g_my_speed.erase(e->id);
		g_jobs.erase(e->id);
		save_state();
		st::info("tts: %s removed", e->name.c_str());
		return ok ? json("{\"ok\":true}") : error("Some of its files couldn't be deleted. Close OBS and try again.", 500);
	}
	if (p == "/accent" && r.method == "POST") {
		std::string v = r.q("v");
		if (v != "" && v != "light" && v != "strong")
			return error("unknown accent");
		std::lock_guard<std::mutex> g(g_mu);
		g_accent = v;
		save_state();
		return json("{\"ok\":true}");
	}
	if (p == "/preview" && r.method == "GET") {
		std::string f = r.q("f");
		if (!safe_name(f) || f.size() < 5 || f.compare(f.size() - 4, 4, ".mp3") != 0)
			return error("bad name");
		QFile file(QString::fromStdString(lexicon_dir() + "/previews/" + f));
		if (!file.open(QIODevice::ReadOnly))
			return error("no such preview", 404);
		st::HttpResp out;
		out.type = "audio/mpeg";
		QByteArray b = file.readAll();
		out.body.assign(b.constData(), (size_t)b.size());
		return out;
	}
	if (p == "/say" && r.method == "GET") {
		// the TTS Voice as alerts use it (an AI voice or a Windows one), as a .wav for the page to play
		QString text = QString::fromStdString(r.q("text")).left(300);
		if (r.q("noexclaim") == "1") // (Leave Out Exclamation Marks, as alerts and chat have it)
			text = st::spam::no_exclaim(text);
		if (text.trimmed().isEmpty())
			return error("nothing to say");
		double speed = std::atof(r.q("speed").c_str());
		double pitch = std::atof(r.q("pitch").c_str());
		auto pcm = ov::tts_render(text, QString::fromStdString(r.q("voice")), speed > 0 ? speed : 1.0, pitch);
		if (!pcm || pcm->l.empty())
			return error("The voice couldn't speak. See OBS's log (Help → Log Files).", 500);
		st::HttpResp out;
		out.type = "audio/wav";
		out.body = wav(*pcm);
		return out;
	}
	return error("not found", 404);
}

} // namespace tts
