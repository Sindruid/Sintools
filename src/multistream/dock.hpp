#pragma once

#include <QString>
#include <QTimer>
#include <QWidget>

#include <cstdint>
#include <vector>

class QLabel;
class QMenu;
class QToolButton;
class QVBoxLayout;

namespace ms {

struct Target;
class Dot;

// The "Multistream" dock. One compact line per destination (state dot, name, live stats, a
// play/stop button; a LIVE tag and a slow ripple on the dot while it's live) plus a second line
// only when it failed. Everything else (adding, "Go live with
// OBS's stream", edit, remove, start/stop all, OBS's encoder) is in the gear menu, or a row's
// right-click menu.
// It never polls while nothing is live or while it's hidden; states arrive as events. The ripple
// repaints only the dots, about 20 times a second for 1.2 s of every 2 s, and only while a
// destination is live and the dock can be seen.
class Dock : public QWidget {
public:
	Dock();

	void rebuild();             // the list changed
	void update_row(Target &t); // one target's state changed
	void update_main();         // OBS's own stream started or stopped
	void edit(uint64_t id);     // 0 adds a destination

protected:
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;
	void changeEvent(QEvent *e) override; // theme switched: recolour

private:
	struct Row {
		uint64_t id;
		QWidget *w;
		Dot *dot;
		QLabel *name, *live, *status, *detail;
		QToolButton *go;
		QString last_status, last_detail;
		int last_go = -1;   // 0 play, 1 stop
		int last_live = -1; // the LIVE tag shows
	};
	std::vector<Row> rows;
	QWidget *body = nullptr; // inside the scroll area; the rows live here
	QVBoxLayout *list = nullptr;
	QWidget *empty = nullptr;
	QLabel *summary = nullptr;
	QToolButton *gear = nullptr;
	QTimer timer; // once a second while a destination is active: the stats
	QTimer pulse; // while one is live: the dots' ripple

	Row *row(uint64_t id);
	QString muted() const; // the theme's text colour, toned toward the background
	void restyle();
	void tick();
	void update_timer();
	void step_pulse();
	void update_summary();
	void fill_gear_menu(QMenu *menu);
	void fill_target_menu(QMenu *menu, uint64_t id);
	void confirm_remove(uint64_t id);
};

} // namespace ms
