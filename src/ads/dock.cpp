// The Ads dock (see dock.hpp). A port of the browser dock it replaces (sources/ad-dock/), with
// Chat+'s calls (chat/api.hpp) for Twitch's Helix and Kick's public API.
#include "dock.hpp"
#include "chat/api.hpp"
#include "chat/icons.hpp"
#include "async.hpp"
#include "images.hpp"
#include "overlay/events.hpp"
#include "settings.hpp"
#include "streaminfo/service.hpp"
#include "util.hpp"

#include <obs-frontend-api.h>

#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

namespace ads {

namespace {

const char *AMBER = "#d29922", *RED = "#f85149", *KICK_GREEN = "#53fc18";
const int LENGTHS[] = {30, 60, 90, 120, 180};

qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}

// 0:42, 12:40, 1:02:03
QString mmss(double s)
{
	qint64 n = std::max<qint64>(0, (qint64)std::ceil(s));
	qint64 h = n / 3600, m = (n / 60) % 60, sec = n % 60;
	QString out = h ? QString("%1:%2").arg(h).arg(m, 2, 10, QChar('0')) : QString::number(m);
	return out + ":" + QString("%1").arg(sec, 2, 10, QChar('0'));
}

QString ago(qint64 ms)
{
	qint64 m = std::llround(ms / 60000.0);
	if (m < 1)
		return "just now";
	if (m < 60)
		return QString("%1m ago").arg(m);
	return QString("%1h %2m ago").arg(m / 60).arg(m % 60);
}

// Twitch sends times as unix seconds or as RFC 3339, depending on the field
qint64 when(const QJsonValue &v)
{
	if (v.isDouble())
		return (qint64)v.toDouble() * 1000;
	QString s = v.toString();
	if (s.isEmpty())
		return 0;
	bool num = false;
	qint64 n = s.toLongLong(&num);
	if (num)
		return n * 1000;
	QDateTime d = QDateTime::fromString(s, Qt::ISODateWithMs);
	if (!d.isValid())
		d = QDateTime::fromString(s, Qt::ISODate);
	return d.isValid() ? d.toMSecsSinceEpoch() : 0;
}

int kick_len(int s) // Kick's ad breaks are 7-90 s
{
	return std::clamp(s, 7, 90);
}

// the thin bar under the countdown
class Bar : public QWidget {
public:
	explicit Bar(QWidget *parent) : QWidget(parent) { setFixedHeight(2); }
	void set(double f, const QColor &c)
	{
		if (f == fill && c == color)
			return;
		fill = f;
		color = c;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.fillRect(rect(), palette().color(QPalette::Button));
		if (fill > 0)
			p.fillRect(QRect(0, 0, qRound(width() * std::min(1.0, fill)), height()), color);
	}

private:
	double fill = 0;
	QColor color;
};

// one line of text, cut short with "…" when the dock is narrow (the whole of it in the tooltip);
// a hint (what to do) wraps instead, so all of it can be read
class Elided : public QLabel {
public:
	explicit Elided(QWidget *parent) : QLabel(parent) { setTextFormat(Qt::PlainText); }
	void set(const QString &t, bool wraps = false)
	{
		if (t == full && wraps == wrap)
			return;
		full = t;
		wrap = wraps;
		setWordWrap(wrap);
		setToolTip(wrap ? QString() : t);
		setText(wrap ? t : QString());
		updateGeometry();
		update();
	}
	QSize sizeHint() const override
	{
		return wrap ? QLabel::sizeHint() : QSize(fontMetrics().horizontalAdvance(full), fontMetrics().height());
	}
	QSize minimumSizeHint() const override { return wrap ? QLabel::minimumSizeHint() : QSize(0, fontMetrics().height()); }

protected:
	void paintEvent(QPaintEvent *e) override
	{
		if (wrap)
			return QLabel::paintEvent(e);
		QPainter p(this);
		p.setPen(palette().color(foregroundRole()));
		p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(full, Qt::ElideRight, width()));
	}

private:
	QString full;
	bool wrap = false;
};

} // namespace

