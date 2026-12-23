// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The utterance state machine the Apple speech backend runs on
// (src/tts_state.h): a stop or a failure is final, and an engine callback that
// arrives after it, or for an older utterance, changes nothing. Android's
// GeTts.mark keeps the same rule in Java.

#include <doctest.h>

#ifndef NDEBUG

#include "tts_state.h"

namespace {
using ge::tts::platform::UtteranceState;
using S = UtteranceState;
}  // namespace

TEST_CASE("tts state: the happy path runs waiting, speaking, finished") {
    S m;
    m.begin(1);
    CHECK(m.startable(1));
    CHECK(m.started(1));
    CHECK(m.snapshot().state == S::Speaking);
    CHECK(m.finished(1));
    CHECK(m.snapshot().state == S::Finished);
}

TEST_CASE("tts state: an utterance already stopped is not started") {
    S m;
    m.begin(1);
    m.stop();  // the stop lands before the start block runs
    CHECK_FALSE(m.startable(1));
    CHECK(m.snapshot().state == S::Stopped);
}

TEST_CASE("tts state: no late callback leaves Stopped") {
    S m;
    m.begin(1);
    m.started(1);
    m.stop();
    CHECK_FALSE(m.started(1));
    CHECK_FALSE(m.finished(1));
    CHECK_FALSE(m.failed(1, "late"));
    CHECK(m.snapshot().state == S::Stopped);
    CHECK(m.snapshot().error.empty());
}

TEST_CASE("tts state: a stop before the engine started is not undone by didStart") {
    S m;
    m.begin(1);
    m.stop();
    CHECK_FALSE(m.started(1));
    CHECK_FALSE(m.finished(1));
    CHECK(m.snapshot().state == S::Stopped);
}

TEST_CASE("tts state: no late callback leaves Failed") {
    S m;
    m.begin(1);
    CHECK(m.failed(1, "no English voice"));
    CHECK_FALSE(m.started(1));
    CHECK_FALSE(m.finished(1));
    CHECK_FALSE(m.cancelled(1));
    m.stop();
    const auto s = m.snapshot();
    CHECK(s.state == S::Failed);
    CHECK(s.error == "no English voice");
}

TEST_CASE("tts state: a callback for a replaced utterance changes nothing") {
    S m;
    m.begin(1);
    m.started(1);
    m.begin(2);  // 1's cancel and finish arrive after 2 began
    CHECK_FALSE(m.cancelled(1));
    CHECK_FALSE(m.finished(1));
    CHECK(m.snapshot().id == 2);
    CHECK(m.snapshot().state == S::Waiting);
    CHECK(m.startable(2));
}

TEST_CASE("tts state: a finished utterance stays finished") {
    S m;
    m.begin(1);
    m.started(1);
    m.finished(1);
    m.stop();
    CHECK_FALSE(m.cancelled(1));
    CHECK(m.snapshot().state == S::Finished);
}

TEST_CASE("tts state: a bad-text failure carries its own reason") {
    S m;
    m.begin(1);
    CHECK(m.failed(1, "the text is not valid UTF-8"));
    CHECK(m.snapshot().error == "the text is not valid UTF-8");
}

#endif
