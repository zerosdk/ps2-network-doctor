# PS2 NETWORK DOCTOR v1.0.0 (build 0003) - TECHNICAL FINDINGS RECORD

**Role:** how the hardware actually behaves, what was measured, why the repair is correct, and which mistakes
took time. Rules are in `PS2NTDC.md`. Live state is in `PROJECT_MASTER.md`.
**Agent permission:** editable, append-style. Findings and evidence only; no rules, no to-do lists, no status.
**Scope:** Build 0001, Build 0002 and Build 0003 findings, released as PS2 NETWORK DOCTOR v1.0.0 (build 0003), carried forward as established knowledge.
**Baseline:** `Build 0002 - (READ ONLY)`. **Reference:** `Build 0001 - (READ ONLY)`. Both are research/reference
material alongside `/home/user/ps2_research/`; read only, never build or run.

---

## 1. Result

The PS2 network adapter's 93C46 EEPROM contained one unprogrammed 16-bit cell: word 0 read `FF00` where its own
checksum requires `0400`. Every later word was correct and the remaining 60 words were cleanly erased. That made
the stored MAC `00:FF:1F:71:9B:41`, failed the stock driver's integrity check (`smap` `rc=-5`), and blocked all
network use. Programming word 0 to `0400` produced MAC `00:04:1F:71:9B:41`; the stock driver now starts with
`rc=0`, and the adapter has since been used online and to install games to the internal HDD over the network.

## 2. The device

- **Adapter:** Sony SCPH-10281 with a 93C46-family serial EEPROM behind the DEV9/SPEED interface.
- **Organization:** 64 words x 16 bits. The part is wired x16 on this adapter.
- **Access:** bit-banged through two DEV9 PIO registers, `SPD_PIO_DIR` and `SPD_PIO_DATA`.
  CS `0x80`, SK `0x40`, DI `0x20`, DO `0x10`; DO is sampled with mask `0x10`; `DIR_RUN = 0xE1`.
- **x16 READ command:** `1 10 A5..A0`, 9 bits, MSB first. Address 0 is `110000000`.
- **x8 READ command:** `1 10 A6..A0`, 10 bits. Address 0 is `1100000000`.
- **Data:** one dummy zero before the first bit, then MSB-first data, 16 bits per word (x16) or 8 (x8).
- **Write commands:** EWEN `10011`, WRITE `101`, ERASE `111`, EWDS `10000`, each followed by the 6-bit address.
  A self-timed cycle starts on the falling edge of **CS with SK already low**.
- **Sampling:** each bit is sampled twice by design - S1 with SK high, S0 with SK low - and both are stored. S1
  is primary; disagreement means timing or interference, never a hardware verdict.
- **Cache:** DEV9 caches the first words at driver init, so `SpdGetEthernetID()` cannot observe a write made
  later in the same boot.

## 3. The fault

The driver's integrity rule is `sum(eeprom_data[0..2]) == eeprom_data[3]`, evaluated in `smap.c`
`smap_init()`; a mismatch returns `-5`.

Before repair:

```
w0=FF00  w1=711F  w2=419B  w3=B6BA
sum(w0..w2) = FF00 + 711F + 419B = B1BA   (16-bit)
stored w3                            B6BA
                                   ------
                             diff    0500   -> MISMATCH, smap rc = -5
```

Inverting the rule gives the value word 0 must hold: `B6BA - 711F - 419B = 0400`.

The MAC is assembled from the words little-endian, low byte first:
`00:FF:1F:71:9B:41` before, `00:04:1F:71:9B:41` after. The repaired value is an OUI that belongs to Sony; the
broken value is not a real allocation.

Why the cell is `FF00` and not `0000`: an erased 93C46 reads all ones. Programming clears bits. A low byte of
`00` with a high byte of `FF` means the low byte was programmed and the high byte was never touched - the
`04` byte was never written. That is a manufacturing/write-defect signature, not wear and not electrical damage:
the other 63 words are intact and the cell accepts a write.

## 4. Evidence chain

Three independent read paths agree word for word on the same content:

