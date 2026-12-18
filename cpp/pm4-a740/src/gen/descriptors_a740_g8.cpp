// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gen8 (Adreno 810, A8XX registers) build of ../descriptors_a740.cpp. Exports get a _g8 suffix and the C++
// namespace nm becomes nm_g8, so both generations link into one binary. Equivalent to compiling
// ../descriptors_a740.cpp with -DNM_PM4_GEN=8 -Dnm=nm_g8 -include pm4_a740/pm4_gen_symbols.h.
#define NM_PM4_GEN 8
#define nm nm_g8
#include "pm4_a740/pm4_gen_symbols.h"
#include "../descriptors_a740.cpp"
