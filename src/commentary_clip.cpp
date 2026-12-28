// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#ifndef NDEBUG

#include "commentary_clip.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <random>
#include <utility>

#include <spdlog/spdlog.h>

namespace ge::commentary::clip {

namespace {

constexpr std::int64_t kFrameUs = 1'000'000 / kFps;
// A display's frames do not land on a thirtieth exactly: a frame this much
// early is still the next one.
constexpr std::uint64_t kEarlyMs = 5;

constexpr std::string_view kClipPrefix = "playtest-clip-", kClipSuffix = ".mp4";

// The builds that numbered clips kept this many, 0 to 4.
constexpr int kNumberedClips = 5;

} // namespace

Size fit(int w, int h) {
    if (w <= 0 || h <= 0) return {};
    const int longer = std::max(w, h);
    const auto side = [&](int v) {
        const int s = longer > kMaxSide ? int(std::int64_t(v) * kMaxSide / longer) : v;
        return std::max(2, s & ~1);
    };
    return {side(w), side(h)};
}

int seconds(int asked) { return asked < 0 ? kDefaultSeconds : std::clamp(asked, 1, kMaxSeconds); }

void toI420(const std::uint8_t* rgba, int w, int h, Size out, std::vector<std::uint8_t>& i420) {
    const std::size_t luma = std::size_t(out.w) * out.h, chroma = luma / 4;
    i420.resize(luma + 2 * chroma);
    std::uint8_t* y = i420.data();
    std::uint8_t* u = y + luma;
    std::uint8_t* v = u + chroma;
    std::vector<int> xs(std::size_t(out.w));
    for (int x = 0; x < out.w; ++x) xs[std::size_t(x)] = int(std::int64_t(x) * w / out.w) * 4;
    for (int oy = 0; oy < out.h; ++oy) {
        const std::uint8_t* row = rgba + std::size_t(std::int64_t(oy) * h / out.h) * std::size_t(w) * 4;
        const bool even = (oy & 1) == 0;
        for (int ox = 0; ox < out.w; ++ox) {
            const std::uint8_t* p = row + xs[std::size_t(ox)];
            const int r = p[0], g = p[1], b = p[2];
            *y++ = std::uint8_t((66 * r + 129 * g + 25 * b + 128 + (16 << 8)) >> 8);
            if (even && (ox & 1) == 0) {
                *u++ = std::uint8_t((-38 * r - 74 * g + 112 * b + 128 + (128 << 8)) >> 8);
                *v++ = std::uint8_t((112 * r - 94 * g - 18 * b + 128 + (128 << 8)) >> 8);
            }
        }
    }
}

std::string clipName() {
    // The time is for whoever looks in the folder; the random part is what
    // makes it no other's.
    std::random_device random;
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char when[32] = {}, id[16] = {};
    std::strftime(when, sizeof when, "%Y%m%d-%H%M%S-", &utc);
    std::snprintf(id, sizeof id, "%08x", unsigned(random()));
    return std::string(kClipPrefix) + when + id + std::string(kClipSuffix);
}

bool isClipName(std::string_view name) {
    if (!name.starts_with(kClipPrefix) || !name.ends_with(kClipSuffix)) return false;
    name.remove_prefix(kClipPrefix.size());
    name.remove_suffix(kClipSuffix.size());
    if (name.size() == 1) return name[0] >= '0' && name[0] < '0' + kNumberedClips;
    // The exact shape clipName() prints: "%Y%m%d-%H%M%S-" then "%08x".
    constexpr std::string_view shape = "dddddddd-dddddd-xxxxxxxx";
    if (name.size() != shape.size()) return false;
    for (std::size_t i = 0; i < shape.size(); ++i) {
        const char c = name[i];
        const bool digit = c >= '0' && c <= '9';
        switch (shape[i]) {
            case 'd': if (!digit) return false; break;
            case 'x': if (!digit && !(c >= 'a' && c <= 'f')) return false; break;
            default: if (c != shape[i]) return false;
        }
    }
    return true;
}

void prune(const std::string& dir, const std::string& keep, std::size_t most) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<std::pair<fs::file_time_type, fs::path>> others;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        std::error_code one;
        if (name == keep || !isClipName(name) || !it->is_regular_file(one) || it->is_symlink(one)) continue;
        const auto at = it->last_write_time(one);
        if (!one) others.emplace_back(at, it->path());
    }
    std::sort(others.begin(), others.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (std::size_t i = most > 0 ? most - 1 : 0; i < others.size(); ++i) {
        std::error_code gone;
        if (!fs::remove(others[i].second, gone) && gone)
            SPDLOG_WARN("commentary: an old clip {} could not be cleared away: {}", others[i].second.string(),
                        gone.message());
    }
}