| Path | Mechanism | Result |
|---|---|---|
| P1/P2 streams | continuous x16, one READ, 3072 clocks, laps A/B/C | laps agree, delay-independent (identical hashes at d=1, 2, 10) |
| P3 | original independent-address engine, fresh transaction per address, three passes | passes A, B, C agree; image comes from Pass A only |
| P6 | address-order permutations and repeats | agree with P3 |
| P5 | `SpdGetEthernetID()` cached words | agrees with P3 for the state at driver init |

Hashes before repair: 16-bit image `a48ff2e7...332d`; full dump `86d2288e...6953`; RAW streams
`4C4D874C...EF78` (D1, D2, D10 identical). After repair: image `9982284d...b23c9`, word 0 `0400`, words 4..63
`FFFF` 60 of 60. `verify_eeprom.py` reproduced the checksum verdict and the MAC on the host without trusting the
console report.

## 5. What was ruled out

- **The adapter is not broken.** With the correct MAC reconstructed in RAM and the EEPROM untouched, frames left
  the wire (`TX-OCTETS=640`, exactly 10 x 64 bytes), the switch forwarded them, and two hosts replied by name.
- **Not the console.** A second console behaved identically with the same adapter.
- **Not the cable, link or PHY.** Link came up at 100 Mbit; the LED stays lit; `PHY RESETS BY DRIVER: 0` after the
  MDIO fix.
- **Not the timing of the dump.** Three delays produced byte-identical streams.
- **Not interference.** The EEPROM module performs all its own PIO writes (`OTHER=0`), and no resident module or
  ISR touches the PIO registers.

## 6. The repair

Sequence, in order, with the guards that make it safe:

1. Read words `0..3` and confirm the neighbours are the expected non-blank, consistent values. Refuse otherwise.
2. Confirm word 0 is `FF00` (or already correct). Refuse on any other value.
3. Print the derived value, resulting MAC and resulting checksum **before** writing.
4. `EWEN`, WRITE `0400` to address 0, `EWDS`.
5. Read back, re-verify the sum, re-read words 1..3 and confirm they are unchanged.

Register-level rule for every effect command (BUG-011): finish with SK low, hold ~50 us, then drop CS. Two edges
in one register write do not reliably start the self-timed cycle.

Scope: word 0 only. `ERAL`/`WRAL` are never implemented, and no other address is reachable. A change to words
1..3 returns an error and is reported as a failure.

Measured on hardware: `writes=1 ewen=1 ewds=1 reads=9`, 47 ms, word 0 `FF00 -> 0400`, sum `B6BA` = stored
`B6BA`. The earlier write-capability probe on word 63 (`writes=2 erases=1`, 92 ms) proved the machinery first,
on a cell that held nothing, and was then removed from the module.

## 7. Verification of the repair

Four independent confirmations:

1. **All read paths** (P3 A/B/C, P4 at d=50 and d=200, P6 permutations, exported image) show `0400`. P5 showed
   `FF00` on the boot in which the repair was written, because DEV9 caches the EEPROM words at driver init, before
   the write; the report labels it `P5 DEV9 SpdGetEthernetID() CACHED READ`. After a cold reboot DEV9 caches `0400`,
   so P5 reads `0400` as well - a P5/others disagreement is a same-boot cache artifact, not a second reading.
2. **The stock driver accepts it.** `CHECKSUM GATE: PASSED` on a later boot, with no reconstruction.
3. **The exported image is correct:** `00 04 1F 71 9B 41 BA B6` + 120 x `FF`, sha256 `9982284d...b23c9`.
4. **Real use works:** PS2 online logins (DNAS/OBSrev) with *Need for Speed Underground 2* and *Resident Evil
   Outbreak* 1 and 2, and `HDLGameInstaller v0.821` + `HDLGManClient` installing games to the internal HDD over
   the network.

## 8. Defects found on the way, and the lesson from each

