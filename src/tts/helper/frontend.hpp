// sintools-tts's text side: chat text -> words, numbers spelled out, usernames split, each word looked
// up in a pronouncing dictionary, and the Japanese-accent presets. No model code here, so it can be
// tested on its own (sintools-tts phon ...).
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace fe {

// One piece of a normalised message: a word ("pixel"), with its original spelling ("Pixel"), or a
// punctuation mark (",", ".", "!", "?") that ends a phrase.
struct Tok {
	std::string word, orig;
	char punct = 0;
};

// Chat text -> words and marks. Numbers are words ("42" -> "forty two", "3rd" -> "third",
// "$5" -> "five dollars"), "PixelWizard42" -> "pixel wizard forty two", links -> "link", emoji and
// other symbols dropped, "soooo" -> "soo".
std::vector<Tok> normalize(const std::string &utf8);

// The words and marks again as one line of text (for engines that read letters: Supertonic).
std::string join(const std::vector<Tok> &toks);

// A pronouncing dictionary: "word<TAB>ipa" (eSpeak's, made by tools/tts/make-lexicon.py) or
// "word p h o n e s" (Kokoro's, space-separated tokens).
struct Lexicon {
	std::unordered_map<std::string, std::string> m;
	bool load(const std::string &path);
	const std::string *get(const std::string &w) const;
	// A word's sounds, never empty: the dictionary's, or one found by taking off "'s"/"s", squashing
	// "soooo", splitting a compound ("pixelwizard") or, last, spelling it out letter by letter.
	std::string say(const std::string &w) const;
	bool kokoro = false; // the space-separated kind
	std::string letter(char c) const;
};

// The words as sounds, one string a sentence (each under ~300 codepoints), for engines that are given
// sounds: Kokoro and Piper. Words are separated by spaces and marks kept ("hˈɛloʊ, wˈɜːld!").
std::vector<std::u32string> phonemes(const std::vector<Tok> &toks, const Lexicon &lex);

// The Japanese-accent presets, on eSpeak sounds (any of our .lex files):
//   light:  English vowels kept; r/l -> a tapped r, th -> s/z, v -> b, a vowel after a final consonant
//   strong: every sound as Japanese has it (Japanese vowels, a vowel after every consonant)
// Kokoro speaks the result directly; katakana() writes the strong one for Supertonic's Japanese mode.
std::vector<std::u32string> accent(const std::vector<Tok> &toks, const Lexicon &espeak, bool strong);
// The words in katakana, as Japanese writes English loanwords ("thanks" -> "サンクス").
std::string katakana(const std::vector<Tok> &toks, const Lexicon &espeak);

std::u32string u32(const std::string &s);
std::string u8(const std::u32string &s);

} // namespace fe
