#include "dock.hpp"
#include "settings.hpp"

#include <obs-module.h>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QCompleter>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollArea>
#include <QStandardItemModel>
#include <QStyle>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>

namespace si {

static const char *GREEN = "#3fb950";
static const char *AMBER = "#d29922";
static const char *RED = "#f85149";
static const int NAME_ROLE = Qt::UserRole;         // the name a suggestion puts in the field
static const int ID_ROLE = Qt::UserRole + 1;       // + pf: its id on that platform
static const int TWITCH_TITLE_MAX = 140;           // (Twitch's limit; Kick takes as much, YouTube 100: title_max)
static const int TAGS_MAX = 10;                    // (both platforms' limit)
static const size_t RECENT_MAX = 10;
static const qint64 RELOAD_AFTER_MS = 60 * 1000;   // showing the dock again reloads after this long

// Applies an OBS theme icon class (icon-gear, ...), which the theme resolves.
static void set_icon_class(QWidget *w, const char *cls)
{
	w->setProperty("class", cls);
	w->style()->unpolish(w);
	w->style()->polish(w);
}

static QString fold(const QString &s)
{
	return s.trimmed().toCaseFolded();
}

static QString config_file(const char *name)
{
	char *p = obs_module_config_path(name);
	QString s = QString::fromUtf8(p ? p : "");
	bfree(p);
	return s;
}

// "a, #b ,c" -> [a, b, c]: commas between tags, a leading # dropped, no repeats, at most 10.
static QStringList parse_tags(const QString &text)
{
	QStringList out;
	for (QString t : text.split(',', Qt::SkipEmptyParts)) {
		t = t.trimmed();
		while (t.startsWith('#'))
			t.remove(0, 1);
		if (!t.isEmpty() && !out.contains(t, Qt::CaseInsensitive) && out.size() < TAGS_MAX)
			out << t;
	}
	return out;
}

// One line of text, cut short with "…" when it doesn't fit; the whole of it is in the tooltip.
class ElideLabel : public QLabel {
public:
	explicit ElideLabel(QWidget *parent) : QLabel(parent)
	{
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		setTextFormat(Qt::PlainText);
	}
	void set_full(const QString &text, const QString &tip)
	{
		full = text;
		setToolTip(tip.isEmpty() ? (fontMetrics().horizontalAdvance(text) > width() ? text : QString()) : tip);
		elide();
	}
	QSize minimumSizeHint() const override { return QSize(0, QLabel::minimumSizeHint().height()); }

protected:
	void resizeEvent(QResizeEvent *e) override
	{
		QLabel::resizeEvent(e);
		elide();
	}

private:
	QString full;
	void elide()
	{
		QString t = fontMetrics().elidedText(full, Qt::ElideRight, std::max(0, width()));
		if (t != text())
			setText(t);
	}
};

Dock::Dock()
{
	setObjectName("streamInfoDock");

	auto *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);

	// The fields scroll, so a short dock scrolls instead of drawing them over each other.
	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	auto *body = new QWidget(scroll);
	auto *root = new QVBoxLayout(body);
	root->setContentsMargins(8, 6, 8, 2);
	root->setSpacing(4);
	scroll->setWidget(body);
	outer->addWidget(scroll, 1);

	// Signed in nowhere: one line to sign in.
	signin_row = new QWidget(body);
	auto *sh = new QHBoxLayout(signin_row);
	sh->setContentsMargins(0, 0, 0, 2);
	sh->setSpacing(4);
	signin_label = new QLabel("Sign in:", signin_row);
	sh->addWidget(signin_label, 1);
	for (int pf = 0; pf < PF_COUNT; pf++) {
		auto *b = new QPushButton(pf_name(pf), signin_row);
		b->setToolTip(QString("Sign in with %1, through sindruid.com, so this dock can change your title and category")
				      .arg(pf_name(pf)));
		connect(b, &QPushButton::clicked, this, [pf] { Service::get().sign_in(pf); });
		sh->addWidget(b);
	}
	root->addWidget(signin_row);

	title = new QLineEdit(body);
	title->setPlaceholderText("Title");
	title->setMaxLength(TWITCH_TITLE_MAX);
	title->setClearButtonEnabled(true);
	root->addWidget(title);

	category = new QLineEdit(body);
	category->setPlaceholderText("Category");
	category->setClearButtonEnabled(true);
	root->addWidget(category);