| Defect | What it was | Lesson |
|---|---|---|
| D1 | P7 x8 probe returned `-7` on an x16 part and aborted a suite that had already collected good data | a capability probe is not a transport test; never abort acquisition on an expected disagreement |
| D2 | the EE side returned before `memcpy` on `rc != 0`, writing every file from a zeroed struct | a failure code must never discard acquired evidence; status and data are separate outputs |
| D3 | `p5_dev9_word` declared `u32[4]` but filled via `(u16*)`, producing a false mismatch | match the declared type to the API's element size |
| D4 | host-sized struct implied a 4,768-byte overflow | measure ABI with the real cross compilers; ps2sdk `u32` is `unsigned long` |
| BUG-008 | unsigned descending loops in `eeprom_dump.c` | `>= 0` on an unsigned counter never terminates correctly |
| BUG-009 | source tree lost the frame decoder while the ELF still had it | fingerprints and manifests are the recovery tool; back up between runs |
| BUG-010 | `build.sh` guard rejected its own generated files | guard order matters: clean after staging |
| BUG-011 | EWEN/WRITE/ERASE dropped CS and SK together | the 93C46 needs CS falling with SK low |
| BUG-012 | four report lines that misstated facts | a false "read-only" line in a report that wrote is worse than a missing line |
| - | `body[20480]` truncated the report and returned `-3` | size the report buffer against the largest report and guard the write |
| - | probe MDIO read stole the driver's completion poll, driver reset the PHY, router LED blinked | whoever owns the hardware owns it exclusively; poll the driver's cached state |
| - | probe writes reverted the live driver's station address | same rule; a diagnostic must be read-only against a running driver |

### 8.1 Build 0003 audit, before any Build 0003 code was written (2026-12-01)

The tree that repaired this adapter was written by another agent, so it was read line by line before being built on.
The repair machinery itself held up: the 93C46 sequence (EWEN -> WRITE -> wait -> verify -> EWDS, with SK lowered
before CS to start the cycle), the `0xFFFFFFFF` "no read completed" sentinel, the idempotent already-repaired path, the
`w3 - w1 - w2` reconstruction, the probe's read-only mode when SMAP owns the EMAC, and the 64-byte frame capture were
all correct.

Three real defects were found and fixed, all of them in what the run *says* rather than in what it *does*:

1. **The report lied about its own build.** It was headed `EEPROM DUMP BUILD 0001` and the EEPROM `.TXT` opened with
   `EEPROM_0001_0001 Build 0001 read-only dump`, in every build since 0001. Worse, the report contains **two EEPROM
   images** - the probe's snapshot taken *before* the repair and the dump taken *after* it - and nothing said which
   was which. A reader saw `FF00` in one block and `0400` in the other and had no way to tell that both were correct.
   They are now titled "BEFORE THE REPAIR STAGE" and "AFTER THE REPAIR STAGE", each states where its bytes came
   from, and the build ID is read from the build header. (BUG-014)
2. **An over-long report produced no report at all.** On overflow `save_report()` returned `-3` and the whole run was
   discarded - which is exactly how "report saving is broken" looked the first time it happened. It now fills the
   buffer, replaces the tail with `REPORT TRUNCATED: N bytes needed, M written` (96 bytes reserved, so the marker
   cannot itself be lost) and warns on screen. A truncated report that says so beats no report. (BUG-015)
3. **The MAC simulation would invent an address on a blank chip.** Any checksum mismatch was reconstructed, including
   an erased part where words 1..3 are all `FFFF`: the arithmetic happily produced a word 0 and the driver started
   with a MAC no hardware owns. Blank parts are now refused, matching the deadly all-zero case that was already
   refused. (BUG-017)

Two things were deliberately **not** fixed and are recorded as open, because neither is a silent change:

- The output **file names** still say `EEPROM_0001_0001.*` and `SCREEN_0001.TXT`. Renaming them touches the operator's
  copy-aside workflow and every archive on disk, so it needs a decision (BUG-016, W3).
- The writer still refuses any adapter whose words 1..3 are not `711F 419B B6BA`. That is not a bug in a build that
  knows one board - it is the safety boundary - and W2/R37 is the authorised work that replaces it with a derived
  value (BUG-018).

