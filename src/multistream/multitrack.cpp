#include "multitrack.hpp"
#include "net.hpp"

#include <obs-output.h>
#include <plugin-support.h>
#include <util/platform.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cinttypes>
#include <cstring>
#include <optional>

#ifdef _WIN32
#include <util/windows/win-version.h>
#include <windows.h>
#include <dxgi.h>
#endif

namespace ms::mt {

static bool contains(const std::string &s, const char *needle)
{
	return s.find(needle) != std::string::npos;
}

const char *config_url(const std::string &server)
{
	// The URL OBS's own Twitch service uses (plugins/rtmp-services/data/services.json).
	if (contains(server, "twitch.tv"))
		return "https://ingest.twitch.tv/api/v3/GetClientConfiguration";
	return nullptr;
}

// ---------------------------------------------------------------------------------------------
// The request: what OBS sends (frontend/utility/GoLiveAPI_PostData.cpp, system-info-windows.cpp).
// The platform picks the tracks from the GPU, the canvas and the limits set here.

#ifdef _WIN32
static QJsonValue gpus()
{
	IDXGIFactory1 *factory = nullptr;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory)))
		return QJsonValue::Null;
	QJsonArray list;
	IDXGIAdapter1 *adapter = nullptr;
	for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; i++) {
		DXGI_ADAPTER_DESC desc;
		if (SUCCEEDED(adapter->GetDesc(&desc)) && !(desc.VendorId == 0x1414 && desc.DeviceId == 0x8c)) {
			char name[512] = "";
			os_wcs_to_utf8(desc.Description, 0, name, sizeof(name));
			QJsonObject g;
			g["model"] = name;
			g["vendor_id"] = (qint64)desc.VendorId;
			g["device_id"] = (qint64)desc.DeviceId;
			g["dedicated_video_memory"] = (qint64)desc.DedicatedVideoMemory;
			g["shared_system_memory"] = (qint64)desc.SharedSystemMemory;
			LARGE_INTEGER umd;
			if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
				uint64_t v = (uint64_t)umd.QuadPart;
				g["driver_version"] = QString::asprintf("%u.%u.%u.%u", (unsigned)(v >> 48 & 0xffff),
									(unsigned)(v >> 32 & 0xffff),
									(unsigned)(v >> 16 & 0xffff), (unsigned)(v & 0xffff));
			} else {
				g["driver_version"] = QJsonValue::Null;
			}
			list.append(g);
		}
		adapter->Release();
	}
	factory->Release();
	return list;
}

static std::wstring reg_sz(HKEY root, const wchar_t *key, const wchar_t *value)
{
	wchar_t buf[512];
	DWORD size = sizeof(buf);
	if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
		return L"";
	return buf;
}

