// Inside the Chat+ panel: its widgets (panel.cpp) and the chat itself (session.cpp). A Session is
// one run of Chat+ with one set of settings and sign-ins; restarting makes a new one, and whatever
// the old one still had going (requests, timers) finds it gone and does nothing.
#pragma once

#include "api.hpp"
#include "kick.hpp"
#include "msg.hpp"
#include "panel.hpp"
#include "view.hpp"
#include "ws.hpp"

#include <QFrame>
#include <QHash>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSlider>
#include <QTimer>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

class QScrollArea;
class QVBoxLayout;

namespace ov { // (overlay/events.hpp)
struct EsLink;
struct KickFollowLink;
enum class EsState;
} // namespace ov

namespace cp {

// the box to type in: Tab, Up, Escape and Enter go to on_key first
class SayBox : public QLineEdit {
public:
	using QLineEdit::QLineEdit;
	std::function<bool(QKeyEvent *)> on_key; // true: handled
	std::function<void(bool)> on_focus;

protected:
	bool event(QEvent *e) override;
	void focusInEvent(QFocusEvent *e) override;
	void focusOutEvent(QFocusEvent *e) override;
};

void set_on(QPushButton *b, bool on); // the accent look of a switch that's on
// Empties a layout. Its widgets go later (deleteLater), since one of them may be handling the
// click that empties it.
void clear_layout(QLayout *l);

struct Card {
	QFrame *sheet = nullptr;
	QScrollArea *scroll = nullptr;
	RunsLabel *avatar = nullptr, *who = nullptr, *quote = nullptr;
	QFrame *quote_box = nullptr;
	QLabel *info = nullptr, *say = nullptr;
	QPushButton *x = nullptr, *del = nullptr, *t[4] = {}, *reply = nullptr, *warn = nullptr, *ban = nullptr,
		    *unban = nullptr, *warnsend = nullptr, *hist = nullptr, *pop = nullptr;
	QWidget *warnrow = nullptr, *hist_box = nullptr;
	QLineEdit *warn_input = nullptr;
	QVBoxLayout *hist_lay = nullptr;
};

struct Menu {
	QFrame *sheet = nullptr;
	QScrollArea *scroll = nullptr;
	QPushButton *x = nullptr, *allset = nullptr, *m[3] = {}, *slow[6] = {}, *fol[6] = {};
	QLabel *kicknote = nullptr, *say = nullptr, *sndnote = nullptr, *pct = nullptr;
	QWidget *modes = nullptr, *feed = nullptr, *sndq = nullptr;
	QPushButton *feed_on = nullptr, *feed_off = nullptr, *snd[3] = {}, *quiet[5] = {}, *file[2] = {}, *test = nullptr;
	QPushButton *scr_on = nullptr, *scr_off = nullptr, *scr_move = nullptr; // the Screen overlay
	QSlider *vol = nullptr;
};

struct Session;

struct Panel::Impl {
	Panel *w = nullptr;
	QLabel *live = nullptr, *modes = nullptr, *only_text = nullptr, *status = nullptr;
	QWidget *only_bar = nullptr, *welcome = nullptr, *bar = nullptr, *replying = nullptr;
	QLabel *welcome_wait = nullptr, *reply_text = nullptr;
	QPushButton *only_pop = nullptr, *only_x = nullptr, *reply_x = nullptr, *gear = nullptr, *target = nullptr;
	ChatView *view = nullptr;
	SayBox *say = nullptr;
	QFrame *hint = nullptr;
	QVBoxLayout *hint_lay = nullptr;
	Card card;
	Menu menu;

	QJsonObject S; // Chat+'s settings
	std::shared_ptr<Session> s;
	bool started = false;

	void build();
	void place(); // the overlays' places
	void new_session();
};

struct Tier {
	int min = 0;
	QColor color;
	QString url;
};

struct UserInfo {
	qint64 created = 0;
	QString avatar;
	std::optional<qint64> followed; // 0: not following, unset: unknown
	int months = 0;
	QString banned;
};

struct Session : std::enable_shared_from_this<Session> {
	explicit Session(Panel::Impl *ui);
	~Session();
	void start();

	Panel::Impl *ui;
	QJsonObject S;
	QObject host; // the session's timers
	bool testing = false;

