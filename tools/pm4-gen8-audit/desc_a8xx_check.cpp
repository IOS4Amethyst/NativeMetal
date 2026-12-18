// SPDX-License-Identifier: BSD-2-Clause-Patent
// Cross-checks the Gen8 (A810) bindless descriptors against the A740 ones for the same inputs.
// Every field is decoded with Mesa's own generated __MASK/__SHIFT macros (A6XX_* for the A740
// descriptor, A8XX_* for the A810 descriptor), so this checks the hand-written A6XX->A8XX
// re-encoding in descriptors_a740.cpp against the pinned register XML, plus the A8XX-only rules
// from Mesa fd6_view.cc (exact buffer start address, pitch in bits, 4 KiB UBWC layer pitch).
//
// Build: see build_dual.sh (links the g7 + g8 + dispatch objects). Exit 0 = all checks passed.

#include "pm4_a740/descriptors_a740.h"
#include "pm4_a740/pm4_chip_select.h"
#include "pm4_a740/mesa_a740_regs.hpp"
#include "a8xx_enums.xml.h"
#include "a8xx_descriptors.xml.h"

#include <cstdio>
#include <cstring>

#define GET(word, F) (((word) & F##__MASK) >> F##__SHIFT)

static int g_fail = 0;
static int g_checks = 0;

static void expect(bool ok, const char *what, const char *field, unsigned long long a,
                   unsigned long long b) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::printf("FAIL %-22s %-22s a740=0x%llx a810=0x%llx\n", what, field, a, b);
    }
}
#define EQ(what, field, a, b) expect((unsigned long long)(a) == (unsigned long long)(b), what, field, a, b)

static uint32_t swiz6_to_8(uint32_t s) {
    switch (s) {
        case A6XX_TEX_X: return A8XX_SWIZ_X;
        case A6XX_TEX_Y: return A8XX_SWIZ_Y;
        case A6XX_TEX_Z: return A8XX_SWIZ_Z;
        case A6XX_TEX_W: return A8XX_SWIZ_W;
        case A6XX_TEX_ZERO: return A8XX_SWIZ_ZERO;
        case A6XX_TEX_ONE: return A8XX_SWIZ_ONE;
        default: return 0xFF;
    }
}

static void check_common(const char *n, const uint32_t *a, const uint32_t *b) {
    EQ(n, "FMT", GET(a[0], A6XX_TEX_MEMOBJ_0_FMT), GET(b[3], A8XX_TEX_MEMOBJ_3_FMT));
    EQ(n, "SWAP", GET(a[0], A6XX_TEX_MEMOBJ_0_SWAP), GET(b[3], A8XX_TEX_MEMOBJ_3_SWAP));
    EQ(n, "SWIZ_X", swiz6_to_8(GET(a[0], A6XX_TEX_MEMOBJ_0_SWIZ_X)), GET(b[3], A8XX_TEX_MEMOBJ_3_SWIZ_X));
    EQ(n, "SWIZ_Y", swiz6_to_8(GET(a[0], A6XX_TEX_MEMOBJ_0_SWIZ_Y)), GET(b[3], A8XX_TEX_MEMOBJ_3_SWIZ_Y));
    EQ(n, "SWIZ_Z", swiz6_to_8(GET(a[0], A6XX_TEX_MEMOBJ_0_SWIZ_Z)), GET(b[3], A8XX_TEX_MEMOBJ_3_SWIZ_Z));
    EQ(n, "SWIZ_W", swiz6_to_8(GET(a[0], A6XX_TEX_MEMOBJ_0_SWIZ_W)), GET(b[3], A8XX_TEX_MEMOBJ_3_SWIZ_W));
    EQ(n, "SRGB", !!(a[0] & A6XX_TEX_MEMOBJ_0_SRGB), !!(b[4] & A8XX_TEX_MEMOBJ_4_SRGB));
    EQ(n, "TYPE", GET(a[2], A6XX_TEX_MEMOBJ_2_TYPE), GET(b[1], A8XX_TEX_MEMOBJ_1_TYPE));
}