	tags = new QLineEdit(body);
	tags->setPlaceholderText("Tags, comma-separated");
	tags->setToolTip("Up to 10 tags, with commas between them. Twitch takes letters and numbers only, up to 25 each;\n"
			 "YouTube takes up to 500 characters in all. They're only sent when you change them.");
	root->addWidget(tags);

	auto *row = new QHBoxLayout();
	row->setSpacing(8);
	const int warn_px = std::max(12, fontMetrics().height() - 2);
	const QIcon warn_icon = style()->standardIcon(QStyle::SP_MessageBoxWarning);
	for (int pf = 0; pf < PF_COUNT; pf++) {
		// the tick, and under it a warning sign that's only there when that platform has a note
		auto *col = new QVBoxLayout();
		col->setSpacing(0);
		on[pf] = new QCheckBox(pf_name(pf), body);
		col->addWidget(on[pf]);
		warn[pf] = new QToolButton(body);
		warn[pf]->setIcon(warn_icon);
		warn[pf]->setIconSize(QSize(warn_px, warn_px));
		warn[pf]->setAutoRaise(true);
		warn[pf]->setCursor(Qt::PointingHandCursor);
		warn[pf]->setStyleSheet("QToolButton { padding: 0px; margin: 0px; border: none; }");
		warn[pf]->hide();
		connect(warn[pf], &QToolButton::clicked, this, [this, pf] {
			QMenu m(this);
			// what the warning is, first, so a click tells it without hovering
			auto *text = new QLabel(warn_text[pf], &m);
			text->setWordWrap(true);
			text->setTextFormat(Qt::PlainText);
			text->setContentsMargins(10, 6, 10, 6);
			text->setMinimumWidth(std::min(300, std::max(160, text->sizeHint().width())));
			text->setMaximumWidth(300);
			auto *info = new QWidgetAction(&m);
			info->setDefaultWidget(text);
			m.addAction(info);
			m.addSeparator();
			m.addAction("Dismiss", this, [this, pf] { set_warning(pf, QString()); });
			m.addAction("Don't warn me about this again", this, [this, pf] {
				for (const QString &k : warn_kinds[pf])
					if (!muted_notes.contains(QString("%1:%2").arg(pf_id(pf), k)))
						muted_notes << QString("%1:%2").arg(pf_id(pf), k);
				save_settings();
				set_warning(pf, QString());
			});
			m.exec(warn[pf]->mapToGlobal(QPoint(0, warn[pf]->height())));
		});
		col->addWidget(warn[pf], 0, Qt::AlignLeft);
		col->addStretch(1); // (the ticks stay in line when one column has a warning sign under it)
		row->addLayout(col);
	}
	row->addStretch(1);
	// Twitch's go-live notification: no API sets it, so this opens the page where it's set
	// (Stream Manager's Edit Stream Info, as a popout).
	notif = new QToolButton(body);
	notif->setText("🔔");
	notif->setAutoRaise(true);
	notif->setCursor(Qt::PointingHandCursor);
	notif->setToolTip("Change Twitch's go-live notification\n"
			  "(opens Edit Stream Info on Twitch: no app can set it for you)");
	connect(notif, &QToolButton::clicked, this, [] {
		QDesktopServices::openUrl(QUrl("https://dashboard.twitch.tv/popout/stream-manager/edit-stream-info"));
	});
	row->addWidget(notif, 0, Qt::AlignTop);
	apply_btn = new QPushButton("Apply", body);
	apply_btn->setToolTip("Set this title, category and tags on the ticked platforms.\n"
			      "An empty title or category is left as it is.");
	row->addWidget(apply_btn, 0, Qt::AlignTop);
	root->addLayout(row);
	root->addStretch(1);

	// Footer: the one-line status and the gear.
	auto *foot = new QHBoxLayout();
	foot->setContentsMargins(8, 2, 4, 4);
	foot->setSpacing(4);
	status = new ElideLabel(this);
	gear = new QToolButton(this);
	gear->setText("⚙"); // shown only if the theme has no icon-gear
	gear->setToolTip("Stream Info settings");
	gear->setAutoRaise(true);
	gear->setPopupMode(QToolButton::InstantPopup);
	gear->setStyleSheet("QToolButton::menu-indicator { image: none; width: 0px; }");
	set_icon_class(gear, "icon-gear");
	auto *menu = new QMenu(gear);
	connect(menu, &QMenu::aboutToShow, this, [this, menu] { fill_gear_menu(menu); });
	gear->setMenu(menu);
	foot->addWidget(status, 1);
	foot->addWidget(gear);
	outer->addLayout(foot);

