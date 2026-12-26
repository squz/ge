// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Spoken commands in play-test commentary (src/commentary.cpp,
// docs/commentary.md): which words are a command, and when a burst of speech
// is settled as a command or as a note. Plain arithmetic with no platform
// calls, so the unit tests run exactly what a device runs.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ge::commentary::spoken {

// ── Words ──────────────────────────────────────────────────────────────
//
// A command is heard only when it is the whole of what was said: "take a
// screenshot" is one, "we could take a screenshot of that" is play-test
// talk. Compared as spelt(): case, punctuation, articles, spacing ("screen
// shot") and a little politeness around the phrase ("okay, ... please") do
// not matter; every other word does.

// The phrase as compared: its words joined, without the parts above, and
// with one..ten as digits. "" when nothing is left.
std::string spelt(std::string_view text);

// Whether a phrase is long enough to be told from a stray word: two words,
// or one of at least seven letters.
bool distinct(std::string_view phrase);

struct Phrase {
    std::string id;     // the command it belongs to
    std::string text;   // as registered
    std::string key;    // spelt(text)
    bool disruptive = false;  // see Judge
};

// The command these words are, or nullptr.
const Phrase* match(const std::vector<Phrase>& phrases, std::string_view words);

// The command these words were probably meant as, when they are none exactly:
// a recogniser writes "Hi debug drawing" for "hide debug drawing". They must
// begin with the phrase's own letter, differ from it by one letter (two in a
// phrase of twelve or more, and then one at most in its last word, the one
// that says what is wanted), and be nearer to it than to any other command's.
// For a recogniser's last words only: half of one phrase is near to another.
const Phrase* nearest(const std::vector<Phrase>& phrases, std::string_view words);

// ── When a burst is settled ────────────────────────────────────────────
//
// The burst's audio is held on the device while the device's own recogniser
// writes it down, and settles one of three ways:
//
//   Command  the latest words are a command and the speaker has been quiet
//            for kQuietMs: at once, without waiting for the burst's end or
//            the recogniser's last word. One that costs the player something
//            (Phrase::disruptive) waits for the burst's end, 700 ms of quiet:
//            "restart the game ... takes too long" is talk.
//            Words that only come near a command, and the recogniser's second
//            thoughts about what it heard, wait for a final answer. If the
//            speaker carries on after the answer, the words describe only
//            part of the burst and go out as a note.
//   Note     talk: the recogniser's words cannot be a command or the start of
//            one, and it has finished, or the burst has run past any command
//            (kMostMs). The held audio then goes out.
//   Unheard  nobody can say it was not a command: the recogniser failed,
//            wrote nothing, did not answer kAnswerMs after the burst ended,
//            or got no further than a command's first words. It goes out as a
//            note, so no remark is lost, and the speaker is told that no
//            command was heard. There is no second recogniser: a command is
//            heard on the device or not at all.

class Judge {
public:
    enum class Verdict { Waiting, Command, Note, Unheard };

    static constexpr int kQuietMs = 300;
    static constexpr int kMostMs = 3500;
    static constexpr std::uint64_t kAnswerMs = 1500;

    // A burst began; heldMs of its audio is already held.
    void begin(int heldMs);
    // Ten milliseconds more of it. speech: the detector heard a voice in it.
    void audio(bool speech);
    // The detector says the burst is over. now: any millisecond clock.
    void ended(std::uint64_t now);
    // The recogniser's readings of the words so far, the likeliest first;
    // last: it will write no more.
    void words(std::vector<std::string> readings, bool last);
    // Failure ends the request without confirming its readings.
    void failed();
    // Stop waiting without granting any additional command eligibility.
    Verdict cutShort(const std::vector<Phrase>& phrases, std::uint64_t now) const;

    Verdict verdict(const std::vector<Phrase>& phrases, std::uint64_t now) const;

    // Its likeliest reading, and all of them for the log.
    std::string heard() const { return readings_.empty() ? std::string{} : readings_.front(); }
    std::string readings() const;
    // The command a Command verdict is about.
    const Phrase* command(const std::vector<Phrase>& phrases) const;
    // Milliseconds of audio since the last voiced frame.
    int quietMs() const { return quietMs_; }
    // And from its start to its end, or so far.
    int lengthMs() const { return lengthMs_; }
    bool over() const { return over_; }
    bool awaiting() const { return answer_ == Answer::Pending; }
    bool answered() const { return answer_ == Answer::Empty || answer_ == Answer::Final; }
    bool broke() const { return answer_ == Answer::Failed; }
    bool timedOut(std::uint64_t now) const;

private:
    const Phrase* exact(const std::vector<Phrase>& phrases) const;
    bool talk(const std::vector<Phrase>& phrases) const;

    std::vector<std::string> readings_;
    int lengthMs_ = 0;
    int quietMs_ = 0;
    enum class Answer { Pending, Empty, Final, Failed };
    Answer answer_ = Answer::Pending;
    bool speechAfterAnswer_ = false;
    bool over_ = false;
    std::uint64_t overAt_ = 0;
};

} // namespace ge::commentary::spoken
