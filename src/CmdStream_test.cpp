// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T128.2 spike oracles: pass-through + content-addressed cache round-trip
// and cold/warm/steady bandwidth vs an H.264 full-res estimate.

#include <doctest.h>
#include <ge/CmdStream.h>
#include <ge/Protocol.h>

#include <lz4.h>

#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ge::cmdstream;

namespace {

// Consume every typed op field so the reader can walk a full synthetic frame.
bool skipVisit(Op op, Reader::Cursor& c, void*) {
    switch (op) {
    case Op::Blob:
    case Op::BlobRef:
    case Op::BlobChunk:
    case Op::End:
        return true;
    case Op::FrameBegin:
        (void)c.u32();
        (void)c.u8();
        (void)c.u16(); // contentW
        (void)c.u16(); // contentH
        return c.ok;
    case Op::FrameEnd:
    case Op::EndPass:
    case Op::Commit:
        return true;
    case Op::MakeBuffer:
        (void)c.u32();
        (void)c.u32();
        (void)c.u32();
        (void)c.hash();
        return c.ok;
    case Op::MakeImage:
        (void)c.u32();
        (void)c.u16();
        (void)c.u16();
        (void)c.u32();
        (void)c.hash();
        return c.ok;
    case Op::UpdateBuffer:
    case Op::UpdateImage:
        (void)c.u32();
        (void)c.hash();
        return c.ok;
    case Op::DestroyBuffer:
    case Op::DestroyImage:
        (void)c.u32();
        return c.ok;
    case Op::BeginPass: {
        uint8_t n = c.u8();
        for (uint8_t i = 0; i < n * 4; ++i) (void)c.u32();
        (void)c.u8();
        return c.ok;
    }
    case Op::ApplyPipeline:
        (void)c.u32();
        return c.ok;
    case Op::ApplyBindings: {
        uint8_t nv = c.u8();
        for (uint8_t i = 0; i < nv; ++i) (void)c.u32();
        (void)c.u32();
        uint8_t ni = c.u8();
        for (uint8_t i = 0; i < ni; ++i) (void)c.u32();
        return c.ok;
    }
    case Op::ApplyUniforms:
        (void)c.u8();
        (void)c.hash();
        return c.ok;
    case Op::Draw:
        (void)c.i32();
        (void)c.i32();
        (void)c.i32();
        return c.ok;
    case Op::Present:
        (void)c.u16();
        (void)c.u16();
        (void)c.u8();
        (void)c.u8();
        (void)c.u32();
        (void)c.hash();
        return c.ok;
    case Op::SpriteRun:
        (void)c.u32();
        (void)c.u16();
        (void)c.hash();
        (void)c.hash();
        return c.ok;
    case Op::MakeSvg:
        (void)c.u32();
        (void)c.u16();
        (void)c.u16();
        (void)c.hash();
        return c.ok;
    case Op::MakeText:
        (void)c.u32();
        (void)c.f32();
        (void)c.f32();
        (void)c.f32();
        (void)c.f32();
        (void)c.f32();
        (void)c.i32();
        (void)c.hash();
        (void)c.hash();
        return c.ok;
    case Op::MakeEncodedImage:
        (void)c.u32();
        (void)c.u8();
        (void)c.hash();
        return c.ok;
    }
    return false; // unknown
}

} // namespace

TEST_CASE("cmdstream hash is stable and content-addressed") {
    const char* a = "hello";
    const char* b = "hello";
    const char* c = "world";
    CHECK(hashBytes(a, 5) == hashBytes(b, 5));
    CHECK(hashBytes(a, 5) != hashBytes(c, 5));
    CHECK(hashHex(hashBytes(a, 5)).size() == 32);
}

TEST_CASE("cmdstream cache put/get") {
    Cache cache;
    Hash h = hashBytes("abc", 3);
    CHECK_FALSE(cache.contains(h));
    CHECK(cache.put(h, "abc", 3));
    CHECK(cache.contains(h));
    auto* v = cache.get(h);
    REQUIRE(v);
    CHECK(v->size() == 3);
    CHECK(std::memcmp(v->data(), "abc", 3) == 0);
    CHECK_FALSE(cache.put(h, "abc", 3)); // overwrite, not new
}

