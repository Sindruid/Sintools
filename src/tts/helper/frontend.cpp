#include "frontend.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>

namespace fe {

// ------------------------------------------------------------------ UTF-8

std::u32string u32(const std::string &s)
{
	std::u32string o;
	for (size_t i = 0; i < s.size();) {
		unsigned char c = (unsigned char)s[i];
		char32_t cp;
		int n;
		if (c < 0x80) {
			cp = c;
			n = 1;
		} else if ((c >> 5) == 6) {
			cp = c & 0x1f;
			n = 2;
		} else if ((c >> 4) == 14) {
			cp = c & 0x0f;
			n = 3;
		} else if ((c >> 3) == 30) {
			cp = c & 0x07;
			n = 4;
		} else {
			i++;
			continue;
		}
		if (i + n > s.size())
			break;
		for (int k = 1; k < n; k++)
			cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3f);
		o += cp;
		i += n;
	}
	return o;
}

std::string u8(const std::u32string &s)
{
	std::string o;
	for (char32_t c : s) {
		if (c < 0x80)
			o += (char)c;
		else if (c < 0x800) {
			o += (char)(0xc0 | (c >> 6));
			o += (char)(0x80 | (c & 0x3f));
		} else if (c < 0x10000) {
			o += (char)(0xe0 | (c >> 12));
			o += (char)(0x80 | ((c >> 6) & 0x3f));
			o += (char)(0x80 | (c & 0x3f));
		} else {
			o += (char)(0xf0 | (c >> 18));
			o += (char)(0x80 | ((c >> 12) & 0x3f));
			o += (char)(0x80 | ((c >> 6) & 0x3f));
			o += (char)(0x80 | (c & 0x3f));
		}
	}
	return o;
}

namespace {

// ------------------------------------------------------------------ numbers as words

const char *ONES[] = {"zero",    "one",     "two",       "three",    "four",     "five",    "six",
		      "seven",   "eight",   "nine",      "ten",      "eleven",   "twelve",  "thirteen",
		      "fourteen", "fifteen", "sixteen",   "seventeen", "eighteen", "nineteen"};
const char *TENS[] = {"", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};

void below_1000(int n, std::vector<std::string> &o)
{
	if (n >= 100) {
		o.push_back(ONES[n / 100]);
		o.push_back("hundred");
		n %= 100;
		if (!n)
			return;
	}
	if (n >= 20) {
		o.push_back(TENS[n / 10]);
		if (n % 10)
			o.push_back(ONES[n % 10]);
	} else
		o.push_back(ONES[n]);
}

std::vector<std::string> cardinal(unsigned long long n)
{
	std::vector<std::string> o;
	if (!n) {
		o.push_back("zero");
		return o;
	}
	const char *scale[] = {"", "thousand", "million", "billion", "trillion"};
	int part[5] = {};
	for (int i = 0; i < 5; i++, n /= 1000)
		part[i] = (int)(n % 1000);
	for (int i = 4; i >= 0; i--)
		if (part[i]) {
			below_1000(part[i], o);
			if (i)
				o.push_back(scale[i]);
		}
	return o;
}

void make_ordinal(std::vector<std::string> &w)
{
	std::string &l = w.back();
	static const std::pair<const char *, const char *> IRREG[] = {
		{"one", "first"}, {"two", "second"}, {"three", "third"}, {"five", "fifth"},
		{"eight", "eighth"}, {"nine", "ninth"}, {"twelve", "twelfth"}};
	for (auto &p : IRREG)
		if (l == p.first) {
			l = p.second;
			return;
		}
	if (!l.empty() && l.back() == 'y')
		l = l.substr(0, l.size() - 1) + "ieth";
	else
		l += "th";
}

bool is_letter(char32_t c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7);
}