	// what the settings say
	bool animated = true, show_time = true, clock24 = false;
	QRegularExpression hl_re;
	QSet<QString> hide;                                 // hidden chatters, every platform
	QSet<QString> hide_twitch, hide_kick, hide_youtube; // ... that platform only
	bool hidden(const Msg &m, const QString &login) const;
	int MAX = 150, scale = 1;
	QString channel, kick_channel;
	bool twitch_wanted = false, twitch_on = false, kick_on = false, multi = false;
	bool yt_wanted = false, yt_on = false; // YouTube: the channel Sintools or OBSPETS reads
	QString room_id;
	std::optional<KickInfo> kick_info;
	std::unique_ptr<Api> mod, kmod, ymod;
	QString own_twitch, own_kick, own_youtube; // who is signed in
	QString yt_self;                           // "y" + the signed-in YouTube channel's id
	int yt_listen = 0;
	std::string yt_said; // the YouTube chat state last said in chat
	QSet<QString> yt_ids; // YouTube lines shown (history and live overlap)
	bool mod_feed = false;
	std::optional<QRegularExpression> mention_re;
	QSet<QString> act_kinds;
	bool activity = false;

	// loaded once per room
	QHash<QString, QPair<QString, QString>> badges; // "set/version" -> url, title
	QHash<QString, QString> extra;                   // 7TV/BTTV/FFZ: code -> url
	QHash<QString, QVector<Tier>> cheers;
	QHash<QString, QString> rewards;
	QSet<QString> seen_emotes;
	QStringList chatter_order; // newest last
	QHash<QString, QString> chatter_names;
	int room_state = 0; // 0 not asked, 1 loading, 2 loaded
	std::vector<std::function<void()>> room_waiters;

	struct Pending {
		bool ready = false;
		UserInfo info;
		std::vector<std::function<void(const UserInfo &)>> waiters;
	};
	QHash<QString, std::shared_ptr<Pending>> users, infos; // by id: avatar & age; the card's

	QHash<QString, QString> room_modes, kick_modes;
	struct LiveNow {
		int viewers = 0;
		qint64 since = 0;
	};
	std::map<QString, LiveNow> live_now;
	qint64 live_polled = 0;

	// the chime
	QString snd_mode, snd_file;
	int snd_quiet = 120, snd_vol = 80;
	bool snd_automod = false; // a chat line chimes only once OBSPETS' Auto mod has left it (automod.hpp)
	bool chat_live = false;
	qint64 last_chat = 0, last_chime = 0;

	// EventSub (on the socket Sintools shares: overlay/events.hpp)
	bool es_on = false;
	std::shared_ptr<ov::EsLink> es;
	QString es_room; // (another room: its own subscriptions, from nothing)
	QSet<QString> es_in, es_out, es_off; // Chat+'s own subscriptions: on, not yet, refused
	bool act_warned = false;
	bool es_told = false;     // "Some of Chat+ is off" said (once a run)
	bool es_for_now = false;  // "still connecting" said: say so once all is on
	QTimer *es_slow = nullptr; // 5 min with some not on yet: say so
	QSet<QString> followed;
	QString hype_id;
	int hype_level = 0;

	// the viewer card
	LineP sel;
	bool ban_armed = false;
	QTimer *ban_t = nullptr;
	bool was_following = false;
	struct Lookup {
		bool ready = false;
		QJsonObject j; // {} = nobody by that name
		std::vector<std::function<void(const QJsonObject &)>> waiters;
	};
	QHash<QString, std::shared_ptr<Lookup>> kick_users, twitch_users; // by login

	// only one viewer, replying, where messages go
	QString only_uid;
	LineP only_line;
	struct Reply {
		QString id, platform, name;
	};
	std::optional<Reply> reply;
	QString last, target = "both";
	struct Comp {
		QString before, after;
		QStringList list;
		int i = 0;
	};
	std::optional<Comp> comp;

	QSet<QString> down;
	QHash<QString, bool> joined;

	// Kick follows (sindruid.com)
	std::shared_ptr<ov::KickFollowLink> kf;
	bool kf_own = false; // the Kick login's own channel
	QString kf_said;

	std::unique_ptr<TwitchChat> tw;
	std::unique_ptr<KickChat> kc;
	QTimer *live_t = nullptr, *test_t = nullptr;
	int test_i = 0;

	// ---- helpers
	// fn, run only while this session is still the one running (copies share one fn)
	template<class F> auto guard(F f)
	{
		std::weak_ptr<Session> wk = weak_from_this();
		auto fp = std::make_shared<F>(std::move(f));
		return [wk, fp](auto &&...a) {
			if (auto s = wk.lock())
				(*fp)(std::forward<decltype(a)>(a)...);
		};
	}
	void after(int ms, std::function<void()> fn);
	Api *api(const QString &platform)
	{
		return platform == "kick" ? kmod.get() : platform == "youtube" ? ymod.get() : mod.get();
	}
	QString room_of(const Line &l) const { return room_for(l.platform); }
	QString room_for(const QString &p) const
	{
		return p == "kick" ? (kick_info ? kick_info->room_id : QString()) : p == "youtube" ? yt_self : room_id;
	}
	bool is_on(const QString &p) const { return p == "kick" ? kick_on : p == "youtube" ? yt_on : twitch_on; }
	QStringList on_list() const; // the chats that are on: twitch, kick, youtube

