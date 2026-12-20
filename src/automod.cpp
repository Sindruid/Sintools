// Waiting for OBSPETS' Auto mod (see automod.hpp).
#include "automod.hpp"
#include "account.hpp" // (obs-shared/sintools-chat/: the broadcasts and questions between the plugins)
#include "async.hpp"
#include "util.hpp"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <deque>
#include <map>
#include <vector>

namespace am {

namespace {

// All of it on the UI thread
struct Waiter {
	int n;
	std::function<void(Verdict)> done;
};
QPointer<QObject> g_ctx; // the timers' context: gone at unload, and its timers with it
QHash<QString, bool> g_verdicts; // id -> left (true) or deleted (false)
std::deque<QString> g_order;     // (the oldest verdicts go first)
std::map<QString, std::vector<Waiter>> g_waiting;
int g_n = 0;
bool g_unloaded = false;

QObject *ctx()
{
	if (!g_ctx)
		g_ctx = new QObject();
	return g_ctx;
}

void settle(const QString &id, bool left)
{
	if (g_unloaded)
		return;
	if (!g_verdicts.contains(id)) {
		g_order.push_back(id);
		g_verdicts.insert(id, left);
		while (g_order.size() > 2000) {
			g_verdicts.remove(g_order.front());
			g_order.pop_front();
		}
	}
	auto it = g_waiting.find(id);
	if (it == g_waiting.end())
		return;
	std::vector<Waiter> ws = std::move(it->second);
	g_waiting.erase(it);
	for (auto &w : ws)
		w.done(left ? Verdict::Left : Verdict::Deleted);
}

// Any thread (OBSPETS' own, mostly)
void on_broadcast(const std::string &call, const std::string &args)
{
	bool left = call == "checked";
	if (!left && call != "strike")
		return;
	QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(args)).object();
	QStringList ids;
	if (left)
		for (auto v : o.value("ids").toArray())
			ids << v.toString();
	else
		ids << o.value("id").toString();
	ids.removeAll(QString());
	if (!ids.isEmpty())
		cp::post_ui([ids, left] {
			for (const QString &id : ids)
				settle(id, left);
		});
}

} // namespace

void load()
{
	ov::add_broadcast_listener(on_broadcast);
}

void unload()
{
	g_unloaded = true;
	g_waiting.clear();
	delete g_ctx.data();
}

int wait_s()
{
	return std::clamp(ov::account().hold_max, 5, 330);
}

bool checks(const QString &platform, const QString &channel)
{
	if (!ov::other_loaded())
		return false;
	ov::Account a = ov::account();
	std::string ch = channel.trimmed().toLower().toStdString();
	if (!ch.empty() && ch[0] == '#')
		ch.erase(0, 1);
	if (platform == "youtube")
		return a.hold_youtube && a.yt_state == "on_air";
	if (platform == "kick")
		return a.hold_kick && !ch.empty() && ch == a.kick_login;
	return platform == "twitch" && a.hold_twitch && !ch.empty() && ch == a.twitch_login;
}

void wait(const QString &id, std::function<void(Verdict)> done)
{
	if (g_unloaded)
		return;
	auto v = g_verdicts.constFind(id);
	if (v != g_verdicts.constEnd()) {
		Verdict r = *v ? Verdict::Left : Verdict::Deleted;
		QTimer::singleShot(0, ctx(), [done = std::move(done), r] { done(r); });
		return;
	}
	int n = ++g_n;
	g_waiting[id].push_back({n, std::move(done)});
	QTimer::singleShot(wait_s() * 1000, ctx(), [id, n] {
		auto it = g_waiting.find(id);
		if (it == g_waiting.end())
			return;
		auto &ws = it->second;
		auto w = std::find_if(ws.begin(), ws.end(), [n](const Waiter &x) { return x.n == n; });
		if (w == ws.end())
			return;
		auto fn = std::move(w->done);
		ws.erase(w);
		if (ws.empty())
			g_waiting.erase(it);
		fn(Verdict::NoAnswer);
	});
}

bool check_text(const QString &platform, const QString &user, const QString &text, std::function<void(Verdict)> done)
{
	if (g_unloaded || !ov::other_loaded() || text.trimmed().isEmpty())
		return false;
	QJsonObject q{{"platform", platform}, {"user", user}, {"text", text}};
	std::string r = ov::ask_one("obspet", "automod_check", QJsonDocument(q).toJson(QJsonDocument::Compact).toStdString());
	QString id = QJsonDocument::fromJson(QByteArray::fromStdString(r)).object().value("id").toString();
	if (id.isEmpty())
		return false;
	wait(id, std::move(done));
	return true;
}

} // namespace am
