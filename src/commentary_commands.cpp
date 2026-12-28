// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// See src/commentary_commands.h. Compiled out under NDEBUG, like the
// commentary it serves.

#ifndef NDEBUG

#include "commentary_commands.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace ge::commentary::spoken {

namespace {

// Lower-case words of letters and digits; an apostrophe is dropped ("let's"
// is "lets"), anything else ends a word.
std::vector<std::string> split(std::string_view text) {
    std::vector<std::string> out;
    std::string word;
    const auto end = [&] {
        if (!word.empty()) out.push_back(std::move(word));
        word.clear();
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '\'') continue;
        if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80 &&
            static_cast<unsigned char>(text[i + 2]) == 0x99) {  // a curly apostrophe
            i += 2;
            continue;
        }
        // Letters outside ASCII stay as their bytes: they compare as written.
        if (c >= 0x80 || std::isalnum(c)) word += char(c < 0x80 ? std::tolower(c) : c);
        else end();
    }
    end();
    return out;
}

template <std::size_t N>
bool in(const std::array<std::string_view, N>& list, const std::string& w) {
    return std::find(list.begin(), list.end(), w) != list.end();
}

constexpr std::array<std::string_view, 4> kArticles{"a", "an", "the", "me"};
// Politeness and hesitation only. Words that join a remark to the last one
// ("so", "and", "right") mark talk: "so restart the game and ..." cut short.
constexpr std::array<std::string_view, 12> kBefore{
    "ok", "okay", "hey", "um", "uh", "er", "ah", "oh", "hmm", "now", "please", "lets"};
constexpr std::array<std::string_view, 3> kAfter{"please", "now", "thanks"};
// A number word is its place here; a tens word, ten times its place there.
constexpr std::array<std::string_view, 20> kNumbers{
    "zero", "one",    "two",    "three",    "four",     "five",    "six",     "seven",     "eight",    "nine",
    "ten",  "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"};
constexpr std::array<std::string_view, 10> kTens{
    "", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};
// A number's place in a key that has a slot for one.
constexpr char kSlot = '#';
// More digits than this is no count of anything a command takes.
constexpr std::size_t kMostDigits = 4;

// Fewer letters than this, and one of them off is another word.
constexpr std::size_t kNearLetters = 8;
// From this many, two may be off.
constexpr std::size_t kLongLetters = 12;

// Letters to add, drop or change to turn one into the other.
std::size_t lettersOff(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t up = row[j];
            row[j] = std::min({up + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = up;
        }
    }
    return row[b.size()];
}

std::string lastWord(std::string_view text) {
    std::vector<std::string> w = split(text);
    while (!w.empty() && in(kAfter, w.back())) w.pop_back();
    return w.empty() ? std::string{} : w.back();
}

} // namespace

std::string spelt(std::string_view text) {
    std::vector<std::string> w = split(text);
    std::size_t from = 0, to = w.size();
    for (;;) {
        if (from < to && in(kBefore, w[from])) ++from;
        else if (from + 1 < to && (w[from] == "can" || w[from] == "could") && w[from + 1] == "you") from += 2;
        else break;
    }
    for (;;) {
        if (to > from && in(kAfter, w[to - 1])) --to;
        else if (to > from + 1 && w[to - 2] == "thank" && w[to - 1] == "you") to -= 2;
        else break;
    }
    const auto place = [](const auto& list, const std::string& word) {
        return word.empty() ? list.size() : std::size_t(std::find(list.begin(), list.end(), word) - list.begin());
    };
    std::string out;
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    // Two numbers said one after the other stay two: "ten twenty" is not
    // 1020, and "1.5" (which comes here as 1 and 5) is not 15.
    const auto add = [&](const std::string& word) {
        if (!out.empty() && digit(out.back()) && digit(word.front())) out += '.';
        out += word;
    };
    for (std::size_t i = from; i < to; ++i) {
        if (in(kArticles, w[i])) continue;
        if (const std::size_t tens = place(kTens, w[i]); tens < kTens.size()) {
            // "twenty five" is one number; "twenty" by itself is 20.
            const std::size_t units = i + 1 < to ? place(kNumbers, w[i + 1]) : kNumbers.size();
            const bool joined = units >= 1 && units <= 9;
            add(std::to_string(tens * 10 + (joined ? units : 0)));
            i += joined;
        } else if (const std::size_t n = place(kNumbers, w[i]); n < kNumbers.size()) {
            add(std::to_string(n));
        } else {
            add(w[i]);
        }
    }
    return out;
}

