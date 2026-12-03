// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include <ge/CmdStream.h>
#include <ge/Protocol.h>
#include <ge/SessionHost.h>  // T175.6 liveSessionIds

#include <lz4.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace ge::cmdstream {
namespace {

// FNV-1a 128-bit (two independent 64-bit FNV streams with different offsets).
Hash fnv1a128(const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h0 = 0xcbf29ce484222325ull;
    uint64_t h1 = 0x100000001b3ull ^ 0x84222325cbf29ce4ull;
    constexpr uint64_t prime = 0x100000001b3ull;
    for (size_t i = 0; i < n; ++i) {
        h0 ^= p[i];
        h0 *= prime;
        h1 ^= p[i] ^ 0xa5u;
        h1 *= prime;
    }
    Hash out{};
    for (int i = 0; i < 8; ++i) {
        out[i] = static_cast<uint8_t>((h0 >> (i * 8)) & 0xff);
        out[8 + i] = static_cast<uint8_t>((h1 >> (i * 8)) & 0xff);
    }
    return out;
}

std::string keyOf(const Hash& h) {
    return std::string(reinterpret_cast<const char*>(h.data()), h.size());
}

void appendU16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x));
    v.push_back(static_cast<uint8_t>(x >> 8));
}

void appendU32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(static_cast<uint8_t>(x));
    v.push_back(static_cast<uint8_t>(x >> 8));
    v.push_back(static_cast<uint8_t>(x >> 16));
    v.push_back(static_cast<uint8_t>(x >> 24));
}

uint32_t readU32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}

uint16_t readU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (uint16_t(p[1]) << 8));
}

// LZ4-compress `n` bytes into `out` when it saves at least 1/32 of the input
// (below that the decode cost buys nothing). False → send raw.
bool compressLz4(const uint8_t* data, size_t n, std::vector<uint8_t>& out) {
    if (n < kCompressMinBytes || n >= static_cast<size_t>(LZ4_MAX_INPUT_SIZE))
        return false;
    const int bound = LZ4_compressBound(static_cast<int>(n));
    if (bound <= 0) return false;
    out.resize(static_cast<size_t>(bound));
    const int got = LZ4_compress_default(reinterpret_cast<const char*>(data),
                                         reinterpret_cast<char*>(out.data()),
                                         static_cast<int>(n), bound);
    if (got <= 0 || static_cast<size_t>(got) >= n - n / 32) {
        out.clear();
        return false;
    }
    out.resize(static_cast<size_t>(got));
    return true;
}

// Decode one BlobEx / BlobChunkEx body into `out` (rawLen bytes).
bool decodeBlobBody(uint8_t flags, std::span<const uint8_t> body, uint32_t rawLen,
                    std::vector<uint8_t>& out) {
    if (flags & kBlobFlagLz4) {
        out.resize(rawLen);
        if (rawLen == 0) return body.empty();
        const int got = LZ4_decompress_safe(
            reinterpret_cast<const char*>(body.data()),
            reinterpret_cast<char*>(out.data()),
            static_cast<int>(body.size()), static_cast<int>(rawLen));
        return got >= 0 && static_cast<uint32_t>(got) == rawLen;
    }
    if (body.size() != rawLen) return false;
    out.assign(body.begin(), body.end());
    return true;
}

} // namespace

Hash hashBytes(const void* data, size_t n) {
    return fnv1a128(data, n);
}

std::string hashHex(const Hash& h) {
    static const char* hex = "0123456789abcdef";
    std::string s;
    s.resize(32);
    for (int i = 0; i < 16; ++i) {
        s[i * 2] = hex[h[i] >> 4];
        s[i * 2 + 1] = hex[h[i] & 0xf];
    }
    return s;
}

// ── Cache ─────────────────────────────────────────────────────────

bool Cache::contains(const Hash& h) const {
    return map_.find(HashKey{h}) != map_.end();
}

const std::vector<uint8_t>* Cache::get(const Hash& h) const {
    auto it = map_.find(HashKey{h});
    if (it == map_.end()) return nullptr;
    return &it->second;
}

bool Cache::put(const Hash& h, std::vector<uint8_t> bytes, bool persist) {
    HashKey k{h};
    auto it = map_.find(k);
    if (it != map_.end()) {
        totalBytes_ -= it->second.size();
        totalBytes_ += bytes.size();
        it->second = std::move(bytes);
        return false;
    }
    if (persist && store_) store_->store(h, bytes);
    totalBytes_ += bytes.size();
    map_.emplace(k, std::move(bytes));
    return true;
}

void Cache::markHeld(const Hash& h) {
    map_.try_emplace(HashKey{h});
}

void Cache::erase(const Hash& h) {
    auto it = map_.find(HashKey{h});
    if (it == map_.end()) return;
    totalBytes_ -= it->second.size();
    map_.erase(it);
}

bool Cache::ensure(const Hash& h) {
    if (map_.find(HashKey{h}) != map_.end()) {
        if (store_) store_->touch(h);
        return true;
    }
    if (!store_) return false;
    std::vector<uint8_t> bytes;
    if (!store_->load(h, bytes)) return false;
    put(h, std::move(bytes));
    return true;
}

void Cache::noteMissing(const Hash& h) {
    std::lock_guard<std::mutex> lk(missingMu_);
    missingList_.push_back(h);
    if (!resyncPending_) {
        resyncPending_ = true;
        resyncSince_ = std::chrono::steady_clock::now();
    }
}

bool Cache::awaitingResync() const {
    std::lock_guard<std::mutex> lk(missingMu_);
    return resyncPending_ &&
           std::chrono::steady_clock::now() - resyncSince_ < kResyncTimeout;
}

void Cache::endResync() {
    std::lock_guard<std::mutex> lk(missingMu_);
    resyncPending_ = false;
}

std::vector<Hash> Cache::takeMissing() {
    std::lock_guard<std::mutex> lk(missingMu_);
    std::vector<Hash> out;
    out.swap(missingList_);
    return out;
}

