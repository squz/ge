// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Who is on the other end of the spyder app channel. Engine-internal;
// development builds only.
//
// The channel is a plain TCP socket to an address: the baked dial-in name, or
// one a launch injected. Whoever answers there can say it is spyder. So a dev
// build carries its Mac's spyder public key (ge_spyder_key, beside
// ge_spyder_dial), its hello carries a fresh nonce, and spyder's answer
// carries a signature over that nonce, the app's bundle id and the role the
// connection plays for spyder. Without a good signature the peer gets none
// of the powers the channel serves (docs/commentary.md, "Who may open it").
//
// A signature and not a shared key: an APK is readable by every app on the
// phone, so a key in it is no secret. The public key opens nothing.
#pragma once

#include <string>
#include <string_view>

namespace ge::appchannel::peer {

// What the connection is to spyder, which only spyder can say, and signs.
// Dial-in roles name who the dial-in port took the app for.
inline constexpr std::string_view kDialInTailnet = "dial-in:tailnet";    // a device proved by the tailnet
inline constexpr std::string_view kDialInLocal   = "dial-in:local";      // this Mac's loopback, or an address its owner listed
inline constexpr std::string_view kLaunch        = "launch";             // a channel spyder's launch injected

// 32 random bytes as lower-case hex; one per connection.
std::string freshNonce();

// Only the injected address may receive proof of this launch.
std::string launchProof(std::string_view token, std::string_view nonce, std::string_view bundleId, bool dialIn);

// The exact bytes spyder signs.
std::string statement(std::string_view role, std::string_view bundleId, std::string_view nonce);

// Whether sigHex (Ed25519, hex) is keyHex's signature on that statement.
// False for anything malformed, an empty key included.
bool verify(std::string_view keyHex, std::string_view role, std::string_view bundleId,
            std::string_view nonce, std::string_view sigHex);

// What a peer that answered the hello may do.
struct Grant {
    // The channel's ordinary powers: input, screenshots, state, tweaks, the
    // app's own methods, and what the app pushes (logs, perf).
    bool served = false;
    // The owner's voice: the heard lease and its siblings. Only the baked
    // dial-in to a spyder that knows this device by its tailnet identity.
    bool voice = false;
};

// key: the build's spyder key ("" when it carries none). provenRole: the role
// a good signature named, "" without one. dialIn: this is the standing dial-in
// connection, not a launch's.
Grant grant(bool hasKey, std::string_view provenRole, bool dialIn);

// Why `method` is refused under `g`, or nullptr when it is served. Closed by
// default: a method not known here needs `served`, and every commentary_*
// method but the read-only commentary_status needs `voice`.
const char* refusal(const Grant& g, std::string_view method);

#ifndef NDEBUG
// Tests: a key pair from a 32-byte seed, and its signature.
std::string publicKeyForTest(const unsigned char seed[32]);
std::string signForTest(const unsigned char seed[32], std::string_view message);
#endif

}  // namespace ge::appchannel::peer
