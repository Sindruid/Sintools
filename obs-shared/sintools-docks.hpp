#pragma once
// Every Sintools dock goes under one submenu, Docks → Sintools, instead of loose in OBS's Docks menu.
// Shared by the Sintools plugins (OBSPETS keeps its own copy: obspet/plugin/ is published alone):
//  - add a plugin dock with sintools::add_dock() instead of obs_frontend_add_dock_by_id(): it marks
//    the dock as Sintools' (the "sindruid" property), so nothing here needs its id;
//  - call sintools::group_docks() once OBS has finished loading (OBS_FRONTEND_EVENT_FINISHED_LOADING).
// The property and the menu's object name keep their older "sindruid" names on purpose: every copy
// of this, older ones too, finds the same submenu and marks docks the same way. The title is
// "Sintools" whichever copy made it.
// Whichever plugin runs first makes the submenu; the others find it by its object name. It re-applies
// every time the Docks menu opens, because OBS puts a dock's toggle back in the top-level menu when
// docks are created or changed.
//
// Which docks are Sintools':
//  - docks with the "sindruid" property (add_dock() sets it);
//  - docks with these ids, from before that property (obs_frontend_add_dock_by_id names a dock after
//    its id; the ids stay, so OBS keeps where each dock sits);
//  - OBS custom browser docks whose URL points into this repo, at sindruid.com or at Sintools' pages.
//    OBS keeps their URLs in user.ini [BasicWindow] ExtraBrowserDocks, by the uuid each dock carries.
//  - whatever is in the submenu already. So a plugin with its own copy of this (an older one, or one
//    that can't include this file) only ever adds to the submenu, never takes another's docks out.
//
// UI thread only. Header-only so each plugin builds it in; no Q_OBJECT.

#include <obs-data.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include <QAction>
#include <QDockWidget>
#include <QMainWindow>
#include <QMenu>
#include <QString>
#include <QWidget>

#include <algorithm>
#include <string>
#include <vector>

namespace sintools {

inline const char *const PROPERTY = "sindruid";
inline const char *const OLD_DOCK_IDS[] = {"multistream", "streaminfo"};
inline const char *const URL_MARKERS[] = {"/stream-tools/", "sindruid", "sintools"};
inline const char *const MENU_NAME = "sindruidDocksMenu";
inline const char *const TITLE = "Sintools";

inline void group_docks();

// obs_frontend_add_dock_by_id(), and the dock is marked as Sintools'. Call it from obs_module_load
// or later; the grouping happens when OBS has finished loading (or now, if it has).
inline bool add_dock(const char *id, const char *title, QWidget *widget)
{
	if (!obs_frontend_add_dock_by_id(id, title, widget))
		return false;
	auto *mw = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	QDockWidget *dock = nullptr;
	for (QWidget *w = widget; w && !dock; w = w->parentWidget())
		dock = qobject_cast<QDockWidget *>(w);
	if (!dock && mw)
		dock = mw->findChild<QDockWidget *>(QString::fromUtf8(id));
	if (dock)
		dock->setProperty(PROPERTY, true);
	if (mw && mw->findChild<QMenu *>(MENU_NAME))
		group_docks(); // (a dock added after loading)
	return true;
}

// The uuids of custom browser docks that are Sintools pages.
inline std::vector<QString> browser_dock_uuids()
{
	std::vector<QString> out;
	config_t *uc = obs_frontend_get_user_config();
	const char *json = uc ? config_get_string(uc, "BasicWindow", "ExtraBrowserDocks") : nullptr;
	if (!json || !*json)
		return out;
	std::string wrapped = std::string("{\"a\":") + json + "}"; // obs_data needs an object at the top
	obs_data_t *d = obs_data_create_from_json(wrapped.c_str());
	if (!d)
		return out;
	obs_data_array_t *arr = obs_data_get_array(d, "a");
	for (size_t i = 0, n = obs_data_array_count(arr); i < n; i++) {
		obs_data_t *o = obs_data_array_item(arr, i);
		QString url = QString::fromUtf8(obs_data_get_string(o, "url"));
		for (const char *m : URL_MARKERS)
			if (url.contains(QString::fromUtf8(m), Qt::CaseInsensitive)) {
				out.push_back(QString::fromUtf8(obs_data_get_string(o, "uuid")));
				break;
			}
		obs_data_release(o);
	}
	obs_data_array_release(arr);
	obs_data_release(d);
	return out;
}

inline bool is_sintools_dock(QDockWidget *d, const std::vector<QString> &uuids)
{
	if (d->property(PROPERTY).toBool())
		return true;
	const QString name = d->objectName();
	for (const char *id : OLD_DOCK_IDS)
		if (name == QString::fromUtf8(id))
			return true;
	const QString uuid = d->property("uuid").toString();
	if (!uuid.isEmpty())
		for (const QString &u : uuids)
			if (u == uuid)
				return true;
	return false;
}

inline void group_docks()
{
	auto *mw = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	QMenu *docks = mw ? mw->findChild<QMenu *>("menuDocks") : nullptr;
	if (!docks)
		return;

	QMenu *sub = docks->findChild<QMenu *>(MENU_NAME, Qt::FindDirectChildrenOnly);
	if (!sub) {
		sub = new QMenu(TITLE, docks);
		sub->setObjectName(MENU_NAME);
		// At the top of the dock list, just above Scenes.
		auto *scenes = mw->findChild<QDockWidget *>("scenesDock");
		QAction *anchor = scenes ? scenes->toggleViewAction() : nullptr;
		if (anchor && docks->actions().contains(anchor))
			docks->insertMenu(anchor, sub);
		else
			docks->addMenu(sub);
	}
	sub->setTitle(TITLE); // (an older copy may have made it as "Sindruid")
	// Once per plugin that carries this code (each DLL has its own `hooked`; each adds what it knows).
	static bool hooked = false;
	if (!hooked) {
		hooked = true;
		QObject::connect(docks, &QMenu::aboutToShow, sub, [] { group_docks(); });
	}

	std::vector<QString> uuids = browser_dock_uuids();
	const QList<QAction *> already = sub->actions();
	std::vector<QDockWidget *> mine;
	for (QDockWidget *d : mw->findChildren<QDockWidget *>())
		if (is_sintools_dock(d, uuids) || already.contains(d->toggleViewAction())) {
			d->setProperty(PROPERTY, true); // (so a copy of this that doesn't know it keeps it here)
			mine.push_back(d);
		}
	std::sort(mine.begin(), mine.end(), [](QDockWidget *a, QDockWidget *b) {
		return QString::localeAwareCompare(a->windowTitle(), b->windowTitle()) < 0;
	});

	// Rebuild the submenu in title order; take the same actions off the top-level menu.
	for (QAction *a : already)
		sub->removeAction(a);
	for (QDockWidget *d : mine) {
		QAction *a = d->toggleViewAction();
		docks->removeAction(a);
		sub->addAction(a);
	}
	sub->menuAction()->setVisible(!mine.empty());

	// A separator left with nothing after it (OBS's browser-dock separator, once Chat+ and Ads
	// moved out) or two in a row: hide it.
	QList<QAction *> all = docks->actions();
	for (int i = 0; i < all.size(); i++) {
		if (!all[i]->isSeparator())
			continue;
		bool next_visible = false;
		for (int j = i + 1; j < all.size(); j++) {
			if (!all[j]->isVisible())
				continue;
			next_visible = !all[j]->isSeparator();
			break;
		}
		all[i]->setVisible(next_visible);
	}
}

} // namespace sintools
