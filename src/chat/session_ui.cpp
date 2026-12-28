// Chat+'s side the user drives: the viewer card, the gear menu, the box to type in (sending,
// commands, Tab), the Shift quick actions and AutoMod's buttons. Then ?test=1's made-up chat.
// A port of the page it replaces (data/chat/index.html).
#include "panel_impl.hpp"
#include "async.hpp"
#include "images.hpp"
#include "settings.hpp"
#include "screen/screen.hpp"
#include "util.hpp"

#include <QApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace cp {

namespace {

qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}

QString dur(qint64 s)
{
	if (s < 60)
		return QString::number(s) + "s";
	if (s < 3600)
		return QString::number(std::llround(s / 60.0)) + "m";
	if (s < 86400)
		return QString::number(std::llround(s / 3600.0)) + "h";
	return QString::number(std::llround(s / 86400.0)) + "d";
}

QString age(qint64 ms)
{
	qint64 d = ms / 86400000;
	if (d < 1)
		return "today";
	if (d < 31)
		return QString::number(d) + (d == 1 ? " day" : " days");
	qint64 m = (qint64)std::floor(d / 30.44), y = m / 12;
	return y ? QString::number(y) + "y" + (m % 12 ? " " + QString::number(m % 12) + "mo" : "") : QString::number(m) + "mo";
}

qint64 iso_ms(const QString &t)
{
	QDateTime d = QDateTime::fromString(t, Qt::ISODateWithMs);
	if (!d.isValid())
		d = QDateTime::fromString(t, Qt::ISODate);
	return d.isValid() ? d.toMSecsSinceEpoch() : 0;
}

QString pname(const QString &p)
{
	return p == "kick" ? "Kick" : p == "youtube" ? "YouTube" : "Twitch";
}

int pf_index(const QString &p)
{
	return p == "kick" ? KK : p == "youtube" ? YT : TW;
}

QString enc(const QString &s)
{
	return QString::fromLatin1(QUrl::toPercentEncoding(s));
}

QJsonObject jobj(const std::string &body)
{
	return QJsonDocument::fromJson(QByteArray::fromStdString(body)).object();
}

QString strip_login(QString name) // "Name (login)" -> "Name"
{
	static const QRegularExpression re(" \\(.*\\)$");
	return name.remove(re);
}

QString login_key(QString s)
{
	s = s.toLower();
	if (s.startsWith('@'))
		s.remove(0, 1);
	return s.replace('_', '-');
}

// "10m" -> 600; -1: not a duration
qint64 secs(const QString &s)
{
	static const QRegularExpression re("^(\\d+)([smhdw]?)$", QRegularExpression::CaseInsensitiveOption);
	auto m = re.match(s);
	if (!m.hasMatch())
		return -1;
	QChar u = m.captured(2).isEmpty() ? 's' : m.captured(2).at(0).toLower();
	qint64 k = u == 'm' ? 60 : u == 'h' ? 3600 : u == 'd' ? 86400 : u == 'w' ? 604800 : 1;
	return m.captured(1).toLongLong() * k;
}

void restyle(QWidget *w)
{
	w->style()->unpolish(w);
	w->style()->polish(w);
}

// a row of the command hint: pressing it picks the command (the box keeps focus)
class HintRow : public QLabel {
public:
	using QLabel::QLabel;
	std::function<void()> on_pick;

protected:
	void mousePressEvent(QMouseEvent *e) override
	{
		if (e->button() == Qt::LeftButton && on_pick)
			on_pick();
		e->accept();
	}
};

struct Cmd {
	const char *name;
	bool t; // Twitch only
	const char *use, *what;
};
const Cmd CMDS[] = {
	{"ban", false, "user [reason]", "Ban them"},
	{"timeout", false, "user [10m] [reason]", "Time them out (s, m, h, d or w; 10m if left out)"},
	{"unban", false, "user", "Lift a ban"},
	{"untimeout", false, "user", "Lift a timeout"},
	{"warn", true, "user reason", "Warn them: they acknowledge it before they can chat again"},
	{"user", false, "user", "Their viewer card"},
	{"clear", true, "", "Clear chat for everyone"},
	{"slow", true, "[30]", "Slow mode, seconds between messages (3 to 120)"},
	{"slowoff", true, "", "Slow mode off"},
	{"followers", true, "[10m]", "Followers-only, followed at least this long (0 if left out)"},
	{"followersoff", true, "", "Followers-only off"},
	{"subscribers", true, "", "Sub-only"},
	{"subscribersoff", true, "", "Sub-only off"},
	{"emoteonly", true, "", "Emote-only"},
	{"emoteonlyoff", true, "", "Emote-only off"},
	{"uniquechat", true, "", "Unique chat (no repeated messages)"},
	{"uniquechatoff", true, "", "Unique chat off"},
	{"marker", true, "[note]", "A stream marker here, to find it in the VOD"},
	{"help", false, "", "These commands"},
};
const Cmd *find_cmd(const QString &c)
{
	for (auto &d : CMDS)
		if (c == d.name)
			return &d;
	return nullptr;
}

// errors from several platforms at once -> one line
struct Errs {
	int left;
	bool named;
	QStringList out;
	std::function<void(QString)> done;
	void one(const QString &p, const QString &e)
	{
		if (!e.isEmpty())
			out << (named ? pname(p) + ": " + e : e);
		if (--left == 0)
			done(out.join(" · "));
	}
};

const int SLOW[6] = {0, 3, 10, 30, 60, 120};
const int FOL[6] = {-1, 0, 10, 60, 1440, 10080};
const int QUIET[5] = {30, 60, 120, 300, 600};
const char *SND[3] = {"off", "quiet", "all"};
const char *FILES[2] = {"tap", "low"};

} // namespace

// ------------------------------------------------------------------ the viewer card

void Session::line_click(const LineP &l)
{
	if (!l || !l->clickable || l->kind == Line::Sys || l->kind == Line::Held || l->login.isEmpty())
		return;
	if (sel == l && ui->card.sheet->isVisible())
		close_card();
	else
		open_card(l);
}

