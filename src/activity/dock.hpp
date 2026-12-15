// The Activity dock (see activity.hpp): one line per event, drawn by hand, newest on top or at the
// bottom. A toolbar with search, a filter menu, Mark all read, Pause and the gear (Settings…, Test
// event, Clear). Right-click a line to replay its alert, copy it, open the channel or remove it.
#pragma once

#include <QWidget>

namespace act {

class Dock : public QWidget {
public:
	Dock();
	~Dock() override;

	void obs_ready();       // OBS finished loading: start listening
	void account_changed(); // a sign-in changed: the signed-in channels may be others now
	void stream_started();  // OBS went live: a divider, or a clear, as the settings say
	void shutdown();        // OBS is closing: save, stop

	struct Impl;

protected:
	void changeEvent(QEvent *e) override; // the theme changed: recolour

private:
	Impl *d;
};

} // namespace act
