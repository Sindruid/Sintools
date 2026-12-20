// YouTube live chat from the public chat page (see yt-web.hpp).
#include "yt-web.hpp"
#include "net.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ytweb {

namespace {

const char *const SITE = "https://www.youtube.com";
// A browser's: YouTube serves a different page (or none) to clients it doesn't know. The cookies
// answer the EU consent page, which would come instead of the page otherwise.
const std::vector<std::string> &headers()
{
	static const std::vector<std::string> h = {
		"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
		"Accept-Language: en-US,en;q=0.9", "Cookie: SOCS=CAI; CONSENT=YES+1"};
	return h;
}

std::string dump(const QJsonObject &o)
{
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

bool id_char(char c)
{
	return isalnum((unsigned char)c) || c == '-' || c == '_';
}

void say(std::string *why, const std::string &s)
{
	if (why)
		*why = s;
}

// The JSON object that starts at `from` in `s` (strings and their escapes respected) -> its end + 1, or 0
size_t object_end(const std::string &s, size_t from)
{
	int depth = 0;
	bool in_str = false, esc = false;
	for (size_t i = from; i < s.size(); i++) {
		char c = s[i];
		if (in_str) {
			if (esc)
				esc = false;
			else if (c == '\\')
				esc = true;
			else if (c == '"')
				in_str = false;
		} else if (c == '"') {
			in_str = true;
		} else if (c == '{') {
			depth++;
		} else if (c == '}' && --depth == 0) {
			return i + 1;
		}
	}
	return 0;
}

// `var name = {...}` or `window["name"] = {...}` in a page -> that object
QJsonObject page_object(const std::string &page, const char *name)
{
	for (std::string mark : {std::string("window[\"") + name + "\"] = ", std::string("var ") + name + " = ",
				 std::string(name) + " = "}) {
		size_t at = page.find(mark);
		if (at == std::string::npos)
			continue;
		size_t from = at + mark.size();
		if (from >= page.size() || page[from] != '{')
			continue;
		size_t end = object_end(page, from);
		if (!end)
			return {};
		return QJsonDocument::fromJson(QByteArray(page.data() + from, (int)(end - from))).object();
	}
	return {};
}

// "key":"value" in a page (the first one) -> value
std::string page_string(const std::string &page, const std::string &key)
{
	std::string mark = "\"" + key + "\":\"";
	size_t at = page.find(mark);
	if (at == std::string::npos)
		return "";
	at += mark.size();
	size_t end = page.find('"', at);
	return end == std::string::npos || end - at > 200 ? "" : page.substr(at, end - at);
}

// {simpleText} or {runs: [{text} | {emoji}]} -> plain text. A custom emoji is its :shortcut:, as the
// Data API sends it; a standard one is the character itself.
QString text_of(const QJsonValue &v)
{
	QJsonObject o = v.toObject();
	if (o.contains("simpleText"))
		return o.value("simpleText").toString();
	QString out;
	for (auto r : o.value("runs").toArray()) {
		QJsonObject run = r.toObject();
		if (run.contains("text")) {
			out += run.value("text").toString();
		} else if (run.contains("emoji")) {
			QJsonObject e = run.value("emoji").toObject();
			QJsonArray sc = e.value("shortcuts").toArray();
			if (e.value("isCustomEmoji").toBool() && !sc.isEmpty())
				out += sc.first().toString();
			else if (!e.value("emojiId").toString().isEmpty() && !e.value("isCustomEmoji").toBool())
				out += e.value("emojiId").toString();
			else if (!sc.isEmpty())
				out += sc.first().toString();
		}
	}
	return out;
}

QString published(const QJsonObject &r)
{
	qint64 us = r.value("timestampUsec").toString().toLongLong();
	QDateTime at = us > 0 ? QDateTime::fromMSecsSinceEpoch(us / 1000).toUTC() : QDateTime::currentDateTimeUtc();
	return at.toString(Qt::ISODateWithMs);
}

// The author's part of a renderer, as the Data API's authorDetails
QJsonObject author(const QJsonObject &r)
{
	QJsonObject a{{"displayName", text_of(r.value("authorName")).trimmed()},
		      {"channelId", r.value("authorExternalChannelId").toString()},
		      {"isChatOwner", false},
		      {"isChatModerator", false},
		      {"isChatSponsor", false},
		      {"isVerified", false}};
	for (auto b : r.value("authorBadges").toArray()) {
		QJsonObject br = b.toObject().value("liveChatAuthorBadgeRenderer").toObject();
		QString icon = br.value("icon").toObject().value("iconType").toString();
		if (icon == "OWNER")
			a["isChatOwner"] = true;
		else if (icon == "MODERATOR")
			a["isChatModerator"] = true;
		else if (icon == "VERIFIED" || icon == "CHECK_CIRCLE_THICK")
			a["isVerified"] = true;
		else if (br.contains("customThumbnail")) // (a member's badge is the channel's own picture)
			a["isChatSponsor"] = true;
	}
	return a;
}

// A Super Chat's tier (1-7, as the Data API has it) from the colour YouTube paints it
int tier_of(const QJsonObject &r)
{
	static const unsigned TIERS[] = {0xFF1565C0, 0xFF00B8D4, 0xFF00BFA5, 0xFFFFB300, 0xFFE65100, 0xFFC2185B, 0xFFD00000};
	double c = r.value("headerBackgroundColor").toDouble(-1);
	if (c < 0)
		c = r.value("backgroundColor").toDouble(-1);
	if (c < 0)
		return 0;
	unsigned v = (unsigned)(long long)c;
	int best = 0;
	long best_d = -1;
	for (int i = 0; i < 7; i++) {
		long d = 0;
		for (int sh = 0; sh < 24; sh += 8) {
			long x = (long)((v >> sh) & 0xFF) - (long)((TIERS[i] >> sh) & 0xFF);
			d += x * x;
		}
		if (best_d < 0 || d < best_d) {
			best_d = d;
			best = i + 1;
		}
	}
	return best;
}

QJsonObject paid(const QJsonObject &r)
{
	QString amount = text_of(r.value("purchaseAmountText"));
	double v = 0;
	std::string cur;
	parse_amount(amount.toStdString(), &v, &cur);
	return QJsonObject{{"amountDisplayString", amount},
			   {"amountMicros", QString::number((qint64)std::llround(v * 1e6))},
			   {"currency", QString::fromStdString(cur)},
			   {"tier", tier_of(r)}};
}

int first_number(const QString &s)
{
	QRegularExpressionMatch m = QRegularExpression("(\\d[\\d,.]*)").match(s);
	if (!m.hasMatch())
		return 0;
	QString d = m.captured(1);
	d.remove(',').remove('.');
	return d.toInt();
}

// One chat action -> the Data API's items (none for what the API doesn't have either)
void convert(const QJsonObject &action, std::vector<std::string> *out)
{
	auto id_of = [](const QJsonObject &r) { return r.value("id").toString(); };
	auto item = [&](const QString &id, const QJsonObject &author_details, const QString &type, const QString &published_at,
			const QString &details_key = {}, const QJsonObject &details = {}, const QString &display = {}) {
		QJsonObject sn{{"type", type}, {"publishedAt", published_at}, {"displayMessage", display}};
		if (!details_key.isEmpty())
			sn[details_key] = details;
		QJsonObject it{{"id", id}, {"snippet", sn}};
		if (!author_details.isEmpty())
			it["authorDetails"] = author_details;
		out->push_back(dump(it));
	};
	QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);

	if (action.contains("addChatItemAction")) {
		QJsonObject it = action.value("addChatItemAction").toObject().value("item").toObject();
		if (it.contains("liveChatTextMessageRenderer")) {
			QJsonObject r = it.value("liveChatTextMessageRenderer").toObject();
			QString text = text_of(r.value("message"));
			item(id_of(r), author(r), "textMessageEvent", published(r), "textMessageDetails",
			     QJsonObject{{"messageText", text}}, text);
		} else if (it.contains("liveChatPaidMessageRenderer")) {
			QJsonObject r = it.value("liveChatPaidMessageRenderer").toObject();
			QJsonObject d = paid(r);
			d["userComment"] = text_of(r.value("message"));
			item(id_of(r), author(r), "superChatEvent", published(r), "superChatDetails", d);
		} else if (it.contains("liveChatPaidStickerRenderer")) {
			QJsonObject r = it.value("liveChatPaidStickerRenderer").toObject();
			QJsonObject d = paid(r);
			QString alt = r.value("sticker").toObject().value("accessibility").toObject()
					      .value("accessibilityData").toObject().value("label").toString();
			d["superStickerMetadata"] = QJsonObject{{"altText", alt}};
			item(id_of(r), author(r), "superStickerEvent", published(r), "superStickerDetails", d);
		} else if (it.contains("liveChatMembershipItemRenderer")) {
			QJsonObject r = it.value("liveChatMembershipItemRenderer").toObject();
			QString primary = text_of(r.value("headerPrimaryText")), sub = text_of(r.value("headerSubtext"));
			QJsonObject a = author(r);
			a["isChatSponsor"] = true;
			if (!primary.isEmpty()) { // "Member for 6 months" (+ the viewer's message)
				item(id_of(r), a, "memberMilestoneChatEvent", published(r), "memberMilestoneChatDetails",
				     QJsonObject{{"memberMonth", first_number(primary)},
						 {"userComment", text_of(r.value("message"))},
						 {"memberLevelName", sub}});
			} else { // "Welcome to <level>!", "New member", "Upgraded membership to <level>!"
				QString level;
				bool upgrade = sub.startsWith("Upgraded", Qt::CaseInsensitive);
				QRegularExpressionMatch m = QRegularExpression("(?:Welcome to|to) (.+?)!?$").match(sub);
				if (m.hasMatch())
					level = m.captured(1).trimmed();
				item(id_of(r), a, "newSponsorEvent", published(r), "newSponsorDetails",
				     QJsonObject{{"memberLevelName", level}, {"isUpgrade", upgrade}});
			}
		} else if (it.contains("liveChatSponsorshipsGiftPurchaseAnnouncementRenderer")) {
			QJsonObject r = it.value("liveChatSponsorshipsGiftPurchaseAnnouncementRenderer").toObject();
			QJsonObject h = r.value("header").toObject().value("liveChatSponsorshipsHeaderRenderer").toObject();
			h["authorExternalChannelId"] = r.value("authorExternalChannelId");
			int n = std::max(1, first_number(text_of(h.value("primaryText"))));
			item(id_of(r), author(h), "membershipGiftingEvent", published(r), "membershipGiftingDetails",
			     QJsonObject{{"giftMembershipsCount", n}, {"giftMembershipsLevelName", ""}});
		} else if (it.contains("giftMessageViewModel")) { // Jewels gifts: "sent Star"
			QJsonObject r = it.value("giftMessageViewModel").toObject();
			QString said = r.value("text").toObject().value("content").toString().trimmed();
			QString name = said.startsWith("sent ") ? said.mid(5) : said;
			QJsonObject a{{"displayName", r.value("authorName").toObject().value("content").toString().trimmed()},
				      {"channelId", ""}};
			item(id_of(r), a, "giftEvent", now, "giftDetails",
			     QJsonObject{{"giftName", name}, {"altText", name}, {"jewelsAmount", 0}, {"comboCount", 1}}, said);
		}
		return;
	}
	for (const char *k : {"markChatItemAsDeletedAction", "removeChatItemAction"}) {
		if (action.contains(k)) {
			QString target = action.value(k).toObject().value("targetItemId").toString();
			if (!target.isEmpty())
				item("del-" + target, {}, "messageDeletedEvent", now, "messageDeletedDetails",
				     QJsonObject{{"deletedMessageId", target}});
			return;
		}
	}
	for (const char *k : {"markChatItemsByAuthorAsDeletedAction", "removeChatItemByAuthorAction"}) {
		if (action.contains(k)) {
			QString who = action.value(k).toObject().value("externalChannelId").toString();
			if (!who.isEmpty())
				item("ban-" + who + "-" + QString::number(QDateTime::currentMSecsSinceEpoch()), {}, "userBannedEvent", now,
				     "userBannedDetails", QJsonObject{{"bannedUserDetails", QJsonObject{{"channelId", who}}}});
			return;
		}
	}
}

} // namespace