struct Dock::Impl {
	Dock *w = nullptr;
	QWidget *auto_row = nullptr, *kick_row = nullptr;
	QLabel *auto_label = nullptr, *next = nullptr, *kick_label = nullptr;
	QPushButton *snooze = nullptr, *run = nullptr, *len_btn = nullptr;
	QPushButton *gear = nullptr; // Sintools' settings, where the sign-ins are
	QPushButton *fix = nullptr;  // "Sign in again…": shown while a sign-in is what's wrong
	Bar *bar = nullptr;
	Elided *kstat = nullptr, *msg = nullptr;
	QTimer tick;

	std::unique_ptr<cp::Api> tw, kk;
	int gen = 0;
	bool ready = false, down = false;
	// made-up tests (nothing asked or run): "1" a schedule and Kick status, "hints" the sign-in-again
	// hints, "float" only floats the dock open
	const QString test_mode = qEnvironmentVariable("SINTOOLS_ADS_TEST");
	const bool testing = test_mode == "1";
	QString accounts; // who was signed in when it last started
	int len = 90;

	struct Sched {
		bool have = false;
		qint64 next = 0, last = 0, refresh = 0, at = 0;
		int duration = 0, preroll = 0, snoozes = 0;
	} sched;
	QJsonObject kick;      // Kick's ad-break status ({} = not known)
	QString kick_note;     // what's wrong with Kick ("" = nothing)
	QString hint;          // what's wrong with Twitch, or "Connecting…" ("" = nothing)
	bool fix_tw = false, fix_kk = false; // what's wrong is the sign-in (Twitch's, Kick's)
	int asking = 0;        // who-am-I answers still to come
	qint64 ad_start = 0, ad_ends = 0, retry_at = 0, kick_ends = 0; // the last ad started here
	qint64 armed = 0, last_said = 0, last_load = 0, last_kick = 0;
	bool loading = false, kloading = false, running = false;
	bool tw_failed = false, kk_failed = false; // the last ask went wrong: again in a minute
	bool streaming = false;  // OBS is, and when it last started or stopped
	qint64 stream_at = 0;
	std::shared_ptr<ov::EsLink> es; // Twitch saying an ad starts
	bool kk_refused = false; // Kick turned the token down: not asked again until the next sign-in
	QString said_kind;

	// fn, run only while this dock and this start of it are still current
	template<class F> auto guard(F f)
	{
		QPointer<Dock> self(w);
		int g = gen;
		auto fp = std::make_shared<F>(std::move(f));
		return [self, g, fp](auto &&...a) {
			if (self && self->d && !self->d->down && self->d->gen == g)
				(*fp)(std::forward<decltype(a)>(a)...);
		};
	}

	const cp::Me *tme() const { return tw ? tw->me() : nullptr; }
	bool can(const char *scope) const
	{
		if (testing)
			return true;
		const cp::Me *m = tme();
		return m && m->scopes.contains(scope);
	}
	bool tw_ready() const { return can("channel:edit:commercial"); }
	bool kk_ready() const
	{
		if (testing)
			return true;
		if (kk_refused)
			return false;
		const cp::Me *m = kk ? kk->me() : nullptr;
		return m && (m->scopes.isEmpty() || m->scopes.contains("ads:write"));
	}

	// when the ad playing now ends: ours, or a scheduled one Twitch started (last_ad_at + its length)
	qint64 playing_until() const
	{
		const bool auto_ad = sched.last && sched.duration && std::llabs(sched.last - ad_start) > 20000;
		return std::max(ad_ends, auto_ad ? sched.last + sched.duration * 1000LL : 0LL);
	}
	bool due_schedule(qint64 t) const;
	bool due_kick(qint64 t) const;
	void listen();

	static QString who_now()
	{
		si::Service &s = si::Service::get();
		return (s.signed_in(si::TWITCH) ? s.login(si::TWITCH) : QString()) + "|" +
		       (s.signed_in(si::KICK) ? s.login(si::KICK) : QString());
	}