static DWORD reg_dword(HKEY root, const wchar_t *key, const wchar_t *value, DWORD fallback)
{
	DWORD v = 0, size = sizeof(v);
	return RegGetValueW(root, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : fallback;
}

static QString utf8(const std::wstring &w)
{
	return QString::fromWCharArray(w.c_str());
}
#endif

static QJsonObject capabilities()
{
	QJsonObject caps;

	QJsonObject cpu;
	cpu["physical_cores"] = os_get_physical_cores();
	cpu["logical_cores"] = os_get_logical_cores();
	cpu["speed"] = QJsonValue::Null;
	cpu["name"] = QJsonValue::Null;
#ifdef _WIN32
	const wchar_t *cpu_key = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
	DWORD mhz = reg_dword(HKEY_LOCAL_MACHINE, cpu_key, L"~MHz", 0);
	if (mhz)
		cpu["speed"] = (qint64)mhz;
	std::wstring cpu_name = reg_sz(HKEY_LOCAL_MACHINE, cpu_key, L"ProcessorNameString");
	if (!cpu_name.empty())
		cpu["name"] = utf8(cpu_name).trimmed();
#endif
	caps["cpu"] = cpu;

	QJsonObject mem;
	mem["total"] = (qint64)os_get_sys_total_size();
	mem["free"] = (qint64)os_get_sys_free_size();
	caps["memory"] = mem;
	caps["gaming_features"] = QJsonValue::Null;

	QJsonObject sys;
#ifdef _WIN32
	win_version_info ver = {};
	get_win_ver(&ver);
	const wchar_t *nt = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
	ver.major = (int)reg_dword(HKEY_LOCAL_MACHINE, nt, L"CurrentMajorVersionNumber", (DWORD)ver.major);
	ver.minor = (int)reg_dword(HKEY_LOCAL_MACHINE, nt, L"CurrentMinorVersionNumber", (DWORD)ver.minor);
	ver.revis = (int)reg_dword(HKEY_LOCAL_MACHINE, nt, L"UBR", (DWORD)ver.revis);
	std::wstring build = reg_sz(HKEY_LOCAL_MACHINE, nt, L"CurrentBuildNumber");
	if (!build.empty())
		ver.build = (int)wcstol(build.c_str(), nullptr, 10);
	std::wstring release = reg_sz(HKEY_LOCAL_MACHINE, nt, ver.build > 19041 ? L"DisplayVersion" : L"ReleaseId");
	sys["version"] = QString("%1.%2").arg(ver.major).arg(ver.minor);
	sys["name"] = "Windows";
	sys["build"] = ver.build;
	sys["release"] = release.empty() ? QString("unavailable") : utf8(release);
	sys["revision"] = QString::number(ver.revis);
	sys["bits"] = is_64_bit_windows() ? 64 : 32;
	sys["arm"] = is_arm64_windows();
	sys["armEmulation"] = os_get_emulation_status();
	caps["gpu"] = gpus();
#else
	sys["version"] = "";
	sys["name"] = "";
	sys["build"] = 0;
	sys["release"] = "";
	sys["revision"] = "";
	sys["bits"] = 64;
	sys["arm"] = false;
	sys["armEmulation"] = false;
	caps["gpu"] = QJsonValue::Null;
#endif
	caps["system"] = sys;
	return caps;
}

std::string request_body(const std::string &key, int max_tracks, int max_kbps)
{
	QJsonObject client;
	client["name"] = "obs-studio"; // it runs inside OBS, with OBS's encoders: the platform's ladders are made for it
	client["version"] = obs_get_version_string();
	QJsonArray codecs;
	auto add = [&](const char *c) {
		if (!codecs.contains(c))
			codecs.append(c);
	};
	const char *id = nullptr;
	for (size_t i = 0; obs_enum_encoder_types(i, &id); i++) {
		if (obs_get_encoder_type(id) != OBS_ENCODER_VIDEO)
			continue;
		const char *codec = obs_get_encoder_codec(id);
		if (!codec)
			continue;
		if (strcmp(codec, "h264") == 0)
			add("h264");
		else if (strcmp(codec, "hevc") == 0)
			add("h265");
		else if (strcmp(codec, "av1") == 0)
			add("av1");
	}
	client["supported_codecs"] = codecs;

	QJsonObject prefs;
	prefs["maximum_aggregate_bitrate"] = max_kbps > 0 ? QJsonValue((qint64)max_kbps) : QJsonValue::Null;
	int tracks = max_tracks > 0 ? std::min(max_tracks, MAX_OUTPUT_VIDEO_ENCODERS) : MAX_OUTPUT_VIDEO_ENCODERS;
	prefs["maximum_video_tracks"] = tracks;
	prefs["vod_track_audio"] = false;
	prefs["composition_gpu_index"] = QJsonValue::Null;
	QJsonArray canvases;
	obs_video_info ovi;
	if (obs_get_video_info(&ovi)) {
		prefs["composition_gpu_index"] = (qint64)ovi.adapter;
		QJsonObject c;
		c["width"] = (qint64)ovi.output_width;
		c["height"] = (qint64)ovi.output_height;
		c["canvas_width"] = (qint64)ovi.base_width;
		c["canvas_height"] = (qint64)ovi.base_height;
		QJsonObject fps;
		fps["numerator"] = (qint64)ovi.fps_num;
		fps["denominator"] = (qint64)ovi.fps_den;
		c["framerate"] = fps;
		canvases.append(c);
	}
	prefs["canvases"] = canvases;
	obs_audio_info2 oai2 = {};
	if (obs_get_audio_info2(&oai2)) {
		prefs["audio_samples_per_sec"] = (qint64)oai2.samples_per_sec;
		prefs["audio_channels"] = (qint64)get_audio_channels(oai2.speakers);
		prefs["audio_fixed_buffering"] = oai2.fixed_buffering;
		prefs["audio_max_buffering_ms"] = (qint64)oai2.max_buffering_ms;
	} else {
		prefs["audio_samples_per_sec"] = 48000;
		prefs["audio_channels"] = 2;
		prefs["audio_fixed_buffering"] = false;
		prefs["audio_max_buffering_ms"] = 0;
	}

	QJsonObject post;
	post["service"] = "IVS";
	post["schema_version"] = "2025-01-25";
	post["authentication"] = QString::fromStdString(key);
	post["client"] = client;
	post["capabilities"] = capabilities();
	post["preferences"] = prefs;
	return QJsonDocument(post).toJson(QJsonDocument::Compact).toStdString();
}

// ---------------------------------------------------------------------------------------------
// The answer

template<typename T> struct Named {
	const char *name;
	T value;
};

template<typename T, size_t N> static T enum_of(const QJsonValue &v, const Named<T> (&table)[N], T fallback)
{
	if (!v.isString())
		return fallback;
	QByteArray s = v.toString().toUtf8();
	for (auto &e : table)
		if (strcmp(e.name, s.constData()) == 0)
			return e.value;
	return fallback;
}

static const Named<obs_scale_type> SCALES[] = {
	{"OBS_SCALE_DISABLE", OBS_SCALE_DISABLE}, {"OBS_SCALE_POINT", OBS_SCALE_POINT},
	{"OBS_SCALE_BICUBIC", OBS_SCALE_BICUBIC}, {"OBS_SCALE_BILINEAR", OBS_SCALE_BILINEAR},
	{"OBS_SCALE_LANCZOS", OBS_SCALE_LANCZOS}, {"OBS_SCALE_AREA", OBS_SCALE_AREA},
};
static const Named<video_colorspace> SPACES[] = {
	{"VIDEO_CS_DEFAULT", VIDEO_CS_DEFAULT}, {"VIDEO_CS_601", VIDEO_CS_601},
	{"VIDEO_CS_709", VIDEO_CS_709},         {"VIDEO_CS_SRGB", VIDEO_CS_SRGB},
	{"VIDEO_CS_2100_PQ", VIDEO_CS_2100_PQ}, {"VIDEO_CS_2100_HLG", VIDEO_CS_2100_HLG},
};
static const Named<video_range_type> RANGES[] = {
	{"VIDEO_RANGE_DEFAULT", VIDEO_RANGE_DEFAULT},
	{"VIDEO_RANGE_PARTIAL", VIDEO_RANGE_PARTIAL},
	{"VIDEO_RANGE_FULL", VIDEO_RANGE_FULL},
};
static const Named<video_format> FORMATS[] = {
	{"VIDEO_FORMAT_NONE", VIDEO_FORMAT_NONE}, {"VIDEO_FORMAT_I420", VIDEO_FORMAT_I420},
	{"VIDEO_FORMAT_NV12", VIDEO_FORMAT_NV12}, {"VIDEO_FORMAT_BGRA", VIDEO_FORMAT_BGRA},
	{"VIDEO_FORMAT_I444", VIDEO_FORMAT_I444}, {"VIDEO_FORMAT_I010", VIDEO_FORMAT_I010},
	{"VIDEO_FORMAT_P010", VIDEO_FORMAT_P010}, {"VIDEO_FORMAT_P216", VIDEO_FORMAT_P216},
	{"VIDEO_FORMAT_P416", VIDEO_FORMAT_P416},
};

static std::string plain(const QString &html)
{
	QString s = html;
	s.replace(QRegularExpression("<br\\s*/?>", QRegularExpression::CaseInsensitiveOption), " ");
	s.remove(QRegularExpression("<[^>]*>"));
	s.replace("&amp;", "&").replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&#39;", "'");
	return s.simplified().toStdString();
}

static std::string json_text(const QJsonValue &v)
{
	if (!v.isObject())
		return "{}";
	return QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact).toStdString();
}

