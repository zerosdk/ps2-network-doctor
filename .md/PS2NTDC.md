# PS2 NETWORK DOCTOR v1.0.0 (build 0003) - BINDING SPECIFICATION (PS2NTDC)

**Document role:** binding scope, rules, protocol, workflow, and acceptance criteria. Operator-owned.
**Agent permission:** READ-ONLY. Do not edit, append to, or replace this file. The one exception was the
2026-12-01 rewrite that produced this document, performed under an explicit operator instruction. From now on
it is read-only again.
**Active build:** v1.0.0 (build 0003).
**Baseline (read-only):** `Build 0002 - (READ ONLY)` - the frozen Build 0002 tree. Every "preserve existing
behavior" requirement is measured against this tree.
**Frozen and read-only:** Build 0001 (first EEPROM dumper). **Retired:** Build 0034 (historical only, no longer
the baseline).
**Mode:** `FULL-FEATURES+EEPROM-DUMP+REPAIR` - `APPROVED REDUCTIONS: NONE`.

---

## 1. How the three documents fit together

| File | Role | Edit policy |
|---|---|---|
| `PS2NTDC.md` (this file) | Stable specification: scope, rules, protocols, acceptance | Read-only |
| `PROJECT_MASTER.md` | Live project memory: state, environment, defects, findings, next action | Editable |
| `Breakthrough.md` | Technical findings record: the physics, the evidence chain, the repair, the lessons | Editable, append-style |

Rules live here. State, measurements, history and defects live in `PROJECT_MASTER.md`. Mechanisms and evidence
live in `Breakthrough.md`. Do not duplicate a rule into the master; reference its R-number instead. Do not put
current state into this file.

If evidence shows a rule itself is wrong, record the finding and the proposed change in `PROJECT_MASTER.md` and
ask the operator. The operator's latest explicit instruction always overrides this document.

## 2. Mission

Deliver PS2 NETWORK DOCTOR v1.0.0 (build 0003): a PS2 homebrew diagnostic that (a) preserves every Build 0002 feature, (b) carries the
EEPROM acquisition suite P1-P7 that already works, (c) can repair a specific, well-understood EEPROM defect
with an explicit opt-in, and (d) can prove a repair. Build 0003 also fixes the report defects carried over
from Build 0002 (R37, R38, R39).

Priority order: read the code before editing; make the smallest safe change; fix defects rather than writing
paperwork; verify with evidence; build and test only when the build gate allows it; keep `PROJECT_MASTER.md`
current.

## 3. Machines, roles and paths

**Code is written on Windows only. Linux builds and researches only.** This is non-negotiable.