// One recording, all of it. The jobs on Run's thread hold it, so it outlives
// whatever the game thread does next.
struct Recorder::Recording {
    Recording(Take t, std::uint64_t now)
        : take(std::make_shared<const Take>(std::move(t))), armedAt(now), tickAt(now) {}

    std::uint64_t allMs() const { return std::uint64_t(take->seconds) * 1000; }
    std::uint64_t goneMs(std::uint64_t now) const {
        return begun && now > firstAt ? std::min(allMs(), now - firstAt) : 0;
    }
    int secondsLeft(std::uint64_t now) const { return std::max(1, int((allMs() - goneMs(now) + 999) / 1000)); }

    const std::shared_ptr<const Take> take;
    std::atomic<Phase> phase{Phase::Filming};

    // Under Recorder::mu_.
    const std::uint64_t armedAt;
    std::uint64_t tickAt, firstAt = 0, lastAt = 0;
    bool begun = false;
    Size frame, size;
    int dropped = 0;

    // Between the two threads.
    std::atomic<int> waiting{0};
    std::atomic<bool> broke{false}, full{false};

    // Run's thread only.
    std::unique_ptr<Encoder> enc;
    std::vector<std::uint8_t> i420;
    std::int64_t lastPtsUs = -1;
    int frames = 0;
    bool failed = false;
    bool mine = false;  // the file at the path, if there is one, is this recording's
    std::string why;

    void fail(std::string because) {
        failed = true;
        why = std::move(because);
        broke = true;
    }
    void open(const Make& make) {
        std::error_code ec;
        if (std::filesystem::exists(std::filesystem::symlink_status(take->path, ec)))
            return fail("there is a file in its place already");
        mine = true;
        std::string because;
        enc = make(because);
        if (!enc || !enc->begin(take->path, size, kFps, kBitrate, because))
            fail(because.empty() ? "no encoder" : because);
    }
    void add(const std::vector<std::uint8_t>& rgba, int w, int h, std::int64_t ptsUs) {
        --waiting;
        // Two frames in one millisecond cannot share a time.
        if (failed || ptsUs <= lastPtsUs) return;
        toI420(rgba.data(), w, h, size, i420);
        std::string because;
        if (!enc->frame(i420.data(), i420.size(), ptsUs, because)) return fail(std::move(because));
        lastPtsUs = ptsUs;
        ++frames;
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(take->path, ec);
        if (!ec && bytes >= kMaxBytes - kSpareBytes) full = true;
    }
    // Give up the encoder and what it wrote.
    void drop() {
        if (enc) enc->abandon();
        enc.reset();
        std::error_code ec;
        if (std::exchange(mine, false)) std::filesystem::remove(take->path, ec);
    }
    Result close(std::string early, std::int64_t endUs, int framesDropped) {
        Result r;
        r.take = take;
        r.dropped = framesDropped;
        r.size = size;
        r.why = failed ? why : std::move(early);
        if (failed || !enc || frames == 0) {
            if (r.why.empty()) r.why = "no frame was drawn";
            drop();
            return r;
        }
        // The last frame stays up to the end, so the clip is as long as the
        // time it covers however few frames were drawn. When it cannot, the
        // clip is shorter than was filmed, and that is said.
        if (std::string because; lastPtsUs < endUs - 2 * kFrameUs) {
            if (enc->frame(i420.data(), i420.size(), endUs - kFrameUs, because)) {
                lastPtsUs = endUs - kFrameUs;
                ++frames;
            } else {
                r.why = because.empty() ? "the encoder would not hold the last frame" : because;
            }
        }
        std::string because;
        r.ok = enc->end(because);
        r.ms = int((lastPtsUs + kFrameUs) / 1000);
        r.frames = frames;
        if (r.ok) {
            enc.reset();
            return r;
        }
        r.why = because.empty() ? "the encoder did not finish" : because;
        drop();
        return r;
    }
};

Recorder::Recorder(Make make, Run run, Done done)
    : make_(std::move(make)), run_(std::move(run)), done_(std::move(done)) {}