// The ingest and key, as OBS's create_service makes them: the endpoint's URL without
// "/{stream_key}", and the key (the endpoint's own when it gives one) with the URL's query, the
// user's key's query (e.g. ?bandwidthtest=true) and clientConfigId.
static bool make_service(const QJsonArray &endpoints, const std::string &user_key, const std::string &user_server,
			 const std::string &config_id, Config &out)
{
	bool want_rtmps = QString::fromStdString(user_server).startsWith("rtmps", Qt::CaseInsensitive);
	QString url, key = QString::fromStdString(user_key);
	for (int pass = 0; pass < 2 && url.isEmpty(); pass++) {
		for (const QJsonValue &e : endpoints) {
			QString proto = e["protocol"].toString();
			if (!proto.startsWith("RTMP", Qt::CaseInsensitive))
				continue;
			bool rtmps = proto.compare("RTMPS", Qt::CaseInsensitive) == 0;
			if (pass == 0 && rtmps != want_rtmps)
				continue; // first pass: the scheme the destination was set up with
			url = e["url_template"].toString();
			QString auth = e["authentication"].toString();
			if (!auth.isEmpty())
				key = auth;
			break;
		}
	}
	if (url.isEmpty())
		return false;

	QString server = url;
	int cut = server.indexOf("/{stream_key}");
	if (cut >= 0)
		server.truncate(cut);

	QUrlQuery user_query{QUrl{QString::fromStdString(user_key)}};
	QUrl parsed_key{key};
	QUrlQuery query{QUrl{url}};
	for (const auto &[k, v] : user_query.queryItems())
		query.addQueryItem(k, v);
	if (!config_id.empty())
		query.addQueryItem("clientConfigId", QString::fromStdString(config_id));
	parsed_key.setQuery(query);

	out.server = server.toStdString();
	out.key = parsed_key.toString().toStdString();
	return true;
}

