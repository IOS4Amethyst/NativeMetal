// Host test of NMV2CompositorCover.h: random passes are painted pixel by pixel with and without the draws it leaves out.
#include "../NMV2CompositorCover.h"
#include <stdio.h>
#include <stdlib.h>
#include <random>
#include <vector>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
using namespace nm_v2_cover;

static constexpr int W = 122, H = 171;
struct Vertex { float p[4]; float other[8]; };
struct Mesh { std::vector<Vertex> v; std::vector<uint16_t> i; bool strip = false; };

static void ortho(float *m) {
    const float o[16] = {2.0f / W, 0, 0, 0, 0, -2.0f / H, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    memcpy(m, o, sizeof(o));
}
static void quad(Mesh &m, float x0, float y0, float x1, float y1, float turn = 0) {
    const uint16_t b = (uint16_t)m.v.size();
    const float c[4][2] = {{x0, y0}, {x1, y0}, {x0, y1}, {x1, y1}};
    for (const auto &p : c) m.v.push_back({{p[0] * cosf(turn) - p[1] * sinf(turn), p[0] * sinf(turn) + p[1] * cosf(turn), 0, 1}, {}});
    for (int k : {0, 1, 2, 2, 1, 3}) m.i.push_back((uint16_t)(b + k));
}
static Draw make(const Mesh &m, bool opaque, uint32_t ordinal) {
    Draw d = {};
    d.positions = (const uint8_t *)m.v.data(); d.positionBytes = m.v.size() * sizeof(Vertex); d.stride = sizeof(Vertex);
    d.indices = m.i.empty() ? nullptr : (const uint8_t *)m.i.data(); d.indexBytes = 2;
    d.count = (uint32_t)(m.i.empty() ? m.v.size() : m.i.size()); d.strip = m.strip; d.opaque = opaque;
    ortho(d.matrix);
    d.viewport[2] = W; d.viewport[3] = H; d.clip = {0, 0, W, H}; d.ordinal = ordinal;
    return d;
}
// Edge functions on a 1/256 pixel grid with the top-left rule, like the GPU.
static void paint(std::vector<uint32_t> &image, const Draw &d) {
    for (uint32_t k = 0; k < triangles(d); ++k) {
        int64_t x[3], y[3];
        const uint32_t start = d.strip ? k : k * 3;
        for (uint32_t j = 0; j < 3; ++j) {
            Corner c;
            CHECK(corner(d, start + j, &c));
            x[j] = llroundf(c.x * 256); y[j] = llroundf(c.y * 256);
        }
        const int64_t area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (area == 0) continue;
        if (area < 0) { std::swap(x[1], x[2]); std::swap(y[1], y[2]); }
        for (int py = d.clip.y0; py < d.clip.y1; ++py) for (int px = d.clip.x0; px < d.clip.x1; ++px) {
            bool in = true;
            for (int j = 0; j < 3 && in; ++j) {
                const int n = (j + 1) % 3;
                const int64_t ex = x[n] - x[j], ey = y[n] - y[j];
                const int64_t w = ex * (py * 256 + 128 - y[j]) - ey * (px * 256 + 128 - x[j]);
                in = w > 0 || (w == 0 && (ey < 0 || (ey == 0 && ex > 0)));
            }
            if (!in) continue;
            uint32_t &p = image[(size_t)py * W + px];
            p = d.opaque ? d.ordinal + 1 : (p * 31u + d.ordinal + 7u);
        }
    }
}

int main() {
    uint32_t out[kMaxDraws]; uint64_t pixels = 0;
    {   // What kaud68 showed: plain fills, the opaque picture, a blended layer. The top two stay.
        std::vector<Mesh> m(7);
        for (Mesh &one : m) quad(one, 0, 0, W, H);
        std::vector<Draw> d;
        for (uint32_t i = 0; i < 7; ++i) d.push_back(make(m[i], i != 6, i));
        CHECK(hiddenDraws(d.data(), 7, out, &pixels) == 5 && out[0] == 4 && out[4] == 0);
        CHECK(pixels > 5ull * W * H - 100 && pixels < 5ull * W * H + 100);
        d[5].opaque = false;                                                  // now draw 4 is on top of the opaque ones
        CHECK(hiddenDraws(d.data(), 7, out, &pixels) == 4 && out[0] == 3);
        d[4].clip = {0, 0, W, H - 1};                                         // one row of the others shows
        CHECK(hiddenDraws(d.data(), 7, out, &pixels) == 3 && out[0] == 2);
        d[3].clip = d[2].clip = d[1].clip = d[0].clip = d[4].clip;
        CHECK(hiddenDraws(d.data(), 7, out, &pixels) == 4);
        for (Vertex &v : m[4].v) v.p[2] = 2;                                  // clipped away by the GPU: covers nothing
        CHECK(hiddenDraws(d.data(), 5, out, &pixels) == 3);
        for (Vertex &v : m[4].v) { v.p[2] = 0; v.p[3] = 2; }                  // perspective: not understood
        CHECK(hiddenDraws(d.data(), 5, out, &pixels) == 3);
        for (Vertex &v : m[4].v) v.p[3] = NAN;
        CHECK(hiddenDraws(d.data(), 5, out, &pixels) == 3);
        d[4].positionBytes -= 40;                                             // a corner outside the buffer
        CHECK(hiddenDraws(d.data(), 5, out, &pixels) == 3);
        d[4].first = -1;
        CHECK(hiddenDraws(d.data(), 5, out, &pixels) == 3);
        d[4].first = INT32_MAX;
        CHECK(hiddenDraws(d.data(), 5, out, &pixels) == 3);
    }
    {   // One triangle, or the same half twice, is no rectangle; a strip of four is.
        Mesh back, half, twice, strip;
        quad(back, 0, 0, W, H); quad(half, 0, 0, W, H); half.i.resize(3);
        quad(twice, 0, 0, W, H); for (int k = 0; k < 3; ++k) twice.i[3 + k] = twice.i[k];
        quad(strip, 0, 0, W, H); strip.i.clear(); strip.strip = true;
        for (const Mesh *top : {&half, &twice, &strip}) {
            Draw d[2] = {make(back, true, 0), make(*top, true, 1)};
            CHECK(hiddenDraws(d, 2, out, &pixels) == (top == &strip ? 1u : 0u));
        }
    }
    {   // How much a pass paints, and whether that is worth tiles.
        Mesh full, small, strip;
        quad(full, 0, 0, W, H); quad(small, 10, 10, 30, 20);
        quad(strip, 0, 0, W, H); strip.i.clear(); strip.strip = true;
        const uint64_t all = (uint64_t)W * H;
        Draw d[4] = {make(full, true, 0), make(small, false, 1), make(strip, false, 2), make(full, false, 3)};
        Painted p = paintedPixels(d, 2, nullptr, 0);
        CHECK(p.opaque == all && p.blended >= 200 && p.blended <= 260);       // the edge pixels may count twice
        CHECK(!tilesPay(p, W, H));                                            // one opaque layer: directly
        p = paintedPixels(d, 3, nullptr, 0);
        CHECK(p.opaque == all && p.blended >= all && tilesPay(p, W, H));      // the wallpaper under one blended layer
        const uint32_t gone[1] = {2};
        CHECK(!tilesPay(paintedPixels(d, 3, gone, 1), W, H));                 // hidden draws do not count
        CHECK(!tilesPay(paintedPixels(d + 1, 1, nullptr, 0), W, H));
        CHECK(!tilesPay(paintedPixels(d + 3, 1, nullptr, 0), W, H));          // one blended layer: directly
        CHECK(tilesPay(paintedPixels(d + 2, 2, nullptr, 0), W, H));
        d[3].clip = {0, 0, W, 10};
        CHECK(paintedPixels(d + 3, 1, nullptr, 0).blended == 10ull * W);
        d[3].first = INT32_MAX;                                               // unreadable: its clip rectangle
        CHECK(paintedPixels(d + 3, 1, nullptr, 0).blended == 10ull * W);
        CHECK(paintedPixels(d, 0, nullptr, 0).blended == 0);
    }
    {   // Compressed target: the video screen is drawn directly, a stack of blended layers with tiles.
        const Areas screen = {{0, 160, 1220, 2400}, {0, 160, 1220, 2400}};   // the log's video pass
        const uint64_t all = 1220ull * 2712;
        CHECK(tilesPay({1220ull * 2240, 1000000}, screen) && !tilesPayPacked({1220ull * 2240, 1000000}, screen));
        CHECK(!tilesPayPacked({all, all}, screen));
        CHECK(!tilesPayPacked({0, 3 * all}, {{0, 0, 1220, 2712}, {0, 0, 0, 0}}));
        CHECK(tilesPayPacked({all, 6 * all}, screen));
        CHECK(!tilesPayPacked({0, 0}, {{0, 0, 0, 0}, {0, 0, 0, 0}}));
    }
    std::mt19937 rng(20261228);
    auto up = [&](int n) { return (int)(rng() % (unsigned)n); };
    uint64_t dropped = 0, total = 0, known = 0, filled = 0;
    for (int round = 0; round < 1200; ++round) {
        const uint32_t n = 2 + up(9);
        std::vector<Mesh> m(n);
        std::vector<Draw> d;
        const int cutX = up(W), cutY = up(H);
        for (uint32_t i = 0; i < n; ++i) {
            const int quads = 1 + up(3);
            for (int q = 0; q < quads; ++q) {
                float x0 = up(3) ? 0 : (float)up(W), y0 = up(3) ? 0 : (float)up(H), x1 = up(3) ? W : (float)cutX, y1 = up(3) ? H : (float)cutY;
                if (q && up(2)) { x0 = 0; x1 = W; y0 = (float)cutY; y1 = H; }
                if (!up(4)) { const float s = up(2) ? 0.5f : up(1000) / 997.0f; x0 += s; y1 -= s; }
                quad(m[i], x0, y0, x1, y1, up(12) ? 0 : up(100) / 60.0f);
            }
            if (quads == 1 && !up(4)) { m[i].i.clear(); m[i].strip = true; }
            d.push_back(make(m[i], up(3) != 0, i));
            if (!up(4)) d.back().clip = {up(W / 2), up(H / 2), W / 2 + up(W / 2), H / 2 + up(H / 2)};
        }
        const uint32_t found = hiddenDraws(d.data(), n, out, &pixels);
        std::vector<bool> gone(n);
        for (uint32_t k = 0; k < found; ++k) { CHECK(!gone[out[k]]); gone[out[k]] = true; }
        dropped += found; total += n;
        // Nothing is painted outside `touched`; inside `filled` nothing is left of what was there before.
        Areas a;
        if (areas(d.data(), n, out, found, &a)) {
            ++known;
            std::vector<uint32_t> one(W * H, 5), two(W * H, 1000);
            for (uint32_t i = 0; i < n; ++i) if (!gone[i]) { paint(one, d[i]); paint(two, d[i]); }
            for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
                const int at = y * W + x;
                const auto in = [&](const Rect &r) { return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1; };
                CHECK(in(a.touched) || one[at] == 5);
                CHECK(!in(a.filled) || one[at] == two[at]);
            }
            filled += a.filled.area() > 0;
        }
        if (!found) continue;
        std::vector<uint32_t> all(W * H, 5), some(W * H, 5);
        for (uint32_t i = 0; i < n; ++i) { paint(all, d[i]); if (!gone[i]) paint(some, d[i]); }
        CHECK(all == some);
    }
    CHECK(dropped > total / 20);
    CHECK(known > 400 && filled > 200);
    CHECK(packed({1, 2, 3, 4}) == 0x0004000300020001ull && packed({0, 0, 0, 5}) == 0 && packed({-1, 0, 5, 5}) == 0);
    printf("PASS: nmv2_compositor_cover_test (%llu of %llu random draws left out)\n", (unsigned long long)dropped, (unsigned long long)total);
}