	QString muted() const
	{
		QColor a = w->palette().color(QPalette::WindowText), b = w->palette().color(QPalette::Window);
		auto mix = [](int x, int y) { return (x * 7 + y * 3) / 10; };
		return QColor(mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue())).name();
	}
	void restyle()
	{
		if (!msg)
			return; // (not built yet)
		QString m = muted();
		auto_label->setStyleSheet(QString("color: %1;").arg(m));
		kstat->setStyleSheet(QString("color: %1;").arg(m));
		kick_label->setStyleSheet(QString("color: %1; font-weight: bold;").arg(KICK_GREEN));
		const char *c = said_kind == "warn" ? AMBER : said_kind == "bad" ? RED : nullptr;
		msg->setStyleSheet(QString("color: %1;").arg(c ? QString(c) : m));
		fit_len();
	}
	// the length button: wide enough for its longest text in this theme
	void fit_len()
	{
		const QString was = len_btn->text();
		len_btn->setText("180s");
		len_btn->setMinimumWidth(0);
		len_btn->setMaximumWidth(QWIDGETSIZE_MAX);
		len_btn->setFixedWidth(len_btn->sizeHint().width());
		len_btn->setText(was);
	}

	void build();
	void start();
	void on_tick();
	void load_schedule();
	void load_kick();
	void paint();
	void show_text(const QString &text, const QString &kind = {});
	void say(const QString &text, const QString &kind = {});
	void run_click();
	void live_now(std::function<void(int tw, int kk)> done);
	void snooze_click();
	void cycle_length();
	void save_length();
};

void Dock::Impl::build()
{
	w->setObjectName("sintoolsAds");
	auto *v = new QVBoxLayout(w);
	v->setContentsMargins(6, 4, 6, 4);
	v->setSpacing(4);

	auto_row = new QWidget(w);
	auto *ar = new QHBoxLayout(auto_row);
	ar->setContentsMargins(0, 0, 0, 0);
	ar->setSpacing(6);
	auto_label = new QLabel("Auto ad", auto_row);
	auto_label->setToolTip("When Twitch's next scheduled ad plays. How often, and for how long, is set in the Creator "
			       "Dashboard's Ads Manager (Twitch has no API for that).");
	next = new QLabel("–", auto_row);
	next->setTextFormat(Qt::PlainText);
	QFont bold = next->font();
	bold.setBold(true);
	next->setFont(bold);
	snooze = new QPushButton(auto_row);
	snooze->hide();
	ar->addWidget(auto_label);
	ar->addWidget(next, 1);
	ar->addWidget(snooze);
	v->addWidget(auto_row);

	bar = new Bar(w);
	v->addWidget(bar);

	auto *rr = new QHBoxLayout;
	rr->setSpacing(4);
	run = new QPushButton("Run Ad", w);
	run->setCheckable(true); // (checked: armed, the next click starts it)
	run->setEnabled(false);
	run->setToolTip("Click once to arm, then again within 3 s to start an ad where you're live");
	len_btn = new QPushButton(w);
	len_btn->setToolTip("Ad length (click to change)");
	gear = new QPushButton(w);
	gear->setToolTip("Sintools settings: sign in or out of Twitch and Kick");
	gear->setFocusPolicy(Qt::NoFocus);
	if (const cp::Img *g = cp::images::find(QString("svg:") + st::icons::GEAR_SVG, 16, w->devicePixelRatioF());
	    g && !g->frames.isEmpty()) {
		QPixmap pm = QPixmap::fromImage(g->frames[0]);
		pm.setDevicePixelRatio(g->dpr);
		gear->setIcon(QIcon(pm));
		gear->setIconSize(QSize(16, 16));
	} else {
		gear->setText("⚙");
	}
	rr->addWidget(run, 1);
	rr->addWidget(len_btn);
	rr->addWidget(gear);
	v->addLayout(rr);

	kick_row = new QWidget(w);
	auto *kr = new QHBoxLayout(kick_row);
	kr->setContentsMargins(0, 0, 0, 0);
	kr->setSpacing(6);
	kick_label = new QLabel("Kick", kick_row);
	kstat = new Elided(kick_row);
	kr->addWidget(kick_label, 0, Qt::AlignTop); // (level with the first line when the status wraps)
	kr->addWidget(kstat, 1);
	kick_row->hide();
	v->addWidget(kick_row);

	msg = new Elided(w);
	v->addWidget(msg);
	fix = new QPushButton("Sign in again…", w);
	fix->setToolTip("Opens Sintools' settings at the sign-ins: sign out there, then sign in again");
	fix->hide();
	auto *fr = new QHBoxLayout;
	fr->addWidget(fix);
	fr->addStretch(1);
	v->addLayout(fr);
	v->addStretch(1);

	QObject::connect(run, &QPushButton::clicked, w, [this] { run_click(); });
	QObject::connect(snooze, &QPushButton::clicked, w, [this] { snooze_click(); });
	QObject::connect(len_btn, &QPushButton::clicked, w, [this] { cycle_length(); });
	QObject::connect(gear, &QPushButton::clicked, w, [] { st::open_settings("account"); });
	QObject::connect(fix, &QPushButton::clicked, w, [] { st::open_settings("account"); });
	tick.setInterval(500);
	QObject::connect(&tick, &QTimer::timeout, w, [this] { on_tick(); });

	st::Data saved(obs_data_create_from_json_file_safe(st::config_path("ads.json").c_str(), "bak"));
	int l = saved ? (int)obs_data_get_int(saved.get(), "length") : 0;
	if (std::find(std::begin(LENGTHS), std::end(LENGTHS), l) != std::end(LENGTHS))
		len = l;
	restyle();
}