bool Cache::put(const Hash& h, const void* data, size_t n) {
    if (n == 0 || !data) {
        return put(h, std::vector<uint8_t>{});
    }
    std::vector<uint8_t> v(static_cast<const uint8_t*>(data),
                           static_cast<const uint8_t*>(data) + n);
    return put(h, std::move(v));
}

bool Cache::putChunk(const Hash& h, uint32_t totalSize, uint32_t offset,
                     const void* data, uint32_t chunkLen, bool persist) {
    if (offset > totalSize || chunkLen > totalSize - offset) return false;
    HashKey k{h};
    auto& buf = partials_[k];
    if (buf.size() != totalSize) {
        buf.assign(totalSize, 0);
    }
    if (chunkLen > 0 && data) {
        std::memcpy(buf.data() + offset, data, chunkLen);
    }
    if (offset + chunkLen == totalSize) {
        std::vector<uint8_t> done = std::move(buf);
        partials_.erase(k);
        put(h, std::move(done), persist);
    }
    return true;
}

void Cache::clear() {
    map_.clear();
    partials_.clear();
    totalBytes_ = 0;
}

// ── Writer ────────────────────────────────────────────────────────

Writer::Writer(Cache* serverCache) : cache_(serverCache) {
    buf_.reserve(4096);
}

void Writer::setPacketSink(size_t maxPacketBytes, PacketSink sink) {
    maxPacketBytes_ = maxPacketBytes;
    packetSink_ = std::move(sink);
}

void Writer::flushPacketNow() {
    if (!packetSink_ || buf_.size() <= 16) return;
    frameEnd();
    std::vector<uint8_t> out;
    out.swap(buf_);
    packetSink_(std::move(out));
    buf_.reserve(4096);
    const uint8_t flags = frameFlags_;
    frameBegin(frameSeq_, false, frameContentW_, frameContentH_);
    frameFlags_ = flags;
}

void Writer::putU8(uint8_t v) { buf_.push_back(v); }
void Writer::putU16(uint16_t v) {
    buf_.push_back(static_cast<uint8_t>(v));
    buf_.push_back(static_cast<uint8_t>(v >> 8));
}
void Writer::putU32(uint32_t v) {
    buf_.push_back(static_cast<uint8_t>(v));
    buf_.push_back(static_cast<uint8_t>(v >> 8));
    buf_.push_back(static_cast<uint8_t>(v >> 16));
    buf_.push_back(static_cast<uint8_t>(v >> 24));
}
void Writer::putI32(int32_t v) { putU32(static_cast<uint32_t>(v)); }
void Writer::putF32(float v) {
    uint32_t bits = 0;
    static_assert(sizeof(float) == 4);
    std::memcpy(&bits, &v, 4);
    putU32(bits);
}
void Writer::putHash(const Hash& h) {
    buf_.insert(buf_.end(), h.begin(), h.end());
}
void Writer::putBytes(const void* p, size_t n) {
    if (n == 0) return;
    if (!p) return;
    auto* b = static_cast<const uint8_t*>(p);
    buf_.insert(buf_.end(), b, b + n);
}
void Writer::putStr(const char* s) {
    if (!s || !*s) {
        putU16(0);
        return;
    }
    const size_t n = std::min<size_t>(std::strlen(s), 65535);
    putU16(static_cast<uint16_t>(n));
    putBytes(s, n);
}
void Writer::putOp(Op op) {
    putU16(static_cast<uint16_t>(op));
    ++stats_.opCount;
}

void Writer::frameBegin(uint32_t seq, bool fullState,
                        uint16_t contentW, uint16_t contentH) {
    frameSeq_ = seq;
    frameFlags_ = fullState ? 1 : 0;
    frameContentW_ = contentW;
    frameContentH_ = contentH;
    putOp(Op::FrameBegin);
    putU32(seq);
    putU8(fullState ? 1 : 0);
    putU16(contentW);
    putU16(contentH);
}

void Writer::frameEnd() { putOp(Op::FrameEnd); }

