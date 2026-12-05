#!/usr/bin/env bash
# ============================================================================
# sim.sh - the host-side simulations for Build 0003.
#
# These run on the build host with a normal gcc, against the REAL module
# sources. Nothing here is a PS2 emulator: the 93C46 is a C model of the three
# wires (CS, SK, DI/DO), and the verdict engine is the shipped function.
#
#   1. tests/ee_sim     - the write path against the 93C46 model. Covers the
#                         healthy repair, the verify gate, a stale plan, an
#                         already-repaired chip, a write-protected chip, a weak
#                         cell, an unreachable target, a blank identity, and
#                         the CS/SK termination detector.
#   2. tests/ee_sim     - the same model against the VERIFY-only module, which
#                         must refuse a repair request with no EWEN and no
#                         program cycle: this is the lock on the default build.
#   3. tests/verdict    - the verdict engine against synthetic word images,
#                         including the real FF00 fault and a sweep asserting
#                         that HEALTHY never comes back on an image that fails
#                         its own checksum or produces a multicast address.
#
# Exit status is non-zero if either suite fails, so this can gate a build.
# ============================================================================
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${TMPDIR:-/tmp}/p2nd_sim"
mkdir -p "$OUT"

RC=0

echo "=============================================================="
echo "1/3  93C46 write path  (repair-capable module)"
echo "=============================================================="
(
    cd "$ROOT/tests/ee_sim" || exit 1
    gcc -std=c89 -Wall -Wextra -Wno-sign-compare \
        -DP2ND_HOST_SIM -DP2ND_EEW_REPAIR=1 \
        -I. -Ishim -I../../iop/ee_write \
        -include ee_sim_regs.h \
        -o "$OUT/ee_sim" ee_sim_main.c ee_sim.c || exit 1
    "$OUT/ee_sim"
) || RC=1

echo
echo "=============================================================="
echo "2/3  VERIFY-only module  (the shipped default artifact's lock)"
echo "=============================================================="
(
    cd "$ROOT/tests/ee_sim" || exit 1
    gcc -std=c89 -Wall -Wextra -Wno-sign-compare \
        -DP2ND_HOST_SIM \
        -I. -Ishim -I../../iop/ee_write \
        -include ee_sim_regs.h \
        -o "$OUT/verify_gate" verify_gate_test.c ee_sim.c || exit 1
    "$OUT/verify_gate"
) || RC=1

echo
echo "=============================================================="
echo "3/3  verdict engine  (synthetic word images)"
echo "=============================================================="
(
    cd "$ROOT/tests/verdict" || exit 1
    gcc -std=c89 -Wall -Wextra \
        -o "$OUT/verdict" verdict_test.c || exit 1
    "$OUT/verdict"
) || RC=1

echo
if [[ "$RC" -ne 0 ]]; then
    echo "SIMULATIONS FAILED"
    exit 1
fi
echo "SIMULATIONS PASSED"