	// Suggestions: the platforms' own search, as you type (debounced, on the worker thread).
	suggestions = new QStandardItemModel(this);
	completer = new QCompleter(suggestions, this);
	completer->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
	completer->setCompletionRole(NAME_ROLE);
	completer->setCaseSensitivity(Qt::CaseInsensitive);
	completer->setMaxVisibleItems(10);
	category->setCompleter(completer);
	debounce.setSingleShot(true);
	debounce.setInterval(300);
	connect(&debounce, &QTimer::timeout, this, [this] { search(); });

	connect(title, &QLineEdit::textEdited, this, [this] { edited_title = true; });
	connect(tags, &QLineEdit::textEdited, this, [this] { edited_tags = true; });
	connect(category, &QLineEdit::textEdited, this, [this] {
		edited_category = true;
		debounce.start();
	});
	connect(completer, qOverload<const QModelIndex &>(&QCompleter::activated), this, [this](const QModelIndex &i) {
		edited_category = true;
		debounce.stop();
		QString name = i.data(NAME_ROLE).toString();
		for (int pf = 0; pf < PF_COUNT; pf++)
			remember(pf, name, i.data(ID_ROLE + pf).toString());
	});
	connect(title, &QLineEdit::returnPressed, this, [this] { apply(); });
	connect(tags, &QLineEdit::returnPressed, this, [this] { apply(); });
	connect(apply_btn, &QPushButton::clicked, this, [this] { apply(); });
	load_settings();
	for (int pf = 0; pf < PF_COUNT; pf++)
		connect(on[pf], &QCheckBox::toggled, this, [this] {
			save_settings();
			update_controls();
			// show what the ticked platforms have (what was typed and not applied is kept)
			if (!loading && !applying && std::any_of(std::begin(have), std::end(have), [](bool h) { return h; })) {
				fill();
				show_loaded();
			}
		});

	update_controls();
	restyle();
}

// ---------------------------------------------------------------------------------------------
// Look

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
	signin_label->setStyleSheet(QString("color: %1;").arg(m));
	const char *c = status_kind == GOOD ? GREEN : status_kind == WARN ? AMBER : status_kind == BAD ? RED : nullptr;
	status->setStyleSheet(QString("color: %1; font-size: 11px;").arg(c ? QString(c) : m));
}

void Dock::changeEvent(QEvent *e)
{
	QWidget::changeEvent(e);
	if (status && (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange))
		restyle();
}

void Dock::set_status(const QString &text, Kind kind, const QString &tip)
{
	status_text = text;
	status_tip = tip;
	if (kind != status_kind) {
		status_kind = kind;
		restyle();
	}
	status->set_full(text, tip);
}

void Dock::set_warning(int pf, const QString &text, const QStringList &kinds)
{
	warn_kinds[pf] = text.isEmpty() ? QStringList() : kinds;
	warn_text[pf] = text;
	warn[pf]->setToolTip(text.isEmpty() ? QString() : text + "\n\nClick to dismiss it, or to stop warning about it.");
	warn[pf]->setVisible(!text.isEmpty());
}

std::vector<int> Dock::targets() const
{
	std::vector<int> out;
	for (int pf = 0; pf < PF_COUNT; pf++)
		if (on[pf]->isChecked() && Service::get().signed_in(pf))
			out.push_back(pf);
	return out;
}

void Dock::update_controls()
{
	Service &s = Service::get();
	bool any = false;
	for (int pf = 0; pf < PF_COUNT; pf++) {
		bool in = s.signed_in(pf);
		any |= in;
		if (!in) {
			have[pf] = false;
			set_warning(pf, QString());
		}
		on[pf]->setEnabled(in);
		on[pf]->setToolTip(in ? QString("Update %1 (signed in as %2)").arg(pf_name(pf), s.login(pf))
				      : QString("Not signed in to %1: gear menu → Sign in with %1").arg(pf_name(pf)));
	}
	signin_row->setVisible(!any && !s.signing_in());
	tags->setVisible(show_tags);
	notif->setVisible(s.signed_in(TWITCH));
	apply_btn->setEnabled(!applying && !targets().empty());
	apply_btn->setText(applying ? "Applying…" : "Apply");
}

