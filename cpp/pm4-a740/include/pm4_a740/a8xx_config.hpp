// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adreno 810 (Gen8, a8xx_gen1) constants for the Gen8 build of the emitter.
//
// Sources: Mesa src/freedreno/common/freedreno_devices.py (A810 entry,
// a8xx_base, a8xx_gen1, a8xx_base_raw_magic_regs), fd6_gmem_cache.h and
// Turnip tu_cmd_buffer.cc (tu6_init_static_regs<A8XX>, emit_rb_ccu_cntl,
// emit_vpc_attr_buf), plus IOS4Amethyst NativeAdreno's A810 profile
// (chip 0x44010000, GMEM 0x90000) and a810_nonctxt_regs table.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <ctime>

#include "pm4_a740/pm4_chip.hpp"

namespace nm::pm4::a8xx {

// GMEM size from the mainline a6xx_catalog.c entry that NativeAdrenoProfile
// copies (512 KiB + 64 KiB). Override with NM_A810_GMEM_BYTES for testing.
inline constexpr uint32_t kA810GmemBytes = NM_ADRENO810_GMEM_BYTES;

// enum a6xx_ccu_cache_size
inline constexpr uint32_t kCcuFull = 0u, kCcuHalf = 1u, kCcuQuarter = 2u, kCcuEighth = 3u;

struct SysmemCacheLayout {
    uint32_t depth_ccu_offset, depth_fraction;
    uint32_t color_ccu_offset, color_fraction;
    uint32_t vpc_attr_offset, vpc_attr_size;
    uint32_t vpc_pos_offset, vpc_pos_size;
    uint32_t vpc_bv_pos_offset, vpc_bv_pos_size;
};

// Sysmem-mode GMEM carve-up, packed from the top of GMEM the way
// fd6_calc_gmem_cache_offsets() does for chip 8 (one CCU on A810).
//
// Sizes are Mesa's a8xx_vpc_cache_sm bucket (d60076223315, MR 46240): VPC attr
// 32 KiB, pos 12 KiB, BV pos 20 KiB. The older a8xx_gen1 values (128/64/32 KiB)
// belong to the larger Gen8 parts and, with both CCUs at FULL, need 608 KiB of
// the A810's 576. With the small bucket everything fits: 448 KiB, depth at FULL.
// NM_A810_SYSMEM_DEPTH_CCU (0..3, enum a6xx_ccu_cache_size) overrides the depth
// fraction.
inline SysmemCacheLayout a810_sysmem_layout() {
    uint32_t gmem = kA810GmemBytes;
    if (const char *e = std::getenv("NM_A810_GMEM_BYTES"); e && e[0]) {
        gmem = static_cast<uint32_t>(std::strtoul(e, nullptr, 0));
    }
    uint32_t depth_frac = kCcuFull;
    if (const char *e = std::getenv("NM_A810_SYSMEM_DEPTH_CCU"); e && e[0]) {
        depth_frac = static_cast<uint32_t>(std::strtoul(e, nullptr, 0)) & 3u;
    }
    constexpr uint32_t kDepthFull = 256u * 1024u;
    SysmemCacheLayout l{};
    l.vpc_bv_pos_size = 20u * 1024u;
    l.vpc_attr_size = 32u * 1024u;
    l.vpc_pos_size = 12u * 1024u;
    l.color_fraction = kCcuFull;
    l.depth_fraction = depth_frac;
    const uint32_t color_size = 128u * 1024u;
    const uint32_t depth_size = kDepthFull >> depth_frac;
    uint32_t off = gmem;
    l.vpc_bv_pos_offset = off -= l.vpc_bv_pos_size;
    l.vpc_attr_offset = off -= l.vpc_attr_size;
    l.vpc_pos_offset = off -= l.vpc_pos_size;
    l.color_ccu_offset = off -= color_size;
    l.depth_ccu_offset = (off >= depth_size) ? off - depth_size : 0u;
    return l;
}

// GMEM-mode carve-up (fd6_calc_gmem_cache_offsets, a8xx_gen1 + a8xx_vpc_cache_sm, one CCU): the VPC buffers and an
// EIGHTH colour CCU at the top; tiles use everything below the colour CCU. The depth CCU is only written by custom
// resolves, which this port does not do, so it may overlap the tiles (tu_pass.cc:890-896).
inline SysmemCacheLayout a810_gmem_layout() {
    SysmemCacheLayout l{};
    l.vpc_bv_pos_size = 20u * 1024u;
    l.vpc_attr_size = 16u * 1024u;
    l.vpc_pos_size = 12u * 1024u;
    l.color_fraction = kCcuEighth;
    l.depth_fraction = kCcuFull;
    uint32_t off = kA810GmemBytes;
    l.vpc_bv_pos_offset = off -= l.vpc_bv_pos_size;
    l.vpc_attr_offset = off -= l.vpc_attr_size;
    l.vpc_pos_offset = off -= l.vpc_pos_size;
    l.color_ccu_offset = off -= 16u * 1024u;
    l.depth_ccu_offset = off - 256u * 1024u;
    return l;
}

inline constexpr uint32_t kA810GmemUsableBytes = kA810GmemBytes - (20u + 16u + 12u + 16u) * 1024u; // 0x80000
inline constexpr uint32_t kA810TileAlignW = 32u, kA810TileAlignH = 16u, kA810TileMax = 16384u;

// Tiled rendering is opt-in (boot argument nm-gmem=1) until it has been proven on the phone.
inline bool a810_gmem_enabled() {
    static const bool on = [] {
        const char *e = std::getenv("NM_A810_GMEM");
        return e && e[0] == '1';
    }();
    return on;
}

// Passes that read back the picture they draw into (framebuffer fetch) may be tiled too: boot argument nm-fetch=1.
inline bool a810_fetch_tiles_enabled() {
    static const bool on = [] {
        const char *e = std::getenv("NM_A810_FETCH_TILES");
        return e && e[0] == '1' && a810_gmem_enabled();
    }();
    return on;
}

// How a draw in tile memory waits for the picture it reads back. Mesa on the A810 (tu6_emit_flushes: has_subpass_fence,
// subpass_fence_cleans_resolve) uses LABEL, SUBPASS_SLICE_FENCE, LABEL: the fragment shaders wait for the render backend and only the
// tile memory part of the texture cache is dropped. The long way stops the whole GPU twice and drops all of the cache, per draw and tile.
// NM_A810_LIGHT_FENCE: 1 always, 2 (test images) in 48 of 64 s, so that the timing rows show both ways in one boot.
inline bool a810_light_fence() {
    static const int mode = [] {
        const char *e = std::getenv("NM_A810_LIGHT_FENCE");
        return e ? std::atoi(e) : 0;
    }();
    if (mode != 2) return mode == 1;
    struct timespec now;
#ifdef CLOCK_UPTIME_RAW
    if (clock_gettime(CLOCK_UPTIME_RAW, &now)) return false;
#else
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return false;
#endif
    return ((now.tv_sec / 16) & 3) != 3;
}

// Mesa a8xx_base_raw_magic_regs, minus TPL1_PS_ROTATION_CNTL which
// tu6_init_static_regs rewrites to 0 straight after.
struct RawReg {
    uint32_t reg;
    uint32_t value;
};
inline constexpr RawReg kA8xxRawMagic[] = {
    {0x8228u, 0u}, {0x8229u, 0u}, {0x822au, 0u}, {0x822bu, 0u}, {0x822cu, 0u}, {0x822du, 0u}, // GRAS_BIN_FOVEAT_XY_FDM[0..5]
    {0x8818u, 0u}, {0x8819u, 0u}, {0x881au, 0u}, {0x881bu, 0u}, {0x881cu, 0u}, {0x881du, 0u}, {0x881eu, 0u}, // RB_UNKNOWN_8818..881E
    {0x8899u, 0u},          // RB_LRZ_CNTL2
    {0x88f1u, 1u},          // RB_RESOLVE_CNTL_5
    {0xab01u, 0u},          // SP_UNKNOWN_AB01
    {0xab02u, 0u},          // SP_HLSQ_MODE_CNTL
    {0xab23u, 0u},          // SP_UNKNOWN_AB23
    {0xb183u, 0u},          // TPL1_PS_SWIZZLE_CNTL
    {0x980bu, 0x00800280u}, // PC_UNKNOWN_980B
    {0x9b00u, 0x00003f00u}, // PC_MODE_CNTL (A8XX offset)
};

} // namespace nm::pm4::a8xx