Hash Writer::emitBlob(const void* data, size_t n, BlobClass cls) {
    // Empty / null payload: stable zero-length blob (no pointer deref).
    static const uint8_t kEmpty = 0;
    if (n == 0 || !data) {
        data = &kEmpty;
        n = 0;
    }
    Hash h = hashBytes(data, n);
    const std::string k = keyOf(h);
    const bool already =
        sentFull_.count(k) || (cache_ && cache_->contains(h));
    if (already) {
        putOp(Op::BlobRef);
        putHash(h);
        ++stats_.refBlobCount;
        return h;
    }
    const auto* bytes = static_cast<const uint8_t*>(data);
    const bool chunking = packetSink_ && maxPacketBytes_ > 0;

    // Pre-packets carry a blob ahead of the main command packet, framed as
    // FrameBegin(seq, not-cold) … FrameEnd so the player routes them like
    // any other packet. Sent before the main packet, so this works whether
    // or not a render pass is open (no pass splitting).
    auto beginPkt = [&](std::vector<uint8_t>& pkt, size_t reserve) {
        pkt.reserve(reserve + 64);
        appendU16(pkt, static_cast<uint16_t>(Op::FrameBegin));
        appendU32(pkt, frameSeq_);
        // Same cold flag as the frame: a player awaiting resync accepts the
        // cold frame's blob pre-packets, which precede its main packet.
        pkt.push_back(frameFlags_);
        appendU16(pkt, frameContentW_);
        appendU16(pkt, frameContentH_);
    };
    auto finishPkt = [&](std::vector<uint8_t>& pkt) {
        appendU16(pkt, static_cast<uint16_t>(Op::FrameEnd));
        packetSink_(std::move(pkt));
    };

    size_t wireBytes = 0;
    if ((streamFeatures_ & wire::kStreamFeatCompressedBlobs) == 0) {
        // Legacy wire: Blob / BlobChunk, raw bodies.
        wireBytes = n;
        if (chunking && (n > maxPacketBytes_ || buf_.size() + n + 32 > maxPacketBytes_)) {
            if (n > maxPacketBytes_) {
                for (size_t off = 0; off < n;) {
                    const size_t chunk = std::min(maxPacketBytes_, n - off);
                    std::vector<uint8_t> pkt;
                    beginPkt(pkt, chunk);
                    appendU16(pkt, static_cast<uint16_t>(Op::BlobChunk));
                    pkt.insert(pkt.end(), h.begin(), h.end());
                    appendU32(pkt, static_cast<uint32_t>(n));
                    appendU32(pkt, static_cast<uint32_t>(off));
                    appendU32(pkt, static_cast<uint32_t>(chunk));
                    pkt.insert(pkt.end(), bytes + off, bytes + off + chunk);
                    finishPkt(pkt);
                    off += chunk;
                }
            } else {
                std::vector<uint8_t> pkt;
                beginPkt(pkt, n);
                appendU16(pkt, static_cast<uint16_t>(Op::Blob));
                pkt.insert(pkt.end(), h.begin(), h.end());
                appendU32(pkt, static_cast<uint32_t>(n));
                pkt.insert(pkt.end(), bytes, bytes + n);
                finishPkt(pkt);
            }
            putOp(Op::BlobRef);
            putHash(h);
        } else {
            putOp(Op::Blob);
            putHash(h);
            putU32(static_cast<uint32_t>(n));
            putBytes(data, n);
        }
    } else {
        // 🎯T204.9: BlobEx / BlobChunkEx — per-blob (per-chunk) LZ4 when it
        // saves bytes, persist hint for assets. Hash stays over raw bytes.
        const uint8_t baseFlags =
            cls == BlobClass::Asset ? kBlobFlagPersist : uint8_t{0};
        std::vector<uint8_t> comp;
        if (chunking && n > maxPacketBytes_) {
            // Chunks are independent LZ4 blocks: compress them in parallel
            // (a 134 MB cubemap is ~34 chunks), then emit in order.
            const size_t nChunks = (n + maxPacketBytes_ - 1) / maxPacketBytes_;
            std::vector<std::vector<uint8_t>> zs(nChunks);
            std::vector<char> zok(nChunks, 0);
            const size_t workers = std::min<size_t>(
                nChunks, std::max(1u, std::thread::hardware_concurrency()));
            std::atomic<size_t> next{0};
            auto work = [&] {
                for (size_t i; (i = next.fetch_add(1)) < nChunks;) {
                    const size_t off = i * maxPacketBytes_;
                    zok[i] = compressLz4(bytes + off, std::min(maxPacketBytes_, n - off), zs[i]);
                }
            };
            std::vector<std::thread> pool;
            for (size_t t = 1; t < workers; ++t) pool.emplace_back(work);
            work();
            for (auto& t : pool) t.join();
            for (size_t off = 0, i = 0; off < n; ++i) {
                const size_t chunk = std::min(maxPacketBytes_, n - off);
                const bool z = zok[i] != 0;
                const uint8_t* body = z ? zs[i].data() : bytes + off;
                const size_t bodyLen = z ? zs[i].size() : chunk;
                std::vector<uint8_t> pkt;
                beginPkt(pkt, bodyLen);
                appendU16(pkt, static_cast<uint16_t>(Op::BlobChunkEx));
                pkt.insert(pkt.end(), h.begin(), h.end());
                pkt.push_back(static_cast<uint8_t>(baseFlags | (z ? kBlobFlagLz4 : 0)));
                appendU32(pkt, static_cast<uint32_t>(n));
                appendU32(pkt, static_cast<uint32_t>(off));
                appendU32(pkt, static_cast<uint32_t>(chunk));
                appendU32(pkt, static_cast<uint32_t>(bodyLen));
                pkt.insert(pkt.end(), body, body + bodyLen);
                finishPkt(pkt);
                if (z) ++stats_.compressedBlobCount;
                wireBytes += bodyLen;
                off += chunk;
            }
            putOp(Op::BlobRef);
            putHash(h);
        } else {
            const bool z = compressLz4(bytes, n, comp);
            const uint8_t* body = z ? comp.data() : bytes;
            const size_t bodyLen = z ? comp.size() : n;
            const uint8_t flags = static_cast<uint8_t>(baseFlags | (z ? kBlobFlagLz4 : 0));
            if (z) ++stats_.compressedBlobCount;
            wireBytes = bodyLen;
            if (chunking && buf_.size() + bodyLen + 40 > maxPacketBytes_) {
                std::vector<uint8_t> pkt;
                beginPkt(pkt, bodyLen);
                appendU16(pkt, static_cast<uint16_t>(Op::BlobEx));
                pkt.insert(pkt.end(), h.begin(), h.end());
                pkt.push_back(flags);
                appendU32(pkt, static_cast<uint32_t>(n));
                appendU32(pkt, static_cast<uint32_t>(bodyLen));
                pkt.insert(pkt.end(), body, body + bodyLen);
                finishPkt(pkt);
                putOp(Op::BlobRef);
                putHash(h);
            } else {
                putOp(Op::BlobEx);
                putHash(h);
                putU8(flags);
                putU32(static_cast<uint32_t>(n));
                putU32(static_cast<uint32_t>(bodyLen));
                putBytes(body, bodyLen);
            }
        }
    }
    sentFull_[k] = true;
    if (cache_) cache_->markHeld(h);
    stats_.fullBlobBytes += n;
    stats_.wireBlobBytes += wireBytes;
    ++stats_.fullBlobCount;
    return h;
}

void Writer::makeBuffer(uint32_t id, uint32_t size, uint32_t usage,
                        const void* data, size_t n) {
    Hash h = emitBlob(data, n, BlobClass::Asset);
    putOp(Op::MakeBuffer);
    putU32(id);
    putU32(size);
    putU32(usage);
    putHash(h);
}

void Writer::makeImage(uint32_t id, uint16_t w, uint16_t h, uint32_t pixelFormat,
                       const void* pixels, size_t n) {
    Hash content = emitBlob(pixels, n, BlobClass::Asset);
    putOp(Op::MakeImage);
    putU32(id);
    putU16(w);
    putU16(h);
    putU32(pixelFormat);
    putHash(content);
}

void Writer::updateBuffer(uint32_t id, const void* data, size_t n) {
    Hash h = emitBlob(data, n);
    putOp(Op::UpdateBuffer);
    putU32(id);
    putHash(h);
}