// ---------------------------------------------------------------------------------------------
// What the platforms have now

void Dock::obs_ready()
{
	ready = true;
	if (Service::get().any_signed_in())
		reload(false);
}

void Dock::showEvent(QShowEvent *e)
{
	QWidget::showEvent(e);
	// Opening the dock fills in what the platforms have, unless that was just done.
	if (ready && !loading && !applying && Service::get().any_signed_in() &&
	    QDateTime::currentMSecsSinceEpoch() - loaded_at > RELOAD_AFTER_MS)
		reload(false);
}

// `overwrite`: also replace what was typed and not applied yet (Reload in the gear menu).
void Dock::reload(bool overwrite)
{
	Service &s = Service::get();
	if (overwrite)
		edited_title = edited_category = edited_tags = false;
	load_overwrite = overwrite;
	QPointer<Dock> self(this);
	for (int pf = 0; pf < PF_COUNT; pf++) {
		if (!s.signed_in(pf))
			continue;
		loading++;
		s.fetch(pf, [self, pf](Info i) {
			if (self)
				self->got_info(pf, i);
		});
	}
	if (loading) {
		loaded_at = QDateTime::currentMSecsSinceEpoch();
		set_status("Loading…", MUTED);
	}
}

void Dock::remember(int pf, const QString &name, const QString &id)
{
	if (!name.isEmpty() && !id.isEmpty())
		cat_ids[pf][fold(name)] = id;
}

void Dock::got_info(int pf, const Info &i)
{
	if (loading > 0)
		loading--;
	if (!Service::get().signed_in(pf))
		return; // (signed out meanwhile)
	if (i.ok) {
		cur[pf] = i;
		have[pf] = true;
		remember(pf, i.category, i.category_id);
	} else {
		cur[pf].error = i.error;
	}
	if (loading)
		return;

	fill();
	show_loaded();
}

// Say what's worth knowing: what couldn't load, a platform that has something else, or a field
// that came from the other platform because the ticked one has none.
void Dock::show_loaded()
{
	QStringList bad, other;
	for (int pf2 = 0; pf2 < PF_COUNT; pf2++) {
		if (!Service::get().signed_in(pf2))
			continue;
		if (!have[pf2] && !cur[pf2].error.isEmpty())
			bad << QString("%1: %2").arg(pf_name(pf2), cur[pf2].error);
	}
	// (YouTube's category is one of its few, never the game: only Twitch's and Kick's are compared)
	std::vector<int> t, differ;
	for (int pf2 : targets())
		if (have[pf2])
			t.push_back(pf2);
	for (size_t i = 1; i < t.size(); i++) {
		if (cur[t[i]].title != cur[t[0]].title && !other.contains("titles"))
			other << "titles";
		if (t[0] != YOUTUBE && t[i] != YOUTUBE && fold(cur[t[i]].category) != fold(cur[t[0]].category) &&
		    !other.contains("categories"))
			other << "categories";
	}
	QStringList names;
	for (int pf2 : t)
		names << pf_name(pf2);
	QString all = names.size() > 1 ? names.mid(0, names.size() - 1).join(", ") + " and " + names.back() : names.join("");
	QString tip;
	for (int pf2 = 0; pf2 < PF_COUNT; pf2++)
		if (have[pf2])
			tip += QString("%1: %2\n%3%4\n\n")
				       .arg(pf_name(pf2), cur[pf2].title.isEmpty() ? QString("(no title)") : cur[pf2].title,
					    cur[pf2].category.isEmpty() ? QString("(no category)") : cur[pf2].category,
					    cur[pf2].tags.isEmpty() ? QString() : " · " + cur[pf2].tags.join(", "));
	tip = tip.trimmed();
	// The status line gets cut off, so the tip leads with the full error, then what did load.
	if (!bad.isEmpty())
		set_status("Couldn't load " + bad.join(" · "), BAD,
			   "Couldn't load " + bad.join("\nCouldn't load ") + (tip.isEmpty() ? QString() : "\n\n" + tip));
	else if (!other.isEmpty())
		set_status(QString("%1 have different %2 (hover for %3)")
				   .arg(all, other.join(" and "), names.size() > 2 ? QString("all") : QString("both")),
			   WARN, tip);
	else if (!borrowed.isEmpty())
		set_status(borrowed, MUTED, tip);
	else if (std::any_of(std::begin(have), std::end(have), [](bool h) { return h; }))
		set_status("Up to date", MUTED, tip);
}

