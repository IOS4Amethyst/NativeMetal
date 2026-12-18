#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build the PM4 emitter for both Adreno generations (Gen7 = A740/A750, Gen8 = A810) from
# cpp/pm4-a740/sources.txt, then link the upstream unit test, the Gen8 audit tool and the
# A8XX descriptor cross-check.
#   usage: tools/pm4-gen8-audit/build_dual.sh [out-dir]
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
P="$ROOT/cpp/pm4-a740"
OUT=${1:-"$ROOT/build/pm4-dual"}
CXX=${CXX:-c++}
mkdir -p "$OUT"
python3 "$ROOT/tools/gen_pm4_chip_dispatch.py"
FLAGS="-std=c++20 -O1 -Wall -Wextra -Wno-missing-field-initializers -Werror \
 -I$ROOT/schema/include -I$P/include -I$P/third_party/mesa-registers/generated"
OBJS=""
PIDS=""
for s in $(grep -v '^#' "$P/sources.txt"); do
  o="$OUT/$(basename "$s" .cpp).o"
  $CXX $FLAGS -c "$P/$s" -o "$o" &
  PIDS="$PIDS $!"
  OBJS="$OBJS $o"
done
FAIL=0
for pid in $PIDS; do wait "$pid" || FAIL=1; done
[ "$FAIL" = 0 ] || { echo "PM4 compile failed" >&2; exit 1; }
$CXX $FLAGS "$P/tests/pm4_a740_test.cpp" $OBJS -o "$OUT/pm4_a740_test" -lpthread
$CXX $FLAGS -Wl,--wrap=__assert_fail "$ROOT/tools/pm4-gen8-audit/pm4_gen8_audit.cpp" $OBJS \
  -o "$OUT/pm4_gen8_audit" -lpthread
$CXX $FLAGS "$ROOT/tools/pm4-gen8-audit/desc_a8xx_check.cpp" $OBJS -o "$OUT/desc_a8xx_check" -lpthread
echo "built: $OUT/pm4_a740_test $OUT/pm4_gen8_audit $OUT/desc_a8xx_check"
