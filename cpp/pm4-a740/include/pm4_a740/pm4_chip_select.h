/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Chip id -> Adreno generation helpers shared by the PM4 dispatch layer and
 * its callers. A740/A750 are Gen7 (A7XX register variants); A810 is Gen8
 * (A8XX register variants). */
#ifndef NM_PM4_CHIP_SELECT_H
#define NM_PM4_CHIP_SELECT_H

#include <stdint.h>
#include "native_metal/resource_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 7 for A740/A750, 8 for A810, 0 for anything else. chip_id 0 means "use the
 * process default" and also returns 0 here. */
static inline uint32_t nm_adreno_chip_generation(uint32_t chip_id) {
    if (chip_id == NM_ADRENO810_CHIP_ID)
        return 8u;
    if (chip_id == NM_ADRENO740_CHIP_ID || chip_id == NM_ADRENO750_CHIP_ID)
        return 7u;
    return 0u;
}

static inline int nm_adreno_chip_supported(uint32_t chip_id) {
    return nm_adreno_chip_generation(chip_id) != 0u;
}

/* Process-wide default chip for entry points that take no chip id
 * (descriptor packers, take/free helpers). Defaults to A740. Setting an
 * unsupported chip returns -1 and leaves the selection unchanged. */
int nm_pm4_select_chip(uint32_t chip_id);
uint32_t nm_pm4_selected_chip(void);

#ifdef __cplusplus
}
#endif

#endif