TEST_CASE("cmdstream cold connect pays full assets; warm is draw-list only") {
    auto scene = SyntheticScene::tiltbuggyLike();
    Cache serverCache;
    Cache playerCache;

    // ── cold connect ──────────────────────────────────────────────
    Writer cold(&serverCache);
    scene.writeFrame(cold, /*seq*/ 0, /*first*/ true);
    auto coldBytes = cold.take();
    auto coldW = cold.stats();

    Reader rCold(&playerCache);
    CHECK(rCold.decode(coldBytes, skipVisit, nullptr));
    auto coldR = rCold.stats();
    CHECK(coldR.fullBlobCount >= 4); // 2 images + 2 buffers
    CHECK(coldR.cacheMisses == 0);
    CHECK(playerCache.size() >= 4);
    CHECK(coldW.fullBlobBytes == coldR.fullBlobBytes);

    // ── warm frames (steady state) ────────────────────────────────
    // Per-frame uniforms change → small full blobs; large assets are not
    // re-sent. Measure draw/uniform traffic only.
    size_t warmTotal = 0;
    constexpr int kWarm = 60;
    for (int i = 1; i <= kWarm; ++i) {
        Writer w(&serverCache);
        w.resetStats();
        scene.writeFrame(w, static_cast<uint32_t>(i), /*first*/ false);
        auto payload = w.take();
        warmTotal += payload.size();
        CHECK(w.stats().fullBlobBytes < 4096); // uniforms only

        Reader r(&playerCache);
        CHECK(r.decode(payload, skipVisit, nullptr));
        CHECK(r.stats().cacheMisses == 0);
    }

    const size_t avgWarm = warmTotal / kWarm;
    // Steady frame should be tiny relative to cold asset dump.
    CHECK(avgWarm < coldBytes.size() / 100);
    CHECK(avgWarm < 2048);

    // ── warm reconnect: re-send first-frame ops with hot server cache ──
    // Large textures/mesh become BlobRef; only small new uniforms are full.
    Writer recon(&serverCache);
    recon.resetStats();
    scene.writeFrame(recon, /*seq*/ 0, /*first*/ true);
    auto reconBytes = recon.take();
    auto reconSt = recon.stats();
    CHECK(reconSt.refBlobCount >= 4); // dirt, asphalt, verts, idx
    CHECK(reconBytes.size() < coldBytes.size() / 10);

    Reader rRecon(&playerCache);
    CHECK(rRecon.decode(reconBytes, skipVisit, nullptr));
    CHECK(rRecon.stats().cacheMisses == 0);
    CHECK(rRecon.stats().refBlobCount >= 4);

    // ── create-tax: deliberate large asset change ─────────────────
    Writer churn(&serverCache);
    scene.writeFrame(churn, 1000, /*first*/ false, /*forceTextureChurn*/ true);
    auto churnBytes = churn.take();
    auto churnSt = churn.stats();
    CHECK(churnSt.fullBlobCount >= 1);
    CHECK(churnBytes.size() > avgWarm * 10);
    Reader rChurn(&playerCache);
    CHECK(rChurn.decode(churnBytes, skipVisit, nullptr));

    // ── vs H.264 full-res estimate ────────────────────────────────
    // Steady-state is the product metric (OTA continuous play). Cold dump is
    // a one-time connect cost (accepted create-tax class).
    auto h264 = estimateH264FullRes(2048, 1536);
    const size_t h264_60 = h264.bytesForFrames(60);
    CHECK(warmTotal < h264_60);
    // Warm reconnect of the full resource set should also beat one IDR.
    CHECK(reconBytes.size() < h264.keyframeBytes);

    MESSAGE("cold_bytes=", coldBytes.size(),
            " avg_warm=", avgWarm,
            " recon_bytes=", reconBytes.size(),
            " recon_refs=", reconSt.refBlobCount,
            " churn_bytes=", churnBytes.size(),
            " warm_60f=", warmTotal,
            " h264_60f=", h264_60,
            " h264_key=", h264.keyframeBytes);
}