// The fields show the first ticked platform's values (Twitch, then Kick), except what's been typed.
// A field that platform has empty (say, a Kick channel that never set a title) comes from the
// other signed-in platform instead, and `borrowed` says so for the status line.
void Dock::fill()
{
	borrowed.clear();
	std::vector<int> order;
	for (int pf : targets())
		if (have[pf])
			order.push_back(pf);
	for (int pf = 0; pf < PF_COUNT; pf++)
		if (have[pf] && std::find(order.begin(), order.end(), pf) == order.end())
			order.push_back(pf);
	if (order.empty())
		return;
	const int first = order[0];
	QStringList from_other; // fields taken from another platform than `first`
	int other_pf = -1;
	auto pick = [&](const char *what, auto value) {
		for (int pf : order)
			if (!value(cur[pf]).isEmpty()) {
				if (pf != first) {
					from_other << what;
					other_pf = pf;
				}
				return value(cur[pf]);
			}
		return QString();
	};
	if (!edited_title)
		title->setText(pick("title", [](const Info &i) { return i.title; }));
	if (!edited_category)
		category->setText(pick("category", [](const Info &i) { return i.category; }));
	if (!edited_tags)
		tags->setText(pick("tags", [](const Info &i) { return i.tags.join(", "); }));
	title->setCursorPosition(0);
	category->setCursorPosition(0);
	if (other_pf >= 0)
		borrowed = QString("%1 has no %2 yet; showing %3's").arg(pf_name(first), from_other.join(" or "),
									  pf_name(other_pf));
}

// ---------------------------------------------------------------------------------------------
// Category suggestions

void Dock::search()
{
	QString q = category->text().trimmed();
	std::vector<int> pfs = targets();
	if (pfs.empty())
		for (int pf = 0; pf < PF_COUNT; pf++)
			if (Service::get().signed_in(pf))
				pfs.push_back(pf);
	if (q.size() < 2 || pfs.empty()) {
		completer->popup()->hide();
		return;
	}
	last_query = q;
	QPointer<Dock> self(this);
	Service::get().search(q, pfs, [self](std::vector<Category> list) {
		if (self)
			self->got_search(list);
	});
}

void Dock::got_search(const std::vector<Category> &list)
{
	if (category->text().trimmed() != last_query)
		return; // (typed on since: a newer search is on its way)
	// which ticked platforms have it (YouTube sets any game as Gaming, so only its own few are noted)
	std::vector<int> pfs;
	for (int pf : targets())
		if (pf != YOUTUBE)
			pfs.push_back(pf);
	suggestions->clear();
	for (const Category &c : list) {
		QString shown = c.name;
		bool missing = false;
		QStringList has;
		for (int pf : pfs)
			if (!c.id[pf].isEmpty())
				has << pf_name(pf);
			else
				missing = true;
		if (!c.id[YOUTUBE].isEmpty() && has.isEmpty())
			shown += "  · YouTube category";
		else if (missing && !has.isEmpty() && pfs.size() > 1)
			shown += "  · " + has.join(" and ") + " only";
		auto *item = new QStandardItem(shown);
		item->setData(c.name, NAME_ROLE);
		for (int pf = 0; pf < PF_COUNT; pf++) {
			item->setData(c.id[pf], ID_ROLE + pf);
			remember(pf, c.name, c.id[pf]);
		}
		suggestions->appendRow(item);
	}
	if (list.empty() || !category->hasFocus()) {
		completer->popup()->hide();
		return;
	}
	completer->setCompletionPrefix(QString());
	completer->complete();
}

// ---------------------------------------------------------------------------------------------
// Apply