### 8.2 The environment was proven before it was trusted

The cleaned Linux host was rebuilt with the untouched tree at ID `0002` first. Result: source fingerprint
`d142e0b9...` identical, ELF size identical, and **exactly 9 bytes different - all inside the embedded timestamp**.
That is the difference between "my change broke it" and "the machine broke it", answered before either happened.

## 9. Techniques worth reusing

- **Prove a lost tree is exact:** recompute the source fingerprint the way `build.sh` does and compare with the
  surviving manifest; then diff the rebuilt ELF against the surviving one. A true reconstruction differs only in
  the embedded build timestamp (6 bytes for Build 0002).
- **Model the part before writing to it:** a 93C46 state machine written from the datasheet, run against the real
  driver code, showed the CS/SK violation and rejected writes before any hardware was touched.
- **Instrument the layer that can answer the question:** FIFO occupancy cannot prove traffic; the driver's own
  counters and the ring can. Each layer of the receive path now reports its own number.
- **Separate "what the driver believes" from "what the probe measured":** two labelled report blocks, so a
  disagreement is visible instead of hidden.
- **Two-phase sampling (S1/S0)** turns an unexplained mismatch into a timing observation.
- **A rehearsal build beats a rehearsal story.** When a code path cannot be reached on the hardware you own
  (Fix is gated behind `READY FOR REPAIR`; the only adapter here is healthy), compile a build that feeds the stage
  a synthetic snapshot and keep it verify-only, so the path can be walked end to end with the write locked out.
  The banner goes in the transcript so the stage log carries the caveat with the evidence.

## 10. Open questions and rough edges

- **HDD probe reports `-19` / `NOT DETECTED` on a drive that works.** Recorded as BUG-013; not yet scoped.
- **One report can carry two EEPROM images** (pre-repair snapshot and post-repair dump). They are now titled
  "BEFORE THE REPAIR STAGE" / "AFTER THE REPAIR STAGE" with their provenance (BUG-014 fixed); what is still missing
  is a SHA-256 printed next to each image state, which is the remaining W3/R39 item.
- **Output file names are frozen with `0001`** (`REPORT_0001.TXT`, `EEPROM_0001_0001.BIN`). Operator decision
  2026-12-01: they are not build identifiers and are never to be changed; the folder on `F:` is wiped before each
  run, so fixed names never collide. BUG-016 is closed, and R40 records the rule.
- **P7 x8 disagreement** is expected on an x16 part and must stay classified as a capability finding.
- **Register `0x6C`** remains unverified: it climbs with no traffic and must never be read as received octets.
- **`EMAC LAST-SA`** is the reliable proof that a frame reached the wire; keep it in the report.

### 10.1 The write gate (2026-12-01)

The operator's condition for another hardware run was absolute: a run must be provably incapable of rewriting word 0
while the adapter holds a correct value. The answer was not "the guards are good enough" - it was to remove the ability
to write from the artifact that gets run.

**How it works.** `tools/build.sh` compiles the write module with `P2ND_EEW_REPAIR=0` unless `--repair` is passed.
At 0, `ee_end_cmd`, `ee_cmd_ewen`, `ee_cmd_ewds`, `ee_cmd_write_word` and `verify_word` are excluded by `#if`, so the
verify artifact's IOP module contains no program sequence at all. The EE side passes `'r'` on the module argument
token (`"%08x%c"` - one token, because the loader does not split arguments on spaces; the Build 0002 probe bug was
exactly that assumption). A repair artifact passes `'w'`, and even then the gate is checked after the value guards and
before the write-enable pin is touched.

**Why this shape.** A runtime flag can be wrong: a corrupted argument, a stray default, a mistake in a guard. Code that
is not compiled cannot run. Belt and braces are not paranoia here - the cost of a wrong write is the adapter's identity.

**Proof it works, not just that it compiles.** The preprocessed translation unit contains 0 occurrences of any
write-path identifier at `P2ND_EEW_REPAIR=0` and 12 at `=1`. The compiled module is 3,097 B in verify mode and 4,505 B
in repair mode: the 1,408-byte difference is the removed program path. The manifest and the report both carry the mode,
so a report can never be read as evidence of a write that the artifact could not perform.