namespace {

struct PresentSeen {
    int w = 0, h = 0;
    uint8_t format = 0xff, enc = 0xff;
    uint32_t raw = 0;
    Hash hash{};
    bool ok = false;
};

// Walk a packet and record the Present op's fields (hash included).
bool presentVisit(Op op, Reader::Cursor& c, void* user) {
    auto* o = static_cast<PresentSeen*>(user);
    if (op == Op::Present) {
        o->w = c.u16();
        o->h = c.u16();
        o->format = c.u8();
        o->enc = c.u8();
        o->raw = c.u32();
        o->hash = c.hash();
        o->ok = c.ok;
        return c.ok;
    }
    return skipVisit(op, c, nullptr);
}

// Pixels the player ends up holding for a Present: the cached blob under the
// op's hash, LZ4-expanded when the op says so.
std::vector<uint8_t> cachedPresentPixels(const Cache& cache, const PresentSeen& seen) {
    const std::vector<uint8_t>* blob = cache.get(seen.hash);
    REQUIRE(blob != nullptr);
    if (seen.enc == kPresentEncRaw) return *blob;
    REQUIRE(seen.enc == kPresentEncLz4);
    std::vector<uint8_t> out(seen.raw);
    const int n = LZ4_decompress_safe(reinterpret_cast<const char*>(blob->data()),
                                      reinterpret_cast<char*>(out.data()),
                                      static_cast<int>(blob->size()),
                                      static_cast<int>(out.size()));
    REQUIRE(n == static_cast<int>(seen.raw));
    return out;
}

// Encode `px` as a cold Present, decode it into a fresh player cache, and
// return the pixels the player's cache yields for it.
void presentRoundTrip(const std::vector<uint8_t>& px, int W, int H, uint8_t expectEnc) {
    Cache serverCache;
    Cache playerCache;

    Writer w1(&serverCache);
    w1.frameBegin(0, true);
    w1.present(static_cast<uint16_t>(W), static_cast<uint16_t>(H), kPresentBGRA8,
               px.data(), px.size());
    w1.frameEnd();
    auto cold = w1.take();
    CHECK(w1.stats().fullBlobCount == 1);

    PresentSeen seen;
    Reader r1(&playerCache);
    CHECK(r1.decode(cold, presentVisit, &seen));
    CHECK(seen.ok);
    CHECK(seen.w == W);
    CHECK(seen.h == H);
    CHECK(seen.format == kPresentBGRA8);
    CHECK(seen.enc == expectEnc);
    CHECK(seen.raw == px.size());
    CHECK(playerCache.size() == 1);

    // The player's cached blob, decoded, is the source image byte for byte.
    CHECK(cachedPresentPixels(playerCache, seen) == px);

    // Same pixels again → BlobRef only (tiny wire payload), same hash, and the
    // player's cache still yields the identical image.
    Writer w2(&serverCache);
    w2.resetStats();
    w2.frameBegin(1, false);
    w2.present(static_cast<uint16_t>(W), static_cast<uint16_t>(H), kPresentBGRA8,
               px.data(), px.size());
    w2.frameEnd();
    auto warm = w2.take();
    CHECK(w2.stats().refBlobCount == 1);
    CHECK(w2.stats().fullBlobCount == 0);
    CHECK(warm.size() < cold.size());
    CHECK(warm.size() < 128);

    PresentSeen seen2;
    Reader r2(&playerCache);
    CHECK(r2.decode(warm, presentVisit, &seen2));
    CHECK(seen2.ok);
    CHECK(r2.stats().refBlobCount == 1);
    CHECK(r2.stats().cacheMisses == 0);
    CHECK(seen2.hash == seen.hash);
    CHECK(cachedPresentPixels(playerCache, seen2) == px);
}

} // namespace

TEST_CASE("cmdstream Present LZ4 round-trip and warm ref") {
    // 32×32 BGRA solid red: compresses, so the wire carries LZ4.
    constexpr int W = 32, H = 32;
    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = 0;
        px[i + 1] = 0;
        px[i + 2] = 255;
        px[i + 3] = 255;
    }
    presentRoundTrip(px, W, H, kPresentEncLz4);
}

TEST_CASE("cmdstream Present of incompressible pixels round-trips raw") {
    // xorshift noise: LZ4 cannot shrink it, so the wire carries raw bytes.
    constexpr int W = 16, H = 16;
    std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4);
    uint32_t x = 0x12345678u;
    for (auto& b : px) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        b = static_cast<uint8_t>(x >> 11);
    }
    presentRoundTrip(px, W, H, kPresentEncRaw);
}

TEST_CASE("cmdstream BlobRef fails on cold player cache") {
    Cache serverOnly;
    Writer w(&serverOnly);
    const char* payload = "asset-bytes-here";
    w.emitBlob(payload, std::strlen(payload));
    // Second emit is a ref (server remembers).
    w.emitBlob(payload, std::strlen(payload));
    auto bytes = w.take();

    Cache emptyPlayer;
    Reader r(&emptyPlayer);
    // First Blob fills cache; second BlobRef hits — should succeed.
    CHECK(r.decode(bytes, skipVisit, nullptr));
    CHECK(r.stats().fullBlobCount == 1);
    CHECK(r.stats().refBlobCount == 1);

    // Ref-only payload against empty cache fails.
    Writer w2(&serverOnly);
    w2.emitBlob(payload, std::strlen(payload)); // ref only
    auto refOnly = w2.take();
    Cache empty2;
    Reader r2(&empty2);
    CHECK_FALSE(r2.decode(refOnly, skipVisit, nullptr));
    CHECK(r2.stats().cacheMisses == 1);
}

