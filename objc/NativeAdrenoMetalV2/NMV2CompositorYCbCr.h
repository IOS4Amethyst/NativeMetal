// Video colours in the compositor. QuartzCore's MetalContext::update_surface asks supportsFamily:Apple1 and, for a 420v/420f surface
// with a BT.601/709 matrix, binds ONE texture of the private format 500 and draws it as if it were RGB: Apple's texture unit applies
// the matrix. Adreno samples the same surface as raw Cr/Y/Cb and this driver has no conversion, so white came out as (0.5, 0.92, 0.5):
// green video. Answering NO to Apple1 is no way out (CoreImage and the poster extensions need it).
//
// QuartzCore has its own way round: with bit 30 of the render context's feature flags it binds the planes as R8 and RG8 (R16/RG16 for
// 10 bits) and converts in its shader. In 24A446 that bit is read only for the YCbCr choices (update_surface, image_parameters), and
// Context::prepare_context ORs the global flags into the context's for every frame, so it can be set at any time.
//
// Only in backboardd: CA::CG::AccelRenderer::acquire (apps) looks a renderer up by equal flags and would never find one again.
// NM_V2_CA_YCBCR_SHADER=0 in its environment turns this off.
#pragma once
#include <stdint.h>
#include <string.h>

namespace nm_v2_ycbcr {

constexpr uint32_t kForceYCbCrShader = 1u << 30;

using GetFlags = uint32_t (*)();
using SetFlags = void (*)(uint32_t);

// Returns whether the flag is set afterwards.
inline bool forceShaderInCompositor(const char *program, const char *disable, GetFlags get, SetFlags set) {
    if (!program || strcmp(program, "backboardd") != 0) return false;
    if (disable && disable[0] == '0') return false;
    if (!get || !set) return false;
    const uint32_t flags = get();
    if (!(flags & kForceYCbCrShader)) set(flags | kForceYCbCrShader);
    return (get() & kForceYCbCrShader) != 0;
}

// The same in every other process: apps let QuartzCore draw a picture off the screen (Photos' thumbnails), through the same choice, and
// got green and pink. The flag above cannot be used there, but the choice also needs "this is an Apple1 GPU", which
// CA::OGL::new_metal_context asks once and keeps as bit 0 of its limits. Only that question is answered with NO; everybody else
// (CoreImage, RenderBox, the posters, QuartzCore's other questions) still hears YES. It is told by what the caller does with the
// answer: the four instructions after the call put it into bit 0. Unknown code (another iOS version) keeps the old answer.
// Bit 0 has four other readers in 24A446: PVRTC images, the 10-bit packed format 562, one capability asked for afterwards and the
// largest row of a partial upload (then the device's own limit); none of them is something the Adreno has.
// NM_V2_CA_YCBCR_SHADER=0 turns this off as well.
inline bool rendererAsksForAppleVideoTextures(const char *program, const char *disable, const void *returnAddress) {
    static const uint32_t kKeepAsBit0[4] = {
        0xb94e2ea8u,  // ldr w8, [x21, #0xe2c]
        0x121f7908u,  // and w8, w8, #0xfffffffe
        0x2a000108u,  // orr w8, w8, w0
        0xb90e2ea8u,  // str w8, [x21, #0xe2c]
    };
    if (!program || !returnAddress || strcmp(program, "backboardd") == 0) return false;
    if (disable && disable[0] == '0') return false;
    return memcmp(returnAddress, kKeepAsBit0, sizeof(kKeepAsBit0)) == 0;
}

}  // namespace nm_v2_ycbcr