// who is signed in, then what they can do
void Dock::Impl::start()
{
	gen++;
	tw.reset();
	kk.reset();
	sched = {};
	kick = {};
	kick_note.clear();
	hint.clear();
	fix_tw = fix_kk = false;
	armed = 0;
	asking = 0;
	loading = kloading = running = false;
	kk_refused = false;
	last_load = last_kick = 0;
	tw_failed = kk_failed = false;
	if (es)
		ov::es_want(es, {});
	es.reset();
	streaming = obs_frontend_streaming_active();
	accounts = who_now();
	if (down)
		return;
	if (testing) {
		auto_row->show();
		bar->show();
		kick_row->show();
		const qint64 t = now_ms();
		sched = {true, t + 100000, t - 20 * 60000, t + 40 * 60000, t, 90, 600, 3};
		kick = QJsonObject{{"remaining_ad_breaks", 2}, {"limits", QJsonObject{{"max", 3}, {"period_seconds", 3600}}}};
		paint();
		return;
	}
	if (test_mode == "hints") {
		auto_row->show();
		bar->show();
		kick_row->show();
		hint = "Sign out of Twitch and back in to allow ads";
		kick_note = "Sign out of Kick and back in to allow ads";
		fix_tw = fix_kk = true;
		paint();
		return;
	}
	si::Service &s = si::Service::get();
	const bool t = s.signed_in(si::TWITCH), k = s.signed_in(si::KICK);
	auto_row->setVisible(t);
	bar->setVisible(t);
	kick_row->setVisible(k);
	if (!t && !k) {
		hint = "Sign in with Twitch or Kick to run ads";
		fix_tw = true;
		paint();
		return;
	}
	cp::async_start(); // (Chat+'s workers; started already, unless its dock is missing)
	hint = "Connecting…";
	if (t) {
		asking++;
		tw = std::make_unique<cp::Api>(cp::TW, true);
		tw->who(guard([this](const cp::Me *me) {
			asking--;
			if (!me)
				hint = "Twitch refused the sign-in: sign out of Twitch and back in", fix_tw = true;
			else if (!can("channel:edit:commercial") || !can("channel:read:ads"))
				hint = "Sign out of Twitch and back in to allow ads", fix_tw = true;
			else if (hint == "Connecting…")
				hint.clear();
			listen();
			load_schedule();
			paint();
		}));
	}
	if (k) {
		asking++;
		kk = std::make_unique<cp::Api>(cp::KK, true);
		kk->who(guard([this, t](const cp::Me *me) {
			asking--;
			if (!me)
				kick_note = "Kick refused the sign-in: sign out of Kick and back in", fix_kk = true;
			else if (!kk_ready())
				kick_note = "Sign out of Kick and back in to allow ads", fix_kk = true;
			else if (!t && len > 90)
				len = 90; // (Kick only: its ad breaks are 90 s at most)
			if (!t && hint == "Connecting…")
				hint.clear();
			load_kick();
			paint();
		}));
	}
	paint();
}

