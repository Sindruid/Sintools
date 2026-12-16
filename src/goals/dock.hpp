// The Goals dock (Docks → Sintools → Goals): every goal with its progress, − and + (the goal's
// step), a box to add any amount (a tip that came some other way), and a menu (Set to…, Start over,
// Test, Celebrate, Sync followers, Edit). Native Qt.
#pragma once

#include <QWidget>

namespace goals {

class Dock : public QWidget {
public:
	Dock();
	~Dock() override;
	void shutdown(); // OBS is closing

	struct Impl;

private:
	Impl *d;
};

} // namespace goals
