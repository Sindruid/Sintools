// The Activity dock's events (see collect.hpp). The chat side follows what Sintools Alerts reads
// from chat (overlay/alert-source.cpp), plus watch streaks and first messages.
#include "collect.hpp"
#include "feed.hpp"
#include "overlay/events.hpp"
#include "tips/tips.hpp"
#include "youtube/youtube.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>

#include <cmath>

namespace act {

namespace {

QString num(long long n)
{
	return QLocale().toString(n);
}

qint64 now_ms()
{
	return QDateTime::currentMSecsSinceEpoch();
}

// A Super Chat's worth in US dollars, roughly (for Min and Highlight)
double usd(double micros, const QString &cur)
{
	return tips::to_usd(micros / 1e6, cur);
}

} // namespace

struct Collector::Impl : std::enable_shared_from_this<Impl> {
	Collector *owner = nullptr;
	std::shared_ptr<ov::Link> tw, kk;
	std::shared_ptr<ov::EventLink> evl;
	std::shared_ptr<ov::KickFollowLink> kfl;
	std::shared_ptr<tips::TipLink> tl;
	QString tw_on, kk_on;
	int yt_listen = 0;
	QSet<QString> yt_seen;
	QSet<QString> mass_gifts;
	QString hype_id;
	int hype_level = 0;

	void emit_ev(Ev e)
	{
		if (e.at == 0)
			e.at = now_ms();
		if (owner && owner->on_event)
			owner->on_event(std::move(e));
	}

	void on_msg(const cp::Msg &m)
	{
		static const QRegularExpression ANON("^an?anonymousgifter$", QRegularExpression::CaseInsensitiveOption);
		static const QRegularExpression CHEER("^[a-z]+\\d+$", QRegularExpression::CaseInsensitiveOption);
		QString who = m.tag("display-name");
		if (who.isEmpty())
			who = m.tag("login");
		if (who.isEmpty())
			who = m.nick;
		if (m.cmd == "PRIVMSG" && owner && owner->on_chat)
			owner->on_chat(m.kick() ? "kick" : "twitch", (m.tag("login").isEmpty() ? m.nick : m.tag("login")).toLower());
		Ev e;
		e.platform = m.kick() ? "kick" : "twitch";
		e.name = who;
		e.login = m.tag("login").isEmpty() ? m.nick.toLower() : m.tag("login");
		if (ANON.match(who).hasMatch()) {
			e.name = "Anonymous";
			e.login.clear();
		}
		if (m.kick()) {
			if (m.cmd == "REDEEM") {
				e.kind = "redeem";
				e.v.insert("reward", m.tag("reward-title"));
				e.msg = m.text;
				emit_ev(std::move(e));
				return;
			}
			if (m.cmd == "KICKS") {
				e.kind = "kicks";
				e.n = m.tag("kicks").toLongLong();
				e.v.insert("amount", num(e.n));
				e.v.insert("gift", m.tag("gift-name"));
				e.msg = m.text;
				emit_ev(std::move(e));
				return;
			}
			if (m.cmd == "USERNOTICE" && m.tag("msg-id") == "raid") { // (Kick calls a raid a host)
				e.kind = "host";
				e.n = m.tag("msg-param-viewerCount").toLongLong();
				e.v.insert("viewers", num(e.n));
				e.msg = m.text;
				emit_ev(std::move(e));
				return;
			}
		}
		if (m.cmd == "USERNOTICE") {
			QString id = m.tag("msg-id");
			QString plan = m.tag("msg-param-sub-plan");
			e.v.insert("tier", plan == "Prime" ? "Prime" : plan == "2000" ? "Tier 2" : plan == "3000" ? "Tier 3" : "");
			if (id == "sub" || id == "resub") {
				int months = std::max(1, m.tag("msg-param-cumulative-months").toInt());
				e.kind = id == "resub" || months > 1 ? "resub" : "sub";
				e.n = months;
				e.v.insert("months", months > 1 ? num(months) : "");
				int streak = m.tag("msg-param-streak-months").toInt();
				e.v.insert("streak", streak > 1 ? num(streak) : "");
				e.msg = m.text;
			} else if (id == "submysterygift") {
				e.kind = "bomb";
				e.n = std::max(1, m.tag("msg-param-mass-gift-count").toInt());
				e.v.insert("count", num(e.n));
				int total = m.tag("msg-param-sender-count").toInt();
				e.v.insert("total", total > 0 ? num(total) : "");
				e.gift_id = m.tag("msg-param-community-gift-id");
				mass_gifts.insert(e.gift_id);
			} else if (id == "subgift") {
				QString to = m.tag("msg-param-recipient-display-name");
				QString gid = m.tag("msg-param-community-gift-id");
				if (!gid.isEmpty() && mass_gifts.contains(gid)) {
					if (owner && owner->on_recipient)
						owner->on_recipient(gid, to);
					return;
				}
				e.kind = "gift";
				e.n = 1;
				e.v.insert("recipient", to.isEmpty() ? "someone" : to);
			} else if (id == "giftpaidupgrade" || id == "anongiftpaidupgrade" || id == "primepaidupgrade") {
				e.kind = "sub";
				e.n = 1;
				e.msg = m.text;
			} else if (id == "raid") {
				QString name = m.tag("msg-param-displayName");
				if (!name.isEmpty())
					e.name = name;
				QString login = m.tag("msg-param-login");
				if (!login.isEmpty())
					e.login = login;
				e.kind = "raid";
				e.n = m.tag("msg-param-viewerCount").toLongLong();
				e.v.insert("viewers", num(e.n));
			} else if (id == "viewermilestone" && m.tag("msg-param-category") == "watch-streak") {
				e.kind = "streak";
				e.n = m.tag("msg-param-value").toLongLong();
				e.v.insert("months", num(e.n));
				e.msg = m.text;
			} else {
				return;
			}
			emit_ev(std::move(e));
		} else if (m.cmd == "PRIVMSG" && m.has("bits")) {
			e.kind = "bits";
			e.n = m.tag("bits").toLongLong();
			e.v.insert("amount", num(e.n));
			QStringList words;
			for (const QString &w : m.text.split(' '))
				if (!CHEER.match(w).hasMatch())
					words << w;
			e.msg = words.join(' ').trimmed();
			emit_ev(std::move(e));
		} else if (m.cmd == "PRIVMSG" && m.tag("first-msg") == "1") {
			e.kind = "first";
			e.msg = m.text;
			emit_ev(std::move(e));
		}
	}