Live find_live(const std::string &channel, std::string *video, std::string *why, long long *viewers, long long *started)
{
	video->clear();
	if (viewers)
		*viewers = -1;
	if (started)
		*started = 0;
	std::string c = channel;
	if (!c.empty() && c[0] == '@')
		c.erase(0, 1);
	if (c.empty() || c.size() > 100 || !std::all_of(c.begin(), c.end(), [](char x) { return id_char(x) || x == '.'; })) {
		say(why, "no channel to look at");
		return Live::Failed;
	}
	// A channel id is UC + 22 characters; anything else is a handle
	bool is_id = c.size() == 24 && c.compare(0, 2, "UC") == 0;
	std::string url = std::string(SITE) + (is_id ? "/channel/" : "/@") + c + "/live";
	st::HttpResult r = st::http("GET", url, headers());
	if (r.status == 404) {
		say(why, "YouTube doesn't know the channel " + c);
		return Live::Failed;
	}
	if (!r.ok()) {
		say(why, "HTTP " + std::to_string(r.status) + " " + r.error);
		return Live::Failed;
	}
	// A live channel's /live is the live video's page; otherwise it's the channel's own page (or an
	// upcoming stream's, which isn't live yet)
	const std::string canon = "<link rel=\"canonical\" href=\"https://www.youtube.com/watch?v=";
	size_t at = r.body.find(canon);
	if (at == std::string::npos) {
		if (r.body.find("<link rel=\"canonical\"") == std::string::npos) {
			say(why, "YouTube's page wasn't the channel's (a consent or error page?)");
			return Live::Failed;
		}
		return Live::No;
	}
	std::string v = r.body.substr(at + canon.size(), 11);
	if (v.size() != 11 || !std::all_of(v.begin(), v.end(), id_char)) {
		say(why, "YouTube's page didn't name a video");
		return Live::Failed;
	}
	if (r.body.find("\"liveBroadcastDetails\":{\"isLiveNow\":true") == std::string::npos)
		return Live::No;
	*video = v;
	// "originalViewCount":"1234" (the "1,234 watching now" line); "startTimestamp":"2026-...+00:00"
	auto quoted = [&](const char *key) {
		std::string k = std::string("\"") + key + "\":\"";
		size_t a = r.body.find(k);
		if (a == std::string::npos)
			return std::string();
		a += k.size();
		size_t b = r.body.find('"', a);
		return b == std::string::npos || b - a > 64 ? std::string() : r.body.substr(a, b - a);
	};
	if (viewers) {
		std::string n = quoted("originalViewCount");
		if (!n.empty() && std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; }))
			*viewers = std::stoll(n);
	}
	if (started) {
		QDateTime t = QDateTime::fromString(QString::fromStdString(quoted("startTimestamp")), Qt::ISODate);
		if (t.isValid())
			*started = t.toMSecsSinceEpoch();
	}
	return Live::Yes;
}