// Latin letters with accents -> the plain one ("é" -> "e"), so "Pokémon" is a word we know.
char fold(char32_t c)
{
	if (c < 0x80)
		return (char)c;
	static const char32_t FROM[] = U"ÀÁÂÃÄÅàáâãäåÇçÈÉÊËèéêëÌÍÎÏìíîïÑñÒÓÔÕÖØòóôõöøÙÚÛÜùúûüÝýÿßŁłŚśŹźŻżĆćŃńĘęĄąŠšŽžČčŘřŇňĎďŤťŮů";
	static const char TO[] = "AAAAAAaaaaaaCcEEEEeeeeIIIIiiiiNnOOOOOOooooooUUUUuuuuYyysLlSsZzZzCcNnEeAaSsZzCcRrNnDdTtUu";
	for (int i = 0; FROM[i]; i++)
		if (FROM[i] == c)
			return TO[i];
	return 0;
}

std::string lower(std::string s)
{
	for (char &c : s)
		c = (char)std::tolower((unsigned char)c);
	return s;
}

// "PixelWizard" -> "Pixel", "Wizard"; "XMLThing" -> "XML", "Thing"; "pixel_wizard" was already split
void split_case(const std::string &w, std::vector<std::string> &out)
{
	size_t start = 0;
	for (size_t i = 1; i < w.size(); i++) {
		bool lo_up = std::islower((unsigned char)w[i - 1]) && std::isupper((unsigned char)w[i]);
		bool up_up_lo = i + 1 < w.size() && std::isupper((unsigned char)w[i - 1]) &&
				std::isupper((unsigned char)w[i]) && std::islower((unsigned char)w[i + 1]);
		if (lo_up || up_up_lo) {
			out.push_back(w.substr(start, i - start));
			start = i;
		}
	}
	out.push_back(w.substr(start));
}

void push_punct(std::vector<Tok> &t, char p)
{
	if (t.empty())
		return; // a message starting with "!": nothing to end yet
	if (t.back().punct) {
		// "?!" and "..." -> one mark; a sentence end beats a comma
		if (p != ',' && t.back().punct == ',')
			t.back().punct = p;
		return;
	}
	Tok k;
	k.punct = p;
	t.push_back(k);
}

void push_word(std::vector<Tok> &t, const std::string &orig)
{
	if (orig.empty())
		return;
	// "soooo" -> "soo", "!!!" never gets here
	std::string w;
	for (char c : orig)
		if (w.size() < 2 || std::tolower((unsigned char)c) != std::tolower((unsigned char)w[w.size() - 1]) ||
		    std::tolower((unsigned char)c) != std::tolower((unsigned char)w[w.size() - 2]))
			w += c;
	Tok k;
	k.orig = w;
	k.word = lower(w);
	t.push_back(k);
}

void push_words(std::vector<Tok> &t, const std::vector<std::string> &ws)
{
	for (auto &w : ws)
		push_word(t, w);
}

} // namespace

// ------------------------------------------------------------------ normalize

