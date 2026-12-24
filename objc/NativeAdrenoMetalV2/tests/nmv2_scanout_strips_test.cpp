// SPDX-License-Identifier: MIT
// Host test of the scanout strip planner (NMV2ScanoutStrips.h): runs each plan as an A2D engine would, on real bytes.
#include "../NMV2ScanoutStrips.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace nm_v2_scanout;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

// Runs the plan and returns checkPattern's verdict. Registers' alignment rules are checked on the way.
static uint32_t runPlan(const StripPlan &p, uint64_t rowBytes, uint32_t rows, uint64_t srcStride, uint64_t dstStride, uint64_t dstBytes,
                        int skipStrip = -1) {
    std::vector<uint32_t> source((srcStride * rows) / 4);
    std::vector<uint32_t> target((dstBytes + 3) / 4);
    fillPattern(source.data(), srcStride * rows);
    std::memset(target.data(), kGuardByte, dstBytes);
    std::vector<uint8_t> written(dstBytes);
    CHECK(p.srcPitch % 64 == 0 && p.dstPitch % 64 == 0);
    uint32_t total = 0;
    for (uint32_t k = 0; k < p.count; ++k) {
        const StripPlan::Strip &s = p.strips[k];
        CHECK(s.dstOffset % 64 == 0 && s.srcOffset % 64 == 0 && s.rows);
        // The bounds newTextureWithDescriptor:offset:bytesPerRow: applies to the view.
        CHECK(s.dstOffset + (s.rows - 1) * p.dstPitch + (uint64_t)(s.x + p.width) * p.pixelBytes <= dstBytes);
        total += s.rows;
        if ((int)k == skipStrip) continue;
        for (uint32_t y = 0; y < s.rows; ++y) {
            const uint64_t from = s.srcOffset + y * p.srcPitch, to = s.dstOffset + y * p.dstPitch + (uint64_t)s.x * p.pixelBytes;
            const uint64_t bytes = (uint64_t)p.width * p.pixelBytes;
            CHECK(from + bytes <= srcStride * rows && to + bytes <= dstBytes);
            std::memcpy(reinterpret_cast<uint8_t *>(target.data()) + to, reinterpret_cast<uint8_t *>(source.data()) + from, bytes);
            for (uint64_t b = 0; b < bytes; ++b) CHECK(!written[to + b]++);
        }
    }
    CHECK(total == rows);
    return checkPattern(target.data(), dstBytes, dstStride, srcStride, rowBytes, rows);
}

int main() {
    StripPlan p;
    // amethyst: 1220x2712 BGRX, surface pitch 5120, scanout pitch 4880, 13234560 bytes, mapped in 16K pages.
    const uint64_t exact = 4880ull * 2712, mapped = (exact + 16383) & ~16383ull;
    CHECK(exact == 13234560);
    for (const uint64_t bytes : {exact, mapped}) {
        for (const uint64_t srcStride : {4928ull, 5120ull}) {
            CHECK(planStrips(4880, 2712, srcStride, srcStride * 2712, 4880, bytes, p) == StripError::None);
            CHECK(p.count == 4 && p.pixelBytes == 16 && p.width == 305 && p.dstPitch == 19520 && p.srcPitch == srcStride * 4);
            for (uint32_t k = 0; k < 4; ++k)
                CHECK(p.strips[k].rows == 678 && p.strips[k].x == k && p.strips[k].dstOffset == k * 4864ull);
            CHECK(runPlan(p, 4880, 2712, srcStride, 4880, bytes) == 0);
        }
    }
    // A lost strip is found: at its first row.
    for (int k = 0; k < 4; ++k) CHECK(runPlan(p, 4880, 2712, 5120, 4880, exact, k) == (uint32_t)k + 1);
    // So is a stray write behind the last row.
    {
        std::vector<uint32_t> t(mapped / 4);
        std::memset(t.data(), kGuardByte, mapped);
        for (uint64_t y = 0; y < 2712; ++y)
            for (uint64_t x = 0; x < 1220; ++x) t[y * 1220 + x] = patternWord(y * 1280 + x);
        CHECK(checkPattern(t.data(), mapped, 4880, 5120, 4880, 2712) == 0);
        t.back() = 0;
        CHECK(checkPattern(t.data(), mapped, 4880, 5120, 4880, 2712) == 2713);
    }

    // Every 4-byte target pitch around a small frame, with and without padding, odd row counts included.
    for (uint32_t width = 1; width <= 40; ++width)
        for (uint32_t pad = 0; pad < 20; ++pad)
            for (const uint32_t rows : {16u, 17u, 31u}) {
                const uint64_t row = width * 4, dst = row + pad * 4, src = ((row + 63) & ~63ull) + 64;
                const uint64_t bytes = (rows - 1) * dst + row;  // not one byte to spare
                const StripError e = planStrips(row, rows, src, src * rows, dst, bytes, p);
                CHECK(e == StripError::None);
                CHECK(runPlan(p, row, rows, src, dst, bytes) == 0);
            }

    // Refusals.
    CHECK(planStrips(4880, 2712, 4880, exact, 4880, exact, p) == StripError::SourcePitch && p.count == 0);
    CHECK(planStrips(4880, 2712, 4864, exact, 4880, exact, p) == StripError::SourcePitch);
    CHECK(planStrips(4880, 2712, 5120, 5120ull * 2712 - 241, 4880, exact, p) == StripError::SourceBounds);
    CHECK(planStrips(4880, 2712, 5120, 5120ull * 2712, 4880, exact - 1, p) == StripError::TargetBounds);
    CHECK(planStrips(4880, 2712, 5120, 5120ull * 2712, 4882, ~0ull, p) == StripError::TargetPitch);
    CHECK(planStrips(4880, 2712, 5120, 5120ull * 2712, 4876, ~0ull, p) == StripError::TargetPitch);
    CHECK(planStrips(4882, 2712, 5120, 5120ull * 2712, 4884, ~0ull, p) == StripError::Size);
    CHECK(planStrips(4880, 0, 5120, 0, 4880, 0, p) == StripError::Size);
    CHECK(planStrips(4880, 2, 5120, 10240, 4880, exact, p) == StripError::Limits);           // fewer rows than strips
    CHECK(planStrips(64, 64, 0x100000, ~0ull >> 1, 68, ~0ull, p) == StripError::Limits);     // source pitch * 16
    std::puts("PASS: nmv2_scanout_strips_test");
}