void Session::open_card(const LineP &l)
{
	close_menu();
	Card &c = ui->card;
	sel = l;
	ui->view->set_selected(l.get());
	// who: their badges and name (and login when the name isn't it)
	QVector<Run> who;
	for (const Run &r : l->runs)
		if (r.kind == Run::Img && r.h == 18 && !r.round && !r.body && !r.url.isEmpty())
			who.push_back(r);
	Run n;
	n.font = F_NAME;
	n.text = l->name.isEmpty() ? l->login : strip_login(l->name);
	n.color = l->name_color.isValid() ? l->name_color : name_color("", l->login);
	n.keep = true;
	n.gap = 4;
	who.push_back(n);
	if (n.text.toLower() != l->login && l->platform != "youtube") { // (a YouTube "login" is the name again)
		Run lg;
		lg.font = F_TS;
		lg.text = l->login;
		lg.color = color::MUTED;
		lg.keep = true;
		who.push_back(lg);
	}
	c.who->set(who);
	c.avatar->set({});
	c.avatar->hide();
	// what they said
	QVector<Run> q;
	for (const Run &r : l->runs)
		if (r.body)
			q.push_back(r);
	if (q.isEmpty() && !l->notice.isEmpty())
		for (const Run &r : l->notice)
			if (r.kind == Run::Text)
				q.push_back(r);
	c.quote->set(q, l->del);
	c.quote_box->setVisible(!q.isEmpty());
	c.warnrow->hide();
	card_buttons(*l);
	disarm();
	card_say(!l->uid.isEmpty() && l->uid == room_of(*l) ? "Your own message" : "");
	// who they are: account age, follow age, sub months
	c.info->setText("");
	if (!l->uid.isEmpty())
		card_info(*l, guard([this, l](const UserInfo &i) {
			if (sel != l)
				return;
			if (!i.avatar.isEmpty()) {
				Run a;
				a.kind = Run::Img;
				a.url = i.avatar;
				a.h = 28;
				a.round = true;
				ui->card.avatar->set({a});
				ui->card.avatar->show();
			}
			QStringList bits;
			if (i.created)
				bits << "Account " + age(now_ms() - i.created);
			if (i.followed)
				bits << (*i.followed ? "Following " + age(now_ms() - *i.followed) : QString("Not following"));
			QString months = !l->months.isEmpty() ? l->months : i.months ? QString::number(i.months) : QString();
			if (!months.isEmpty() && months != "0")
				bits << QString("Sub %1 month%2").arg(months, months == "1" ? "" : "s");
			if (!i.banned.isEmpty())
				bits << i.banned;
			ui->card.info->setText(bits.join(" · "));
		}));
	// their other lines here (one of the old ones may be what was clicked to get here)
	clear_layout(c.hist_lay);
	std::vector<LineP> others;
	if (!l->uid.isEmpty())
		for (const LineP &x : ui->view->lines())
			if (x != l && x->uid == l->uid && x->kind != Line::Held)
				others.push_back(x);
	if (others.size() > 6)
		others.erase(others.begin(), others.end() - 6);
	for (const LineP &x : others) {
		QVector<Run> rs;
		for (const Run &r : x->runs)
			if (r.font == F_TS || r.body)
				rs.push_back(r);
		auto *h = new RunsLabel(c.hist_box);
		h->set(rs, x->del);
		h->on_at = [u = ui, p = x->platform](const QString &login) {
			if (u->s)
				u->s->open_user(login, p);
		};
		h->on_link = [](const QString &u) { st::open_url(u.toStdString()); };
		c.hist_lay->addWidget(h);
	}
	c.hist_box->setVisible(!others.empty());
	if (!c.sheet->isVisible())
		was_following = ui->view->following();
	c.sheet->show();
	if (!ui->w->isAncestorOf(QApplication::focusWidget()))
		ui->w->setFocus(Qt::OtherFocusReason); // (for Escape)
	ui->view->set_held(true);
	ui->place();
	c.scroll->verticalScrollBar()->setValue(0);
}

void Session::close_card()
{
	if (!ui->card.sheet->isVisible())
		return;
	ui->card.sheet->hide();
	disarm();
	sel.reset();
	ui->view->set_selected(nullptr);
	ui->view->set_held(false);
	if (was_following)
		ui->view->to_bottom();
}

void Session::disarm()
{
	ban_armed = false;
	ban_t->stop();
	ui->card.ban->setProperty("armed", false);
	ui->card.ban->setText("Ban");
	restyle(ui->card.ban);
}

void Session::card_say(const QString &text, bool bad)
{
	ui->card.say->setText(text);
	ui->card.say->setProperty("bad", bad);
	restyle(ui->card.say);
}

void Session::card_buttons(const Line &l)
{
	Card &c = ui->card;
	bool self = l.uid.isEmpty() || l.uid == room_of(l), kick = l.platform == "kick", yt = l.platform == "youtube";
	c.del->setEnabled(!l.id.isEmpty() && !l.del);
	c.reply->setEnabled(!l.id.isEmpty());
	for (QPushButton *b : {c.t[0], c.t[1], c.t[2], c.t[3], c.ban, c.unban, c.warn, c.warnsend})
		b->setEnabled(!self);
	c.hist->setEnabled(!l.uid.isEmpty());
	c.pop->setEnabled(!l.uid.isEmpty());
	if (kick || yt)
		c.warn->setEnabled(false); // Kick and YouTube have no warnings
	c.pop->setToolTip(kick ? "Their Kick channel page (opens in your browser)"
			  : yt ? "Their YouTube channel (opens in your browser)"
			       : "Twitch's viewer card, with their whole message history (opens in your browser)");
	c.x->setEnabled(true);
}

void Session::act(std::function<void(std::function<void(QString)>)> run, const QString &done_text)
{
	LineP el = sel;
	if (!el)
		return;
	Card &c = ui->card;
	for (QPushButton *b : c.sheet->findChildren<QPushButton *>())
		if (b != c.x)
			b->setEnabled(false);
	card_say("…");
	run(guard([this, el, done_text](QString err) {
		if (sel != el)
			return;
		card_buttons(*el);
		if (!err.isEmpty()) {
			card_say(err, true);
			return;
		}
		card_say(done_text);
		if (!done_text.contains("Unbanned") && !done_text.contains("Warned"))
			after(500, [this, el] {
				if (sel == el)
					close_card();
			});
	}));
}

void Session::card_action(const QString &a, int seconds)
{
	LineP el = sel;
	if (!el)
		return;
	const int pf = pf_index(el->platform);
	Api *m = api(el->platform);
	QString room = room_of(*el);
	if (a == "t") {
		act(guard([this, el, m, room, seconds, pf](std::function<void(QString)> done) {
			    if (fake(*el, "CLEARCHAT", {{"ban-duration", QString::number(seconds)}}))
				    return done({});
			    m->ban(room, el->uid, seconds, "", [done, pf](QString e) { done(scope_hint(e, pf)); });
		    }),
		    "Timed out for " + dur(seconds));
	} else if (a == "del") {
		act(guard([this, el, m, room, pf](std::function<void(QString)> done) {
			    if (fake(*el, "CLEARMSG"))
				    return done({});
			    m->remove(room, el->id, [done, pf](QString e) {
				    done(e.isEmpty()  ? QString()
					 : pf == YT ? "Couldn't delete it: " + e
						    : QString("Couldn't delete it (%1?)").arg(SIGN_IN_AGAIN[pf]));
			    });
		    }),
		    "Deleted");
	} else if (a == "ban") {
		if (!ban_armed) {
			ban_armed = true;
			ui->card.ban->setProperty("armed", true);
			ui->card.ban->setText("Click again to ban");
			restyle(ui->card.ban);
			ban_t->start(3000);
			return;
		}
		disarm();
		act(guard([this, el, m, room, pf](std::function<void(QString)> done) {
			    if (fake(*el, "CLEARCHAT"))
				    return done({});
			    m->ban(room, el->uid, 0, "", [done, pf](QString e) { done(scope_hint(e, pf)); });
		    }),
		    "Banned");
	} else if (a == "unban") {
		act(guard([this, el, m, room, pf](std::function<void(QString)> done) {
			    if (testing)
				    return done({});
			    m->unban(room, el->uid, [done, pf](QString e) { done(scope_hint(e, pf)); });
		    }),
		    "Unbanned");
	} else if (a == "warn") {
		ui->card.warnrow->setVisible(!ui->card.warnrow->isVisible());
		if (ui->card.warnrow->isVisible())
			ui->card.warn_input->setFocus();
	} else if (a == "warnsend") {
		QString reason = ui->card.warn_input->text().trimmed();
		if (reason.isEmpty()) {
			ui->card.warn_input->setFocus();
			return;
		}
		act(guard([this, el, reason](std::function<void(QString)> done) {
			    if (testing)
				    return done({});
			    mod->who(guard([this, el, reason, done](const Me *me) {
				    if (!me)
					    return done(NO_LOGIN[TW]);
				    mod->call("POST", "moderation/warnings?broadcaster_id=" + room_id + "&moderator_id=" + me->id,
					      QJsonObject{{"data", QJsonObject{{"user_id", el->uid}, {"reason", reason}}}},
					      [done](Answer a) { done(scope_hint(a.error, TW)); });
			    }));
		    }),
		    "Warned: they have to acknowledge it before they can chat again");
		ui->card.warn_input->clear();
		ui->card.warnrow->hide();
	} else if (a == "reply") {
		reply_to(el);
		close_card();
	} else if (a == "hist") {
		show_only(el);
		close_card();
	} else if (a == "pop") {
		pop_out(*el);
	}
}