void Dock::Impl::on_tick()
{
	const qint64 t = now_ms();
	if (armed && t >= armed)
		armed = 0;
	if (const bool on = obs_frontend_streaming_active(); on != streaming) {
		streaming = on;
		stream_at = t;
	}
	if (can("channel:read:ads") && due_schedule(t))
		load_schedule();
	if (kk_ready() && due_kick(t))
		load_kick();
	paint();
}

// The countdown runs here and Twitch says when an ad starts (listen()), so the schedule is asked
// for when it can have changed, and every 5 min for what's changed elsewhere (a snooze in the
// Creator Dashboard, say).
bool Dock::Impl::due_schedule(qint64 t) const
{
	const qint64 since = t - last_load;
	if (tw_failed)
		return since >= 60000;
	if (const qint64 end = playing_until() + 2000; end > 2000 && t >= end && last_load < end)
		return true; // an ad just ended: the next one's time
	if (stream_at && t - stream_at < 180000)
		return since >= 30000; // just live, or just off (the platforms take a moment)
	const qint64 left = sched.next - t;
	if (sched.next && left <= 0 && left > -60000)
		return since >= 5000; // it's time: did it start?
	if (sched.next && left > 0 && left < 180000)
		return since >= 30000;
	return since >= 300000;
}

bool Dock::Impl::due_kick(qint64 t) const
{
	const qint64 since = t - last_kick;
	if (kk_failed)
		return since >= 60000;
	if (kick_ends && t >= kick_ends + 2000 && last_kick < kick_ends + 2000)
		return true;
	return since >= (stream_at && t - stream_at < 180000 ? 30000 : 300000);
}

// Twitch's own word that an ad starts (Sintools' shared EventSub socket, which asks for this anyway
// while the alerts or the Activity dock are on)
void Dock::Impl::listen()
{
	if (testing || !can("channel:read:ads"))
		return;
	es = std::make_shared<ov::EsLink>();
	es->on_event = guard([this](const QString &, const QJsonObject &ev) {
		sched.last = now_ms();
		sched.duration = ev.value("duration_seconds").toVariant().toInt();
		paint();
		QTimer::singleShot(3000, w, guard([this] {
			last_load = 0;
			load_schedule();
		}));
	});
	ov::es_want(es, {{"channel.ad_break.begin", "1", QJsonObject{{"broadcaster_user_id", tme()->id}}}});
}

void Dock::Impl::load_schedule()
{
	if (!can("channel:read:ads") || loading || !w->isVisible() || testing)
		return;
	loading = true;
	last_load = now_ms();
	tw->call("GET", "channels/ads?broadcaster_id=" + tme()->id, guard([this](cp::Answer a) {
		loading = false;
		tw_failed = !a.ok();
		QJsonObject o = a.json.value("data").toArray().at(0).toObject();
		if (!o.isEmpty()) {
			sched.have = true;
			sched.next = when(o.value("next_ad_at"));
			sched.last = when(o.value("last_ad_at"));
			sched.refresh = when(o.value("snooze_refresh_at"));
			sched.duration = o.value("duration").toInt();
			sched.preroll = o.value("preroll_free_time").toInt();
			sched.snoozes = o.value("snooze_count").toInt();
			sched.at = now_ms();
		} else if (!a.ok()) {
			say(cp::scope_hint(a.error, cp::TW).replace("(gear button, All settings)", "(the gear button)"),
			    "bad");
		}
		paint();
	}));
}

void Dock::Impl::load_kick()
{
	if (!kk_ready() || kloading || !w->isVisible() || testing)
		return;
	kloading = true;
	last_kick = now_ms();
	kk->call("GET", "ads/ad-break-status", guard([this](cp::Answer a) {
		kloading = false;
		kk_failed = !a.ok();
		QJsonObject o = a.json.value("data").toObject();
		if (!o.isEmpty()) {
			kick = o;
			kick_note.clear();
			fix_kk = false;
		} else if (!a.ok()) {
			kick_note = a.error;
			if (cp::scope_hint(a.error, cp::KK) != a.error) { // (refused: no ad scopes, or no longer valid)
				kk_refused = true;
				kick_note = "Sign out of Kick and back in to allow ads";
				fix_kk = true;
			}
		}
		paint();
	}));
}