TEST_CASE("cmdstream SpriteRun warm steady-state is tiny vs full RGBA") {
    Cache serverCache;
    Cache playerCache;

    // 64×64 dirt texture once + 6-vert quads each frame (tiltbuggy-like).
    constexpr int TW = 64, TH = 64;
    std::vector<uint8_t> tex(static_cast<size_t>(TW) * TH * 4, 0);
    for (size_t i = 0; i < tex.size(); i += 4) {
        tex[i] = 140;
        tex[i + 1] = 100;
        tex[i + 2] = 60;
        tex[i + 3] = 255;
    }
    // 30 quads × 6 verts × 24 B ≈ 4.3 KB of geometry per frame.
    constexpr uint16_t nVerts = 30 * 6;
    std::vector<uint8_t> verts(static_cast<size_t>(nVerts) * kSpriteVertexBytes);
    for (size_t i = 0; i < verts.size(); ++i) verts[i] = static_cast<uint8_t>(i);
    float mvp[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };

    Writer coldW(&serverCache);
    coldW.frameBegin(0, true);
    coldW.makeImage(1, TW, TH, 0x10, tex.data(), tex.size());
    coldW.spriteRun(1, verts.data(), nVerts, mvp);
    coldW.frameEnd();
    auto cold = coldW.take();
    CHECK(coldW.stats().fullBlobCount >= 2); // tex + verts (+ maybe mvp)

    Reader r1(&playerCache);
    CHECK(r1.decode(cold, skipVisit, nullptr));

    // Change verts slightly each frame (motion); texture hits cache.
    size_t warmTotal = 0;
    for (int f = 1; f <= 60; ++f) {
        verts[0] = static_cast<uint8_t>(f); // motion
        mvp[12] = float(f) * 0.01f;         // camera nudge
        Writer w(&serverCache);
        w.frameBegin(static_cast<uint32_t>(f), false);
        // Image already known — only MakeImage if we re-emit; we don't.
        w.spriteRun(1, verts.data(), nVerts, mvp);
        w.frameEnd();
        auto payload = w.take();
        warmTotal += payload.size();
        Reader r(&playerCache);
        CHECK(r.decode(payload, skipVisit, nullptr));
        // Steady-state: no full texture blob.
        CHECK(w.stats().fullBlobCount <= 2); // verts + maybe mvp
        CHECK(payload.size() < 32 * 1024);   // << full-frame RGBA
    }
    const size_t avgWarm = warmTotal / 60;
    constexpr size_t fullRgba2048x1536 = 2048ull * 1536ull * 4ull;
    CHECK(avgWarm * 100 < fullRgba2048x1536); // orders of magnitude below
    CHECK(avgWarm < 20000); // practical OTA budget for 60 fps class

    MESSAGE("sprite_cold=", cold.size(), " avg_warm_sprite=", avgWarm,
            " warm_60f=", warmTotal, " full_rgba=", fullRgba2048x1536);
}

TEST_CASE("cmdstream MakeSvg recipe is far smaller than flattened RGBA") {
    Cache server;
    const char* svg =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 40'>"
        "<rect width='100' height='40' fill='#336'/>"
        "<text x='50' y='28' text-anchor='middle' fill='white' font-size='16'>Hi</text>"
        "</svg>";
    // Flattened 200×80 RGBA would be 64 KB; recipe is the SVG string.
    constexpr uint16_t W = 200, H = 80;
    const size_t flat = size_t(W) * H * 4;

    Writer w(&server);
    w.frameBegin(0, true);
    w.makeSvg(7, 200, 80, svg, std::strlen(svg));
    w.frameEnd();
    auto payload = w.take();
    CHECK(payload.size() < flat / 8);
    CHECK(payload.size() < 4096);

    Cache player;
    Reader r(&player);
    struct Acc {
        bool sawSvg = false;
    } acc;
    auto visit = [](Op op, Reader::Cursor& c, void* user) -> bool {
        auto* a = static_cast<Acc*>(user);
        if (op == Op::MakeSvg) a->sawSvg = true;
        return skipVisit(op, c, nullptr);
    };
    CHECK(r.decode(payload, visit, &acc));
    CHECK(acc.sawSvg);
    MESSAGE("make_svg_wire=", payload.size(), " flat_rgba=", flat);
}

TEST_CASE("cmdstream MakeText recipe ships font+string not glyph bitmap") {
    Cache server;
    // Tiny fake "font" blob + short string — still much smaller than a bitmap.
    const char* fontFake = "OTTO-not-a-real-font-but-counts-as-bytes";
    const char* text = "TiltBuggy";
    Writer w(&server);
    w.frameBegin(0, true);
    w.makeText(3, 36.f, 1.f, 0.9f, 0.7f, 1.f, 0,
               fontFake, std::strlen(fontFake),
               text, std::strlen(text));
    w.frameEnd();
    auto payload = w.take();
    // A 200×50 glyph bitmap is 40 KB; recipe is font stub + string.
    CHECK(payload.size() < 2048);

    Cache player;
    Reader r(&player);
    struct Acc {
        bool sawText = false;
    } acc;
    auto visit = [](Op op, Reader::Cursor& c, void* user) -> bool {
        auto* a = static_cast<Acc*>(user);
        if (op == Op::MakeText) a->sawText = true;
        return skipVisit(op, c, nullptr);
    };
    CHECK(r.decode(payload, visit, &acc));
    CHECK(acc.sawText);
    MESSAGE("make_text_wire=", payload.size());
}