void Session::card_info(const Line &l, std::function<void(const UserInfo &)> done)
{
	QString uid = l.uid;
	auto p = infos.value(uid);
	if (!p) {
		p = std::make_shared<Pending>();
		infos.insert(uid, p);
		auto ready = [p](UserInfo i) {
			p->info = std::move(i);
			p->ready = true;
			auto w = std::move(p->waiters);
			for (auto &f : w)
				f(p->info);
		};
		if (l.platform == "youtube") {
			ready(UserInfo{});
		} else if (l.platform == "kick") {
			if (testing) {
				UserInfo i;
				i.created = now_ms() - 200LL * 86400000;
				i.followed = now_ms() - 20LL * 86400000;
				ready(i);
			} else {
				kick_user(l.login, guard([ready](const QJsonObject &j) {
						  UserInfo i;
						  if (!j.isEmpty()) {
							  i.created = iso_ms(j.value("created_at").toString());
							  i.avatar = j.value("profile_pic").toString();
							  i.months = j.value("subscribed_for").toInt();
							  QString fs = j.value("following_since").toString();
							  i.followed = fs.isEmpty() ? 0 : iso_ms(fs);
							  QJsonObject b = j.value("banned").toObject();
							  if (!j.value("banned").isNull() && !b.isEmpty()) {
								  qint64 until = iso_ms(b.value("expires_at").toString());
								  i.banned = until > now_ms()
										     ? "Timed out for " + dur(std::llround((until - now_ms()) / 1000.0))
									     : b.value("permanent").toBool(true) ? "Banned"
														  : "";
							  }
						  }
						  ready(i);
					  }));
			}
		} else {
			user_info(uid, guard([this, uid, ready](const UserInfo &u) {
					  if (testing) {
						  UserInfo i = u;
						  i.followed = now_ms() - 50LL * 86400000;
						  ready(i);
						  return;
					  }
					  mod->call("GET", "channels/followers?broadcaster_id=" + room_id + "&user_id=" + enc(uid),
						    guard([u, ready](Answer a) {
							    UserInfo i = u;
							    if (a.ok())
								    i.followed = iso_ms(a.json.value("data").toArray().at(0).toObject().value(
									    "followed_at").toString());
							    ready(i);
						    }));
				  }));
		}
	}
	if (p->ready)
		done(p->info);
	else
		p->waiters.push_back(std::move(done));
}

// A viewer looked up by name, once each: kick.com's channel API (answers without a login) or Twitch's
void Session::lookup(QHash<QString, std::shared_ptr<Lookup>> &cache, const QString &login,
		     std::function<void(std::function<void(QJsonObject)>)> ask, std::function<void(const QJsonObject &)> done)
{
	auto p = cache.value(login);
	if (!p) {
		p = std::make_shared<Lookup>();
		cache.insert(login, p);
		ask([p](QJsonObject j) {
			p->j = std::move(j);
			p->ready = true;
			auto w = std::move(p->waiters);
			for (auto &f : w)
				f(p->j);
		});
	}
	if (p->ready)
		done(p->j);
	else
		p->waiters.push_back(std::move(done));
}

void Session::kick_user(const QString &login, std::function<void(const QJsonObject &)> done)
{
	lookup(kick_users, login,
	       [this, login](std::function<void(QJsonObject)> put) {
		       if (testing)
			       return put(QJsonObject{{"id", 900}, {"username", login}});
		       get("https://kick.com/api/v2/channels/" + enc(kick_channel).toStdString() + "/users/" +
				   enc(login).toStdString(),
			   [put](HttpResult r) { put(r.ok() ? jobj(r.body) : QJsonObject()); });
	       },
	       std::move(done));
}

void Session::twitch_user(const QString &login, std::function<void(const QJsonObject &)> done)
{
	lookup(twitch_users, login,
	       [this, login](std::function<void(QJsonObject)> put) {
		       if (testing)
			       return put(QJsonObject{{"id", "u" + login}, {"display_name", login}});
		       mod->call("GET", "users?login=" + enc(login),
				 [put](Answer a) { put(a.json.value("data").toArray().at(0).toObject()); });
	       },
	       std::move(done));
}

// a viewer by name on a platform: their newest line here, else who the platform says it is
void Session::find_user(const QString &login, const QString &p,
			std::function<void(QString uid, QString name, LineP el)> done)
{
	QString key = login_key(login);
	const auto &ls = ui->view->lines();
	for (auto it = ls.rbegin(); it != ls.rend(); ++it) {
		const LineP &x = *it;
		if (x->platform == p && !x->uid.isEmpty() && login_key(x->login) == key && x->kind != Line::Held) {
			done(x->uid, x->name, x);
			return;
		}
	}
	QString lg = login.toLower();
	if (lg.startsWith('@'))
		lg.remove(0, 1);
	if (p == "youtube") // (looking someone up costs YouTube quota: only who chatted here)
		return done({}, {}, nullptr);
	if (p == "kick")
		kick_user(lg, [lg, done](const QJsonObject &j) {
			QString id = j.value("id").isDouble() ? QString::number((qint64)j.value("id").toDouble()) : j.value("id").toString();
			if (id.isEmpty())
				return done({}, {}, nullptr);
			QString u = j.value("username").toString();
			done("k" + id, u.isEmpty() ? lg : u, nullptr);
		});
	else
		twitch_user(lg, [lg, done](const QJsonObject &u) {
			QString id = u.value("id").toString();
			if (id.isEmpty())
				return done({}, {}, nullptr);
			QString n = u.value("display_name").toString();
			done(id, n.isEmpty() ? lg : n, nullptr);
		});
}

// an @name clicked (or /user): their card, from their newest line here, or without a message
void Session::open_user(const QString &login_in, const QString &p)
{
	QString login = login_in.toLower();
	if (login.startsWith('@'))
		login.remove(0, 1);
	if (login.isEmpty())
		return;
	find_user(login, p, guard([this, login, p](QString uid, QString name, LineP el) {
			  if (el) {
				  open_card(el);
				  return;
			  }
			  auto l = std::make_shared<Line>();
			  l->platform = p;
			  l->login = login;
			  l->uid = uid;
			  l->name = name.isEmpty() ? login : name;
			  l->name_color = name_color("", login);
			  open_card(l);
			  if (uid.isEmpty())
				  card_say("Couldn't find " + login + " on " + pname(p), true);
		  }));
}

// Pop out: Twitch's own viewer card, with their whole history in the channel, in the browser.
// Kick has no viewer card page: theirs is their channel page.
void Session::pop_out(const Line &l)
{
	if (l.platform == "kick")
		st::open_url("https://kick.com/" + enc(l.login).toStdString());
	else if (l.platform == "youtube")
		st::open_url("https://www.youtube.com/channel/" + enc(l.uid.mid(1)).toStdString());
	else
		st::open_url("https://www.twitch.tv/popout/" + enc(channel).toStdString() + "/viewercard/" +
			     enc(l.login).toStdString() + "?popout=");
}

// History: only one viewer's lines, right here
void Session::show_only(const LineP &l)
{
	only_line = l;
	only_uid = l ? l->uid : QString();
	ui->view->set_only(only_uid);
	ui->only_bar->setVisible(!!l);
	if (l)
		ui->only_text->setText("Only " + (l->name.isEmpty() ? l->login : strip_login(l->name)) + "'s messages");
	ui->place();
}

// ------------------------------------------------------------------ the gear menu