void Dock::Impl::show_text(const QString &text, const QString &kind)
{
	msg->set(text, !kind.isEmpty()); // (a warning or what went wrong: wrapped, all of it)
	if (kind != said_kind) {
		said_kind = kind;
		restyle();
	}
}

// says something for 8 s at least
void Dock::Impl::say(const QString &text, const QString &kind)
{
	last_said = now_ms();
	show_text(text, kind);
}

void Dock::Impl::paint()
{
	const qint64 t = now_ms();
	len_btn->setText(QString("%1s").arg(len));

	const qint64 playing_until = this->playing_until();

	QString col;
	double fill = 0;
	if (t < playing_until) {
		next->setText("playing · " + mmss((playing_until - t) / 1000.0));
		col = w->palette().color(QPalette::Highlight).name();
		fill = 1;
	} else if (sched.next > t) {
		double left = (sched.next - t) / 1000.0;
		next->setText(mmss(left));
		col = left < 30 ? RED : left < 120 ? AMBER : "";
		if (sched.last && sched.last < sched.next)
			fill = std::min(1.0, double(t - sched.last) / double(sched.next - sched.last));
	} else {
		next->setText(sched.have ? "none scheduled" : "–");
	}
	const QString style = col.isEmpty() ? QString() : QString("color: %1;").arg(col);
	if (next->styleSheet() != style)
		next->setStyleSheet(style);
	bar->set(fill, col.isEmpty() ? w->palette().color(QPalette::Highlight) : QColor(col));

	const bool sn = sched.have && can("channel:manage:ads") && sched.next > t;
	snooze->setVisible(sn);
	if (sn) {
		snooze->setText(QString("Snooze %1").arg(sched.snoozes));
		snooze->setEnabled(sched.snoozes > 0);
		QString tip = sched.snoozes ? QString("Push the auto ad back 5 min (%1 left)").arg(sched.snoozes) : "No snoozes left";
		if (sched.refresh > t)
			tip += ". Next snooze back in " + mmss((sched.refresh - t) / 1000.0);
		snooze->setToolTip(tip);
	}

	// Run (both signed in: it waits until neither has an ad playing)
	const bool tr = tw_ready(), kr = kk_ready();
	const qint64 busy_until = std::max(tr ? playing_until : 0, kr ? kick_ends : 0);
	run->setChecked(t < armed && !running);
	if (running) {
		run->setEnabled(false);
		run->setText("Starting…");
	} else if (!tr && !kr) {
		run->setEnabled(false);
		run->setText("Run Ad");
	} else if (t < busy_until) {
		run->setEnabled(false);
		run->setText("Ad playing");
	} else if (tr && !kr && t < retry_at) {
		run->setEnabled(false);
		run->setText("Cooldown " + mmss((retry_at - t) / 1000.0));
	} else {
		run->setEnabled(true);
		run->setText(t < armed ? "Click again to start" : "Run Ad");
	}

	// Kick's line
	if (kick_row->isVisible()) {
		QStringList bits;
		const QJsonObject lim = kick.value("limits").toObject();
		const int period = lim.value("period_seconds").toInt();
		const QString per = !period ? QString() : period % 3600 ? QString("%1m").arg(std::lround(period / 60.0))
								      : QString("%1h").arg(period / 3600);
		if (t < kick_ends)
			bits << "ad break playing · " + mmss((kick_ends - t) / 1000.0);
		else if (!kick_note.isEmpty())
			bits << kick_note;
		else if (kick.value("ads_blocked").toBool())
			bits << "ads are blocked on this channel";
		else if (kick.value("opted_in").isBool() && !kick.value("opted_in").toBool())
			bits << "not opted in to ads";
		else if (kick.contains("remaining_ad_breaks"))
			bits << QString("%1%2 ad breaks left%3")
					.arg(kick.value("remaining_ad_breaks").toInt())
					.arg(lim.contains("max") ? QString(" of %1").arg(lim.value("max").toInt()) : QString())
					.arg(per.isEmpty() ? QString() : " per " + per);
		if (kick.value("auto_ads_active").toBool())
			bits << "auto ads on";
		kstat->set(bits.join(" · "), t >= kick_ends && !kick_note.isEmpty()); // (what to do: wrapped)
	}

	fix->setVisible(fix_tw || fix_kk);
	fix->setText(si::Service::get().signed_in(si::TWITCH) || si::Service::get().signed_in(si::KICK) ? "Sign in again…"
													   : "Sign in…");
	// the status line, unless say() said something in the last 8 s
	if (t - last_said > 8000) {
		if (!hint.isEmpty()) {
			show_text(hint, hint == "Connecting…" ? "" : "warn");
		} else if (sched.have) {
			QStringList parts;
			if (sched.last)
				parts << "Last ad " + ago(t - sched.last);
			double free = sched.preroll - (t - sched.at) / 1000.0;
			if (free > 0)
				parts << QString("%1m pre-roll free").arg((int)(free / 60));
			show_text(!parts.isEmpty() ? parts.join(" · ") : sched.next ? QString() : "Ads are scheduled once you're live");
		} else {
			show_text("");
		}
	}
}