TEST_CASE("cmdstream MakeEncodedImage smaller than RGBA for synthetic PNG header") {
    Cache server;
    // Minimal-ish payload standing in for PNG bytes (not a valid PNG — codec only).
    std::vector<uint8_t> pngish(256, 0x89);
    pngish[0] = 0x89;
    pngish[1] = 'P';
    pngish[2] = 'N';
    pngish[3] = 'G';
    Writer w(&server);
    w.frameBegin(0, true);
    w.makeEncodedImage(1, kEncodedPng, pngish.data(), pngish.size());
    w.frameEnd();
    auto payload = w.take();
    CHECK(payload.size() < 1024);

    Cache player;
    Reader r(&player);
    struct Acc {
        bool saw = false;
    } acc;
    auto visit = [](Op op, Reader::Cursor& c, void* user) -> bool {
        auto* a = static_cast<Acc*>(user);
        if (op == Op::MakeEncodedImage) a->saw = true;
        return skipVisit(op, c, nullptr);
    };
    CHECK(r.decode(payload, visit, &acc));
    CHECK(acc.saw);
}

// ── 🎯T169: image-recipe registry gating and bounding ──────────────────────

TEST_CASE("image recipes: disabled by default, nothing registers") {
    using namespace ge::cmdstream;
    setImageRecipesEnabled(false); // explicit — other tests may have enabled
    const size_t before = imageRecipeCount();
    const uint8_t rgba[16] = {};
    registerImagePixels(4242u, 2, 2, rgba, sizeof(rgba));
    registerImageText(4243u, "hud", rgba, sizeof(rgba), 0, 12.0f,
                      1, 1, 1, 1, 2, 2);
    CHECK(imageRecipeCount() == before);
    CHECK(lookupImageRecipe(4242u) == nullptr);
    CHECK(lookupImageRecipe(4243u) == nullptr);
}

TEST_CASE("image recipes: enabled registers, unregister erases, ids replace") {
    using namespace ge::cmdstream;
    setImageRecipesEnabled(true);
    const uint8_t rgba[16] = {};
    const size_t before = imageRecipeCount();
    registerImageText(5301u, "a", rgba, sizeof(rgba), 0, 12.0f, 1, 1, 1, 1, 2, 2);
    CHECK(imageRecipeCount() == before + 1);
    CHECK(lookupImageRecipe(5301u) != nullptr);
    // Same id re-registered replaces, not grows (sokol id reuse).
    registerImageText(5301u, "b", rgba, sizeof(rgba), 0, 12.0f, 1, 1, 1, 1, 2, 2);
    CHECK(imageRecipeCount() == before + 1);
    unregisterImage(5301u);
    CHECK(imageRecipeCount() == before);
    CHECK(lookupImageRecipe(5301u) == nullptr);
    setImageRecipesEnabled(false); // restore default for other tests
}

// ── 🎯T204.9: compressed blobs, durable-cache inventory, resend ───────────

namespace {

std::vector<uint8_t> compressibleBytes(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i)
        v[i] = static_cast<uint8_t>(((i / 64) * 7 + seed) & 0xff);  // long runs
    return v;
}

std::vector<uint8_t> noiseBytes(size_t n, uint32_t seed) {
    std::vector<uint8_t> v(n);
    uint32_t x = seed * 2654435761u + 1;
    for (size_t i = 0; i < n; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        v[i] = static_cast<uint8_t>(x);
    }
    return v;
}

// Walk a payload's top-level blob ops and report (op, flags) pairs; other
// ops end the walk (the test payloads hold only blob ops + framing).
struct BlobOpSeen {
    Op op;
    uint8_t flags;
    uint32_t rawSize;
    uint32_t wireSize;
};
std::vector<BlobOpSeen> scanBlobOps(const std::vector<uint8_t>& p) {
    std::vector<BlobOpSeen> out;
    Reader::Cursor c{p.data(), p.data() + p.size(), true};
    while (c.remain()) {
        const auto op = static_cast<Op>(c.u16());
        if (op == Op::FrameBegin) {
            (void)c.u32(); (void)c.u8(); (void)c.u16(); (void)c.u16();
        } else if (op == Op::FrameEnd) {
        } else if (op == Op::Blob) {
            (void)c.hash();
            const uint32_t n = c.u32();
            (void)c.bytes(n);
            out.push_back({op, 0, n, n});
        } else if (op == Op::BlobRef) {
            (void)c.hash();
            out.push_back({op, 0, 0, 0});
        } else if (op == Op::BlobChunk) {
            (void)c.hash(); (void)c.u32(); (void)c.u32();
            const uint32_t n = c.u32();
            (void)c.bytes(n);
            out.push_back({op, 0, n, n});
        } else if (op == Op::BlobEx) {
            (void)c.hash();
            const uint8_t f = c.u8();
            const uint32_t raw = c.u32();
            const uint32_t wire = c.u32();
            (void)c.bytes(wire);
            out.push_back({op, f, raw, wire});
        } else if (op == Op::BlobChunkEx) {
            (void)c.hash();
            const uint8_t f = c.u8();
            (void)c.u32(); (void)c.u32();
            const uint32_t raw = c.u32();
            const uint32_t wire = c.u32();
            (void)c.bytes(wire);
            out.push_back({op, f, raw, wire});
        } else {
            break;
        }
    }
    return out;
}