void Session::open_menu()
{
	close_card();
	Menu &m = ui->menu;
	was_following = ui->view->following();
	m.sheet->show();
	if (!ui->w->isAncestorOf(QApplication::focusWidget()))
		ui->w->setFocus(Qt::OtherFocusReason); // (for Escape)
	ui->gear->setProperty("open", true);
	restyle(ui->gear);
	m.say->setText("");
	// the switches change Twitch's modes; Kick has no API for them
	m.kicknote->setVisible(kick_on);
	for (QPushButton *b : m.modes->findChildren<QPushButton *>())
		b->setEnabled(twitch_on || testing);
	m.feed->setVisible(twitch_on);
	paint_menu();
	ui->view->set_held(true);
	ui->place();
	m.scroll->verticalScrollBar()->setValue(0);
}

void Session::close_menu()
{
	if (!ui->menu.sheet->isVisible())
		return;
	ui->menu.sheet->hide();
	ui->gear->setProperty("open", false);
	restyle(ui->gear);
	ui->view->set_held(false);
	if (was_following)
		ui->view->to_bottom();
}

void Session::paint_menu()
{
	Menu &m = ui->menu;
	const auto &s = room_modes;
	set_on(m.m[0], s.value("emote-only") == "1");
	set_on(m.m[1], s.value("subs-only") == "1");
	set_on(m.m[2], s.value("r9k") == "1");
	for (int i = 0; i < 6; i++)
		set_on(m.slow[i], SLOW[i] == s.value("slow").toInt());
	int fol = s.contains("followers-only") ? s.value("followers-only").toInt() : -1;
	for (int i = 0; i < 6; i++)
		set_on(m.fol[i], FOL[i] == fol);
	set_on(m.feed_on, activity);
	set_on(m.feed_off, !activity);
	set_on(m.scr_on, scr::is_on());
	set_on(m.scr_off, !scr::is_on());
	paint_sound();
}

void Session::paint_sound()
{
	Menu &m = ui->menu;
	for (int i = 0; i < 3; i++)
		set_on(m.snd[i], snd_mode == SND[i]);
	for (int i = 0; i < 2; i++)
		set_on(m.file[i], snd_file == FILES[i]);
	for (int i = 0; i < 5; i++)
		set_on(m.quiet[i], snd_quiet == QUIET[i]);
	m.sndq->setVisible(snd_mode == "quiet");
	{
		QSignalBlocker b(m.vol);
		m.vol->setValue(snd_vol);
	}
	m.pct->setText(QString::number(snd_vol) + "%");
}

void Session::mode_click(int group, int i)
{
	const auto &s = room_modes;
	QJsonObject body;
	if (group == 0) {
		if (i == 0)
			body = {{"emote_mode", s.value("emote-only") != "1"}};
		else if (i == 1)
			body = {{"subscriber_mode", s.value("subs-only") != "1"}};
		else
			body = {{"unique_chat_mode", s.value("r9k") != "1"}};
	} else if (group == 1) {
		body = SLOW[i] ? QJsonObject{{"slow_mode", true}, {"slow_mode_wait_time", SLOW[i]}} : QJsonObject{{"slow_mode", false}};
	} else {
		body = FOL[i] >= 0 ? QJsonObject{{"follower_mode", true}, {"follower_mode_duration", FOL[i]}}
				   : QJsonObject{{"follower_mode", false}};
	}
	set_modes(body, guard([this](QString err) { ui->menu.say->setText(err); }));
}

void Session::feed_click(bool on)
{
	activity = on;
	save_setting({{"activity", on}});
	ui->view->set_activity(on);
	paint_menu();
	es_subscribe();
	kf_sync();
}

void Session::sound_click(int group, int i)
{
	auto note = [this](const QString &t) {
		ui->menu.sndnote->setText(t);
		ui->menu.sndnote->setVisible(!t.isEmpty());
	};
	if (group == 0) {
		snd_mode = SND[i];
		save_setting({{"sound", snd_mode}});
	} else if (group == 1) {
		snd_quiet = QUIET[i];
		save_setting({{"soundQuiet", snd_quiet}});
	} else if (group == 2) {
		snd_file = FILES[i];
		save_setting({{"soundFile", snd_file}});
		note("");
		if (snd_vol > 0)
			chime(); // hear the one picked
	} else {
		if (snd_vol > 0)
			chime();
		else
			note("The volume is at 0%.");
	}
	paint_sound();
}

void Session::vol_moved(int v, bool released)
{
	snd_vol = std::clamp(v, 0, 200);
	ui->menu.pct->setText(QString::number(snd_vol) + "%");
	if (!released)
		return;
	save_setting({{"soundVolume", snd_vol}});
	ui->menu.sndnote->hide();
	if (snd_vol > 0)
		chime(); // let go: hear it
}

// a setting changed here: the plugin keeps it, and the settings page shows it
void Session::save_setting(const QJsonObject &patch)
{
	for (auto it = patch.begin(); it != patch.end(); ++it) {
		S[it.key()] = it.value();
		ui->S[it.key()] = it.value(); // (so the change coming back doesn't restart Chat+)
	}
	st::chat_settings_patch(QJsonDocument(patch).toJson(QJsonDocument::Compact).toStdString());
}

// Settings changed on the settings page (or here) that apply without starting over
void Session::apply_live(const QJsonObject &next, const QStringList &changed)
{
	S = next;
	auto B = [this](const char *k, bool def) { return S.contains(k) ? S.value(k).toBool(def) : def; };
	snd_mode = QStringList{"off", "quiet", "all"}.contains(S.value("sound").toString()) ? S.value("sound").toString() : "quiet";
	int q = S.value("soundQuiet").toVariant().toInt();
	snd_quiet = QList<int>{30, 60, 120, 300, 600}.contains(q) ? q : 120;
	snd_file = S.value("soundFile").toString() == "low" ? "low" : "tap";
	snd_vol = S.contains("soundVolume") ? std::clamp(S.value("soundVolume").toVariant().toInt(), 0, 200) : 80;
	snd_automod = B("soundAutomod", false);
	if (changed.contains("activity") && activity != B("activity", false)) {
		activity = B("activity", false);
		ui->view->set_activity(activity);
		es_subscribe();
		kf_sync();
	}
	ui->view->set_hide_deleted(S.value("deleted").toString() == "hide");
	ui->view->set_zoom(S.value("textSize").toDouble(13) / 13.0);
	paint_menu();
}

// ------------------------------------------------------------------ sending

void Session::paint_target()
{
	ui->target->setVisible(multi);
	auto on = [this](const QString &p) { return reply ? reply->platform == p : target == "both" || target == p; };
	const QStringList pfs = on_list();
	const int w = std::max(1, (int)pfs.size()) * 18 - 4;
	const qreal dpr = ui->w->devicePixelRatioF();
	QPixmap pm(QSize(w, 14) * dpr);
	pm.setDevicePixelRatio(dpr);
	pm.fill(Qt::transparent);
	{
		QPainter p(&pm);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		int x = 0;
		for (const QString &pf : pfs) {
			QVector<Run> mk = mark(pf, 14);
			if (const Img *img = images::find(mk[0].url, 14, dpr); img && !img->frames.isEmpty()) {
				p.setOpacity(on(pf) ? 1.0 : 0.2);
				p.drawImage(QRect(x, 0, 14, 14), img->frames[0]);
			}
			x += 18;
		}
	}
	ui->target->setIcon(QIcon(pm));
	ui->target->setIconSize(QSize(w, 14));
	QStringList names;
	for (const QString &pf : pfs)
		names << pname(pf);
	QString all = names.size() > 1 ? names.mid(0, names.size() - 1).join(", ") + " and " + names.back() : names.join("");
	ui->target->setToolTip(reply ? "Replying on " + pname(reply->platform)
				     : "Sending to " + (target == "both" ? all : pname(target)) + " (click to change)");
	if (!ui->say->property("bad").toBool())
		ui->say->setPlaceholderText(multi && !reply && target != "both" ? "Send a message to " + pname(target)
										: "Send a message");
}

