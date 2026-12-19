#include "dock.hpp"
#include "multitrack.hpp"
#include "settings.hpp"
#include "targets.hpp"

#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOption>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>

namespace ms {

struct Preset {
	const char *name;
	const char *server;
	const char *where; // where the platform shows the key
};

static const Preset PRESETS[] = {
	{"Kick", "rtmps://fa723fc1b171.global-contribute.live-video.net:443/app/",
	 "kick.com → Creator Dashboard → Settings → Stream URL & Key"},
	{"YouTube", "rtmps://a.rtmps.youtube.com:443/live2", "YouTube Studio → Go live → Stream key"},
	{"Twitch", "rtmp://live.twitch.tv/app", "Twitch → Creator Dashboard → Settings → Stream"},
	{"Facebook", "rtmps://live-api-s.facebook.com:443/rtmp/", "Facebook Live Producer → Streaming software"},
	{"Custom", "", "the platform's stream settings (rtmp://, rtmps://, srt:// or rist://)"},
};

static const char *RED = "#f85149";
static const char *AMBER = "#d29922";
static const char *LIVE_RED = "#e5484d"; // the LIVE tag and a live dot

// The ripple: it spreads from the dot for RIPPLE_MS of every CYCLE_MS, repainted every FRAME_MS.
static constexpr int CYCLE_MS = 2000, RIPPLE_MS = 1200, FRAME_MS = 50;

static const char *dot_color(State s)
{
	switch (s) {
	case State::Live:
		return LIVE_RED;
	case State::Starting:
	case State::Reconnecting:
	case State::Waiting:
	case State::Stopping:
		return AMBER;
	case State::Failed:
		return RED;
	default:
		return "#6e7681";
	}
}

static QString duration(uint64_t ns)
{
	uint64_t s = ns / 1000000000ULL;
	if (s < 3600)
		return QString::asprintf("%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
	return QString::asprintf("%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
}

static unsigned secs_left(const Target &t)
{
	uint64_t now = os_gettime_ns();
	return t.retry_at_ns > now ? (unsigned)((t.retry_at_ns - now + 999999999ULL) / 1000000000ULL) : 0;
}

static QString host_of(const std::string &server)
{
	QString s = QString::fromStdString(server);
	int a = s.indexOf("://");
	s = a >= 0 ? s.mid(a + 3) : s;
	return s.section('/', 0, 0);
}

// Applies an OBS theme icon class (icon-gear, icon-media-play, ...), which the theme resolves.
static void set_icon_class(QWidget *w, const char *cls)
{
	w->setProperty("class", cls);
	w->style()->unpolish(w);
	w->style()->polish(w);
}

// A row's state dot. While live, a thin ring spreads from it and fades (set_phase: 0..1 across the
// ripple, -1 between ripples). It paints only itself: a phase that didn't change repaints nothing.
class Dot : public QWidget {
public:
	explicit Dot(QWidget *parent) : QWidget(parent)
	{
		setFixedSize(18, 18);
		setAttribute(Qt::WA_TransparentForMouseEvents); // (the row gets double-clicks and right-clicks)
	}
	void set_color(const char *c)
	{
		if (c == color)
			return;
		color = c;
		update();
	}
	void set_phase(float p)
	{
		if (p == phase)
			return;
		phase = p;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter g(this);
		g.setRenderHint(QPainter::Antialiasing);
		QColor c(color);
		const QPointF mid(width() / 2.0, height() / 2.0);
		if (phase >= 0) {
			float e = 1 - (1 - phase) * (1 - phase); // (eases out: fast, then slowing)
			QColor ring = c;
			ring.setAlphaF(0.6f * (1 - phase));
			g.setPen(QPen(ring, 1.5));
			g.setBrush(Qt::NoBrush);
			double r = 4 + 4.5 * e;
			g.drawEllipse(mid, r, r);
		}
		g.setPen(Qt::NoPen);
		g.setBrush(c);
		g.drawEllipse(mid, 4, 4);
	}

private:
	const char *color = "#6e7681";
	float phase = -1;
};

// A one-line label that can get narrower than its text. A plain QLabel never does, so a long live
// status ("6.0 Mb/s · 1:02:03 · 0.4% drop") or name made a row wider than the dock. Short of room,
// it drops whole " · " parts from the end, then ends in "…", and hovering it shows the whole text.
// It keeps at least `keep` letters' width (the name keeps a few; the status can go down to nothing).
class FitLabel : public QLabel {
public:
	FitLabel(const QString &text, int keep, QWidget *parent) : QLabel(text, parent), keep(keep) {}

	QSize minimumSizeHint() const override
	{
		QSize s = QLabel::minimumSizeHint();
		s.setWidth(std::min(s.width(), keep * fontMetrics().averageCharWidth()));
		return s;
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter g(this);
		QStyleOption opt;
		opt.initFrom(this);
		QRect r = contentsRect();
		style()->drawItemText(&g, r, (int)alignment() | Qt::TextSingleLine, opt.palette, isEnabled(), fit(r.width()),
				      foregroundRole());
	}

	bool event(QEvent *e) override
	{
		if (e->type() == QEvent::ToolTip && fit(contentsRect().width()) != text()) {
			QToolTip::showText(static_cast<QHelpEvent *>(e)->globalPos(), text(), this);
			e->accept();
			return true;
		}
		return QLabel::event(e); // (all of it shows: the row's own tooltip)
	}

private:
	int keep;

	QString fit(int w) const
	{
		QString s = text();
		QFontMetrics fm = fontMetrics();
		if (fm.horizontalAdvance(s) <= w)
			return s;
		for (qsizetype i; (i = s.lastIndexOf(QStringLiteral(" · "))) > 0;) {
			s.truncate(i);
			if (fm.horizontalAdvance(s) <= w)
				return s;
		}
		return fm.elidedText(s, Qt::ElideRight, w);
	}
};

// A row: double-click edits, right-click opens its menu. No Q_OBJECT needed.
class RowWidget : public QWidget {
public:
	std::function<void()> on_double;
	std::function<void(const QPoint &)> on_menu;
	using QWidget::QWidget;

protected:
	void mouseDoubleClickEvent(QMouseEvent *e) override
	{
		if (on_double)
			on_double();
		e->accept();
	}
	void contextMenuEvent(QContextMenuEvent *e) override
	{
		if (on_menu)
			on_menu(e->globalPos());
		e->accept();
	}
};

Dock::Dock()
{
	setObjectName("multistreamDock");
	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);

	// The rows scroll, so a short dock scrolls instead of drawing rows over each other.
	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	body = new QWidget(scroll);
	// Always exactly as wide as the dock. The scroll area makes its widget at least as wide as that
	// widget's minimum, and it doesn't scroll sideways, so rows wider than the dock had their ■ button
	// cut off at the right edge. Now a row too wide for the dock squeezes its text, not its button.
	body->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	auto *root = new QVBoxLayout(body);
	root->setContentsMargins(8, 6, 4, 2);
	root->setSpacing(0);
	scroll->setWidget(body);
	outer->addWidget(scroll, 1);

	list = new QVBoxLayout();
	list->setSpacing(2);
	root->addLayout(list);

	// Empty: one line and an Add button.
	empty = new QWidget(body);
	auto *eh = new QHBoxLayout(empty);
	eh->setContentsMargins(0, 2, 0, 2);
	auto *elabel = new QLabel("No destinations yet.", empty);
	elabel->setObjectName("msEmpty");
	auto *eadd = new QPushButton("Add…", empty);
	eh->addWidget(elabel, 1);
	eh->addWidget(eadd);
	root->addWidget(empty);
	root->addStretch(1);
	connect(eadd, &QPushButton::clicked, this, [this] { edit(0); });

	// Footer: a one-line summary and the gear.
	auto *foot = new QHBoxLayout();
	foot->setContentsMargins(8, 2, 4, 4);
	foot->setSpacing(4);
	summary = new QLabel(this);
	gear = new QToolButton(this);
	gear->setText("⚙"); // shown only if the theme has no icon-gear
	gear->setToolTip("Multistream settings");
	gear->setAutoRaise(true);
	gear->setPopupMode(QToolButton::InstantPopup);
	gear->setStyleSheet("QToolButton::menu-indicator { image: none; width: 0px; }");
	set_icon_class(gear, "icon-gear");
	auto *menu = new QMenu(gear);
	connect(menu, &QMenu::aboutToShow, this, [this, menu] { fill_gear_menu(menu); });
	gear->setMenu(menu);
	foot->addWidget(summary, 1);
	foot->addWidget(gear);
	outer->addLayout(foot);

	timer.setInterval(1000);
	connect(&timer, &QTimer::timeout, this, [this] { tick(); });
	pulse.setTimerType(Qt::CoarseTimer);
	connect(&pulse, &QTimer::timeout, this, [this] { step_pulse(); });

	rebuild();
	restyle();
}

QString Dock::muted() const
{
	QColor a = palette().color(QPalette::WindowText);
	QColor b = palette().color(QPalette::Window);
	auto mix = [](int x, int y) { return (x * 7 + y * 3) / 10; };
	return QColor(mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue())).name();
}

void Dock::restyle()
{
	QString m = muted();
	summary->setStyleSheet(QString("color: %1; font-size: 11px;").arg(m));
	if (auto *e = findChild<QLabel *>("msEmpty"))
		e->setStyleSheet(QString("color: %1;").arg(m));
	for (auto &r : rows) {
		r.last_status.clear(); // update_row recolours them
		r.last_detail.clear();
	}
	for (auto &t : Manager::get().targets)
		update_row(*t);
	update_summary();
}

void Dock::changeEvent(QEvent *e)
{
	QWidget::changeEvent(e);
	if (summary && (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange))
		restyle();
}

Dock::Row *Dock::row(uint64_t id)
{
	for (auto &r : rows)
		if (r.id == id)
			return &r;
	return nullptr;
}

void Dock::rebuild()
{
	for (auto &r : rows)
		delete r.w;
	rows.clear();

	for (auto &tp : Manager::get().targets) {
		Target &t = *tp;
		uint64_t id = t.id;
		Row r{};
		r.id = id;
		auto *rw = new RowWidget(body);
		r.w = rw;
		auto *v = new QVBoxLayout(rw);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(0);
		auto *h = new QHBoxLayout();
		h->setSpacing(6);
		r.dot = new Dot(rw);
		r.name = new FitLabel(QString::fromStdString(t.name.empty() ? t.server : t.name), 9, rw);
		r.name->setStyleSheet("font-weight: 600;");
		r.live = new QLabel("LIVE", rw);
		r.live->setStyleSheet(QString("background: %1; color: #fff; font-size: 9px; font-weight: 700; "
					      "letter-spacing: 0.5px; padding: 1px 4px; border-radius: 3px;")
					      .arg(LIVE_RED));
		r.live->setVisible(false);
		r.status = new FitLabel(QString(), 0, rw);
		r.status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		r.go = new QToolButton(rw);
		r.go->setAutoRaise(true);
		h->addWidget(r.dot);
		h->addWidget(r.name);
		h->addWidget(r.live);
		h->addWidget(r.status, 1);
		h->addWidget(r.go);
		v->addLayout(h);
		r.detail = new QLabel(rw);
		r.detail->setWordWrap(true);
		r.detail->setVisible(false);
		v->addWidget(r.detail);
		list->addWidget(rw);

		connect(r.go, &QToolButton::clicked, this, [id] {
			Manager &m = Manager::get();
			if (Target *t = m.find(id))
				t->active() ? m.stop(*t) : (void)m.start(*t);
		});
		rw->on_double = [this, id] { edit(id); };
		rw->on_menu = [this, id](const QPoint &at) {
			QMenu menu(this);
			fill_target_menu(&menu, id);
			menu.exec(at);
		};

		rows.push_back(r);
		update_row(t);
	}
	empty->setVisible(rows.empty());
	update_summary();
	update_timer();
}

void Dock::update_row(Target &t)
{
	Row *r = row(t.id);
	if (!r)
		return;

	r->dot->set_color(dot_color(t.state));
	int live = t.state == State::Live ? 1 : 0;
	if (live != r->last_live) {
		r->live->setVisible(live);
		if (!live)
			r->dot->set_phase(-1);
		r->last_live = live;
	}

	int go = t.active() ? 1 : 0;
	if (go != r->last_go) {
		set_icon_class(r->go, go ? "icon-media-stop" : "icon-media-play");
		r->go->setText(go ? "■" : "▶"); // shown only if the theme has no such icon
		r->go->setToolTip(go ? "End" : "Go live");
		r->last_go = go;
	}
	r->go->setEnabled(t.state != State::Stopping);

	// The short state on the right; the reason on a second line only when it failed.
	QString status, detail;
	const char *color = nullptr; // null: muted
	switch (t.state) {
	case State::Off:
		break;
	case State::Failed:
		status = "Failed";
		color = RED;
		detail = QString::fromStdString(t.error);
		break;
	case State::Starting:
		status = "Connecting…";
		break;
	case State::Waiting:
		status = QString("Retry in %1 s").arg(secs_left(t));
		color = AMBER;
		detail = QString::fromStdString(t.error);
		break;
	case State::Stopping:
		status = "Ending…";
		break;
	case State::Reconnecting:
		status = "Reconnecting…";
		color = AMBER;
		break;
	case State::Live: {
		status = QString("%1 Mb/s · %2")
				 .arg(t.kbps / 1000.0, 0, 'f', 1)
				 .arg(duration(os_gettime_ns() - t.live_since_ns));
		double pct = t.frames > 0 ? 100.0 * t.dropped / t.frames : 0.0;
		if (pct >= 0.1) {
			status += QString(" · %1% drop").arg(pct, 0, 'f', 1);
			if (pct >= 1.0)
				color = AMBER;
		}
		// Enhanced Broadcasting is on but this run went out as one track: say why.
		if (t.multitrack && !t.mt_live)
			detail = QString::fromStdString(t.mt_note);
		break;
	}
	}
	QString key = status + '|' + (color ? color : "");
	if (key != r->last_status) {
		r->status->setText(status);
		r->status->setStyleSheet(QString("color: %1; font-size: 11px;").arg(color ? QString(color) : muted()));
		r->last_status = key;
	}
	if (detail != r->last_detail) {
		r->detail->setText(detail);
		r->detail->setStyleSheet(QString("color: %1; font-size: 11px; margin-left: 16px;")
						 .arg(t.state == State::Failed ? QString(RED) : muted()));
		r->detail->setVisible(!detail.isEmpty());
		r->last_detail = detail;
	}

	// Everything else is in the tooltip.
	QString tip = QString("%1 · %2\nGoes live with OBS's stream: %3")
			      .arg(state_text(t.state))
			      .arg(host_of(t.server))
			      .arg(t.with_main ? "yes" : "no");
	if (t.output && t.mt_live)
		tip += QString("\nEnhanced Broadcasting: %1\nEncoders: its own, one per track (%2 GPU encoder sessions)")
			       .arg(QString::fromStdString(t.mt_desc))
			       .arg(t.mt_video.size());
	else if (t.output)
		tip += t.shared ? QString("\nEncoder: OBS's own (%1), no extra encode")
					  .arg(QString::fromStdString(t.codec))
				: QString("\nEncoder: its own (%1): %2")
					  .arg(QString::fromStdString(t.codec), QString::fromStdString(t.enc_note));
	if (t.audio_track > 0)
		tip += QString("\nAudio: track %1").arg(t.audio_track);
	if (t.multitrack && !t.mt_live)
		tip += t.mt_note.empty() ? QString("\nEnhanced Broadcasting: on")
					 : QString("\nEnhanced Broadcasting: %1").arg(QString::fromStdString(t.mt_note));
	if (t.state == State::Live || t.state == State::Reconnecting)
		tip += QString("\nDropped frames: %1 of %2").arg(t.dropped).arg(t.frames);
	tip += "\n\nDouble-click to edit, right-click for more.";
	r->w->setToolTip(tip);

	update_summary();
	update_timer();
}

void Dock::update_summary()
{
	auto &ts = Manager::get().targets;
	int live = 0, busy = 0, bad = 0;
	double kbps = 0;
	for (auto &t : ts) {
		if (t->state == State::Live) {
			live++;
			kbps += t->kbps;
		} else if (t->state == State::Failed || t->state == State::Waiting) {
			bad++;
		} else if (t->active()) {
			busy++;
		}
	}
	QString s;
	if (ts.empty())
		s = "";
	else if (live)
		s = QString("%1 of %2 live · %3 Mb/s up").arg(live).arg(ts.size()).arg(kbps / 1000.0, 0, 'f', 1);
	else if (busy)
		s = "Connecting…";
	else if (!bad) {
		// (off; the ones that follow OBS's stream start when it does, if it has a server to go to)
		bool follows = std::any_of(ts.begin(), ts.end(), [](auto &t) { return t->with_main; });
		MainInfo mi = Manager::get().main_info();
		s = follows && mi.configured && !mi.live ? "Off · starts with OBS's stream" : "Off";
	}
	if (summary->text() != s)
		summary->setText(s);
}

void Dock::update_main()
{
	update_summary();
}

void Dock::tick()
{
	Manager &m = Manager::get();
	for (auto &t : m.targets) {
		if (t->state == State::Live || t->state == State::Reconnecting) {
			m.sample(*t);
			update_row(*t);
		} else if (t->state == State::Waiting) {
			update_row(*t);
		}
	}
}

void Dock::update_timer()
{
	bool want = isVisible() && Manager::get().any_active();
	if (want && !timer.isActive())
		timer.start();
	else if (!want && timer.isActive())
		timer.stop();

	auto &ts = Manager::get().targets;
	bool ripple = isVisible() && std::any_of(ts.begin(), ts.end(), [](auto &t) { return t->state == State::Live; });
	if (ripple && !pulse.isActive()) {
		pulse.start(0);
	} else if (!ripple && pulse.isActive()) {
		pulse.stop();
		for (auto &r : rows)
			r.dot->set_phase(-1);
	}
}

// One frame of the ripple, the same on every live row. Between ripples it sleeps until the next one
// (no frames), and it skips the work while OBS is minimised.
void Dock::step_pulse()
{
	int ms = (int)(os_gettime_ns() / 1000000ULL % CYCLE_MS);
	if (window()->isMinimized()) {
		pulse.setInterval(CYCLE_MS - ms);
		return;
	}
	float p = ms < RIPPLE_MS ? (float)ms / RIPPLE_MS : -1.0f;
	for (auto &r : rows)
		if (r.last_live == 1)
			r.dot->set_phase(p);
	pulse.setInterval(p < 0 ? CYCLE_MS - ms : FRAME_MS);
}

void Dock::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	tick();
	update_summary();
	update_timer();
}