void Dock::apply()
{
	if (applying)
		return;
	Update u;
	std::vector<int> t = targets();
	for (int pf : t)
		u.on[pf] = true;
	if (t.empty()) {
		set_status(Service::get().any_signed_in() ? "Tick Twitch, Kick or YouTube first." : "Sign in first (gear menu).", BAD);
		return;
	}
	u.title = title->text().trimmed();
	u.category = category->text().trimmed();
	for (int pf : t) {
		auto it = cat_ids[pf].find(fold(u.category));
		if (it != cat_ids[pf].end())
			u.category_id[pf] = it->second;
	}
	u.set_tags = show_tags && edited_tags;
	u.tags = parse_tags(tags->text());
	if (u.title.isEmpty() && u.category.isEmpty() && !u.set_tags) {
		set_status("Nothing to change: the title and category are empty.", BAD);
		return;
	}
	debounce.stop();
	completer->popup()->hide();
	for (int pf = 0; pf < PF_COUNT; pf++)
		set_warning(pf, QString());
	applying = true;
	update_controls();
	set_status("Applying…", MUTED);
	QPointer<Dock> self(this);
	Service::get().apply(u, [self, u](std::vector<Outcome> out) {
		if (self)
			self->applied(u, out);
	});
}

void Dock::applied(const Update &u, const std::vector<Outcome> &out)
{
	applying = false;
	QStringList parts, tip;
	int good = 0, bad = 0;
	for (const Outcome &o : out) {
		QString n = pf_name(o.pf);
		if (o.ok) {
			good++;
			if (o.now.ok) {
				cur[o.pf] = o.now;
				have[o.pf] = true;
				remember(o.pf, o.now.category, o.now.category_id);
			}
			// updated: a ✓ either way; a note goes on the warning sign under its tick
			parts << n + " ✓";
			if (o.error.isEmpty()) {
				tip << n + ": updated";
			} else {
				tip << n + ": updated, but it " + o.error;
				// the warning sign shows the notes that aren't muted
				QStringList texts, kinds;
				// (YouTube's category is almost never the game, so that note stays in the tooltip only)
				for (const Outcome::Note &note : o.notes)
					if (note.kind != "yt_category" && !muted_notes.contains(QString("%1:%2").arg(pf_id(o.pf), note.kind))) {
						texts << note.text;
						kinds << note.kind;
					}
				if (o.notes.empty()) // (a note without a kind: always shown)
					texts << o.error;
				if (!texts.isEmpty())
					set_warning(o.pf, QString("%1 was updated, but it %2.").arg(n, texts.join("; ")), kinds);
			}
		} else {
			bad++;
			parts << n + ": " + o.error;
			tip << n + ": not updated: " + o.error;
		}
	}
	if (good) {
		// what was applied is what the platforms have now: later loads may fill the fields again
		edited_title = edited_category = edited_tags = false;
		if (!u.title.isEmpty()) {
			Recent r{u.title, u.category};
			recent.erase(std::remove_if(recent.begin(), recent.end(),
						    [&](const Recent &x) {
							    return x.title == r.title && fold(x.category) == fold(r.category);
						    }),
				     recent.end());
			recent.insert(recent.begin(), r);
			if (recent.size() > RECENT_MAX)
				recent.resize(RECENT_MAX);
			save_settings();
		}
		loaded_at = QDateTime::currentMSecsSinceEpoch();
	}
	tip << QDateTime::currentDateTime().toString("HH:mm:ss");
	set_status(out.empty() ? QString("Not signed in.") : parts.join(" · "),
		   out.empty() || (bad && !good) ? BAD : bad ? WARN : GOOD, tip.join("\n"));
	update_controls();
}

// ---------------------------------------------------------------------------------------------
// The sign-in changed (on the UI thread)

void Dock::account_changed(const QString &msg, bool error, int fresh)
{
	if (fresh >= 0 && !on[fresh]->isChecked())
		on[fresh]->setChecked(true); // (just signed in: update it too)
	update_controls();
	if (!msg.isEmpty())
		set_status(msg, error ? BAD : MUTED);
	if (fresh >= 0 && ready) {
		loading++;
		QPointer<Dock> self(this);
		Service::get().fetch(fresh, [self, fresh](Info i) {
			if (self)
				self->got_info(fresh, i);
		});
	}
}

// ---------------------------------------------------------------------------------------------
// The gear menu (built when opened)