void Writer::updateImage(uint32_t id, const void* pixels, size_t n) {
    Hash h = emitBlob(pixels, n);
    putOp(Op::UpdateImage);
    putU32(id);
    putHash(h);
}

void Writer::destroyBuffer(uint32_t id) {
    putOp(Op::DestroyBuffer);
    putU32(id);
}

void Writer::destroyImage(uint32_t id) {
    putOp(Op::DestroyImage);
    putU32(id);
}

void Writer::beginPass(std::span<const float> clearRgba, bool clearDepth) {
    putOp(Op::BeginPass);
    const uint8_t n = static_cast<uint8_t>(clearRgba.size() / 4);
    putU8(n);
    for (float f : clearRgba) {
        uint32_t bits = 0;
        static_assert(sizeof(float) == 4);
        std::memcpy(&bits, &f, 4);
        putU32(bits);
    }
    putU8(clearDepth ? 1 : 0);
}

void Writer::applyPipeline(uint32_t pipelineId) {
    putOp(Op::ApplyPipeline);
    putU32(pipelineId);
}

void Writer::applyBindings(std::span<const uint32_t> vbufs, uint32_t ibuf,
                           std::span<const uint32_t> images) {
    putOp(Op::ApplyBindings);
    putU8(static_cast<uint8_t>(vbufs.size()));
    for (uint32_t id : vbufs) putU32(id);
    putU32(ibuf);
    putU8(static_cast<uint8_t>(images.size()));
    for (uint32_t id : images) putU32(id);
}

void Writer::applyUniforms(uint8_t slot, const void* data, size_t n) {
    Hash h = emitBlob(data, n);
    putOp(Op::ApplyUniforms);
    putU8(slot);
    putHash(h);
}

void Writer::draw(int32_t base, int32_t numElements, int32_t numInstances) {
    putOp(Op::Draw);
    putI32(base);
    putI32(numElements);
    putI32(numInstances);
}

void Writer::endPass() { putOp(Op::EndPass); }
void Writer::commit() { putOp(Op::Commit); }

void Writer::spriteRun(uint32_t imageId, const void* verts, uint16_t nVerts,
                       const float mvp[16]) {
    const size_t vertBytes = static_cast<size_t>(nVerts) * kSpriteVertexBytes;
    Hash vh = emitBlob(verts, vertBytes);
    Hash mh = emitBlob(mvp, 16 * sizeof(float));
    putOp(Op::SpriteRun);
    putU32(imageId);
    putU16(nVerts);
    putHash(vh);
    putHash(mh);
}

void Writer::makeSvg(uint32_t id, int16_t targetW, int16_t targetH,
                     const void* svgUtf8, size_t n) {
    Hash h = emitBlob(svgUtf8, n, BlobClass::Asset);
    putOp(Op::MakeSvg);
    putU32(id);
    putU16(static_cast<uint16_t>(targetW));
    putU16(static_cast<uint16_t>(targetH));
    putHash(h);
}

void Writer::makeText(uint32_t id, float sizePt,
                      float r, float g, float b, float a,
                      int32_t faceIndex,
                      const void* fontBytes, size_t fontN,
                      const void* textUtf8, size_t textN) {
    Hash fh = emitBlob(fontBytes, fontN, BlobClass::Asset);
    Hash th = emitBlob(textUtf8, textN);
    putOp(Op::MakeText);
    putU32(id);
    putF32(sizePt);
    putF32(r);
    putF32(g);
    putF32(b);
    putF32(a);
    putI32(faceIndex);
    putHash(fh);
    putHash(th);
}

void Writer::makeEncodedImage(uint32_t id, uint8_t format,
                              const void* encoded, size_t n) {
    Hash h = emitBlob(encoded, n, BlobClass::Asset);
    putOp(Op::MakeEncodedImage);
    putU32(id);
    putU8(format);
    putHash(h);
}

void Writer::present(uint16_t w, uint16_t h, uint8_t format,
                     const void* pixels, size_t rawBytes) {
    // Prefer LZ4 when it beats raw (typical for flat/UI-ish game frames).
    uint8_t encoding = kPresentEncRaw;
    const void* blobPtr = pixels;
    size_t blobSize = rawBytes;
    std::vector<uint8_t> compressed;
    if (rawBytes > 0 && rawBytes < static_cast<size_t>(LZ4_MAX_INPUT_SIZE)) {
        const int bound = LZ4_compressBound(static_cast<int>(rawBytes));
        if (bound > 0) {
            compressed.resize(static_cast<size_t>(bound));
            const int n = LZ4_compress_default(
                static_cast<const char*>(pixels),
                reinterpret_cast<char*>(compressed.data()),
                static_cast<int>(rawBytes), bound);
            if (n > 0 && static_cast<size_t>(n) < rawBytes) {
                compressed.resize(static_cast<size_t>(n));
                encoding = kPresentEncLz4;
                blobPtr = compressed.data();
                blobSize = compressed.size();
            }
        }
    }
    Hash content = emitBlob(blobPtr, blobSize);
    putOp(Op::Present);
    putU16(w);
    putU16(h);
    putU8(format);
    putU8(encoding);
    putU32(static_cast<uint32_t>(rawBytes));
    putHash(content);
}

std::vector<uint8_t> Writer::take() {
    std::vector<uint8_t> out;
    out.swap(buf_);
    return out;
}

// ── Reader ────────────────────────────────────────────────────────

Reader::Reader(Cache* playerCache) : cache_(playerCache) {}

