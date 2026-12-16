// Twitch's chat over IRC (see msg.hpp). The same as twitch.js in the page it replaces.
#include "msg.hpp"
#include "ws.hpp"

#include <QDateTime>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QStringList>
#include <QTimer>

#include <algorithm>

namespace cp {

static QString unesc(const QString &v)
{
	if (!v.contains('\\'))
		return v;
	QString out;
	out.reserve(v.size());
	for (int i = 0; i < v.size(); i++) {
		QChar c = v[i];
		if (c != '\\' || i + 1 >= v.size()) {
			if (c != '\\')
				out += c;
			continue;
		}
		QChar n = v[++i];
		out += n == 's' ? QChar(' ') : n == ':' ? QChar(';') : n == 'n' ? QChar('\n') : n == 'r' ? QChar('\r') : n;
	}
	return out;
}

Msg irc_parse(const QString &line)
{
	Msg m;
	int i = 0;
	if (line.startsWith('@')) {
		int sp = line.indexOf(' ');
		if (sp < 0)
			sp = line.size();
		for (const QString &kv : line.mid(1, sp - 1).split(';')) {
			int eq = kv.indexOf('=');
			if (eq < 0)
				m.tags.insert(kv, QString());
			else
				m.tags.insert(kv.left(eq), unesc(kv.mid(eq + 1)));
		}
		i = sp + 1;
	}
	if (i < line.size() && line[i] == ':') {
		int sp = line.indexOf(' ', i);
		if (sp < 0)
			sp = line.size();
		m.nick = line.mid(i + 1, sp - i - 1).section('!', 0, 0);
		i = sp + 1;
	}
	int t = line.indexOf(" :", i);
	QStringList head = (t < 0 ? line.mid(i) : line.mid(i, t - i)).split(' ');
	m.cmd = head.value(0);
	m.chan = head.value(1);
	if (m.chan.startsWith('#'))
		m.chan.remove(0, 1);
	// the text: after " :", or the parameters after the channel (recent-messages sends one word that way)
	if (t >= 0)
		m.text = line.mid(t + 2);
	else if (head.size() > 2)
		m.text = head.mid(2).join(' ');
	return m;
}

QVector<Part> split_emotes(const QString &text, const QString &tag, bool animated, int scale)
{
	if (tag.isEmpty())
		return {Part{text, {}}};
	QVector<uint> cp = text.toUcs4();
	struct Span {
		int a, b;
		QString id;
	};
	std::vector<Span> spans;
	for (const QString &part : tag.split('/')) {
		int colon = part.indexOf(':');
		if (colon < 0)
			continue;
		QString id = part.left(colon);
		for (const QString &r : part.mid(colon + 1).split(',')) {
			int dash = r.indexOf('-');
			if (dash < 0)
				continue;
			bool ok1, ok2;
			int a = r.left(dash).toInt(&ok1), b = r.mid(dash + 1).toInt(&ok2);
			if (ok1 && ok2 && a >= 0 && b >= a && b < cp.size())
				spans.push_back({a, b, id});
		}
	}
	std::sort(spans.begin(), spans.end(), [](const Span &x, const Span &y) { return x.a < y.a; });
	QVector<Part> out;
	int at = 0;
	auto piece = [&](int a, int b) { return QString::fromUcs4(reinterpret_cast<const char32_t *>(cp.constData() + a), b - a); };
	for (auto &s : spans) {
		if (s.a < at)
			continue; // (overlapping ranges: a bad tag)
		if (s.a > at)
			out.push_back({piece(at, s.a), {}});
		QString url;
		if (s.id.startsWith("kick_"))
			url = "https://files.kick.com/emotes/" + s.id.mid(5) + "/fullsize";
		else
			url = QString("https://static-cdn.jtvnw.net/emoticons/v2/%1/%2/dark/%3.0")
				      .arg(s.id, animated ? "default" : "static")
				      .arg(scale);
		out.push_back({piece(s.a, s.b + 1), url});
		at = s.b + 1;
	}
	if (at < cp.size())
		out.push_back({piece(at, cp.size()), {}});
	return out;
}

// ------------------------------------------------------------------ the socket

struct TwitchChat::Impl : std::enable_shared_from_this<TwitchChat::Impl> {
	QString channel;
	std::function<void(const Msg &)> on_msg;
	std::function<void(bool)> on_status;
	std::shared_ptr<WebSocket> ws;
	int delay = 1000;
	bool gone = false;
	QTimer *dead = nullptr, *again = nullptr;