	// YouTube, as the reader broadcasts it (Sintools' or OBSPETS')
	void on_youtube(const QString &call, const QJsonObject &a)
	{
		auto seen = [this](const QString &id) {
			if (id.isEmpty())
				return false;
			if (yt_seen.size() > 20000)
				yt_seen.clear();
			return !yt_seen.contains(id) ? (yt_seen.insert(id), false) : true;
		};
		if (call == "youtube_follow") {
			Ev e;
			e.kind = "follow";
			e.platform = "youtube";
			e.name = yt::plain_name(a.value("user").toString());
			e.login = e.name.toLower();
			e.v.insert("uid", a.value("uid").toString());
			if (seen("f" + a.value("uid").toString()))
				return;
			emit_ev(std::move(e));
			return;
		}
		if (call != "youtube")
			return;
		for (auto v : a.value("lines").toArray()) {
			QJsonObject l = v.toObject();
			qint64 ts = (qint64)l.value("ts").toDouble();
			// (only what happens now: a chat that just started, or the reader catching up, sends old ones)
			if (l.value("old").toBool() || (ts > 0 && now_ms() - ts > 120000) || seen(l.value("id").toString()))
				continue;
			QString k = l.value("kind").toString();
			if (k.isEmpty() || k == "chat") {
				if (owner && owner->on_chat)
					owner->on_chat("youtube", l.value("uid").toString());
				continue;
			}
			Ev e;
			e.platform = "youtube";
			e.name = yt::plain_name(l.value("user").toString());
			e.login = e.name.toLower();
			e.v.insert("uid", l.value("uid").toString());
			e.at = ts > 0 ? ts : 0;
			QString text = l.value("text").toString();
			if (k == "superchat" || k == "sticker") {
				e.kind = k;
				e.v.insert("amount", l.value("amount").toString());
				e.v.insert("what", k == "sticker" ? "Super Sticker" : "Super Chat"); // (the alert's {what})
				e.n = std::llround(usd(l.value("micros").toDouble(), l.value("currency").toString()));
				if (k == "superchat")
					e.msg = text;
			} else if (k == "member") {
				e.kind = "member";
				e.v.insert("level", l.value("level").toString());
				e.v.insert("upgrade", text.startsWith("upgraded") ? "1" : "");
			} else if (k == "milestone") {
				static const QRegularExpression N("(\\d+)");
				e.kind = "milestone";
				e.n = l.contains("months") ? (long long)l.value("months").toDouble()
							   : N.match(l.value("amount").toString()).captured(1).toLongLong();
				e.v.insert("months", num(e.n));
				e.msg = text;
			} else if (k == "gifting") {
				static const QRegularExpression N("(\\d+)");
				e.kind = "gifting";
				e.n = l.contains("count") ? (long long)l.value("count").toDouble()
							  : std::max(1LL, N.match(text).captured(1).toLongLong());
				e.v.insert("count", num(e.n));
				e.v.insert("level", l.value("level").toString());
			} else if (k == "gift") {
				e.kind = "jewels";
				e.n = (long long)l.value("jewels").toDouble();
				if (e.n > 0)
					e.v.insert("amount", num(e.n));
				QString g = text.startsWith("sent ") ? text.mid(5) : text;
				e.v.insert("gift", g);
			} else {
				continue;
			}
			emit_ev(std::move(e));
		}
	}

