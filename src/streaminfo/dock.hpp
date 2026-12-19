#pragma once

#include "service.hpp"

#include <QString>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include <map>
#include <vector>

class QCheckBox;
class QCompleter;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QStandardItemModel;
class QToolButton;

namespace si {

class ElideLabel;

// The "Stream Info" dock: title, category (with suggestions as you type), tags, which platforms
// to update, Apply, and one status line. Signing in and out, reloading, recent titles and showing
// the tags line are in the gear menu. Nothing runs while it's idle: no polling, no timers (the one
// timer is the search's debounce, started by typing).
class Dock : public QWidget {
public:
	Dock();

	void obs_ready(); // OBS finished loading: fill in what Twitch, Kick and YouTube have now
	void account_changed(const QString &msg, bool error, int fresh);

protected:
	void showEvent(QShowEvent *e) override;
	void changeEvent(QEvent *e) override; // theme switched: recolour

private:
	struct Recent {
		QString title, category;
	};

	QLineEdit *title = nullptr, *category = nullptr, *tags = nullptr;
	QWidget *signin_row = nullptr;
	QLabel *signin_label = nullptr;
	QCheckBox *on[PF_COUNT] = {};
	QToolButton *warn[PF_COUNT] = {}; // under each tick: updated, but with a note (hover; click: dismiss or mute)
	QStringList warn_kinds[PF_COUNT]; // the note kinds the shown warning is about
	QString warn_text[PF_COUNT];      // what the shown warning says (also at the top of its menu)
	QStringList muted_notes;          // "youtube:yt_category", ...: never warned about (streaminfo.json)
	QPushButton *apply_btn = nullptr;
	QToolButton *notif = nullptr; // opens Twitch's Edit Stream Info, for the go-live notification
	ElideLabel *status = nullptr;
	QToolButton *gear = nullptr;
	QCompleter *completer = nullptr;
	QStandardItemModel *suggestions = nullptr;
	QTimer debounce;

	Info cur[PF_COUNT];
	bool have[PF_COUNT] = {};
	std::map<QString, QString> cat_ids[PF_COUNT]; // case-folded name -> that platform's id
	bool edited_title = false, edited_category = false, edited_tags = false;
	int loading = 0;
	bool load_overwrite = false;
	bool applying = false;
	bool ready = false;
	qint64 loaded_at = 0;
	QString last_query;

	enum Kind { MUTED, GOOD, WARN, BAD };
	QString status_text, status_tip;
	Kind status_kind = MUTED;

	bool show_tags = true;
	std::vector<Recent> recent;

	QString muted() const; // the theme's text colour, toned toward the background
	void restyle();
	void set_status(const QString &text, Kind kind, const QString &tip = QString());
	void update_controls();
	void set_warning(int pf, const QString &text, const QStringList &kinds = {}); // "" hides it
	std::vector<int> targets() const; // the ticked platforms that are signed in

	void reload(bool overwrite);
	void got_info(int pf, const Info &i);
	void fill();
	void show_loaded(); // the status line after a load, or after the ticks change
	QString borrowed;   // set by fill(): which fields came from the other platform, or ""
	void remember(int pf, const QString &name, const QString &id);

	void search();
	void got_search(const std::vector<Category> &list);

	void apply();
	void applied(const Update &u, const std::vector<Outcome> &out);

	void fill_gear_menu(QMenu *menu);
	void load_settings();
	void save_settings();
};

} // namespace si
