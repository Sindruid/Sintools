// YouTube's live chat (see youtube.hpp). The reader is OBSPETS' (obspet/plugin/src/hub.cpp,
// youtube_loop), with Sintools' sign-in, and it steps aside while OBSPETS reads the same channel.
#include "youtube.hpp"
#include "account.hpp" // (obs-shared/sintools-chat/: ask_one, broadcast)
#include "feed.hpp"    // (on_ui)
#include "net.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <callback/signal.h>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace yt {

namespace {

const double LOOK_START = 15;    // s after OBS starts streaming: the first look (YouTube takes a while to show it live)
const double LOOK_MIN = 20;      // s between looks while OBS streams and nothing is live yet: at first,
const double LOOK_MAX = 300;     // ... growing to this (a quarter of the time streamed so far: OBS may stream elsewhere)
const double AFTER_STREAM = 600; // s after OBS stops streaming that the chat closes (a broadcast can outlive the stream)
const double SUBS_EVERY = 60;    // s between looks for new subscribers while live
const double OTHER_EVERY = 15;   // s between asking whether OBSPETS reads the channel now
const double CHAT_ID_KEEP = 120; // s a chat id found for Chat+ is used before asking again
const size_t RECENT = 50;        // lines kept for a chat that just started

std::thread g_thread;
std::atomic<bool> g_stop{false};
std::mutex g_nap_m;
std::condition_variable g_nap_cv;

std::mutex g_m; // everything below
std::string g_state;
bool g_reading = false;
std::deque<std::string> g_recent;
std::set<std::string> g_seen, g_subs;
std::string g_chat;        // the chat being read
std::string g_found_chat;  // ... or one found for Chat+ while OBSPETS reads
double g_found_at = -1e9;

std::map<int, std::function<void(const QString &, const QJsonObject &)>> g_listeners; // UI thread
int g_next_listener = 1;
bool g_connected = false;

double now_s()
{
	using namespace std::chrono;
	return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string dump(const QJsonObject &o)
{
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

QJsonObject jobj(const std::string &s)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(s)).object();
}

std::string esc(const std::string &s)
{
	return QUrl::toPercentEncoding(QString::fromStdString(s)).toStdString();
}

// waits `s`, or less when OBS is closing or `go` says to stop
void nap(double s, const std::function<bool()> &go = nullptr)
{
	double until = now_s() + s;
	while (!g_stop && (!go || go()) && now_s() < until) {
		std::unique_lock<std::mutex> l(g_nap_m);
		double left = std::min(0.25, until - now_s());
		if (left > 0)
			g_nap_cv.wait_for(l, std::chrono::milliseconds((int)(left * 1000) + 1), [] { return g_stop.load(); });
	}
}

void set_state(const std::string &to, bool reading)
{
	bool changed;
	{
		std::lock_guard<std::mutex> g(g_m);
		changed = g_state != to || g_reading != reading;
		g_state = to;
		g_reading = reading;
		if (!reading) {
			g_recent.clear();
			g_chat.clear();
		}
	}
	if (changed) {
		st::info("YouTube: %s", !reading ? "not reading the chat" : ("chat " + to).c_str());
		ov::on_ui([] { ov::account_dirty(); }); // (every chat asks for the state again)
	}
}

// The signed-in channel's handle (lower case), "" = signed out
std::string my_login()
{
	si::Service &s = si::Service::get();
	return s.signed_in(si::YOUTUBE) ? s.login(si::YOUTUBE).toLower().toStdString() : std::string();
}

// What OBSPETS does with YouTube: whether it reads `login`'s chat, whether it broadcasts new
// subscribers too (after 0.17.2), and its chat's state
struct Other {
	bool reads = false, follows = false;
	std::string state;
};
Other other(const std::string &login)
{
	Other o;
	if (login.empty() || !obs_get_module("obspet"))
		return o;
	QJsonObject a = jobj(ov::ask_one("obspet", "account"));
	o.reads = a.value("yt_login").toString().toLower().toStdString() == login;
	o.follows = a.value("yt_follows").toBool();
	o.state = a.value("yt_state").toString().toStdString();
	return o;
}

// A call to YouTube with Sintools' sign-in; renews the token once on a 401. -> HTTP status
long api(const std::string &method, const std::string &path, const std::string &body, std::string *out)
{
	std::string stale;
	for (int attempt = 0; attempt < 2; attempt++) {
		si::Service::Token t;
		auto tr = si::Service::get().token(si::YOUTUBE, stale, t);
		if (tr == si::Service::TokenResult::SignedOut)
			return 401;
		if (tr != si::Service::TokenResult::Ok || t.access.empty())
			return 0;
		std::vector<std::string> hs = {"Authorization: Bearer " + t.access, "Accept: application/json"};
		if (!body.empty())
			hs.push_back("Content-Type: application/json");
		st::HttpResult r = st::http(method, si::youtube_api() + path, hs, body);
		if (r.status == 401 && attempt == 0) {
			stale = t.access;
			continue;
		}
		if (out)
			*out = r.body;
		return r.status;
	}
	return 401;
}

bool safe_id(const std::string &s)
{
	if (s.empty() || s.size() > 256)
		return false;
	for (unsigned char c : s)
		if (!isalnum(c) && c != '-' && c != '_' && c != '.' && c != '=')
			return false;
	return true;
}

// The live broadcast's chat id: "" with *status 200 when nothing is live (an upcoming broadcast has
// a chat too, but nobody's there yet)
std::string find_chat(long *status, std::string *body)
{
	*status = api("GET", "/liveBroadcasts?part=snippet&broadcastStatus=active&broadcastType=all&maxResults=5", "", body);
	if (*status != 200) {
		if (*status)
			st::warn("YouTube: looking for a live broadcast: HTTP %ld %.300s", *status, body->c_str());
		return "";
	}
	for (auto v : jobj(*body).value("items").toArray()) {
		std::string id = v.toObject().value("snippet").toObject().value("liveChatId").toString().toStdString();
		if (safe_id(id))
			return id;
	}
	return "";
}

// New subscribers since the last look (only those who show their subscriptions: YouTube hides the
// rest). The first look only learns who's there already.
void new_subscribers(bool first)
{
	std::string out;
	long status = api("GET", "/subscriptions?part=subscriberSnippet&myRecentSubscribers=true&maxResults=50", "", &out);
	if (status != 200) {
		if (status)
			st::warn("YouTube: looking for new subscribers: HTTP %ld %.200s", status, out.c_str());
		return;
	}
	std::vector<QJsonObject> fresh;
	{
		std::lock_guard<std::mutex> g(g_m);
		bool learning = first || g_subs.empty();
		for (auto v : jobj(out).value("items").toArray()) {
			QJsonObject sn = v.toObject().value("subscriberSnippet").toObject();
			std::string cid = sn.value("channelId").toString().toStdString();
			if (cid.empty() || !g_subs.insert(cid).second || learning)
				continue;
			fresh.push_back(QJsonObject{{"user", sn.value("title").toString()},
						    {"uid", QString::fromStdString(cid)},
						    {"ts", (double)QDateTime::currentMSecsSinceEpoch()}});
		}
		if (g_subs.size() > 5000)
			g_subs.clear();
	}
	// (newest first in YouTube's list: the oldest new one first here)
	for (auto it = fresh.rbegin(); it != fresh.rend(); ++it) {
		st::info("YouTube: new subscriber %s", it->value("user").toString().toUtf8().constData());
		ov::broadcast("youtube_follow", dump(*it));
	}
}

// Hands each whole JSON object in a stream to `f`: YouTube's stream is an array of them sent bit by
// bit ([{...},\n{...}...]); what's between objects (brackets, commas) is skipped.
struct JsonObjects {
	std::string buf;
	size_t i = 0, start = std::string::npos;
	int depth = 0;
	bool in_str = false, esc = false;
	bool feed(const char *p, size_t n, const std::function<bool(const std::string &)> &f)
	{
		buf.append(p, n);
		for (; i < buf.size(); i++) {
			char c = buf[i];
			if (in_str) {
				if (esc)
					esc = false;
				else if (c == '\\')
					esc = true;
				else if (c == '"')
					in_str = false;
				continue;
			}
			if (c == '"' && depth > 0) {
				in_str = true;
			} else if (c == '{') {
				if (depth++ == 0)
					start = i;
			} else if (c == '}' && depth > 0 && --depth == 0) {
				std::string obj = buf.substr(start, i + 1 - start);
				buf.erase(0, i + 1);
				i = (size_t)-1; // (++ in the loop: 0)
				start = std::string::npos;
				if (!f(obj))
					return false;
			}
		}
		if (depth == 0) { // (nothing open: what's left is only brackets and commas)
			buf.clear();
			i = 0;
		}
		return buf.size() < (8u << 20); // (one item is never this big)
	}
};

// A message (mid) or everything a viewer (user_id) said is gone: off the recent lines, and struck in
// every chat in OBS
void gone(const std::string &mid, const std::string &user_id)
{
	{
		std::lock_guard<std::mutex> g(g_m);
		g_recent.erase(std::remove_if(g_recent.begin(), g_recent.end(),
					      [&](const std::string &l) {
						      return (!mid.empty() && l.find("\"id\":\"" + mid + "\"") != std::string::npos) ||
							     (!user_id.empty() && l.find("\"uid\":\"" + user_id + "\"") != std::string::npos);
					      }),
			       g_recent.end());
	}
	ov::broadcast("youtube_gone",
		      dump(QJsonObject{{"id", QString::fromStdString(mid)}, {"uid", QString::fromStdString(user_id)}}));
}

// One chat item. `old`: it came before this OBS was listening (the stream starts with the last
// messages): chats show it, nothing counts it.
void item(const QJsonObject &it, bool old)
{
	std::string id = it.value("id").toString().toStdString();
	QJsonObject sn = it.value("snippet").toObject(), au = it.value("authorDetails").toObject();
	if (sn.isEmpty())
		return;
	QString type = sn.value("type").toString();
	if (type != "tombstone") { // (a tombstone has the id of the message it replaces)
		std::lock_guard<std::mutex> g(g_m);
		if (!id.empty() && !g_seen.insert(id).second)
			return; // (a reconnect sent it again, or a Jewels combo counted up: once is enough)
		if (g_seen.size() > 20000)
			g_seen.clear();
	}
	QString who = au.value("displayName").toString(), uid = au.value("channelId").toString();

	auto line = [&](const QString &kind, const QString &text, const QString &amount = {}, int tier = 0,
			const QJsonObject &more = {}) {
		QJsonObject l{{"id", QString::fromStdString(id)},
			      {"uid", uid},
			      {"user", who},
			      {"text", text},
			      {"kind", kind},
			      {"owner", au.value("isChatOwner").toBool()},
			      {"mod", au.value("isChatModerator").toBool()},
			      {"member", au.value("isChatSponsor").toBool()},
			      {"verified", au.value("isVerified").toBool()}};
		if (!amount.isEmpty())
			l["amount"] = amount;
		if (tier)
			l["tier"] = tier;
		for (auto k = more.begin(); k != more.end(); ++k)
			l[k.key()] = k.value();
		if (old)
			l["old"] = true;
		QDateTime at = QDateTime::fromString(sn.value("publishedAt").toString(), Qt::ISODateWithMs);
		l["ts"] = (double)(at.isValid() ? at.toMSecsSinceEpoch() : QDateTime::currentMSecsSinceEpoch());
		std::string json = dump(l);
		{
			std::lock_guard<std::mutex> g(g_m);
			g_recent.push_back(json);
			while (g_recent.size() > RECENT)
				g_recent.pop_front();
		}
		ov::broadcast("youtube", "{\"lines\":[" + json + "]}");
	};
	if (type == "textMessageEvent") {
		QString text = sn.value("textMessageDetails").toObject().value("messageText").toString();
		line("chat", text.isEmpty() ? sn.value("displayMessage").toString() : text);
	} else if (type == "superChatEvent" || type == "superStickerEvent") {
		bool sticker = type == "superStickerEvent";
		QJsonObject dd = sn.value(sticker ? "superStickerDetails" : "superChatDetails").toObject();
		if (dd.isEmpty())
			return;
		QString text = sticker ? dd.value("superStickerMetadata").toObject().value("altText").toString()
				       : dd.value("userComment").toString();
		line(sticker ? "sticker" : "superchat", text, dd.value("amountDisplayString").toString(), dd.value("tier").toInt(),
		     QJsonObject{{"micros", dd.value("amountMicros").toVariant().toDouble()},
				 {"currency", dd.value("currency").toString()}});
	} else if (type == "giftEvent") { // Jewels gifts
		QJsonObject dd = sn.value("giftDetails").toObject();
		QString name = dd.value("altText").toString();
		if (name.isEmpty())
			name = dd.value("giftName").toString();
		long long jewels = dd.value("jewelsAmount").toVariant().toLongLong() *
				   std::max<long long>(1, dd.value("comboCount").toVariant().toLongLong());
		line("gift", name.isEmpty() ? sn.value("displayMessage").toString() : "sent " + name, {}, 0,
		     QJsonObject{{"jewels", (double)jewels}});
	} else if (type == "newSponsorEvent") {
		QJsonObject dd = sn.value("newSponsorDetails").toObject();
		QString level = dd.value("memberLevelName").toString();
		bool upgrade = dd.value("isUpgrade").toBool();
		line("member", upgrade ? "upgraded to " + (level.isEmpty() ? QString("a new level") : level)
				       : "became a member" + (level.isEmpty() ? QString() : " (" + level + ")"),
		     {}, 0, QJsonObject{{"level", level}});
	} else if (type == "memberMilestoneChatEvent") {
		QJsonObject dd = sn.value("memberMilestoneChatDetails").toObject();
		long long months = dd.value("memberMonth").toVariant().toLongLong();
		line("milestone", dd.value("userComment").toString(),
		     months > 0 ? QString("Member for %1 %2").arg(months).arg(months == 1 ? "month" : "months") : QString(), 0,
		     QJsonObject{{"months", (double)months}, {"level", dd.value("memberLevelName").toString()}});
	} else if (type == "membershipGiftingEvent") {
		QJsonObject dd = sn.value("membershipGiftingDetails").toObject();
		long long n = std::max(1LL, dd.value("giftMembershipsCount").toVariant().toLongLong());
		line("gifting", QString("gifted %1 %2").arg(n).arg(n == 1 ? "membership" : "memberships"), {}, 0,
		     QJsonObject{{"count", (double)n}, {"level", dd.value("giftMembershipsLevelName").toString()}});
	} else if (type == "tombstone") { // a message that was deleted (the item has the deleted one's id)
		gone(id, "");
	} else if (type == "messageDeletedEvent") {
		std::string mid = sn.value("messageDeletedDetails").toObject().value("deletedMessageId").toString().toStdString();
		if (!mid.empty())
			gone(mid, "");
	} else if (type == "userBannedEvent") { // bans and timeouts
		QJsonObject bu = sn.value("userBannedDetails").toObject().value("bannedUserDetails").toObject();
		if (!bu.isEmpty())
			gone("", bu.value("channelId").toString().toStdString());
	}
	// (giftMembershipReceivedEvent: the gifting event counts it; polls; members-only mode)
}

void loop()
{
	double retry = 5;
	bool streaming_was = obs_frontend_streaming_active();
	double stream_since = now_s();
	std::string looked_for; // a look has been answered for this sign-in
	bool flagged = false;   // ... and YouTube refused it (quota, not_enabled, error): that state stays shown
	double subs_alone_at = -1e9;
	bool subs_alone_first = true;
	while (!g_stop) {
		std::string login = my_login();
		if (login.empty()) {
			set_state("", false);
			looked_for.clear();
			nap(1);
			continue;
		}
		// OBSPETS reads this channel: listen to it instead. Only new subscribers are left to look for,
		// while it's live, if it doesn't broadcast them (0.17.2 and older).
		Other o = other(login);
		if (o.reads) {
			set_state("", false);
			if (!o.follows && o.state == "on_air" && now_s() - subs_alone_at >= SUBS_EVERY) {
				subs_alone_at = now_s();
				new_subscribers(subs_alone_first);
				subs_alone_first = false;
			} else if (o.state != "on_air") {
				subs_alone_first = true;
			}
			nap(5);
			continue;
		}
		subs_alone_first = true;

		double other_at = now_s();
		bool other_reads = false;
		auto same = [&] {
			if (g_stop || my_login() != login || other_reads)
				return false;
			if (now_s() - other_at >= OTHER_EVERY) {
				other_at = now_s();
				other_reads = other(login).reads;
				if (other_reads)
					st::info("YouTube: OBSPETS reads this channel's chat now, so Sintools stops reading it");
			}
			return !other_reads;
		};
		auto streaming = [&] {
			bool on = obs_frontend_streaming_active();
			if (on && !streaming_was)
				stream_since = now_s();
			streaming_was = on;
			return on;
		};
		// waits `s`, or less once OBS starts streaming (the broadcast is about to go live)
		auto wait = [&](double s) {
			double until = now_s() + s;
			while (same() && now_s() < until) {
				bool was = streaming_was;
				if (streaming() && !was)
					until = std::min(until, now_s() + LOOK_START);
				nap(1);
			}
		};

		// 0. looked once already and OBS isn't streaming: no calls until it does
		if (looked_for == login && !streaming()) {
			if (!flagged)
				set_state("idle", true);
			while (same() && !streaming())
				nap(1);
			if (same())
				wait(LOOK_START);
			continue;
		}

		// 1. the live broadcast's chat
		long status = 0;
		std::string body;
		std::string chat = find_chat(&status, &body);
		if (!same())
			continue;
		if (status != 200) {
			// offline: again soon (longer each time). Refused: in 10 minutes. The allowance for the day
			// used up (Google's day ends at midnight Pacific time), or a channel that can't go live yet
			// (YouTube Studio turns live streaming on): in half an hour.
			if (status && status != 401)
				looked_for = login;
			flagged = status != 0;
			std::string state = "error";
			double pause = 600;
			if (!status) {
				pause = retry;
				retry = std::min(300.0, retry * 2);
			} else if (body.find("quotaExceeded") != std::string::npos || body.find("dailyLimitExceeded") != std::string::npos) {
				state = "quota";
				pause = 1800;
			} else if (body.find("liveStreamingNotEnabled") != std::string::npos) {
				state = "not_enabled";
				pause = 1800;
			} else if (status == 401) {
				pause = 5; // (signed out: the top of the loop sees it)
			}
			set_state(state, true);
			wait(pause);
			continue;
		}
		looked_for = login;
		flagged = false;
		retry = 5;
		if (chat.empty()) {
			if (streaming()) {
				set_state("looking", true);
				wait(std::clamp((now_s() - stream_since) / 4, LOOK_MIN, LOOK_MAX));
			} else {
				set_state("idle", true);
			}
			continue; // (not streaming: step 0 waits for it)
		}

		// 2. its chat, streamed; on a dropped connection it goes on from where it was
		st::info("YouTube: reading the live chat");
		{
			std::lock_guard<std::mutex> g(g_m);
			g_chat = chat;
		}
		set_state("on_air", true);
		std::string page;
		double subs_at = -1e9;
		bool subs_first = true, poll = false, ended = false, quota = false;
		int fails = 0;
		// OBS stopped streaming a while ago: close the chat. Only once OBS has streamed during it: a
		// stream that was live before OBS streamed comes from somewhere else, so it's read till it ends.
		bool obs_streamed = false;
		double obs_off_at = -1;
		auto obs_done = [&] {
			if (obs_frontend_streaming_active()) {
				obs_streamed = true;
				obs_off_at = -1;
				return false;
			}
			if (!obs_streamed)
				return false;
			if (obs_off_at < 0)
				obs_off_at = now_s();
			return now_s() - obs_off_at >= AFTER_STREAM;
		};
		auto subs_due = [&] {
			if (now_s() - subs_at < SUBS_EVERY)
				return;
			subs_at = now_s();
			bool first = subs_first;
			subs_first = false;
			new_subscribers(first);
		};
		std::string stale;
		while (same() && !ended) {
			if (obs_done()) {
				st::info("YouTube: OBS stopped streaming %.0f min ago, so Sintools stopped reading the live chat",
					 AFTER_STREAM / 60);
				break;
			}
			subs_due();
			std::string q = "?liveChatId=" + esc(chat) + "&part=snippet,authorDetails&maxResults=200" +
					(page.empty() ? "" : "&pageToken=" + esc(page));
			JsonObjects objs;
			long poll_ms = 0;
			// The first answer to a request with no page token is the chat's backlog (its last
			// messages): shown in chats, not counted. After that, everything is new.
			bool backlog = page.empty();
			auto take = [&](const std::string &json) {
				QJsonObject d = jobj(json);
				if (d.isEmpty())
					return true;
				QString next = d.value("nextPageToken").toString();
				if (!next.isEmpty())
					page = next.toStdString();
				poll_ms = (long)d.value("pollingIntervalMillis").toDouble();
				for (auto v : d.value("items").toArray()) {
					QJsonObject it = v.toObject();
					if (it.value("snippet").toObject().value("type").toString() == "chatEndedEvent")
						ended = true;
					item(it, backlog);
				}
				backlog = false;
				if (!d.value("offlineAt").toString().isEmpty())
					ended = true;
				return !ended;
			};
			si::Service::Token t;
			auto tr = si::Service::get().token(si::YOUTUBE, stale, t);
			stale.clear();
			if (tr == si::Service::TokenResult::SignedOut)
				break;
			if (tr != si::Service::TokenResult::Ok || t.access.empty()) {
				nap(5, same);
				continue;
			}
			std::vector<std::string> hs = {"Authorization: Bearer " + t.access, "Accept: application/json"};
			st::HttpResult r;
			if (!poll) {
				r = st::http_stream(
					si::youtube_api() + "/liveChat/messages/stream" + q, hs,
					[&](const char *p, size_t n) { return objs.feed(p, n, take); },
					[&] {
						subs_due();
						return same() && !obs_done();
					},
					300); // (a quiet chat may send nothing for minutes: each new stream costs quota)
			} else {
				// (the stream isn't there: ask for what's new every few seconds instead, as YouTube says)
				r = st::http("GET", si::youtube_api() + "/liveChat/messages" + q, hs);
				if (r.ok())
					take(r.body);
			}
			if (!same())
				break;
			if (r.status == 401 && ++fails < 4) {
				stale = t.access; // (renew it)
				continue;
			}
			if (r.status == 404 && !poll && r.body.find("liveChatNotFound") == std::string::npos) {
				st::warn("YouTube: the chat stream isn't there (HTTP 404); asking for chat every few seconds instead");
				poll = true;
				continue;
			}
			if (r.status == 403 && (r.body.find("quotaExceeded") != std::string::npos ||
						r.body.find("dailyLimitExceeded") != std::string::npos)) {
				st::warn("YouTube: today's allowance is used up");
				set_state("quota", true);
				quota = flagged = true;
				wait(1800);
				break;
			}
			if (r.status == 403 || r.status == 404 || r.status == 410) { // the chat ended, or was turned off
				st::info("YouTube: the live chat ended (HTTP %ld)", r.status);
				break;
			}
			if (r.ok() || r.error == "stopped") {
				fails = 0;
				if (poll)
					nap(std::max(5000L, poll_ms) / 1000.0, same);
				else
					nap(1, same); // (the server closed a stream that was fine: open the next one)
				continue;
			}
			st::warn("YouTube: chat stream ended (HTTP %ld %s %.200s)", r.status, r.error.c_str(), r.body.c_str());
			if (++fails >= 4)
				break; // (look at the broadcast again: it may be over)
			nap(std::min(60, 2 << fails), same);
		}
		{
			std::lock_guard<std::mutex> g(g_m);
			g_subs.clear();
			g_chat.clear();
		}
		if (same() && !quota && streaming()) {
			set_state("looking", true);
			wait(10);
		}
	}
	set_state("", false);
}

void on_signal(void *, calldata_t *cd)
{
	const char *call = calldata_string(cd, "call");
	const char *args = calldata_string(cd, "args");
	if (!call || !args)
		return;
	QString c = QString::fromUtf8(call);
	if (c != "youtube" && c != "youtube_gone" && c != "youtube_follow" && c != "account_changed")
		return;
	QJsonObject o = QJsonDocument::fromJson(QByteArray(args)).object();
	ov::on_ui([c, o] {
		auto copy = g_listeners; // (a listener may unlisten)
		for (auto &[id, fn] : copy)
			if (g_listeners.count(id))
				fn(c, o);
	});
}

} // namespace