std::vector<Tok> normalize(const std::string &utf8)
{
	std::u32string s = u32(utf8);
	std::vector<Tok> t;
	std::string pending_currency; // "dollars" after the number "$5" starts
	auto starts = [&](size_t i, const char *p) {
		for (size_t k = 0; p[k]; k++)
			if (i + k >= s.size() || std::tolower((int)(s[i + k] < 0x80 ? s[i + k] : 0)) != p[k])
				return false;
		return true;
	};
	for (size_t i = 0; i < s.size();) {
		char32_t c = s[i];
		// a link -> "link"
		if (starts(i, "http://") || starts(i, "https://") || starts(i, "www.")) {
			while (i < s.size() && s[i] > ' ')
				i++;
			push_word(t, "link");
			continue;
		}
		if (is_letter(c)) {
			std::string w;
			while (i < s.size() && (is_letter(s[i]) || s[i] == '\'' || s[i] == 0x2019)) {
				char f = s[i] == 0x2019 ? '\'' : fold(s[i]);
				if (f)
					w += f;
				i++;
			}
			while (!w.empty() && w.back() == '\'')
				w.pop_back();
			while (!w.empty() && w.front() == '\'')
				w.erase(w.begin());
			std::vector<std::string> parts;
			split_case(w, parts);
			push_words(t, parts);
			continue;
		}
		if (c >= '0' && c <= '9') {
			std::string digits, frac;
			while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') ||
						(s[i] == ',' && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '9' &&
						 !frac.size()))) {
				if (s[i] != ',')
					digits += (char)s[i];
				i++;
			}
			if (i + 1 < s.size() && s[i] == '.' && s[i + 1] >= '0' && s[i + 1] <= '9') {
				i++;
				while (i < s.size() && s[i] >= '0' && s[i] <= '9')
					frac += (char)s[i++];
			}
			// "1st", "2nd", "3rd", "4th"
			bool ordinal = false;
			if (i + 1 < s.size() && frac.empty()) {
				std::string suf;
				suf += (char)std::tolower((int)(s[i] < 0x80 ? s[i] : 0));
				suf += (char)std::tolower((int)(s[i + 1] < 0x80 ? s[i + 1] : 0));
				bool end = i + 2 >= s.size() || !is_letter(s[i + 2]);
				if (end && (suf == "st" || suf == "nd" || suf == "rd" || suf == "th")) {
					ordinal = true;
					i += 2;
				}
			}
			std::vector<std::string> words;
			if (digits.size() > 12 || (digits.size() > 1 && digits[0] == '0')) {
				for (char d : digits)
					words.push_back(ONES[d - '0']);
			} else {
				words = cardinal(std::stoull(digits));
				if (ordinal)
					make_ordinal(words);
			}
			bool cents = !pending_currency.empty() && frac.size() == 2;
			if (!frac.empty() && !cents) {
				words.push_back("point");
				for (char d : frac)
					words.push_back(ONES[d - '0']);
			}
			if (i < s.size() && s[i] == '%') {
				words.push_back("percent");
				i++;
			}
			if (!pending_currency.empty()) {
				bool one = digits == "1";
				words.push_back(one ? pending_currency.substr(0, pending_currency.size() - 1)
						    : pending_currency);
				if (cents && frac != "00") {
					words.push_back("and");
					for (auto &w : cardinal(std::stoull(frac)))
						words.push_back(w);
					words.push_back(pending_currency == "pounds" ? "pence" : frac == "01" ? "cent" : "cents");
				}
				pending_currency.clear();
			}
			push_words(t, words);
			continue;
		}
		i++;
		switch (c) {
		case '$':
			pending_currency = "dollars";
			break;
		case 0x20AC: // €
			pending_currency = "euros";
			break;
		case 0xA3: // £
			pending_currency = "pounds";
			break;
		case '&':
			push_word(t, "and");
			break;
		case '/':
			// "3/5" (a score) -> "three out of five"
			if (i >= 2 && s[i - 2] >= '0' && s[i - 2] <= '9' && i < s.size() && s[i] >= '0' && s[i] <= '9')
				push_words(t, {"out", "of"});
			break;
		case '+':
			push_word(t, "plus");
			break;
		case '=':
			push_word(t, "equals");
			break;
		case '#':
			if (i < s.size() && s[i] >= '0' && s[i] <= '9')
				push_word(t, "number");
			break;
		case '.':
		case '!':
		case '?':
			push_punct(t, (char)c);
			break;
		case 0x2026: // …
			push_punct(t, '.');
			break;
		case ',':
		case ';':
		case ':':
		case 0x2014: // —
		case 0x2013: // –
			push_punct(t, ',');
			break;
		case '-':
			// "well - ok" is a pause, "x-ray" is two words
			if (i >= 2 && s[i - 2] == ' ')
				push_punct(t, ',');
			break;
		default:
			break; // emoji, quotes, brackets, other symbols: a word break and nothing said
		}
	}
	while (!t.empty() && t.front().punct)
		t.erase(t.begin());
	return t;
}

std::string join(const std::vector<Tok> &toks)
{
	std::string o;
	for (auto &k : toks) {
		if (k.punct)
			o += k.punct;
		else {
			if (!o.empty())
				o += ' ';
			o += k.orig;
		}
	}
	if (!o.empty() && (toks.back().punct == 0 || toks.back().punct == ','))
		o += '.';
	return o;
}

