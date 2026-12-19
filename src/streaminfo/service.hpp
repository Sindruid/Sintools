#pragma once

#include <QString>
#include <QStringList>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "net.hpp" // (core/)

class QObject;
class QJsonObject;

namespace si {

using st::HttpResult;

enum { TWITCH = 0, KICK = 1, YOUTUBE = 2, PF_COUNT = 3 };
const char *pf_id(int pf); // "twitch", "kick", "youtube"
QString pf_name(int pf);   // "Twitch", "Kick", "YouTube"
int pf_of(const QString &id); // -1 = none of them
int title_max(int pf);    // the longest title the platform takes

// YouTube's Data API (SINTOOLS_YOUTUBE_API points it at a stand-in, for tests)
const std::string &youtube_api();

// A channel's stream info as the platform has it.
struct Info {
	bool ok = false;
	QString error;
	QString title, category, category_id;
	QStringList tags;
};

// A category from a search: its name, and its id on each platform that has it ("" = not found there).
struct Category {
	QString name;
	QString id[PF_COUNT];
};

// What Apply sends. Empty title or category: left as they are. Ids not known yet are looked up by
// name on that platform.
struct Update {
	bool on[PF_COUNT] = {};
	QString title, category;
	QString category_id[PF_COUNT];
	bool set_tags = false;
	QStringList tags;
};

struct Outcome {
	int pf = 0;
	bool ok = false;
	QString error; // why it failed, or a note on a partial success (a category it doesn't have)
	Info now;      // what was set (ok)
	struct Note {
		QString kind, text; // kind: "title_cut", "yt_category" or "no_category" (the dock can mute a kind)
	};
	std::vector<Note> notes; // (ok) the notes `error` joins
};

// The sign-in (Stream Tools' device sign-in, as product "sintools"), shared by Stream Info, Chat+
// and the YouTube reader, and Stream Info's calls to Twitch, Kick and YouTube. (Chat+ calls them from its page, with the
// tokens it gets from token().)
// Network calls run on one worker thread, so token renewals never race (Kick takes each refresh
// token once); a sign-in waits for the browser on its own thread. Results come back on OBS's UI
// thread. Nothing runs, polls or waits while idle: the threads sleep on condition variables.
class Service {
public:
	static Service &get();

	void load();     // reads the saved sign-in (module load, UI thread)
	void shutdown(); // OBS is closing: ends every call, joins the threads. UI thread.

	bool signed_in(int pf); // (its own sign-in, or one OBSPETS lends it)
	bool any_signed_in();
	bool borrowed(int pf);  // OBSPETS' sign-in, lent (see "one sign-in for both" below)
	QString login(int pf);
	QString user_id(int pf); // (YouTube's: the channel id)
	// a sign-in waiting for the browser: its platform and the code the link page shows ("" when it
	// shows none: the browser comes back through this OBS, see loopback.hpp)
	bool signing_in(int *pf = nullptr, QString *code = nullptr);

	// Each `done` runs on the UI thread, and not at all once OBS is closing.
	void fetch(int pf, std::function<void(Info)> done);
	// Only the newest search answers; older ones still queued are skipped.
	void search(const QString &q, std::vector<int> pfs, std::function<void(std::vector<Category>)> done);
	void apply(const Update &u, std::function<void(std::vector<Outcome>)> done);

	// The platform's access token for Chat+'s page, renewed first when it's about to run out or is
	// `stale` (the one the page had, which Twitch or Kick refused). Blocks until the worker thread
	// has it (at most ~20 s): call it from a server thread, never from OBS's UI thread.
	struct Token {
		std::string access, client_id, login, user_id;
	};
	enum class TokenResult { Ok, SignedOut, Later };
	TokenResult token(int pf, const std::string &stale, Token &out);

	void sign_in(int pf);
	void cancel_sign_in();
	void open_sign_in_page();
	void sign_out(int pf); // (a lent one: OBSPETS signs out of it, so both do)

	// One sign-in for both plugins (obs-shared/sintools-chat/account.hpp). A sign-in made here while
	// OBSPETS is installed is for both; Sintools keeps it and lends OBSPETS its tokens. Where only
	// OBSPETS is signed in, Sintools borrows OBSPETS' (when it was made for Sintools too).
	void shared_start();                            // OBS has loaded (UI thread): borrow, and keep up
	std::string signins_json();                     // "signins": this plugin's own sign-ins
	std::string lend_json(const std::string &args); // "token": blocks (never on OBS's UI thread)
	void sign_out_lent(const std::string &platform); // "signin" {do: sign_out}: OBSPETS signed out of it
	// OBSPETS' own sign-in on `pf` that Sintools can't use (made before this, for OBSPETS only): its
	// name, for "Signed in as X in OBSPETS". "" = none.
	QString their_login(int pf);
	bool shares_with_other(); // OBSPETS is installed and shares (a sign-in here is for both)

	// UI thread: the sign-in changed. `msg` says what happened ("" = nothing to say), `error` says
	// it went wrong, `fresh` is a platform just signed in (or -1).
	std::function<void(const QString &msg, bool error, int fresh)> on_change;

private:
	struct Plat {
		std::string access, refresh, user_id, login, client_id;
		double expires_at = 0;
		std::string products; // who the tokens are for: "sintools,obspet" ("" = Sintools only)
		bool borrowed = false; // OBSPETS': no refresh token here, never saved
		bool on() const { return !access.empty(); }
		bool own() const { return on() && !borrowed; }
	};
	enum class Renew { Ok, Later, Gone };

	std::mutex m_; // the account and the sign-in state
	std::string api_token_;
	Plat plat_[PF_COUNT];
	int signin_pf_ = -1;
	QString signin_code_;
	std::string signin_url_;
	std::string signin_proof_; // this sign-in's secret, when the browser comes back through 127.0.0.1
	bool signin_direct_ = false; // (then the page shows no code to compare)

	std::thread signin_thread_;
	std::condition_variable signin_cv_;
	uint64_t signin_gen_ = 0; // a new sign-in or a cancel ends the one waiting

	std::thread worker_;
	std::mutex qm_;
	std::condition_variable qcv_;
	std::deque<std::function<void()>> queue_;
	bool stop_ = false;

	std::atomic<uint64_t> search_gen_{0};
	std::atomic<bool> down_{false};
	QObject *bridge_ = nullptr; // results are queued on it; deleting it drops what's still queued
	std::mutex save_m_;

	void post(std::function<void()> task);
	void to_ui(std::function<void()> fn);
	void changed(const QString &msg, bool error, int fresh = -1);
	void save();
	void drop(int pf, const QString &why);
	void drop_all(const QString &why);
	void sync_borrowed(); // (worker) borrows what OBSPETS can lend, lets go of what it can't
	void handoff(const std::string &args); // (worker) OBSPETS signed in for both
	QString their_[PF_COUNT]; // their_login's
	bool shares_ = false;
	std::atomic<bool> sync_due_{false};

	HttpResult call(int pf, const std::string &method, const std::string &url, const std::string &body = "");
	Renew renew(int pf, const std::string &stale);
	void signin_run(int pf, uint64_t gen);

	Info fetch_now(int pf);
	Info youtube_fetch(QJsonObject *snippet, QString *video_id);
	Outcome youtube_apply(const Update &u);
	std::vector<Category> search_now(int pf, const QString &q);
	QString resolve(int pf, const QString &name);
	Outcome apply_now(int pf, const Update &u);
};

} // namespace si