void Session::target_click()
{
	if (reply)
		return;
	// all of them, then each one that's on, in turn
	QStringList order = QStringList{"both"} + on_list();
	int i = order.indexOf(target);
	target = order.value((i + 1) % order.size(), "both");
	st::Data saved = st::data_new();
	obs_data_set_string(saved.get(), "target", target.toUtf8().constData());
	obs_data_save_json_safe(saved.get(), st::config_path("chatplus-ui.json").c_str(), "tmp", "bak");
	paint_target();
	ui->say->setFocus();
}

void Session::reply_to(const LineP &l)
{
	if (l && !l->id.isEmpty())
		reply = Reply{l->id, l->platform, l->name.isEmpty() ? l->login : strip_login(l->name)};
	else
		reply.reset();
	ui->replying->setVisible(!!reply);
	paint_target();
	if (reply) {
		ui->reply_text->setText("Replying to " + (reply->name.startsWith('@') ? QString() : QString("@")) + reply->name + (multi ? " on " + pname(reply->platform) : QString()));
		ui->say->setFocus();
	}
	ui->place();
}

void Session::say_error(const QString &text)
{
	SayBox *b = ui->say;
	b->setProperty("bad", true);
	restyle(b);
	b->setToolTip(text);
	QString v = b->text();
	b->clear();
	b->setPlaceholderText(text);
	after(3000, [this, v] {
		SayBox *b = ui->say;
		b->setProperty("bad", false);
		restyle(b);
		b->setToolTip("Tab completes names and emotes; / for commands");
		paint_target();
		if (b->text().isEmpty())
			b->setText(v);
	});
}

void Session::enter()
{
	SayBox *box = ui->say;
	QString text = box->text().trimmed();
	if (text.isEmpty())
		return;
	if (text.startsWith('/')) { // a command: runs here, never sent
		box->setEnabled(false);
		command(text, guard([this, text](QString err) {
			ui->say->setEnabled(true);
			ui->say->setFocus();
			if (!err.isEmpty())
				return say_error(err);
			last = text;
			ui->say->clear();
			comp.reset();
			paint_hint();
		}));
		return;
	}
	QStringList to;
	if (reply)
		to << reply->platform;
	else
		for (const QString &p : on_list())
			if (target == "both" || target == p || !multi)
				to << p;
	if (to.contains("youtube") && !ymod->has_login())
		return say_error(to.size() > 1 ? "To chat on YouTube from here, sign in to YouTube in Sintools (All settings)"
					       : NO_LOGIN[YT]);
	bool ready = !to.isEmpty();
	for (const QString &p : to)
		if (room_for(p).isEmpty())
			ready = false;
	if (!ready)
		return say_error("Not connected to chat yet");
	auto sent = guard([this, text, to](QString err) {
		ui->say->setEnabled(true);
		ui->say->setFocus();
		if (!err.isEmpty())
			return say_error(err);
		if (testing)
			for (const QString &p : to) {
				Msg m;
				m.platform = p;
				m.cmd = "PRIVMSG";
				m.nick = channel;
				m.text = text;
				m.set("display-name", channel);
				m.set("color", "#B22222");
				m.set("badges", "broadcaster/1");
				m.set("id", "me" + p + QString::number(now_ms()));
				m.set("user-id", room_for(p));
				m.set("room-id", room_for(p));
				on_message(m);
			}
		last = text;
		ui->say->clear();
		reply_to(nullptr);
		ui->view->to_bottom();
	});
	box->setEnabled(false);
	if (testing)
		return sent(QString());
	auto errs = std::make_shared<Errs>(Errs{(int)to.size(), to.size() > 1, {}, sent});
	QString rid = reply ? reply->id : QString();
	for (const QString &p : to) {
		QString t = text;
		if (p == "youtube" && reply) { // (YouTube has no replies: their @name goes in front)
			QString at = reply->name.startsWith('@') ? reply->name : "@" + reply->name;
			if (!t.startsWith(at, Qt::CaseInsensitive))
				t = at + " " + t;
		}
		api(p)->send(room_for(p), t, rid, guard([errs, p](QString e) { errs->one(p, e); }));
	}
}

// ------------------------------------------------------------------ commands

// "/timeout name 5m" -> "" when it ran, or what went wrong. For where the box sends (both chats, or
// the one picked); Twitch-only ones only to Twitch (Kick has no API for them).
void Session::command(const QString &text, std::function<void(QString)> done)
{
	QStringList args = text.mid(1).split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
	QString c = args.isEmpty() ? QString() : args.takeFirst().toLower();
	const Cmd *d = find_cmd(c);
	if (!d)
		return done("There's no /" + c + ": /help lists the commands");
	QStringList sends;
	for (const QString &p : on_list())
		if (!multi || target == "both" || target == p)
			sends << p;
	if (sends.contains("youtube") && !ymod->has_login() && c != "user" && c != "help")
		sends.removeAll("youtube"); // (OBSPETS reads it, but only Sintools' own sign-in can moderate it)
	QStringList to;
	if (d->t)
		to = sends.contains("twitch") ? QStringList{"twitch"} : QStringList{};
	else if (c == "user" || c == "help")
		to = sends.mid(0, 1);
	else
		to = sends;
	if (to.isEmpty())
		return done(d->t && !sends.isEmpty() ? "/" + c + " works only on Twitch (Kick and YouTube have no API for it)"
						     : "Not connected to chat yet");
	for (const QString &p : to)
		if (room_for(p).isEmpty())
			return done("Not connected to chat yet");
	auto errs = std::make_shared<Errs>(Errs{(int)to.size(), to.size() > 1, {}, done});
	for (const QString &p : to)
		run_cmd(c, p, args, guard([errs, p](QString e) { errs->one(p, e); }));
}

// with a viewer by name: their id (not the channel itself)
void Session::on_user(const QString &p, const QString &name, std::function<void(QString uid, std::function<void(QString)>)> run,
		      std::function<void(QString)> done)
{
	if (name.isEmpty())
		return done("Who? Add their name");
	find_user(name, p, guard([this, p, name, run, done](QString uid, QString, LineP) {
			  QString n = name;
			  if (n.startsWith('@'))
				  n.remove(0, 1);
			  if (uid.isEmpty())
				  return done("No " + n + " on " + pname(p));
			  if (uid == room_for(p))
				  return done("That's you");
			  run(uid, done);
		  }));
}

