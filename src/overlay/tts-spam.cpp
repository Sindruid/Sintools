#include "tts-spam.hpp"

#include <QChar>
#include <QStringList>

#include <algorithm>
#include <cstring>

#include <string>
#include <vector>

namespace st::spam {
namespace {

bool is_digit(char32_t c)
{
	return QChar::isDigit(c);
}

// The same `p` code points again at i + p, i + 2p...: how many times in a row (1 = no repeat)
size_t runs(const std::u32string &s, size_t i, size_t p)
{
	size_t n = 1;
	while (i + (n + 1) * p <= s.size() && s.compare(i + n * p, p, s, i, p) == 0)
		n++;
	return n;
}

std::u32string shorten_chars(const std::u32string &s, size_t keep)
{
	std::u32string o;
	size_t i = 0;
	while (i < s.size()) {
		bool cut = false;
		for (size_t p = 1; p <= 6 && i + p <= s.size(); p++) {
			std::u32string chunk = s.substr(i, p);
			bool plain = true; // (no spaces or digits: "1000000" and "a a a" are left to the word pass)
			for (char32_t c : chunk)
				if (QChar::isSpace(c) || is_digit(c))
					plain = false;
			if (!plain)
				continue;
			size_t n = runs(s, i, p);
			if (n > keep) {
				for (size_t k = 0; k < keep; k++)
					o += chunk;
				i += n * p;
				cut = true;
				break;
			}
		}
		if (!cut)
			o += s[i++];
	}
	return o;
}

// a word as compared: lowercase, without the punctuation around it ("LOL!" = "lol")
QString word_key(const QString &w)
{
	QString k;
	for (QChar c : w)
		if (c.isLetterOrNumber() || c.isSurrogate() || c.category() == QChar::Symbol_Other)
			k += c.toLower();
	return k.isEmpty() ? w : k;
}

QStringList shorten_words(const QStringList &w, int keep)
{
	QStringList keys;
	for (const QString &x : w)
		keys << word_key(x);
	QStringList o;
	int i = 0, n = (int)w.size();
	while (i < n) {
		bool cut = false;
		for (int p = 1; p <= 4 && i + p <= n; p++) {
			int times = 1;
			while (i + (times + 1) * p <= n) {
				bool same = true;
				for (int k = 0; k < p && same; k++)
					same = keys[i + times * p + k] == keys[i + k];
				if (!same)
					break;
				times++;
			}
			if (times > keep) {
				for (int t = 0; t < keep; t++)
					for (int k = 0; k < p; k++)
						o << w[i + t * p + k];
				i += times * p;
				cut = true;
				break;
			}
		}
		if (!cut)
			o << w[i++];
	}
	return o;
}

} // namespace

QString shorten(const QString &text, int keep)
{
	keep = std::max(1, keep);
	std::u32string s = text.toStdU32String();
	QString c = QString::fromStdU32String(shorten_chars(s, (size_t)keep));
	return shorten_words(c.split(' ', Qt::SkipEmptyParts), keep).join(' ');
}

bool no_words(const QString &text)
{
	std::u32string s = text.toStdU32String();
	size_t digits = 0, run = 0, longest = 0;
	bool plain = true; // (only digits and "/+-.,:%?! ": "<3" is a heart)
	for (char32_t c : s) {
		if (QChar::isLetter(c))
			return false;
		if (!is_digit(c) && (c > 127 || !std::strchr("/+-.,:%?! ", (char)c)))
			plain = false;
		run = is_digit(c) ? run + 1 : 0;
		digits += is_digit(c) ? 1 : 0;
		longest = std::max(longest, run);
	}
	return !(plain && digits > 0 && longest <= 3 && s.size() <= 8); // (a short number answer is read)
}

QString no_exclaim(const QString &text)
{
	// "!", the inverted, full-width and double ones, and the two emoji
	auto bang = [](char32_t c) {
		return c == U'!' || c == 0xA1 || c == 0xFF01 || c == 0x203C || c == 0x2757 || c == 0x2755;
	};
	auto one_of = [](char32_t c, const char *set) { return c && c < 128 && std::strchr(set, (char)c); };
	std::u32string s = text.toStdU32String(), o;
	for (size_t i = 0; i < s.size();) {
		if (!bang(s[i])) {
			o += s[i++];
			continue;
		}
		while (i < s.size() && (bang(s[i]) || s[i] == 0xFE0F)) // (FE0F: the emoji's "in colour" mark)
			i++;
		char32_t before = o.empty() ? 0 : o.back(), after = i < s.size() ? s[i] : 0;
		bool ends = QChar::isLetterOrNumber(before) || QChar::isMark(before) || one_of(before, "\"')]*");
		if (!ends || one_of(after, ".,?;:"))
			continue;
		o += U'.';
		if (QChar::isLetterOrNumber(after)) // ("hey!you")
			o += U' ';
	}
	return QString::fromStdU32String(o).simplified();
}

QString same_key(const QString &text)
{
	QString k;
	for (QChar c : shorten(text, 1))
		if (c.isLetterOrNumber() || c.isSurrogate())
			k += c.toLower();
	return k;
}

const char *Memory::check(const QString &who, const QString &key, int64_t now, const Rules &r)
{
	if (!r.on)
		return nullptr;
	if (now - swept > 60000) { // (forget what no rule could still use)
		swept = now;
		for (auto *m : {&said, &by})
			for (auto it = m->begin(); it != m->end();)
				it = now - it.value() > 600000 ? m->erase(it) : std::next(it);
	}
	if (r.cooldown_s > 0 && !who.isEmpty()) {
		auto it = by.find(who);
		if (it != by.end() && now - it.value() < (int64_t)r.cooldown_s * 1000)
			return "Skip Chat Spam: the chatter's last message was read out less than the Per-Viewer Cooldown ago";
	}
	if (r.same_s > 0 && !key.isEmpty()) {
		auto it = said.find(key);
		if (it != said.end() && now - it.value() < (int64_t)r.same_s * 1000)
			return "Skip Chat Spam: the same message was read out less than the Repeated Messages time ago";
	}
	if (!who.isEmpty())
		by[who] = now;
	if (!key.isEmpty())
		said[key] = now;
	return nullptr;
}

} // namespace st::spam
