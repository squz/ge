// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// See peer_proof.h. Compiled out entirely under NDEBUG, Monocypher with it.

#ifndef NDEBUG

// Monocypher (vendor/LICENSE.monocypher), in this one object only: no other
// part of ge uses it, and a release build must not carry it. It goes first,
// with its curve point type renamed: it is called `ge`.
#define ge monocypher_ge
#include "../vendor/src/monocypher.c"
#undef FOR
#include "../vendor/src/monocypher-ed25519.c"
#undef ge
#undef FOR
#undef COPY
#undef ZERO
#undef WIPE_BUFFER
#undef WIPE_CTX

#include "peer_proof.h"
#include <picosha2.h>
#include <spdlog/spdlog.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <random>

namespace ge::appchannel::peer {

namespace {

constexpr char kHex[] = "0123456789abcdef";

std::string hex(const std::uint8_t* p, std::size_t n) {
    std::string out;
    out.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(kHex[p[i] >> 4]);
        out.push_back(kHex[p[i] & 15]);
    }
    return out;
}

template <std::size_t N>
bool unhex(std::string_view s, std::array<std::uint8_t, N>& out) {
    if (s.size() != N * 2) return false;
    const auto digit = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < N; ++i) {
        const int hi = digit(s[i * 2]), lo = digit(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = std::uint8_t(hi << 4 | lo);
    }
    return true;
}

bool starts(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

} // namespace

std::string freshNonce() {
    // The system's own generator on every platform ge builds for (getentropy,
    // arc4random or /dev/urandom), not a seeded sequence.
    std::random_device rd;
    std::array<std::uint8_t, 32> b;
    for (std::size_t i = 0; i < b.size(); i += 4) {
        const std::uint32_t r = rd();
        std::memcpy(b.data() + i, &r, 4);
    }
    return hex(b.data(), b.size());
}

std::string launchProof(std::string_view token, std::string_view nonce, std::string_view bundleId, bool dialIn) {
    if (dialIn || token.empty()) return {};
    // HMAC-SHA256 (RFC 2104). Spyder provides exactly 32 ASCII hex characters,
    // shorter than one SHA-256 block. Use those bytes directly as the key.
    if (token.size() != 32) {
        spdlog::debug("appchannel: launch key length {}, expected 32", token.size());
        return {};
    }
    constexpr size_t block = 64;
    std::string inner(block, 0x36), outer(block, 0x5c);
    for (size_t i = 0; i < token.size(); ++i) {
        inner[i] ^= token[i];
        outer[i] ^= token[i];
    }
    inner += nonce;
    inner += bundleId;
    outer.resize(block + picosha2::k_digest_size);
    picosha2::hash256(inner, outer.begin() + block, outer.end());
    return picosha2::hash256_hex_string(outer);
}

std::string statement(std::string_view role, std::string_view bundleId, std::string_view nonce) {
    std::string s = "spyder app-channel peer v1\n";
    for (const std::string_view part : {role, bundleId, nonce}) {
        s += part;
        s += '\n';
    }
    return s;
}

bool verify(std::string_view keyHex, std::string_view role, std::string_view bundleId,
            std::string_view nonce, std::string_view sigHex) {
    std::array<std::uint8_t, 32> key;
    std::array<std::uint8_t, 64> sig;
    if (!unhex(keyHex, key) || !unhex(sigHex, sig) || nonce.empty()) return false;
    const std::string msg = statement(role, bundleId, nonce);
    return crypto_ed25519_check(sig.data(), key.data(),
                                reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()) == 0;
}

Grant grant(bool hasKey, std::string_view provenRole, bool dialIn) {
    // The dial-in address is a name looked up on whatever network the phone
    // is on: nothing at all without the proof, key or no key.
    if (dialIn) return {starts(provenRole, "dial-in:"), provenRole == kDialInTailnet};
    // A launch names its own channel, and whoever can launch a dev build with
    // an address (adb's shell, the parent process) can already drive it. That
    // is enough for a build with no key (desktop, simulator, a lab iPhone);
    // one that has a key holds a launch to it too. Never the voice: a launch
    // may name any listener.
    return {!hasKey || provenRole == kLaunch, false};
}

const char* refusal(const Grant& g, std::string_view method) {
    // A liveness echo of the clock; everything else is a power.
    if (method == "ping") return nullptr;
    if (!g.served)
        return "refused: the peer has not proved it is the spyder this build was made for "
               "(a spyder too old to sign, another Mac's, or a build made without its key)";
    if (!g.voice && starts(method, "commentary_") && method != "commentary_status")
        return "refused: spoken commentary is only for the spyder this build dials itself, over the tailnet";
    return nullptr;
}

std::string publicKeyForTest(const unsigned char seed[32]) {
    std::uint8_t s[32], secret[64], pub[32];
    std::memcpy(s, seed, 32);
    crypto_ed25519_key_pair(secret, pub, s);
    return hex(pub, 32);
}

std::string signForTest(const unsigned char seed[32], std::string_view message) {
    std::uint8_t s[32], secret[64], pub[32], sig[64];
    std::memcpy(s, seed, 32);
    crypto_ed25519_key_pair(secret, pub, s);
    crypto_ed25519_sign(sig, secret, reinterpret_cast<const std::uint8_t*>(message.data()), message.size());
    return hex(sig, 64);
}

}  // namespace ge::appchannel::peer

#endif  // NDEBUG