bool Chat::open(const std::string &video, std::string *why, const std::atomic<bool> *cancel)
{
	video_ = continuation_ = version_ = "";
	if (video.size() != 11 || !std::all_of(video.begin(), video.end(), id_char)) {
		say(why, "not a video id");
		return false;
	}
	st::HttpResult r = st::http("GET", std::string(SITE) + "/live_chat?is_popout=1&v=" + video, headers(), "", 15, cancel);
	if (!r.ok()) {
		say(why, "HTTP " + std::to_string(r.status) + " " + r.error);
		return false;
	}
	version_ = page_string(r.body, "INNERTUBE_CLIENT_VERSION");
	if (version_.empty())
		version_ = page_string(r.body, "clientVersion");
	QJsonObject lc = page_object(r.body, "ytInitialData").value("contents").toObject().value("liveChatRenderer").toObject();
	if (lc.isEmpty() || version_.empty()) {
		say(why, "the video has no live chat (or YouTube changed its chat page)");
		return false;
	}
	// "Live chat" (every message) is the second view; "Top chat", the one shown first, hides some
	QJsonArray views = lc.value("header").toObject().value("liveChatHeaderRenderer").toObject().value("viewSelector")
				   .toObject().value("sortFilterSubMenuRenderer").toObject().value("subMenuItems").toArray();
	if (views.size() >= 2)
		continuation_ = views.at(1).toObject().value("continuation").toObject().value("reloadContinuationData")
					.toObject().value("continuation").toString().toStdString();
	if (continuation_.empty()) {
		QJsonObject first = lc.value("continuations").toArray().at(0).toObject();
		for (auto k = first.begin(); k != first.end() && continuation_.empty(); ++k)
			continuation_ = k.value().toObject().value("continuation").toString().toStdString();
	}
	if (continuation_.empty()) {
		say(why, "the chat page has no way in (YouTube changed it?)");
		return false;
	}
	video_ = video;
	return true;
}