namespace {

// A spelt key with its one number as kSlot, and that number. "" when it has
// none, more than one, or one too long to be a count.
std::string slotted(const std::string& key, int* number = nullptr) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto first = std::find_if(key.begin(), key.end(), digit);
    const auto end = std::find_if_not(first, key.end(), digit);
    if (first == key.end() || std::find_if(end, key.end(), digit) != key.end()) return {};
    if (std::size_t(end - first) > kMostDigits) return {};
    if (number) *number = std::stoi(std::string(first, end));
    return std::string(key.begin(), first) + kSlot + std::string(end, key.end());
}

// What a phrase's text or a speaker's words are compared as: a phrase's slot
// is kSlot, and stays so; a number that was said is digits.
std::string keyOf(std::string_view text) {
    const std::size_t at = text.find(kNumberSlot);
    if (at == std::string_view::npos) return spelt(text);
    std::string plain(text);
    plain.replace(at, kNumberSlot.size(), " 0 ");
    return slotted(spelt(plain));
}

// Whether the key of what was said is the phrase, or (begins: could still
// become it).
bool is(const Phrase& p, const std::string& key, const std::string& slot, bool begins = false) {
    const std::string& said = p.numbered ? slot : key;
    if (said.empty()) return false;
    return begins ? p.key.starts_with(said) : p.key == said;
}

// Whether words that are this phrase may be the first of another command, or
// of the same one with a number: "take a video ... five seconds", "slow
// motion ... off". Only the end of the speech tells which was meant.
bool mayGoOn(const std::vector<Phrase>& phrases, const Phrase& p) {
    if (p.numbered && p.key.ends_with(kSlot)) return true;  // "level twenty ... five"
    return std::any_of(phrases.begin(), phrases.end(), [&](const Phrase& q) {
        return (q.id != p.id || (q.numbered && !p.numbered)) && q.key.size() > p.key.size() && q.key.starts_with(p.key);
    });
}

} // namespace

std::size_t slots(std::string_view text) {
    std::size_t n = 0;
    for (std::size_t at = text.find(kNumberSlot); at != std::string_view::npos;
         at = text.find(kNumberSlot, at + kNumberSlot.size()))
        ++n;
    return n;
}

int number(std::string_view words) {
    int n = -1;
    return slotted(spelt(words), &n).empty() ? -1 : n;
}

std::string filled(std::string_view text, int number) {
    std::string out(text);
    if (const std::size_t at = out.find(kNumberSlot); at != std::string::npos)
        out.replace(at, kNumberSlot.size(), number < 0 ? "N" : std::to_string(number));
    return out;
}

Phrase phrase(std::string id, std::string text, bool disruptive) {
    Phrase p;
    p.key = keyOf(text);
    p.numbered = slots(text) > 0;
    p.id = std::move(id);
    p.text = std::move(text);
    p.disruptive = disruptive;
    return p;
}

bool distinct(std::string_view phrase) {
    const std::string key = spelt(phrase);
    if (key.size() >= 7) return true;
    std::size_t words = 0;
    for (const std::string& w : split(phrase)) words += !spelt(w).empty();
    return words >= 2;
}

const Phrase* match(const std::vector<Phrase>& phrases, std::string_view words) {
    const std::string key = keyOf(words);
    if (key.empty()) return nullptr;
    // The words as they are, before a number in them is read as a slot's:
    // "step 1 frame" is its own phrase.
    auto it = std::find_if(phrases.begin(), phrases.end(), [&](const Phrase& p) { return p.key == key; });
    if (it == phrases.end()) {
        const std::string slot = slotted(key);
        it = std::find_if(phrases.begin(), phrases.end(), [&](const Phrase& p) { return p.numbered && is(p, key, slot); });
    }
    return it == phrases.end() ? nullptr : &*it;
}

const Phrase* nearest(const std::vector<Phrase>& phrases, std::string_view words) {
    const std::string key = spelt(words);
    if (key.size() < kNearLetters) return nullptr;
    const std::string slot = slotted(key);
    const Phrase* best = nullptr;
    std::size_t bestOff = 0, otherOff = SIZE_MAX;  // letters off, and the nearest of another command
    for (const Phrase& p : phrases) {
        if (p.numbered && slot.empty()) continue;  // no number was said for it
        const std::size_t off = lettersOff(p.numbered ? slot : key, p.key);
        if (!best || off < bestOff) {
            if (best && best->id != p.id) otherOff = std::min(otherOff, bestOff);
            best = &p;
            bestOff = off;
        } else if (p.id != best->id) {
            otherOff = std::min(otherOff, off);
        }
    }
    if (!best || best->key.size() < kNearLetters || best->key.front() != key.front()) return nullptr;
    if (bestOff >= otherOff || bestOff > (best->key.size() < kLongLetters ? 1u : 2u)) return nullptr;
    return bestOff < 2 || lettersOff(lastWord(words), lastWord(best->text)) < 2 ? best : nullptr;
}