| Role | Machine / path | Rules |
|---|---|---|
| Authoritative source of truth, all code writing | Windows, `C:\Users\user\Desktop\Dsk\NAP\PS2_Network_Doctor_Fresh\Build 0003\` | Every source edit happens here. No exceptions. |
| Build host | Arch Linux, `/home/user/PS2_Network_Doctor_Fresh/` | Receives the tree from Windows, compiles it, produces the ELF. Never edit project source here; the Windows tree is authoritative. |
| Research host | Arch Linux, `/home/user/ps2_research/` | Every downloaded repository, SDK copy, datasheet and reference file goes here. Nothing research-related inside the project tree. |
| Read-only references on Windows | `...\Build 0002 - (READ ONLY)\`, `...\Build 0001 - (READ ONLY)\` | Part of the research/reference material alongside `ps2_research`. Read anything; never write, build or run them. |
| Installed toolchain | Arch Linux, `/home/user/ps2dev/` (730 MB) plus installer `/home/user/ps2dev-builder/` | Stays at that path; it is installed software, not research material. `~/.bash_profile` and the compilers' compiled-in search paths depend on it. See `PROJECT_MASTER.md` section 7.2 before moving anything. |
| Console | PS2, see `PROJECT_MASTER.md` section 2 | Runs the artifact from USB. |
| Deliverable media | `mass0:/` on the console, `F:\PS2_NETWORK_DOCTOR` on Windows | Read-only from the agent side. Never copy anything to `F:`. |

Every Linux operation - list, read, search, write, copy, hash, build, transfer - is done over SSH from the
build workstation. No local shell on the media side, no ad-hoc SCP of project source.

Transfer directions that are permitted:

- Windows -> Linux: the Build 0003 tree, to build it. Nothing else.
- Linux -> Windows: build output (`PS2_NETWORK_DOCTOR.elf`), manifests, and build logs.
- Linux -> Linux: fine, inside the research folder.

The Linux build tree is **source only**. As of 2026-12-01 it holds 47 source files and no manifest, no
`staged/`, no object file, no IRX and no ELF; its 31 source files were verified byte-identical to the Windows
tree before the cleanup. Each build copies the tree across and removes its own products afterwards, so no record
of an earlier assembly accumulates there. History lives in `PROJECT_MASTER.md` section 10, never on the build
host.

## 4. Mandatory session startup

Read these files from disk, in this order, before touching source, tools, or the build:

1. `C:\Users\user\.config\opencode\AGENTS.md`
2. `C:\Users\user\Desktop\Dsk\NAP\PS2_Network_Doctor_Fresh\Build 0003\.md\PS2NTDC.md` (this file)
3. `C:\Users\user\Desktop\Dsk\NAP\PS2_Network_Doctor_Fresh\Build 0003\.md\PROJECT_MASTER.md`
4. `C:\Users\user\Desktop\Dsk\NAP\PS2_Network_Doctor_Fresh\Build 0003\.md\Breakthrough.md` (when the task
   concerns EEPROM content, the repair, or the network path)

Do not work from conversation history or a stale copy. If a file cannot be read completely, stop and report.
The startup protocol does not lift any build, safety, or edit restriction.

## 5. Non-negotiable rules

**R01 - Preserve every existing feature.** Build 0002 functionality stays present and operational:
network/DEV9 wake-up, SMAP and NETMAN init, PHY/MDIO/EMAC diagnostics, ATA/HDD startup, USB/FAT export,
memory-card setup, automatic wLaunchELF launch, `probe_early_eeprom()`, the original sequential-read engine and
both decoders, PIO state restoration, module list and order. Nothing removed, disabled, stubbed or reduced.
`APPROVED REDUCTIONS: NONE`.

**R02 - Wake before the EEPROM suite.** Keep the network and HDD startup sequence intact in order, parameters
and timing. Run the EEPROM suite only after both have completed or their failures have been recorded.

**R03 - Keep devices and launch behavior alive.** Do not unload, stop or reset USB or memory-card modules.
wLaunchELF launches only after export and read-back verification are complete.

**R04 - Read-only by default; writes only through the repair path.** The inspection, diagnostic and
verification paths use READ (`10`) only. No WRITE, ERASE, EWEN, EWDS, WRAL or ERAL anywhere in those paths.
The single exception is the repair path defined by R37: it may issue EWEN, WRITE and EWDS for **word 0 only**,
only after the operator requests repair mode for that run, and only when every guard passes. Any other cell
write is a specification violation. Every run must state exactly which opcodes it issued.

**R05 - Additive changes.** Do not refactor, reorder, rename or alter working behavior unless a rule here
requires it. Never overwrite an older build, report or deliverable.

**R06 - Evidence and uncertainty.** Tag every analytical statement `[MEASURED]`, `[INFERRED]` or `[UNKNOWN]`.
Never present inference as measurement. Never diagnose a physical fault from software observations alone.
Never claim a build, run or verification that did not happen.

**R07 - Build gate.** The gate state is recorded in `PROJECT_MASTER.md`. While the ban is ACTIVE, do not invoke
a compiler, linker, make or build script, and do not create or replace ELF/IRX deliverables. The ban lifts only
when the operator says so explicitly. A passing audit does not lift it.

**R08 - The baseline Build 0002 is immutable.** `C:\Users\user\Desktop\Dsk\NAP\PS2_Network_Doctor_Fresh\Build
0002 - (READ ONLY)` is the read-only development baseline for Build 0003. It is also the artifact that repaired
the adapter and the evidence that the repair works. Never edit, rebuild, re-run or fold fixes into it. Every
regression comparison and every "was this already there" question is answered against this tree.

**R08A - Build 0001 is frozen and immutable.** No edits, fixes, audits-for-work, builds, tests or deliverables.
Read it only for a direct historical comparison.

**R08B - Build 0034 is retired.** It is no longer the baseline and must not be built, run or quoted as current
behavior. Keep it read-only as history: do not edit, delete, rename or move any file in it.

**R09 - Edit boundaries.** Edit only inside the active `Build 0003` tree plus the two editable documents. Treat
everything else on Windows as read-only.

**R10 - No invented evidence.** Read files from disk. Never invent line numbers, sizes, hashes, timestamps,
output, or measurements. If a tool or source is unavailable, say so and state the consequence.

**R10A - Machine roles.** Windows writes code. Linux builds and researches. Research material lives in
`/home/user/ps2_research/` on the Linux PC, together with the read-only Windows baseline trees
(`Build 0002 - (READ ONLY)`, `Build 0001 - (READ ONLY)`): read anything there, write nothing there. Project
source is never edited on Linux; the Windows tree is authoritative and is the only place a fix is written. After
any build, the two trees must be compared and must be identical except for generated files.

**R36 - One documentation set.** Project documentation is exactly the three files named in section 1 plus the
root `BUILD_NUMBER_POLICY.md`. Do not create guides, plans, checklists, status files, progress trackers,
session notes, audit reports, separate bug logs, or ad hoc summaries, whatever the extension. Put that content
in `PROJECT_MASTER.md`. Permitted non-documentation files: source, headers, Makefiles, build scripts, module
metadata, tests/fixtures, generated build outputs (when R07 allows), runtime data (EEPROM images, RAW streams),
and the runtime text deliverables defined in R31/R34.

## 6. Engineering workflow

Work in short evidence-based cycles. No arbitrary pass counts, confidence scores, or repeated whole-tree
reviews.

1. State the intended behavior and which R-rule it serves.
2. Read the exact code and dependencies involved. For EEPROM work, prefer the local PS2SDK source as primary
   evidence.
3. Make the smallest additive change.
4. Re-read the changed code and inspect adjacent call sites, types, bounds, error paths and build integration.
5. Verify with permitted means. Before the build gate lifts: static inspection, diff/grep, hashing, source
   review, the host-side `verify_eeprom.py` self-test.
6. Record the result, evidence, uncertainty and next step in `PROJECT_MASTER.md`, using the defect format in
   its section 6.

Before requesting a build: re-read every changed file, check the requirements of this document against the
implementation, diff against the baseline tree where relevant, check bounds/signed loops/buffers/format
strings/return codes/imports/load order/output paths, and record PASS/FAIL/NOT VERIFIED with evidence. One
unresolved Critical or Major defect means the audit is not a PASS.

## 7. EEPROM protocol and PIO requirements

**R11 - PIO constants.** CS `0x80`, SK `0x40`, DI `0x20`, DO `0x10`, `DIR_RUN=0xE1`; sample DO with `0x10`.
Verify against local SDK headers before relying on them.

**R12 - Save and restore PIO state.** Read the runtime values of `SPD_PIO_DIR` and `SPD_PIO_DATA` before
acquisition. Route every write through `wr_spd_pio_dir()` / `wr_spd_pio_data()`. On every exit path: deassert
CS, restore, read back, verify, record.

**R13 - Transaction framing.** Before each independent READ: CS, SK and DI low, wait the CS-low interval, raise
CS, then send the command. Every independent transaction needs a real CS pulse. A continuous stream holds CS
for the whole stream.

**R14 - Command format.** MSB first, DI stable before the SK rising edge. x16: `1 10 A5..A0`, 9 bits, address 0
= `110000000`. x8: `1 10 A6..A0`, 10 bits, address 0 = `1100000000`.

**R15 - Dummy bit and data.** Exactly one dummy zero before data, sampled with SK high, then SK low before the
first data bit, matching the SDK. No extra dummy clock, and no dummy between sequential words. Data MSB first:
16 bits for x16, 8 bits for x8.

**R16 - Dual-phase sample.** `ee_clock_bit(d)`: `DATA=CS|SK`, wait `d`, sample DO as S1; then `DATA=CS`, wait
`d`, sample DO as S0. S1 is primary. Store both for every bit. Never average, vote, smooth or substitute. A
mismatch triggers timing/interference analysis, not a hardware diagnosis.

**R17 - Delays.** `d = 1, 2, 10, 50, 200` DelayThread ticks on IOP. Requested delay is not measured period.
Record timer source, elapsed time, clock edges, effective bit period and accuracy limits.

**R18 - Interrupts.** Never suspend interrupts for a whole acquisition or for more than 100 ms.

**R19 - Serialization.** Identify every reader and writer of `SPD_PIO_DIR` and `SPD_PIO_DATA`. No other
diagnostic may run during the suite. If concurrent access cannot be excluded, report a blocker; do not claim
serialization.

**R20 - Interference accounting.** Per run, record the longest gap between consecutive PIO writes and the count
of clock phases longer than 2x the median. Print
`EEPROM MODULE REGISTER WRITES: SPD_PIO_DIR=<n> SPD_PIO_DATA=<m> OTHER=<n>` with `OTHER=0` required for the
EEPROM module. Never claim zero system-wide writes.

## 8. Fixed acquisition plan (P1-P7)

Each test runs once, in order, no hidden retries. Record failures where they occur.

**R21 - P1:** continuous x16 stream, `d=1`, address 0, one READ, one dummy zero, 3072 data clocks, CS held, DI
low after the command. Store raw S1/S0 before decoding.

**R22 - P2:** same mechanics at `d=2` and `d=10`.

**R23 - P3:** the preserved Build 0002 independent-address engine at `d=10`, fresh transaction per address.
Pass A `00..3F` ascending, B descending, C ascending. Do not change decoding, bit order, address
construction or mechanics. The x16 candidate image is Pass A only; never vote or combine passes.

**R24 - P4:** the P3 reader once over `00..3F` at `d=50` and once at `d=200`. Compare with P3 Pass A. No
retries.

**R25 - P5:** call `SpdGetEthernetID()` through the existing mechanism, no extra module or driver change.
Compare its four cached words with P3 `00..03`. Stock function exposes four words, not 64. Note that DEV9
caches these words at driver init, so P5 cannot observe a write made later in the same boot; the report must
say so.

**R26 - P6:** order tests `0,1,2,3`; `3,2,1,0`; `1,2,3,0`; `0,1,0,1`; plus four address-zero repeats. Compare
with P3.

**R27 - P7:** x8 test at `d=10`, command `1 10 A6..A0`, addresses `00..7F`, 8 data bits MSB first, fresh CS per
address, three passes (ascending, descending, ascending). Store raw samples and the 128-byte x8 candidate
separately. On an x16-wired part this probe is expected to disagree; that is a capability finding and must
never invalidate the 16-bit image or abort the suite.

## 9. Raw data, comparison, export, verifier

**R28 - Stream laps and comparisons.** Split each P1/P2 stream into laps A/B/C of 64 words. Report `WRAP:
OBSERVED` only if laps repeat as expected. For every comparison print exact differing addresses and values.
Never synthesize a consensus image.

**R29 - Raw stream files.** Per stream: 3072 S1 bits then 3072 S0 bits, MSB-first packed, 384 bytes each, 768
bytes total. Names use the build ID: `EEPROM_<BUILD_ID>_0001_STREAM_D1.RAW`, `..._D2.RAW`, `..._D10.RAW`.

**R30 - Candidate image.** x16 image = P3 Pass A words `00..3F`, ascending, little-endian, 128 bytes
(`1234 -> 34 12`). Never derive it from historical samples.

**R31 - Export names and validation.** With `XXXX` = the embedded build ID:
`EEPROM_XXXX_0001.BIN` when the checks pass, otherwise `EEPROM_XXXX_0001_UNVALIDATED.BIN`; x8 separately as
`EEPROM_XXXX_0001_X8.BIN` or `_X8_UNVALIDATED.BIN`; text report `EEPROM_XXXX_0001.TXT` containing the 64 words
as 8x8, x8 results, MAC decode, checksum arithmetic, inferred word 0, serialization, SHA-256 and validation
status. The run report is `REPORT_XXXX.TXT`. The build ID must come from one place (the build header); no
hard-coded literal.

**R32 - Safe export.** Use the existing `mass0:/` path. After each file: close, reopen, read back, verify size,
compare every byte, compute SHA-256 over the read-back bytes, print `READBACK OK` or `READBACK FAIL`. Never
overwrite. On failure print the 128 bytes as 8 lines of 16 and `FILE EXPORT: FAILED`.

**R33 - Host verifier.** `verify_eeprom.py`: Python standard library only, read-only, no network. Usage
`verify_eeprom.py IMAGE.BIN [IMAGE_B.BIN]`, exactly 128 bytes. Print w0..w3 for both word orders, 16-bit
`sum(w0..w2)`, MATCH/MISMATCH, MAC from the low byte of each word first, inferred word 0
`(w3-w1-w2)&0xFFFF` when mismatched, SHA-256, and the count of words 4..63 equal to `FFFF`. Exit 0 success,
1 error, 2 bad usage.

## 10. v1.0.0 (build 0003) requirements

**R37 - General repair path (word 0 only).** The repair module must stop assuming the words of one specific
adapter. New behavior:

1. Read words `0..3` and derive the value word 0 must hold: `required0 = (w3 - w1 - w2) & 0xFFFF`, the
   inverse of the driver's integrity check.
2. Refuse, writing nothing, unless all of these hold: words 1..3 are not `FFFF` and not `0000` (a blank or
   dead chip cannot be repaired by inference); the derived `required0` is consistent with them by
   construction; word 0 is either already `required0` (nothing to do, `writes=0`) or differs from it.
3. Report the derived value, the current value, the resulting MAC and the resulting checksum before writing.
4. Require the operator to request repair mode for that run. The default remains read-only (R04).
5. Write only word 0: `EWEN`, write `required0`, `EWDS`, with the CS/SK termination rule (SK low, hold, then CS
   low). Read back and verify. Never touch words 1..3 or any other cell.
6. Handle the failure paths truthfully: write refused by the chip, read-back mismatch, or a change to words
   1..3 -> report the failure and the observed values; never report success.
7. The module must still be honest when nothing was written: `writes=0 ewen=0 ewds=0`.

**R38 - Verification mode (read-only).** A fast path that answers one question on a healthy adapter: does the
stored image satisfy the driver? Requirements: `CHECKSUM GATE: PASSED` when `sum(w0..w2) == w3`, with no
reconstruction, no EWEN, no write and `writes=0`; the effective MAC printed; a single-line verdict on screen and
a short block in the report. When the gate fails, it must print the same diagnosis the repair path derives,
without writing. This is the acceptance report for any repaired unit.

**R39 - Report accuracy.** Every line must state what was actually measured, on what, and in which state:

1. Label every EEPROM image block with when it was taken and whether it is pre- or post-repair, so two images
   in one report cannot be confused. SHA-256 values must sit next to the state they describe.
2. No line may claim a read-only run when the run wrote, and no line may claim a write when none happened.
   Use the module's own counters.
3. Build identifiers in report *text* come from the build header, not hard-coded strings (`Build 0001 read-only
   dump` was such a carry-over literal). Output *file names* are the exception and are frozen by R40.
4. Where no measurement was made, print `NOT MEASURED` and why. Do not print a zero that reads as a
   measurement. Do not print module state as device state.
5. Distinguish an expected capability finding (P7 x8 on an x16 part) from a failure.

**R40 - Output file names are frozen (operator decision, 2026-12-01).** Every file the tool writes keeps the
`0001` literals it has always used: `REPORT_0001.TXT`, `EEPROM_0001_0001.BIN`, `EEPROM_0001_0001_X8.BIN`,
`EEPROM_0001_0001.TXT`, `EEPROM_0001_0001_STREAM_D1/D2/D10.RAW`, `SCREEN_0001.TXT`. They are **not** build
identifiers and must not be derived from the build number; changing them would break the operator's archive and
copy-aside workflow. Do not "fix" them.

The operator wipes the contents of `F:\PS2_NETWORK_DOCTOR` before every run, so the folder always contains only
the files produced by the most recent run. That is why fixed names are safe: there is never a previous run's file
to overwrite.

**R41 - Write capability is a build-time property (operator decision, 2026-12-01).** The default artifact must be
structurally incapable of programming an EEPROM cell:

1. `tools/build.sh` compiles the write module with `P2ND_EEW_REPAIR=0` unless `--repair` is passed. With 0, the
   EWEN/EWDS/WRITE command functions are not compiled into `ee_write.irx` at all; a verify-only artifact contains
   no program sequence.
2. The EE side passes the mode as a suffix character on the module argument (`'r'` verify, `'w'` repair), derived
   from the same build flag. An unknown or missing suffix means verify.
3. The gate is checked after the value guards and before the write-enable pin is touched. A refused write reports
   `rc = P2ND_EEW_ERR_GATE`, `w0_action = 4` and a `gate_reason`; it must never be reported as a repair or as a
   failure.
4. The manifest records `repair_enabled` and `build_mode`; the banner and the report state the mode. A repair
   artifact is produced only for a unit that needs one and is never shipped as the default.
5. Acceptance for a verify artifact: `0` occurrences of any write-path identifier in the preprocessed module, and
   `writes=0 ewen=0 ewds=0` on hardware.

## 11. Report and acceptance criteria

**R34 - Runtime report** `REPORT_XXXX.TXT`, generated by a real run, must include: build timestamp, version,
source fingerprint, SDK identity, compiler, build exit status; IRX list, module IDs and return codes; P1-P7
outcomes and timing; all Build 0002 sections marked PRESENT/MISSING; regression comparison
(`SAME`/`DIFFERENT`/`NOT COMPARABLE`); wake and HDD sequences with return codes; binary size and hash;
export/read-back and verifier output; files added and modified. Tag analytical lines. Give separate verdicts:
`FEATURE PRESERVATION`, `READ REPEATABILITY`, `SEQUENTIAL READ CAPABILITY`, `ORGANIZATION VALIDATION`,
`DUMP COMPLETENESS`, `BINARY INTEGRITY`, `READ-ONLY COMPLIANCE` (or, for a repair run, `REPAIR COMPLIANCE`).
Never one generic `VALIDATED`.

**R35 - Final response to the operator** must state: source fingerprint; build result; modules used; which
features were preserved and ran; serialization status; stream and lap agreement; x8 result and what it
established; whether all bytes were exported and read back with their SHA-256; verifier result; every failed or
inconclusive check; wake/HDD results; files added or modified; and the exact opcodes the run issued.

## 12. Completion definition

PS2 NETWORK DOCTOR v1.0.0 (build 0003) is complete when:

1. all Build 0002 functionality is preserved and runs;
2. the suite follows sections 7-9;
3. R37, R38 and R39 are implemented and verified on hardware where available;
4. all Critical and Major defects are fixed and verified;
5. the focused pre-build audit is PASS;
6. the build succeeds and outputs are verified;
7. unperformed tests are marked NOT RUN / UNKNOWN;
8. report, export and read-back evidence are truthful and complete.

Optimize for correct code, a reproducible build and measured results - not for document volume.