#include "pm4_a740/mesa_a740_regs.hpp"

namespace nm::pm4 {

// RB_CCU_CACHE_CNTL for sysmem rendering. A740/A750 keep the canonical
// golden-capture value (color CCU at 0x180000, both FULL); A810 uses the
// layout above.
inline struct fd_reg_pair sysmem_ccu_cache_cntl() {
#if NM_PM4_IS_GEN8
    const a8xx::SysmemCacheLayout l = a8xx::a810_sysmem_layout();
    return RB_CCU_CACHE_CNTL(
        NM_PM4_CHIP,
        .depth_cache_size = static_cast<enum a6xx_ccu_cache_size>(l.depth_fraction),
        .depth_offset = l.depth_ccu_offset,
        .color_cache_size = static_cast<enum a6xx_ccu_cache_size>(l.color_fraction),
        .color_offset = l.color_ccu_offset,
    );
#else
    return RB_CCU_CACHE_CNTL(
        NM_PM4_CHIP,
        .depth_offset_hi = 0,
        .color_offset_hi = 0,
        .depth_cache_size = CCU_CACHE_SIZE_FULL,
        .depth_offset = 0,
        .color_cache_size = CCU_CACHE_SIZE_FULL,
        .color_offset = 0x180000u,
    );
#endif
}

#if NM_PM4_IS_GEN8
inline struct fd_reg_pair gmem_ccu_cache_cntl() {
    const a8xx::SysmemCacheLayout l = a8xx::a810_gmem_layout();
    return RB_CCU_CACHE_CNTL(
        NM_PM4_CHIP,
        .depth_cache_size = static_cast<enum a6xx_ccu_cache_size>(l.depth_fraction),
        .depth_offset = l.depth_ccu_offset,
        .color_cache_size = static_cast<enum a6xx_ccu_cache_size>(l.color_fraction),
        .color_offset = l.color_ccu_offset,
    );
}
#endif

} // namespace nm::pm4