// In-memory BlobStore fake standing in for the player's disk store.
struct FakeStore : BlobStore {
    std::unordered_map<std::string, std::vector<uint8_t>> held;
    size_t stores = 0, loads = 0, touches = 0;
    static std::string key(const Hash& h) { return std::string(h.begin(), h.end()); }
    bool load(const Hash& h, std::vector<uint8_t>& out) override {
        auto it = held.find(key(h));
        if (it == held.end()) return false;
        ++loads;
        out = it->second;
        return true;
    }
    void store(const Hash& h, const std::vector<uint8_t>& bytes) override {
        ++stores;
        held[key(h)] = bytes;
    }
    void touch(const Hash&) override { ++touches; }
};

} // namespace

TEST_CASE("cmdstream BlobEx: LZ4 when it saves bytes, raw otherwise, hash over raw") {
    const auto text = compressibleBytes(64 * 1024, 3);
    const auto noise = noiseBytes(64 * 1024, 9);
    const auto tiny = compressibleBytes(100, 1);

    Cache server;
    Writer w(&server);
    w.setStreamFeatures(wire::kStreamFeatCompressedBlobs);
    const Hash ht = w.emitBlob(text.data(), text.size(), BlobClass::Asset);
    const Hash hn = w.emitBlob(noise.data(), noise.size(), BlobClass::Asset);
    const Hash hs = w.emitBlob(tiny.data(), tiny.size());
    auto payload = w.take();

    CHECK(ht == hashBytes(text.data(), text.size()));
    CHECK(w.stats().fullBlobBytes == text.size() + noise.size() + tiny.size());
    CHECK(w.stats().compressedBlobCount == 1);
    CHECK(w.stats().wireBlobBytes < w.stats().fullBlobBytes);

    const auto ops = scanBlobOps(payload);
    REQUIRE(ops.size() == 3);
    CHECK(ops[0].op == Op::BlobEx);
    CHECK(ops[0].flags == (kBlobFlagLz4 | kBlobFlagPersist));
    CHECK(ops[0].rawSize == text.size());
    CHECK(ops[0].wireSize < text.size() / 4);
    CHECK(ops[1].op == Op::BlobEx);
    CHECK(ops[1].flags == kBlobFlagPersist);   // noise: not worth compressing
    CHECK(ops[1].wireSize == noise.size());
    CHECK(ops[2].op == Op::BlobEx);
    CHECK(ops[2].flags == 0);                  // below kCompressMinBytes, transient

    Cache player;
    FakeStore store;
    player.setStore(&store);
    Reader r(&player);
    CHECK(r.decode(payload, skipVisit, nullptr));
    REQUIRE(player.get(ht));
    CHECK(*player.get(ht) == text);
    REQUIRE(player.get(hn));
    CHECK(*player.get(hn) == noise);
    REQUIRE(player.get(hs));
    CHECK(*player.get(hs) == tiny);
    CHECK(r.stats().fullBlobBytes == w.stats().fullBlobBytes);
    CHECK(r.stats().wireBlobBytes == w.stats().wireBlobBytes);
    // Persist hint: the two assets reach the durable store, the transient does not.
    CHECK(store.stores == 2);
    CHECK(store.held.count(FakeStore::key(ht)) == 1);
    CHECK(store.held.count(FakeStore::key(hs)) == 0);
}

TEST_CASE("cmdstream legacy player (no streamFeatures) gets raw Blob only") {
    const auto text = compressibleBytes(64 * 1024, 5);
    Cache server;
    Writer w(&server);
    w.emitBlob(text.data(), text.size(), BlobClass::Asset);
    auto payload = w.take();
    const auto ops = scanBlobOps(payload);
    REQUIRE(ops.size() == 1);
    CHECK(ops[0].op == Op::Blob);
    CHECK(w.stats().compressedBlobCount == 0);
    CHECK(w.stats().wireBlobBytes == text.size());
}