void Session::run_cmd(const QString &c, const QString &p, QStringList args, std::function<void(QString)> done)
{
	const int pf = pf_index(p);
	Api *m = api(p);
	QString room = room_for(p);
	auto fake_chat = [this, p](const QString &cmd, QString name, const QString &uid, QHash<QString, QString> ex = {}) {
		Msg msg;
		msg.platform = p;
		msg.cmd = cmd;
		if (name.startsWith('@'))
			name.remove(0, 1);
		msg.text = name;
		msg.set("target-user-id", uid);
		for (auto it = ex.begin(); it != ex.end(); ++it)
			msg.tags.insert(it.key(), it.value());
		on_message(msg);
	};
	// Twitch calls that need the moderator's id
	auto as_me = [this](std::function<void(const Me &)> go, std::function<void(QString)> done) {
		mod->who(guard([go, done](const Me *me) {
			if (!me)
				return done(NO_LOGIN[TW]);
			go(*me);
		}));
	};
	if (c == "ban" || c == "timeout") {
		QString name = args.value(0);
		QStringList why = args.mid(1);
		qint64 s = c == "ban" ? 0 : 600;
		if (s > 0 && !why.isEmpty() && secs(why[0]) >= 0)
			s = secs(why.takeFirst());
		if (s > 1209600)
			return done("At most 2 weeks");
		QString reason = why.join(' ');
		on_user(p, name,
			[this, m, room, s, reason, name, fake_chat, pf](QString uid, std::function<void(QString)> d) {
				if (testing) {
					QHash<QString, QString> ex;
					if (s)
						ex.insert("ban-duration", QString::number(s));
					fake_chat("CLEARCHAT", name, uid, ex);
					return d({});
				}
				m->ban(room, uid, (int)s, reason, [d, pf](QString e) { d(scope_hint(e, pf)); });
			},
			done);
	} else if (c == "unban" || c == "untimeout") {
		on_user(p, args.value(0),
			[this, m, room, pf](QString uid, std::function<void(QString)> d) {
				if (testing)
					return d({});
				m->unban(room, uid, [d, pf](QString e) { d(scope_hint(e, pf)); });
			},
			done);
	} else if (c == "warn") {
		if (args.size() < 2)
			return done("Add a reason");
		QString reason = args.mid(1).join(' ');
		on_user(p, args.value(0),
			[this, reason, as_me](QString uid, std::function<void(QString)> d) {
				if (testing)
					return d({});
				as_me(
					[this, uid, reason, d](const Me &me) {
						mod->call("POST", "moderation/warnings?broadcaster_id=" + room_id + "&moderator_id=" + me.id,
							  QJsonObject{{"data", QJsonObject{{"user_id", uid}, {"reason", reason}}}},
							  [d](Answer a) { d(scope_hint(a.error, TW)); });
					},
					d);
			},
			done);
	} else if (c == "user") {
		if (args.isEmpty())
			return done("Who? Add their name");
		open_user(args[0], p);
		done({});
	} else if (c == "clear") {
		if (testing) {
			fake_chat("CLEARCHAT", "", "");
			return done({});
		}
		as_me(
			[this, done](const Me &me) {
				mod->call("DELETE", "moderation/chat?broadcaster_id=" + room_id + "&moderator_id=" + me.id,
					  [done](Answer a) { done(scope_hint(a.error, TW)); });
			},
			done);
	} else if (c == "slow") {
		qint64 n = args.isEmpty() ? 30 : secs(args[0]);
		if (n < 3 || n > 120)
			return done("Slow mode is 3 to 120 seconds");
		set_modes({{"slow_mode", true}, {"slow_mode_wait_time", (int)n}}, done);
	} else if (c == "followers") {
		static const QRegularExpression bare("^\\d+$");
		QString a = args.value(0);
		qint64 n = a.isEmpty() ? 0 : secs(bare.match(a).hasMatch() ? a + "m" : a); // a bare number is minutes
		if (n < 0 || n > 7776000)
			return done("At most 3 months");
		set_modes({{"follower_mode", true}, {"follower_mode_duration", (int)std::llround(n / 60.0)}}, done);
	} else if (c == "slowoff") {
		set_modes({{"slow_mode", false}}, done);
	} else if (c == "followersoff") {
		set_modes({{"follower_mode", false}}, done);
	} else if (c == "subscribers" || c == "subscribersoff") {
		set_modes({{"subscriber_mode", c == "subscribers"}}, done);
	} else if (c == "emoteonly" || c == "emoteonlyoff") {
		set_modes({{"emote_mode", c == "emoteonly"}}, done);
	} else if (c == "uniquechat" || c == "uniquechatoff") {
		set_modes({{"unique_chat_mode", c == "uniquechat"}}, done);
	} else if (c == "marker") {
		auto said = [this](qint64 s) {
			add(sys(QString("Marker added at %1:%2:%3")
					.arg(s / 3600)
					.arg((s / 60) % 60, 2, 10, QChar('0'))
					.arg(s % 60, 2, 10, QChar('0')),
				"twitch"));
		};
		if (testing) {
			said(5025);
			return done({});
		}
		QJsonObject body{{"user_id", room_id}};
		if (!args.isEmpty())
			body["description"] = args.join(' ').left(140);
		mod->call("POST", "streams/markers", body, guard([said, done](Answer a) {
				  static const QRegularExpression off("not live|offline", QRegularExpression::CaseInsensitiveOption);
				  if (!a.ok())
					  return done(off.match(a.error).hasMatch() ? "Markers need the stream to be live" : a.error);
				  said((qint64)a.json.value("data").toArray().at(0).toObject().value("position_seconds").toDouble());
				  done({});
			  }));
	} else if (c == "help") {
		for (const Cmd &d : CMDS)
			if (!d.t || twitch_on)
				add(sys(QString("/%1%2: %3%4")
						.arg(d.name, *d.use ? QString(" ") + d.use : QString(), d.what,
						     d.t && (kick_on || yt_on) ? " (Twitch)" : "")));
		done({});
	} else {
		done({});
	}
}

// What a / in the box can do: the commands that start with what's typed (click one to pick it)
void Session::paint_hint()
{
	static const QRegularExpression re("^/(\\S*)(\\s?)");
	SayBox *box = ui->say;
	auto m = re.match(box->text());
	std::vector<const Cmd *> rows;
	if (m.hasMatch() && box->hasFocus()) {
		QString w = m.captured(1).toLower();
		for (const Cmd &d : CMDS)
			if ((!d.t || twitch_on) && (!m.captured(2).isEmpty() ? w == d.name : QString(d.name).startsWith(w)))
				rows.push_back(&d);
	}
	clear_layout(ui->hint_lay);
	ui->hint->setVisible(!rows.empty());
	if (rows.empty())
		return;
	for (const Cmd *d : rows) {
		auto *r = new HintRow(ui->hint);
		r->setObjectName("hintRow");
		r->setTextFormat(Qt::RichText);
		r->setText(QString("<b style=\"color:#efeff1\">/%1%2</b>&nbsp;&nbsp;%3%4")
				   .arg(d->name, *d->use ? QString(" ") + QString(d->use).toHtmlEscaped() : QString(), d->what,
					d->t && kick_on ? " (Twitch)" : ""));
		r->setProperty("on", rows.size() == 1);
		r->setCursor(Qt::PointingHandCursor);
		QString name = d->name;
		r->on_pick = [u = ui, name] {
			auto s = u->s;
			if (!s)
				return;
			u->say->setText("/" + name + " ");
			s->comp.reset();
			s->after(0, [s = s.get()] { s->paint_hint(); }); // (not while this row handles the click)
		};
		ui->hint_lay->addWidget(r);
	}
	ui->place();
}

// Tab: complete the word before the cursor (again: the next match, Shift+Tab: the one before).
// A name from who chatted lately, newest first, or an emote; "@" for names only; "/" for commands.
void Session::complete(bool back)
{
	SayBox *box = ui->say;
	if (!comp) {
		QString v = box->text();
		int start = box->hasSelectedText() ? box->selectionStart() : box->cursorPosition();
		int end = box->hasSelectedText() ? box->selectionEnd() : box->cursorPosition();
		QString head = v.left(start);
		static const QRegularExpression last_word("\\S*$");
		QString w = last_word.match(head).captured(0);
		if (w.isEmpty())
			return;
		QString before = head.left(head.size() - w.size()), lw = w.toLower();
		QStringList found;
		if (before.isEmpty() && w.startsWith('/')) {
			for (const Cmd &d : CMDS)
				if ((!d.t || twitch_on) && QString(d.name).startsWith(lw.mid(1)))
					found << "/" + QString(d.name);
		} else {
			bool at = w.startsWith('@');
			QString p = at ? lw.mid(1) : lw;
			for (int i = chatter_order.size() - 1; i >= 0; i--) {
				const QString &l = chatter_order[i];
				QString n = chatter_names.value(l, l);
				if (l.startsWith(p) || n.toLower().startsWith(p))
					found << (at ? "@" : "") + n;
			}
			if (!at) {
				QSet<QString> em;
				for (auto it = extra.keyBegin(); it != extra.keyEnd(); ++it)
					if (it->toLower().startsWith(p))
						em.insert(*it);
				for (const QString &k : seen_emotes)
					if (k.toLower().startsWith(p))
						em.insert(k);
				QStringList e(em.begin(), em.end());
				std::sort(e.begin(), e.end(), [](const QString &a, const QString &b) {
					return a.size() != b.size() ? a.size() < b.size() : QString::localeAwareCompare(a, b) < 0;
				});
				found += e;
			}
		}
		if (found.isEmpty())
			return;
		comp = Comp{before, v.mid(end), found, back ? (int)found.size() - 1 : 0};
	} else {
		comp->i = (comp->i + (back ? -1 : 1) + comp->list.size()) % comp->list.size();
	}
	QString head = comp->before + comp->list[comp->i] + " ";
	QString after_text = comp->after.startsWith(' ') ? comp->after.mid(1) : comp->after;
	box->blockSignals(true); // (typing resets the completion; this isn't typing)
	box->setText(head + after_text);
	box->setCursorPosition(head.size());
	box->blockSignals(false);
	paint_hint();
}