Chat::Got Chat::next(std::vector<std::string> *items, long *wait_ms, std::string *why, const std::atomic<bool> *cancel)
{
	*wait_ms = 5000;
	if (continuation_.empty())
		return Got::Ended;
	QJsonObject body{{"context", QJsonObject{{"client", QJsonObject{{"clientName", "WEB"},
									 {"clientVersion", QString::fromStdString(version_)},
									 {"hl", "en"}}}}},
			 {"continuation", QString::fromStdString(continuation_)}};
	std::vector<std::string> hs = headers();
	hs.push_back("Content-Type: application/json");
	hs.push_back("Origin: https://www.youtube.com");
	st::HttpResult r = st::http("POST", std::string(SITE) + "/youtubei/v1/live_chat/get_live_chat?prettyPrint=false", hs,
				    dump(body), 15, cancel);
	if (!r.ok()) {
		say(why, "HTTP " + std::to_string(r.status) + " " + r.error + " " + r.body.substr(0, 200));
		return Got::Failed;
	}
	QJsonObject d = QJsonDocument::fromJson(QByteArray::fromStdString(r.body)).object();
	if (d.isEmpty()) {
		say(why, "YouTube's answer wasn't JSON");
		return Got::Failed;
	}
	QJsonObject c = d.value("continuationContents").toObject().value("liveChatContinuation").toObject();
	for (auto a : c.value("actions").toArray())
		convert(a.toObject(), items);
	// The next continuation, and how long YouTube waits before asking. It pushes new messages to the
	// website as they come ("invalidation"), and asks only every ~10 s without that; reading doesn't
	// get the push, so it asks every couple of seconds instead.
	QJsonObject next = c.value("continuations").toArray().at(0).toObject();
	std::string cont;
	long timeout = 0;
	bool pushed = false;
	for (auto k = next.begin(); k != next.end(); ++k) {
		QJsonObject o = k.value().toObject();
		if (!o.contains("continuation"))
			continue;
		cont = o.value("continuation").toString().toStdString();
		timeout = (long)o.value("timeoutMs").toDouble();
		pushed = k.key() == "invalidationContinuationData";
		break;
	}
	if (cont.empty()) { // the stream ended (its chat turns into a replay)
		continuation_.clear();
		return Got::Ended;
	}
	continuation_ = cont;
	*wait_ms = pushed ? 2500 : std::clamp(timeout ? timeout : 5000L, 1000L, 10000L);
	return Got::Items;
}

