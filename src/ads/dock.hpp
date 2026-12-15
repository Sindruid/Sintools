// The "Ads" dock: Twitch's next scheduled ad (a countdown and a bar that fills toward it, Snooze),
// Run Ad (click twice: arm, then start; the button next to it cycles the length), and Kick's ad
// breaks. Run starts an ad only where you're live right now, so Twitch only, Kick only or both all
// work without changing anything. Native Qt, with the plugin's sign-in (the same as Chat+'s).
//
// Asks Twitch and Kick only while the dock is showing: the schedule every 30 s (every 5 s when an
// ad is close or playing), Kick's ad-break status every 30 s.
#pragma once

#include <QWidget>

namespace ads {

class Dock : public QWidget {
public:
	Dock();
	~Dock() override;

	void obs_ready();       // OBS finished loading: who is signed in, then the schedule
	void account_changed(); // signed in or out: start over
	void shutdown();        // OBS is closing: no more requests

	struct Impl;

protected:
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;
	void changeEvent(QEvent *e) override; // theme switched: recolour

private:
	Impl *d;
};

} // namespace ads