// ------------------------------------------------------------------ dictionaries

bool Lexicon::load(const std::string &path)
{
	std::ifstream f(path, std::ios::binary);
	if (!f)
		return false;
	std::string line;
	bool first = true;
	while (std::getline(f, line)) {
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (first) {
			kokoro = line.find('\t') == std::string::npos;
			first = false;
		}
		size_t sp = line.find(kokoro ? ' ' : '\t');
		if (sp == std::string::npos || sp == 0)
			continue;
		std::string w = line.substr(0, sp), v;
		if (kokoro) {
			for (size_t i = sp + 1; i < line.size(); i++)
				if (line[i] != ' ')
					v += line[i];
		} else
			v = line.substr(sp + 1);
		if (!v.empty())
			m.emplace(std::move(w), std::move(v)); // the first spelling of a word wins
	}
	return !m.empty();
}

const std::string *Lexicon::get(const std::string &w) const
{
	auto it = m.find(w);
	return it == m.end() ? nullptr : &it->second;
}

std::string Lexicon::letter(char c) const
{
	c = (char)std::tolower((unsigned char)c);
	if (kokoro) {
		if (c == 'a')
			return "ˈA";
		auto p = get(std::string(1, c));
		return p ? *p : std::string();
	}
	auto p = get(std::string("_") + c);
	return p ? *p : std::string();
}

namespace {
// The word's sounds without spelling it out ("" if no way was found)
std::string find(const Lexicon &L, const std::string &w, int depth)
{
	if (auto p = L.get(w))
		return *p;
	size_t n = w.size();
	std::string z = L.kokoro ? "z" : "z";
	// "streamer's" -> "streamer" + z, "streamers" -> "streamer" + z
	if (n > 2 && w.compare(n - 2, 2, "'s") == 0)
		if (auto p = L.get(w.substr(0, n - 2)))
			return *p + z;
	if (n > 3 && w.back() == 's' && w[n - 2] != 's')
		if (auto p = L.get(w.substr(0, n - 1)))
			return *p + z;
	if (n > 4 && w.compare(n - 3, 3, "ing") == 0) {
		for (std::string stem : {w.substr(0, n - 3), w.substr(0, n - 3) + "e"})
			if (auto p = L.get(stem))
				return *p + "ɪŋ";
	}
	// "soo" -> "so", "gooood" (now "good") stays
	for (size_t i = 1; i < n; i++)
		if (w[i] == w[i - 1]) {
			std::string one = w.substr(0, i) + w.substr(i + 1);
			if (auto p = L.get(one))
				return *p;
		}
	// "pixelwizard" -> "pixel" + "wizard" (the longest first part that's a word)
	if (depth < 3 && n >= 5)
		for (size_t i = n - 2; i >= 2; i--) {
			auto left = L.get(w.substr(0, i));
			if (!left || (i < 3 && n - i < 3))
				continue;
			std::string right = find(L, w.substr(i), depth + 1);
			if (!right.empty())
				return *left + " " + right;
		}
	return {};
}
} // namespace

std::string Lexicon::say(const std::string &w) const
{
	if (w == "a" && kokoro)
		return "ɐ";
	std::string got = find(*this, w, 0);
	if (!got.empty())
		return got;
	// spelled out: "xqz" -> "ex cue zee"
	std::string o;
	for (char c : w) {
		if (!std::isalpha((unsigned char)c))
			continue;
		std::string l = letter(c);
		if (l.empty())
			continue;
		if (!o.empty())
			o += ' ';
		o += l;
	}
	return o;
}

// ------------------------------------------------------------------ sounds a sentence