uint8_t Reader::Cursor::u8() {
    if (!ok || p >= end) {
        ok = false;
        return 0;
    }
    return *p++;
}
uint16_t Reader::Cursor::u16() {
    uint8_t a = u8(), b = u8();
    return static_cast<uint16_t>(a | (uint16_t(b) << 8));
}
uint32_t Reader::Cursor::u32() {
    uint8_t a = u8(), b = u8(), c = u8(), d = u8();
    return uint32_t(a) | (uint32_t(b) << 8) | (uint32_t(c) << 16) | (uint32_t(d) << 24);
}
int32_t Reader::Cursor::i32() { return static_cast<int32_t>(u32()); }
float Reader::Cursor::f32() {
    uint32_t bits = u32();
    float v = 0.f;
    std::memcpy(&v, &bits, 4);
    return v;
}
Hash Reader::Cursor::hash() {
    Hash h{};
    auto s = bytes(16);
    if (s.size() == 16) std::memcpy(h.data(), s.data(), 16);
    return h;
}
std::span<const uint8_t> Reader::Cursor::bytes(size_t n) {
    if (!ok || static_cast<size_t>(end - p) < n) {
        ok = false;
        return {};
    }
    auto s = std::span<const uint8_t>(p, n);
    p += n;
    return s;
}
std::string Reader::Cursor::str() {
    const uint16_t n = u16();
    if (!ok || n == 0) return {};
    auto s = bytes(n);
    if (!ok) return {};
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

bool Reader::decode(std::span<const uint8_t> payload,
                    bool (*visit)(Op op, Cursor& c, void* user),
                    void* user) {
    Cursor c{payload.data(), payload.data() + payload.size(), true};
    if (cache_ && cache_->awaitingResync()) {
        // After a miss, only a cold frame (the server's SP2R answer) may run.
        Cursor peek = c;
        bool cold = false;
        if (peek.u16() == static_cast<uint16_t>(Op::FrameBegin)) {
            (void)peek.u32();  // seq
            cold = (peek.u8() & 1) != 0 && peek.ok;
        }
        if (!cold) {
            ++stats_.skippedAwaitingResync;
            return false;
        }
        cache_->endResync();
    }
    while (c.remain()) {
        uint16_t raw = c.u16();
        if (!c.ok) return false;
        auto op = static_cast<Op>(raw);
        ++stats_.opCount;

        if (op == Op::Blob) {
            Hash h = c.hash();
            uint32_t n = c.u32();
            auto body = c.bytes(n);
            if (!c.ok) return false;
            if (cache_) cache_->put(h, body.data(), body.size());
            stats_.fullBlobBytes += n;
            stats_.wireBlobBytes += n;
            ++stats_.fullBlobCount;
            // Re-wrap as a mini cursor for the visitor (empty payload; blob
            // side-effect is the cache). Pass a cursor positioned after the op
            // header fields already consumed — visitor for Blob sees nothing.
            Cursor empty{c.p, c.p, true};
            if (visit && !visit(op, empty, user)) return false;
            continue;
        }
        if (op == Op::BlobEx) {
            Hash h = c.hash();
            const uint8_t flags = c.u8();
            const uint32_t rawSize = c.u32();
            const uint32_t wireSize = c.u32();
            auto body = c.bytes(wireSize);
            if (!c.ok) return false;
            std::vector<uint8_t> raw;
            if (!decodeBlobBody(flags, body, rawSize, raw)) return false;
            if (cache_) cache_->put(h, std::move(raw), (flags & kBlobFlagPersist) != 0);
            stats_.fullBlobBytes += rawSize;
            stats_.wireBlobBytes += wireSize;
            ++stats_.fullBlobCount;
            Cursor empty{c.p, c.p, true};
            if (visit && !visit(Op::Blob, empty, user)) return false;
            continue;
        }
        if (op == Op::BlobChunkEx) {
            Hash h = c.hash();
            const uint8_t flags = c.u8();
            const uint32_t totalSize = c.u32();
            const uint32_t offset = c.u32();
            const uint32_t rawLen = c.u32();
            const uint32_t wireLen = c.u32();
            auto body = c.bytes(wireLen);
            if (!c.ok) return false;
            std::vector<uint8_t> raw;
            if (!decodeBlobBody(flags, body, rawLen, raw)) return false;
            if (cache_ && !cache_->putChunk(h, totalSize, offset, raw.data(), rawLen,
                                            (flags & kBlobFlagPersist) != 0)) {
                return false;
            }
            stats_.fullBlobBytes += rawLen;
            stats_.wireBlobBytes += wireLen;
            if (offset + rawLen == totalSize) ++stats_.fullBlobCount;
            Cursor empty{c.p, c.p, true};
            if (visit && !visit(Op::BlobChunk, empty, user)) return false;
            continue;
        }
        if (op == Op::BlobRef) {
            Hash h = c.hash();
            if (!c.ok) return false;
            const bool inMemory = cache_ && cache_->contains(h);
            if (!inMemory && !(cache_ && cache_->ensure(h))) {
                ++stats_.cacheMisses;
                missing_.push_back(h);
                if (cache_) cache_->noteMissing(h);
                return false;
            }
            if (inMemory) {
                if (cache_->store()) cache_->store()->touch(h);
            } else {
                ++stats_.storeHits;
            }
            ++stats_.refBlobCount;
            Cursor empty{c.p, c.p, true};
            if (visit && !visit(op, empty, user)) return false;
            continue;
        }
        if (op == Op::BlobChunk) {
            Hash h = c.hash();
            uint32_t totalSize = c.u32();
            uint32_t offset = c.u32();
            uint32_t chunkLen = c.u32();
            auto body = c.bytes(chunkLen);
            if (!c.ok) return false;
            if (cache_ && !cache_->putChunk(h, totalSize, offset, body.data(), chunkLen)) {
                return false;
            }
            stats_.fullBlobBytes += chunkLen;
            stats_.wireBlobBytes += chunkLen;
            if (offset + chunkLen == totalSize) ++stats_.fullBlobCount;
            Cursor empty{c.p, c.p, true};
            if (visit && !visit(op, empty, user)) return false;
            continue;
        }
        if (op == Op::End) break;

        // Hand the rest of this op to the visitor: it must consume exactly
        // the op's fields. We don't know lengths for every op here, so the
        // visitor reads via Cursor until the op is done. For sequential
        // well-formed streams the visitor's reads advance c.
        if (visit && !visit(op, c, user)) return false;
        if (!c.ok) return false;
    }
    return c.ok || c.p == c.end;
}

// ── Durable-cache handshake payloads (🎯T204.9) ───────────────────

std::vector<std::vector<uint8_t>> encodeBlobInventory(std::span<const Hash> hashes,
                                                      size_t maxPerMessage) {
    if (maxPerMessage == 0) maxPerMessage = wire::kMaxInventoryHashesPerMessage;
    std::vector<std::vector<uint8_t>> out;
    size_t i = 0;
    do {
        const size_t count = std::min(maxPerMessage, hashes.size() - i);
        const bool last = i + count == hashes.size();
        std::vector<uint8_t> p;
        p.reserve(sizeof(wire::BlobInventoryHeader) + count * 16);
        appendU32(p, wire::kBlobInventoryMagic);
        appendU16(p, wire::kBlobInventoryVersion);
        appendU16(p, last ? wire::kBlobInventoryFinal : uint16_t{0});
        appendU32(p, static_cast<uint32_t>(count));
        for (size_t j = 0; j < count; ++j)
            p.insert(p.end(), hashes[i + j].begin(), hashes[i + j].end());
        out.push_back(std::move(p));
        i += count;
    } while (i < hashes.size());
    return out;
}

bool parseBlobInventory(const uint8_t* payload, size_t len,
                        std::vector<Hash>& out, bool& isFinal) {
    constexpr size_t kHdr = sizeof(wire::BlobInventoryHeader);
    if (!payload || len < kHdr) return false;
    if (readU32(payload) != wire::kBlobInventoryMagic) return false;
    if (readU16(payload + 4) == 0) return false;  // version
    const uint16_t flags = readU16(payload + 6);
    const uint32_t count = readU32(payload + 8);
    if (count > wire::kMaxInventoryHashesPerMessage) return false;
    if (len - kHdr < static_cast<size_t>(count) * 16) return false;
    const uint8_t* p = payload + kHdr;
    for (uint32_t i = 0; i < count; ++i, p += 16) {
        Hash h;
        std::memcpy(h.data(), p, 16);
        out.push_back(h);
    }
    isFinal = (flags & wire::kBlobInventoryFinal) != 0;
    return true;
}

std::vector<uint8_t> encodeBlobResend(std::span<const Hash> hashes) {
    const size_t count = std::min<size_t>(hashes.size(), wire::kMaxResendHashesPerMessage);
    std::vector<uint8_t> p;
    p.reserve(sizeof(wire::BlobResendHeader) + count * 16);
    appendU32(p, wire::kBlobResendMagic);
    appendU16(p, wire::kBlobResendVersion);
    appendU16(p, 0);
    appendU32(p, static_cast<uint32_t>(count));
    for (size_t j = 0; j < count; ++j)
        p.insert(p.end(), hashes[j].begin(), hashes[j].end());
    return p;
}

bool parseBlobResend(const uint8_t* payload, size_t len, std::vector<Hash>& out) {
    constexpr size_t kHdr = sizeof(wire::BlobResendHeader);
    if (!payload || len < kHdr) return false;
    if (readU32(payload) != wire::kBlobResendMagic) return false;
    if (readU16(payload + 4) == 0) return false;
    const uint32_t count = readU32(payload + 8);
    if (count > wire::kMaxResendHashesPerMessage) return false;
    if (len - kHdr < static_cast<size_t>(count) * 16) return false;
    const uint8_t* p = payload + kHdr;
    for (uint32_t i = 0; i < count; ++i, p += 16) {
        Hash h;
        std::memcpy(h.data(), p, 16);
        out.push_back(h);
    }
    return true;
}

// ── Synthetic scene ───────────────────────────────────────────────

namespace {

std::vector<uint8_t> solidRgba(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = r;
        px[i + 1] = g;
        px[i + 2] = b;
        px[i + 3] = 255;
    }
    // Sprinkle noise so hashes differ between textures / churn frames.
    for (size_t i = 0; i < px.size(); i += 64)
        px[i] = static_cast<uint8_t>(px[i] ^ (i * 17u));
    return px;
}

} // namespace