**What the tool still does on a damaged adapter.** It reads, it diagnoses, and it says what a repair would have to be:
"WRITE REQUIRED BUT REFUSED - this artifact is verify-only", with the current word, the required value and the sums.
A verify artifact that cannot repair is not useless; it is the instrument that decides whether a repair build is
needed.

### 10.2 Deriving the repair instead of remembering it (W2)

The Build 0002 repair worked because someone knew the right number: word 0 must be `0400`. That knowledge does not
travel to another adapter. W2 replaces the memory with the equation the stock driver actually enforces:

```
sum(w0, w1, w2) == w3      =>      required0 = (w3 - w1 - w2) & 0xFFFF
```

Word 0 is the only free variable. Words 1..3 are identity, and nothing about them is recoverable by arithmetic - which
is exactly why the tool derives word 0 and refuses to invent anything else.

Three refusals make the general path safe:

1. **No identity** (`w1 = w2 = w3 = FFFF` or `0000`): a blank or dead chip, not a damaged MAC. Deriving a value from
   nothing would fabricate a MAC, so nothing is written.
2. **Not reachable by programming**: a 93C46 program cycle only clears bits. If `(w0 & required0) != required0`, a bit
   would have to go 0 -> 1, which needs an erase this module does not implement. Refused, with both values printed.
3. **Already consistent**: `w0 == required0` means the driver's rule is satisfied, whatever the identity words are.
   Nothing is written. This is why any adapter with a good word 0 now passes, not just the one this project started
   with.

The guard that used to compare words 1..3 against `711F 419B B6BA` is gone from the write decision; they are still read
and logged as the neighbour witness, compared against themselves before and after a write.

### 10.3 What the write path proves before it touches a cell (2026-12-04)

The first code in this project that can change an EEPROM cell now ships in the default artifact. The engineering
question is not "is it tested" but "what exactly is proven, and by what".

**Three gates, in order, and each one can refuse alone.**

1. **The verdict.** Fix is selectable only when the engine returns `READY_FOR_REPAIR`: identity words present and
   non-blank, three passes in agreement, dump gate passed, the derived target reachable by clearing bits, and the
   resulting station address unicast. Health, unreadable, blank identity, needs-erase and multicast all leave the
   card greyed out; there is no path around the verdict.
2. **The consent.** The plan is shown as a sentence, not a symbol: `EWEN`, `WRITE 0400 TO WORD 0`, `EWDS`, the current
   value, the new value and the MAC that results. `X` proceeds, `TRIANGLE` cancels. A cancel does not consume the
   card, so the operator can reconsider; an executed repair does.
3. **The re-read.** The module is handed the four words the operator saw and re-reads the chip before writing. If
   anything differs - including a chip someone else already repaired - it returns `P2ND_EEW_ERR_PLAN_STALE` and
   changes nothing. The plan is a token to be checked, never a licence to write.

**Success is never inferred from the write.** After programming, the stage re-reads word 0 and re-computes the
checksum. `REPAIRED AND VERIFIED` is printed only from that fresh read. `WROTE BUT READBACK FAILED` and
`REFUSED BEFORE WRITING` exist as separate outcomes precisely so a failed write cannot wear the same words as a
successful one.

**What the 93C46 model does and does not prove.** The model is not an emulator: it is a C file that pretends to be
the wires into the chip, watching the bit stream for framing, EWEN-before-write, CS falling with SK already low,
`stored &= data`, ERASE/EWDS, and reading back through the unmodified read path. It proves the *software* matches the
datasheet. It cannot prove a weak cell, a marginal timing on real silicon, or a chip that is not a 93C46. So the
model's verdict is "our bit pattern is right"; only a damaged unit can say "the cell accepted it".

