// Sintools Chat's messages, drawn (see chat-paint.hpp). The paper and ink chips are the old
// sources/chat/ page's; the custom look is the old OBSPETS Chat page's (chat.css), turned from CSS
// into pixels.
#include "chat-paint.hpp"
#include "images.hpp"
#include "util.hpp"

#include <QDateTime>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace ov {

namespace {

const QRegularExpression SPACES("(\\s+)");
const QRegularExpression LINK(R"((?:https?://|www\.)\S+|\b[\w-]+\.(?:com|net|org|tv|gg|io|ly|me|co|xyz|ru|de|uk|app|dev|link|shop|live)\b(?:/\S*)?)",
			      QRegularExpression::CaseInsensitiveOption);
const QColor STRIKE(0xe0, 0x48, 0x3c);

QString escape_re(const QString &s)
{
	return QRegularExpression::escape(s);
}

// ------------------------------------------------------------------ the theme's colors and sizes

struct Theme {
	bool chips = false, ink = false;
	qreal S = 22;
	QColor chip, text, sub, red, mention, role;
	QColor outline_c;
	qreal outline = 0;
	bool shadow = false;
	QString bg; // custom: none | box | panel
	QColor bg_c;
	qreal radius = 0, pad = 0;
	bool light_text = true; // (custom) light text: names kept light
	QFont body, act, name, small, pill;
	qreal lineH = 0;
	qreal padT = 0, padX = 0, padB = 0; // the message box's insides
	int margin = 0;                      // around the box, in the picture (shadow, outline, marks)
	int side = 16;                       // between the source's edge and the box

	Theme(const ChatLook &L)
	{
		S = L.size;
		chips = !L.custom();
		ink = L.ink();
		mention = kit::obs_color(L.mention_color, false);
		if (chips) {
			chip = ink ? QColor(18, 15, 15, 214) : QColor(0xec, 0xe4, 0xd6);
			text = ink ? QColor(0xec, 0xe4, 0xd6) : QColor(0x16, 0x13, 0x14);
			sub = ink ? QColor(0xa9, 0x9f, 0x97) : QColor(0x5a, 0x51, 0x4c);
			red = ink ? QColor(0xd2, 0x48, 0x3c) : QColor(0xa8, 0x26, 0x1e);
			role = red;
			light_text = ink;
			body = kit::font(kit::UI, S, QFont::DemiBold);
			act = kit::font(kit::UI, S, QFont::DemiBold, true);
			name = kit::font(kit::BRUSH, 1.22 * S);
			lineH = std::round(1.32 * S);
			padT = .3 * S;
			padX = .7 * S;
			padB = .36 * S;
			margin = 14; // the chip's shadow (0 2px 10px)
			side = 16;
		} else {
			text = kit::obs_color(L.text_color, false);
			sub = text;
			red = STRIKE;
			role = kit::obs_color(L.role_color, false);
			outline = L.outline;
			outline_c = kit::obs_color(L.outline_color, false);
			shadow = L.shadow;
			bg = QString::fromStdString(L.bg);
			bg_c = kit::obs_color(L.bg_color);
			radius = L.radius;
			pad = L.padding;
			light_text = (0.2126 * text.redF() + 0.7152 * text.greenF() + 0.0722 * text.blueF()) > 0.5; // (light_text())
			QStringList fam = {QString::fromStdString(L.font), "Segoe UI", "Arial"};
			int w = L.bold ? QFont::Bold : QFont::DemiBold;
			body = kit::font(fam, S, w, L.italic);
			act = kit::font(fam, S, w, true);
			name = body;
			lineH = std::round(1.35 * S);
			if (bg == "box") {
				padT = padB = pad * .55;
				padX = pad;
			}
			margin = (int)std::ceil(outline) + (shadow ? 12 : 2) + (L.roles && bg != "box" ? 8 : 0);
			side = 14;
		}
		small = body;
		small.setPixelSize(std::max(6, (int)std::lround(.7 * S)));
		small.setItalic(false);
		pill = kit::font(chips ? kit::UI : QStringList{body.family(), "Segoe UI"}, .62 * S, QFont::Bold);
	}
};

bool light_text(const ChatLook &L)
{
	QColor t = kit::obs_color(L.text_color, false);
	return (0.2126 * t.redF() + 0.7152 * t.greenF() + 0.0722 * t.blueF()) > 0.5;
}

// A chatter's color, kept readable on what it's drawn on
QColor readable(const QColor &in, const Theme &T)
{
	float h = in.hslHueF(), s = in.hslSaturationF(), l = in.lightnessF();
	if (h < 0)
		h = 0;
	if (T.chips) {
		float L = T.ink ? std::max(l, .7f) : std::min(l, .36f);
		return QColor::fromHslF(h, std::min(s, .8f), L);
	}
	return QColor::fromHslF(h, s, T.light_text ? std::max(l, .62f) : std::min(l, .4f));
}

QColor name_color(const ChatParts &p, const ChatLook &L, const Theme &T)
{
	if (T.chips && p.host)
		return T.red;
	if (L.name_colors == "one")
		return kit::obs_color(L.name_color, false);
	QColor c(p.color);
	if (!p.color.startsWith('#') || !c.isValid())
		return T.chips ? T.text : kit::obs_color(L.name_color, false);
	return L.readable ? readable(c, T) : c;
}

int emote_h(const ChatLook &L, bool big)
{
	int h = (int)std::lround(1.6 * L.size * L.emote_scale / 100.0);
	return big ? 2 * h : h;
}
int badge_h(const ChatLook &L)
{
	return (int)std::lround(L.custom() ? 1.05 * L.size : .95 * L.size);
}

} // namespace