namespace {
struct Sentences {
	std::vector<std::u32string> out;
	std::u32string cur;
	void word(const std::u32string &w)
	{
		if (w.empty())
			return;
		if (cur.size() + w.size() > 380)
			end(U'.');
		if (!cur.empty() && cur.back() != U' ')
			cur += U' ';
		cur += w;
	}
	void punct(char p)
	{
		if (cur.empty())
			return;
		while (!cur.empty() && cur.back() == U' ')
			cur.pop_back();
		cur += (char32_t)p;
		if (p != ',' || cur.size() > 300)
			end(0);
		else
			cur += U' ';
	}
	void end(char32_t mark)
	{
		while (!cur.empty() && cur.back() == U' ')
			cur.pop_back();
		if (cur.empty())
			return;
		if (mark && cur.back() != U'.' && cur.back() != U'!' && cur.back() != U'?' && cur.back() != U',')
			cur += mark;
		out.push_back(cur);
		cur.clear();
	}
	std::vector<std::u32string> done()
	{
		end(U'.');
		return out;
	}
};
} // namespace

std::vector<std::u32string> phonemes(const std::vector<Tok> &toks, const Lexicon &lex)
{
	Sentences s;
	for (auto &k : toks)
		if (k.punct)
			s.punct(k.punct);
		else
			s.word(u32(lex.say(k.word)));
	return s.done();
}

// ------------------------------------------------------------------ the Japanese accent