SyntheticScene SyntheticScene::tiltbuggyLike() {
    SyntheticScene s;
    // ~512×512 RGBA dirt/asphalt stand-ins (~1 MB each) + modest mesh.
    s.texDirt = solidRgba(512, 512, 140, 100, 60);
    s.texAsphalt = solidRgba(512, 512, 50, 50, 55);
    s.meshVerts.resize(256 * 20); // 256 MeshVertex-ish
    s.meshIdx.resize(256 * 3 * sizeof(uint16_t));
    for (size_t i = 0; i < s.meshVerts.size(); ++i)
        s.meshVerts[i] = static_cast<uint8_t>(i * 3);
    for (size_t i = 0; i < s.meshIdx.size(); ++i)
        s.meshIdx[i] = static_cast<uint8_t>(i);
    return s;
}

void SyntheticScene::writeFrame(Writer& w, uint32_t seq, bool firstFrame,
                                bool forceTextureChurn) const {
    w.frameBegin(seq, firstFrame);
    if (firstFrame) {
        w.makeImage(1, 512, 512, /*RGBA8*/ 0x10, texDirt.data(), texDirt.size());
        w.makeImage(2, 512, 512, 0x10, texAsphalt.data(), texAsphalt.size());
        w.makeBuffer(1, static_cast<uint32_t>(meshVerts.size()), /*vertex*/ 1,
                     meshVerts.data(), meshVerts.size());
        w.makeBuffer(2, static_cast<uint32_t>(meshIdx.size()), /*index*/ 2,
                     meshIdx.data(), meshIdx.size());
    } else if (forceTextureChurn) {
        // Create-tax trial: re-upload a modified dirt texture.
        auto churn = texDirt;
        churn[0] ^= 0xff;
        w.updateImage(1, churn.data(), churn.size());
    }

    float clear[4] = {0.5f, 0.7f, 0.9f, 1.f};
    w.beginPass(clear, true);
    w.applyPipeline(/*sprite-like*/ 1);
    uint32_t vbufs[] = {1};
    uint32_t imgs[] = {1, 2};
    w.applyBindings(vbufs, 2, imgs);

    // Per-frame uniforms: MVP + a few floats (~128 B), changing every frame.
    alignas(16) uint8_t ubo[128]{};
    std::memcpy(ubo, &seq, sizeof(seq));
    float t = static_cast<float>(seq) * 0.016f;
    std::memcpy(ubo + 16, &t, sizeof(t));
    w.applyUniforms(0, ubo, sizeof(ubo));

    // ~dozen draws (terrain chunks + buggy + UI).
    for (int i = 0; i < 12; ++i)
        w.draw(i * 100, 100, 1);

    w.endPass();
    w.commit();
    w.frameEnd();
}