// ------------------------------------------------------------------ messages -> parts

QString ChatParts::plain(int max_chars) const
{
	QString out;
	int left = max_chars > 0 ? max_chars : INT32_MAX;
	for (auto &p : parts) {
		if (left <= 0)
			break;
		if (!p.emote.isEmpty()) {
			if (left < 2) {
				out += " …";
				left = 0;
				break;
			}
			out += p.text;
			left -= 2;
			continue;
		}
		QString t = p.text;
		t.replace(QRegularExpression("\\s+"), " ");
		if (t.size() > left) {
			out += t.left(std::max(0, left - 1)) + "…";
			left = 0;
		} else {
			out += t;
			left -= (int)t.size();
		}
	}
	return out.trimmed();
}

void Mine::set(const QStringList &l)
{
	logins.clear();
	QStringList alt;
	for (const QString &x : l)
		if (!x.isEmpty() && !logins.contains(x.toLower())) {
			logins.push_back(x.toLower());
			alt.push_back(escape_re(x.toLower()));
		}
	mention = alt.isEmpty() ? QRegularExpression()
				: QRegularExpression("(?<![\\w])@?(?:" + alt.join('|') + ")(?![\\w])",
						     QRegularExpression::CaseInsensitiveOption);
}

namespace {
QSet<QString> name_set(const std::string &list)
{
	QSet<QString> out;
	for (const QString &u : QString::fromStdString(list).toLower().split(',', Qt::SkipEmptyParts)) {
		QString t = u.trimmed();
		if (t.startsWith('@'))
			t.remove(0, 1);
		if (!t.isEmpty())
			out.insert(t);
	}
	return out;
}
} // namespace

bool Filter::hides(const QString &platform, const QString &login, const QString &name) const
{
	QString n = name.toLower();
	if (n.startsWith('@'))
		n.remove(0, 1);
	const QSet<QString> &pf = platform == QLatin1String("kick")      ? hide_kick
				 : platform == QLatin1String("youtube") ? hide_youtube
									: hide_twitch;
	for (const QSet<QString> *s : {&hide_users, &pf})
		if (s->contains(login) || (!n.isEmpty() && s->contains(n)))
			return true;
	return false;
}

