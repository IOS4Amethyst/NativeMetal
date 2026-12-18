// SPDX-License-Identifier: BSD-2-Clause-Patent
// Selects the Adreno generation this translation unit emits for.
//
// The PM4 emitter is built twice from the same sources: once with NM_PM4_GEN=7 (Adreno 740/750, the
// original target) and once with NM_PM4_GEN=8 (Adreno 810, a8xx_gen1). Mesa's generated pack builders are
// templates on `chip`, so `FOO(NM_PM4_CHIP, ...)` picks each register's offset and fields for the selected
// generation, the same way Turnip instantiates tu_cmd_buffer.cc for A7XX and A8XX.
//
// The gen8 build is compiled with -DNM_PM4_GEN=8 -Dnm=nm_g8 and -include pm4_a740/pm4_gen_symbols.h, so its
// C++ namespace and its C exports get their own names; src/pm4_chip_dispatch.cpp provides the public
// nm_pm4_a740_* / nm_a740_* entry points and routes each call to the generation of the chip it is for.
#pragma once

#ifndef NM_PM4_GEN
#define NM_PM4_GEN 7
#endif

#if NM_PM4_GEN == 8
#define NM_PM4_CHIP A8XX
#elif NM_PM4_GEN == 7
#define NM_PM4_CHIP A7XX
#else
#error "NM_PM4_GEN must be 7 or 8"
#endif

#define NM_PM4_IS_GEN8 (NM_PM4_GEN == 8)

#include "native_metal/resource_contract.h"

// Chip that IbLimits, the .rd writer and the descriptor packers assume when a
// caller passes chip_id 0.
#if NM_PM4_IS_GEN8
#define NM_PM4_DEFAULT_CHIP_ID NM_ADRENO810_CHIP_ID
#else
#define NM_PM4_DEFAULT_CHIP_ID NM_ADRENO740_CHIP_ID
#endif

// Register pairs that exist only on A7XX (for example the *_V2 VPC twins and
// TPL1_MSAA_SAMPLE_POS_CNTL, which Turnip writes only for CHIP <= A7XX). On
// Gen8 they become an empty fd_reg_pair (reg 0); like Mesa's crb helpers,
// IbWriter skips reg-0 pairs in the Gen8 build instead of rejecting them.
#if NM_PM4_IS_GEN8
#define NM_GEN7_ONLY_REG(...) (fd_reg_pair{})
#else
#define NM_GEN7_ONLY_REG(...) (__VA_ARGS__)
#endif