bool parse_amount(const std::string &text, double *amount, std::string *currency)
{
	*amount = 0;
	currency->clear();
	QString s = QString::fromStdString(text).trimmed();
	// The number: the last separator followed by other than 3 digits is the decimal point (or one of two
	// kinds: "1.234,56"); otherwise they group thousands ("¥1,000")
	QRegularExpressionMatch m = QRegularExpression("\\d[\\d.,\\s\\x{00A0}\\x{202F}]*").match(s);
	if (!m.hasMatch())
		return false;
	QString num = m.captured(0).trimmed();
	num.remove(QRegularExpression("[\\s\\x{00A0}\\x{202F}]"));
	int dot = num.lastIndexOf('.'), comma = num.lastIndexOf(',');
	int last = std::max(dot, comma);
	bool decimal = last >= 0 && (num.size() - last - 1 != 3 || (dot >= 0 && comma >= 0));
	QString whole = decimal ? num.left(last) : num, frac = decimal ? num.mid(last + 1) : QString();
	whole.remove('.').remove(',');
	*amount = (whole + (frac.isEmpty() ? "" : "." + frac)).toDouble();

	QString rest = s;
	rest.remove(m.capturedStart(0), m.capturedLength(0));
	rest = rest.trimmed();
	QRegularExpressionMatch iso = QRegularExpression("\\b([A-Z]{3})\\b").match(rest);
	if (iso.hasMatch()) {
		*currency = iso.captured(1).toStdString();
		return true;
	}
	static const std::pair<const char *, const char *> SYMBOLS[] = {
		{"CA$", "CAD"}, {"A$", "AUD"}, {"NZ$", "NZD"}, {"HK$", "HKD"}, {"NT$", "TWD"}, {"MX$", "MXN"}, {"R$", "BRL"},
		{"US$", "USD"}, {"S$", "SGD"}, {"$", "USD"},   {"\xE2\x82\xAC", "EUR"}, {"\xC2\xA3", "GBP"},
		{"\xC2\xA5", "JPY"}, {"\xE2\x82\xB9", "INR"}, {"\xE2\x82\xA9", "KRW"}, {"\xE2\x82\xB1", "PHP"},
		{"\xE2\x82\xAA", "ILS"}, {"\xE2\x82\xAB", "VND"}, {"\xE2\x82\xBA", "TRY"}, {"\xE2\x82\xBD", "RUB"},
		{"z\xC5\x82", "PLN"}, {"R", "ZAR"}};
	std::string r = rest.toStdString();
	for (auto &[sym, code] : SYMBOLS)
		if (r.find(sym) != std::string::npos) {
			*currency = code;
			return true;
		}
	return false;
}

// A page message id's key: the id is base64 of {1: {1: key}}, and the Data API's id ("LCC." + base64)
// holds the same key among other things
static std::string message_key(const std::string &id)
{
	for (auto how : {QByteArray::Base64Encoding, QByteArray::Base64UrlEncoding}) {
		QByteArray b = QByteArray::fromBase64(QByteArray::fromStdString(id), how);
		if (b.size() >= 6 && b[0] == '\x0a' && b[2] == '\x0a' && (unsigned char)b[3] + 4 == b.size())
			return b.mid(4).toStdString();
	}
	return "";
}

std::string api_message_id(const std::vector<std::string> &api_ids, const std::string &page_id)
{
	std::string key = message_key(page_id);
	if (key.size() < 10)
		return "";
	for (auto &id : api_ids) {
		if (id.compare(0, 4, "LCC.") != 0)
			continue;
		for (auto how : {QByteArray::Base64UrlEncoding, QByteArray::Base64Encoding}) {
			QByteArray b = QByteArray::fromBase64(QByteArray::fromStdString(id.substr(4)), how);
			if (b.toStdString().find(key) != std::string::npos)
				return id;
		}
	}
	return "";
}

} // namespace ytweb