// Where you're live right now: 1, 0, or -1 when the platform didn't say (then Run tries)
void Dock::Impl::live_now(std::function<void(int tw, int kk)> done)
{
	if (testing)
		return done(1, 1);
	auto res = std::make_shared<std::pair<int, int>>(0, 0);
	auto left = std::make_shared<int>(2);
	auto one = [res, left, done] {
		if (--*left == 0)
			done(res->first, res->second);
	};
	if (tw_ready())
		tw->call("GET", "streams?user_id=" + tme()->id, guard([res, one](cp::Answer a) {
				 res->first = !a.json.contains("data") ? -1 : a.json.value("data").toArray().isEmpty() ? 0 : 1;
				 one();
			 }));
	else
		one();
	if (kk_ready())
		kk->call("GET", "channels", guard([res, one](cp::Answer a) {
				 res->second = !a.json.contains("data") ? -1
					       : a.json.value("data").toArray().at(0).toObject().value("stream").toObject().value("is_live").toBool()
						       ? 1
						       : 0;
				 one();
			 }));
	else
		one();
}

// Run starts an ad everywhere that's signed in and live (Kick: at most 90 s)
void Dock::Impl::run_click()
{
	const qint64 t = now_ms();
	if (t >= armed) {
		armed = t + 3000;
		paint();
		return;
	}
	armed = 0;
	running = true;
	paint();
	live_now(guard([this](int tl, int kl) {
		const qint64 t = now_ms();
		const bool go_tw = tw_ready() && t >= retry_at && tl != 0, go_kk = kk_ready() && t >= kick_ends && kl != 0;
		QStringList off; // signed in there, but not live
		if (tw_ready() && tl == 0)
			off << "Twitch";
		if (kk_ready() && kl == 0)
			off << "Kick";
		if (!go_tw && !go_kk) {
			running = false;
			say(off.isEmpty() ? "No ad started" : "Not live on " + off.join(" or "), "bad");
			paint();
			return;
		}
		struct Got {
			int left = 0;
			QJsonObject tw;
			QString tw_err, kk_err;
		};
		auto got = std::make_shared<Got>();
		got->left = int(go_tw) + int(go_kk);
		const int length = len;
		auto finish = [this, got, go_tw, go_kk, off, length] {
			running = false;
			const qint64 t = now_ms();
			QStringList said, bad;
			if (go_tw) {
				const QJsonObject &d = got->tw;
				if (d.value("retry_after").toInt() > 0)
					retry_at = t + d.value("retry_after").toInt() * 1000LL;
				const int l = d.value("length").toInt();
				if (l > 0) {
					ad_start = t;
					ad_ends = t + l * 1000LL;
					said << QString("a %1s ad%2").arg(l).arg(go_kk ? " on Twitch" : "");
					QTimer::singleShot(3000, w, guard([this] {
						last_load = 0;
						load_schedule();
					}));
				} else {
					QString why = d.value("message").toString();
					if (why.isEmpty())
						why = got->tw_err.isEmpty() ? "Twitch didn't start the ad" : got->tw_err;
					bad << (go_kk ? "Twitch: " : "") + why; // (not live, a cooldown, …)
				}
			}
			if (go_kk) {
				if (!got->kk_err.isEmpty()) {
					bad << "Kick: " + got->kk_err;
				} else {
					kick_ends = t + kick_len(length) * 1000LL;
					said << QString("a %1s ad break on Kick").arg(kick_len(length));
					QTimer::singleShot(3000, w, guard([this] {
						last_kick = 0;
						load_kick();
					}));
				}
			}
			const QString note = off.isEmpty() ? QString() : " (not live on " + off.join(" or ") + ")";
			if (!bad.isEmpty() && !said.isEmpty())
				say("Running " + said.join(" and ") + " · " + bad.join(" · "), "warn");
			else if (!bad.isEmpty())
				say(bad.join(" · "), "bad");
			else
				say("Running " + said.join(" and ") + note);
			paint();
		};
		if (testing) {
			got->tw = QJsonObject{{"length", length}, {"retry_after", 480}};
			return finish();
		}
		if (go_tw)
			tw->call("POST", "channels/commercial", QJsonObject{{"broadcaster_id", tme()->id}, {"length", length}},
				 guard([got, finish](cp::Answer a) {
					 got->tw = a.json.value("data").toArray().at(0).toObject();
					 got->tw_err = a.error;
					 if (--got->left == 0)
						 finish();
				 }));
		if (go_kk)
			kk->call("POST", "ads/ad-break",
				 QJsonObject{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
					     {"break_duration_seconds", kick_len(length)}},
				 guard([got, finish](cp::Answer a) {
					 got->kk_err = a.error;
					 if (--got->left == 0)
						 finish();
				 }));
	}));
}