size_t H264Estimate::bytesForFrames(int n, int keyEvery) const {
    if (n <= 0) return 0;
    size_t total = 0;
    for (int i = 0; i < n; ++i) {
        if (i % keyEvery == 0)
            total += keyframeBytes;
        else
            total += pframeBytes;
    }
    return total;
}

H264Estimate estimateH264FullRes(int width, int height) {
    // Empirical-ish floor from the tiled H.264 path at full res on LAN/Wi-Fi
    // sessions: keyframes are large; P-frames smaller but still non-trivial.
    // Scale by megapixels from a 1920×1080 baseline of ~80 KB key / ~12 KB P
    // at CRF~36 (order-of-magnitude, not a codec model).
    const double mp = (double)width * (double)height / (1920.0 * 1080.0);
    H264Estimate e;
    e.keyframeBytes = static_cast<size_t>(80000 * mp);
    e.pframeBytes = static_cast<size_t>(12000 * mp);
    if (e.keyframeBytes < 20000) e.keyframeBytes = 20000;
    if (e.pframeBytes < 3000) e.pframeBytes = 3000;
    return e;
}

// ── Live capture + image registry ─────────────────────────────────
//
// Wire/input threads may call closeWire → setLiveCapture(nullptr) +
// resetSession while the game/render thread is mid noteRegisteredImage
// / emitBlob. All g_live and LiveCapture Writer mutations take g_liveMu.

namespace {

std::mutex g_liveMu;
std::unordered_map<std::uint32_t, LiveCapture*> g_liveBySession;  // T175.6
std::uint32_t g_activeSid = 0;
LiveCapture* g_live = nullptr;  // active session's sink — hot-path cache

std::uint32_t liveLenientSid() {
    const auto live = ge::liveSessionIds();
    return live.size() == 1 ? live.front() : 0u;
}

std::unordered_map<uint32_t, ImageRecipe>& imageRegistry() {
    static std::unordered_map<uint32_t, ImageRecipe> m;
    return m;
}

// 🎯T169: default off — see CmdStream.h. Atomic because the stream host
// enables from its own thread before the game loop starts.
std::atomic<bool> g_imageRecipesEnabled{false};

} // namespace

void setImageRecipesEnabled(bool enabled) {
    g_imageRecipesEnabled.store(enabled, std::memory_order_relaxed);
}

bool imageRecipesEnabled() {
    return g_imageRecipesEnabled.load(std::memory_order_relaxed);
}

void unregisterImage(uint32_t imageId) {
    // Unconditional (not gated on enabled): an entry may exist from before a
    // disable, and sokol recycles id slots across generations.
    if (imageId != 0) imageRegistry().erase(imageId);
}

size_t imageRecipeCount() { return imageRegistry().size(); }

void setLiveCapture(LiveCapture* cap) { setLiveCapture(liveLenientSid(), cap); }
void setLiveCapture(std::uint32_t sessionId, LiveCapture* cap) {
    std::lock_guard<std::mutex> lk(g_liveMu);
    g_liveBySession[sessionId] = cap;
    if (g_activeSid == sessionId) g_live = cap;  // refresh the hot cache
}
LiveCapture* liveCapture() {
    std::lock_guard<std::mutex> lk(g_liveMu);
    return g_live;
}
void bindActiveCapture(std::uint32_t sessionId) {
    std::lock_guard<std::mutex> lk(g_liveMu);
    g_activeSid = sessionId;
    auto it = g_liveBySession.find(sessionId);
    g_live = it != g_liveBySession.end() ? it->second : nullptr;
}

void registerImagePixels(uint32_t imageId, uint16_t w, uint16_t h,
                         const void* rgba, size_t n) {
    if (!imageRecipesEnabled()) return; // 🎯T169
    if (!rgba || n == 0 || imageId == 0) return;
    ImageRecipe rec;
    rec.kind = ImageRecipeKind::Pixels;
    rec.w = w;
    rec.h = h;
    rec.rgba.assign(static_cast<const uint8_t*>(rgba),
                    static_cast<const uint8_t*>(rgba) + n);
    imageRegistry()[imageId] = std::move(rec);
}

void registerImageSvg(uint32_t imageId, std::string_view svg,
                      int16_t targetW, int16_t targetH,
                      uint16_t rasterW, uint16_t rasterH) {
    if (!imageRecipesEnabled()) return; // 🎯T169
    if (imageId == 0 || svg.empty()) return;
    ImageRecipe rec;
    rec.kind = ImageRecipeKind::Svg;
    rec.w = rasterW;
    rec.h = rasterH;
    rec.svg.assign(svg);
    rec.svgTargetW = targetW;
    rec.svgTargetH = targetH;
    imageRegistry()[imageId] = std::move(rec);
}

void registerImageText(uint32_t imageId, std::string_view text,
                       const void* fontBytes, size_t fontN, int32_t faceIndex,
                       float sizePt, float r, float g, float b, float a,
                       uint16_t rasterW, uint16_t rasterH) {
    if (!imageRecipesEnabled()) return; // 🎯T169
    if (imageId == 0 || text.empty() || !fontBytes || fontN == 0) return;
    ImageRecipe rec;
    rec.kind = ImageRecipeKind::Text;
    rec.w = rasterW;
    rec.h = rasterH;
    rec.text.assign(text);
    rec.fontBytes.assign(static_cast<const uint8_t*>(fontBytes),
                         static_cast<const uint8_t*>(fontBytes) + fontN);
    rec.faceIndex = faceIndex;
    rec.sizePt = sizePt;
    rec.colorR = r;
    rec.colorG = g;
    rec.colorB = b;
    rec.colorA = a;
    imageRegistry()[imageId] = std::move(rec);
}