void Dock::hideEvent(QHideEvent *e)
{
	QWidget::hideEvent(e);
	update_timer();
}

// ---------------------------------------------------------------------------------------------
// Menus (built when opened)

void Dock::fill_target_menu(QMenu *menu, uint64_t id)
{
	Manager &m = Manager::get();
	Target *t = m.find(id);
	if (!t)
		return;
	menu->addAction(t->active() ? "End" : "Go live", this, [id] {
		Manager &m = Manager::get();
		if (Target *t = m.find(id))
			t->active() ? m.stop(*t) : (void)m.start(*t);
	});
	QAction *a = menu->addAction("Go live with OBS's stream");
	a->setCheckable(true);
	a->setChecked(t->with_main);
	connect(a, &QAction::toggled, this, [this, id](bool on) {
		Manager &m = Manager::get();
		if (Target *t = m.find(id)) {
			t->with_main = on;
			m.save();
			update_row(*t);
		}
	});
	menu->addSeparator();
	menu->addAction("Edit…", this, [this, id] { edit(id); });
	menu->addAction("Remove…", this, [this, id] { confirm_remove(id); });
}

void Dock::fill_gear_menu(QMenu *menu)
{
	menu->clear();
	Manager &m = Manager::get();
	menu->addAction("Add destination…", this, [this] { edit(0); });

	if (!m.targets.empty()) {
		menu->addSeparator();
		for (auto &t : m.targets) {
			QMenu *sub = menu->addMenu(QString::fromStdString(t->name));
			fill_target_menu(sub, t->id);
		}
		menu->addSeparator();
		bool any_off = false, any_on = false;
		for (auto &t : m.targets)
			(t->active() ? any_on : any_off) = true;
		menu->addAction("Start all", this, [] { Manager::get().start_all(); })->setEnabled(any_off);
		menu->addAction("Stop all", this, [] { Manager::get().stop_all(); })->setEnabled(any_on);
	}

	menu->addSeparator();
	MainInfo mi = m.main_info();
	QString enc = mi.ready ? QString::fromStdString(mi.encoder) +
					 (mi.bitrate > 0 ? QString(" · %1 kb/s").arg(mi.bitrate) : QString())
			       : QString("not set up until OBS's stream first goes live");
	menu->addAction(QString("OBS's stream: %1%2")
				.arg(mi.live ? "live" : "off")
				.arg(mi.tracks > 1 ? QString(" · Enhanced Broadcasting, %1 tracks").arg(mi.tracks)
						   : QString()))
		->setEnabled(false);
	menu->addAction(QString("Encoder: %1").arg(enc))->setEnabled(false);
	if (mi.ready && mi.tracks > 1)
		menu->addAction("Destinations share its top track while it's live: no extra encode")->setEnabled(false);
	else if (mi.ready)
		menu->addAction("Shared with every destination: no extra encode")->setEnabled(false);
	menu->addSeparator();
	menu->addAction("Sintools settings…", this, [] { st::open_settings(); });
}

