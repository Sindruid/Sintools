#include "frontend.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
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
	static const char32_t FROM[] = U"ÀÁÂÃÄÅàáâãäåÇçÈÉÊËèéêëÌÍÎÏìíîïÑñÒÓÔÕÖØòóôõöøÙÚÛÜùúûüÝýÿßŁłŚśŹźŻżĆćŃńĘęĄąŠšŽžČčŘřŇňĎďŤťŮůĀāĒēĪīŌōŪū";
	static const char TO[] = "AAAAAAaaaaaaCcEEEEeeeeIIIIiiiiNnOOOOOOooooooUUUUuuuuYyysLlSsZzZzCcNnEeAaSsZzCcRrNnDdTtUuAaEeIiOoUu";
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
	// "superrr r r r r": one letter after a word stretched with it ("superr") goes, and one letter
	// said again and again ("r r r r") is said once
	std::vector<Tok> o;
	for (auto &k : t) {
		if (!k.punct && k.word.size() == 1 && !o.empty() && !o.back().punct &&
		    (o.back().word == k.word || (o.back().word.size() > 2 && o.back().word.back() == k.word[0] &&
						 o.back().word[o.back().word.size() - 2] == k.word[0])))
			continue;
		o.push_back(k);
	}
	return o;
}

namespace {
// One consonant over and over: "gg", "gggg", "kk" (said as two letter names; "mmm" is a hum)
bool letter_run(const std::string &w)
{
	return w.size() >= 2 && w[0] != 'm' && std::strchr("aeiouy", w[0]) == nullptr &&
	       std::isalpha((unsigned char)w[0]) && w.find_first_not_of(w[0]) == std::string::npos;
}
std::u32string run_kana(const std::string &w, const Lexicon &espeak);
} // namespace