**The verify-only artifact is proven unable to write.** `verify_gate_test.c` asks a `P2ND_EEW_REPAIR=0` module to
repair a genuine `FF00` fault and asserts `rc == -13`, zero EWEN frames, zero program cycles, nothing latched. That
turns "we didn't ship the write code" from a claim about the build into an executed test.

**Three harness defects were the most useful result of all.** On first run, three of the nine model cases failed -
and all three were wrong tests, not wrong module: a weak cell injected into the read path (which made the module
refuse a stale plan instead of committing), EWEN frames built 11 bits long instead of 13, and a termination detector
that sampled SK *after* the register write and so could never have caught the original CS/SK bug. Fixing them is the
reason to trust the green run: a suite that has never failed is a suite nobody has checked.

**Run 19 closed the gate, not the write.** On hardware (artifact `b3e5564c`, `build_mode: REPAIR`) the chain printed
`write path: OPEN (this build)`, `word 0 action: not attempted (Check is read-only)`, `neighbours: not evaluated`,
`HEALTHY`, Fix greyed out, `writes: 0 cycles, ewen=0 ewds=0`, and the image hash `9982284d...b23c9` - unchanged. That
is the whole claim a healthy adapter can support: the write capability exists in the artifact, and the gates hold it
shut. Two defects it exposed were in the report, not the logic: BUG-049 (the dump section still claimed "after the
word-0 repair of this boot" on a boot where nothing was repaired) and BUG-050 (the checksum hypothesis printed
`0x4 -> 0x04` on a chip already reading `0x04`). Both are the BUG-044 class - sentences that assert an action rather
than describe a measurement - and both are fixed in `c3ca17a1`.

**What is still unproven:** a real program cycle on a real cell, driven by this UI, through the consent gate. The
model says our bit pattern matches the datasheet; only a `FF00` chip can say the cell accepted it.

### 10.4 The build flag that was hiding the product (2026-12-04)

The release artifact was one `#if` away from being a demo. `check_tick()` read:

    #if defined(P2ND_UI_PREVIEW)
        ui_term_printf("  diagnostics: not compiled into this preview");
    #else
        rc = p2nd_pipeline_run();
    #endif

and `tools/build.sh --ui-preview` defines exactly that macro. So the "real" build would have drawn a shell, run no
diagnostics, produced no report, and refused every repair for want of a snapshot - while every unit test, every host
simulation and every source review passed, because none of them execute the Check card.

The guard was correct when it was written: it existed to keep a shell-only preview from touching the adapter. It
became a lie the moment Phase 4 moved the real pipeline behind that card, and nothing failed to announce it. The fix
is its removal; the lesson is the same one BUG-059 and BUG-063 taught - a conditional that suppresses work leaves no
trace when it fires. **A build mode that changes behaviour must be visible in the artifact, not only in the source**,
which is why the manifest now records `build_mode` and the binary is grepped for the pipeline's own strings
before it ships.

### 10.5 The fingerprint that could not be reproduced (2026-12-04)

`FINGERPRINT` hashed every `*.c/*.h/*.s/Makefile*` under `src` and `iop`, minus the generated `*_irx.c` and
`p2nd_build_info.h`. It did **not** exclude `iop/*/obj/`, and make leaves `obj/build-imports.c` behind between
builds. So the same source tree hashed differently depending on whether a previous build had run: the manifest of
`133f75f6` recorded `8c817ca0`, while the clean tree it was built from hashed `c79a3114`, and the reproduction gate
(memory: fingerprint `d142e0b9` for Build 0002) would have failed on identical source.

`! -path '*/obj/*'` is now part of both the Linux fingerprint and the Windows/Linux comparison. A fingerprint that
depends on build history cannot prove what built an artifact, which is the only thing it is for.

## 11. Timeline of runs