TEST_CASE("cmdstream BlobChunkEx: chunked compressed pre-packets reassemble") {
    const auto big = compressibleBytes(300 * 1024, 11);   // > 64 KB packet cap
    const auto mid = compressibleBytes(40 * 1024, 13);    // fits one packet
    const auto noise = noiseBytes(150 * 1024, 17);         // chunked, raw chunks
    Cache server;
    Writer w(&server);
    w.setStreamFeatures(wire::kStreamFeatCompressedBlobs);
    std::vector<std::vector<uint8_t>> pre;
    w.setPacketSink(64 * 1024, [&](std::vector<uint8_t> p) { pre.push_back(std::move(p)); });
    w.frameBegin(7, true, 100, 100);
    const Hash hb = w.emitBlob(big.data(), big.size(), BlobClass::Asset);
    const Hash hn = w.emitBlob(noise.data(), noise.size(), BlobClass::Asset);
    const Hash hm = w.emitBlob(mid.data(), mid.size(), BlobClass::Asset);
    w.frameEnd();
    auto main = w.take();

    size_t chunkEx = 0, lz4Chunks = 0;
    for (const auto& p : pre) {
        CHECK(p.size() <= 64 * 1024 + 128);
        for (const auto& o : scanBlobOps(p)) {
            if (o.op == Op::BlobChunkEx) {
                ++chunkEx;
                if (o.flags & kBlobFlagLz4) ++lz4Chunks;
            }
        }
    }
    CHECK(chunkEx == 5 + 3);      // ceil(300/64) + ceil(150/64)
    // Pre-packets repeat the frame's cold flag (a resyncing glass accepts them).
    for (const auto& p : pre) {
        REQUIRE(p.size() > 8);
        CHECK(p[0] == static_cast<uint8_t>(Op::FrameBegin));
        CHECK(p[6] == 1);  // op(2) + seq(4) → flags
    }
    CHECK(lz4Chunks == 5);        // noise chunks travel raw
    // The two chunked blobs leave refs; the 40 KB one compresses small
    // enough to ride inline in the main packet.
    const auto mainOps = scanBlobOps(main);
    REQUIRE(mainOps.size() == 3);
    CHECK(mainOps[0].op == Op::BlobRef);
    CHECK(mainOps[1].op == Op::BlobRef);
    CHECK(mainOps[2].op == Op::BlobEx);
    CHECK(mainOps[2].flags == (kBlobFlagLz4 | kBlobFlagPersist));

    Cache player;
    Reader r(&player);
    for (const auto& p : pre) CHECK(r.decode(p, skipVisit, nullptr));
    CHECK(r.decode(main, skipVisit, nullptr));
    REQUIRE(player.get(hb));
    CHECK(*player.get(hb) == big);
    REQUIRE(player.get(hn));
    CHECK(*player.get(hn) == noise);
    REQUIRE(player.get(hm));
    CHECK(*player.get(hm) == mid);
}

TEST_CASE("cmdstream BlobEx rejects a corrupt LZ4 body") {
    const auto text = compressibleBytes(32 * 1024, 2);
    Cache server;
    Writer w(&server);
    w.setStreamFeatures(wire::kStreamFeatCompressedBlobs);
    w.emitBlob(text.data(), text.size());
    auto payload = w.take();
    // op(2) + hash(16) + flags(1) + raw(4) → wireSize at 23; claim a larger raw size.
    REQUIRE(payload.size() > 30);
    payload[19] = static_cast<uint8_t>(payload[19] + 1);  // rawSize + 1
    Cache player;
    Reader r(&player);
    CHECK_FALSE(r.decode(payload, skipVisit, nullptr));
    CHECK(player.size() == 0);
}

TEST_CASE("cmdstream SP2H inventory encode/parse round-trip and bounds") {
    std::vector<Hash> hashes;
    for (uint32_t i = 0; i < 150000; ++i) {
        const uint32_t v[4] = {i, i * 3u, ~i, 0x5a5a5a5au};
        Hash h;
        std::memcpy(h.data(), v, 16);
        hashes.push_back(h);
    }
    auto msgs = encodeBlobInventory(hashes);
    REQUIRE(msgs.size() == 3);  // 65536 + 65536 + 18928
    std::vector<Hash> got;
    for (size_t i = 0; i < msgs.size(); ++i) {
        bool fin = true;
        REQUIRE(parseBlobInventory(msgs[i].data(), msgs[i].size(), got, fin));
        CHECK(fin == (i + 1 == msgs.size()));
    }
    CHECK(got == hashes);

    // Empty cache → one final record with no hashes.
    auto empty = encodeBlobInventory({});
    REQUIRE(empty.size() == 1);
    CHECK(empty[0].size() == sizeof(wire::BlobInventoryHeader));
    std::vector<Hash> none;
    bool fin = false;
    CHECK(parseBlobInventory(empty[0].data(), empty[0].size(), none, fin));
    CHECK(fin);
    CHECK(none.empty());

    // Truncated body, bad magic, oversize count are rejected.
    std::vector<Hash> sink;
    CHECK_FALSE(parseBlobInventory(msgs[2].data(), msgs[2].size() - 1, sink, fin));
    auto bad = msgs[2];
    bad[0] ^= 0xff;
    CHECK_FALSE(parseBlobInventory(bad.data(), bad.size(), sink, fin));
    auto huge = empty[0];
    const uint32_t tooMany = wire::kMaxInventoryHashesPerMessage + 1;
    std::memcpy(huge.data() + 8, &tooMany, 4);
    CHECK_FALSE(parseBlobInventory(huge.data(), huge.size(), sink, fin));

    // SP2R round-trip.
    auto rs = encodeBlobResend(std::span<const Hash>(hashes.data(), 3));
    std::vector<Hash> lost;
    REQUIRE(parseBlobResend(rs.data(), rs.size(), lost));
    REQUIRE(lost.size() == 3);
    CHECK(lost[2] == hashes[2]);
    CHECK_FALSE(parseBlobResend(rs.data(), rs.size() - 1, lost));
}