Recorder::Phase Recorder::phase() const {
    std::lock_guard lk(mu_);
    return now_ ? now_->phase.load() : Phase::Over;
}

Recorder::Recording* Recorder::filming() const {
    return now_ && now_->phase == Phase::Filming ? now_.get() : nullptr;
}

bool Recorder::start(Take take, std::uint64_t nowMs, std::string& why) {
    std::lock_guard lk(mu_);
    if (const Recording* r = filming()) {
        why = "Already recording: " + std::to_string(r->secondsLeft(nowMs)) + " s left";
        return false;
    }
    if (now_ && now_->phase != Phase::Over) {
        why = "Still saving the last video: say it again";
        return false;
    }
    take.seconds = clip::seconds(take.seconds);
    now_ = std::make_shared<Recording>(std::move(take), nowMs);
    return true;
}

bool Recorder::wants(std::uint64_t nowMs, int fw, int fh, Size& ask) {
    std::lock_guard lk(mu_);
    Recording* r = filming();
    if (!r || fw <= 0 || fh <= 0) return false;
    if (!r->begun) {
        r->frame = {fw, fh};
        r->size = fit(fw, fh);
    } else if (r->frame != Size{fw, fh}) {
        finish(now_, nowMs, "the screen changed shape");
        return false;
    } else if (nowMs - r->lastAt + kEarlyMs < 1000 / kFps) {
        return false;
    }
    if (r->waiting >= kMaxWaiting) {
        ++r->dropped;
        return false;
    }
    ask = r->size;
    return true;
}

void Recorder::frame(const std::uint8_t* rgba, int w, int h, std::uint64_t nowMs) {
    std::lock_guard lk(mu_);
    if (!filming() || !rgba || w <= 0 || h <= 0 || now_->size.w <= 0) return;
    const std::shared_ptr<Recording> r = now_;
    if (!r->begun) {
        r->begun = true;
        r->firstAt = nowMs;
        run_([this, r] { r->open(make_); });
    }
    r->lastAt = nowMs;
    ++r->waiting;
    auto pixels = std::make_shared<std::vector<std::uint8_t>>(rgba, rgba + std::size_t(w) * h * 4);
    run_([r, pixels = std::move(pixels), w, h, ptsUs = std::int64_t(nowMs - r->firstAt) * 1000] {
        r->add(*pixels, w, h, ptsUs);
    });
}

void Recorder::tick(std::uint64_t nowMs) {
    std::lock_guard lk(mu_);
    Recording* r = filming();
    if (!r) return;
    r->tickAt = nowMs;
    if (r->broke) finish(now_, nowMs, "");  // the encoder's own reason is told
    else if (r->full) finish(now_, nowMs, "it is as big as can be sent");
    else if (!r->begun && nowMs - r->armedAt >= kFirstFrameMs) finish(now_, nowMs, "no frame was drawn");
    else if (r->begun && r->goneMs(nowMs) >= r->allMs()) finish(now_, nowMs, "");
}

bool Recorder::stop(std::uint64_t nowMs) {
    std::lock_guard lk(mu_);
    if (!filming()) return false;
    finish(now_, nowMs, "");
    return true;
}

bool Recorder::suspend(std::string why) {
    std::lock_guard lk(mu_);
    const Recording* r = filming();
    if (!r) return false;
    finish(now_, std::max(r->tickAt, r->lastAt), std::move(why));
    return true;
}

void Recorder::abandon() {
    std::lock_guard lk(mu_);
    if (!filming()) return;
    now_->phase = Phase::Ending;
    run_([r = now_] {
        r->drop();
        r->phase = Phase::Over;
    });
}

int Recorder::secondsLeft(std::uint64_t nowMs) const {
    std::lock_guard lk(mu_);
    const Recording* r = filming();
    return r ? r->secondsLeft(nowMs) : -1;
}

void Recorder::finish(const std::shared_ptr<Recording>& r, std::uint64_t endMs, std::string why) {
    r->phase = Phase::Ending;
    run_([this, r, why = std::move(why), endUs = std::int64_t(r->goneMs(endMs)) * 1000, dropped = r->dropped] {
        done_(r->close(why, endUs, dropped));
        // Only now may another begin: Done has told of this one.
        r->phase = Phase::Over;
    });
}

} // namespace ge::commentary::clip

#endif  // NDEBUG