| Run | Artifact (sha256 prefix) | Outcome |
|---|---|---|
| Build 0001 dump runs | `D2110B8B` | first validated dump; word 0 `FF00`; MAC `00:FF:1F:71:9B:41` |
| 0002 Phase A run 1 | `958967BB` | SMAP reconstructed MAC, link up; instrument defects found |
| 0002 Phase A run 2 | `82DB4FAF` | SIF flag and counters corrected; still no frames |
| 0002 Phase A run 3 | `5FF02AE5` | MDIO reads removed while SMAP owns the PHY; LED stable |
| 0002 Phase A run 4 | `01431AE0` | frame decoder added; `ARP REPLY CONFIRMED` from two hosts |
| 0002 Step 0 | `306d35ff` | word 63 write, complement, erase, read-back all PASS |
| 0002 BUG-012 pass | `e91dfad8` | report text corrected |
| 0002 Step 1 draft | `2c231ddd` | word 0 and word 63 both written (`writes=2 erases=1`) |
| 0002 Step 1 final | `489e3809` | word 63 probe removed; `writes=1`; `FF00 -> 0400`; checksum MATCH |
| Real-world use | `489e3809` | online play and HDD installs over the network; adapter confirmed healthy |
| 0003 reproduction gate | == `489e3809` | fingerprint and size identical; 9 bytes differ, all in the build timestamp |
| 0003 audit fixes | `911062BA` | BUG-014/015/017 fixed; report labels, truncation marker, blank-chip refusal |
| 0003 write gate | `7C717876` | verify-only artifact: no EWEN/WRITE in the module; built, not yet run |
| 0003 verify run | `7C717876` | PASS: `writes=0 ewen=0 ewds=0`, gate CLOSED, word 0 `0400` MATCH, `smap rc=0`, ARP replies confirmed |
| 0003 W2 build | `8B6EB564` | derived `required0`; blank-identity and not-feasible refusals; still no write path in the module |
| 0003 W2 run | `8B6EB564` | derivation reproduced `0400 = B6BA - 711F - 419B`; `writes=0`; image byte-identical; `smap rc=0`; ARP confirmed |
| 0003 power-off build | `2C779CC1` | console power-off on exit via `poweroff.irx` + `libpoweroff` (wLaunchELF/OPL mechanism); wLaunchELF relaunch demoted to fallback |
| 0003 power-off run | `2C779CC1` | **FAILED**: froze at `poweroff: module already resident`; `SifSearchModuleByName` false positive skipped the load, `poweroffInit()` waited forever for an RPC server that did not exist |
| 0003 HDD + exit-gate build | `f2f32943` | power-off moved to the exit checkpoint and load-verified; search-based gating removed; BUG-013 fix (ATAD re-load after BDM, `ps2hdd` restarts on `HDIOC_STATUS`) |
| 0003 HDD run | `f2f32943` | **PASS**: no freeze, `HDD STACK CHECK: PRESENT`, 625,142,448 sectors in 1 attempt, console powered itself off, `writes=0`, `ARP REPLY CONFIRMED` |
| 0003 screen fix build | `a33a0a99` | terminal-style renderer: 74x36 safe area, scroll when full, wrap at column 74, log checkpoint on every scroll |
| 0003 screen run | `a33a0a99` | **PASS**: display scrolled as specified; the checkpoint flushed its own message into the log (defect found in the fix) |
| 0003 quiet-checkpoint build | `70a772e3` | checkpoint runs with `p2nd_scr_quiet` so it cannot quote itself into the log |
| 0003 quiet-checkpoint run | `70a772e3` | **PASS**: clean transcript; HDD `PRESENT`, `writes=0`, `VALIDATED`, `ARP REPLY CONFIRMED`, power-off. Build 0003's workitems all proven on hardware |
| 0003 UI preview build 1 | `4a0f6c7f` | first Wire View shell; drew correctly, transcript ran together (BUG-024), no pad response (BUG-025) |
| 0003 UI preview build 2 | `6e59de02` | **FAILED**: launcher's OPL frame left on screen, no shell (BUG-026) |
| 0003 UI preview run 3 | `62c04960` | screen correct again; telemetry `PAD st=5 rd=0 raw=FFFF` = `EXECCMD` (the FINDCTP1 reading was wrong), zero reads (BUG-027) |
| 0003 UI preview build 4 | `adbd5f1e` | `padSetMainMode` restored; still no input (handshake ignored `padGetReqState`) |
| 0003 UI preview build 5 | `c66d4b60` | handshake waits on `padGetReqState`; Check bar counts real steps. **Froze at 2/5**: modules loaded twice in one boot (BUG-030) |
| 0003 UI preview build 6 | `048857cb` | pad handshake replaced with wLaunchELF's proven sequence. **Controller worked (run 6)**; Check bar stuck at 2/5 because `running` was never set (BUG-032), Exit did nothing |
| 0003 UI preview build 7 | `8242c430` | **run 7: shell worked end to end** - five steps, `Check: DONE`, Inspect/Diagnose stubs, Exit message. Bar already full at start and reused by Inspect/Diagnose (BUG-033) |
| 0003 UI preview build 8 | `747fd001` | run 8: bar still full at start - the loop was unpaced (`gsKit_sync_flip` does not wait for vblank), so the fill was over in milliseconds (BUG-034). Inspect/Diagnose stopped touching the bar; Exit powered off |
| 0003 UI preview build 9 | `9e06f599` | **run 9: bar fills visibly**, no other stage touches it. Cards could still be re-run (BUG-035) |
| 0003 UI preview build 10 | `c510575c` | run 10: one-shot gating confirmed, bar correct. Phase 2 closed |
| 0003 Phase 4 build 11 | `6e1aa2f8` | run 11: shell is the entry point and Check runs the real pipeline - verified on hardware (report, HDD, EEPROM read-only, all files). Two defects found: BUG-036 pad off/on, BUG-037 chunked transcript |
| 0003 Phase 4 build 12 | `827222e8` | run 12: Phase 4 CLOSED - pipeline before pad (no controller cycling), transcript streams per line, ARP REPLY CONFIRMED, EEPROM untouched. Phase 5 next |
| **Phase 5 - fact model then Inspect** | proved `dd9307fb` (runs 13-15) | run 13 exposed BUG-038 (passes compared by slot) and BUG-039 (mid-token wrap); both fixed, run 14 said `agree=YES` and exposed BUG-040 (ARP verdict bounded by the 4-frame sample); fixed, run 15 said `CONFIRMED x3`. Screen and report agree line for line |
| **Phase 6 - Diagnose** | proved `ad6841ac` (run 17), hardened `648f79df` | verdict engine reads the snapshot only (HEALTHY / READY FOR REPAIR / DAMAGED / UNKNOWN); Diagnose printed `HEALTHY` and left Fix greyed out on a healthy adapter. Pre-Phase-7 audit closed BUG-041 (a partly blank identity could have been made checksum-consistent by arithmetic) and BUG-042 (the plan's station address is now validated as unicast). 14 synthetic images pass on the host; negative verdicts not yet seen on hardware |
| **Phase 7 - Fix** | built `b3e5564c` (2026-12-04), wording `c3ca17a1` | the write path ships in the one artifact, gated three ways: verdict `READY_FOR_REPAIR`, an explicit `X` on a screen showing the plan, and a fresh read that must still match the words the operator approved. Proven on the host against a 93C46 model - including the verify-only build refusing a genuine `FF00` repair with `rc=-13`, no EWEN and nothing latched. **Run 19 (hardware):** `write path: OPEN (this build)`, `word 0 action: not attempted (Check is read-only)`, `HEALTHY`, Fix greyed, `writes=0`, image `9982284d` unchanged. The gate is proven; the write itself still needs a damaged chip |

## 12. Glossary

- **P1-P7** - the fixed acquisition and comparison tests defined in `PS2NTDC.md` section 8.
- **S1 / S0** - the two samples of each EEPROM data bit, taken with SK high and SK low.
- **EWEN / EWDS** - write-enable and write-disable opcodes; required around a program or erase cycle.
- **Checksum word** - `w3` holds the 16-bit sum of `w0..w2`; the driver refuses the MAC if it differs.
- **Candidate image** - the 128-byte x16 image built from P3 Pass A only, low byte first.
- **Capability finding** - a probe that legitimately cannot succeed on this part (x8 on an x16 device), recorded
  as information rather than as a failure.
