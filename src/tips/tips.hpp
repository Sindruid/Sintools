// Tips and donations from sites other than Twitch, Kick and YouTube, for Sintools Alerts and the
// Activity dock. Each service is off until it's set up on the settings page (Alerts → Tips and
// donations); its token or secret is kept in tips.json, encrypted with DPAPI.
//
//  - Streamlabs: its Socket API (socket.io, sockets.streamlabs.com) with the streamer's Socket API
//    token. Donations and Streamlabs Charity donations; its Twitch events are left out (Sintools
//    reads Twitch itself).
//  - StreamElements: its Astro gateway (wss://astro.streamelements.com), topic channel.tips, with
//    the streamer's JWT (or overlay token).
//  - Extra Life (DonorDrive): a participant's public donations, checked every 30 s (no sign-in).
//  - Ko-fi, Buy Me a Coffee, Fourthwall and Throne: they only send webhooks, so they go to
//    sindruid.com (streamtools/backend/src/tips.js), which keeps them for a day; this asks for new
//    ones every 8 s. Each PC has its own secret key; the webhook address carries a hash of it, so
//    only this PC can read what arrives there. "New address" makes a new key.
//
// One connection per service for every listener; a service with no listener closes. UI thread,
// except the page's calls (any thread).
#pragma once

#include <QString>

#include <functional>
#include <memory>
#include <string>

namespace tips {

struct Tip {
	QString service;   // streamlabs | streamelements | extralife | kofi | bmc | fourthwall | throne
	QString id;        // the service's own id (each tip comes once)
	QString kind;      // tip | charity
	QString name;      // who ("Anonymous" when they chose so)
	QString msg;       // their message ("" when private)
	double amount = 0; // in `currency`, major units (5.00)
	QString currency;  // ISO 4217 ("USD")
	QString amount_text; // "$5.00"
	double usd = 0;      // roughly, for minimums
	QString gift;        // a Throne gift's or a Ko-fi shop item's name
	QString charity;     // a charity tip's cause ("Extra Life", the Streamlabs Charity cause)
	bool test = false;
};

QString service_name(const QString &service); // "Streamlabs", "Ko-fi", ...
double to_usd(double amount, const QString &currency);
QString money(double amount, const QString &currency); // "$5.00", "€5.00", "5.00 SEK"

struct TipLink {
	std::function<void(const Tip &)> on_tip; // UI thread
};
void want_tips(const std::shared_ptr<TipLink> &link);

void tips_loaded(); // OBS finished loading: services may start
void tips_exit();   // OBS is closing

// ---- the settings page (any thread)
std::string page_json(); // {services: {streamlabs: {on, set, state, error, ...}, ...}, relay: {...}}
// A patch: {"streamlabs": {"on": true, "token": "..."}, "extralife": {"participant": "..."}, ...}.
// A token of "" leaves the saved one; "-" removes it. -> page_json()
std::string page_patch(const std::string &patch);
bool page_test(const std::string &service); // a made-up tip from that service to every listener
std::string page_new_relay();               // a new webhook key (the old addresses stop working)

} // namespace tips
