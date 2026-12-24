// SPDX-License-Identifier: MIT
// Plans the GPU copy of a linear frame into a scanout whose row pitch is not a multiple of 64 bytes.
//
// The A2D engine takes its destination base and pitch in 64-byte units (Mesa a6xx.xml RB_A2D_DEST_BUFFER_PITCH, shr 6), so
// one blit cannot step through 4880-byte rows. Every n-th row can be stepped through, with n = 64 / gcd(pitch, 64):
// for 4880 bytes, n = 4 and the pitch becomes 19520 = 305 * 64. The copy is therefore n blits ("strips"); strip k copies
// rows k, k + n, k + 2n... Its first row starts inside a 64-byte unit; the unit's start is the blit's base and the rest
// is the x origin. Mesa does the same with one row per blit (tu_copy_image_to_buffer, tu_clear_blit.cc).
//
// Neighbouring rows belong to different strips and share a 64-byte unit where they meet, so the strips must be ordered
// with a colour cache clean and invalidate between them. metal-plan emits it: all strips are views of one buffer.
//
// Plain C++ without Metal, so that it is tested on the host (tests/nmv2_scanout_strips_test.cpp).
#pragma once
#include <stdint.h>

namespace nm_v2_scanout {

struct StripPlan {
    static constexpr uint32_t kMaxStrips = 16;       // 64 / 4: any 4-byte pitch
    static constexpr uint32_t kMaxSide = 16384;      // Metal texture side; the A2D coordinates reach further
    static constexpr uint64_t kMaxSrcPitch = 0x1FFFC0; // TPL1_A2D_SRC_TEXTURE_PITCH, a 2D texture's 64-byte units
    static constexpr uint64_t kMaxDstPitch = 0xFFFFull * 64; // RB_A2D_DEST_BUFFER_PITCH, 16 bits of 64-byte units

    uint32_t count = 0;       // number of strips
    uint32_t pixelBytes = 0;  // 16 (RGBA32Uint) or 4 (R32Uint): raw integers, so the bytes are copied unchanged
    uint32_t width = 0;       // copy width in those pixels
    uint64_t srcPitch = 0, dstPitch = 0;
    struct Strip {
        uint64_t srcOffset, dstOffset;  // dstOffset is a multiple of 64
        uint32_t x;                     // destination x origin in pixels
        uint32_t rows;
    } strips[kMaxStrips] = {};
};

enum class StripError : uint32_t { None = 0, Size, SourcePitch, TargetPitch, Limits, SourceBounds, TargetBounds };

// Rows of rowBytes bytes: source (pitch srcStride, srcBytes long) to target (pitch dstStride, dstBytes long).
static inline StripError planStrips(uint64_t rowBytes, uint32_t rows, uint64_t srcStride, uint64_t srcBytes, uint64_t dstStride,
                                    uint64_t dstBytes, StripPlan &out) {
    out = StripPlan{};
    if (!rowBytes || (rowBytes & 3) || rowBytes > StripPlan::kMaxSide * 16ull || !rows || rows > StripPlan::kMaxSide)
        return StripError::Size;
    if (srcStride < rowBytes || (srcStride & 63) || srcStride > StripPlan::kMaxSrcPitch) return StripError::SourcePitch;
    if (dstStride < rowBytes || (dstStride & 3) || dstStride > StripPlan::kMaxDstPitch) return StripError::TargetPitch;
    if ((rows - 1) * srcStride + rowBytes > srcBytes) return StripError::SourceBounds;
    if ((rows - 1) * dstStride + rowBytes > dstBytes) return StripError::TargetBounds;

    uint32_t n = 1;
    while ((dstStride * n) & 63) n *= 2;  // ends at 16 at the latest: the pitch is a multiple of 4
    if (n > rows) return StripError::Limits;
    StripPlan p;
    p.count = n;
    // Every strip starts at a multiple of the pitch, so a pitch in whole 16-byte pixels keeps all origins whole too.
    p.pixelBytes = !(rowBytes & 15) && !(dstStride & 15) ? 16 : 4;
    p.width = (uint32_t)(rowBytes / p.pixelBytes);
    p.srcPitch = srcStride * n;
    p.dstPitch = dstStride * n;
    if (p.srcPitch > StripPlan::kMaxSrcPitch || p.dstPitch > StripPlan::kMaxDstPitch) return StripError::Limits;
    for (uint32_t k = 0; k < n; ++k) {
        const uint64_t start = k * dstStride;
        StripPlan::Strip &s = p.strips[k];
        s.srcOffset = k * srcStride;
        s.dstOffset = start & ~63ull;
        s.x = (uint32_t)((start & 63) / p.pixelBytes);
        s.rows = (rows - k + n - 1) / n;
        // The view's width is x + width: it has to fit both a texture and the strip's pitch.
        if (s.x + p.width > StripPlan::kMaxSide || (uint64_t)(s.x + p.width) * p.pixelBytes > p.dstPitch) return StripError::Limits;
    }
    out = p;
    return StripError::None;
}

// The self-check's test picture: every 32-bit word of the source differs from its neighbours in x and y.
static inline uint32_t patternWord(uint64_t index) {
    uint64_t v = (index + 1) * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(v >> 32) ^ (uint32_t)v;
}
static constexpr uint8_t kGuardByte = 0xA5;

static inline void fillPattern(void *source, uint64_t bytes) {
    uint32_t *w = static_cast<uint32_t *>(source);
    for (uint64_t i = 0; i < bytes / 4; ++i) w[i] = patternWord(i);
}

// Compares the whole target with the test picture. Bytes no row covers must still be kGuardByte. Returns 0 when all is
// right, otherwise 1 + the first wrong row (rows + 1: behind the last row).
static inline uint32_t checkPattern(const void *target, uint64_t dstBytes, uint64_t dstStride, uint64_t srcStride, uint64_t rowBytes,
                                    uint32_t rows) {
    const uint8_t *t = static_cast<const uint8_t *>(target);
    for (uint32_t y = 0; y < rows; ++y) {
        const uint32_t *row = reinterpret_cast<const uint32_t *>(t + y * dstStride);
        const uint64_t first = y * srcStride / 4;
        for (uint64_t x = 0; x < rowBytes / 4; ++x)
            if (row[x] != patternWord(first + x)) return y + 1;
        const uint64_t end = y + 1 < rows ? dstStride : dstBytes - y * dstStride;
        for (uint64_t b = rowBytes; b < end; ++b)
            if (t[y * dstStride + b] != kGuardByte) return y + 1 < rows ? y + 1 : rows + 1;
    }
    return 0;
}

}  // namespace nm_v2_scanout
