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

}  // namespace nm_v2_ycbcr
