// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Who the app channel serves (peer_proof.h). The dial-in test drives the
// same rules over a socket.

#include "peer_proof.h"

#include <doctest.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>
#include <sstream>

#include <cstring>
#include <set>

#ifndef NDEBUG

using namespace ge::appchannel::peer;

namespace {
const unsigned char* seed(const char (&s)[33]) { return reinterpret_cast<const unsigned char*>(s); }
constexpr const char* kNonce = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
} // namespace
TEST_CASE("launch proof: report malformed key length without key material") {
    std::ostringstream output;
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(output);
    auto logger = std::make_shared<spdlog::logger>("launch-test", sink);
    logger->set_level(spdlog::level::debug);
    auto previous = spdlog::default_logger();
    spdlog::set_default_logger(logger);
    auto proof = launchProof("fixture", kNonce, "com.example.g", false);
    spdlog::set_default_logger(previous);
    CHECK(proof.empty());
    CHECK(output.str().find("length 7") != std::string::npos);
    CHECK(output.str().find("fixture") == std::string::npos);
}


TEST_CASE("launch proof: same HMAC as Spyder, only on the launch leg") {
    const std::string token = "0123456789abcdef0123456789abcdef";
    CHECK(launchProof(token, kNonce, "com.example.g", false) ==
          "18a2a0295573543209c8c14dab20e104494f8cf9fc43367904d40ee0325fd2e3");
    CHECK(launchProof(token, kNonce, "com.example.g", true).empty());
    CHECK(launchProof("", kNonce, "com.example.g", false).empty());
}

// The same seed, statement, key and signature as spyder's
// TestPeerProofVector: Go signs what this verifies.
TEST_CASE("peer proof: spyder's signature verifies, and only as signed") {
    const std::string key = "67362bc263cdb75b4325aade6fa12c7a512de80070edd785ef2f546bba3a0814";
    const std::string sig =
        "d5c35d4a482ab90ddaa5bb3560009b133fed19f782ded53a8cec4b16476646949ac620b523ccae130fd7ed5085742c261fe9e1c090051971b9e6d63d0795a700";
    CHECK(publicKeyForTest(seed("spyder peer proof test seed 32b!")) == key);
    CHECK(verify(key, kDialInTailnet, "com.example.g", kNonce, sig));

    // Another role, app, nonce or key: refused.
    CHECK_FALSE(verify(key, kLaunch, "com.example.g", kNonce, sig));
    CHECK_FALSE(verify(key, kDialInLocal, "com.example.g", kNonce, sig));
    CHECK_FALSE(verify(key, kDialInTailnet, "com.example.h", kNonce, sig));
    std::string other = kNonce;
    other.back() = 'e';
    CHECK_FALSE(verify(key, kDialInTailnet, "com.example.g", other, sig));
    CHECK_FALSE(verify(publicKeyForTest(seed("another Mac's spyder, not this 1")), kDialInTailnet, "com.example.g", kNonce, sig));
    // Malformed: refused, never read past.
    std::string bent = sig;
    bent[5] = bent[5] == '0' ? '1' : '0';
    CHECK_FALSE(verify(key, kDialInTailnet, "com.example.g", kNonce, bent));
    CHECK_FALSE(verify(key, kDialInTailnet, "com.example.g", kNonce, sig.substr(2)));
    CHECK_FALSE(verify(key, kDialInTailnet, "com.example.g", kNonce, ""));
    CHECK_FALSE(verify("", kDialInTailnet, "com.example.g", kNonce, sig));
    CHECK_FALSE(verify("zz" + key.substr(2), kDialInTailnet, "com.example.g", kNonce, sig));
    CHECK_FALSE(verify(key, kDialInTailnet, "com.example.g", "", sig));
}

TEST_CASE("peer proof: a nonce is 32 bytes of hex and never the same") {
    std::set<std::string> seen;
    for (int i = 0; i < 100; ++i) {
        const std::string n = freshNonce();
        CHECK(n.size() == 64);
        CHECK(n.find_first_not_of("0123456789abcdef") == std::string::npos);
        seen.insert(n);
    }
    CHECK(seen.size() == 100);
}

TEST_CASE("peer proof: what each peer is served") {
    struct Row { const char* what; bool key; std::string_view role; bool dialIn, served, voice; };
    for (const Row& r : {
             Row{"dial-in, proved, known to the tailnet", true, kDialInTailnet, true, true, true},
             Row{"dial-in, proved, over USB or a listed address", true, kDialInLocal, true, true, false},
             Row{"dial-in, no proof", true, "", true, false, false},
             Row{"dial-in, a launch's proof relayed to it", true, kLaunch, true, false, false},
             Row{"dial-in, build without a key", false, "", true, false, false},
             Row{"launch, proved", true, kLaunch, false, true, false},
             Row{"launch, no proof, build with a key", true, "", false, false, false},
             Row{"launch, a dial-in's proof", true, kDialInTailnet, false, false, false},
             Row{"launch, build without a key", false, "", false, true, false},
         }) {
        CAPTURE(r.what);
        const Grant g = grant(r.key, r.role, r.dialIn);
        CHECK(g.served == r.served);
        CHECK(g.voice == r.voice);
        // The powers, by name; one never thought of here is closed too.
        CHECK(refusal(g, "ping") == nullptr);
        for (const char* m : {"input_inject", "screenshot_app", "state_query", "save_state", "restore_state", "tweak_set",
                              "quit", "review_step", "commentary_status", "a_game_method_of_its_own"}) {
            CAPTURE(m);
            CHECK((refusal(g, m) == nullptr) == r.served);
        }
        for (const char* m : {"commentary_heard", "commentary_set", "commentary_feed", "commentary_later_addition"}) {
            CAPTURE(m);
            CHECK((refusal(g, m) == nullptr) == r.voice);
        }
    }
}

#endif  // NDEBUG