void Judge::begin(int heldMs) {
    *this = {};
    lengthMs_ = heldMs;
}

void Judge::audio(bool speech) {
    if (!over_) {
        lengthMs_ += 10;
        if (speech && !awaiting()) speechAfterAnswer_ = true;
    }
    quietMs_ = speech ? 0 : quietMs_ + 10;
}

void Judge::ended(std::uint64_t now) {
    over_ = true;
    overAt_ = now;
}

void Judge::words(std::vector<std::string> readings, bool last) {
    if (!awaiting()) return;
    std::erase(readings, std::string{});
    if (!readings.empty()) readings_ = std::move(readings);
    // Android can finish with an empty final after giving its words in partials.
    if (last) answer_ = readings_.empty() ? Answer::Empty : Answer::Final;
}

std::string Judge::readings() const {
    std::string out;
    for (const std::string& r : readings_) out += (out.empty() ? "\"" : ", \"") + r + "\"";
    return out.empty() ? "\"\"" : out;
}

void Judge::failed() {
    if (awaiting()) answer_ = Answer::Failed;
}

bool Judge::timedOut(std::uint64_t now) const {
    return awaiting() && (over_ ? now - overAt_ >= kAnswerMs : lengthMs_ >= kMostMs + int(kAnswerMs));
}

Judge::Verdict Judge::verdict(const std::vector<Phrase>& phrases, std::uint64_t now) const {
    // A reading carried past the length limit is about a note, even if it
    // still spells an exact command when the speaker next falls quiet.
    if (lengthMs_ >= kMostMs) {
        if (!readings_.empty()) return Verdict::Note;
        if (broke() || timedOut(now)) return Verdict::Unheard;
    } else if (const Phrase* p = exact(phrases); p && (over_ || (quietMs_ >= kQuietMs && !p->disruptive &&
                                                                         !mayGoOn(phrases, *p)))) {
        return Verdict::Command;
    }
    if (!over_ || (awaiting() && !timedOut(now))) return Verdict::Waiting;
    if (lengthMs_ < kMostMs && !speechAfterAnswer_ && answer_ == Answer::Final && nearest(phrases, heard()))
        return Verdict::Command;
    return talk(phrases) ? Verdict::Note : Verdict::Unheard;
}

Judge::Verdict Judge::cutShort(const std::vector<Phrase>& phrases, std::uint64_t now) const {
    const Verdict settled = verdict(phrases, now);
    if (settled != Verdict::Waiting) return settled;
    return talk(phrases) ? Verdict::Note : Verdict::Unheard;
}

// The recogniser's own words say this is neither a command nor the first
// words of one.
bool Judge::talk(const std::vector<Phrase>& phrases) const {
    if (readings_.empty()) return false;
    if (speechAfterAnswer_) return true;
    const std::string key = spelt(heard());
    if (key.empty()) return answered();  // "okay": a whole remark only once it is known to be whole
    const std::string slot = slotted(key);
    return std::none_of(phrases.begin(), phrases.end(), [&](const Phrase& p) {
        return p.key.starts_with(key) || is(p, key, slot, /*begins=*/true);
    });
}

// The likeliest reading at any time; the others once they are final.
const Phrase* Judge::exact(const std::vector<Phrase>& phrases) const {
    if (speechAfterAnswer_) return nullptr;
    for (std::size_t i = 0; i < (answer_ == Answer::Final ? readings_.size() : std::min<std::size_t>(1, readings_.size())); ++i)
        if (const Phrase* p = match(phrases, readings_[i])) return p;
    return nullptr;
}

int Judge::number(const std::vector<Phrase>& phrases) const {
    const Phrase* p = command(phrases);
    if (!p || !p->numbered) return -1;
    for (const std::string& r : readings_)
        if (match(phrases, r) == p) return spoken::number(r);
    return spoken::number(heard());
}

const Phrase* Judge::command(const std::vector<Phrase>& phrases) const {
    if (speechAfterAnswer_) return nullptr;
    const Phrase* p = exact(phrases);
    return p || answer_ != Answer::Final ? p : nearest(phrases, heard());
}

} // namespace ge::commentary::spoken

#endif  // NDEBUG