namespace {

// eSpeak's sounds as units: "tʃ" and "eɪ" are one each, "ː" joins the vowel before it.
std::vector<std::u32string> units(const std::u32string &ipa)
{
	static const char32_t *MULTI[] = {U"eɪ", U"aɪ", U"aʊ", U"oʊ", U"əʊ", U"ɔɪ", U"tʃ", U"dʒ", U"ɪə", U"eə", U"ʊə"};
	std::vector<std::u32string> u;
	for (size_t i = 0; i < ipa.size();) {
		char32_t c = ipa[i];
		if (c == U'ˈ' || c == U'ˌ') {
			u.push_back(std::u32string(1, c));
			i++;
			continue;
		}
		if (c == U'ː') {
			if (!u.empty())
				u.back() += c;
			i++;
			continue;
		}
		bool done = false;
		for (auto m : MULTI) {
			std::u32string ms(m);
			if (ipa.compare(i, ms.size(), ms) == 0) {
				u.push_back(ms);
				i += ms.size();
				done = true;
				break;
			}
		}
		if (!done)
			u.push_back(std::u32string(1, c)), i++;
	}
	return u;
}

bool vowel_unit(const std::u32string &u)
{
	static const std::u32string V = U"aeiouæɑɒʌəɐɚɜɪʊɔɛᵻyø";
	return !u.empty() && V.find(u[0]) != std::u32string::npos;
}

bool is_stress(const std::u32string &u)
{
	return u == U"ˈ" || u == U"ˌ";
}

// The word's vowel letters, one group a vowel sound ("tonight" -> o, i), to guess what an unclear
// vowel is written as (Japanese writes loanwords from their spelling as much as their sound).
std::string vowel_letters(const std::string &w)
{
	std::string g;
	bool in = false;
	for (size_t i = 0; i < w.size(); i++) {
		char c = w[i];
		bool v = std::string("aeiou").find(c) != std::string::npos || (c == 'y' && i > 0);
		if (v && !in)
			g += c;
		in = v;
	}
	// a silent final "e" ("stone") isn't a vowel sound
	if (g.size() > 1 && w.size() > 2 && w.back() == 'e' && std::string("aeiouy").find(w[w.size() - 2]) == std::string::npos)
		g.pop_back();
	return g;
}

std::u32string jp_vowel(const std::u32string &u, char letter, bool light)
{
	char32_t b = u[0];
	bool lng = u.size() > 1 && u.back() == U'ː';
	std::u32string L = lng ? U"ː" : U"";
	if (light) {
		if (u == U"eɪ")
			return U"A";
		if (u == U"aɪ")
			return U"I";
		if (u == U"aʊ")
			return U"W";
		if (u == U"oʊ" || u == U"əʊ")
			return U"O";
		if (u == U"ɔɪ")
			return U"Y";
		if (b == U'æ' || b == U'ʌ')
			return U"a" + L;
		if (b == U'ɪ' || b == U'ᵻ')
			return U"i";
		if (b == U'ʊ')
			return U"u";
		if (b == U'ɚ' || b == U'ɜ')
			return U"aː";
		return u;
	}
	if (u == U"eɪ")
		return U"eː";
	if (u == U"aɪ")
		return U"ai";
	if (u == U"aʊ")
		return U"au";
	if (u == U"oʊ" || u == U"əʊ")
		return U"oː";
	if (u == U"ɔɪ")
		return U"oi";
	if (u == U"ɪə")
		return U"ia";
	if (u == U"eə")
		return U"ea";
	if (u == U"ʊə")
		return U"ua";
	auto by_letter = [&](char32_t dflt) -> std::u32string {
		switch (letter) {
		case 'a': return std::u32string(1, U'a');
		case 'e': return std::u32string(1, U'e');
		case 'i':
		case 'y': return std::u32string(1, U'i');
		case 'o': return std::u32string(1, U'o');
		default: return std::u32string(1, dflt);
		}
	};
	switch (b) {
	case U'æ':
	case U'ʌ':
		return U"a" + L;
	case U'ɑ':
	case U'ɒ':
		return letter == 'o' ? std::u32string(U"o") : U"a" + L; // "follow" -> フォロー, "car" -> カー
	case U'ə':
	case U'ɐ':
		return by_letter(U'a');
	case U'ɚ':
	case U'ɜ':
		return letter == 'o' ? U"oː" : U"aː";
	case U'ɪ':
	case U'ᵻ':
		return letter == 'e' ? U"e" : U"i";
	case U'i':
	case U'y':
		return U"i" + L;
	case U'ʊ':
	case U'u':
		return U"u" + L;
	case U'ɛ':
	case U'e':
		return U"e" + L;
	case U'ɔ':
	case U'o':
		return U"o" + L;
	default:
		return U"a" + L;
	}
}

// A consonant as Japanese says it ("" = leave it out)
std::u32string jp_consonant(const std::u32string &u, bool light)
{
	char32_t c = u[0];
	if (u == U"tʃ")
		return U"ʧ";
	if (u == U"dʒ")
		return U"ʤ";
	switch (c) {
	case U'θ': return U"s";
	case U'ð': return U"z";
	case U'v': return U"b";
	case U'l':
	case U'ɹ':
	case U'r':
	case U'ɬ': return U"ɾ";
	case U'ɾ': return light ? U"ɾ" : U"t";
	case U'ʔ': return U"t";
	case U'g': return U"ɡ";
	case U'ʒ': return U"ʤ";
	case U'x': return U"k";
	case U'ç': return U"h";
	case U'ʍ': return U"w";
	default: return u.substr(0, 1);
	}
}

// One word's eSpeak sounds -> Japanese-accented sounds (spaces in `ipa` split a spelled-out word)
std::u32string jp_word(const std::u32string &ipa, const std::string &word, bool strong)
{
	std::vector<std::u32string> u = units(ipa);
	std::string letters = vowel_letters(word);
	int nv = 0;
	for (auto &x : u)
		if (vowel_unit(x))
			nv++;
	bool aligned = (int)letters.size() == nv;
	std::u32string o;
	int vi = 0;
	bool short_v = false; // the last vowel was one short one (not "ai", "oː")
	auto next_is_vowel = [&](size_t i) {
		for (size_t k = i + 1; k < u.size(); k++) {
			if (is_stress(u[k]))
				continue;
			return vowel_unit(u[k]);
		}
		return false;
	};
	auto at_end = [&](size_t i) {
		for (size_t k = i + 1; k < u.size(); k++)
			if (!is_stress(u[k]) && u[k] != U" ")
				return false;
		return true;
	};
	auto ends_vowel = [&]() {
		if (o.empty())
			return false;
		char32_t b = o.back();
		return std::u32string(U"aiueoːAIWOYəɑɔɛɒɐ").find(b) != std::u32string::npos;
	};
	for (size_t i = 0; i < u.size(); i++) {
		const std::u32string &x = u[i];
		if (x == U" ") {
			o += U' ';
			continue;
		}
		if (is_stress(x)) {
			if (!strong)
				o += x;
			continue;
		}
		if (vowel_unit(x)) {
			char letter = aligned && vi < (int)letters.size() ? letters[vi] : 0;
			vi++;
			std::u32string v = jp_vowel(x, letter, !strong);
			o += v;
			short_v = v.size() == 1;
			continue;
		}
		// "r" after a vowel and not before one: the vowel gets longer ("for" -> foː)
		if ((x[0] == U'ɹ' || x[0] == U'r') && ends_vowel() && !next_is_vowel(i)) {
			if (o.back() != U'ː' && std::u32string(U"AIWOY").find(o.back()) == std::u32string::npos)
				o += U'ː';
			continue;
		}
		std::u32string c = jp_consonant(x, !strong);
		if (c.empty())
			continue;
		o += c;
		bool before_vowel = next_is_vowel(i);
		if (before_vowel)
			continue;
		if (!strong) {
			// light: only a final consonant gets a vowel ("good" -> gudo), and never n/m/ŋ
			if (at_end(i) && c != U"n" && c != U"m" && c != U"ŋ")
				o += (c == U"t" || c == U"d") ? U'o' : (c == U"ʧ" || c == U"ʤ") ? U'i' : U'u';
			continue;
		}
		if ((c == U"p" || c == U"t" || c == U"k" || c == U"ʧ") && at_end(i)) {
			// a word's last p/t/k after a short vowel is doubled (ッ): "at" -> アット, "tip" -> ティップ
			size_t at = o.size() - c.size();
			if (short_v && at > 0 && std::u32string(U"aiueo").find(o[at - 1]) != std::u32string::npos)
				o.insert(at, 1, U'Q');
		}
		if (c == U"s" && at_end(i) && o.size() >= 3 && o.compare(o.size() - 3, 3, U"tos") == 0) {
			o.replace(o.size() - 3, 3, U"ʦu"); // "cents" -> センツ, "let's" -> レツ
			continue;
		}
		if (c == U"n")
			continue; // ン
		if (c == U"ŋ") {
			// "-ing" -> ング; before k/g it's just ン
			size_t k = i + 1;
			while (k < u.size() && is_stress(u[k]))
				k++;
			if (k < u.size() && (u[k] == U"k" || u[k] == U"ɡ" || u[k] == U"g"))
				continue;
			o += U"ɡu";
			continue;
		}
		o += (c == U"t" || c == U"d") ? U'o' : (c == U"ʧ" || c == U"ʤ") ? U'i' : U'u';
	}
	if (strong) {
		// syllables Japanese says another way
		struct R {
			const char32_t *from, *to;
		} const RS[] = {{U"si", U"ʃi"}, {U"zi", U"ʤi"}, {U"tu", U"ʦu"}, {U"hu", U"ɸu"}, {U"ːː", U"ː"}};
		for (auto &r : RS) {
			std::u32string f(r.from), t(r.to);
			for (size_t p = o.find(f); p != std::u32string::npos; p = o.find(f, p + t.size()))
				o.replace(p, f.size(), t);
		}
	}
	return o;
}

} // namespace

