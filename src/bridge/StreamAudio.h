// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// StreamAudio — server-build game audio capture (🎯T218).
//
// A server build (GE_SERVER_BUILD) runs headless on the host, but its game
// still opens SDL audio devices as it would on a phone. This unit makes sure
// none of that audio reaches the host's speakers and instead ships it to the
// session's player:
//
//   1. prepareHostAudio() (called first thing in runServer) selects SDL's
//      "dummy" audio driver, so the process never opens a CoreAudio output,
//      and pins the physical device format (48 kHz stereo F32, 10 ms blocks).
//   2. StreamAudio opens a "pacer" logical device on that dummy device before
//      the game opens its own. SDL mixes logical devices newest-first, so the
//      pacer's postmix callback runs last in every mix pass.
//   3. Every logical playback device the game opens gets a postmix tap that
//      adds its mix into the pass's accumulator. Devices registered through
//      ge::audio::registerDevice are tapped at registration; a periodic scan
//      taps any device the game opened without registering.
//   4. The pacer's callback paces the dummy device to real time (the dummy
//      driver's own sleep is integer milliseconds and drifts), stamps the
//      block, and hands it to an encoder thread, which Opus-encodes 10 ms
//      packets and passes SP2O payloads to the sink.
//
// Per session (🎯T163): each session is its own child process, so a
// process-wide capture is per-session. Broadcast mode (one shared world) fans
// the same audio out to every glass, as it does video.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace ge {

class StreamAudio {
public:
    // Receives one SP2O payload (AudioPacketHeader + codec bytes, no
    // MessageHeader). isConfig marks the AudioStreamConfig record, which the
    // sink must deliver to each audio wire before its first data packet.
    using Sink = std::function<void(const std::uint8_t* payload, std::size_t n,
                                    bool isConfig)>;
    // Whether any attached player wants audio. While false the encoder idles
    // (capture and pacing continue so game audio timing stays real-time).
    using Listening = std::function<bool()>;
    // Newest frame seq emitted (stamped into each packet; 0 = none).
    using FrameSeq = std::function<std::uint32_t()>;

    // Must run before any SDL audio initialisation in the process.
    static void prepareHostAudio();

    StreamAudio(Sink sink, Listening listening, FrameSeq frameSeq);
    ~StreamAudio();

    StreamAudio(const StreamAudio&) = delete;
    StreamAudio& operator=(const StreamAudio&) = delete;

    // Initialise SDL audio, open the pacer and start the encoder thread.
    // Returns false (and logs) if SDL audio is unavailable; the game then
    // simply has no audio on the glass.
    bool start();
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> i_;
};

} // namespace ge