// ------------------------------------------------------------------ the list's own buttons

// Shift + pointer: 0 Delete, 1 10m, 2 Reply
void Session::quick(const LineP &l, int which)
{
	if (!l || l->login.isEmpty() || l->kind == Line::Sys || l->kind == Line::Held)
		return;
	const int pf = pf_index(l->platform);
	if (which == 0) {
		if (l->id.isEmpty() || l->del || fake(*l, "CLEARMSG"))
			return;
		api(l->platform)->remove(room_of(*l), l->id, guard([this, pf](QString e) {
						 if (!e.isEmpty())
							 add(sys(pf == YT ? "Couldn't delete that message: " + e
									  : QString("Couldn't delete that message (%1?)").arg(SIGN_IN_AGAIN[pf])));
					 }));
	} else if (which == 1) {
		if (l->uid.isEmpty() || l->uid == room_of(*l) || fake(*l, "CLEARCHAT", {{"ban-duration", "600"}}))
			return;
		QString p = l->platform;
		api(p)->ban(room_of(*l), l->uid, 600, "", guard([this, pf, p](QString e) {
				    if (!e.isEmpty())
					    add(sys("Couldn't time them out: " + scope_hint(e, pf), p));
			    }));
	} else if (!l->id.isEmpty()) {
		reply_to(l);
	}
}

bool Session::quick_ok(const Line &l, int which) const
{
	if (l.login.isEmpty() || l.kind == Line::Sys || l.kind == Line::Held)
		return false;
	if (which == 0)
		return !l.id.isEmpty() && !l.del;
	if (which == 1)
		return !l.uid.isEmpty() && l.uid != room_of(l);
	return !l.id.isEmpty();
}

// AutoMod's Allow / Deny
void Session::held_click(const LineP &l, bool allow)
{
	if (l->held_state != 0)
		return;
	l->held_state = 1;
	ui->view->changed(l.get());
	if (testing) {
		held_done(*l, allow ? "approved" : "denied", channel);
		return;
	}
	mod->who(guard([this, l, allow](const Me *me) {
		auto fail = [this, l](const QString &err) {
			static const QRegularExpression re("scope|401|403", QRegularExpression::CaseInsensitiveOption);
			l->held_state = 0;
			if (!l->labels.isEmpty())
				l->labels[0].text =
					(re.match(err).hasMatch() ? "Sign out of Twitch and back in (gear button, All settings): " : "") + err;
			l->lw = -1;
			ui->view->changed(l.get());
		};
		if (!me)
			return fail(NO_LOGIN[TW]);
		mod->call("POST", "moderation/automod/message",
			  QJsonObject{{"user_id", me->id}, {"msg_id", l->held_id}, {"action", allow ? "ALLOW" : "DENY"}},
			  guard([fail](Answer a) {
				  if (!a.ok())
					  fail(a.error);
			  }));
	}));
}

// ------------------------------------------------------------------ ?test=1

void Session::start_test()
{
	if (channel.isEmpty())
		channel = "streamer";
	chat_live = true;
	twitch_on = true;
	kick_on = !kick_channel.isEmpty();
	multi = kick_on;
	if (kick_on) {
		KickInfo k;
		k.slug = k.name = kick_channel;
		k.channel_id = k.user_id = k.chatroom_id = 2;
		k.room_id = "k2";
		kick_info = k;
	}
	paint_target();
	set_room("1");
	Msg rs;
	rs.cmd = "ROOMSTATE";
	rs.set("room-id", "1");
	rs.set("slow", "30");
	rs.set("followers-only", "-1");
	rs.set("emote-only", "0");
	rs.set("subs-only", "0");
	rs.set("r9k", "0");
	on_message(rs);
	test_t = new QTimer(&host);
	QObject::connect(test_t, &QTimer::timeout, &host, [this] { test_tick(); });
	test_t->start(900);
	mod_feed = true;
}

void Session::test_tick()
{
	static const char *names[][3] = {{"inkwell", "#1E90FF", "subscriber/0"}, {"kurobune", "#FF4500", ""},
					 {"paperlantern", "", ""},               {"%me", "#B22222", "broadcaster/1"},
					 {"mossgarden", "#8A2BE2", "moderator/1"}, {"drywash", "#0000FF", "vip/1"},
					 {"Nightbot", "#7C7CE1", "moderator/1"}};
	static const char *lines[] = {"that play was so clean",
				      "Kappa Kappa",
				      "gg",
				      "been lurking for a while and finally saying hi. how long have you been streaming? @%me",
				      "\x01" "ACTION waves from the back\x01",
				      "first time catching the stream live, love the overlay",
				      "LUL",
				      "!discord → discord.gg/example",
				      "@inkwell same, the overlay is so clean"};
	const int i = test_i;
	const int k = i % 7;
	QString text = QString::fromUtf8(lines[i % 9]).replace("%me", channel);
	const QString name = QString::fromUtf8(names[k][0]).replace("%me", channel);
	Msg m;
	m.cmd = "PRIVMSG";
	m.nick = name.toLower();
	m.text = text;
	m.set("display-name", name);
	m.set("color", names[k][1]);
	m.set("badges", names[k][2]);
	m.set("badge-info", k == 0 ? "subscriber/14" : "");
	m.set("emotes", text.startsWith("Kappa") ? "25:0-4,6-10" : text == "LUL" ? "425618:0-2" : "");
	m.set("id", "t" + QString::number(i));
	m.set("user-id", "u" + QString::number(k));
	m.set("room-id", "1");
	m.set("tmi-sent-ts", QString::number(now_ms()));
	m.set("first-msg", i == 5 ? "1" : "0");
	m.set("returning-chatter", i == 2 ? "1" : "0");
	on_message(m);
	auto u = [](const QString &n, int k) {
		return QJsonObject{{"user_id", "u" + QString::number(k)}, {"user_login", n}, {"user_name", n}};
	};
	if (i == 9) {
		Msg n;
		n.cmd = "USERNOTICE";
		n.set("login", "drywash");
		n.set("display-name", "drywash");
		n.set("user-id", "u5");
		n.set("id", "s1");
		n.set("system-msg", "drywash subscribed at Tier 1. They've subscribed for 7 months!");
		on_message(n);
	}
	if (i == 11) {
		QJsonObject e = u("paperlantern", 2);
		e["message_id"] = "h1";
		e["message"] = QJsonObject{{"text", "buy followers at cheap-views dot com"}};
		e["reason"] = "automod";
		e["automod"] = QJsonObject{{"category", "Spam"}, {"level", 4}};
		on_event("automod.message.hold", e);
	}
	if (i == 12) {
		on_event("channel.moderate",
			 QJsonObject{{"action", "timeout"},
				     {"moderator_user_name", "mossgarden"},
				     {"timeout", QJsonObject{{"user_name", "kurobune"},
							     {"expires_at", QDateTime::currentDateTimeUtc().addSecs(600).toString(Qt::ISODate)}}}});
		Msg c;
		c.cmd = "CLEARCHAT";
		c.text = "kurobune";
		c.set("target-user-id", "u1");
		c.set("ban-duration", "600");
		on_message(c);
	}
	if (i == 13) {
		QJsonObject e = u("mossgarden", 4);
		e["user_input"] = "";
		e["reward"] = QJsonObject{{"id", "r1"}, {"title", "Pet Yuki"}};
		on_event("channel.channel_points_custom_reward_redemption.add", e);
	}
	if (i == 14) {
		Msg a;
		a.cmd = "USERNOTICE";
		a.text = "Stream starts in 5, grab a drink!";
		a.set("login", channel);
		a.set("display-name", channel);
		a.set("user-id", "1");
		a.set("id", "a1");
		a.set("msg-id", "announcement");
		a.set("msg-param-color", "ORANGE");
		a.set("system-msg", "");
		on_message(a);
	}
	if (i == 16) {
		QJsonObject e = u("saltflat", 9);
		e["id"] = "ur1";
		e["text"] = "sorry about the caps, won't happen again";
		on_event("channel.unban_request.create", e);
	}
	if (kick_on)
		kick_test(i);
	if (i % 4 == 2)
		activity_test(i >> 2);
	test_i++;
}