static void check_texture(const char *n, const uint32_t *a, const uint32_t *b, bool two_plane) {
    check_common(n, a, b);
    const uint64_t base6 = (uint64_t)(a[4] & A6XX_TEX_MEMOBJ_4_BASE_LO__MASK) |
                           ((uint64_t)GET(a[5], A6XX_TEX_MEMOBJ_5_BASE_HI) << 32);
    const uint64_t base8 = (uint64_t)(b[0] & A8XX_TEX_MEMOBJ_0_BASE_LO__MASK) |
                           ((uint64_t)GET(b[1], A8XX_TEX_MEMOBJ_1_BASE_HI) << 32);
    EQ(n, "BASE", base6, base8);
    EQ(n, "TILE_MODE", GET(a[0], A6XX_TEX_MEMOBJ_0_TILE_MODE), GET(b[4], A8XX_TEX_MEMOBJ_4_TILE_MODE));
    EQ(n, "SAMPLES", GET(a[0], A6XX_TEX_MEMOBJ_0_SAMPLES), GET(b[2], A8XX_TEX_MEMOBJ_2_SAMPLES));
    EQ(n, "WIDTH", GET(a[1], A6XX_TEX_MEMOBJ_1_WIDTH), GET(b[2], A8XX_TEX_MEMOBJ_2_WIDTH));
    EQ(n, "HEIGHT", GET(a[1], A6XX_TEX_MEMOBJ_1_HEIGHT), GET(b[2], A8XX_TEX_MEMOBJ_2_HEIGHT));
    EQ(n, "MUTABLEEN", !!(a[1] & A6XX_TEX_MEMOBJ_1_MUTABLEEN), !!(b[5] & A8XX_TEX_MEMOBJ_5_MUTABLEEN));
    EQ(n, "DEPTH", GET(a[5], A6XX_TEX_MEMOBJ_5_DEPTH), GET(b[1], A8XX_TEX_MEMOBJ_1_DEPTH));
    // Mesa fd6_view.cc A8XX: TEX_LINE_OFFSET = pitch * 8 (bits).
    EQ(n, "PITCH*8", GET(a[2], A6XX_TEX_MEMOBJ_2_PITCH) * 8u, GET(b[6], A8XX_TEX_MEMOBJ_6_TEX_LINE_OFFSET));
    EQ(n, "PITCHALIGN", GET(a[2], A6XX_TEX_MEMOBJ_2_PITCHALIGN), GET(b[6], A8XX_TEX_MEMOBJ_6_MIN_LINE_OFFSET));
    EQ(n, "ARRAY_PITCH", GET(a[3], A6XX_TEX_MEMOBJ_3_ARRAY_PITCH),
       GET(b[7], A8XX_TEX_MEMOBJ_7_ARRAY_SLICE_OFFSET));
    EQ(n, "TILE_ALL", !!(a[3] & A6XX_TEX_MEMOBJ_3_TILE_ALL), !!(b[4] & A8XX_TEX_MEMOBJ_4_TILE_ALL));
    if (two_plane) {
        const uint64_t u6 = (uint64_t)(a[7] & A6XX_TEX_MEMOBJ_7_BASE_U_LO__MASK) |
                            ((uint64_t)GET(a[8], A6XX_TEX_MEMOBJ_8_BASE_U_HI) << 32);
        const uint64_t u8 = (uint64_t)(b[4] & A8XX_TEX_MEMOBJ_4_BASE_U_LO__MASK) |
                            ((uint64_t)GET(b[5], A8XX_TEX_MEMOBJ_5_BASE_U_HI) << 32);
        EQ(n, "BASE_U", u6, u8);
        EQ(n, "UV_PITCH", GET(a[6], A6XX_TEX_MEMOBJ_6_PLANE_PITCH), GET(b[9], A8XX_TEX_MEMOBJ_9_UV_PITCH) << 6);
        EQ(n, "UV_OFFSET_H", !!(a[0] & A6XX_TEX_MEMOBJ_0_CHROMA_MIDPOINT_X) ? 1u : 0u,
           GET(b[7], A8XX_TEX_MEMOBJ_7_UV_OFFSET_H));
        EQ(n, "UV_OFFSET_V", !!(a[0] & A6XX_TEX_MEMOBJ_0_CHROMA_MIDPOINT_Y) ? 1u : 0u,
           GET(b[7], A8XX_TEX_MEMOBJ_7_UV_OFFSET_V));
        return;
    }
    EQ(n, "MIPLVLS", GET(a[0], A6XX_TEX_MEMOBJ_0_MIPLVLS), GET(b[6], A8XX_TEX_MEMOBJ_6_MIPLVLS));
    EQ(n, "MIN_LAYERSZ", GET(a[3], A6XX_TEX_MEMOBJ_3_MIN_LAYERSZ),
       GET(b[7], A8XX_TEX_MEMOBJ_7_MIN_ARRAY_SLIZE_OFFSET));
    EQ(n, "MIN_LOD_CLAMP", GET(a[6], A6XX_TEX_MEMOBJ_6_MIN_LOD_CLAMP), GET(b[9], A8XX_TEX_MEMOBJ_9_MIN_LOD_CLAMP));
    EQ(n, "FLAG", !!(a[3] & A6XX_TEX_MEMOBJ_3_FLAG), !!(b[4] & A8XX_TEX_MEMOBJ_4_FLAG));
    if (a[3] & A6XX_TEX_MEMOBJ_3_FLAG) {
        const uint64_t f6 = (uint64_t)(a[7] & A6XX_TEX_MEMOBJ_7_FLAG_LO__MASK) |
                            ((uint64_t)GET(a[8], A6XX_TEX_MEMOBJ_8_FLAG_HI) << 32);
        const uint64_t f8 = (uint64_t)(b[4] & A8XX_TEX_MEMOBJ_4_FLAG_LO__MASK) |
                            ((uint64_t)GET(b[5], A8XX_TEX_MEMOBJ_5_FLAG_HI) << 32);
        EQ(n, "FLAG_VA", f6, f8);
        EQ(n, "FLAG_PITCH", GET(a[10], A6XX_TEX_MEMOBJ_10_FLAG_BUFFER_PITCH),
           GET(b[5], A8XX_TEX_MEMOBJ_5_FLAG_BUFFER_PITCH));
        // A6XX field = ubwc_layer_size >> 6 (Mesa passes >>2 into a shr-4 field);
        // A8XX field = ubwc_layer_size >> 12.
        EQ(n, "FLAG_ARRAY_PITCH", (uint64_t)GET(a[9], A6XX_TEX_MEMOBJ_9_FLAG_BUFFER_ARRAY_PITCH) << 6,
           (uint64_t)GET(b[8], A8XX_TEX_MEMOBJ_8_FLAG_ARRAY_PITCH) << 12);
        EQ(n, "FLAG_LOGW", GET(a[10], A6XX_TEX_MEMOBJ_10_FLAG_BUFFER_LOGW), GET(b[8], A8XX_TEX_MEMOBJ_8_FLAG_BUFFER_LOGW));
        EQ(n, "FLAG_LOGH", GET(a[10], A6XX_TEX_MEMOBJ_10_FLAG_BUFFER_LOGH), GET(b[8], A8XX_TEX_MEMOBJ_8_FLAG_BUFFER_LOGH));
    }
}

