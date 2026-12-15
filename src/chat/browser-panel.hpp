// obs-browser's panel interface (obs-browser/panel/browser-panel.hpp, unchanged since 2023): how a
// plugin puts a web page in a dock with OBS's own browser. obs-browser isn't in this plugin's build
// dependencies, so this is a copy of the parts used here, in the same order (the virtual functions
// must line up with obs-browser's). QCefWidget's Q_OBJECT is left out: its signals aren't used, and
// Q_OBJECT adds no virtual functions of its own (it overrides QObject's), so the order holds.
#pragma once

#include <obs-module.h>
#include <util/platform.h>
#include <util/util.hpp>

#include <QWidget>

#include <functional>
#include <string>

struct QCefCookieManager {
	virtual ~QCefCookieManager() {}

	virtual bool DeleteCookies(const std::string &url, const std::string &name) = 0;
	virtual bool SetStoragePath(const std::string &storage_path, bool persist_session_cookies = false) = 0;
	virtual bool FlushStore() = 0;

	typedef std::function<void(bool)> cookie_exists_cb;

	virtual void CheckForCookie(const std::string &site, const std::string &cookie, cookie_exists_cb callback) = 0;
};

class QCefWidget : public QWidget {
protected:
	inline QCefWidget(QWidget *parent) : QWidget(parent) {}

public:
	virtual void setURL(const std::string &url) = 0;
	virtual void setStartupScript(const std::string &script) = 0;
	virtual void allowAllPopups(bool allow) = 0;
	virtual void closeBrowser() = 0;
	virtual void reloadPage() = 0;
	virtual bool zoomPage(int direction) = 0;
	virtual void executeJavaScript(const std::string &script) = 0;
};

struct QCef {
	virtual ~QCef() {}

	virtual bool init_browser(void) = 0;
	virtual bool initialized(void) = 0;
	virtual bool wait_for_browser_init(void) = 0;

	virtual QCefWidget *create_widget(QWidget *parent, const std::string &url,
					  QCefCookieManager *cookie_manager = nullptr) = 0;

	virtual QCefCookieManager *create_cookie_manager(const std::string &storage_path,
							 bool persist_session_cookies = false) = 0;

	virtual BPtr<char> get_cookie_path(const std::string &storage_path) = 0;

	virtual void add_popup_whitelist_url(const std::string &url, QObject *obj) = 0;
	virtual void add_force_popup_url(const std::string &url, QObject *obj) = 0;
};

static inline QCef *obs_browser_init_panel(void)
{
	obs_module_t *browser = obs_get_module("obs-browser");
	void *lib = browser ? obs_get_module_lib(browser) : nullptr;
	if (!lib)
		return nullptr;
	auto create_qcef = (QCef * (*)(void)) os_dlsym(lib, "obs_browser_create_qcef");
	return create_qcef ? create_qcef() : nullptr;
}