// ?test=1: the activity feed's events, one every few lines and over again, through the same code
// live ones take (shown while the feed is on)
void Session::activity_test(int j)
{
	auto u = [](const QString &n, int k) {
		return QJsonObject{{"user_id", "u" + QString::number(k)}, {"user_login", n}, {"user_name", n}};
	};
	QString train = "ht" + QString::number(j / 9);
	QJsonArray top{QJsonObject{{"user_name", "drywash"}, {"type", "bits"}, {"total", 500}},
		       QJsonObject{{"user_name", "inkwell"}, {"type", "subscription"}, {"total", 1000}}};
	switch (j % 9) {
	case 0:
		on_event("channel.follow", u("paperlantern", 2 + 10 * j)); // a new id each round
		break;
	case 1:
		on_event("channel.hype_train.begin", {{"id", train}, {"level", 1}, {"type", "regular"}, {"is_shared_train", false}});
		break;
	case 2: {
		Msg m;
		m.cmd = "PRIVMSG";
		m.nick = "kurobune";
		m.text = "Cheer100 that clutch deserved it";
		m.set("display-name", "kurobune");
		m.set("color", "#FF4500");
		m.set("bits", "100");
		m.set("id", "c" + QString::number(j));
		m.set("user-id", "u1");
		m.set("room-id", "1");
		m.set("tmi-sent-ts", QString::number(now_ms()));
		on_message(m);
		break;
	}
	case 3: {
		QJsonObject e = u("drywash", 5);
		e["bits"] = 100;
		e["type"] = "power_up";
		e["power_up"] = QJsonObject{{"type", "celebration"}, {"emote", QJsonObject{{"id", "425618"}, {"name", "LUL"}}}};
		on_event("channel.bits.use", e);
		break;
	}
	case 4:
		on_event("channel.hype_train.progress", {{"id", train}, {"level", 2}, {"type", "regular"}});
		break;
	case 5: {
		QJsonObject e = u("mossgarden", 4);
		e["reward"] = QJsonObject{{"type", "chosen_sub_emote_unlock"},
					  {"channel_points", 1200},
					  {"emote", QJsonObject{{"id", "25"}, {"name", "Kappa"}}}};
		on_event("channel.channel_points_automatic_reward_redemption.add", e);
		break;
	}
	case 6: {
		QJsonObject e = u("inkwell", 0);
		e["charity_name"] = "Water.org";
		e["amount"] = QJsonObject{{"value", 500}, {"decimal_places", 2}, {"currency", "USD"}};
		on_event("channel.charity_campaign.donate", e);
		break;
	}
	case 7:
		on_event("channel.shoutout.receive", {{"from_broadcaster_user_id", "u9"},
						      {"from_broadcaster_user_login", "kurobune"},
						      {"from_broadcaster_user_name", "kurobune"},
						      {"viewer_count", 120}});
		break;
	case 8:
		on_event("channel.hype_train.end", {{"id", train}, {"level", 2}, {"type", "regular"}, {"top_contributions", top}});
		break;
	}
}

// ?test=1 with a Kick channel: Kick's own events, through the same mapping live ones take
void Session::kick_test(int i)
{
	auto ev = [this](const QString &name, const QJsonObject &data) {
		for (const Msg &m : kick::event(name, data, *kick_info))
			on_message(m);
	};
	struct Who {
		const char *name, *slug, *color;
		QJsonArray badges;
	};
	const Who who[3] = {
		{"Ashfall", "ashfall", "#53FC18", QJsonArray{QJsonObject{{"type", "subscriber"}, {"text", "Subscriber"}, {"count", 3}}}},
		{"Riverstone", "riverstone", "#FF9D00", QJsonArray{QJsonObject{{"type", "moderator"}, {"text", "Moderator"}}}},
		{"inkwell", "inkwell", "#1475E1",
		 QJsonArray{QJsonObject{{"type", "og"}, {"text", "OG"}}, QJsonObject{{"type", "verified"}, {"text", "Verified"}}}}};
	const Who &w = who[i % 3];
	QJsonObject sender{{"id", 100 + (i % 3)},
			   {"username", w.name},
			   {"slug", w.slug},
			   {"identity", QJsonObject{{"color", w.color}, {"badges", w.badges}}}};
	if (i % 2 == 0)
		ev("App\\Events\\ChatMessageEvent",
		   {{"id", "k" + QString::number(i)},
		    {"content", i % 4 == 0 ? "kick side says hi [emote:37226:KEKW]" : "same transitions on kick, nice"},
		    {"type", i == 6 ? "reply" : "message"},
		    {"created_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
		    {"sender", sender},
		    {"metadata", i == 6 ? QJsonObject{{"original_sender", QJsonObject{{"id", 101}, {"username", "Riverstone"}}},
						      {"original_message",
						       QJsonObject{{"id", "k2"}, {"content", "same transitions on kick, nice"}}}}
					: QJsonObject{}}});
	if (i == 7)
		ev("App\\Events\\SubscriptionEvent", {{"username", "Ashfall"}, {"months", 1}});
	if (i % 18 == 12)
		kick_follow({{"user_id", 200 + i}, {"login", "mossbank"}, {"name", "Mossbank"}}); // (from sindruid.com when live)
	if (i == 10)
		ev("RewardRedeemedEvent", {{"reward_title", "Pet Yuki"}, {"user_id", 102}, {"username", "inkwell"}, {"user_input", ""}});
	if (i == 15)
		ev("KicksGifted", {{"message", "for the cat"},
				   {"sender", QJsonObject{{"id", 101}, {"username", "Riverstone"}, {"username_color", "#FF9D00"}}},
				   {"gift", QJsonObject{{"amount", 100}, {"name", "Hype"}}}});
	if (i == 16)
		ev("App\\Events\\UserBannedEvent", {{"user", QJsonObject{{"id", 100}, {"username", "Ashfall"}}},
						    {"banned_by", QJsonObject{{"username", "Riverstone"}}},
						    {"permanent", false},
						    {"duration", 5}});
	if (i == 17)
		ev("GiftedSubscriptionsEvent",
		   {{"gifter_username", "inkwell"}, {"gifted_usernames", QJsonArray{"a", "b", "c"}}, {"gifter_total", 3}});
}

} // namespace cp