static void check_buffer(const char *n, const uint32_t *a, const uint32_t *b, uint64_t va, bool metadata) {
    check_common(n, a, b);
    EQ(n, "TYPE=BUFFER", A6XX_TEX_BUFFER, GET(b[1], A8XX_TEX_MEMOBJ_1_TYPE));
    // A8XX takes the exact byte address (fdl6_buffer_view_init<A8XX>), no STARTOFFSETTEXELS.
    const uint64_t b8 = (uint64_t)b[0] | ((uint64_t)GET(b[1], A8XX_TEX_MEMOBJ_1_BASE_HI) << 32);
    EQ(n, "EXACT_VA", va, b8);
    const uint32_t el6 = GET(a[1], A6XX_TEX_MEMOBJ_1_WIDTH) | (GET(a[1], A6XX_TEX_MEMOBJ_1_HEIGHT) << 15);
    const uint32_t el8 = GET(b[2], A8XX_TEX_MEMOBJ_2_WIDTH) | (GET(b[2], A8XX_TEX_MEMOBJ_2_HEIGHT) << 15);
    EQ(n, "NUM_ELEMENTS", el6, el8);
    EQ(n, "STRUCTSIZE", GET(a[2], A6XX_TEX_MEMOBJ_2_STRUCTSIZETEXELS), GET(b[1], A8XX_TEX_MEMOBJ_1_STRUCTSIZETEXELS));
    EQ(n, "TILE_MODE=LINEAR", TILE6_LINEAR, GET(b[4], A8XX_TEX_MEMOBJ_4_TILE_MODE));
    if (metadata) {
        EQ(n, "META7", a[7], b[7]);
        EQ(n, "META8", a[8], b[8]);
        EQ(n, "META11", a[11], b[11]);
        EQ(n, "META12", a[12], b[12]);
    }
}