void Dock::confirm_remove(uint64_t id)
{
	Manager &m = Manager::get();
	Target *t = m.find(id);
	if (!t)
		return;
	QString name = QString::fromStdString(t->name);
	if (QMessageBox::question(this, "Multistream",
				  QString("Remove %1? Its stream key is forgotten too.").arg(name)) == QMessageBox::Yes)
		m.remove(id);
}

// ---------------------------------------------------------------------------------------------
// Add / edit

void Dock::edit(uint64_t id)
{
	Manager &m = Manager::get();
	Target *t = id ? m.find(id) : nullptr;
	if (id && !t)
		return;

	QDialog dlg(this);
	dlg.setWindowTitle(t ? "Edit destination" : "Add destination");
	dlg.setMinimumWidth(460);
	auto *form = new QFormLayout(&dlg);

	auto *platform = new QComboBox(&dlg);
	for (auto &p : PRESETS)
		platform->addItem(p.name);
	auto *name = new QLineEdit(&dlg);
	auto *server = new QLineEdit(&dlg);
	server->setPlaceholderText("rtmps://…");
	auto *key = new QLineEdit(&dlg);
	key->setEchoMode(QLineEdit::Password);
	auto *show = new QCheckBox("Show", &dlg);
	auto *key_row = new QHBoxLayout();
	key_row->addWidget(key, 1);
	key_row->addWidget(show);
	auto *hint = new QLabel(&dlg);
	hint->setWordWrap(true);
	hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(muted()));
	auto *with_main = new QCheckBox("Go live and end with OBS's own stream", &dlg);
	// (new ones follow OBS's stream only if it has somewhere to go: else ▶ starts them)
	with_main->setChecked(t ? t->with_main : m.main_info().configured);

	// Enhanced Broadcasting: shown for Twitch only.
	auto *mt = new QCheckBox("Enhanced Broadcasting (multitrack video)", &dlg);
	mt->setChecked(t && t->multitrack);
	auto *mt_tracks = new QComboBox(&dlg);
	mt_tracks->addItem("Auto (Twitch decides)", 0);
	for (int i = 1; i <= 5; i++)
		mt_tracks->addItem(QString::number(i), i);
	mt_tracks->setCurrentIndex(std::max(0, mt_tracks->findData(t ? t->mt_max_tracks : 0)));
	auto *mt_kbps = new QSpinBox(&dlg);
	mt_kbps->setRange(0, 50000);
	mt_kbps->setSingleStep(500);
	mt_kbps->setSuffix(" kb/s");
	mt_kbps->setSpecialValueText("Auto (Twitch decides)");
	mt_kbps->setValue(t ? t->mt_max_kbps : 0);
	// Audio track: a track without the music keeps the music off this platform.
	auto *audio = new QComboBox(&dlg);
	audio->addItem("Same as OBS's stream", 0);
	config_t *pc = obs_frontend_get_profile_config();
	for (int i = 1; i <= MAX_AUDIO_MIXES; i++) {
		std::string key = "Track" + std::to_string(i) + "Name";
		const char *tn = pc ? config_get_string(pc, "AdvOut", key.c_str()) : nullptr;
		audio->addItem(tn && *tn ? QString("Track %1 (%2)").arg(i).arg(tn) : QString("Track %1").arg(i), i);
	}
	audio->setCurrentIndex(std::max(0, audio->findData(t ? t->audio_track : 0)));
	auto *audio_hint = new QLabel(
		"To keep music off this platform, pick a track the music isn't on. Each source's tracks are in "
		"OBS's Advanced Audio Properties. The video is still OBS's own; only the sound is encoded again.",
		&dlg);
	audio_hint->setWordWrap(true);
	audio_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(muted()));

	auto *mt_hint = new QLabel(
		"Your GPU encodes every quality (1080p, 720p, 480p…) and Twitch sends them straight to viewers, "
		"so everyone gets quality options. Twitch picks the tracks for your GPU; each one is a GPU "
		"encoder session of its own. If Twitch says no or the tracks can't start, it streams one track as usual.",
		&dlg);
	mt_hint->setWordWrap(true);
	mt_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(muted()));

	form->addRow("Platform", platform);
	form->addRow("Name", name);
	form->addRow("Server", server);
	form->addRow("Stream key", key_row);
	form->addRow("", hint);
	form->addRow("", with_main);
	form->addRow("Audio track", audio);
	form->addRow("", audio_hint);
	form->addRow("", mt);
	form->addRow("Video tracks, at most", mt_tracks);
	form->addRow("Total bitrate, at most", mt_kbps);
	form->addRow("", mt_hint);
	if (t && t->active()) {
		auto *note = new QLabel("It's live now: changes take effect the next time it goes live.", &dlg);
		note->setWordWrap(true);
		form->addRow("", note);
	}

	auto *bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
	form->addRow(bb);

	// Picking a platform fills its server, and its name unless one was typed.
	auto apply_preset = [=](int i, bool fill) {
		const Preset &p = PRESETS[i];
		hint->setText(QString("Copy the key from %1.").arg(p.where));
		if (!fill)
			return;
		bool name_is_preset = name->text().isEmpty();
		for (auto &q : PRESETS)
			name_is_preset |= name->text() == q.name;
		if (name_is_preset && i != (int)(std::size(PRESETS) - 1))
			name->setText(p.name);
		if (*p.server)
			server->setText(p.server);
	};

	int preset = (int)std::size(PRESETS) - 1;
	if (t) {
		name->setText(QString::fromStdString(t->name));
		server->setText(QString::fromStdString(t->server));
		key->setText(QString::fromStdString(t->key));
		for (int i = 0; i < (int)std::size(PRESETS) - 1; i++)
			if (t->name == PRESETS[i].name || t->server == PRESETS[i].server)
				preset = i;
		platform->setCurrentIndex(preset);
		apply_preset(preset, false);
	} else {
		platform->setCurrentIndex(0);
		apply_preset(0, true);
	}

	connect(platform, &QComboBox::currentIndexChanged, &dlg, [=](int i) { apply_preset(i, true); });

	auto update_mt = [=] {
		bool can = mt::config_url(server->text().trimmed().toStdString()) != nullptr;
		bool on = can && mt->isChecked();
		form->setRowVisible(mt, can);
		form->setRowVisible(mt_tracks, on);
		form->setRowVisible(mt_kbps, on);
		form->setRowVisible(mt_hint, can);
	};
	update_mt();
	connect(server, &QLineEdit::textChanged, &dlg, [=] { update_mt(); });
	connect(mt, &QCheckBox::toggled, &dlg, [=] { update_mt(); });
	connect(show, &QCheckBox::toggled, &dlg,
		[key](bool on) { key->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password); });
	connect(bb, &QDialogButtonBox::accepted, &dlg, [&] {
		if (server->text().trimmed().isEmpty()) {
			QMessageBox::warning(&dlg, "Multistream", "Add the server URL.");
			return;
		}
		dlg.accept();
	});
	connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

	if (dlg.exec() != QDialog::Accepted)
		return;
	// The target may be gone if it was removed meanwhile; look it up again.
	Target *dst = id ? m.find(id) : &m.add();
	if (!dst)
		return;
	dst->name = name->text().trimmed().toStdString();
	dst->server = server->text().trimmed().toStdString();
	dst->key = key->text().trimmed().toStdString();
	dst->with_main = with_main->isChecked();
	dst->multitrack = mt->isChecked() && mt::config_url(dst->server) != nullptr;
	dst->mt_max_tracks = mt_tracks->currentData().toInt();
	dst->mt_max_kbps = mt_kbps->value();
	dst->audio_track = audio->currentData().toInt();
	if (dst->name.empty())
		dst->name = dst->server;
	m.edited(*dst);
	// A destination added while OBS is live joins in right away.
	if (!id && dst->with_main && m.frontend_ready && obs_frontend_streaming_active())
		m.start(*dst);
}

} // namespace ms
