#!/usr/bin/env bash
# ============================================================================
# build.sh — One-command build for PS2 Network Doctor (run on Linux build host).
# Windows is authoritative; sync Windows->Linux before running this.
# ============================================================================
set -uo pipefail

# ----------------------------------------------------------------------------
# Definitive paths
# ----------------------------------------------------------------------------
# Repository root: the directory that contains src/, iop/ and Makefile.
# Defaults to the checkout this script lives in; override with P2ND_SRC.
LINUX_SRC="${P2ND_SRC:-$(cd "$(dirname "$0")/.." && pwd)}"

# ----------------------------------------------------------------------------
# Environment
# ----------------------------------------------------------------------------
export PS2DEV="${PS2DEV:-/usr/local/ps2dev}"
export PS2SDK="${PS2SDK:-$PS2DEV/ps2sdk}"
export PATH="$PS2SDK/bin:$PS2DEV/ee/bin:$PS2DEV/iop/bin:$PATH"

cd "$LINUX_SRC"

# ----------------------------------------------------------------------------
# Argument parsing
# ----------------------------------------------------------------------------
BUILD_ID=""
VERIFY_ONLY=0
DRY_RUN=0
REPAIR_BUILD=0
UI_PREVIEW=0
REHEARSAL=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-id)
            BUILD_ID="$2"; shift 2 ;;
        --verify)
            VERIFY_ONLY=1; shift ;;
        --dry-run)
            DRY_RUN=1; shift ;;
        --repair)
            REPAIR_BUILD=1; shift ;;
        --ui-preview)
            UI_PREVIEW=1; shift ;;
        --rehearse)
            REHEARSAL=1; shift ;;
        *)
            echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done

# ----------------------------------------------------------------------------
# Version
#   IMMUTABLE: the product version is the literal string "vX.Y.Z". It is not a
#   placeholder to be filled in, and it is not derived from the build number.
#   The banner has always read "PS2 NETWORK DOCTOR vX.Y.Z (build 0002)" and it
#   must keep reading that. Only the build ID changes, and only when the
#   operator authorises a bump.
#
#   Do NOT "fix" this to a semantic version. Doing so renames the product.
# ----------------------------------------------------------------------------
VERSION="vX.Y.Z"

# ----------------------------------------------------------------------------
# Generated-file contamination guard (rule #33)
# Fail if any generated files would leak into the fingerprint input set.
# ----------------------------------------------------------------------------
if find src iop -type f \( -name '*_irx.c' -o -name 'p2nd_build_info.h' \) -print -quit 2>/dev/null | grep -q .; then
    echo "ERROR: generated files found in fingerprint input set (rule #33):" >&2
    find src iop -type f \( -name '*_irx.c' -o -name 'p2nd_build_info.h' \) >&2
    exit 1
fi

# ----------------------------------------------------------------------------
# Source fingerprint (authored source only)
# ----------------------------------------------------------------------------
FINGERPRINT=$(find src iop -type f \( -name '*.c' -o -name '*.h' -o -name '*.s' -o -name '*.S' -o -name 'Makefile*' \) \
    ! -name '*_irx.c' ! -name 'p2nd_build_info.h' ! -path '*/obj/*' \
    -exec sha256sum {} + | sort | sha256sum | awk '{print $1}')
echo "Source fingerprint: $FINGERPRINT"

# ----------------------------------------------------------------------------
# Cross-tree verification
# The private workflow built from a Windows copy and a Linux copy and refused
# to build when the two source fingerprints differed. With a single checkout
# there is nothing to compare; $FINGERPRINT above is the value to quote when
# you want to prove an artifact was built from a given tree.
# ----------------------------------------------------------------------------

# ----------------------------------------------------------------------------
# Build ID: explicit or auto-increment (idempotent — refuses to overwrite)
# ----------------------------------------------------------------------------
mkdir -p manifests
if [ -n "$BUILD_ID" ]; then
    MANIFEST_CHECK="manifests/${VERSION}-build-${BUILD_ID}.json"
    if [ -f "$MANIFEST_CHECK" ]; then
        echo "ERROR: manifest already exists for build $BUILD_ID: $MANIFEST_CHECK" >&2
        exit 1
    fi