	void open()
	{
		if (gone)
			return;
		std::weak_ptr<Impl> wk = shared_from_this();
		WebSocket::Handlers h;
		h.on_open = [wk] {
			auto s = wk.lock();
			if (!s)
				return;
			int n = 10000 + (int)QRandomGenerator::global()->bounded(80000);
			s->ws->send("CAP REQ :twitch.tv/tags twitch.tv/commands");
			s->ws->send("NICK justinfan" + std::to_string(n));
			s->ws->send("JOIN #" + s->channel.toStdString());
			s->dead->start();
		};
		h.on_text = [wk](const std::string &data) {
			auto s = wk.lock();
			if (s)
				s->text(data);
		};
		h.on_close = [wk] {
			auto s = wk.lock();
			if (!s || s->gone)
				return;
			s->dead->stop();
			s->on_status(false);
			s->again->start(s->delay);
			s->delay = std::min(s->delay * 2, 30000);
		};
		// (SINTOOLS_CHAT_IRC: another server, for testing)
		static const std::string url =
			qEnvironmentVariable("SINTOOLS_CHAT_IRC", "wss://irc-ws.chat.twitch.tv:443").toStdString();
		ws = WebSocket::open(url, std::move(h));
	}

	void text(const std::string &data)
	{
		for (const QString &line : QString::fromUtf8(data.data(), (int)data.size()).split("\r\n")) {
			if (line.isEmpty())
				continue;
			if (line.startsWith("PING")) {
				ws->send(("PONG" + line.mid(4)).toStdString());
				continue;
			}
			Msg m = irc_parse(line);
			if (m.cmd == "001") {
				delay = 1000;
				on_status(true);
			} else if (m.cmd == "RECONNECT") {
				ws->close();
			} else {
				on_msg(m);
			}
		}
		// Twitch PINGs every ~5 min: nothing for 6 min and the socket is dead
		dead->start();
	}
};

TwitchChat::TwitchChat(const QString &channel, std::function<void(const Msg &)> on_msg,
		       std::function<void(bool)> on_status)
	: d(std::make_shared<Impl>())
{
	d->channel = channel.toLower();
	if (d->channel.startsWith('#'))
		d->channel.remove(0, 1);
	d->on_msg = std::move(on_msg);
	d->on_status = std::move(on_status);
	d->dead = new QTimer();
	d->dead->setSingleShot(true);
	d->dead->setInterval(360000);
	d->again = new QTimer();
	d->again->setSingleShot(true);
	std::weak_ptr<Impl> wk = d;
	QObject::connect(d->dead, &QTimer::timeout, [wk] {
		if (auto s = wk.lock())
			if (s->ws)
				s->ws->close();
	});
	QObject::connect(d->again, &QTimer::timeout, [wk] {
		if (auto s = wk.lock())
			s->open();
	});
	d->open();
}

TwitchChat::~TwitchChat()
{
	d->gone = true;
	if (d->ws)
		d->ws->close();
	delete d->dead;
	delete d->again;
}

// One line of YouTube chat (in the shape Sintools' and OBSPETS' readers broadcast it) as a Msg
Msg yt_msg(const QJsonObject &l)
{
	Msg m;
	m.platform = "youtube";
	m.cmd = "PRIVMSG";
	QString user = l.value("user").toString();
	QString login = user.startsWith('@') ? user.mid(1).toLower() : user.toLower();
	m.nick = login;
	m.text = l.value("text").toString();
	QStringList badges;
	if (l.value("owner").toBool())
		badges << "broadcaster/yt";
	if (l.value("mod").toBool())
		badges << "moderator/yt";
	if (l.value("member").toBool())
		badges << "subscriber/yt";
	m.set("id", l.value("id").toString());
	m.set("user-id", l.value("uid").toString().isEmpty() ? QString() : "y" + l.value("uid").toString());
	m.set("login", login);
	m.set("display-name", user);
	m.set("badges", badges.join(','));
	qint64 ts = (qint64)l.value("ts").toDouble();
	m.set("tmi-sent-ts", QString::number(ts > 0 ? ts : QDateTime::currentMSecsSinceEpoch()));
	QString kind = l.value("kind").toString(), amount = l.value("amount").toString();
	QString tag = kind == "superchat" || kind == "sticker" || kind == "milestone" ? amount
		      : kind == "member"                                              ? QString("member")
		      : kind == "gifting"                                             ? QString("gift")
		      : kind == "gift"                                                ? QString("jewels")
										      : QString();
	if (!tag.isEmpty())
		m.set("yt-tag", tag);
	if (!kind.isEmpty())
		m.set("yt-kind", kind);
	if (!amount.isEmpty())
		m.set("yt-amount", amount);
	if (kind != "chat" && !kind.isEmpty())
		m.set("msg-id", "highlighted-message");
	return m;
}

} // namespace cp