void Filter::set(const ChatLook &L)
{
	hide_users = name_set(L.hide_users);
	hide_twitch = name_set(L.hide_twitch);
	hide_kick = name_set(L.hide_kick);
	hide_youtube = name_set(L.hide_youtube);
	QStringList w;
	for (const QString &x : QString::fromStdString(L.words).split(',', Qt::SkipEmptyParts))
		if (!x.trimmed().isEmpty())
			w.push_back(escape_re(x.trimmed()));
	words = w.isEmpty() ? QRegularExpression()
			    : QRegularExpression("(?<![\\p{L}\\p{N}_])(?:" + w.join('|') + ")(?![\\p{L}\\p{N}_])",
						 QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
	mask = L.words_mode == "mask";
}

std::optional<ChatParts> chat_parts(const cp::Msg &m, const Room &room, const ChatLook &L, const Filter &f, const Mine &mine)
{
	ChatParts p;
	p.platform = m.platform;
	p.room = m.tag("room-id").isEmpty() ? room.room_id : m.tag("room-id");
	QString text = m.text;
	if (text.startsWith("\x01" "ACTION ") && text.endsWith('\x01')) {
		text = text.mid(8, text.size() - 9);
		p.action = true;
	}
	p.login = (m.tag("login").isEmpty() ? m.nick : m.tag("login")).toLower();
	p.name = m.tag("display-name").isEmpty() ? m.nick : m.tag("display-name");
	if (f.hides(m.platform, p.login, p.name))
		return std::nullopt;
	if (L.hide_commands && text.startsWith('!'))
		return std::nullopt;
	if (L.hide_links && LINK.match(text).hasMatch())
		return std::nullopt;
	if (!f.mask && f.words.isValid() && !f.words.pattern().isEmpty() && f.words.match(text).hasMatch())
		return std::nullopt;

	const QString badges = m.tag("badges");
	QSet<QString> sets; // (the badges' set names: "moderator", "subscriber" ...)
	for (const QString &b : badges.split(',', Qt::SkipEmptyParts))
		sets.insert(b.section('/', 0, 0));
	auto has_badge = [&](const char *b) { return sets.contains(QLatin1String(b)); };
	p.host = has_badge("broadcaster");
	p.mod = has_badge("moderator");
	p.vip = has_badge("vip");
	p.sub = has_badge("subscriber") || has_badge("founder");
	p.color = m.tag("color");
	p.id = m.tag("id");
	p.user = m.tag("user-id");
	bool ok = false;
	p.ts = m.tag("tmi-sent-ts").toLongLong(&ok);
	if (!ok)
		p.ts = QDateTime::currentMSecsSinceEpoch();
	p.highlight = L.highlights && m.tag("msg-id") == "highlighted-message";
	p.first = L.first && m.tag("first-msg") == "1";
	if (p.first)
		p.tags.push_back("first chat");
	if (!m.tag("yt-tag").isEmpty())
		p.tags.push_back(m.tag("yt-tag"));
	// stream activity (engine_activity): its label, and it stands out like a highlight
	if (!m.tag("act-tag").isEmpty()) {
		p.tags.push_back(m.tag("act-tag"));
		p.highlight = true;
	}
	p.want_pronoun = L.pronouns && (m.platform == "twitch" || m.platform.isEmpty());

	// badges: Twitch's pictures (with a sign-in), Kick's own
	if (L.badges) {
		if (m.kick()) {
			for (const QString &b : badges.split(',', Qt::SkipEmptyParts)) {
				QString type = b.section('/', 0, 0), n = b.section('/', 1);
				if (type == "subscriber" && room.kick && !room.kick->sub_badges.isEmpty()) {
					int months = std::max(1, n.toInt());
					const cp::KickInfo::SubBadge *sb = &room.kick->sub_badges.back();
					for (auto &x : room.kick->sub_badges)
						if (x.months <= months) {
							sb = &x;
							break;
						}
					if (!sb->url.isEmpty()) {
						p.badges.push_back(sb->url);
						continue;
					}
				}
				QByteArray svg = cp::kick::badge_svg(type);
				if (!svg.isEmpty())
					p.badges.push_back("svg:" + QString::fromUtf8(svg));
			}
			for (auto &b : m.kick_badges)
				if (!b.url.isEmpty())
					p.badges.push_back(b.url);
		} else if (m.platform != "youtube") {
			QString list = !m.tag("source-badges").isEmpty() ? m.tag("source-badges") : badges;
			for (const QString &b : list.split(',', Qt::SkipEmptyParts)) {
				QString url = room.badges.value(b);
				if (!url.isEmpty())
					p.badges.push_back(url);
			}
		}
	}

	// who it replies to (Twitch puts "@them " at the start of the text too)
	if (!m.tag("reply-parent-display-name").isEmpty() && L.replies) {
		p.reply_name = m.tag("reply-parent-display-name");
		p.reply_body = m.tag("reply-parent-msg-body");
		QString at = "@" + (m.tag("reply-parent-user-login").isEmpty() ? p.reply_name : m.tag("reply-parent-user-login"));
		if (text.startsWith(at + " ", Qt::CaseInsensitive))
			text = text.mid(at.size() + 1);
	}

	// emotes: Twitch's and Kick's own (the emotes tag), then whole words that are 7TV, BTTV or FFZ codes
	const bool light = L.theme == "paper" || (L.custom() && !light_text(L));
	bool only_emotes = true, any = false;
	auto extra = [&](const QString &w) -> QString {
		if (L.emotes_7tv)
			if (auto i = room.stv.constFind(w); i != room.stv.constEnd())
				return *i;
		if (L.emotes_bttv)
			if (auto i = room.bttv.constFind(w); i != room.bttv.constEnd())
				return *i;
		if (L.emotes_ffz)
			if (auto i = room.ffz.constFind(w); i != room.ffz.constEnd())
				return *i;
		return {};
	};
	for (const cp::Part &part : cp::split_emotes(text, m.tag("emotes"), true, 2)) {
		if (!part.emote.isEmpty()) {
			QString url = part.emote;
			if (light)
				url.replace("/dark/", "/light/");
			p.parts.push_back({part.text, url});
			any = true;
			continue;
		}
		QString buf;
		int at = 0;
		auto word = [&](const QString &w) {
			QString url = w.isEmpty() ? QString() : extra(w);
			if (url.isEmpty()) {
				if (!w.trimmed().isEmpty())
					only_emotes = false;
				buf += w;
				return;
			}
			if (!buf.isEmpty())
				p.parts.push_back({buf, {}});
			buf.clear();
			p.parts.push_back({w, url});
			any = true;
		};
		for (auto it = SPACES.globalMatch(part.text); it.hasNext();) {
			auto mm = it.next();
			word(part.text.mid(at, mm.capturedStart() - at));
			buf += mm.captured();
			at = mm.capturedEnd();
		}
		word(part.text.mid(at));
		if (!buf.isEmpty())
			p.parts.push_back({buf, {}});
	}
	// masked words: stars, as many as the word's letters
	if (f.mask && f.words.isValid() && !f.words.pattern().isEmpty())
		for (auto &part : p.parts) {
			if (!part.emote.isEmpty())
				continue;
			QString out;
			int last = 0;
			for (auto it = f.words.globalMatch(part.text); it.hasNext();) {
				auto mm = it.next();
				out += part.text.mid(last, mm.capturedStart() - last) + QString(std::max(3, (int)mm.capturedLength()), '*');
				last = mm.capturedEnd();
			}
			part.text = out + part.text.mid(last);
		}
	p.big = L.big_emotes && any && only_emotes;
	p.mention = L.mentions && mine.mention.isValid() && !mine.mention.pattern().isEmpty() && !mine.logins.contains(p.login) &&
		    mine.mention.match(text).hasMatch();
	return p;
}

bool chat_ready(const ChatParts &p, const ChatLook &L)
{
	bool ready = true;
	int eh = emote_h(L, p.big), bh = badge_h(L);
	for (auto &part : p.parts)
		if (!part.emote.isEmpty() && !cp::images::find(part.emote, eh, 1.0))
			ready = false;
	for (auto &b : p.badges)
		if (!cp::images::find(b, bh, 1.0))
			ready = false;
	if (p.want_pronoun && !pronouns_of(p.login))
		ready = false;
	return ready;
}

int chat_side(const ChatLook &L)
{
	return L.custom() ? 14 : 16;
}
int chat_gap(const ChatLook &L)
{
	return L.custom() ? L.gap : 8;
}
int chat_edge(const ChatLook &L)
{
	return L.custom() ? 10 : 12;
}

QImage panel_tile(const ChatLook &L, int &corner)
{
	corner = std::max(1, L.radius);
	int n = 2 * corner + 2;
	QImage img = kit::blank(n, n);
	QPainter g(&img);
	g.setRenderHint(QPainter::Antialiasing);
	g.fillPath(kit::rrect(QRectF(0, 0, n, n), L.radius), kit::obs_color(L.bg_color));
	return img;
}

// ------------------------------------------------------------------ drawing one

std::shared_ptr<ChatLine> paint_chat(const ChatParts &p, const ChatLook &L, int width, const PaintOpts &o)
{
	const Theme T(L);
	const qreal S = T.S;
	const QColor ncol = name_color(p, L, T);
	const bool redact = p.redacted;
	const bool box = T.chips || T.bg == "box";
	const bool tint = (p.mention || p.highlight);
	const qreal tintX = !box && tint ? .35 * S : 0; // (custom without a box: the tint's own padding)
	qreal maxw = std::max<qreal>(40, width - 2 * T.side - 2 * T.padX - 2 * tintX);
	if (o.one_line)
		maxw = 1e9;
	const int eh = emote_h(L, p.big), bh = badge_h(L);

	QFontMetricsF fb(T.body), fa(T.act), fn(T.name), fp(T.pill), fs(T.small);
	const QFont &bf = p.action ? T.act : T.body;
	const QFontMetricsF &bm = p.action ? fa : fb;
	QColor body_col = p.action ? (L.me_color ? ncol : T.sub) : T.text;

	// ---- pieces
	struct Tok {
		enum K { Text, Space, Img, Pill, Break } k;
		QString s;
		const QFont *f = nullptr;
		QColor col;
		qreal w = 0;
		qreal h = 0;  // Img and Pill: how tall
		qreal ext = 0; // Img: how much of the row it takes (CSS margins)
		const cp::Img *img = nullptr;
		QString key;
		bool body = false; // the message itself (crossed out, or a bar when redacted)
		QColor bg;
		qreal gap = 0; // Img: space before it
	};
	std::vector<Tok> toks;
	auto add_text = [&](const QString &s, const QFont &f, const QFontMetricsF &fm, const QColor &col, bool body) {
		int at = 0;
		for (auto it = SPACES.globalMatch(s); it.hasNext();) {
			auto mm = it.next();
			if (mm.capturedStart() > at) {
				QString w = s.mid(at, mm.capturedStart() - at);
				toks.push_back({Tok::Text, w, &f, col, fm.horizontalAdvance(w)});
				toks.back().body = body;
			}
			QString sp = mm.captured();
			sp.replace(QRegularExpression("\\s"), " ");
			toks.push_back({Tok::Space, sp, &f, col, fm.horizontalAdvance(sp)});
			toks.back().body = body;
			at = mm.capturedEnd();
		}
		if (at < s.size()) {
			QString w = s.mid(at);
			toks.push_back({Tok::Text, w, &f, col, fm.horizontalAdvance(w)});
			toks.back().body = body;
		}
	};
	auto add_img = [&](const QString &url, int h, qreal gap_l, qreal gap_r, qreal ext, bool body, const QString &alt) {
		const cp::Img *img = cp::images::find(url, h, 1.0);
		if (!img || img->failed || img->frames.isEmpty()) {
			if (!alt.isEmpty())
				add_text(alt, bf, bm, body_col, body);
			return;
		}
		Tok t{Tok::Img, alt, &bf, body_col, img->size().width() + gap_l + gap_r};
		t.h = img->size().height();
		t.ext = ext;
		t.img = img;
		t.key = url + "@" + QString::number(h);
		t.body = body;
		t.gap = gap_l;
		toks.push_back(t);
	};

	// head: badges, labels, pronouns, the name, a colon
	if (!o.no_head_extras) {
		for (auto &b : p.badges)
			add_img(b, bh, 0, .25 * S, bh, false, {});
		for (auto &tg : p.tags) {
			QString s = tg.toUpper();
			Tok t{Tok::Pill, s, &T.pill, QColor(17, 17, 17), fp.horizontalAdvance(s) + .9 * .62 * S + .45 * S};
			t.h = std::round(fp.height() + .2 * .62 * S);
			t.bg = T.mention;
			toks.push_back(t);
		}
		if (p.want_pronoun)
			if (auto pr = pronouns_of(p.login); pr && !pr->isEmpty()) {
				Tok t{Tok::Pill, *pr, &T.pill, T.text, fp.horizontalAdvance(*pr) + .9 * .62 * S + .4 * S};
				t.h = std::round(fp.height() + .16 * .62 * S);
				t.bg = T.light_text ? QColor(255, 255, 255, 41) : QColor(0, 0, 0, 26);
				toks.push_back(t);
			}
	}
	if (!p.name.isEmpty()) { // (stream activity nobody did has none: a hype train, an ad break)
		toks.push_back({Tok::Text, p.name, &T.name, ncol, fn.horizontalAdvance(p.name)});
		if (L.colon && !p.action)
			toks.push_back({Tok::Text, ":", &T.name, ncol, fn.horizontalAdvance(":")});
		if (L.name_line && !o.one_line)
			toks.push_back({Tok::Break});
		else
			toks.push_back({Tok::Space, " ", &T.name, ncol, T.chips ? .4 * 1.22 * S : .35 * S});
	}

	// the message
	int left = o.max_chars > 0 ? o.max_chars : INT32_MAX;
	for (auto &part : p.parts) {
		if (left <= 0)
			break;
		if (!part.emote.isEmpty()) {
			if (left < 2) {
				add_text(" …", bf, bm, body_col, true);
				left = 0;
				break;
			}
			left -= 2;
			qreal g = p.big ? .08 * S : .06 * S;
			add_img(part.emote, eh, g, g, p.big ? eh + .1 * S : eh - .5 * S, true, part.text);
			continue;
		}
		QString t = part.text;
		if ((int)t.size() > left) {
			t = t.left(std::max(0, left - 1)) + "…";
			left = 0;
		} else {
			left -= (int)t.size();
		}
		add_text(t, bf, bm, body_col, true);
	}

	// ---- rows (CSS: inline, wrapping at spaces, overflow-wrap: anywhere)
	struct Placed {
		const Tok *t;
		QString s; // (a piece of t when a word is broken)
		qreal x, w;
		int row;
	};
	std::vector<Placed> placed;
	std::vector<qreal> row_w(1, 0);
	int row = 0;
	qreal x = 0;
	auto newline = [&] {
		row++;
		row_w.push_back(0);
		x = 0;
	};
	auto put = [&](const Tok &t, const QString &s, qreal w) {
		placed.push_back({&t, s, x, w, row});
		x += w;
		row_w[row] = std::max(row_w[row], x);
	};
	for (const Tok &t : toks) {
		if (t.k == Tok::Break) {
			newline();
			continue;
		}
		if (t.k == Tok::Space) {
			if (x > 0)
				x += t.w; // (a space that ends a row hangs past it)
			continue;
		}
		if (x > 0 && x + t.w > maxw)
			newline();
		if (t.k == Tok::Text && t.w > maxw) { // too long for any row: broken anywhere
			QFontMetricsF fm(*t.f);
			QString cur;
			qreal cw0 = 0;
			for (int i = 0; i < t.s.size();) {
				int n = t.s[i].isHighSurrogate() && i + 1 < t.s.size() ? 2 : 1;
				QString c = t.s.mid(i, n);
				qreal nw = fm.horizontalAdvance(cur + c);
				if (x + nw > maxw && !cur.isEmpty()) {
					put(t, cur, cw0);
					newline();
					cur.clear();
					nw = fm.horizontalAdvance(c);
				}
				cur += c;
				cw0 = nw;
				i += n;
			}
			if (!cur.isEmpty())
				put(t, cur, cw0);
			continue;
		}
		put(t, t.s, t.w);
	}
	const int rows = row + 1;

	// each row's height: the line height, or more for a big emote
	std::vector<qreal> rh(rows, T.lineH);
	for (auto &pl : placed)
		if (pl.t->k == Tok::Img)
			rh[pl.row] = std::max(rh[pl.row], std::round(pl.t->ext));
	const bool reply = !p.reply_name.isEmpty() && !o.no_reply && !o.one_line;
	const qreal replyH = reply ? std::round(1.35 * .7 * S) : 0;
	qreal textH = replyH;
	for (qreal h : rh)
		textH += h;
	qreal textW = 0;
	for (qreal w : row_w)
		textW = std::max(textW, w);
	QString reply_text;
	if (reply) {
		reply_text = fs.elidedText(QString::fromUtf8("↪ @") + p.reply_name + ": " + p.reply_body, Qt::ElideRight,
					   std::max<qreal>(maxw, textW));
		textW = std::max(textW, std::min<qreal>(maxw, fs.horizontalAdvance(reply_text)));
	}
	textW = std::max<qreal>(textW, 1);

	// ---- the picture
	auto out = std::make_shared<ChatLine>();
	const int MG = T.margin;
	out->bw = (int)std::ceil(textW + 2 * T.padX + 2 * tintX);
	out->bh = (int)std::ceil(textH + T.padT + T.padB);
	out->ox = MG;
	out->oy = MG;
	out->img = kit::blank(out->bw + 2 * MG, out->bh + 2 * MG);
	const QRectF boxr(MG, MG, out->bw, out->bh);
	const bool right = L.align == "right" && !o.one_line;

	QPainter g(&out->img);
	g.setRenderHint(QPainter::Antialiasing);
	g.setRenderHint(QPainter::TextAntialiasing);
	g.setRenderHint(QPainter::SmoothPixmapTransform);

	// the box, its tint and its role mark
	QColor soft = T.mention;
	soft.setAlphaF(T.chips ? .2 : .24);
	QColor hl(145, 70, 255, T.chips ? 64 : 77);
	auto tint_fill = [&](const QPainterPath &path) {
		if (!tint)
			return;
		QLinearGradient lg(boxr.topLeft(), boxr.topRight());
		QColor c = p.mention ? soft : hl, clear = c;
		clear.setAlpha(0);
		lg.setColorAt(right ? 1 : 0, c);
		lg.setColorAt(right ? .08 : .92, clear);
		lg.setColorAt(right ? 0 : 1, clear);
		g.fillPath(path, lg);
	};
	if (T.chips) {
		QPainterPath path = kit::rrect(boxr, 2, 6, 3, 5);
		g.drawImage(0, 0, kit::shadow(path, out->img.size(), QPointF(0, 2), 10, QColor(0, 0, 0, 82)));
		g.fillPath(path, T.chip);
		g.save();
		g.setClipPath(path);
		g.fillRect(boxr, QBrush(kit::grain()));
		g.restore();
		tint_fill(path);
		if (p.role() && L.roles) // a short vermilion brush tick: the broadcaster, mods and VIPs
			g.fillPath(kit::rrect(QRectF(right ? MG + out->bw - 2 : MG - 2, MG + out->bh * .22, 4, out->bh * .56), 2, 1, 3, 1),
				   T.red);
	} else {
		QPainterPath path = kit::rrect(boxr, T.radius);
		if (T.bg == "box")
			g.fillPath(path, T.bg_c);
		tint_fill(path);
		if (p.role() && L.roles) {
			if (T.bg == "box") {
				QRectF bar = right ? QRectF(boxr.right() - 4, boxr.top(), 4, boxr.height())
						   : QRectF(boxr.left(), boxr.top(), 4, boxr.height());
				g.save();
				g.setClipPath(path);
				g.fillRect(bar, T.role);
				g.restore();
			} else {
				QRectF bar(right ? boxr.right() + 4 : boxr.left() - 7, boxr.top() + .3 * S, 3,
					   std::max<qreal>(2, boxr.height() - .6 * S));
				g.fillPath(kit::rrect(bar, 1.5), T.role);
			}
		}
	}

	// the text (custom with an outline or a shadow: on a layer of its own first)
	const bool layer = !T.chips && (T.outline > 0 || T.shadow);
	QImage text_img;
	QPainter *tp = &g;
	QPainter lp;
	if (layer) {
		text_img = kit::blank(out->img.width(), out->img.height());
		lp.begin(&text_img);
		lp.setRenderHint(QPainter::Antialiasing);
		lp.setRenderHint(QPainter::TextAntialiasing);
		lp.setRenderHint(QPainter::SmoothPixmapTransform);
		tp = &lp;
	}
	const qreal x0 = MG + T.padX + tintX, y0 = MG + T.padT;
	auto row_x = [&](int r) { return right ? x0 + (textW - row_w[r]) : x0; };
	std::vector<qreal> row_top(rows);
	{
		qreal y = y0 + replyH;
		for (int r = 0; r < rows; r++) {
			row_top[r] = y;
			y += rh[r];
		}
	}
	auto draw_text = [&](QPainter &pp, const QString &s, const QFont &f, const QColor &col, QPointF at) {
		if (T.outline > 0 && layer) {
			QPainterPath tpath;
			tpath.addText(at, f, s);
			QPen pen(T.outline_c, 2 * T.outline, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
			pp.strokePath(tpath, pen);
			pp.fillPath(tpath, col);
			return;
		}
		pp.setFont(f);
		pp.setPen(col);
		pp.drawText(at, s);
	};
	if (reply) {
		QColor rc = T.text;
		rc.setAlphaF(.7f);
		draw_text(*tp, reply_text, T.small, rc,
			  QPointF(right ? x0 + textW - fs.horizontalAdvance(reply_text) : x0, y0 + (replyH - fs.height()) / 2 + fs.ascent()));
	}
	// each row's message part, for the strike and the bar
	std::vector<qreal> body_x0(rows, 1e9), body_x1(rows, -1e9);
	for (auto &pl : placed) {
		const Tok &t = *pl.t;
		qreal top = row_top[pl.row], h = rh[pl.row];
		qreal px = row_x(pl.row) + pl.x;
		const QFontMetricsF fm(*t.f);
		qreal base = top + (h - (fm.ascent() + fm.descent())) / 2 + fm.ascent();
		if (t.body) {
			body_x0[pl.row] = std::min(body_x0[pl.row], px);
			body_x1[pl.row] = std::max(body_x1[pl.row], px + pl.w);
		}
		if (t.body && redact)
			continue;
		if (t.k == Tok::Img) {
			const cp::Img &img = *t.img;
			QSize sz = img.size();
			int ex = (int)std::lround(px + t.gap), ey = (int)std::lround(top + (h - sz.height()) / 2);
			if (img.loop_ms > 0 && img.frames.size() > 1)
				out->pieces.push_back({ex, ey, sz.width(), sz.height(), anim_of(t.key, img)});
			else
				tp->drawImage(QRectF(ex, ey, sz.width(), sz.height()), img.frames[0]);
			continue;
		}
		if (t.k == Tok::Pill) {
			QFontMetricsF pm(*t.f);
			qreal ph = t.h, pw = t.w - .45 * S;
			QRectF pr(px, top + (h - ph) / 2 - .08 * S, pw, ph);
			tp->setPen(Qt::NoPen);
			tp->setBrush(t.bg);
			tp->drawRoundedRect(pr, ph * .4, ph * .4);
			tp->setFont(*t.f);
			tp->setPen(t.col);
			tp->drawText(QPointF(pr.left() + .45 * .62 * S, pr.top() + (ph - (pm.ascent() + pm.descent())) / 2 + pm.ascent()), pl.s);
			continue;
		}
		draw_text(*tp, pl.s, *t.f, t.col, QPointF(px, base));
	}
	// Auto mod's, hidden: the message is one bar per row
	if (redact)
		for (int r = 0; r < rows; r++) {
			if (body_x1[r] < body_x0[r]) {
				if (r == rows - 1 && row_w[r] > 0) { // (a message with nothing left: a short bar after the name)
					body_x0[r] = row_x(r) + row_w[r] + .35 * S;
					body_x1[r] = body_x0[r] + 3 * S;
				} else {
					continue;
				}
			}
			qreal bh2 = std::round(.55 * S), cy = row_top[r] + rh[r] / 2;
			QColor c = T.text;
			c.setAlphaF(.35f);
			tp->setPen(Qt::NoPen);
			tp->setBrush(c);
			tp->drawRoundedRect(QRectF(body_x0[r], cy - bh2 / 2, std::max<qreal>(3 * S, body_x1[r] - body_x0[r]), bh2), bh2 / 2,
					    bh2 / 2);
		}
	if (layer) {
		lp.end();
		if (T.shadow) {
			g.drawImage(0, 0, kit::shadow_of(text_img, QPointF(0, 0), 10, QColor(0, 0, 0, 140)));
			g.drawImage(0, 0, kit::shadow_of(text_img, QPointF(0, 2), 3, QColor(0, 0, 0, 217)));
		}
		g.drawImage(0, 0, text_img);
	}
	// Auto mod deleted it: a line through the message (not the name)
	if (p.struck && !redact)
		for (int r = 0; r < rows; r++) {
			if (body_x1[r] < body_x0[r])
				continue;
			qreal th = std::max<qreal>(2, std::round(.12 * S)), cy = row_top[r] + rh[r] / 2 - th / 2;
			g.fillRect(QRectF(body_x0[r], cy, body_x1[r] - body_x0[r], th), STRIKE);
		}
	g.end();
	return out;
}

} // namespace ov
