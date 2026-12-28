// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// "Take a video ten seconds": a short clip of the game's own frames, asked for
// by voice while play-testing (docs/commentary.md). The render host hands the
// recorder a small copy of a frame thirty times a second; the recorder turns
// each into I420 and gives it to the platform's encoder on a thread of its
// own, so the game thread only ever pays for the copy. Debug builds only.
//
//   idle -> filming (start; the first frame opens the encoder)
//        -> ending (its frames are still being written) -> idle
//
// One object is one recording: what was asked for (Take), its frames and its
// encoder live in it from start() until Done has returned, and nothing about
// a recording is kept anywhere else. There is one at a time, and until it has
// ended completely another is refused, so an answer that comes late cannot be
// taken for the next one's.
//
// A clip is as long as was asked for, by the clock: a game that draws on
// demand and drew little still gets a clip of that length, its last frame
// held to the end. It ends early, and says why, when the encoder fails, when
// no frame is drawn at all, when the frame changes shape (a fold, a turn),
// when the game leaves the screen, or when the file is as big as can be sent.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ge::commentary::clip {

inline constexpr int kDefaultSeconds = 10;  // "take a video" with no number
inline constexpr int kMaxSeconds = 30;
inline constexpr int kFps = 30;
inline constexpr int kMaxSide = 960;          // the longer side, in pixels
inline constexpr int kBitrate = 1'500'000;    // 30 s is under 6 MB
// The most a clip may weigh to be sent: under the app channel's 16 MB frame.
inline constexpr std::size_t kMaxBytes = std::size_t(12) << 20;
// A recording ends when its file has come this near to that: room for what
// the encoder still holds and the file's index.
inline constexpr std::size_t kSpareBytes = std::size_t(1) << 20;
// Frames waiting for the encoder. One more is dropped, not queued.
inline constexpr int kMaxWaiting = 3;
// With no frame drawn this long after the command, there is nothing to film.
inline constexpr std::uint64_t kFirstFrameMs = 3000;

struct Size {
    int w = 0, h = 0;
    bool operator==(const Size&) const = default;
};

// The clip's size for a frame of w by h: no side over kMaxSide, both even
// (H.264 4:2:0), the shape kept.
Size fit(int w, int h);

// The length to record for what was asked: none (below 0) is kDefaultSeconds,
// and it is 1 at least and kMaxSeconds at most.
int seconds(int asked);

// RGBA8, top-down, of any size, as planar I420 (BT.601, video range) of size
// `out`, sampled to the nearest pixel.
void toI420(const std::uint8_t* rgba, int w, int h, Size out, std::vector<std::uint8_t>& i420);

// The platform's H.264 encoder and MP4 writer. All calls come from one thread.
class Encoder {
public:
    virtual ~Encoder() = default;
    virtual bool begin(const std::string& path, Size size, int fps, int bitrate, std::string& why) = 0;
    virtual bool frame(const std::uint8_t* i420, std::size_t bytes, std::int64_t ptsUs, std::string& why) = 0;
    // Finish the file. False: it is not playable, and is removed.
    virtual bool end(std::string& why) = 0;
    virtual void abandon() = 0;
};

// This device's, or nullptr and why not (commentary_clip_android.cpp, or the
// stub where there is none yet).
std::unique_ptr<Encoder> deviceEncoder(std::string& why);

// What was asked for. It never changes: whoever holds it knows which
// recording it is about.
struct Take {
    std::string name;       // unique: no two recordings share one (clipName)
    std::string path;       // where its file goes; nothing is there yet
    int seconds = 0;        // as filmed: what was asked, within the limits
    std::int64_t tMs = 0;   // when it was asked for, audio time
};

// A file name no other recording has, in this run of the app or another:
// "playtest-clip-20261228-221442-9f3a01c7.mp4".
std::string clipName();

// Whether clipName() made this name, now ("playtest-clip-" then
// YYYYMMDD-HHMMSS- then eight lowercase hex digits, ".mp4") or in the
// builds that numbered them ("playtest-clip-0.mp4" to "-4.mp4"). Only these
// are prune()'s to delete: a name merely like them is somebody else's.
bool isClipName(std::string_view name);

// Of the files clipName() named in `dir`, keep the `most` last written, and
// `keep` whatever its age. Nothing else in there is touched.
void prune(const std::string& dir, const std::string& keep, std::size_t most);

struct Result {
    std::shared_ptr<const Take> take;  // the recording this is about
    bool ok = false;
    std::string why;       // when not ok, or when it ended early
    int ms = 0;            // how long the clip is
    int frames = 0;        // encoded
    int dropped = 0;       // the encoder was behind
    Size size;
};

class Recorder {
public:
    using Make = std::function<std::unique_ptr<Encoder>(std::string& why)>;
    // Runs a job after the ones before it, off the game thread.
    using Run = std::function<void(std::function<void()>)>;
    using Done = std::function<void(Result)>;  // on Run's thread

    Recorder(Make make, Run run, Done done);

    // The calls below are the game thread's.

    // Begin a recording; take.seconds is brought within the limits. False,
    // and why: the last one is not over.
    bool start(Take take, std::uint64_t nowMs, std::string& why);
    // Whether this frame, fw by fh, is one to film, and at what size.
    bool wants(std::uint64_t nowMs, int fw, int fh, Size& ask);
    // The frame wants() asked for. Any size: it is fitted to the clip's.
    void frame(const std::uint8_t* rgba, int w, int h, std::uint64_t nowMs);
    // Each tick of the run loop: ends the clip when its time is up.
    void tick(std::uint64_t nowMs);
    // End it now and keep what there is. False: none is being filmed.
    bool stop(std::uint64_t nowMs);
    // The run loop is about to stop, or has been stopped, for `why`: end it
    // as of the last tick, so no time the game did not run is in it.
    bool suspend(std::string why);
    // Drop it: no file, and Done is not called.
    void abandon();

    // Whole seconds still to film, counting down to 1; -1 when not filming.
    int secondsLeft(std::uint64_t nowMs) const;
    bool recording() const { return phase() == Phase::Filming; }
    // It is filmed, and its file or its failure is still to come.
    bool ending() const { return phase() == Phase::Ending; }

private:
    enum class Phase { Filming, Ending, Over };
    struct Recording;

    Phase phase() const;
    Recording* filming() const;  // caller holds mu_
    // Caller holds mu_.
    void finish(const std::shared_ptr<Recording>& r, std::uint64_t endMs, std::string why);

    const Make make_;
    const Run run_;
    const Done done_;

    mutable std::mutex mu_;
    std::shared_ptr<Recording> now_;  // the last one started
};

} // namespace ge::commentary::clip
