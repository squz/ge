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
constexpr std::array<std::string_view, 11> kNumbers{
    "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten"};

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
    std::string out;
    for (std::size_t i = from; i < to; ++i) {
        if (in(kArticles, w[i])) continue;
        const auto n = std::find(kNumbers.begin(), kNumbers.end(), w[i]);
        out += n == kNumbers.end() ? w[i] : std::to_string(n - kNumbers.begin());
    }
    return out;
}

bool distinct(std::string_view phrase) {
    const std::string key = spelt(phrase);
    if (key.size() >= 7) return true;
    std::size_t words = 0;
    for (const std::string& w : split(phrase)) words += !spelt(w).empty();
    return words >= 2;
}

const Phrase* match(const std::vector<Phrase>& phrases, std::string_view words) {
    const std::string key = spelt(words);
    if (key.empty()) return nullptr;
    const auto it = std::find_if(phrases.begin(), phrases.end(), [&](const Phrase& p) { return p.key == key; });
    return it == phrases.end() ? nullptr : &*it;
}

const Phrase* nearest(const std::vector<Phrase>& phrases, std::string_view words) {
    const std::string key = spelt(words);
    if (key.size() < kNearLetters) return nullptr;
    const Phrase* best = nullptr;
    std::size_t bestOff = 0, otherOff = SIZE_MAX;  // letters off, and the nearest of another command
    for (const Phrase& p : phrases) {
        const std::size_t off = lettersOff(key, p.key);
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
    } else if (const Phrase* p = exact(phrases); p && (over_ || (quietMs_ >= kQuietMs && !p->disruptive))) {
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
    return std::none_of(phrases.begin(), phrases.end(), [&](const Phrase& p) { return p.key.starts_with(key); });
}

// The likeliest reading at any time; the others once they are final.
const Phrase* Judge::exact(const std::vector<Phrase>& phrases) const {
    if (speechAfterAnswer_) return nullptr;
    for (std::size_t i = 0; i < (answer_ == Answer::Final ? readings_.size() : std::min<std::size_t>(1, readings_.size())); ++i)
        if (const Phrase* p = match(phrases, readings_[i])) return p;
    return nullptr;
}

const Phrase* Judge::command(const std::vector<Phrase>& phrases) const {
    if (speechAfterAnswer_) return nullptr;
    const Phrase* p = exact(phrases);
    return p || answer_ != Answer::Final ? p : nearest(phrases, heard());
}

} // namespace ge::commentary::spoken

#endif  // NDEBUG
