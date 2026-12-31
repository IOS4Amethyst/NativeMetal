// Draws of the compositor that nothing of can be seen. QuartzCore leaves hidden layers to Apple's GPUs, which only shade the topmost
// opaque pixel. Adreno 810 draws directly to memory and paints every layer: on amethyst (kaud68) every screen was filled 4 to 6 times
// with plain colours before the opaque picture above them, 1.0 to 1.7 ms each time.
//
// A draw is left out when each of its triangles lies in rectangles that later opaque draws of the same render pass paint. It then does
// not matter whether the draw itself blends, nor what is drawn in between. The caller vouches for what is not geometry: one colour
// attachment, no depth or stencil, no multisampling, no barrier between the draws, no side effects and no occlusion query of the draw
// left out; and for `opaque`: no blending, all channels written, no discard, no framebuffer fetch, no culling, filled triangles.
//
// Corners are matrix * position, as in all eight of QuartzCore's std_vert* and fixed_vert* functions (iOS 27.0.1).
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace nm_v2_cover {

struct Rect {
    int32_t x0, y0, x1, y1;   // pixels, the end is outside
    bool empty() const { return x0 >= x1 || y0 >= y1; }
    int64_t area() const { return empty() ? 0 : (int64_t)(x1 - x0) * (y1 - y0); }
};

struct Draw {
    const uint8_t *positions;   // the float4 of vertex 0
    uint64_t positionBytes;     // readable from there
    uint32_t stride;
    const uint8_t *indices;     // null: vertices first, first + 1...
    uint32_t indexBytes;        // 2 or 4
    uint32_t count;
    int64_t first;              // vertexStart or baseVertex
    bool strip;                 // else a triangle list
    bool opaque;
    float matrix[16];           // column by column
    float viewport[4];          // x, y, width, height
    Rect clip;                  // scissor inside the render target
    uint32_t ordinal;           // the caller's name for it
};

constexpr uint32_t kMaxDraws = 96, kMaxVertices = 384, kMaxCovers = 48;
constexpr int64_t kSmallest = 4096;     // pixels; smaller draws are not worth the reading
constexpr float kSlack = 1.0f / 64.0f;  // pixels; more than the GPU's 1/256 grid and float rounding

struct Corner { float x, y, z; };

static inline bool corner(const Draw &d, uint32_t i, Corner *out) {
    int64_t v = d.first + i;
    if (d.indices) {
        uint32_t index = 0;
        if (d.indexBytes == 2) {
            uint16_t s;
            memcpy(&s, d.indices + (size_t)i * 2, 2);
            if (s == 0xffffu) return false;             // may restart the strip
            index = s;
        } else {
            memcpy(&index, d.indices + (size_t)i * 4, 4);
            if (index == 0xffffffffu) return false;
        }
        v = d.first + index;
    }
    if (v < 0 || (uint64_t)v > d.positionBytes / d.stride) return false;
    const uint64_t at = (uint64_t)v * d.stride;
    if (d.positionBytes < 16 || at > d.positionBytes - 16) return false;
    float p[4], r[4];
    memcpy(p, d.positions + at, 16);
    for (int k = 0; k < 4; ++k) {
        r[k] = d.matrix[k] * p[0] + d.matrix[4 + k] * p[1] + d.matrix[8 + k] * p[2] + d.matrix[12 + k] * p[3];
    }
    if (!(fabsf(r[3] - 1.0f) < 1e-6f)) return false;    // perspective, or not a number
    out->x = d.viewport[0] + (r[0] + 1.0f) * 0.5f * d.viewport[2];
    out->y = d.viewport[1] + (1.0f - r[1]) * 0.5f * d.viewport[3];
    out->z = r[2];
    return fabsf(out->x) < 1e6f && fabsf(out->y) < 1e6f;
}

static inline Rect intersect(const Rect &a, const Rect &b) {
    return {a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0, a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1};
}

struct Triangle {
    Corner c[3];
    float x0, y0, x1, y1;
};

static inline bool triangle(const Draw &d, uint32_t n, Triangle *t) {
    const uint32_t start = d.strip ? n : n * 3;
    for (uint32_t k = 0; k < 3; ++k) {
        if (!corner(d, start + k, &t->c[k])) return false;
    }
    t->x0 = fminf(t->c[0].x, fminf(t->c[1].x, t->c[2].x));
    t->y0 = fminf(t->c[0].y, fminf(t->c[1].y, t->c[2].y));
    t->x1 = fmaxf(t->c[0].x, fmaxf(t->c[1].x, t->c[2].x));
    t->y1 = fmaxf(t->c[0].y, fmaxf(t->c[1].y, t->c[2].y));
    return true;
}

static inline uint32_t triangles(const Draw &d) { return d.strip ? (d.count < 3 ? 0 : d.count - 2) : d.count / 3; }

// The corner of its bounds that a triangle leaves out when it is half of an upright rectangle: bit 0 right, bit 1 bottom. -1: it is not.
static inline int missingCorner(const Triangle &t) {
    if (!(t.x0 < t.x1) || !(t.y0 < t.y1)) return -1;
    uint32_t seen = 0;
    for (const Corner &c : t.c) {
        if ((c.x != t.x0 && c.x != t.x1) || (c.y != t.y0 && c.y != t.y1) || !(c.z >= 0.0f && c.z <= 1.0f)) return -1;
        seen |= 1u << ((c.x == t.x1 ? 1 : 0) | (c.y == t.y1 ? 2 : 0));
    }
    switch (seen ^ 15u) {
        case 1: return 0;
        case 2: return 1;
        case 4: return 2;
        case 8: return 3;
        default: return -1;
    }
}

// Pixels whose centre is surely inside.
static inline Rect inner(const Triangle &t) {
    return {(int32_t)ceilf(t.x0 + kSlack - 0.5f), (int32_t)ceilf(t.y0 + kSlack - 0.5f),
            (int32_t)floorf(t.x1 - kSlack - 0.5f) + 1, (int32_t)floorf(t.y1 - kSlack - 0.5f) + 1};
}
// Pixels whose centre may be inside.
static inline Rect outer(const Triangle &t) {
    return {(int32_t)ceilf(t.x0 - kSlack - 0.5f), (int32_t)ceilf(t.y0 - kSlack - 0.5f),
            (int32_t)floorf(t.x1 + kSlack - 0.5f) + 1, (int32_t)floorf(t.y1 + kSlack - 0.5f) + 1};
}

static inline bool hidden(const Rect &r, const Rect *covers, uint32_t n, uint32_t *steps) {
    if (r.empty()) return true;
    if (++*steps > 512) return false;
    for (uint32_t i = 0; i < n; ++i) {
        const Rect &c = covers[i];
        const Rect common = intersect(r, c);
        if (common.empty()) continue;
        // What is left around the common part has to be in the covers after this one.
        const Rect left[4] = {{r.x0, r.y0, r.x1, common.y0}, {r.x0, common.y1, r.x1, r.y1},
                              {r.x0, common.y0, common.x0, common.y1}, {common.x1, common.y0, r.x1, common.y1}};
        for (const Rect &l : left) {
            if (!hidden(l, covers + i + 1, n - i - 1, steps)) return false;
        }
        return true;
    }
    return false;
}

// Writes the ordinals of the hidden draws, last draw first; returns how many. `pixels`: how much they would have painted, roughly.
static inline uint32_t hiddenDraws(const Draw *draws, uint32_t n, uint32_t *ordinals, uint64_t *pixels) {
    Rect covers[kMaxCovers];
    uint32_t coverCount = 0, found = 0;
    if (pixels) *pixels = 0;
    for (uint32_t at = n; at-- > 0;) {
        const Draw &d = draws[at];
        const uint32_t count = triangles(d);
        if (count == 0 || d.count > kMaxVertices || d.stride < 16 || d.clip.area() < kSmallest || (coverCount == 0 && !d.opaque)) continue;
        Triangle t, before = {};
        bool readable = true, allHidden = coverCount > 0, any = false;
        int missingBefore = -1;
        Rect fresh[8];
        uint32_t freshCount = 0;
        int64_t painted = 0;
        for (uint32_t k = 0; k < count && readable; ++k) {
            readable = triangle(d, k, &t);
            if (!readable) break;
            const Rect r = intersect(outer(t), d.clip);
            any = any || !r.empty();
            painted += r.area() / 2;
            uint32_t steps = 0;
            if (allHidden) allHidden = hidden(r, covers, coverCount, &steps);
            if (!d.opaque) {
                if (!allHidden) break;
                continue;
            }
            const int missing = missingCorner(t);
            if (missing >= 0 && missingBefore == 3 - missing && t.x0 == before.x0 && t.y0 == before.y0 && t.x1 == before.x1 &&
                t.y1 == before.y1) {
                const Rect port = {(int32_t)ceilf(d.viewport[0]), (int32_t)ceilf(d.viewport[1]),
                                   (int32_t)floorf(d.viewport[0] + d.viewport[2]), (int32_t)floorf(d.viewport[1] + d.viewport[3])};
                const Rect c = intersect(intersect(inner(t), d.clip), port);
                if (c.area() >= kSmallest && freshCount < 8) fresh[freshCount++] = c;
            }
            missingBefore = missing;
            before = t;
        }
        if (!readable) continue;
        if (allHidden && any) {
            ordinals[found++] = d.ordinal;
            if (pixels) *pixels += (uint64_t)painted;
            continue;   // what hides it also covers what it would cover
        }
        for (uint32_t k = 0; k < freshCount && coverCount < kMaxCovers; ++k) covers[coverCount++] = fresh[k];
    }
    return found;
}

// Pixels that the draws other than `hidden` paint: opaque and blended ones apart. A draw that cannot be read counts with its whole
// clip rectangle, so the sum is rather too large than too small.
struct Painted { uint64_t opaque, blended; };
static inline Painted paintedPixels(const Draw *draws, uint32_t n, const uint32_t *hidden, uint32_t hiddenCount) {
    Painted sum = {0, 0};
    for (uint32_t at = 0; at < n; ++at) {
        const Draw &d = draws[at];
        bool gone = false;
        for (uint32_t k = 0; k < hiddenCount && !gone; ++k) gone = hidden[k] == d.ordinal;
        if (gone) continue;
        const uint32_t count = triangles(d);
        uint64_t pixels = 0;
        bool readable = d.stride >= 16 && d.count <= kMaxVertices * 4;
        for (uint32_t k = 0; k < count && readable; ++k) {
            Triangle t;
            readable = triangle(d, k, &t);
            if (readable) pixels += (uint64_t)intersect(outer(t), d.clip).area() / 2;
        }
        if (!readable) pixels = (uint64_t)d.clip.area();
        (d.opaque ? sum.opaque : sum.blended) += pixels;
    }
    return sum;
}

// What the draws other than `hidden` can touch, and the largest upright rectangle that one opaque draw surely fills. False when a draw
// cannot be read: then nothing is known.
struct Areas { Rect touched, filled; };
static inline bool areas(const Draw *draws, uint32_t n, const uint32_t *hidden, uint32_t hiddenCount, Areas *out) {
    Rect all = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN}, best = {0, 0, 0, 0};
    for (uint32_t at = 0; at < n; ++at) {
        const Draw &d = draws[at];
        bool gone = false;
        for (uint32_t k = 0; k < hiddenCount && !gone; ++k) gone = hidden[k] == d.ordinal;
        if (gone) continue;
        if (d.stride < 16 || d.count > kMaxVertices * 4) return false;
        const uint32_t count = triangles(d);
        Triangle t, before = {};
        int missingBefore = -1;
        for (uint32_t k = 0; k < count; ++k) {
            if (!triangle(d, k, &t)) return false;
            const Rect r = intersect(outer(t), d.clip);
            if (!r.empty()) {
                all = {r.x0 < all.x0 ? r.x0 : all.x0, r.y0 < all.y0 ? r.y0 : all.y0, r.x1 > all.x1 ? r.x1 : all.x1, r.y1 > all.y1 ? r.y1 : all.y1};
            }
            if (!d.opaque) continue;
            const int missing = missingCorner(t);
            if (missing >= 0 && missingBefore == 3 - missing && t.x0 == before.x0 && t.y0 == before.y0 && t.x1 == before.x1 &&
                t.y1 == before.y1) {
                const Rect port = {(int32_t)ceilf(d.viewport[0]), (int32_t)ceilf(d.viewport[1]),
                                   (int32_t)floorf(d.viewport[0] + d.viewport[2]), (int32_t)floorf(d.viewport[1] + d.viewport[3])};
                const Rect c = intersect(intersect(inner(t), d.clip), port);
                if (c.area() > best.area()) best = c;
            }
            missingBefore = missing;
            before = t;
        }
    }
    out->touched = all.empty() ? Rect{0, 0, 0, 0} : all;
    out->filled = best;
    return true;
}
static inline uint64_t packed(const Rect &r) {
    if (r.empty() || r.x0 < 0 || r.y0 < 0 || r.x1 > 0xffff || r.y1 > 0xffff) return 0;
    return (uint64_t)(uint32_t)r.x0 | (uint64_t)(uint32_t)r.y0 << 16 | (uint64_t)(uint32_t)r.x1 << 32 | (uint64_t)(uint32_t)r.y1 << 48;
}