else
    LATEST_MANIFEST=""
    for m in manifests/${VERSION}-build-*.json; do
        [ -f "$m" ] || continue
        id=$(basename "$m" | sed -E 's/.*build-([0-9]{4})\.json/\1/')
        if [ -z "$LATEST_MANIFEST" ] || [ "$id" -gt "$LATEST_MANIFEST" ]; then
            LATEST_MANIFEST="$id"
        fi
    done
    if [ -n "$LATEST_MANIFEST" ]; then
        BUILD_ID=$(printf "%04d" $((10#$LATEST_MANIFEST + 1)))
    else
        BUILD_ID="0001"
    fi
fi

# ----------------------------------------------------------------------------
# Timestamp
# ----------------------------------------------------------------------------
TIMESTAMP=$(date -u +"%Y-%m-%dT%H:%M:%SZ")

echo "=== PS2 Network Doctor build ==="
echo "Version: $VERSION  Build: $BUILD_ID"
echo "Timestamp: $TIMESTAMP"
echo "Source fingerprint: $FINGERPRINT"
echo "PS2SDK: $PS2SDK"
echo "PWD: $(pwd)"

# ----------------------------------------------------------------------------
# Verify-only mode — inspect existing ELF without compiling
# ----------------------------------------------------------------------------
if [ "$VERIFY_ONLY" -eq 1 ]; then
    ELF="PS2_NETWORK_DOCTOR.elf"
    if [ ! -f "$ELF" ]; then
        echo "ERROR: ELF not found for verification: $ELF" >&2
        exit 1
    fi
    echo "=== verifying build identity ==="
    EMBEDDED_BUILD=$(mips64r5900el-ps2-elf-strings "$ELF" 2>/dev/null | grep -x "$BUILD_ID" | head -1)
    if [ "$EMBEDDED_BUILD" != "$BUILD_ID" ]; then
        echo "ERROR: Embedded build ID mismatch! Expected '$BUILD_ID', found '$EMBEDDED_BUILD'" >&2
        exit 1
    fi
    echo "Embedded build ID verified: $EMBEDDED_BUILD"
    exit 0
fi

# ----------------------------------------------------------------------------
# Dry-run mode — print intended actions without executing
# ----------------------------------------------------------------------------
if [ "$DRY_RUN" -eq 1 ]; then
    echo "=== dry run: would build $VERSION build $BUILD_ID ==="
    echo "Would compute fingerprint: $FINGERPRINT"
    echo "Would write p2nd_build_info.h"
    echo "Would run make clean && make"
    echo "Would write manifest: manifests/${VERSION}-build-${BUILD_ID}.json"
    echo "Would stage ELF: staged/build-${BUILD_ID}/PS2_NETWORK_DOCTOR.elf"
    exit 0
fi

# ----------------------------------------------------------------------------
# Driver variant: the modules this ELF actually loads, fixed list matching the
# Makefile's EE_OBJS (computed before the header is written, so the header, the
# manifest and the binary cannot disagree; it does not depend on .irx files
# existing yet on a clean tree).
# ----------------------------------------------------------------------------
DRIVER_VARIANT="probe+dev9+netman+smap+ps2atad+eeprom_dump+ee_write+poweroff"
if [ "$UI_PREVIEW" -eq 1 ]; then
    DRIVER_VARIANT="$DRIVER_VARIANT+gsKit+padman (Wire View UI)"
fi
if [ "$REHEARSAL" -eq 1 ]; then
    DRIVER_VARIANT="$DRIVER_VARIANT+gsKit (rehearsal: synthetic EEPROM image, no write path)"
fi

# ----------------------------------------------------------------------------
# Write capability of this artifact (operator decision 2026-12-01: build-time
# switch). Default is VERIFY: the IOP module is compiled without EWEN/WRITE, so
# the artifact cannot program an EEPROM cell at all. --repair is the only way
# to produce a writing artifact, and it must be asked for deliberately.
# ----------------------------------------------------------------------------
if [ "$REPAIR_BUILD" -eq 1 ]; then
    export P2ND_EEW_REPAIR=1
    BUILD_MODE_NAME="REPAIR"
else
    export P2ND_EEW_REPAIR=0
    BUILD_MODE_NAME="VERIFY"
fi

# ----------------------------------------------------------------------------
# Rehearsal (development artifact): REMOVED 2026-12-04.
#
# It existed to hand the verdict a synthetic FF00 image so the consent gate
# could be walked on a healthy adapter. The real path now asks for the station
# address off the adapter's label (REF_MAC.TXT or typed on screen) before any
# consent question, so the synthetic injection is gone from the source and the
# flag would only mislabel the manifest (`rehearsal: 1` on a build that does no
# rehearsing). A real damaged chip can only be exercised on real hardware.
# ----------------------------------------------------------------------------
if [ "$REHEARSAL" -eq 1 ]; then
    echo "build.sh: --rehearse was removed 2026-12-04." >&2
    echo "  The synthetic FF00 injection is gone; the repair path now requires" >&2
    echo "  the label address (REF_MAC.TXT / typed on screen)." >&2
    echo "  To exercise a repair, use a real faulty adapter." >&2
    exit 2
fi
REHEARSAL_JSON=0
echo "Build mode: $BUILD_MODE_NAME (P2ND_EEW_REPAIR=$P2ND_EEW_REPAIR)"

# ----------------------------------------------------------------------------
# Wire View UI preview (operator decision 2026-12-02: the UI is built on gsKit,
# one owner of the GS). --ui-preview links gsKit and padman and enters the UI
# shell instead of the diagnostic path, so it draws cards and moves a highlight
# but cannot reach the EEPROM. Development artifact, not a release.
# ----------------------------------------------------------------------------
MAKE_ARGS=""
if [ "$REHEARSAL" -eq 1 ]; then
    MAKE_ARGS="UI_REHEARSAL=1"
fi
if [ "$UI_PREVIEW" -eq 1 ]; then
    MAKE_ARGS="$MAKE_ARGS UI_PREVIEW=1"
    if [ "$REHEARSAL" -eq 0 ]; then
        if [ "$REPAIR_BUILD" -eq 1 ]; then
            BUILD_MODE_NAME="RELEASE"
        else
            BUILD_MODE_NAME="UI-PREVIEW"
        fi
    fi
    UI_PREVIEW_JSON=1
else
    UI_PREVIEW_JSON=0
fi

# ----------------------------------------------------------------------------
# Write build info header BEFORE compiling
# ----------------------------------------------------------------------------
cat > src/p2nd_build_info.h <<EOF
#ifndef P2ND_BUILD_INFO_H
#define P2ND_BUILD_INFO_H

#define P2ND_VERSION              "$VERSION"
#define P2ND_BUILD_ID             "$BUILD_ID"
#define P2ND_BUILD_TIMESTAMP      "$TIMESTAMP"
#define P2ND_SOURCE_FINGERPRINT   "$FINGERPRINT"
#define P2ND_DRIVER_VARIANT       "$DRIVER_VARIANT"
#define P2ND_REPAIR_BUILD         $REPAIR_BUILD
#define P2ND_BUILD_MODE           "$BUILD_MODE_NAME"
#ifndef P2ND_TEST_CATEGORY
#define P2ND_TEST_CATEGORY        "hardware-probe"
#endif

#endif // P2ND_BUILD_INFO_H
EOF

echo "=== build info header written ==="
cat src/p2nd_build_info.h

# ----------------------------------------------------------------------------
# Clean build, capture full log + real exit status
# ----------------------------------------------------------------------------
echo "=== cleaning ==="
make clean >/tmp/p2nd_clean.log 2>&1 || true
cat /tmp/p2nd_clean.log

echo "=== compiling ==="
set +e
make $MAKE_ARGS > /tmp/p2nd_build.log 2>&1
BUILD_RC=$?
set -e
cat /tmp/p2nd_build.log
echo "=== build exit status: $BUILD_RC ==="

if [ $BUILD_RC -ne 0 ]; then
    echo "BUILD FAILED (exit $BUILD_RC)"
    exit $BUILD_RC
fi

# ----------------------------------------------------------------------------
# Inspect ELF
# ----------------------------------------------------------------------------
ELF="PS2_NETWORK_DOCTOR.elf"
if [ ! -f "$ELF" ]; then
    echo "ERROR: ELF not produced"
    exit 1
fi

ELF_SIZE=$(stat -c %s "$ELF")
ELF_SHA=$(sha256sum "$ELF" | awk '{print $1}')

echo "=== ELF inspection ==="
STRINGS_OUT=$(mips64r5900el-ps2-elf-strings "$ELF" | grep -E "PS2 NETWORK DOCTOR|REPORT_GENERATED_BY_BUILD_ID|$BUILD_ID" | head -5 || true)
echo "$STRINGS_OUT"

EMBEDDED_BUILD=$(mips64r5900el-ps2-elf-strings "$ELF" | grep -x "$BUILD_ID" | head -1 || true)
if [ "$EMBEDDED_BUILD" != "$BUILD_ID" ]; then
    echo "ERROR: Embedded build ID mismatch! Expected '$BUILD_ID', found '$EMBEDDED_BUILD'" >&2
    exit 1
fi
echo "Embedded build ID verified: $EMBEDDED_BUILD"

# A missing fingerprint is a warning, never a silent exit: with `set -e`, an
# empty grep used to kill the script here with no message at all (found while
# adding the UI preview build, whose early-return main() lets -O2 discard the
# strings that only the unreachable diagnostic path referenced).
EMBEDDED_FP=$(mips64r5900el-ps2-elf-strings "$ELF" | grep -x "$FINGERPRINT" | head -1 || true)
if [ "$EMBEDDED_FP" != "$FINGERPRINT" ]; then
    echo "WARNING: Embedded fingerprint differs from computed"
    echo "  Computed: $FINGERPRINT"
    echo "  Embedded: ${EMBEDDED_FP:-<absent>}"
fi

# ----------------------------------------------------------------------------
# Atomic manifest write
# ----------------------------------------------------------------------------
mkdir -p manifests
MANIFEST="manifests/${VERSION}-build-${BUILD_ID}.json"
MANIFEST_TMP="${MANIFEST}.tmp.$$"

# Driver variant was computed above, before the build-info header was written
# (single source of truth: the header, the manifest and the ELF agree).

cat > "$MANIFEST_TMP" <<EOF
{
  "version": "$VERSION",
  "build_id": "$BUILD_ID",
  "build_timestamp_utc": "$TIMESTAMP",
  "source_fingerprint": "$FINGERPRINT",
  "driver_variant": "$DRIVER_VARIANT",
  "driver_inputs": [],
  "repair_enabled": $REPAIR_BUILD,
  "build_mode": "$BUILD_MODE_NAME",
  "ui_preview": $UI_PREVIEW_JSON,
  "rehearsal": $REHEARSAL_JSON,
  "ps2sdk": "$PS2SDK",
  "build_command": "make (clean)",
  "build_exit_status": $BUILD_RC,
  "elf": "$ELF",
  "elf_size_bytes": $ELF_SIZE,
  "elf_sha256": "$ELF_SHA",
  "build_log": "/tmp/p2nd_build.log"
}
EOF

mv "$MANIFEST_TMP" "$MANIFEST"
echo "=== manifest: $MANIFEST ==="
cat "$MANIFEST"

# ----------------------------------------------------------------------------
# Stage ELF (copy to a per-build directory, verify hash)
#
# The artifact keeps the standard name PS2_NETWORK_DOCTOR.elf everywhere. The
# build number lives in the directory name and inside the binary, never in the
# file name, so a file copied to the console or to the Windows build folder can
# never be mistaken for a different build.
# ----------------------------------------------------------------------------
STAGED_DIR="staged/build-${BUILD_ID}"
STAGED="$STAGED_DIR/PS2_NETWORK_DOCTOR.elf"
mkdir -p "$STAGED_DIR"
cp "$ELF" "$STAGED"
STAGED_SHA=$(sha256sum "$STAGED" | awk '{print $1}')
if [ "$STAGED_SHA" != "$ELF_SHA" ]; then
    echo "ERROR: Staged ELF hash mismatch!" >&2
    exit 1
fi
echo "Staged ELF verified: $STAGED"

# The canonical artifact is the one in the project root. Anything copied to the
# console must be this file, under this name.
if [ "$(sha256sum "$ELF" | awk '{print $1}')" != "$ELF_SHA" ]; then
    echo "ERROR: canonical $ELF does not match the manifest!" >&2
    exit 1
fi
echo "CANONICAL ARTIFACT: $ELF  (build $BUILD_ID, sha256=$ELF_SHA)"

# ----------------------------------------------------------------------------
# Remove generated sources so the next run passes the contamination guard.
#
# The guard at the top of this script rejects any tree that still contains
# *_irx.c or p2nd_build_info.h. Those files are produced by the build, and
# `make clean` cannot help, because the guard runs before the clean. Left in
# place, they make every second consecutive build fail with a misleading
# "generated files found in fingerprint input set" error. Deleting them here
# keeps the guard strict and the build repeatable.
# ----------------------------------------------------------------------------
rm -f src/*_irx.c src/p2nd_build_info.h

echo "=== DONE: $VERSION build $BUILD_ID  sha256=$ELF_SHA  size=$ELF_SIZE ==="