bool fetch(const std::string &url, const std::string &body, const std::string &key, const std::string &user_server,
	   Config &out, std::string &err)
{
	st::HttpResult r = st::http("POST", url, {"Content-Type: application/json"}, body, 8);
	if (r.status == 0) {
		err = "Couldn't reach Twitch to ask for its tracks" + (r.error.empty() ? std::string() : ": " + r.error);
		return false;
	}
	QJsonParseError pe;
	QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(r.body), &pe);
	if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
		err = "Twitch's answer about the tracks wasn't readable (HTTP " + std::to_string(r.status) + ")";
		return false;
	}
	QJsonObject o = doc.object();

	QJsonArray encs = o["encoder_configurations"].toArray();
	QJsonObject status = o["status"].toObject();
	QString result = status["result"].toString();
	std::string message = plain(status["html_en_us"].toString());
	// An error, or a warning with no tracks (e.g. this channel can't use it): one track instead.
	if (result == "error" || encs.isEmpty()) {
		// (never the body: it can carry the key)
		obs_log(LOG_WARNING, "Enhanced Broadcasting refused: HTTP %ld, status '%s', %d video track(s)", r.status,
			result.toUtf8().constData(), (int)encs.size());
		if (!message.empty())
			err = message;
		else if (!r.ok())
			err = "Twitch didn't give any tracks (HTTP " + std::to_string(r.status) + ")";
		else
			err = "Twitch didn't give any tracks";
		return false;
	}
	if (result == "warning" && !message.empty())
		out.warning = message;
	else if (!result.isEmpty() && result != "success" && result != "warning")
		out.warning = "Twitch answered with an unknown status";

	out.config_id = o["meta"].toObject()["config_id"].toString().toStdString();

	for (const QJsonValue &e : encs) {
		if (e["canvas_index"].toInt(0) != 0) {
			err = "Twitch asked for a second canvas, which Multistream doesn't make";
			return false;
		}
		Video v;
		v.type = e["type"].toString().toStdString();
		v.width = (uint32_t)e["width"].toInt();
		v.height = (uint32_t)e["height"].toInt();
		QJsonObject fps = e["framerate"].toObject();
		v.fps_num = (uint32_t)fps["numerator"].toInt();
		v.fps_den = (uint32_t)fps["denominator"].toInt();
		v.scale = enum_of(e["gpu_scale_type"], SCALES, OBS_SCALE_BICUBIC);
		v.colorspace = enum_of(e["colorspace"], SPACES, VIDEO_CS_709);
		v.range = enum_of(e["range"], RANGES, VIDEO_RANGE_PARTIAL);
		v.format = enum_of(e["format"], FORMATS, VIDEO_FORMAT_NV12);
		v.settings = json_text(e["settings"]);
		if (v.type.empty() || !v.width || !v.height) {
			err = "Twitch's track list was incomplete";
			return false;
		}
		out.video.push_back(std::move(v));
	}
	if (out.video.size() > MAX_OUTPUT_VIDEO_ENCODERS)
		out.video.resize(MAX_OUTPUT_VIDEO_ENCODERS);

	for (const QJsonValue &a : o["audio_configurations"].toObject()["live"].toArray()) {
		Audio au;
		au.channels = (uint32_t)a["channels"].toInt(2);
		au.settings = json_text(a["settings"]);
		out.audio.push_back(std::move(au));
	}
	if (out.audio.empty()) {
		err = "Twitch's track list had no audio";
		return false;
	}
	if (out.audio.size() > MAX_OUTPUT_AUDIO_ENCODERS)
		out.audio.resize(MAX_OUTPUT_AUDIO_ENCODERS);

	if (!make_service(o["ingest_endpoints"].toArray(), key, user_server, out.config_id, out)) {
		err = "Twitch didn't say where to send the tracks";
		return false;
	}
	obs_log(LOG_INFO, "Enhanced Broadcasting: config %s, %zu video track(s), ingest %s", out.config_id.c_str(),
		out.video.size(), out.server.c_str());
	return true;
}

std::string describe(const Config &c)
{
	std::string s;
	int64_t kbps = 0;
	for (auto &v : c.video) {
		if (!s.empty())
			s += " · ";
		s += std::to_string(v.height) + "p";
		if (v.fps_num && v.fps_den)
			s += std::to_string((v.fps_num + v.fps_den / 2) / v.fps_den);
		QJsonObject set = QJsonDocument::fromJson(QByteArray::fromStdString(v.settings)).object();
		kbps += set["bitrate"].toInteger();
	}
	if (kbps > 0)
		s += QString(", %1 Mb/s in all").arg((double)kbps / 1000.0, 0, 'f', 1).toStdString();
	return s;
}

} // namespace ms::mt