void Dock::Impl::snooze_click()
{
	if (!can("channel:manage:ads"))
		return;
	snooze->setEnabled(false);
	if (testing) {
		sched.snoozes--;
		sched.next += 5 * 60000;
		say("Auto ad pushed back 5 min");
		return paint();
	}
	tw->call("POST", "channels/ads/schedule/snooze?broadcaster_id=" + tme()->id, guard([this](cp::Answer a) {
		if (!a.ok()) {
			say(a.error, "bad");
		} else {
			say("Auto ad pushed back 5 min");
			last_load = 0;
			load_schedule();
		}
		paint();
	}));
}

void Dock::Impl::cycle_length()
{
	// Kick only: its ad breaks are 90 s at most
	std::vector<int> lens;
	for (int l : LENGTHS)
		if (tw || kk == nullptr || l <= 90)
			lens.push_back(l);
	auto it = std::find(lens.begin(), lens.end(), len);
	len = it == lens.end() || it + 1 == lens.end() ? lens.front() : *(it + 1);
	armed = 0;
	save_length();
	paint();
}

void Dock::Impl::save_length()
{
	st::Data saved = st::data_new();
	obs_data_set_int(saved.get(), "length", len);
	obs_data_save_json_safe(saved.get(), st::config_path("ads.json").c_str(), "tmp", "bak");
}

// ------------------------------------------------------------------ the dock

Dock::Dock() : d(new Impl)
{
	d->w = this;
	d->build();
	d->paint();
}

Dock::~Dock()
{
	delete d;
	d = nullptr;
}

void Dock::obs_ready()
{
	d->ready = true;
	d->start();
	if (!d->test_mode.isEmpty()) // float it where it can be seen (made-up tests only)
		if (QWidget *dock = parentWidget()) {
			dock->setProperty("floating", true);
			dock->resize(320, 170);
			dock->show();
		}
}

void Dock::account_changed()
{
	if (d->ready && !d->down && Impl::who_now() != d->accounts)
		d->start();
}

void Dock::shutdown()
{
	d->down = true;
	d->gen++;
	d->tick.stop();
	d->es.reset();
	d->tw.reset();
	d->kk.reset();
}

void Dock::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	if (!d || d->down)
		return;
	d->fit_len(); // (the theme is applied by now)
	d->tick.start();
	d->on_tick(); // (anything old asked again now)
}

void Dock::hideEvent(QHideEvent *e)
{
	QWidget::hideEvent(e);
	if (d)
		d->tick.stop(); // nothing to show: nothing asked
}

void Dock::changeEvent(QEvent *e)
{
	QWidget::changeEvent(e);
	if (d && (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange))
		d->restyle();
}

} // namespace ads