void removed(const QString &message_id, const QString &channel_id)
{
	if (!message_id.isEmpty() || !channel_id.isEmpty())
		gone(message_id.toStdString(), channel_id.toStdString());
}

void start()
{
	if (g_thread.joinable())
		return;
	g_stop = false;
	if (signal_handler_t *sh = obs_get_signal_handler()) {
		// (the chat engine declared it at load)
		signal_handler_connect(sh, "sintools_chat_broadcast", on_signal, nullptr);
		g_connected = true;
	}
	g_thread = std::thread(loop);
}

void stop()
{
	g_stop = true;
	{
		std::lock_guard<std::mutex> l(g_nap_m);
	}
	g_nap_cv.notify_all();
	if (g_thread.joinable())
		g_thread.join();
	if (g_connected) {
		if (signal_handler_t *sh = obs_get_signal_handler())
			signal_handler_disconnect(sh, "sintools_chat_broadcast", on_signal, nullptr);
		g_connected = false;
	}
	g_listeners.clear();
}

std::string state()
{
	std::lock_guard<std::mutex> g(g_m);
	return g_reading ? g_state : std::string();
}

std::string recent_json()
{
	std::lock_guard<std::mutex> g(g_m);
	if (!g_reading)
		return "";
	std::string o = "{\"lines\":[";
	bool first = true;
	for (auto &l : g_recent) {
		o += (first ? "" : ",") + l;
		first = false;
	}
	return o + "]}";
}

std::string chat_id(bool fresh)
{
	{
		std::lock_guard<std::mutex> g(g_m);
		if (!fresh && !g_chat.empty())
			return g_chat;
		if (!fresh && !g_found_chat.empty() && now_s() - g_found_at < CHAT_ID_KEEP)
			return g_found_chat;
	}
	long status = 0;
	std::string body;
	std::string id = find_chat(&status, &body);
	std::lock_guard<std::mutex> g(g_m);
	if (status == 200) {
		g_found_chat = id;
		g_found_at = now_s();
	}
	return id;
}

int listen(std::function<void(const QString &, const QJsonObject &)> fn)
{
	int id = g_next_listener++;
	g_listeners[id] = std::move(fn);
	return id;
}

void unlisten(int id)
{
	g_listeners.erase(id);
}

QString plain_name(const QString &display)
{
	return display.startsWith('@') ? display.mid(1) : display;
}

} // namespace yt