void Dock::fill_gear_menu(QMenu *menu)
{
	menu->clear();
	Service &s = Service::get();
	int pending = -1;
	QString code;
	s.signing_in(&pending, &code);

	for (int pf = 0; pf < PF_COUNT; pf++) {
		QString n = pf_name(pf);
		if (s.signed_in(pf)) {
			menu->addAction(QString("%1: signed in as %2").arg(n, s.login(pf)))->setEnabled(false);
			menu->addAction(QString("Sign out of %1").arg(n), this, [pf] { Service::get().sign_out(pf); });
		} else if (pending == pf) {
			menu->addAction(code.isEmpty() ? QString("%1: waiting for the browser").arg(n)
						       : QString("%1: waiting for the browser (code %2)").arg(n, code))
				->setEnabled(false);
			menu->addAction("Open the sign-in page again", this, [] { Service::get().open_sign_in_page(); });
			menu->addAction("Cancel the sign-in", this, [] { Service::get().cancel_sign_in(); });
		} else {
			menu->addAction(QString("Sign in with %1…").arg(n), this, [pf] { Service::get().sign_in(pf); });
		}
	}

	menu->addSeparator();
	menu->addAction("Reload the current title and category", this, [this] { reload(true); })
		->setEnabled(s.any_signed_in() && !applying);
	if (!recent.empty()) {
		QMenu *sub = menu->addMenu("Recent");
		for (const Recent &r : recent) {
			QString label = r.title;
			if (label.size() > 60)
				label = label.left(57) + "…";
			if (!r.category.isEmpty())
				label += "  ·  " + r.category;
			label.replace('&', "&&");
			sub->addAction(label, this, [this, r] {
				title->setText(r.title);
				edited_title = true;
				if (!r.category.isEmpty()) {
					category->setText(r.category);
					edited_category = true;
				}
				set_status("Filled in from Recent: click Apply to set it.", MUTED);
			});
		}
		sub->addSeparator();
		sub->addAction("Clear", this, [this] {
			recent.clear();
			save_settings();
		});
	}
	QAction *t = menu->addAction("Show tags");
	t->setCheckable(true);
	t->setChecked(show_tags);
	connect(t, &QAction::toggled, this, [this](bool v) {
		show_tags = v;
		save_settings();
		update_controls();
	});
	if (!muted_notes.isEmpty())
		menu->addAction(QString("Warn me again (%1 muted)").arg(muted_notes.size()), this, [this] {
			muted_notes.clear();
			save_settings();
		});

	menu->addSeparator();
	menu->addAction("Sintools settings…", this, [] { st::open_settings(); });
	menu->addAction("Stream Tools account…", this, [] {
		QDesktopServices::openUrl(QUrl("https://sindruid.com/streamtools/account"));
	});
}

// ---------------------------------------------------------------------------------------------
// streaminfo.json: which platforms to update, the tags line, recent titles. (The sign-in is in
// account.json, encrypted: service.cpp.)

void Dock::load_settings()
{
	QFile f(config_file("streaminfo.json"));
	QJsonObject o;
	if (f.open(QIODevice::ReadOnly))
		o = QJsonDocument::fromJson(f.readAll()).object();
	show_tags = o.value("show_tags").toBool(true);
	muted_notes.clear();
	for (const auto &v : o.value("muted_notes").toArray())
		if (!v.toString().isEmpty())
			muted_notes << v.toString();
	recent.clear();
	for (const auto &v : o.value("recent").toArray()) {
		QJsonObject r = v.toObject();
		if (!r.value("title").toString().isEmpty() && recent.size() < RECENT_MAX)
			recent.push_back({r.value("title").toString(), r.value("category").toString()});
	}
	QJsonObject pfs = o.value("platforms").toObject();
	for (int pf = 0; pf < PF_COUNT; pf++)
		on[pf]->setChecked(pfs.value(pf_id(pf)).toBool(true));
}

void Dock::save_settings()
{
	QJsonObject pfs;
	for (int pf = 0; pf < PF_COUNT; pf++)
		pfs[pf_id(pf)] = on[pf]->isChecked();
	QJsonArray rs;
	for (const Recent &r : recent)
		rs.append(QJsonObject{{"title", r.title}, {"category", r.category}});
	QJsonObject o{{"platforms", pfs},
		      {"show_tags", show_tags},
		      {"recent", rs},
		      {"muted_notes", QJsonArray::fromStringList(muted_notes)}};
	QString path = config_file("streaminfo.json");
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (f.open(QIODevice::WriteOnly)) {
		f.write(QJsonDocument(o).toJson());
		f.commit();
	}
}

} // namespace si