TEST_CASE("cmdstream inventory-seeded server sends refs; player serves them from its store") {
    const auto tex = compressibleBytes(256 * 1024, 21);
    const Hash h = hashBytes(tex.data(), tex.size());

    // The glass's durable store already holds the texture from a prior session.
    FakeStore store;
    store.held[FakeStore::key(h)] = tex;
    auto inv = encodeBlobInventory(std::span<const Hash>(&h, 1));
    std::vector<Hash> advertised;
    bool fin = false;
    REQUIRE(parseBlobInventory(inv[0].data(), inv[0].size(), advertised, fin));

    // Server seeds its held-set from the inventory (ServerSession::onFrameBegin).
    Cache server;
    for (const auto& a : advertised) server.markHeld(a);
    Writer w(&server);
    w.setStreamFeatures(wire::kStreamFeatCompressedBlobs);
    w.makeImage(1, 256, 256, 0, tex.data(), tex.size());
    auto payload = w.take();
    CHECK(w.stats().fullBlobCount == 0);
    CHECK(w.stats().refBlobCount == 1);
    CHECK(payload.size() < 128);

    // Fresh player process: empty memory cache, durable store attached.
    Cache player;
    player.setStore(&store);
    Reader r(&player);
    CHECK(r.decode(payload, skipVisit, nullptr));
    CHECK(r.stats().storeHits == 1);
    CHECK(r.stats().cacheMisses == 0);
    REQUIRE(player.get(h));
    CHECK(*player.get(h) == tex);
    CHECK(player.takeMissing().empty());
}

TEST_CASE("cmdstream stale inventory claim: miss → SP2R → server forgets → body resent") {
    const auto tex = compressibleBytes(128 * 1024, 31);
    const Hash h = hashBytes(tex.data(), tex.size());

    // Player advertised the hash, then lost it (evicted / corrupt on disk).
    Cache server;
    server.markHeld(h);
    Writer w1(&server);
    w1.setStreamFeatures(wire::kStreamFeatCompressedBlobs);
    w1.makeImage(1, 128, 256, 0, tex.data(), tex.size());
    auto refOnly = w1.take();

    FakeStore emptyStore;
    Cache player;
    player.setStore(&emptyStore);
    Reader r1(&player);
    CHECK_FALSE(r1.decode(refOnly, skipVisit, nullptr));
    CHECK(r1.stats().cacheMisses == 1);
    REQUIRE(r1.missing().size() == 1);
    CHECK(r1.missing()[0] == h);

    // Player turns the recorded misses into SP2R (PlayerWireBridge::pump).
    auto missing = player.takeMissing();
    REQUIRE(missing.size() == 1);
    CHECK(player.takeMissing().empty());
    auto sp2r = encodeBlobResend(missing);

    // Until the server answers with a cold frame, the glass skips packets:
    // the one that missed was half-applied.
    CHECK(player.awaitingResync());
    {
        Writer wn(&server);
        wn.frameBegin(2, /*fullState=*/false);
        wn.frameEnd();
        auto warmPkt = wn.take();
        Reader rs(&player);
        CHECK_FALSE(rs.decode(warmPkt, skipVisit, nullptr));
        CHECK(rs.stats().skippedAwaitingResync == 1);
    }

    // Server (ServerSession on SP2R): held-set = inventory minus the lost
    // hashes, then a cold frame — the body goes out again.
    std::vector<Hash> lost;
    REQUIRE(parseBlobResend(sp2r.data(), sp2r.size(), lost));
    for (const auto& x : lost) server.erase(x);
    CHECK_FALSE(server.contains(h));
    Writer w2(&server);
    w2.setStreamFeatures(wire::kStreamFeatCompressedBlobs);
    w2.frameBegin(3, /*fullState=*/true);
    w2.makeImage(1, 128, 256, 0, tex.data(), tex.size());
    w2.frameEnd();
    auto resent = w2.take();
    CHECK(w2.stats().fullBlobCount == 1);
    CHECK(w2.stats().compressedBlobCount == 1);

    Reader r2(&player);
    CHECK(r2.decode(resent, skipVisit, nullptr));
    CHECK_FALSE(player.awaitingResync());
    REQUIRE(player.get(h));
    CHECK(*player.get(h) == tex);
    // Asset bodies refill the durable store on the way through.
    CHECK(emptyStore.held.count(FakeStore::key(h)) == 1);
}

TEST_CASE("cmdstream server held-set keeps no body copies") {
    const auto tex = compressibleBytes(64 * 1024, 41);
    Cache server;
    Writer w(&server);
    w.emitBlob(tex.data(), tex.size());
    CHECK(server.size() == 1);
    CHECK(server.totalBytes() == 0);
}