	void on_event(const QString &type, const QJsonObject &ev)
	{
		Ev e;
		e.platform = "twitch";
		e.name = ev.value("user_name").toString();
		e.login = ev.value("user_login").toString();
		if (type == "channel.follow") {
			e.kind = "follow";
		} else if (type == "channel.channel_points_custom_reward_redemption.add") {
			QJsonObject r = ev.value("reward").toObject();
			e.kind = "redeem";
			e.n = r.value("cost").toInteger();
			e.v.insert("reward", r.value("title").toString());
			e.v.insert("cost", num(e.n));
			e.msg = ev.value("user_input").toString();
		} else if (type == "channel.channel_points_automatic_reward_redemption.add") {
			QJsonObject r = ev.value("reward").toObject();
			QString rt = r.value("type").toString();
			QString emote = r.value("emote").toObject().value("name").toString();
			QString what = rt == "random_sub_emote_unlock"            ? "unlocked a random emote"
				       : rt == "chosen_sub_emote_unlock"          ? "unlocked an emote"
				       : rt == "chosen_modified_sub_emote_unlock" ? "unlocked a modified emote"
				       : rt == "single_message_bypass_sub_mode"   ? "chatted in sub-only mode"
				       : rt == "send_highlighted_message"         ? "highlighted a message"
										  : "";
			if (what.isEmpty())
				return;
			if (!emote.isEmpty() && what.endsWith("emote"))
				what += ": " + emote;
			e.kind = "unlock";
			e.n = r.contains("channel_points") ? r.value("channel_points").toInteger() : r.value("cost").toInteger();
			e.v.insert("what", what);
			if (e.n > 0)
				e.v.insert("cost", num(e.n));
			e.msg = ev.value("message").toObject().value("text").toString();
		} else if (type.startsWith("channel.hype_train.")) {
			QString phase = type.mid(19);
			int level = std::max(1, ev.value("level").toInt());
			QString id = ev.value("id").toString();
			if (phase == "progress" && id == hype_id && level <= hype_level)
				return; // only level-ups
			if (phase == "end") {
				hype_id.clear();
				hype_level = 0;
				QJsonObject top;
				for (auto c : ev.value("top_contributions").toArray())
					if (top.isEmpty() || c.toObject().value("total").toDouble() > top.value("total").toDouble())
						top = c.toObject();
				if (!top.isEmpty())
					e.v.insert("top", top.value("user_name").toString());
			} else {
				hype_id = id;
				hype_level = level;
			}
			e.kind = "hype";
			e.name.clear();
			e.login.clear();
			e.n = level;
			e.v.insert("status", phase == "begin" ? "started at" : phase == "progress" ? "reached" : "ended at");
			e.v.insert("level", num(level));
		} else if (type == "channel.bits.use") {
			QString t = ev.value("type").toString();
			QJsonObject p = ev.value("power_up").toObject();
			QString pt = p.value("type").toString();
			QString what = t == "custom_power_up" ? ev.value("custom_power_up").toObject().value("title").toString()
				       : t != "power_up"               ? QString()
				       : pt == "celebration"           ? "an On-screen Celebration"
				       : pt == "gigantify_an_emote"    ? "Gigantify"
				       : pt == "message_effect"        ? "a message effect"
								       : "a power-up";
			if (what.isEmpty())
				return; // cheers come over chat
			e.kind = "power";
			e.n = ev.value("bits").toInteger();
			e.v.insert("power", what);
			e.v.insert("amount", num(e.n));
			e.msg = ev.value("message").toObject().value("text").toString();
		} else if (type == "channel.charity_campaign.donate") {
			QJsonObject a = ev.value("amount").toObject();
			double n = a.value("value").toDouble() / std::pow(10.0, a.value("decimal_places").toInt());
			QString cur = a.value("currency").toString();
			QString sym = cur.isEmpty() || cur == "USD" ? "$"
				      : cur == "EUR"                ? QString::fromUtf8("\xE2\x82\xAC")
				      : cur == "GBP"                ? QString::fromUtf8("\xC2\xA3")
								    : cur + " ";
			e.kind = "charity";
			e.n = (long long)n;
			e.v.insert("amount", QLocale().toCurrencyString(n, sym));
			e.v.insert("charity", ev.value("charity_name").toString());
		} else if (type == "channel.shoutout.receive") {
			e.kind = "shoutout";
			e.name = ev.value("from_broadcaster_user_name").toString();
			e.login = ev.value("from_broadcaster_user_login").toString();
			e.n = ev.value("viewer_count").toInteger();
			e.v.insert("viewers", num(e.n));
		} else if (type == "channel.ad_break.begin") {
			e.kind = "ad";
			e.name.clear();
			e.login.clear();
			e.n = ev.value("duration_seconds").toInteger();
			e.v.insert("length", num(e.n));
			e.v.insert("auto", ev.value("is_automatic").toBool() ? "1" : "0");
		} else {
			return;
		}
		if (e.name.isEmpty() && e.kind != "hype" && e.kind != "ad")
			e.name = e.login.isEmpty() ? "Someone" : e.login;
		emit_ev(std::move(e));
	}
};

Collector::Collector() : d(std::make_shared<Impl>())
{
	d->owner = this;
}

Collector::~Collector()
{
	stop();
	d->owner = nullptr;
}

void Collector::stop()
{
	if (d->yt_listen)
		yt::unlisten(d->yt_listen);
	d->yt_listen = 0;
	d->tw = nullptr;
	d->kk = nullptr;
	d->evl = nullptr;
	d->kfl = nullptr;
	d->tl = nullptr;
	d->tw_on.clear();
	d->kk_on.clear();
}

void Collector::apply(const Cfg &c)
{
	std::weak_ptr<Impl> w = d;
	QString t = c.twitch ? ov::own_channel(c.twitch_channel, "twitch") : QString();
	QString k = c.kick ? ov::own_channel(c.kick_channel, "kick") : QString();
	auto link = [&](const QString &platform, const QString &ch) -> std::shared_ptr<ov::Link> {
		if (ch.isEmpty())
			return nullptr;
		auto l = std::make_shared<ov::Link>();
		l->on_msg = [w](const cp::Msg &m, const ov::Room &) {
			if (auto i = w.lock())
				i->on_msg(m);
		};
		ov::want(l, platform, ch);
		return l;
	};
	if (t != d->tw_on || (!t.isEmpty() && !d->tw)) {
		d->tw_on = t;
		d->tw = link("twitch", t);
	}
	if (k != d->kk_on || (!k.isEmpty() && !d->kk)) {
		d->kk_on = k;
		d->kk = link("kick", k);
	}
	if (c.twitch != (d->evl != nullptr)) {
		d->evl = nullptr;
		if (c.twitch) {
			d->evl = std::make_shared<ov::EventLink>();
			d->evl->on_event = [w](const QString &type, const QJsonObject &e) {
				if (auto i = w.lock())
					i->on_event(type, e);
			};
			ov::want_events(d->evl);
		}
	}
	if (c.youtube != (d->yt_listen != 0)) {
		if (d->yt_listen)
			yt::unlisten(d->yt_listen);
		d->yt_listen = 0;
		if (c.youtube)
			d->yt_listen = yt::listen([w](const QString &call, const QJsonObject &a) {
				if (auto i = w.lock())
					i->on_youtube(call, a);
			});
	}
	// tips from other sites: their services run only while something listens
	bool tp = c.of("tip").show || c.of("charity").show;
	if (tp != (d->tl != nullptr)) {
		d->tl = nullptr;
		if (tp) {
			d->tl = std::make_shared<tips::TipLink>();
			d->tl->on_tip = [w](const tips::Tip &t) {
				auto i = w.lock();
				if (!i)
					return;
				Ev e;
				e.kind = t.kind == "charity" ? "charity" : "tip";
				e.platform = "tips";
				e.name = t.name;
				e.msg = t.msg;
				e.test = t.test;
				e.n = std::llround(t.usd);
				e.v.insert("amount", t.amount_text);
				e.v.insert("via", tips::service_name(t.service));
				if (!t.gift.isEmpty())
					e.v.insert("gift", t.gift);
				if (!t.charity.isEmpty())
					e.v.insert("charity", t.charity);
				i->emit_ev(std::move(e));
			};
			tips::want_tips(d->tl);
		}
	}
	bool kf = c.kick && c.of("follow").show; // (pushed by sindruid.com: only while shown)
	if (kf != (d->kfl != nullptr)) {
		d->kfl = nullptr;
		if (kf) {
			d->kfl = std::make_shared<ov::KickFollowLink>();
			d->kfl->on_follow = [w](const QString &, const QString &login, const QString &name) {
				if (auto i = w.lock()) {
					Ev e;
					e.kind = "follow";
					e.platform = "kick";
					e.name = name;
					e.login = login.isEmpty() ? name.toLower() : login;
					i->emit_ev(std::move(e));
				}
			};
			ov::want_kick_follows(d->kfl);
		}
	}
}

Ev Collector::sample(const QString &kind)
{
	static const char *NAMES[] = {"PixelPanda", "moss_witch", "TurboGoose", "lunarlatte", "Crumbsworth", "velvetfox"};
	static int i = 0;
	Ev e;
	e.kind = kind;
	e.test = true;
	e.at = now_ms();
	static const QSet<QString> YT = {"superchat", "sticker", "member", "milestone", "gifting", "jewels"};
	e.platform = kind == "kicks" || kind == "host" ? "kick" : YT.contains(kind) ? "youtube" : "twitch";
	e.name = NAMES[i++ % std::size(NAMES)];
	e.login = e.name.toLower();
	auto n = [&e](const char *var, long long v) {
		e.n = v;
		e.v.insert(var, num(v));
	};
	if (kind == "sub") {
		e.v.insert("tier", "Tier 1");
	} else if (kind == "resub") {
		n("months", 14);
		e.msg = "still here, still lurking";
	} else if (kind == "gift") {
		e.n = 1;
		e.v.insert("recipient", "quietcarrot");
	} else if (kind == "bomb") {
		n("count", 20);
		e.recipients = {"quietcarrot", "Olliebean", "frostbyte_", "nyxie"};
	} else if (kind == "raid" || kind == "host") {
		n("viewers", 240);
	} else if (kind == "bits") {
		n("amount", 500);
		e.msg = "that clutch was unreal";
	} else if (kind == "kicks") {
		n("amount", 100);
		e.v.insert("gift", "Rage Quit");
	} else if (kind == "redeem") {
		n("cost", 5000);
		e.v.insert("reward", "Hydrate!");
	} else if (kind == "unlock") {
		n("cost", 2000);
		e.v.insert("what", "unlocked a random emote");
	} else if (kind == "hype") {
		e.name.clear();
		e.login.clear();
		n("level", 3);
		e.v.insert("status", "reached");
	} else if (kind == "power") {
		n("amount", 300);
		e.v.insert("power", "Gigantify");
	} else if (kind == "charity") {
		e.n = 25;
		e.v.insert("amount", "$25.00");
		e.v.insert("charity", "Direct Relief");
	} else if (kind == "shoutout") {
		n("viewers", 1200);
	} else if (kind == "streak") {
		n("months", 10);
		e.msg = "10 in a row!";
	} else if (kind == "first") {
		e.msg = "hi! found you from the raid";
	} else if (kind == "ad") {
		e.name.clear();
		e.login.clear();
		n("length", 90);
		e.v.insert("auto", "1");
	} else if (kind == "tip") {
		e.platform = "tips";
		e.n = 5;
		e.v.insert("amount", "$5.00");
		e.v.insert("via", "Ko-fi");
		e.msg = "coffee's on me";
	} else if (kind == "superchat" || kind == "sticker") {
		e.n = 10;
		e.v.insert("amount", "$10.00");
		if (kind == "superchat")
			e.msg = "love the stream, keep it up!";
	} else if (kind == "member") {
		e.v.insert("level", "Member");
	} else if (kind == "milestone") {
		n("months", 6);
		e.msg = "half a year already";
	} else if (kind == "gifting") {
		n("count", 5);
	} else if (kind == "jewels") {
		n("amount", 50);
		e.v.insert("gift", "Rose");
	}
	return e;
}

} // namespace act
