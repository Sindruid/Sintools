// What the Chat+ dock shows: the chat list, the box to type in, the viewer card and the gear menu,
// all native Qt (no browser). See chat.hpp for how the plugin drives it.
#pragma once

#include <QJsonObject>
#include <QWidget>

namespace cp {

class Panel : public QWidget {
public:
	explicit Panel(QWidget *parent = nullptr);
	~Panel() override;

	void start();                                   // OBS finished loading: connect to the chats
	void settings_changed(const QJsonObject &next); // Chat+'s settings changed (settings page or here)
	void restart();                                 // who is signed in changed: start over
	void shutdown();                                // OBS is closing: everything stops

	struct Impl;

protected:
	void resizeEvent(QResizeEvent *) override;
	void showEvent(QShowEvent *) override;

private:
	Impl *d;
};

} // namespace cp