	// ---- lines
	LineP build(const Msg &m, const QString &notice = {});
	void kick_badges(Line &l, const Msg &m);
	LineP sys(const QString &text, const QString &platform = {});
	LineP act_line(const QString &kind, const QString &platform, const QJsonObject *who, QVector<Run> what,
		       const QString &amount, const QString &label = {});
	QVector<Run> fill_text(const QString &text, const QString &emotes, bool bits, bool giga, QColor color, Font font);
	QVector<Run> mark(const QString &platform, int h = 14);
	QString stamp(const Msg *m) const;
	QColor name_color(const QString &hex, const QString &login);
	void add(LineP l);
	void strike(std::function<bool(const Line &)> which, const QString &by = {});
	void chatted(const QString &login, const QString &display);

	// ---- chat
	void on_message(const Msg &m);
	void set_room(const QString &id);
	void load_room(const QString &id);
	void user_info(const QString &id, std::function<void(const UserInfo &)> done);
	void heard(const Msg &m);
	bool heard_at(qint64 at); // a line that counts, sent at `at` (ms): the chime's rules (true: it chimed)
	void chime();
	void conn_status(const QString &p, bool connected);
	void recent(std::function<void(QVector<Msg>)> done);
	void load_kick(std::function<void()> done);
	void poll_live();
	void paint_live();
	void paint_modes();
	void set_modes(const QJsonObject &body, std::function<void(QString)> done);
	void eventsub();
	void es_subscribe();
	void es_state(const QString &type, ov::EsState st, const QString &error);
	void es_watch();
	void on_event(const QString &type, const QJsonObject &ev);
	LineP activity_line(const QString &type, const QJsonObject &ev);
	QString moderation(const QJsonObject &ev);
	LineP held_line(const QJsonObject &ev);
	void held_done(Line &l, QString status, const QString &by);
	void start_kick_follows();
	void kf_sync();
	void kick_follow(const QJsonObject &f);
	void youtube(const QString &call, const QJsonObject &args);
	void youtube_history(std::function<void(QVector<Msg>)> done);
	void yt_badges(Line &l, const Msg &m);
	void welcome();
	bool fake(const Line &l, const QString &cmd, QHash<QString, QString> extra = {});

	// ---- the card, the menu, sending
	void line_click(const LineP &l);
	void open_card(const LineP &l);
	void close_card();
	void card_buttons(const Line &l);
	void card_say(const QString &text, bool bad = false);
	void disarm();
	void act(std::function<void(std::function<void(QString)>)> run, const QString &done);
	void card_action(const QString &a, int seconds = 0);
	void card_info(const Line &l, std::function<void(const UserInfo &)> done);
	void lookup(QHash<QString, std::shared_ptr<Lookup>> &cache, const QString &login,
		    std::function<void(std::function<void(QJsonObject)>)> ask, std::function<void(const QJsonObject &)> done);
	void kick_user(const QString &login, std::function<void(const QJsonObject &)> done);
	void twitch_user(const QString &login, std::function<void(const QJsonObject &)> done);
	void find_user(const QString &login, const QString &p,
		       std::function<void(QString uid, QString name, LineP el)> done);
	void open_user(const QString &login, const QString &p);
	void pop_out(const Line &l);
	void show_only(const LineP &l);
	void open_menu();
	void close_menu();
	void paint_menu();
	void paint_sound();
	void paint_target();
	void mode_click(int group, int i); // 0: emote/subs/unique, 1: slow, 2: followers
	void feed_click(bool on);
	void sound_click(int group, int i); // 0: off/quiet/all, 1: quiet for, 2: sound, 3: test
	void vol_moved(int v, bool released);
	void target_click();
	void reply_to(const LineP &l);
	void say_error(const QString &text);
	void enter();
	void command(const QString &text, std::function<void(QString)> done);
	void run_cmd(const QString &c, const QString &p, QStringList args, std::function<void(QString)> done);
	void on_user(const QString &p, const QString &name,
		     std::function<void(QString uid, std::function<void(QString)>)> run, std::function<void(QString)> done);
	void paint_hint();
	void complete(bool back);
	void save_setting(const QJsonObject &patch);
	void apply_live(const QJsonObject &next, const QStringList &changed);
	void quick(const LineP &l, int which);
	bool quick_ok(const Line &l, int which) const;
	void held_click(const LineP &l, bool allow);

	// ---- ?test=1
	void start_test();
	void test_tick();
	void activity_test(int j);
	void kick_test(int i);
};

} // namespace cp
