// Host test of NMV2CompositorYCbCr.h, and of why it is needed: what an unconverted BT.709 video-range sample looks like as RGB.
#include "../NMV2CompositorYCbCr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <initializer_list>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static uint32_t flags;
static int sets;
static uint32_t get() { return flags; }
static void set(uint32_t v) { flags = v; ++sets; }

int main() {
    using namespace nm_v2_ycbcr;
    flags = 0x2; sets = 0;
    CHECK(!forceShaderInCompositor("SpringBoard", nullptr, get, set) && sets == 0);
    CHECK(!forceShaderInCompositor(nullptr, nullptr, get, set) && sets == 0);
    CHECK(!forceShaderInCompositor("backboardd", "0", get, set) && sets == 0);
    CHECK(!forceShaderInCompositor("backboardd", nullptr, nullptr, set) && sets == 0);
    CHECK(!forceShaderInCompositor("backboardd", nullptr, get, nullptr) && sets == 0);
    CHECK(forceShaderInCompositor("backboardd", nullptr, get, set) && sets == 1 && flags == 0x40000002u);   // other flags kept
    CHECK(forceShaderInCompositor("backboardd", "1", get, set) && sets == 1);                               // once is enough

    // White, video range: Y 235, Cb = Cr = 128. Raw (Cr, Y, Cb) is green; QuartzCore's 709 matrix (0x184807bbc) makes it white.
    const double y = 235 / 255.0, c = 128 / 255.0;
    CHECK(y - c > 0.4);
    const double Y = y - 0.0627, Cb = c - 0.502, Cr = c - 0.502;
    const double r = 1.1644 * Y + 1.7927 * Cr, g = 1.1644 * Y - 0.2132 * Cb - 0.5329 * Cr, b = 1.1644 * Y + 2.1124 * Cb;
    CHECK(fabs(r - 1) < 0.01 && fabs(g - 1) < 0.01 && fabs(b - 1) < 0.01);
    // The four instructions of new_metal_context (0x18458fa80 in 24A446), then its next question (Apple2), which must not match.
    const uint32_t asks[4] = {0xb94e2ea8u, 0x121f7908u, 0x2a000108u, 0xb90e2ea8u};
    const uint32_t next[4] = {0xb94e2ea8u, 0x7100001fu, 0x52800049u, 0x1a9f1129u};
    CHECK(rendererAsksForAppleVideoTextures("Photos", nullptr, asks) && rendererAsksForAppleVideoTextures("assetsd", "1", asks));
    CHECK(!rendererAsksForAppleVideoTextures("Photos", nullptr, next) && !rendererAsksForAppleVideoTextures("Photos", "0", asks));
    CHECK(!rendererAsksForAppleVideoTextures("backboardd", nullptr, asks) && !rendererAsksForAppleVideoTextures(nullptr, nullptr, asks));
    CHECK(!rendererAsksForAppleVideoTextures("Photos", nullptr, nullptr));

    // The driver's own conversion: white, black and grey stay grey in every matrix, range and depth; BT.709 and 601 primaries fit.
    for (uint32_t m = 0; m < 4; ++m) for (int ten = 0; ten < 2; ++ten) for (int full = 0; full < 2; ++full) {
        const ConvertParams p = convertParams((Matrix)m, ten, full, 1280, 720);
        const float top = ten ? 1023.0f : 255.0f, step = ten ? 4.0f : 1.0f;
        const float black = full ? 0.0f : 16 * step / top, white = full ? 1.0f : 235 * step / top, mid = 128 * step / top;
        for (const float *row : {p.rowR, p.rowG, p.rowB}) {
            CHECK(fabs(row[0] * black + (row[1] + row[2]) * mid + row[3]) < 1e-4);
            CHECK(fabs(row[0] * white + (row[1] + row[2]) * mid + row[3] - 1) < 1e-4);
        }
        CHECK(p.invSize[0] == 1.0f / 1280 && p.invSize[1] == 1.0f / 720);
    }
    // Red in 8-bit video range: Y 63, Cb 102, Cr 240 (709) and Y 81, Cb 90, Cr 240 (601).
    const int red[2][3] = {{63, 102, 240}, {81, 90, 240}};
    for (int m = 0; m < 2; ++m) {
        const ConvertParams p = convertParams((Matrix)m, false, false, 16, 16);
        const float want[3] = {1, 0, 0};
        const float *rows[3] = {p.rowR, p.rowG, p.rowB};
        for (int i = 0; i < 3; ++i) {
            const float got = (rows[i][0] * red[m][0] + rows[i][1] * red[m][1] + rows[i][2] * red[m][2]) / 255 + rows[i][3];
            CHECK(fabs(got - want[i]) < 0.02);
        }
    }

    // The fingerprint stays inside the plane, sees a changed picture and says 0 when it cannot look.
    static uint8_t plane[64 * 48];
    const uint64_t before = lumaFingerprint(plane, sizeof(plane), 64, 60, 48);
    CHECK(before != 0 && before == lumaFingerprint(plane, sizeof(plane), 64, 60, 48));
    memset(plane, 9, sizeof(plane));
    CHECK(lumaFingerprint(plane, sizeof(plane), 64, 60, 48) != before);
    CHECK(lumaFingerprint(plane, 64 * 40, 64, 60, 48) == 0 && lumaFingerprint(nullptr, 64, 64, 60, 48) == 0);
    CHECK(lumaFingerprint(plane, sizeof(plane), 64, 8, 48) == 0 && lumaFingerprint(plane, sizeof(plane), 32, 60, 48) == 0);
    puts("PASS: nmv2_compositor_ycbcr_test");
}
