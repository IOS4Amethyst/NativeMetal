// Host test of NMV2CompositorYCbCr.h, and of why it is needed: what an unconverted BT.709 video-range sample looks like as RGB.
#include "../NMV2CompositorYCbCr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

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
    puts("PASS: nmv2_compositor_ycbcr_test");
}