static bool pack_both_tex(const NmA740TextureDescParams &p, const uint8_t *swz, float lod,
                          uint32_t a[16], uint32_t b[16], NmEmitStatus *st8) {
    nm_pm4_select_chip(NM_ADRENO740_CHIP_ID);
    const NmEmitStatus s7 = nm_a740_pack_texture_descriptor_ex(&p, swz, lod, a);
    nm_pm4_select_chip(NM_ADRENO810_CHIP_ID);
    *st8 = nm_a740_pack_texture_descriptor_ex(&p, swz, lod, b);
    return s7 == NM_EMIT_OK;
}

static void tex_case(const char *name, const NmA740TextureDescParams &p, const uint8_t *swz = nullptr,
                     float lod = 0.0f, bool two_plane = false) {
    uint32_t a[16], b[16];
    NmEmitStatus s8 = NM_EMIT_OK;
    if (!pack_both_tex(p, swz, lod, a, b, &s8)) {
        std::printf("skip %-22s (A740 packer rejects these inputs)\n", name);
        return;
    }
    expect(s8 == NM_EMIT_OK, name, "status", NM_EMIT_OK, (unsigned long long)s8);
    if (s8 != NM_EMIT_OK) return;
    if (p.layout == NM_LAYOUT_UBWC_4) {
        expect((a[3] & A6XX_TEX_MEMOBJ_3_FLAG) != 0u, name, "UBWC sets FLAG", 1, 0);
    }
    if (p.tex_type == NM_A740_TEX_BUFFER) {
        check_buffer(name, a, b, p.gpu_va, false);
    } else {
        check_texture(name, a, b, two_plane);
    }
    std::printf("ok   %s\n", name);
}