// Whether tiles are the cheaper way on the Adreno 810. From kaud107 to kaud118, 1220x2712 BGRA8 at about 960 MHz, in ns per pixel:
// directly 0.75 opaque and 1.25 blended; with tiles 0.35 for either, and 0.9 for loading and storing the picture (a tiled pass never
// took less than 2.9 ms, so light passes became slower with tiles).
static inline bool tilesPay(const Painted &p, uint32_t width, uint32_t height) {
    return p.opaque * 4 + p.blended * 9 >= (uint64_t)width * height * 10;
}
// The same when the areas are known: only touched tiles are stored and only those not filled are loaded (taken as equally dear; a fifth
// more for the tiles' edges, and the pixels of two tiles for starting them, so that small pictures stay direct).
static inline bool tilesPay(const Painted &p, const Areas &a) {
    const uint64_t stored = (uint64_t)a.touched.area(), kept = (uint64_t)intersect(a.touched, a.filled).area();
    return p.opaque * 4 + p.blended * 9 >= (stored * 2 - kept + 100000) * 6;
}
// The same for a compressed target (UBWC). Measured on amethyst with the compressed screen (sensors-s11 to s15, about 700 timed passes),
// in ns per pixel: directly 0.13 for a plain opaque or blended layer; a textured one takes 0.4 to 0.6 either way, because reading the
// texture is what it waits for. A tiled pass over the whole screen took 0.6 to 2.2 ms before anything was won. So tiles are worth it only
// where several blended layers lie on top of each other: 0.08 per blended pixel against 0.22 for each of loading and storing.
static inline bool tilesPayPacked(const Painted &p, const Areas &a) {
    const uint64_t stored = (uint64_t)a.touched.area(), kept = (uint64_t)intersect(a.touched, a.filled).area();
    return p.opaque * 3 + p.blended * 8 >= (stored * 2 - kept + 100000) * 22;
}

}  // namespace nm_v2_cover
