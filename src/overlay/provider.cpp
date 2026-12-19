// Sintools' answers to the chat engine (see provider.hpp).
#include "provider.hpp"
#include "net.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"
#include "youtube/youtube.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace ov {

namespace {

QJsonObject jobj(const std::string &s)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(s)).object();
}

std::string account_json()
{
	si::Service &s = si::Service::get();
	QJsonObject o;
	if (s.signed_in(si::TWITCH))
		o["twitch_login"] = s.login(si::TWITCH).toLower();
	if (s.signed_in(si::KICK))
		o["kick_login"] = s.login(si::KICK).toLower();
	if (s.signed_in(si::YOUTUBE)) {
		o["yt_login"] = s.login(si::YOUTUBE).toLower();
		// (the state only while this plugin reads the chat: else OBSPETS', which reads it, shows)
		std::string st = yt::state();
		if (!st.empty())
			o["yt_state"] = QString::fromStdString(st);
	}
	return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

// Twitch's global badges and the channel's own, "set/version" -> 2x image (a worker thread: it waits
// for the sign-in's token and for Helix)
std::string badges_json(const std::string &args)
{
	si::Service &s = si::Service::get();
	if (!s.signed_in(si::TWITCH))
		return "";
	si::Service::Token t;
	if (s.token(si::TWITCH, "", t) != si::Service::TokenResult::Ok || t.access.empty())
		return "";
	QString room = jobj(args).value("room_id").toString();
	std::vector<std::string> h = {"Authorization: Bearer " + t.access, "Client-Id: " + t.client_id};
	QJsonObject out;
	auto take = [&](const std::string &path) {
		st::HttpResult r = st::http("GET", "https://api.twitch.tv/helix/" + path, h, "", 15);
		if (!r.ok())
			return false;
		for (auto set : jobj(r.body).value("data").toArray()) {
			QJsonObject so = set.toObject();
			for (auto v : so.value("versions").toArray()) {
				QJsonObject vo = v.toObject();
				out[so.value("set_id").toString() + "/" + vo.value("id").toString()] = vo.value("image_url_2x").toString();
			}
		}
		return true;
	};
	if (!take("chat/badges/global"))
		return "";
	if (!room.isEmpty())
		take("chat/badges?broadcaster_id=" + room.toStdString()); // (the channel's own win)
	return QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString();
}

} // namespace

std::string sintools_provider(const std::string &what, const std::string &args)
{
	if (what == "account")
		return account_json();
	if (what == "badges")
		return badges_json(args);
	if (what == "youtube_recent")
		return yt::recent_json();
	// one sign-in for both plugins (OBSPETS asks: never on OBS's UI thread)
	if (what == "signins")
		return si::Service::get().signins_json();
	if (what == "token")
		return si::Service::get().lend_json(args);
	if (what == "signin") {
		QJsonObject a = jobj(args);
		if (a.value("do").toString() == "sign_out")
			si::Service::get().sign_out_lent(a.value("platform").toString().toStdString());
		return "{\"ok\":true}";
	}
	return "";
}

} // namespace ov