int main() {
    const uint64_t va = 0x0000000123456000ULL;

    NmA740TextureDescParams p{};
    p.gpu_va = va; p.width = 256; p.height = 128; p.depth_or_layers = 1; p.stride_bytes = 1024;
    p.mip_levels = 1; p.sample_count = 1; p.pixel_format = NM_FMT_RGBA8_UNORM;
    p.layout = NM_LAYOUT_LINEAR; p.tex_type = NM_A740_TEX_2D;
    tex_case("2d_linear_rgba8", p);

    const uint8_t swz[4] = {NM_A740_SWIZ_BLUE, NM_A740_SWIZ_ZERO, NM_A740_SWIZ_ONE, NM_A740_SWIZ_RED};
    tex_case("2d_swizzle_minlod", p, swz, 2.5f);

    NmA740TextureDescParams q = p;
    q.pixel_format = NM_FMT_BGRA8_UNORM_SRGB;
    tex_case("2d_bgra8_srgb", q);

    NmA740LinearMipLayout lay{};
    if (nm_a740_compute_tiled63_mip_layout(512, 512, NM_FMT_RGBA8_UNORM, 6, 4, &lay) == NM_EMIT_OK) {
        q = p; q.width = 512; q.height = 512; q.mip_levels = 6; q.depth_or_layers = 4;
        q.layout = NM_LAYOUT_TILED_6_3; q.tex_type = NM_A740_TEX_2D_ARRAY;
        q.stride_bytes = lay.level_pitch[0]; q.array_pitch_bytes = lay.layer_size_bytes;
        tex_case("2darray_tiled_mips", q);
    }
    if (nm_a740_compute_linear_mip_layout(64, 64, NM_FMT_RGBA8_UNORM, 7, 1, &lay) == NM_EMIT_OK) {
        q = p; q.width = 64; q.height = 64; q.depth_or_layers = 32; q.mip_levels = 7;
        q.tex_type = NM_A740_TEX_3D; q.stride_bytes = lay.level_pitch[0];
        q.array_pitch_bytes = lay.layer_size_bytes;
        tex_case("3d_linear_mips", q);
    }
    q = p; q.width = 128; q.height = 128; q.stride_bytes = 512; q.depth_or_layers = 6;
    q.tex_type = NM_A740_TEX_CUBE; q.layout = NM_LAYOUT_TILED_6_3;
    tex_case("cube_tiled", q);
    q = p; q.sample_count = 4; q.tex_type = NM_A740_TEX_2D_MS; q.stride_bytes = 4096;
    tex_case("2d_ms4_linear", q);
    q.layout = NM_LAYOUT_TILED_6_3;
    tex_case("2d_ms4_tiled", q);
    q = p; q.layout = NM_LAYOUT_UBWC_4; q.stride_bytes = 1024;
    tex_case("2d_ubwc", q);
    q = p; q.pixel_format = NM_FMT_YCBCR_420V; q.width = 1920; q.height = 1080; q.stride_bytes = 1920;
    q.plane1_gpu_va = va + 0x400000; q.plane1_stride_bytes = 1920; q.chroma_midpoint_x = 1;
    tex_case("ycbcr_420v", q, nullptr, 0.0f, true);
    q = p; q.tex_type = NM_A740_TEX_BUFFER; q.gpu_va = va + 0x24; q.width = 1000; q.height = 1;
    q.stride_bytes = 0;
    tex_case("texture_buffer_unaligned", q);

    // SSBO / byte-table descriptors with unaligned start addresses.
    {
        uint32_t a[16], b[16];
        nm_pm4_select_chip(NM_ADRENO740_CHIP_ID);
        const NmEmitStatus s7 = nm_a740_pack_buffer_descriptor(va + 0x2a, 4096, a);
        nm_pm4_select_chip(NM_ADRENO810_CHIP_ID);
        const NmEmitStatus s8 = nm_a740_pack_buffer_descriptor(va + 0x2a, 4096, b);
        expect(s7 == NM_EMIT_OK && s8 == NM_EMIT_OK, "ssbo", "status", s7, s8);
        check_buffer("ssbo_unaligned", a, b, va + 0x2a, true);
        std::printf("ok   ssbo_unaligned\n");
        nm_pm4_select_chip(NM_ADRENO740_CHIP_ID);
        nm_a740_pack_buffer_u8_descriptor(va + 0x13, 777, a);
        nm_pm4_select_chip(NM_ADRENO810_CHIP_ID);
        nm_a740_pack_buffer_u8_descriptor(va + 0x13, 777, b);
        check_buffer("u8_unaligned", a, b, va + 0x13, false);
        std::printf("ok   u8_unaligned\n");
        nm_pm4_select_chip(NM_ADRENO740_CHIP_ID);
        nm_a740_pack_ubo_descriptor(va + 0x40, 1000, a);
        nm_pm4_select_chip(NM_ADRENO810_CHIP_ID);
        nm_a740_pack_ubo_descriptor(va + 0x40, 1000, b);
        expect(std::memcmp(a, b, 64) == 0, "ubo", "identical", a[0], b[0]);
        std::printf("ok   ubo_same_layout\n");
    }

    // Samplers.
    const NmA740SamplerDescParams samplers[] = {
        {NM_A740_FILTER_LINEAR, NM_A740_FILTER_NEAREST, NM_A740_MIP_LINEAR, 8, NM_A740_ADDR_REPEAT,
         NM_A740_ADDR_MIRROR_REPEAT, NM_A740_ADDR_CLAMP_TO_BORDER, 1, 3, 0, NM_A740_BORDER_OPAQUE_WHITE,
         0, 0.5f, 10.0f, -1.25f},
        {NM_A740_FILTER_NEAREST, NM_A740_FILTER_LINEAR, NM_A740_MIP_NONE, 1, NM_A740_ADDR_CLAMP_TO_EDGE,
         NM_A740_ADDR_CLAMP_TO_EDGE, NM_A740_ADDR_MIRROR_CLAMP, 0, 0, 1, NM_A740_BORDER_OPAQUE_BLACK,
         1, 0.0f, 0.0f, 3.5f},
    };
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t a[16], b[16];
        nm_pm4_select_chip(NM_ADRENO740_CHIP_ID);
        nm_a740_pack_sampler_descriptor(&samplers[i], a);
        nm_pm4_select_chip(NM_ADRENO810_CHIP_ID);
        nm_a740_pack_sampler_descriptor(&samplers[i], b);
        const char *n = i ? "sampler_nomip" : "sampler_aniso";
        EQ(n, "MIP_LINEAR_NEAR", !!(a[0] & A6XX_TEX_SAMP_0_MIPFILTER_LINEAR_NEAR), !!(b[0] & A8XX_TEX_SAMP_0_MIPFILTER_LINEAR_NEAR));
        EQ(n, "MIP_NONE->MIPMAPING_DIS", !!(a[1] & A6XX_TEX_SAMP_1_MIPFILTER_LINEAR_FAR), !!(b[0] & A8XX_TEX_SAMP_0_MIPMAPING_DIS));
        EQ(n, "XY_MAG", GET(a[0], A6XX_TEX_SAMP_0_XY_MAG), GET(b[0], A8XX_TEX_SAMP_0_XY_MAG));
        EQ(n, "XY_MIN", GET(a[0], A6XX_TEX_SAMP_0_XY_MIN), GET(b[0], A8XX_TEX_SAMP_0_XY_MIN));
        EQ(n, "WRAP_S", GET(a[0], A6XX_TEX_SAMP_0_WRAP_S), GET(b[0], A8XX_TEX_SAMP_0_WRAP_S));
        EQ(n, "WRAP_T", GET(a[0], A6XX_TEX_SAMP_0_WRAP_T), GET(b[0], A8XX_TEX_SAMP_0_WRAP_T));
        EQ(n, "WRAP_R", GET(a[0], A6XX_TEX_SAMP_0_WRAP_R), GET(b[0], A8XX_TEX_SAMP_0_WRAP_R));
        EQ(n, "ANISO", GET(a[0], A6XX_TEX_SAMP_0_ANISO), GET(b[0], A8XX_TEX_SAMP_0_ANISO));
        EQ(n, "LOD_BIAS", GET(a[0], A6XX_TEX_SAMP_0_LOD_BIAS), GET(b[0], A8XX_TEX_SAMP_0_LOD_BIAS));
        EQ(n, "MAX_LOD", GET(a[1], A6XX_TEX_SAMP_1_MAX_LOD), GET(b[1], A8XX_TEX_SAMP_1_MAX_LOD));
        EQ(n, "MIN_LOD", GET(a[1], A6XX_TEX_SAMP_1_MIN_LOD), GET(b[1], A8XX_TEX_SAMP_1_MIN_LOD));
        EQ(n, "COMPARE_FUNC", GET(a[1], A6XX_TEX_SAMP_1_COMPARE_FUNC), GET(b[1], A8XX_TEX_SAMP_1_COMPARE_FUNC));
        EQ(n, "UNNORM", !!(a[1] & A6XX_TEX_SAMP_1_UNNORM_COORDS), !!(b[1] & A8XX_TEX_SAMP_1_UNNORM_COORDS));
        EQ(n, "CUBE_SEAMLESS_OFF", !!(a[1] & A6XX_TEX_SAMP_1_CUBEMAPSEAMLESSFILTOFF), !!(b[1] & A8XX_TEX_SAMP_1_CUBEMAPSEAMLESSFILTOFF));
        EQ(n, "REDUCTION", GET(a[2], A6XX_TEX_SAMP_2_REDUCTION_MODE), GET(b[1], A8XX_TEX_SAMP_1_REDUCTION_MODE));
        EQ(n, "CHROMA_LINEAR", !!(a[2] & A6XX_TEX_SAMP_2_CHROMA_LINEAR), !!(b[1] & A8XX_TEX_SAMP_1_CHROMA_LINEAR));
        EQ(n, "FASTBC", GET(a[2], A6XX_TEX_SAMP_2_FASTBORDERCOLOR), GET(b[2], A8XX_TEX_SAMP_2_FASTBORDERCOLOR));
        EQ(n, "FASTBC_EN", !!(a[2] & A6XX_TEX_SAMP_2_FASTBORDERCOLOREN), !!(b[2] & A8XX_TEX_SAMP_2_FASTBORDERCOLOREN));
        EQ(n, "BCOLOR", GET(a[2], A6XX_TEX_SAMP_2_BCOLOR), GET(b[2], A8XX_TEX_SAMP_2_BCOLOR));
        std::printf("ok   %s\n", n);
    }

    std::printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "PASS", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