void registerImageEncoded(uint32_t imageId, uint8_t format,
                          const void* encoded, size_t n,
                          uint16_t w, uint16_t h) {
    if (!imageRecipesEnabled()) return; // 🎯T169
    if (imageId == 0 || !encoded || n == 0) return;
    ImageRecipe rec;
    rec.kind = ImageRecipeKind::Encoded;
    rec.w = w;
    rec.h = h;
    rec.encoded.assign(static_cast<const uint8_t*>(encoded),
                       static_cast<const uint8_t*>(encoded) + n);
    rec.encodedFormat = format;
    imageRegistry()[imageId] = std::move(rec);
}

bool lookupImagePixels(uint32_t imageId, uint16_t& w, uint16_t& h,
                       const std::vector<uint8_t>*& px) {
    auto it = imageRegistry().find(imageId);
    if (it == imageRegistry().end()) return false;
    if (it->second.kind != ImageRecipeKind::Pixels || it->second.rgba.empty())
        return false;
    w = it->second.w;
    h = it->second.h;
    px = &it->second.rgba;
    return true;
}

const ImageRecipe* lookupImageRecipe(uint32_t imageId) {
    auto it = imageRegistry().find(imageId);
    if (it == imageRegistry().end()) return nullptr;
    return &it->second;
}

void LiveCapture::begin(uint32_t seq, Cache* serverCache,
                        uint16_t contentW, uint16_t contentH) {
    // 🎯T169: capture requires recipes for textures created from here on.
    setImageRecipesEnabled(true);
    std::lock_guard<std::mutex> lk(g_liveMu);
    cache_ = serverCache;
    w_ = std::make_unique<Writer>(serverCache);
    w_->frameBegin(seq, /*fullState*/ imagesEmitted_.empty(),
                   contentW, contentH);
    active_ = true;
    runCount_ = 0;
}

void LiveCapture::noteImage(uint32_t imageId, uint16_t w, uint16_t h,
                            const void* rgba, size_t n) {
    std::lock_guard<std::mutex> lk(g_liveMu);
    if (g_live != this || !active_ || !w_ || !rgba || n == 0) return;
    if (imagesEmitted_.count(imageId)) return;
    // Prefer a registered recipe if present for this id.
    if (const ImageRecipe* rec = lookupImageRecipe(imageId)) {
        if (rec->kind != ImageRecipeKind::Pixels) {
            // Inlined (already hold g_liveMu — do not re-enter noteRegisteredImage).
            if (imagesEmitted_.count(imageId)) return;
            switch (rec->kind) {
            case ImageRecipeKind::Svg:
                w_->makeSvg(imageId, rec->svgTargetW, rec->svgTargetH,
                            rec->svg.data(), rec->svg.size());
                break;
            case ImageRecipeKind::Text:
                w_->makeText(imageId, rec->sizePt,
                             rec->colorR, rec->colorG, rec->colorB, rec->colorA,
                             rec->faceIndex,
                             rec->fontBytes.data(), rec->fontBytes.size(),
                             rec->text.data(), rec->text.size());
                break;
            case ImageRecipeKind::Encoded:
                w_->makeEncodedImage(imageId, rec->encodedFormat,
                                     rec->encoded.data(), rec->encoded.size());
                break;
            case ImageRecipeKind::Pixels:
                break;
            }
            imagesEmitted_[imageId] = true;
            return;
        }
    }
    // pixelFormat 0x10 = RGBA8 (matches SyntheticScene convention)
    w_->makeImage(imageId, w, h, 0x10, rgba, n);
    imagesEmitted_[imageId] = true;
}

void LiveCapture::noteRegisteredImage(uint32_t imageId) {
    std::lock_guard<std::mutex> lk(g_liveMu);
    // Drop work if wire thread disarmed us mid-frame (closeWire).
    if (g_live != this || !active_ || !w_ || imageId == 0) return;
    if (imagesEmitted_.count(imageId)) return;
    const ImageRecipe* rec = lookupImageRecipe(imageId);
    if (!rec) return;
    switch (rec->kind) {
    case ImageRecipeKind::Svg:
        w_->makeSvg(imageId, rec->svgTargetW, rec->svgTargetH,
                    rec->svg.data(), rec->svg.size());
        break;
    case ImageRecipeKind::Text:
        w_->makeText(imageId, rec->sizePt,
                     rec->colorR, rec->colorG, rec->colorB, rec->colorA,
                     rec->faceIndex,
                     rec->fontBytes.data(), rec->fontBytes.size(),
                     rec->text.data(), rec->text.size());
        break;
    case ImageRecipeKind::Encoded:
        w_->makeEncodedImage(imageId, rec->encodedFormat,
                             rec->encoded.data(), rec->encoded.size());
        break;
    case ImageRecipeKind::Pixels:
        if (rec->rgba.empty()) return;
        w_->makeImage(imageId, rec->w, rec->h, 0x10,
                      rec->rgba.data(), rec->rgba.size());
        break;
    }
    imagesEmitted_[imageId] = true;
}

void LiveCapture::spriteRun(uint32_t imageId, const void* verts, uint16_t nVerts,
                            const float mvp[16]) {
    std::lock_guard<std::mutex> lk(g_liveMu);
    if (g_live != this || !active_ || !w_ || !verts || nVerts == 0 || !mvp)
        return;
    w_->spriteRun(imageId, verts, nVerts, mvp);
    ++runCount_;
}

std::vector<uint8_t> LiveCapture::end() {
    std::lock_guard<std::mutex> lk(g_liveMu);
    if (!active_ || !w_) return {};
    w_->frameEnd();
    lastStats_ = w_->stats();
    active_ = false;
    const size_t runs = runCount_;
    auto payload = w_->take();
    if (runs == 0) return {};
    return payload;
}

void LiveCapture::resetSession() {
    std::lock_guard<std::mutex> lk(g_liveMu);
    imagesEmitted_.clear();
    active_ = false;
    w_.reset();
    runCount_ = 0;
    lastStats_ = {};
    cache_ = nullptr;
}

} // namespace ge::cmdstream