std::string join(const std::vector<Tok> &toks, const Lexicon *jp_by)
{
	std::string o;
	std::vector<bool> jp = jp_by ? japanese(toks, *jp_by) : std::vector<bool>(toks.size(), false);
	Romaji r;
	for (size_t i = 0; i < toks.size(); i++) {
		const Tok &k = toks[i];
		if (k.punct)
			o += k.punct;
		else {
			if (!o.empty())
				o += ' ';
			if (letter_run(k.word)) // "gg": the model alone reads one G
				o += jp_by ? u8(run_kana(k.word, *jp_by))
					   : std::string(1, (char)std::toupper((unsigned char)k.word[0])) + " " +
						     (char)std::toupper((unsigned char)k.word[0]);
			else
				o += jp[i] && romaji(k.word, r) ? u8(r.kana) : k.orig;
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
// The word's sounds from the dictionary, as it is or a little changed ("" if not found). `split`:
// also as two words ("pixelwizard" -> "pixel" + "wizard").
std::string find(const Lexicon &L, const std::string &w, int depth, bool split = true, size_t min_part = 2)
{
	if (auto p = L.get(w))
		return *p;
	size_t n = w.size();
	std::string z = "z";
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
	// "soo" -> "so", "superr" -> "super", "gooood" (now "good") stays. Never down to one consonant:
	// "gg" is G G, not "g" ("oo" is still "o")
	bool to_one_ok = n > 2 || std::strchr("aeiou", w[0]) != nullptr;
	for (size_t i = 1; i < n && to_one_ok; i++)
		if (w[i] == w[i - 1]) {
			std::string one = w.substr(0, i) + w.substr(i + 1);
			if (auto p = L.get(one))
				return *p;
		}
	std::string single;
	for (char c : w)
		if (single.empty() || single.back() != c)
			single += c;
	if (single != w && (single.size() >= 2 || to_one_ok))
		if (auto p = L.get(single))
			return *p;
	// "pixelwizard" -> "pixel" + "wizard" (the longest first part that's a word)
	if (split && depth < 3 && n >= 5)
		for (size_t i = n - 2; i >= 2; i--) {
			auto left = L.get(w.substr(0, i));
			if (!left || (i < 3 && n - i < 3) || i < min_part || n - i < min_part)
				continue;
			std::string right = find(L, w.substr(i), depth + 1, true, min_part);
			if (!right.empty())
				return *left + " " + right;
		}
	return {};
}

bool has_vowel(const std::string &w)
{
	return w.find_first_of("aeiouy") != std::string::npos;
}

// eSpeak's sounds -> a Kokoro dictionary's (its diphthongs are one letter each)
std::string as_kokoro(const std::string &ipa)
{
	static const std::pair<const char *, const char *> R[] = {
		{"eɪ", "A"}, {"aɪ", "I"}, {"aʊ", "W"}, {"oʊ", "O"}, {"ɔɪ", "Y"}, {"tʃ", "ʧ"}, {"dʒ", "ʤ"}, {"ɜː", "ɜɹ"}, {"ː", ""}};
	std::string o = ipa;
	for (auto &r : R)
		for (size_t p = o.find(r.first); p != std::string::npos; p = o.find(r.first, p + std::strlen(r.second)))
			o.replace(p, std::strlen(r.first), r.second);
	return o;
}

// Chat words the dictionary doesn't have, as said out loud (eSpeak's sounds). "-": spelled out.
const std::pair<const char *, const char *> CHAT_WORDS[] = {
	{"lol", "lˈɑːl"},        {"lul", "lˈʌl"},          {"lmao", "lˈʌmaʊ"},     {"lmfao", "-"},
	{"imho", "-"},           {"afaik", "-"},           {"iirc", "-"},          {"poggers", "pˈɑːɡɚz"},
	{"pogchamp", "pˈɑːɡtʃæmp"}, {"kekw", "kˈɛk"},      {"kek", "kˈɛk"},        {"uwu", "ˈuːwuː"},
	{"owo", "ˈoʊwoʊ"},       {"xd", "ˈɛksdˈiː"},       {"pls", "plˈiːz"},      {"plz", "plˈiːz"},
	{"thx", "θˈæŋks"},       {"ty", "θˈæŋkjuː"},       {"bc", "bɪkˈʌz"},       {"cuz", "kˈʌz"},
	{"ur", "jˈɔːɹ"},         {"u", "jˈuː"},            {"r", "ˈɑːɹ"},          {"ppl", "pˈiːpəl"},
	{"gonna", "ɡˈʌnə"},      {"wanna", "wˈɑːnə"},      {"hmm", "hˈʌm"},        {"mhm", "mˈhʌm"},
	{"ggs", "dʒˌiːdʒˈiːz"},  {"monkas", "mˈʌŋkɛs"},    {"sadge", "sˈædʒ"},     {"ez", "ˈiːzi"},
};

// A word no dictionary has, read by its letters' usual sounds ("blorp" -> blˈɔːɹp): rough, but a word.
std::string by_sound(const std::string &w)
{
	static const std::pair<const char *, const char *> MULTI[] = {
		{"tch", "tʃ"}, {"sch", "sk"}, {"igh", "aɪ"}, {"tion", "ʃən"}, {"sion", "ʒən"}, {"sh", "ʃ"}, {"ch", "tʃ"},
		{"th", "θ"},   {"ph", "f"},   {"wh", "w"},   {"ck", "k"},     {"ng", "ŋ"},     {"qu", "kw"}, {"ee", "iː"},
		{"ea", "iː"},  {"oo", "uː"},  {"ou", "aʊ"},  {"oi", "ɔɪ"},    {"oy", "ɔɪ"},    {"ai", "eɪ"}, {"ay", "eɪ"},
		{"au", "ɔː"},  {"aw", "ɔː"},  {"ie", "iː"},  {"ei", "eɪ"},    {"ey", "eɪ"},    {"ue", "uː"}, {"ui", "uː"},
		{"oa", "oʊ"},  {"ar", "ɑːɹ"}, {"or", "ɔːɹ"}, {"er", "ɜː"},    {"ir", "ɜː"},    {"ur", "ɜː"}};
	auto vowel = [&](size_t i) { return i < w.size() && std::string("aeiouy").find(w[i]) != std::string::npos; };
	std::string o;
	bool stressed = false;
	auto put = [&](const std::string &snd, bool v) {
		if (v && !stressed) {
			o += "ˈ";
			stressed = true;
		}
		o += snd;
	};
	size_t n = w.size();
	for (size_t i = 0; i < n;) {
		char c = w[i];
		if (c == '\'') {
			i++;
			continue;
		}
		if (i == 0 && n > 2 && (w.compare(0, 2, "kn") == 0 || w.compare(0, 2, "wr") == 0)) {
			put(w[0] == 'k' ? "n" : "ɹ", false);
			i += 2;
			continue;
		}
		if (w.compare(i, 2, "gh") == 0) {
			if (i == 0)
				put("ɡ", false);
			i += 2;
			continue;
		}
		if (w.compare(i, 2, "ow") == 0) { // "show" at the end, "cow" otherwise
			put(i + 2 >= n ? "oʊ" : "aʊ", true);
			i += 2;
			continue;
		}
		bool done = false;
		for (auto &m : MULTI) {
			size_t k = std::strlen(m.first);
			// (r after a vowel only when no vowel follows: "era" is e + ra)
			if (w.compare(i, k, m.first) == 0 && !(m.first[1] == 'r' && k == 2 && vowel(i + 2))) {
				put(m.second, vowel(i));
				i += k;
				done = true;
				break;
			}
		}
		if (done)
			continue;
		if (vowel(i) && !(c == 'y' && (i == 0 || vowel(i + 1)))) {
			// a silent final "e" ("blake"), when another vowel came before
			if (c == 'e' && i + 1 == n && i > 1 && stressed) {
				i++;
				continue;
			}
			// long in an open syllable ("bla-ke", "go"), short in a closed one ("blat")
			bool open = (i + 1 == n) || (i + 2 < n && !vowel(i + 1) && vowel(i + 2) &&
						     !(w[i + 2] == 'e' && i + 3 == n && c == 'e'));
			static const char *LONG[] = {"eɪ", "iː", "aɪ", "oʊ", "uː", "i"}, *SHORT[] = {"æ", "ɛ", "ɪ", "ɑː", "ʌ", "ɪ"};
			int k = (int)std::string("aeiouy").find(c);
			if (c == 'y')
				put(i + 1 == n && stressed ? "i" : i + 1 == n ? "aɪ" : "ɪ", true);
			else
				put(open ? LONG[k] : SHORT[k], true);
			i++;
			continue;
		}
		if (i > 0 && w[i - 1] == c) { // "ll", "tt": one sound
			i++;
			continue;
		}
		switch (c) {
		case 'c': put(vowel(i + 1) && std::string("eiy").find(w[i + 1]) != std::string::npos ? "s" : "k", false); break;
		case 'g': put(i + 1 < n && std::string("eiy").find(w[i + 1]) != std::string::npos ? "dʒ" : "ɡ", false); break;
		case 'j': put("dʒ", false); break;
		case 'x': put(i == 0 ? "z" : "ks", false); break;
		case 'q': put("k", false); break;
		case 'r': put("ɹ", false); break;
		case 'y': put("j", false); break;
		default:
			if (std::isalpha((unsigned char)c))
				put(std::string(1, c), false);
		}
		i++;
	}
	return o;
}

// One small typo away from a dictionary word ("becuase" -> "because", "realy" -> "really"): a letter
// doubled, swapped letters, one missing, one extra, one wrong. "" if none.
std::string near(const Lexicon &L, const std::string &w)
{
	size_t n = w.size();
	auto got = [&](const std::string &c) -> const std::string * { return c == w ? nullptr : L.get(c); };
	for (size_t i = 1; i <= n; i++) { // "realy" -> "really" (before a swap: not "relay")
		std::string c = w.substr(0, i) + w[i - 1] + w.substr(i);
		if (auto p = got(c))
			return *p;
	}
	for (size_t i = 0; i + 1 < n; i++) {
		std::string c = w;
		std::swap(c[i], c[i + 1]);
		if (auto p = got(c))
			return *p;
	}
	for (size_t i = 1; i <= n; i++) { // a letter missing, the first kept
		for (char a = 'a'; a <= 'z'; a++)
			if (auto p = got(w.substr(0, i) + a + w.substr(i)))
				return *p;
	}
	for (size_t i = 1; i < n; i++) // one extra letter
		if (auto p = got(w.substr(0, i) + w.substr(i + 1)))
			return *p;
	for (size_t i = 1; i < n; i++) // one wrong letter
		for (char a = 'a'; a <= 'z'; a++) {
			if (a == w[i])
				continue;
			std::string c = w;
			c[i] = a;
			if (auto p = got(c))
				return *p;
		}
	return {};
}
} // namespace

std::string Lexicon::spell(const std::string &w) const
{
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

bool Lexicon::knows(const std::string &w) const
{
	if (!find(*this, w, 0, false).empty())
		return true;
	for (auto &c : CHAT_WORDS)
		if (w == c.first)
			return true;
	// two whole words of 4 letters or more ("homepage", "gametime"; not "ken" + "obi")
	for (size_t i = 4; i + 4 <= w.size(); i++)
		if (get(w.substr(0, i)) && get(w.substr(i)))
			return true;
	return false;
}

std::string Lexicon::say(const std::string &w) const
{
	if (w == "a" && kokoro)
		return "ɐ";
	size_t n = w.size();
	// one consonant over and over ("gg", "gggg", "kkkk"): two of its letter names, not a long run
	if (n >= 2 && !has_vowel(w) && w.find_first_not_of(w[0]) == std::string::npos) {
		if (w[0] == 'm') // "mmm" is a hum
			return kokoro ? as_kokoro("hˈʌm") : "hˈʌm";
		return spell(w.substr(0, 2));
	}
	std::string got = find(*this, w, 0, false);
	if (!got.empty())
		return got;
	for (auto &c : CHAT_WORDS)
		if (w == c.first) {
			if (c.second[0] == '-')
				return spell(w);
			return kokoro ? as_kokoro(c.second) : c.second;
		}
	// two words of 3 letters or more ("pixelwizard"), then a typo ("definately", "tommorow"), then
	// any split ("thisisit")
	got = find(*this, w, 0, true, 3);
	if (!got.empty())
		return got;
	if (n >= 5 && has_vowel(w)) {
		got = near(*this, w);
		std::string single;
		for (char c : w)
			if (single.empty() || single.back() != c)
				single += c;
		if (got.empty() && single != w && single.size() >= 4)
			got = near(*this, single);
		if (!got.empty())
			return got;
	}
	got = find(*this, w, 0, true);
	if (!got.empty())
		return got;
	// keyboard smash after a word: "superrlrlrlr", "superdrdrdr" -> "super"
	for (size_t i = n - 1; n > 4 && i >= 4; i--)
		if (auto p = get(w.substr(0, i)))
			if (!has_vowel(w.substr(i)))
				return *p;
	// short and vowel-less ones are said letter by letter: "gg", "brb", "idk", "omg", "ngl"
	if (n <= 3 || (!has_vowel(w) && n <= 5))
		return spell(w);
	if (!has_vowel(w))
		return {}; // "rlrlrlr", "hjkl": nothing to say
	got = near(*this, w);
	if (!got.empty())
		return got;
	std::string s = by_sound(w);
	return kokoro ? as_kokoro(s) : s;
}

// ------------------------------------------------------------------ Japanese in Latin letters

namespace {
// A syllable: its romaji (Hepburn), hiragana, and sounds as the Japanese accent writes them
struct Syl {
	const char *r;
	const char32_t *kana, *ph;
};
const Syl SYLS[] = {
	{"a", U"あ", U"a"},      {"i", U"い", U"i"},      {"u", U"う", U"u"},      {"e", U"え", U"e"},      {"o", U"お", U"o"},
	{"ka", U"か", U"ka"},    {"ki", U"き", U"ki"},    {"ku", U"く", U"ku"},    {"ke", U"け", U"ke"},    {"ko", U"こ", U"ko"},
	{"ga", U"が", U"ɡa"},    {"gi", U"ぎ", U"ɡi"},    {"gu", U"ぐ", U"ɡu"},    {"ge", U"げ", U"ɡe"},    {"go", U"ご", U"ɡo"},
	{"sa", U"さ", U"sa"},    {"shi", U"し", U"ʃi"},   {"su", U"す", U"su"},    {"se", U"せ", U"se"},    {"so", U"そ", U"so"},
	{"za", U"ざ", U"za"},    {"ji", U"じ", U"ʤi"},    {"zu", U"ず", U"zu"},    {"ze", U"ぜ", U"ze"},    {"zo", U"ぞ", U"zo"},
	{"ta", U"た", U"ta"},    {"chi", U"ち", U"ʧi"},   {"tsu", U"つ", U"ʦu"},   {"te", U"て", U"te"},    {"to", U"と", U"to"},
	{"da", U"だ", U"da"},    {"de", U"で", U"de"},    {"do", U"ど", U"do"},
	{"na", U"な", U"na"},    {"ni", U"に", U"ni"},    {"nu", U"ぬ", U"nu"},    {"ne", U"ね", U"ne"},    {"no", U"の", U"no"},
	{"ha", U"は", U"ha"},    {"hi", U"ひ", U"hi"},    {"fu", U"ふ", U"ɸu"},    {"he", U"へ", U"he"},    {"ho", U"ほ", U"ho"},
	{"ba", U"ば", U"ba"},    {"bi", U"び", U"bi"},    {"bu", U"ぶ", U"bu"},    {"be", U"べ", U"be"},    {"bo", U"ぼ", U"bo"},
	{"pa", U"ぱ", U"pa"},    {"pi", U"ぴ", U"pi"},    {"pu", U"ぷ", U"pu"},    {"pe", U"ぺ", U"pe"},    {"po", U"ぽ", U"po"},
	{"ma", U"ま", U"ma"},    {"mi", U"み", U"mi"},    {"mu", U"む", U"mu"},    {"me", U"め", U"me"},    {"mo", U"も", U"mo"},
	{"ya", U"や", U"ja"},    {"yu", U"ゆ", U"ju"},    {"yo", U"よ", U"jo"},
	{"ra", U"ら", U"ɾa"},    {"ri", U"り", U"ɾi"},    {"ru", U"る", U"ɾu"},    {"re", U"れ", U"ɾe"},    {"ro", U"ろ", U"ɾo"},
	{"wa", U"わ", U"wa"},    {"wo", U"を", U"o"},
	{"kya", U"きゃ", U"kja"}, {"kyu", U"きゅ", U"kju"}, {"kyo", U"きょ", U"kjo"},
	{"gya", U"ぎゃ", U"ɡja"}, {"gyu", U"ぎゅ", U"ɡju"}, {"gyo", U"ぎょ", U"ɡjo"},
	{"sha", U"しゃ", U"ʃa"},  {"shu", U"しゅ", U"ʃu"},  {"sho", U"しょ", U"ʃo"},  {"she", U"しぇ", U"ʃe"},
	{"ja", U"じゃ", U"ʤa"},   {"ju", U"じゅ", U"ʤu"},   {"jo", U"じょ", U"ʤo"},   {"je", U"じぇ", U"ʤe"},
	{"cha", U"ちゃ", U"ʧa"},  {"chu", U"ちゅ", U"ʧu"},  {"cho", U"ちょ", U"ʧo"},  {"che", U"ちぇ", U"ʧe"},
	{"nya", U"にゃ", U"nja"}, {"nyu", U"にゅ", U"nju"}, {"nyo", U"にょ", U"njo"},
	{"hya", U"ひゃ", U"hja"}, {"hyu", U"ひゅ", U"hju"}, {"hyo", U"ひょ", U"hjo"},
	{"bya", U"びゃ", U"bja"}, {"byu", U"びゅ", U"bju"}, {"byo", U"びょ", U"bjo"},
	{"pya", U"ぴゃ", U"pja"}, {"pyu", U"ぴゅ", U"pju"}, {"pyo", U"ぴょ", U"pjo"},
	{"mya", U"みゃ", U"mja"}, {"myu", U"みゅ", U"mju"}, {"myo", U"みょ", U"mjo"},
	{"rya", U"りゃ", U"ɾja"}, {"ryu", U"りゅ", U"ɾju"}, {"ryo", U"りょ", U"ɾjo"},
	{"fa", U"ふぁ", U"ɸa"},   {"fi", U"ふぃ", U"ɸi"},   {"fe", U"ふぇ", U"ɸe"},   {"fo", U"ふぉ", U"ɸo"},
};

bool jp_vowel_letter(char c)
{
	return c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o';
}

// Japanese words the English dictionary has too: read as Japanese only beside a Japanese word
// ("omae wa mou", "nani kore"), never on their own
const char *SHADOWED[] = {"wa",   "ga",   "no",   "mo",   "yo",   "ka",   "to",    "de",   "ni",  "wo",   "ne",
			  "na",   "da",   "kore", "sore", "ore",  "dame", "baka",  "san",  "kun", "chan", "sama",
			  "demo", "dake", "hai",  "kimi", "sensei", "sushi", "moshi", "ii",  "nee",
			  "matte"};
} // namespace

bool romaji(const std::string &w, Romaji &out)
{
	out = {};
	size_t n = w.size(), i = 0;
	bool syllable = false;
	while (i < n) {
		char c = w[i];
		if (c == '\'') {
			i++;
			continue;
		}
		// ん: an "n" before a consonant (not "ny") or at the end ("konnichiwa", "shin'ya")
		if (c == 'n' && (i + 1 == n || (!jp_vowel_letter(w[i + 1]) && w[i + 1] != 'y'))) {
			out.kana += U'ん';
			out.ph += U'n';
			i++;
			continue;
		}
		// っ: a doubled consonant ("matte", "itchi" as "tch")
		if (i + 1 < n && !jp_vowel_letter(c) &&
		    (w[i + 1] == c || (c == 't' && i + 2 < n && w[i + 1] == 'c' && w[i + 2] == 'h'))) {
			out.kana += U'っ';
			out.ph += U'Q';
			i++;
			continue;
		}
		const Syl *best = nullptr;
		size_t len = 0;
		for (auto &s : SYLS) {
			size_t k = std::strlen(s.r);
			if (k > len && w.compare(i, k, s.r) == 0) {
				best = &s;
				len = k;
			}
		}
		if (!best)
			return false;
		out.kana += best->kana;
		out.ph += best->ph;
		syllable = true;
		i += len;
	}
	if (!syllable)
		return false;
	// long vowels: "ou", "uu" and a doubled vowel are one long one ("arigatou" -> ...toː; "deiru" keeps de-i)
	static const char32_t *LONG[][2] = {{U"ou", U"oː"}, {U"uu", U"uː"}, {U"aa", U"aː"},
					     {U"ii", U"iː"}, {U"ee", U"eː"}, {U"oo", U"oː"}};
	for (auto &l : LONG) {
		std::u32string f(l[0]), t(l[1]);
		for (size_t p = out.ph.find(f); p != std::u32string::npos; p = out.ph.find(f, p + t.size()))
			out.ph.replace(p, f.size(), t);
	}
	return true;
}

std::vector<bool> japanese(const std::vector<Tok> &toks, const Lexicon &lex)
{
	std::vector<bool> jp(toks.size(), false);
	Romaji r;
	auto shadowed = [](const std::string &w) {
		for (auto s : SHADOWED)
			if (w == s)
				return true;
		return false;
	};
	// a word no dictionary has that is all Japanese syllables ("shindeiru", "omae", "arigatou")
	for (size_t i = 0; i < toks.size(); i++)
		if (!toks[i].punct && toks[i].word.size() >= 2 && !lex.knows(toks[i].word) && romaji(toks[i].word, r))
			jp[i] = true;
	// and the shadowed ones beside them, as far as they go ("omae wa mou")
	for (bool more = true; more;) {
		more = false;
		for (size_t i = 0; i < toks.size(); i++) {
			if (jp[i] || toks[i].punct || !shadowed(toks[i].word))
				continue;
			bool by = (i > 0 && jp[i - 1]) || (i + 1 < toks.size() && jp[i + 1]);
			if (by) {
				jp[i] = true;
				more = true;
			}
		}
	}
	return jp;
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

// A Japanese word's sounds for a dictionary's model: Kokoro's take them as they are, eSpeak's (Piper)
// have no one-letter affricates and no ɸ
std::u32string jp_sounds(const std::u32string &ph, bool kokoro)
{
	std::u32string o;
	bool stressed = false;
	for (char32_t c : ph) {
		if (c == U'Q')
			continue;
		bool v = std::u32string(U"aiueo").find(c) != std::u32string::npos;
		if (v && !stressed && !kokoro) {
			o += U'ˈ';
			stressed = true;
		}
		if (kokoro)
			o += c;
		else if (c == U'ʧ')
			o += U"tʃ";
		else if (c == U'ʤ')
			o += U"dʒ";
		else if (c == U'ʦ')
			o += U"ts";
		else if (c == U'ɸ')
			o += U'f';
		else
			o += c;
	}
	return o;
}

std::vector<std::u32string> phonemes(const std::vector<Tok> &toks, const Lexicon &lex)
{
	Sentences s;
	std::vector<bool> jp = japanese(toks, lex);
	Romaji r;
	for (size_t i = 0; i < toks.size(); i++) {
		const Tok &k = toks[i];
		if (k.punct)
			s.punct(k.punct);
		else if (jp[i] && romaji(k.word, r))
			s.word(jp_sounds(r.ph, lex.kokoro));
		else
			s.word(u32(lex.say(k.word)));
	}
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
	std::vector<bool> jp = japanese(toks, espeak);
	Romaji r;
	for (size_t i = 0; i < toks.size(); i++) {
		const Tok &k = toks[i];
		if (k.punct) {
			s.punct(k.punct);
			continue;
		}
		if (jp[i] && romaji(k.word, r)) { // a Japanese word: as Japanese says it, in either preset
			std::u32string w = r.ph;
			w.erase(std::remove(w.begin(), w.end(), U'Q'), w.end());
			s.word(w);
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

namespace {
std::u32string run_kana(const std::string &w, const Lexicon &espeak)
{
	return to_kana(jp_word(u32(espeak.say(w)), w, true));
}
} // namespace

std::string katakana(const std::vector<Tok> &toks, const Lexicon &espeak)
{
	std::u32string o;
	bool word_before = false, jp_before = false;
	std::vector<bool> jp = japanese(toks, espeak);
	Romaji r;
	for (size_t i = 0; i < toks.size(); i++) {
		const Tok &k = toks[i];
		if (k.punct) {
			o += k.punct == ',' ? U"、" : k.punct == '!' ? U"！" : k.punct == '?' ? U"？" : U"。";
			word_before = jp_before = false;
			continue;
		}
		// a Japanese word in hiragana, as Japanese writes it; Japanese words run on without a "・"
		bool is_jp = jp[i] && romaji(k.word, r);
		std::u32string kana = is_jp ? r.kana
					    : to_kana(k.word == "the" ? U"za" : jp_word(u32(espeak.say(k.word)), k.word, true));
		if (kana.empty())
			continue;
		if (word_before && !(is_jp && jp_before))
			o += U'・';
		o += kana;
		word_before = true;
		jp_before = is_jp;
	}
	if (!o.empty() && std::u32string(U"。！？").find(o.back()) == std::u32string::npos)
		o += U'。';
	return u8(o);
}

} // namespace fe
