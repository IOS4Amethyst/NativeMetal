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

// Everybody else who binds a 420v/420f/x420/xf20 surface as one texture of the formats 500..505 (Photos' own grid renderer) gets a
// converted RGB copy: NativeAdrenoMetalV2.mm runs kConvertSource over the raw texture, after upstream NativeMetal's v546 (80333c5).
// The rows below turn (Y, Cb, Cr, 1) into R, G and B.
enum Matrix : uint32_t { kBT709 = 0, kBT601 = 1, kBT2020 = 2, kSMPTE240M = 3 };

struct ConvertParams {
    float rowR[4];
    float rowG[4];
    float rowB[4];
    float invSize[2];
    float pad[2];
};
static_assert(sizeof(ConvertParams) == 64, "must match YcbcrParams in kConvertSource");

inline ConvertParams convertParams(Matrix matrix, bool tenBit, bool fullRange, uint32_t width, uint32_t height) {
    const float top = tenBit ? 1023.0f : 255.0f, step = tenBit ? 4.0f : 1.0f;
    const float cOff = 128.0f * step / top;
    const float yOff = fullRange ? 0.0f : 16.0f * step / top;
    const float yScale = fullRange ? 1.0f : top / (219.0f * step);
    const float cScale = fullRange ? 1.0f : top / (224.0f * step);
    float krCr = 1.5748f, kgCb = 0.187324f, kgCr = 0.468124f, kbCb = 1.8556f;
    if (matrix == kBT601) { krCr = 1.402f; kgCb = 0.344136f; kgCr = 0.714136f; kbCb = 1.772f; }
    else if (matrix == kBT2020) { krCr = 1.4746f; kgCb = 0.164553f; kgCr = 0.571353f; kbCb = 1.8814f; }
    else if (matrix == kSMPTE240M) { krCr = 1.576f; kgCb = 0.22668f; kgCr = 0.47664f; kbCb = 1.826f; }
    const float y0 = -yScale * yOff;
    return ConvertParams{
        {yScale, 0.0f, krCr * cScale, y0 - krCr * cScale * cOff},
        {yScale, -kgCb * cScale, -kgCr * cScale, y0 + (kgCb + kgCr) * cScale * cOff},
        {yScale, kbCb * cScale, 0.0f, y0 - kbCb * cScale * cOff},
        {width ? 1.0f / (float)width : 0.0f, height ? 1.0f / (float)height : 0.0f},
        {0.0f, 0.0f}};
}

// The raw texture samples as (Cr, Y, Cb), so .gbr is (Y, Cb, Cr).
static constexpr const char *kConvertSource = R"msl(
#include <metal_stdlib>
using namespace metal;
struct YcbcrParams { float4 rowR; float4 rowG; float4 rowB; float2 invSize; float2 pad; };
kernel void nm_ycbcr_to_rgb(texture2d<float, access::sample> src [[texture(0)]],
                            texture2d<float, access::write> dst [[texture(1)]],
                            constant YcbcrParams &p [[buffer(0)]],
                            uint2 gid [[thread_position_in_grid]]) {
    if (gid.x >= dst.get_width() || gid.y >= dst.get_height()) return;
    constexpr sampler s(coord::normalized, address::clamp_to_edge, filter::linear);
    float2 uv = (float2(gid) + 0.5f) * p.invSize;
    float4 v = float4(src.sample(s, uv).gbr, 1.0f);
    float3 rgb = saturate(float3(dot(p.rowR, v), dot(p.rowG, v), dot(p.rowB, v)));
    dst.write(float4(rgb, 1.0f), gid);
}
)msl";

// Sparse fingerprint of the luma plane. The hardware decoder writes a new picture without changing the surface's seed. 0 = unknown.
inline uint64_t lumaFingerprint(const uint8_t *luma, uint64_t extent, uint64_t bytesPerRow, uint64_t rowBytes, uint64_t height) {
    if (!luma || !height || rowBytes < 16 || bytesPerRow < rowBytes) return 0;
    const uint64_t x[2] = {(rowBytes / 3) & ~7ull, (rowBytes * 2 / 3) & ~7ull};
    uint64_t hash = 14695981039346656037ull;
    for (uint64_t r = 1; r <= 12; ++r) {
        for (uint64_t column : x) {
            const uint64_t at = height * r / 13 * bytesPerRow + column;
            uint64_t word;
            if (at + sizeof(word) > extent) return 0;
            memcpy(&word, luma + at, sizeof(word));
            hash = (hash ^ word) * 1099511628211ull;
        }
    }
    return hash ? hash : 1;
}

}  // namespace nm_v2_ycbcr