std::vector<std::u32string> accent(const std::vector<Tok> &toks, const Lexicon &espeak, bool strong)
{
	Sentences s;
	for (auto &k : toks) {
		if (k.punct) {
			s.punct(k.punct);
			continue;
		}
		if (k.word == "the" && strong) {
			s.word(U"za");
			continue;
		}
		std::u32string w = jp_word(u32(espeak.say(k.word)), k.word, strong);
		w.erase(std::remove(w.begin(), w.end(), U'Q'), w.end());
		s.word(w);
	}
	return s.done();
}

// ------------------------------------------------------------------ katakana

namespace {
// a, i, u, e, o after each consonant
struct Row {
	char32_t c;
	const char32_t *kana[5];
};
const Row ROWS[] = {
	{0, {U"ア", U"イ", U"ウ", U"エ", U"オ"}},
	{U'k', {U"カ", U"キ", U"ク", U"ケ", U"コ"}},
	{U'ɡ', {U"ガ", U"ギ", U"グ", U"ゲ", U"ゴ"}},
	{U's', {U"サ", U"スィ", U"ス", U"セ", U"ソ"}},
	{U'z', {U"ザ", U"ズィ", U"ズ", U"ゼ", U"ゾ"}},
	{U't', {U"タ", U"ティ", U"トゥ", U"テ", U"ト"}},
	{U'd', {U"ダ", U"ディ", U"ドゥ", U"デ", U"ド"}},
	{U'n', {U"ナ", U"ニ", U"ヌ", U"ネ", U"ノ"}},
	{U'h', {U"ハ", U"ヒ", U"フ", U"ヘ", U"ホ"}},
	{U'ɸ', {U"ファ", U"フィ", U"フ", U"フェ", U"フォ"}},
	{U'f', {U"ファ", U"フィ", U"フ", U"フェ", U"フォ"}},
	{U'b', {U"バ", U"ビ", U"ブ", U"ベ", U"ボ"}},
	{U'p', {U"パ", U"ピ", U"プ", U"ペ", U"ポ"}},
	{U'm', {U"マ", U"ミ", U"ム", U"メ", U"モ"}},
	{U'j', {U"ヤ", U"イ", U"ユ", U"イェ", U"ヨ"}},
	{U'ɾ', {U"ラ", U"リ", U"ル", U"レ", U"ロ"}},
	{U'w', {U"ワ", U"ウィ", U"ウ", U"ウェ", U"ウォ"}},
	{U'ʃ', {U"シャ", U"シ", U"シュ", U"シェ", U"ショ"}},
	{U'ʧ', {U"チャ", U"チ", U"チュ", U"チェ", U"チョ"}},
	{U'ʤ', {U"ジャ", U"ジ", U"ジュ", U"ジェ", U"ジョ"}},
	{U'ʦ', {U"ツァ", U"ツィ", U"ツ", U"ツェ", U"ツォ"}},
};
int vowel_index(char32_t v)
{
	switch (v) {
	case U'a': return 0;
	case U'i': return 1;
	case U'u': return 2;
	case U'e': return 3;
	case U'o': return 4;
	default: return -1;
	}
}
const Row *row(char32_t c)
{
	for (auto &r : ROWS)
		if (r.c == c)
			return &r;
	return nullptr;
}

std::u32string to_kana(const std::u32string &ph)
{
	std::u32string o;
	for (size_t i = 0; i < ph.size(); i++) {
		char32_t c = ph[i];
		if (c == U' ')
			continue;
		if (c == U'Q') {
			o += U'ッ';
			continue;
		}
		if (c == U'ː') {
			if (!o.empty() && o.back() != U'ー')
				o += U'ー';
			continue;
		}
		int vi = vowel_index(c);
		if (vi >= 0) {
			o += ROWS[0].kana[vi];
			continue;
		}
		if (c == U'ŋ' || (c == U'n' && (i + 1 >= ph.size() || vowel_index(ph[i + 1]) < 0))) {
			o += U'ン';
			continue;
		}
		const Row *r = row(c);
		if (!r)
			continue;
		if (i + 1 < ph.size() && vowel_index(ph[i + 1]) >= 0) {
			o += r->kana[vowel_index(ph[i + 1])];
			i++;
		} else
			o += r->kana[2];
	}
	return o;
}
} // namespace

std::string katakana(const std::vector<Tok> &toks, const Lexicon &espeak)
{
	std::u32string o;
	bool word_before = false;
	for (auto &k : toks) {
		if (k.punct) {
			o += k.punct == ',' ? U"、" : k.punct == '!' ? U"！" : k.punct == '?' ? U"？" : U"。";
			word_before = false;
			continue;
		}
		std::u32string ph = k.word == "the" ? U"za" : jp_word(u32(espeak.say(k.word)), k.word, true);
		std::u32string kana = to_kana(ph);
		if (kana.empty())
			continue;
		if (word_before)
			o += U'・';
		o += kana;
		word_before = true;
	}
	if (!o.empty() && std::u32string(U"。！？").find(o.back()) == std::u32string::npos)
		o += U'。';
	return u8(o);
}

} // namespace fe
