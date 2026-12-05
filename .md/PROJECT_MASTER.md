# PS2 NETWORK DOCTOR v1.0.0 (build 0003) - PROJECT MASTER

**Document role:** live project memory - current state, environment, defects, decisions, findings, next action.
Editable.
**Agent permission:** editable; this file and `Breakthrough.md` are the only editable documents.
**Active build:** v1.0.0 (build 0003). Work starts here.
**Baseline (read-only):** `Build 0002 - (READ ONLY)` - the frozen build that repaired the adapter. Every
"preserve existing behavior" check is made against this tree.
**Frozen and read-only:** Build 0001 (first EEPROM dumper). **Retired:** Build 0034 (historical only).
**Binding specification:** `PS2NTDC.md` (read-only).
**Editable:** this file, and `Breakthrough.md`.
**Build gate:** LIFTED (operator, 2026-11-27). Build 0003 may be compiled and run.
**Last updated:** 2026-12-05.

Read this file at session start to learn what is true now, what is broken, and what to do next. Rules live in
`PS2NTDC.md`; mechanisms and evidence live in `Breakthrough.md`.

---

## 1. Project in one paragraph

PS2 Network Doctor is a PS2 homebrew diagnostic. It wakes the network adapter, probes the PHY/MDIO/EMAC, starts
ATA/HDD, dumps the adapter's 93C46 EEPROM over DEV9 PIO with a P1-P7 acquisition suite, exports images and a
report to USB, and launches `mc0:/BOOT/BOOT2.ELF` (wLaunchELF) when finished. Build 0002 added a repair path
that wrote one 16-bit word into that EEPROM and fixed a real, diagnosed fault on the primary adapter. **The
adapter is now fully working and verified on the internet.** Build 0003 continues from that frozen result.

## 2. Environment

### 2.1 Console and hardware

| Item | Value |
|---|---|
| Console | SCPH-50001, NTSC-U/C |
| System software | Browser 1.40, CD Player 2.00, PS Driver 1.11, DVD Player 3.02U |
| Network adapter | SCPH-10281, original Sony, serial 1276871 - the primary device under test |
| Internal HDD | Seagate ST3320620A, 320 GB, firmware 3.AAF, cable select, mounted through the adapter |
| OPL | v1.2.0-Beta-1968-1b8efe, `mc0:/BOOT/BOOT.ELF` |
| wLaunchELF | v4.43a (commit 8ba6236), `mc0:/BOOT/BOOT2.ELF` - auto-launched by the tool |
| USB output root | `mass0:/PS2_NETWORK_DOCTOR`, visible on Windows as `F:\PS2_NETWORK_DOCTOR` |

`F:` is **read-only for the agent in both directions**: never copy a file there under any circumstance. A run
overwrites `REPORT_0001.TXT`, so after every run the operator's folder must be copied aside into
`Build 000X/runs/<date>_<topic>/` as the retained evidence.

### 2.2 Machines and paths

| Role | Machine | Path | Rules |
|---|---|---|---|
| Code writing (authoritative) | Windows | `C:\Users\user\Desktop\Dsk\NAP\PS2_Network_Doctor_Fresh\Build 0003\` | Every source edit happens here only |
| Build host | Arch Linux, `192.168.1.10`, user `user`, over SSH | `/home/user/PS2_Network_Doctor_Fresh/` | Build only; never edit project source here |
| Research host | same Linux PC | `/home/user/ps2_research/` | Every downloaded repo, SDK copy, datasheet and reference file goes here |
| Read-only references (Windows) | Windows | `...\Build 0002 - (READ ONLY)\`, `...\Build 0001 - (READ ONLY)\`, `...\Build 0034 - OLD (READ ONLY - RETIRED - DEFUNCT)\` | Part of the research/reference material alongside `ps2_research`. Read anything; never write, build or run |
| Local PS2SDK (installed, used by builds) | same Linux PC | `/home/user/ps2dev/ps2sdk` | Installed 2026-10-26 by `ps2dev-builder`. No version marker in the install; the compilers are GCC 15.2.0 |

All Linux work - reads, searches, hashes, builds, transfers - goes through SSH from the build workstation.
Never a shell on the media side.

The Linux build tree holds source only: on 2026-12-01 every manifest, staged artifact, object file, IRX, ELF and
stale document copy was removed from it, and all 47 files (25 `.c`/`.h` plus the Makefiles, `exports.tab`,
`imports.lst`, `LICENSE`, `README.md`, `ORIGIN.txt`, `verify_eeprom.py` and `tools/build.sh`) were verified
byte-identical to this Windows tree first. Each build copies the tree over, and the build products are removed again
after the artifact is transferred and verified.

### 2.3 Network facts observed on this LAN

`192.168.1.0/24`. Router `192.168.1.1` at `A0:B1:C2:D3:E4:F5`; a second host `192.168.1.254` at
`A0:B1:C2:D3:E4:F6`. Another LAN device `A0:B1:C2:D3:E4:F7` sends periodic 82-byte IPv4 broadcasts. Both hosts
answer ARP for the repaired adapter MAC `00:04:1F:71:9B:41`.

Every other-host identifier above is a placeholder. The subnet, the gateway, the second host and the broadcasting
device are anonymised to `192.168.1.x` and `A0:B1:C2:D3:E4:Fx`; the real LAN addresses are not published. Only the
adapter's own MAC is genuine, because it is the arithmetic the repair is built on (word 0 `0400` plus words 1-2
`711F 419B` produce exactly that address). The measurements, counts and report wording are unchanged.

## 3. Current state

### 3.1 Verified working

| Capability | Status | Evidence |
|---|---|---|
| EEPROM dump suite P1-P7, 16-bit image | WORKS | `validated=1`; three independent read paths agree word for word |
| USB export and read-back | WORKS | every file closed, reopened, byte-compared, SHA-256 printed |
| Report generation | WORKS | `REPORT_0001.TXT` written on every run |
| wLaunchELF auto-launch | WORKS | launches after export/read-back |
| SMAP MAC simulation (Phase A) | WORKS | reconstructed word 0 -> `rc=0`, link up, ARP replies decoded, `ARP REPLY CONFIRMED` |
| PHY reset elimination | WORKS | driver no longer resets the PHY; `PHY RESETS BY DRIVER: 0`; router LED stays lit |
| EEPROM write machinery | WORKS | proven on hardware by the retired word-63 probe (`306d35ff`); that probe has since been **removed**, so the shipped path can only ever program word 0 |
| Word 0 repair | DONE | `FF00` -> `0400`; checksum consistent; MAC `00:04:1F:71:9B:41` |
| Real internet use | CONFIRMED | see 3.2 |
| Write gate (build-time property) | VERIFIED ON HARDWARE | verify artifact `7C717876...` ran `writes=0 ewen=0 ewds=0`, `write path: CLOSED`, and its IOP module contains no EWEN/WRITE code; the shipped repair artifact `5823fd30` reports `write path: OPEN` and still writes nothing unless the verdict is `READY_FOR_REPAIR`, consent is given and the chip re-reads identically - see 6.5 |
| Repair path end to end | IMPLEMENTED, NEVER FIRED | label check (`p2nd_ref_check`), consent modal, re-read, `EWEN/WRITE/EWDS`, read-back, `RECEIPT_0001.TXT`; every element proven separately, the full path only against the 93C46 model - 11.2 is the acceptance test |
| UI shell (five cards) | VERIFIED ON HARDWARE | runs 20-23: Check runs the real pipeline, Inspect renders the facts, Diagnose returns the real verdict, Fix greys out on HEALTHY, Exit powers the console off |
| HDD probe report | **VERIFIED FIXED ON HARDWARE 2026-12-02** | `HDD STACK CHECK: PRESENT`, 625,142,448 sectors, one attempt - see BUG-013 and `runs/2026-12-02_hdd_poweroff_fix/` |

### 3.2 Phase C closure (2026-12-01)

After the repair, the operator logged into PS2 online (DNAS / OBSrev) with *Need for Speed Underground 2* and
*Resident Evil Outbreak* files 1 and 2, and installed games to the internal HDD over the network with
`HDLGameInstaller v0.821` + `HDLGManClient`. Both were previously impossible: the stock driver's checksum gate
returned `-5` and blocked every session. This is the acceptance proof that the stored cells now satisfy the
unmodified driver.

### 3.3 UI as shipped (terminal shell; supersedes the retired Wire View UI spec)

Five cards on a black screen, `1 Check  >  2 Inspect  >  3 Diagnose  >  4 Fix  >  5 Exit`, with the
diagnostic transcript in the panel below. Every card can always be highlighted with LEFT/RIGHT; X selects
only when the card is available.

- **One shot, one time.** Check, Inspect, Diagnose and Exit run once per power-on and then refuse a second
  entry. **Fix is the single exception** - once reached it stays available for the whole boot, so a refused
  or cancelled consent does not consume the repair opportunity.
- **Availability.** Check runs automatically at ELF load. Inspect after Check, Diagnose after Inspect, Exit
  after Check. **Fix only on `READY_FOR_REPAIR`**, greyed on HEALTHY, DAMAGED or UNKNOWN.
- **Consent modal.** `WARNING / Repair Now?` with `[ > YES ]  [ NO ]`. NO is highlighted by default, UP =
  YES, DOWN = NO, X confirms, TRIANGLE returns and keeps the plan. The dialog clips its own region and owns
  its z-order; text is drawn at terminal scale so box and console text are one size.
- **Endings are distinct.** `DONE`, `CANCELLED` (triangle / NO) and `REFUSED` (amber tag, nothing written)
  are never rendered as the same thing.
- **Terminal.** 70 columns, 28 rows, 1.10 line height, wrapping on word boundaries with a two-column indent
  for continuation, digests on their own line, newest line at the bottom; the scroll log goes to USB.
- **Pad.** `padInit -> padPortOpen -> padInfoMode -> padSetMainMode` on both ports, bounded waits (600 ms
  settle + 200 ms read per port), never a tight loop while a port is still negotiating.
- **Exit** powers the console off through `main.c`'s proven power path, not through a UI copy of it.

Retired spec requirements that are deliberately not implemented: SELECT hide/show of the transcript panel
(the panel is the product), LEFT/RIGHT as consent choices (the box is vertical YES/NO), and a
"shutting down" notice on the Exit card (the transcript line is what the operator sees).

## 4. Baseline and frozen artifacts

**Baseline for Build 0003: `Build 0002 - (READ ONLY)`.** Behavior preservation, regression comparison and every
"did this already exist" question are answered against that tree.

| Build | Artifact | Size | SHA-256 | Source fingerprint | Notes |
|---|---|---|---|---|---|
| v1.0.0 (public release) | `PS2_NETWORK_DOCTOR.elf` | 2,420,508 B | `f03adf1786542b0bef93fc7022105eb72e0868ee45b6c96ca67c61b8d8a4fb19` | `3781dc62b68b985234349ce40a4f93d62615c1483d0c5476d9e6aa3dd3946f0c` | public release: REPAIR build, banner `PS2 NETWORK DOCTOR v1.0.0 (build 0003)`, manifest `manifests/v1.0.0-build-0003.json` |
| 0002 (baseline) | `Build 0002 - (READ ONLY)/PS2_NETWORK_DOCTOR.elf` | 1,888,612 B | `489e3809cfe581af588d183164cad72f8fa1490c70f4975e29fc08ae3cf01331` | `d142e0b970f7642eff136cb411fd38902070c87fd61ea01b0ca179a0c19afa52` | manifest `manifests/vX.Y.Z-build-0002.json`, embedded ID `0002`, built `2026-11-30T13:52:01Z`. The artifact that repaired the adapter. Read-only. |
| 0001 | `Build 0001 - (READ ONLY)/PS2_NETWORK_DOCTOR.elf` | 1,840,624 B | `D2110B8B23A1C33B35E8FF10571C91F2C896460B10E554FCC0AF0993AF750307` | `a13e4f9883fc4897a902508cacdcbdc7c38179abed95938932645633f7031d91` | first EEPROM dumper, stock SMAP, no repair. Reference for the pre-repair state. Read-only. |
| 0003 (diagnostic, verified) | `Build 0003/PS2_NETWORK_DOCTOR.elf` (archived to `runs/2026-12-02_screen_log_clean/`) | 1,938,508 B | `70a772e3e12afd13e95b95d7440e235a5b269b8f78697a41873136f4b73fc307` | `ef992571...`-predecessor | manifest `manifests/v1.0.0-build-0003.json` (archived beside the ELF), embedded ID `0003`, built `2026-12-02T02:23:41Z`, `repair_enabled: 0` (`VERIFY`). **Verified on hardware 2026-12-02:** HDD stack, power-off, screen renderer and clean screen log all confirmed. Last diagnostic artifact of the linear design. |
| 0003 (rehearsal, shipped for the consent rehearsal) | `Build 0003/PS2_NETWORK_DOCTOR.elf` | 2,380,056 B | `696a121eeccf01bac5813d580f71b11cfdb3eedf713d237892befa0039ce73a5` | recomputed at release | manifest `manifests/v1.0.0-build-0003.json`, embedded ID `0003`, `build_mode: UI-REHEARSAL`, `rehearsal: 1`, `repair_enabled: 0`. Consent box 240 x 89.5, **static**: `WARNING`, `Repair Now?`, `YES`/`NO`, `X select   TRIANGLE back`, all at `UI_DLG_SCALE` 0.34. Carries BUG-051..BUG-063 plus the static-box decision. Box appearance and gate confirmed on hardware (`4b1076c9` run, `runs/` entry pending); gate proven at `61e334f7`/`8b5dff12`/`00225739`/`e668b321`. |
| 0003 (active, Phase 7 Fix - archived for the rehearsal) | `runs/2026-12-04_phase7_fix_c3ca17a1/PS2_NETWORK_DOCTOR.elf` | 2,361,316 B | `c3ca17a18f9368e6ed83b1d37c1a6d13965259147365db2450cb3a7babdc70fb` | `a086e931e9ac94dc3932ecf868de7366cb5ff1fb08e66c90725d9b5467a3eaf7` | manifest beside the ELF, embedded ID `0003`, `build_mode: REPAIR`, `repair_enabled: 1`. The artifact that can actually repair: BUG-046..050 fixed, write gated by verdict + consent + fresh re-read. Restore it over `Build 0003/PS2_NETWORK_DOCTOR.elf` when a real repair is wanted. |
| 0003 (Phase 7 gate run 19, superseded) | - | 2,360,928 B | `b3e5564cc5646ca4b2196b186f302576870aa14a51177af56132fa9b6d08b5ae` | `1cfff05cb2f7add7e5b2c596a3715e672d7024b2813d257209bc91db2e2659da` | `build_mode: REPAIR`, `repair_enabled: 1`. **Run 19 PASS:** `write path: OPEN (this build)`, `word 0 action: not attempted (Check is read-only)`, `HEALTHY`, Fix greyed, `writes=0`, image `9982284d`. Evidence: `runs/2026-12-04_phase7_gate/`. |
| 0003 (chain audit, superseded) | - | 2,351,952 B | `62b699003f3d86ffa6444592be66c9ecc8331718ed95d594a583f34cf85dfdc6` | see manifest | `build_mode: VERIFY`, `repair_enabled: 0`. BUG-043/044/045 fixed. Superseded by Phase 7. |
| 0003 (Phase 6 + audit guards, run 18) | - | 2,351,232 B | `651f05f850bc74841209ce95155b9713600480f015c9ac26bf11b993815c381f` | - | `HEALTHY`, Fix greyed, `writes=0`. Evidence: `runs/2026-12-04_phase6_audit_run/`. |
| 0003 (Phase 6, first audit pass) | - | 2,351,156 B | `648f79dfb502acbaaa78ba96560d83a26ee663d7393114ba2062067c6fe0f022` | - | superseded minutes later by the HEALTHY-path MAC check. |
| 0003 (Phase 6 proved, run 17) | `Build 0003/PS2_NETWORK_DOCTOR.elf` | 2,349,352 B | `ad6841aceae2c0fd13f25ffcf23618e219e37c38d1d17f3431f8bde9859496a8` | - | `verdict: HEALTHY`, Fix greyed out, `writes=0`. Evidence: `runs/2026-12-04_phase6_diagnose/`. |
| 0003 (run 16 artifact) | `Build 0003/PS2_NETWORK_DOCTOR.elf` | 2,340,268 B | `10fecb01ce2125d95c001c755b81f4edcf88a3edf9e9c5342f7a93af4437cdbc` | - | stage log proved; digest-wrap formatting fixed. Superseded before a hardware run. |
| 0003 (Phase 5 build 15, superseded) | `Build 0003/PS2_NETWORK_DOCTOR.elf` | 2,335,816 B | `dd9307fb866db1343f0a4087c3599ea3fe61f58f837b99aad0d4f68e80004060` | - | fixed BUG-040 (ARP tally counted every dropped frame); run 15 confirmed `CONFIRMED x3`. Evidence: `runs/2026-12-03_bug040_arp_tally/`. |
| 0003 (Phase 5 build 14, superseded) | `Build 0003/PS2_NETWORK_DOCTOR.elf` | 2,334,104 B | `6fa93ea6575a32d61026a969cf8adb5b63386a6ea51a1d5774157eb923157526` | - | fixed BUG-038/039; run 14 showed `agree=YES` and exposed BUG-040 (`arp: no reply captured`). Evidence: `runs/2026-12-03_phase5_agree_yes/`. |
| 0003 (Phase 5 build 13, superseded) | `Build 0003/PS2_NETWORK_DOCTOR.elf` | 2,330,588 B | `79caecd3188c0eaecf320a6bd048e8683f588e4fe8b92e81b881a76e5a59e1c3` | - | first Phase 5 artifact. Run 13 proved the summary and the report are the same bytes; exposed BUG-038 and BUG-039. Evidence: `runs/2026-12-03_phase5_inspect/`. |
| 0003 (superseded) | - | 1,893,804 B | `7c71787604299a64f8ccc2c58b54aecc6c83d315f0e6a865cd257d0bddebda5b` | `689d8b3b9d161a476fedf15f980e95ba834e1c511cc7f77cb754d645d6cf07a3` | write gate only; ran clean on hardware (`writes=0`), replaced by the W2 build |
| 0003 (superseded) | - | 1,889,512 B | `911062bab3623202d30531f50ed975d934a67b956feeb7c196e0cdfb7d422a35` | `71004350acd0f60dbb14a69c8d932cae7fd8b463282b6ab3e461eaa9b5bc8a4b` | audit fixes only: BUG-014 (report labels), BUG-015 (truncation marker), BUG-017 (blank-chip refusal). Never run. |
| 0034 (retired) | `Build 0034 - OLD (READ ONLY - RETIRED - DEFUNCT)` | - | - | - | Historical only. Not the baseline, not built, not run. |

Superseded Build 0002 artifacts, history only: `2c231ddd...` (two-stage module with the word-63 probe),
`e91dfad8...` (BUG-012 cosmetic pass), `306d35ff...` (Step 0), `01431AE0...` (frame decoder), `5FF02AE5...`
(MDIO read gating), `82DB4FAF...` (SIF flag fixes), `958967BB...` (first Phase A experiment).

Rules: exactly one `.elf` per build folder, always named `PS2_NETWORK_DOCTOR.elf`. Build number in the folder
name, the manifest and the banner - never in the file name. See `BUILD_NUMBER_POLICY.md`.

## 5. EEPROM state of the primary adapter

| Word | Before repair | After repair |
|---|---|---|
| w0 | `FF00` | `0400` |
| w1 | `711F` | `711F` |
| w2 | `419B` | `419B` |
| w3 | `B6BA` | `B6BA` |
| w4..w63 | `FFFF` (erased) | `FFFF` (erased) |

Checksum rule: `sum(w0..w2)` must equal stored `w3`. Before: `B1BA` vs `B6BA` -> MISMATCH. After: `B6BA` vs
`B6BA` -> MATCH. MAC is built from the low byte of each word first: `00:04:1F:71:9B:41` (valid Sony OUI) after
repair; `00:FF:1F:71:9B:41` before, which made the stock SMAP driver return `-5`.

Image hashes: pre-repair `EEPROM_0001_0001.BIN` sha256 `a48ff2e7...332d`; post-repair `9982284d...b23c9`.
Full 16-bit dump pre-repair: `86d2288e...6953`; raw streams `f9e3924e...9e5b` and the three STREAM files
`4C4D874C...EF78` (all identical, delay-independent).

## 6. Defect register

Format for a new entry: **ID, severity, status** (OPEN, IN PROGRESS, FIXED-UNVERIFIED, VERIFIED FIXED, NOT A BUG,
DEFERRED); **location**; **finding and impact**; **evidence**; **required action**; **resolution and
verification**. Assign the next unused `BUG-NNN`; never reuse an ID. Keep resolved entries.

### 6.1 Open defects

Only defects that are still unfixed. Everything else is closed and lives in 6.2 as history.

**BUG-022 - Medium - OPEN**

- **Found:** 2026-12-02 while adding the UI modules; no failure observed from it yet.
- **Location:** `src/main.c:368` `load_module()`, called from `init_filexio_base()` (line ~703) and the USB/BDM
  stack loader (line ~1094).
- **Symptom:** none reported. The defect is structural: the helper is a search-based residency check, which this
  project has already proven unreliable three times (memory: `SifSearchModuleByName` false positives for `bdm`,
  `atad`, `Poweroff_Handler`). A false positive here skips `SifExecModuleBuffer()` and returns `start_rc = 0`, so
  the caller believes the module loaded.
- **Why it is not an emergency:** both call sites verify the result immediately afterwards - `fileXioInit()` fails
  loudly if fileXio is really absent, and the USB stack's presence is proven by the stick mounting. The lie is
  caught downstream rather than swallowed, unlike the poweroff and ATAD cases.
- **Required action:** delete the search from `load_module()` and always call `SifExecModuleBuffer()`, branching on
  its return codes only. Treat `-200` (duplicate) as success, exactly as the HDD stage learned to do.

### 6.2 Resolved defects (history - do not repair again)

Do not reopen an entry without new evidence. An entry written as "awaiting run N" is historical: every
run after N passed, so the register below is closed unless an entry says otherwise.

#### 6.2.1 Summary register

One line per defect that has no detail block below. Defects with a detail block are indexed by their
headings in 6.2.2 and are not repeated here; register plus detail covers every closure.

| ID | Defect | Fix | Verified by |
|---|---|---|---|
| D1 | P7 x8 failure aborted the whole suite (`rc=-7`, screen `4294967289`) | record the capability finding, never abort | `validated=1` runs |
| D2 | EE discarded the IOP result when `rc != 0` (`memcpy` after the gate) | always copy, report `rc` separately | real data in all files |
| D3 | `p5_dev9_word` declared `u32[4]`, filled via `(u16*)` -> false P5/P3 mismatch | declared `u16[4]` | P5 matches P3 |
| D4 | host-sized struct suggested a 4,768-byte overflow | measured with the real cross compilers: 10,272 B on both | align assert passes |
| BUG-008 | unsigned descending loops in `eeprom_dump.c` | signed `int` counters | source review |
| BUG-009 | Phase A frame decoder lost from the tree while the ELF still had it | restored from a run snapshot; fingerprint matched the manifest | rebuild differs only in the build timestamp |
| BUG-010 | `build.sh` rule-33 guard aborted every second build | delete generated `src/*_irx.c` and `p2nd_build_info.h` after staging | consecutive builds pass |
| BUG-011 | EWEN/WRITE/ERASE terminated by dropping CS and SK in one write | `ee_end_cmd()`: SK low, 50 us hold, then CS low | Step 0 hardware run PASS |
| BUG-012 | four report presentation defects (false "read-only" line, lap `AGREE` printed as `1`, `UNKNOWN STATUS` for a skipped test, placeholder literals) | reworded, `lap_text()`/`diff_word()`, `SKIPPED` case, computed variant | strings verified in the ELF |
| BUG-014 | the report and the EEPROM `.TXT` were headed `BUILD 0001`, and the two EEPROM images (probe snapshot taken *before* the repair, dump taken *after*) were unlabelled, so a reader could not tell which image showed `FF00` and which showed `0400` | headers now derive from `P2ND_BUILD_ID`; the blocks are titled "BEFORE THE REPAIR STAGE" and "AFTER THE REPAIR STAGE" and each says where its bytes came from | strings verified in the 0003 ELF; the `BUILD 0001` strings are absent |
| BUG-015 | on report overflow `save_report()` returned `-3` and the entire run produced **no report file** - the historical "report saving is broken" symptom | the buffer is filled, the tail is replaced by an explicit `REPORT TRUNCATED: N bytes needed, M written` marker (96 bytes reserved so the marker cannot itself be lost) and a screen warning is printed | builds and links; `REPORT TRUNCATED` present in the 0003 ELF |
| BUG-017 | the SMAP MAC simulation reconstructed word 0 for **any** checksum mismatch, including an erased part (words 1..3 = `FFFF`), which fabricated a MAC the hardware does not own | refuse when words 1..3 are all `FFFF` (blank) before reconstructing; the all-zero case was already refused | logic reviewed; `words 1..3 are blank` present in the 0003 ELF |
| BUG-051 | the Repair Plan screen printed the station address with each word's bytes swapped (`04:00:71:1F:41:9B` for `00:04:1F:71:9B:41`) - the one line the operator is asked to consent to | print low byte then high byte per word, matching `p2nd_verdict.c`'s `plan_mac` | found by reading the consent path before rehearsing it; fixed in `1a74c4b1` |
| BUG-052 | after a refused consent the panel said the plan "stays available until this console is switched off", which the one-shot rule forbids, and the stage summary said `Fix: DONE` as if a repair had happened | the one-shot rule no longer covers Fix: a declined plan is kept and the card returns to selectable (see BUG-053); the summary prints `Fix: CANCELLED (nothing written)` | found with BUG-051; fixed in `a1273ca7` |
| BUG-053 | Fix was consumed by *showing* the question - `start_stage()` set `used[FIX]` before any answer existed - so one mis-pressed TRIANGLE (or an accidental X) cost a power cycle and a full re-run of Check, punishing exactly the operator who was being careful | Fix is exempt from the one-shot rule: it stays selectable for the whole power-on, a decline returns the card to `IDLE`, and only a repair the read-back verified retires it (`fix_ok`). The write itself is still one-shot by construction - word 0 then equals its target, so the module short-circuits | **run-verified 2026-12-04**: `STAGES_0001.TXT` in `runs/2026-12-04_consent_dialog_broken/` contains two `STAGE: Fix` sections in one power-on, each ending `Fix: CANCELLED (nothing written)` |
| BUG-054 | the consent question was four lines of terminal text (`X = REPAIR NOW  TRIANGLE = CANCEL`), invisible if the terminal panel was hidden and easy to miss over a scrolling log | a modal dialog is drawn over the frame: `WARNING: Repair Now?`, the plan's word/station lines, two buttons (`YES - repair word 0` / `NO - return, nothing written`), a bright selection bar moved with LEFT/RIGHT, and the keys printed on the box. Selection defaults to **NO**, so silence can never mean yes | `a1273ca7`; on hardware the box appeared, TRIANGLE and X-on-NO both worked |
| BUG-055 | the dialog's rectangles were drawn at z 20..23 while every text primitive is drawn at z 8, so the box covered its own contents: the operator saw an empty frame, no title, no labels, and no way to tell which button was highlighted | dialog furniture moved to z 4..6 (above the cards at 2..3, below text at 8) with the rule written where the constants are defined; the highlighted button also gets a 2 px cyan border, a cyan underline and a `>` marker so the selection reads without any text at all. Selection changes and the initial default are now logged to the transcript (`dialog: YES highlighted`), so a future report can prove whether the d-pad reached the box | `6c9336aa`; not yet seen on hardware |
| BUG-056 | the consent buttons stack vertically (YES above NO) but the selection could only be moved with LEFT/RIGHT, so the one axis the operator naturally reaches for did nothing | UP/DOWN now move the highlight and are the only keys that do: LEFT/RIGHT are swallowed while the box is up, so neither the answer nor the card row behind the modal can move on the wrong axis. The box prints `UP/DOWN choose` and the startup help names both axes | `1935e1c3` found the axis problem; `61e334f7` removes the LEFT/RIGHT alias. Selection changes are logged (`dialog: YES highlighted`), which proved on hardware that the d-pad reaches the box |
| BUG-057 | BUG-055's fix put the dialog furniture at z 4..6, *under* every text primitive (z 8), so the box could not cover anything: the terminal transcript, the card labels and the status line all drew straight through the question, and the box's own lines collided with them. Caught from a photograph of the screen, not from the log | the layering is now a stated scale - panel furniture 2..3, ordinary text 8, modal furniture 20..22, modal text 24 - and `ui_gfx.c` gained `ui_text_lz()`/`ui_text_cz()` so a call site chooses its layer. The dialog draws all of its own text at 24, one layer above its own fill | `61e334f7`; not yet seen on hardware |
| BUG-058 | when the consent question was answered YES on the rehearsal build, the stage finished as `< Fix: DONE` with a green card - the refusal that followed (`NOT WRITTEN - this artifact has no write path`) was recorded, but the summary and the card both read like a completed repair | a refusal is now its own card state (`UI_STATE_REFUSED`, amber, tag `REFUSED`), preserved by `finish_stage` instead of being overwritten with `DONE`, and the stage summary prints `< Fix: REFUSED (nothing written)`. Third outcome beside DONE and CANCELLED, so no path can render a refusal as success | `d8613c0e`; the `DONE` rendering was observed on hardware in `runs/2026-12-04_consent_gate_yes/` |
| BUG-059 | `PH_WAIT_MODE` had `else if (dead) if (next_port()!=0) return -1; else DelayThread(...)` - the trailing `else` bound to the inner `if`, so a pad still negotiating (FINDCTP1/EXECCMD) fell through with **no delay at all**: a hot spin that never advanced | braces added so the three cases are distinct and the negotiating case sleeps 10 ms per tick. Found by reading the compiler's dangling-else warning instead of ignoring it | `8b5dff12`; no behaviour change on the proven path (the working state takes the first branch) |
| BUG-060 | the consent box reserved four body rows and drew **nothing** in them - a blank band between the title and the buttons on the photograph. `fix_begin()` filled `dlg_line[]` and set `n_lines = 4` but never assigned `dlg.line[]`, which stayed NULL, so the loop skipped every row while the layout still reserved their height | `dlg.line[i]` is now pointed at `dlg_line[i]` (unused slots cleared to NULL), the box narrowed to 300 x ~107, both buttons reduced to 110 x 11 and **centred** (labels now bare `YES` / `NO`, glyph centred on its cell), the highlight marker moved into the left margin, and the key hint shortened to `X select   TRIANGLE return` and placed inside the box under the buttons | `00225739`; the blank band is visible in `runs/2026-12-04_consent_box_320/` |
| BUG-061 | the consent box drew its title at 0.32, body at 0.24 and the key hint at 0.20 while the terminal behind it draws at `UI_TERM_SCALE` 0.34 - so the one screen the operator must read before consenting was the least legible text on the display | every dialog string now uses `UI_DLG_SCALE` (0.34, the terminal scale); strings shortened to = 22 characters so they fit at that size, box narrowed 300 -> 240 and height grown 107 -> 128 to hold the larger glyphs (13-unit buttons) | `e668b321` |
| BUG-062 | `HDD MODULES: ... ps2hdd start=0 ... present=0 formatted=0` sits directly under `HDD STACK CHECK: PRESENT` / `HDD APA FORMATTED: YES` - because `present`/`formatted` were **return codes** (0 = ok), not flags. The line read as the exact opposite of the truth it was confirming | printed as `start_rc` / `present_rc` / `formatted_rc` with an explicit `(rc 0 = ok)`; the unused `hdd_id` local removed with it | `696a121e` |
| BUG-063 | `p2nd_stage_log()` guarded on `!detected_root` - the address of a `char[24]`, which is always non-NULL, so the guard could never fire and a run with no stick would build a path from an empty root | guards on `!detected_root[0]`; `-Waddress` is now silent, which is how it was found | `696a121e` |
| BUG-064 | power-off existed **twice**: the proven `p2nd_power_setup/off` in `main.c` (stop USB mass, close PFS, DEV9 off, bounded) was dead code in the UI build, while `ui_preview.c` had its own that only called `poweroffShutdown()`. The UI path is the one that ran, and it was the one with less cleanup | the duplicate is deleted; Exit calls `p2nd_power_setup()` then `p2nd_power_off()` from `main.c`, and prints `POWER OFF DID NOT TAKE EFFECT` only if that returns | `c66354ba`; cleanup now runs on every Exit |
| BUG-065 | `check_tick()` guarded the real pipeline with `#if defined(P2ND_UI_PREVIEW)`, and `build.sh --ui-preview` defines exactly that macro - so the "real" build would have drawn a shell, run **no diagnostics**, produced no report, and refused every repair for want of a snapshot, while every unit test and host simulation passed because none of them execute the Check card. The guard was right when written (a shell-only preview must not touch the adapter) and became a lie when Phase 4 moved the pipeline behind that card | guard removed: Check runs `p2nd_pipeline_run()` unconditionally. The shipped ELF is now grepped for the pipeline's own strings (`ARP REPLY CONFIRMED`, `EEPROM WRITE TEST`) and for `not compiled into this preview` before publication, so a build mode that changes behaviour is visible in the artifact, not only in the source | `c66354ba`; recorded in `Breakthrough.md` 10.4 |
| BUG-066 | report section headed `EEPROM SNAPSHOT: BEFORE THE REPAIR STAGE (probe read)`, with prose claiming the image came "before the word-0 repair of this boot" and that "the comparison is the next EEPROM block, which is read after repair". Check is read-only: no write module is loaded and no program sequence exists during it | retitled `EEPROM SNAPSHOT (probe read, taken during Check)` with "nothing here claims a write did or did not happen". Same class as BUG-049 - the dump heading was fixed, this one was not | found in run 19, fixed and **verified on hardware in run 20** (`2ff68b2f`) |
| BUG-067 | Check's screen line printed `formatted=0` - a **return code** where a flag belongs, directly under `status=0 (present)`, so it read "not formatted" while Inspect and the report both said `formatted=YES` | prints `formatted=YES/NO/UNKNOWN` from `formatted_rc == 0`; the report keeps the raw codes with `(rc 0 = ok)` | fixed and **verified on hardware in run 20**: `formatted=YES sectors=625142448` |
| DECISION 2026-12-04 | consent box content is **static**: `WARNING` / `Repair Now?` / `YES` / `NO` / `X select   TRIANGLE back`, and nothing else. Operator's reasoning: the plan (word 0, target, words 1-3, checksum, resulting MAC) is already printed once in the transcript behind the box, so repeating it inside the box only adds moving parts to the one screen that must never be ambiguous. The box asks a question; the panel carries the evidence | static box, no plan repetition | `4b1076c9`; box 240 x 89.5 at `UI_DLG_SCALE` 0.34 |

#### 6.2.2 Full detail (ascending BUG number)

**BUG-013 - Major - VERIFIED FIXED ON HARDWARE 2026-12-02**

- **Verification run:** cold boot, artifact `f2f32943...`: `HDD STACK CHECK: PRESENT`,
  `HDD APA FORMATTED: YES`, `HDD SECTORS: 625142448`, and the module line
  `atad table=29/0 (loaded before BDM, imports resolved); ps2hdd id=39 start=0 attempts=1 waited=0s
  status=0 present=0 formatted=0 sectors=625142448`. Evidence: `runs/2026-12-02_hdd_poweroff_fix/`.
- **Note on the first fix attempt:** removing `ps2atad`/`ps2hdd` from the startup table hung the console at
  `bdm resident id=128; attempting bundled start...`. The table order is load-bearing; the fault is fixed by
  post-processing, never by reordering. See constraint list.

- **Location:** `src/main.c`, `init_iop_and_modules()` module table, plus the messages in
  `init_atad_driver()` / `probe_hdd_stack()`.
- **Symptom:** `HDD: status=-19 (no response)`, `HDD stack: NOT DETECTED` on a drive proven healthy
  (`HDLGameInstaller v0.821` installed games to it over the network on 2026-12-01).
- **Actual cause (confirmed in source, not a resident-module problem):** the module table in
  `init_iop_and_modules()` listed `ps2atad` and `ps2hdd` and loaded both during startup. Consequences:
  1. `ps2atad` (our bundled retryable one) was started by the table *before* the 1 s spin-up wait in
     `init_atad_driver()`, so that wait did nothing;
  2. `ps2hdd` was started by the table with **no arguments**, so the `-o 4 -n 20` retry configuration was
     never applied;
  3. by the time `init_atad_driver()` and `probe_hdd_stack()` ran, both modules were already resident, so the
     "already resident; preserving" branches fired, the retry loop never executed, and the report described a
     28 KB-per-item module condition as `NOT DETECTED`.
  The drive latched a failed IDENTIFY while it was still spinning and nothing ever retried it.
- **Fix applied:** `ps2atad` and `ps2hdd` removed from the startup module table. They are now started only at
  the HDD stage - `init_atad_driver()` waits 1 s, checks for a resident ATAD, then loads the bundled retryable
  ATAD; `probe_hdd_stack()` starts `ps2hdd` itself with `-o 4 -n 20` and retries up to 4 times with 2 s gaps.
  The resident branches are kept as guards (never unload a running driver) with corrected wording.
- **Artifact:** `Build 0003/PS2_NETWORK_DOCTOR.elf`, 1,938,508 B,
  `70a772e3e12afd13e95b95d7440e235a5b269b8f78697a41873136f4b73fc307`, build `2026-12-02T02:23:41Z`.
- **Run 2026-12-02 (cold boot, ELF `70a772e3...`): SUCCESS, screen log clean, all workitems green.**
  HDD `PRESENT`/625,142,448 sectors one attempt, `writes=0`, `VALIDATION GATE: VALIDATED (failures=0)`,
  image `979e06b1...`, `CHECKSUM GATE: PASSED`, `LINK: UP (0x48)`,
  `ARP REPLY CONFIRMED: 192.168.1.1 at A0:B1:C2:D3:E4:F5`, all eight files written and read back verified,
  console powered off. Evidence: `runs/2026-12-02_screen_log_clean/`.
- **Known cosmetic defects still in the text (W3 material, none affects a verdict):**
  1. `PHY: no valid ID response` and `LINK: unknown (no PHY responded)` in the probe block, while the SMAP block
     correctly says `LINK: UP` - the probe deliberately does not touch MDIO when SMAP owns the PHY, so these
     should read "not probed", not a measurement of zero.
  2. `bdm start id=33 rc=0` in the boot table but `bdm id=43 start=1` in the USB block, printed as
     "module returned nonzero status" although USB works: `bdm`'s start returns 1 by design when the second
     initialisation is refused.
  3. `ps2hdd start id=-200 rc=0` in the boot table: loadcore refused the duplicate (the HDD stage had already
     started it), which reads like a failure but is the expected second-attempt response.
- **One defect found in that run, fixed here:** every scroll checkpoint also wrote its own
  `SCREEN LOG SAVED: ...` line into the log, which then fed the next scroll, so the screen log carried repeated
  flush chatter. The checkpoint now runs with `p2nd_scr_quiet` set, so a checkpoint cannot quote itself; the
  deliberate end-of-run flush still prints once.
- **Run 2026-12-02 (cold boot, ELF `f2f32943...` = everything except the screen fix): SUCCESS, full run, console powered itself off.**
  - `HDD STACK CHECK: PRESENT`, `HDD APA FORMATTED: YES`, `HDD SECTORS: 625142448` (320 GB ST3320620A).
  - `HDD MODULES: atad table=29/0 (loaded before BDM, imports resolved); ps2hdd id=39 start=0 attempts=1
    waited=0s status=0 present=0 formatted=0 sectors=625142448` - **BUG-013 is fixed**: the HDD was found on the
    first attempt, with no retry needed. ATAD's `bdm_*` imports did resolve in the table on this build, so the
    post-BDM retry stayed unused (it remains as the safety net for the case where they do not).
  - The freeze was purely the power-off defect: with `poweroffInit()` limited to a verified module load and
    moved to the exit checkpoint, the run completed and shut the console down after
    `EXIT: shutting down the console...`.
  - Read-only held: `writes=0 ewen=0 ewds=0`, word 0 = `0400`, checksum `B6BA` = stored, image
    `9982284dee1e0a155676e6addc0233a7fe70aa8f35dcba1572c11954c83b23c9` (identical to every post-repair run),
    `VALIDATION GATE: VALIDATED`.
  - Network: `SMAP rc=0`, `CHECKSUM GATE: PASSED`, `LINK: UP (mode 0x48)`,
    `ARP REPLY CONFIRMED: 192.168.1.1 at A0:B1:C2:D3:E4:F5`.
  - Evidence: `runs/2026-12-02_hdd_poweroff_fix/` (report, screen log, EEPROM exports).
- **Third attempt froze at startup (2026-12-02):** `poweroff: module already resident`, no files.
  `p2nd_power_setup()` skips the module load when `SifSearchModuleByName("Poweroff_Handler") >= 0`; the
  search returned a false positive, so `poweroffInit()` ran with no RPC server behind it and blocked forever
  in `while (sceSifBindRpc(&cd0, PWROFF_IRX, 0) < 0 ...) nopdelay();`
  (`ee/rpc/poweroff/src/poweroff.c`). It was also called from `init_iop_and_modules()`, i.e. before any
  diagnostic work, so one bad return value cost the whole run.
- **Fix shipped:** the power-off service is started at the exit checkpoint, after the report and dump files are
  on the stick; the module is loaded unconditionally (no search-based skip) and `poweroffInit()` runs only
  when the load reported success. Additionally, every remaining `SifSearchModuleByName()` decision was removed
  from the module table and detail strings, because that call also produced the earlier false
  `bdm resident id=128` and the equally false `atad resident id=128` that hid the HDD fault.
- **Second attempt (2026-12-02, REJECTED - it hung):** removing `ps2atad`/`ps2hdd` from the startup table
  caused the console to hang at `bdm resident id=128; attempting bundled start...`, with no report written.
  The module table order is therefore load-bearing and is restored byte-for-byte to the order that ran
  cleanly; ATAD and ps2hdd stay in the table and the HDD stage fixes the consequences afterwards.
- **Corrected design (shipped):** the table is unchanged; the HDD stage then (a) waits 1 s, (b) re-loads ATAD
  after BDM is resident, because this ATAD is built with `ATA_ENABLE_BDM` and cannot resolve its `bdm_*`
  imports when it starts before BDM, (c) restarts `ps2hdd` up to six times with 3+4+4+4+4 s gaps and treats
  `HDIOC_STATUS` as the authority on whether the stack came up. The old "already resident; preserving"
  shortcuts - the actual reason a failing stack was never retried - are gone.
- **Spin-up budget (operator measurement, 2026-12-02):** on this console wLaunchELF's HDD Manager needs about
  10 s from a cold boot before it can show the drive's contents.
- **Correction to an earlier assumption:** `-o 4 -n 20` are NOT retry settings. In `iop/hdd/apa/src/hdd.c`,
  `-o` sets the maximum number of open APAFILEs and `-n` sets the APA cache buffer count. The retries come from
  starting `ps2hdd` again, which re-probes because our ATAD latches its probe only on success.
- **Acceptance:** `HDD: status=0 (present), formatted=..., sectors=... after N attempt(s)` and
  `HDD stack: PRESENT`. If it still reads `-19`, the retry budget is the knob, not the module order.

**BUG-016 - CLOSED BY OPERATOR DECISION (2026-12-01) - the names are not a defect**

- **Location:** `src/main.c` output file names: `EEPROM_0001_0001.BIN`, `EEPROM_0001_0001_X8.BIN`,
  `EEPROM_0001_0001.TXT`, `EEPROM_0001_0001_STREAM_D1/D2/D10.RAW`, `SCREEN_0001.TXT`.
- **What it was recorded as:** the `0001` literals looked like a build identifier left over from Build 0001.
- **Operator decision:** the names are **frozen exactly as they are** and must keep `0001` for the foreseeable
  future. Every file the tool generates always carries `0001`; the names are never to be changed. The operator
  wipes `F:\PS2_NETWORK_DOCTOR` before every run, so the folder holds only the current run's files and fixed
  names are safe by construction.

**BUG-018 - CLOSED 2026-12-02 (superseded by W2, verified on hardware)**

- **Location:** `iop/ee_write/ee_write.c`, `run_test()` guard block (historical).
- **Finding (as it stood in Build 0002):** the writer only proceeded when words 1..3 read exactly
  `711F 419B B6BA` and word 0 was either `FF00` (known damage) or `0400` (already repaired). Every other adapter
  was refused with `P2ND_EEW_ERR_W0_GUARD`. That was the correct behaviour for a build that knew exactly one board,
  but it made the tool board-specific.
- **Resolution:** W2 replaced the memorised values with `required0 = (w3 - w1 - w2) & 0xFFFF`, added
  `P2ND_EEW_ERR_NO_IDENTITY` for a blank/dead identity and `P2ND_EEW_ERR_NOT_FEASIBLE` for a target that needs a
  bit set, and prints the derivation in the report. Verified on hardware 2026-12-01 (`runs/2026-12-01_w2_derived_target/`)
  and again 2026-12-02: `word 3 - 1 - 2 : 0400 <- what word 0 must be`, `writes=0`.

**BUG-019 - Minor - FIXED 2026-12-05 (remainder closed by BUG-069, verified in run 22)**

- **Location:** `src/main.c`, probe block rendering (`PHY RESPONDERS`, `PHY MODEL`, `LINK`), from
  `p2nd_probe_shm_t`.
- **Symptom:** when SMAP owns the PHY/MDIO interface the probe deliberately does not touch MDIO, but the report
  prints `PHY: no valid ID response`, `PHY RESPONDERS: 0` and `LINK: unknown (no PHY responded)` - zeros that read
  as a measurement. Two lines later the SMAP block prints `LINK: UP (mode 0x48)`, so the report contradicts itself.
- **Cause:** the "not probed" path leaves the counters zeroed instead of marking them unmeasured.
- **Required action:** print `NOT PROBED (SMAP owns the PHY/MDIO interface)` for the two PHY lines and
  `LINK: see SMAP MAC SIMULATION` for the link line whenever the probe ran in SMAP-owned mode, exactly as
  `PACKET I/O` already does. No verdict depends on it; this is wording only.
- **Partial fix, verified in run 21 (`8cd583fa`, 2026-12-05):** `PHY RESPONDERS`, `PHY MODEL`, `LINK` and
  `PACKET I/O` now say `NOT PROBED` / `NOT MEASURED`. What remains is the raw `PHY0:` row and a
  cross-reference pointing the wrong way - tracked as BUG-069.

**BUG-020 - Minor - VERIFIED FIXED ON HARDWARE 2026-12-05 (run 23)**

- **Location:** `src/main.c`, USB BDM stack start (`Starting USB BDM stack...`).
- **Symptom:** `bdm id=43 start=1` followed by `module returned nonzero status`, immediately before
  `USB: volume mass0:/` and a fully successful report/dump write. Reads like a failure that did not happen.
- **Cause:** `bdm` returns start status 1 by design when its second initialisation is refused because it is
  already running from the module table.
- **Required action:** treat `start=1` from an already-loaded `bdm` as `ALREADY RUNNING (expected)`, not
  `nonzero status`. Only a negative start value should print as a failure.
- **Observed in runs 19-22 (`8cd583fa`, `15fe163d`):** `SCREEN_0001.TXT:65-66` and the matching stage lines
  print `bdm id=42 start=1` then `module returned nonzero status`, immediately before `USB: volume mass0:/`.
  The phrase came from `init_usb_stack()` (`if (id < 0 || start_rc != 0)`) and was unaffected by the
  `EARLY PROBE DRV` wording fix.
- **Fixed 2026-12-05 (`5823fd30`, build 0003 REPAIR, 2,420,516 B, fingerprint `dfc3acfd`, sim.sh all pass):**
  `init_usb_stack()` now branches three ways - `id < 0` prints `FAILED to load`, `start_rc < 0` prints
  `start FAILED`, `start_rc > 0` prints `(already running, expected)`. The blanket `module returned nonzero
  status` line is gone. The report's `USB MODULES:` line appends
  `(start=1 on a resident module = already running)` when any module answered with a positive start, so the
  raw `bdm:42/1` datum stops reading as a defect in the report too.
- **Verified in run 23 (`5823fd30`, `runs/2026-12-05_run23_5823fd30/`):** screen/stage print
  `bdm id=42 start=1 (already running, expected)` and nothing else; report line 31 reads
  `MODULES: iomanX:510/0 fileXio:510/0 usbd:510/0 bdm:42/1 bdmfs_fatfs:1638400/0 usbmass_bd:1638400/0
  (start=1 on a resident module = already running)`. The phrase `module returned nonzero status` does not
  appear in the report, the screen log or the stage log.

**BUG-021 - Minor - VERIFIED FIXED 2026-12-05**

- **Location:** `src/main.c`, module table boot lines.
- **Symptom:** `ps2hdd start id=-200 rc=0` appears in the boot table between `ps2atad` and `iomanX`, which reads
  as a failed load; a few lines later the HDD stage reports `HDD: status=0 (present) ... after 1 attempt(s)`.
- **Cause:** the HDD stage starts `ps2hdd` before the table reaches it, so loadcore refuses the duplicate with
  `-200`. The HDD is running; the table entry is the redundant second attempt.
- **Required action:** when a table module is already resident, print
  `ps2hdd: already started by the HDD stage (id=-200 is the duplicate refusal)` instead of `attempting bundled
  start...`, and do not print `id=-200` as if it were a load result. Same treatment for any future module the
  table can reach after a stage started it.
- **Verified in run 21 (`8cd583fa`, 2026-12-05):** the boot table no longer emits `ps2hdd start id=-200 rc=0`
  at all. The only HDD line is `HDD MODULES: atad table=29/0 ...; ps2hdd start_rc=0 attempts=1 waited=0s
  status=0 present_rc=0 formatted_rc=0 sectors=625142448 (rc 0 = ok)`, and the screen carries no `-200`.
  Config 120 removed ps2hdd from the startup table, so the duplicate refusal cannot occur.

**BUG-023 - Low - FIXED 2026-12-02**

- **Location:** `tools/build.sh`, ELF inspection block (`STRINGS_OUT=`, `EMBEDDED_FP=`).
- **Symptom:** the build printed `=== build exit status: 0 ===`, then `Embedded build ID verified: 0003`, then
  stopped with exit 1 and no error text. No manifest, no staged ELF, no clue.
- **Cause:** `set -e` plus a command substitution whose `grep` matched nothing: `EMBEDDED_FP=$(... | grep -x ...
  | head -1)` returns non-zero, so the shell aborts at the assignment. It surfaced now because the UI preview
  build's early-return `main()` lets `-O2` discard the diagnostic strings, so the fingerprint string was genuinely
  absent.
- **Fix:** `|| true` on both `grep` substitutions and an explicit `WARNING: ... Embedded: <absent>` message. The
  fingerprint being absent is now reported, not fatal. The UI preview also prints `P2ND_SOURCE_FINGERPRINT` in its
  terminal panel so the gate stays meaningful for that build.

**BUG-024 - Medium - FIXED 2026-12-02 (found on hardware, preview run 1)**

- **Where:** `src/ui_term.c` `ui_term_printf()` and `src/ui.h` terminal geometry.
- **Symptom (photo of the TV):** every log entry ran into the next on one line, e.g.
  `0.95UI-PREVIEW  Source fc21d14f...` and `-DONE  Inspect and Exit are now selectable`, and the longest lines
  crossed the panel's right border.
- **Cause:** `ui_term_printf()` appended to the current line and only broke on an explicit `'\n'`; no call site
  passed one. Separately `UI_TERM_COLS = 74` at `0.34` scale is 621 px of text inside a 624-12 = 612 px inner
  width, so the wrap point sat outside the border.
- **Fix:** `ui_term_printf()` terminates its line itself (one call = one line, documented), `UI_TERM_COLS` 74 -> 70
  (588 px), `UI_TERM_ROWS` 31 -> 28 with a `UI_TERM_LEAD` 1.10 line-height multiplier so rows stop touching.

**BUG-025 - High (blocks the UI) - FIXED 2026-12-02 (found on hardware, preview run 1)**

- **Where:** `src/ui_input.c`.
- **Symptom:** on the TV the shell drew correctly and Check completed, but D-pad LEFT/RIGHT never moved the
  highlight, so the operator could not tell a freeze from correct behaviour.
- **Cause:** unproven. The old code opened port 1 only (`padPortOpen(0, 0, ...)`), treated
  "port did not reach `PAD_STATE_DISCONN`" as success even when it never reached `PAD_STATE_STABLE`, reported
  `pad: responding on port 1` from that weak test, and swallowed `padRead() == 0` with no counters.
- **Fix (instrument first, then infer):** both ports are tried in turn, a port only counts as usable after
  `PAD_STATE_STABLE` and a real successful `padRead()`, and a button already held at startup is not treated as
  a new press. Live telemetry `PAD st=.. rd=.. raw=....` is drawn bottom-right of the terminal panel every frame,
  so one photo answers "did the pad speak at all". The transcript line now reads
  `pad: answering - telemetry bottom right` or `NO RESPONSE on port 1 or 2 - controls disabled`.
- **Superseded in part by BUG-026:** the first version of this fix also added `padSetMainMode()` and
  `padPortClose()`, and those have been removed again.

**BUG-026 - High (blocked preview run 2) - FIXED 2026-12-03, awaiting hardware run 3**

- **Where:** `src/ui_gfx.c` `ui_init()` / `src/ui_input.c`.
- **Symptom (operator, artifact `6e59de02`):** screen "all messed up", showing elements of the OPL theme as if
  OPL's memory had been loaded, no files on the stick. The previous artifact (`4a0f6c7f`) drew the UI correctly.
- **Cause (two defects, both introduced by the run-1 fixes):** (a) the shell never overwrote the framebuffer until
  the first `ui_frame()`, and between `gsKit_init_screen()` and that first frame sat the controller probe; if the
  probe stalled, the GS kept scanning out whatever the launcher had left there - OPL's menu. (b) The rewritten
  probe added two RPC verbs wLaunchELF and OPL never use, `padSetMainMode()` and `padPortClose()`, addressed to a
  padman that may be another program's resident module. A missed reply there stalls before the first frame, which
  is exactly how (a) becomes visible.
- **Fix:** `paint_black()` runs immediately after the mode switch and clears **both** display buffers before any
  module or pad work, so the console can never show the launcher's picture. The probe is back to the three calls
  known to work on this console (`padInit`, `padPortOpen`, `padGetState`/`padRead`), both ports tried, every wait
  bounded (600 ms settle + 200 ms read per port, ~1.6 s worst case).
- **Still unknown:** whether run 2 was launched from OPL or from wLaunchELF. A different parent program means a
  different GS state, so every run should record its launcher.

**BUG-027 - High (no controller input) - FIXED 2026-12-03 (corrected after run 3)**

- **Where:** `src/ui_input.c`; `src/ui_preview.c` `load_irx()`.
- **Symptom (hardware run 3, artifact `62c04960`):** shell drew correctly, but no controller response and the
  telemetry read `PAD st=5 rd=0 raw=FFFF`. A known-good DualShock 2 was connected.
- **First diagnosis was WRONG and is recorded here so it is not repeated:** st=5 was read as `FINDCTP1`. The real
  ps2sdk values in `ee/rpc/pad/include/libpad.h` are `DISCONN 0x00`, `FINDPAD 0x01`, `FINDCTP1 0x02`,
  `EXECCMD 0x05`, `STABLE 0x06`, `ERROR 0x07` - so 5 is **EXECCMD**: padman was executing a command on the pad and
  the program kept polling the *port* state without ever asking whether the *request* had completed.
- **Cause:** the handshake never consulted `padGetReqState()`. The ps2sdk sample's `padWait()` does exactly that -
  it waits for `PAD_RSTAT_COMPLETE` before reading the port state. Without it a port in EXECCMD looks permanently
  busy to a poll loop that only reads `padGetState()`, and `padRead()` never succeeds, while every call returns
  success. Run 1's `pad: responding on port 1` was the same defect earlier: it accepted a non-DISCONN state as
  healthy without ever proving a read.
- **Also fixed:** `load_irx()` printed `padman: LOAD FAILED id=39 rc=1` while padman was evidently alive. The only
  failure signal is a negative module id; a non-zero start result means the module was already resident.
- **Fix:** the handshake follows the sample: open the port, wait for `padGetReqState == PAD_RSTAT_COMPLETE`, then act
  on `padGetState` - answer `FINDCTP1` with `padSetMainMode(DUALSHOCK, LOCK)` once per port, treat `DISCONN` as
  "next port", and only accept a port after a real `padRead()`. Telemetry now shows `st=`, `rq=`, `rd=`, `raw=`.

**BUG-028 - Medium (dishonest progress) - FIXED 2026-12-03**

- **Where:** `src/ui_preview.c` - the Check stage.
- **Symptom (operator):** the loading bar was purely cosmetic; it advanced with a three-second timer and had no
  relationship to what was being loaded.
- **Cause:** the preview faked the stage with `frames_left`/`frames_total`, and all real work (module loads, gsKit,
  font, pad) happened at boot before the shell existed, so there was nothing for the bar to measure.
- **Fix:** Check is now a step machine driven by real work, one step per frame, and the bar is
  `steps_done / CHECK_STEPS`. Steps: display (done at boot), font (done at boot), `sio2man`, `padman`, controller
  handshake, module summary. The first two are counted only because they genuinely completed, and the transcript
  says so. The controller handshake is polled in ~80 ms slices so the bar keeps moving and the screen keeps
  drawing. The transcript line under the cards names the current step.

**BUG-029 - Medium (could not tell freeze from no input) - FIXED 2026-12-03**

- **Symptom:** with a dead controller the shell looked frozen: no highlight movement, no way to reach any card,
  and the transcript's last line suggested everything was ready.
- **Fix:** when Check finishes without a controller the hint becomes `NO CONTROLLER - display-only, nothing is
  frozen`, the transcript says the shell is live and is retrying every 2 s, and the handshake is retried on that
  interval so a controller that answers late enables the controls without a reboot.

**BUG-030 - Blocker (freeze) - FIXED 2026-12-03, awaiting run 6**

- **Symptom (hardware run 5, artifact `c66d4b60`):** shell drew, transcript stopped after `font: ready (ROM font)`,
  the Check bar sat at 2/5 (about 30 %). Nothing after it. No files, as expected for a preview.
- **Cause:** the same modules were loaded twice in one boot. `sio2man`/`padman` were still being loaded by the boot
  block (the edit that moved them into Check removed the later block, not the earlier one), so Check step 0 called
  `SifExecModuleBuffer(sio2man_irx)` on a module that was already resident and the RPC never returned. A hang, not an
  error - which is why the transcript simply stopped on a bar that had made real progress.
- **Fix:** the boot block no longer loads anything. Check loads the pad modules exactly once, from ROM, by name.

**BUG-031 - Blocker (deck now matches wLaunchELF instead of guessing) - FIXED 2026-12-03**

- **Where:** `src/ui_input.c` (rewritten), `src/ui_preview.c` `load_pad_modules()`.
- **Instruction:** stop trial and error; read what wLaunchELF does.
- **What wLaunchELF actually does** (`ps2_research/wLaunchELF`, `pad.c:setupPad()`, `main.c:loadBasicModules()`):
  - loads `SifLoadModule("rom0:SIO2MAN")` and `SifLoadModule("rom0:PADMAN")` - **ROM modules by name**, never a
    bundled `.irx`, and it ignores the return values because a negative result usually means "already resident";
  - `padInit(0)`, then per port `padPortOpen` -> `waitPadReady` (accepts `DISCONN`, `STABLE`, `FINDCTP1`) ->
    `padInfoMode(port, 0, PAD_MODETABLE, -1)` -> `padSetMainMode(DUALSHOCK, LOCK)` for a DualShock,
    `(DIGITAL, UNLOCK)` otherwise -> `waitPadReady` again;
  - read loop: **`padRead` is attempted while the state is `STABLE` *or* `FINDCTP1`**, not `STABLE` alone.
- **Why that is the fix:** `padInfoMode()` is the query that advances the IOP pad state machine before
  `padSetMainMode()`. Our code never called it, and it also refused to read while in `FINDCTP1` - so a port that sat
  in an intermediate state produced zero reads while every call returned success. A bundled `.irx` can also be a
  different build from the modules already resident, which is a second way to talk to a server you did not expect.
- **Implemented:** the handshake is now wLaunchELF's sequence, bounded and stepped so the bar keeps moving; the read
  path accepts `STABLE` or `FINDCTP1`; telemetry still shows `st= rq= rd= raw=`. Bundled pad IRX is no longer
  referenced by the UI path.

**BUG-032 - High (Check never advanced, Exit did nothing) - FIXED 2026-12-03, awaiting run 7**

- **Symptom (hardware run 6, artifact `048857cb`):** the controller worked for the first time, but the Check bar froze
  near 40-45 % while the app stayed responsive, `X` on Inspect/Diagnose/Fix said "not available yet", and `X` on Exit
  printed `EXIT: shutting down the console...` and the console stayed on.
- **Cause 1 (bar):** `check_begin()` set the card to RUNNING but never set `p->running = UI_STAGE_CHECK`.
  `init_state()` leaves `running = -1`, and the main loop only calls `check_tick()` when
  `running == UI_STAGE_CHECK`, so no Check step ever ran. Progress stayed at the initial 2/5 = 40 %. The
  `controller: found - controls enabled` line came from the 2-second retry path, which runs precisely because the
  Check stage was *not* running - that line was evidence of the bug, not of success.
- **Cause 2 (Exit):** the preview had no power-off code at all; it printed the message and then slept forever. The
  diagnostic path's `poweroff.irx` mechanism existed, but nothing in the UI path called it.
- **Fix:** `check_begin()` sets `running = UI_STAGE_CHECK`. Exit now loads `poweroff.irx` on demand, calls
  `poweroffInit()` only after a successful load (that ordering is what froze an earlier build), registers the power
  button callback, then `poweroffShutdown()`. If the latch refuses, the screen says
  `POWER OFF DID NOT TAKE EFFECT - switch the console off by hand` instead of pretending.

**BUG-033 - Medium (bar semantics) - FIXED 2026-12-03, awaiting run 8**

- **Symptom (hardware run 7, artifact `8242c430`):** the bar was already full when the shell appeared, and starting
  Inspect or Diagnose made it refill from 0 % to 100 %.
- **Cause 1:** the bar counted `steps_done / 5` starting at 2 (display and font were pre-counted because they are set up
  at boot) and every remaining step completed within a frame or two, so it jumped 40 % -> 60 % -> 100 % before the
  operator could see it. The number was truthful; the display was useless.
- **Cause 2:** `start_stage()` reset `progress` to 0 and the frame timer for Inspect/Diagnose drove it back to 1. The
  bar was being reused by stages it does not belong to.
- **Fix:** the bar now starts at **0 %** and all five steps (display, font, modules, controller, summary) complete
  inside Check, each with a ~150 ms dwell so the fill is visible. A step only counts once its work has finished, so
  the bar still cannot run ahead of the work. Inspect and Diagnose no longer write `progress` at all - the bar is
  Check's alone and stays at 100 % once Check is done.

**BUG-034 - Medium (the real reason the bar looked broken) - FIXED 2026-12-03**

- **Symptom (hardware run 8, artifact `747fd001`):** the bar still appeared full as soon as the shell was drawn,
  although the logic had been changed to start at 0 %.
- **Cause:** the render loop was not paced. `gsKit_sync_flip()` waits for the GS to accept the next frame - it does
  **not** wait for vblank. The loop therefore ran at whatever rate the EE could draw, so the five-step fill of the
  bar (a few dozen frames) was over in milliseconds. The bar was starting at 0 % and filling correctly; nothing could
  see it. This also explains the earlier "starts at 40 %" report - that was the end state of the same millisecond.
- **Fix:** `DelayThread(16667)` at the end of the loop, i.e. 60 frames a second, and the per-step dwell raised to
  24 frames (~0.4 s). The whole Check stage now takes about two seconds and the fill is visible step by step.
- **Confirmed in the same run:** Inspect and Diagnose no longer touch the bar; `start_stage()` does not write
  `progress`, so Fix and Exit cannot refill it either.

**BUG-035 - Medium (cards could be re-run) - FIXED 2026-12-03**
- **Symptom (hardware run 9):** Inspect and Diagnose could be run again and again by pressing `X`; the operator
  requires every card to be a **one-shot** action, once per power-on.
- **Cause:** nothing recorded that a stage had already run. `selectable` only guarded stages that had never been
  unlocked, so a finished stage was still selectable.
- **Fix:** `preview_t.used[]` is set the moment a stage starts (`start_stage()`, and `check_begin()` for Check). The
  confirm handler refuses a second start with `X ignored: <stage> has already run - one shot`. This covers Inspect,
  Diagnose, Fix and Exit uniformly, because all of them go through the same check.
- **Phase 7 note:** when Fix grows its consent dialog, a refused consent (`No` / TRIANGLE) will not mark the card used -
  the plan survives so the operator can change their mind. That exception belongs to the consent flow, not to the
  card: once a repair is actually executed, Fix is spent.

**BUG-038 - High (snapshot reported a disagreement that did not exist) - FIXED 2026-12-03**

- **Symptom (run 13):** `read passes : 3/3, agree=NO, first difference=word 0`, while the module's gate and the
  P3 PASS AGREEMENT block both said the three passes agreed.
- **Cause:** P3 stores each pass in its own address order (pass 0 ascending, pass 1 descending), so
  `p3_word[pass][slot]` is not the same address across passes. The snapshot compared slots.
- **Fix:** build an address-ordered image from `p3_address[0][*]`, compare each later pass through its own address,
  and derive the blank check and the SHA-256 from that image. Verified the resulting digest still equals
  `EEPROM_0001_0001.BIN` (`9982284d...b23c9`).

**BUG-039 - Low (terminal wrapped mid-token) - FIXED 2026-12-03**

- **Symptom (run 13 photo):** the digest broke into `...1572c1` / `9654c83b23c9` / `=1`, and `neighbours=1` landed
  on a continuation line as a bare number.
- **Fix:** `ui_term_printf()` wraps on a word boundary with a two-column continuation indent; the summary prints
  the digest on its own indented line, splits the write-path line into three, and renders `neighbours` as
  `UNCHANGED` / `CHANGED` / `NOT READ` / `not evaluated`.

Rebuilt: `6fa93ea6575a32d61026a969cf8adb5b63386a6ea51a1d5774157eb923157526`, 2,334,104 B, build `0003`,
`build_mode: VERIFY`, `repair_enabled: 0`, `2026-12-03T04:41:47Z`. Awaiting run 14.

**BUG-040 - High (the ARP verdict depended on which four frames arrived first) - VERIFIED FIXED 2026-12-03**
- **Symptom (run 14):** `arp : no reply captured`, while the same report showed `AFTER SENDING: rx_ring 5 -> 8,
  driver tx 10` and `EMAC LAST-SA=0x0000A0B1/0xC2D3E4F5` - the gateway A0:B1:C2:D3:E4:F5 had transmitted to us.
- **Cause:** `P2NDCaptureFrame()` returned early once its four slots were full, so the ARP test was really "a reply
  was among the first four dropped frames". This run the slots went to two ARP requests and two IPv4 broadcasts
  from 192.168.1.20 (asking for 169.254.169.254) that arrived first.
- **Fix:** the drop path decodes the header of every frame it releases and counts ARP replies whose target hardware
  address is our station address (`arp_reply_count`, first sender kept). The verdict and the RUN SUMMARY read the
  tally; the four-slot table is illustration only. `P2ND_SMAP_VERSION` 5 -> 6 so a stale module cannot be believed.
- **Verified (run 15):** `arp : CONFIRMED x3, 192.168.1.1 at A0:B1:C2:D3:E4:F5`, report `ARP REPLIES ADDRESSED TO
  US: 3`. The exact condition that had hidden the replies in run 14. Evidence: `runs/2026-12-03_bug040_arp_tally/`.

**BUG-041 - High (a partly blank identity could be "repaired" into a checksum-consistent fiction) - FIXED 2026-12-04**

- **Symptom (found by audit before Phase 7, not on hardware):** the blank-identity guard required all three of
  words 1..3 to read `FFFF` (or all `0000`). A chip with **one** blank identity word - say `w1=FFFF`, `w2=419B`,
  `w3` whatever - failed the checksum, and the engine answered `READY FOR REPAIR` with a target derived by
  subtraction from the blank cell. Fix would then have written a word 0 that made `sum(w0..w2)=w3` hold on
  fiction, and the report would have called it a repair. That is precisely the class of failure this project
  exists to avoid: a checksum that is satisfied and an address that is wrong.
- **Fix:** after the checksum has already failed, any single identity word reading `FFFF` or `0000` returns
  `DAMAGED / IDENTITY_INCOMPLETE` ("an identity word reads blank: the sum would hold on fiction") and Fix stays
  greyed. Ordered **after** the `HEALTHY` test, so a working adapter is never second-guessed by the new rule.
- **Evidence:** host case `one identity word blank` and `identity word zero`, both PASS.

**BUG-042 - High (the plan could produce a non-unicast station address) - FIXED 2026-12-04**

- **Symptom (found by audit before Phase 7, not on hardware):** `READY FOR REPAIR` proved only that the target was
  reachable by clearing bits. It said nothing about whether the address that target creates is usable. A corrupted
  (non-blank) identity word can make the derived word 0 produce a **multicast** address (first octet odd), or
  all-zero, or broadcast - all unreachable on a LAN - and Fix would have written it without comment.
- **Fix:** the engine builds the plan's station address (`plan_mac`) from the target word and the identity words
  and refuses `DAMAGED / MAC_INVALID` when it is multicast, all-zero or broadcast. The Diagnose transcript now
  prints the address the repair would create, so the operator sees it before consenting.
- **Evidence:** host case `plan makes a multicast MAC` PASS, and the real fault still yields `00:04:1F:71:9B:41`.
  A second case (`checksum ok, multicast MAC`) covers the same defect on the `HEALTHY` path: a chip whose
  checksum holds but whose address is multicast is reported `DAMAGED`, not `HEALTHY` - a satisfied checksum on an
  unusable address is the most misleading answer of all.

**BUG-043 - High (Check announced three cards, enabled one) - FIXED 2026-12-04**

- **Symptom (chain audit, not on hardware):** the last Check step printed "checks complete - inspect, diagnose and
  fix are now selectable" and that line went into `STAGES_0001.TXT`. In fact only **Inspect** and **Exit** became
  selectable; Diagnose unlocks from Inspect and Fix only when the verdict says a plain WRITE can finish it. The
  sentence described a program that does not exist, and it is exactly the sentence an operator would read while
  unable to select the card it promised.
- **Fix:** the line now reads "checks complete - Inspect is now selectable", which is the truth at that moment.
  The stage machine itself was already correct: Check -> Inspect -> Diagnose -> Fix, each one unlocking the next.
- **Evidence:** `set_selectable` call sites: CHECK unlocks INSPECT and EXIT; INSPECT unlocks DIAGNOSE; DIAGNOSE
  unlocks FIX only on `READY_FOR_REPAIR`. No other path enables FIX.

**BUG-043b - Low (no snapshot was reported as no adapter) - FIXED 2026-12-04**

- **Symptom:** Diagnose computed the verdict even when `p2nd_facts.magic` was unset. The engine then returned
  `UNKNOWN / NO_ADAPTER` ("no Network Adaptor answered on DEV9"), blaming the hardware for missing evidence.
- **Fix:** Diagnose checks the magic first and prints "no Check snapshot to judge / run Check first".

**BUG-044 - Medium (one line, two different facts) - FIXED 2026-12-04**

- **Symptom (run 18 evidence):** `write path : CLOSED (action=2)` was read as though a write had been gated.
  `action=2` means the module found word 0 already equal to its target and wrote nothing - a different fact from
  "this build has no write code". On a repair build those two must never look alike, because `action=3` (wrote but
  readback failed) is the one outcome that must never be mistaken for success.
- **Fix:** split into `write path : CLOSED (this build)` and `word 0 action : <text>`, with text for WRITTEN and
  read back / ALREADY CORRECT, nothing written / WROTE BUT READBACK FAILED / REFUSED before writing / none
  required. Applies to the report block and to the Inspect transcript, which share the renderer.

**BUG-045 - Low (a blank image was called "ALL-ONES") - FIXED 2026-12-04**

- **Symptom:** `dump gate : VALIDATED, image ALL-ONES` printed whenever `image_nonblank == 0`, including an
  all-zero read. An all-zero EEPROM would have been described as all-ones - the opposite diagnosis.
- **Fix:** prints "blank (all FFFF or all 0000)".

**BUG-046 - High (every repair build reported its write path CLOSED) - FIXED 2026-12-04**

- **Symptom (found while building Phase 7, not on hardware):** `RUN SUMMARY` and Inspect printed
  `write path : CLOSED (this build)` in a REPAIR build, and `word 0 action : none required` on a chip that needed
  a repair. Both were read from the `ee_write` result page.
- **Cause:** Phase 7 moved the write module out of Check - it is loaded by Fix only, after consent - so the page is
  empty during Check. `p2nd_facts_fill()` still read `e->capable` and `e->w0_action` from that empty page, so
  capability was always 0 and the action was always "none". Worse, `neighbours_ok` defaulted to 0, which renders as
  `CHANGED (words 1..3 differ)` - a fault invented from a page that never existed.
- **Fix:** capability now comes from the build property `P2ND_REPAIR_BUILD`; counters, action and neighbour state
  come from the page only when `e->magic == P2ND_EEW_MAGIC`, otherwise `neighbours_ok = 2` ("not evaluated") and the
  action text reads "not attempted (Check is read-only)". Fix also prints a NOTE when the artifact is VERIFY-only, so
  a plan is never offered without saying it cannot be applied.
- **Verification:** `strings` on the shipped ELF shows the new action text and no "none required"; both the repairable
  and healthy paths are exercised by `tools/sim.sh`.

**BUG-047 - High (an absent result page could have printed MATCH on nothing) - FIXED 2026-12-04**

- **Symptom (found in the same read, not on hardware):** when the dump did not run, the fallback words came from the
  `ee_write` page. With that page now absent, the fallback produced `0000 0000 0000 0000`, which satisfies
  `0 + 0 + 0 == 0`. `RUN SUMMARY` would have printed `checksum: MATCH` on four words nobody read.
- **Fix:** the fallback is used only when the `ee_write` page is valid; otherwise the four words are recorded as
  `FFFFFFFF` ("not read"), which fails the checksum arithmetic. The verdict engine was already safe here (it refuses
  unless three passes agree and the dump gate passed), so this closes the rendering path rather than a verdict path.

**BUG-048 - Medium (three harness defects made the simulation lie) - FIXED 2026-12-04**

Three of the nine 93C46 model cases were wrong, and each failed in a way that hid a real property:

1. **Stuck bit injected in the read path.** `stuck_high` forced bits high on `DO` for every read, so the *diagnosis*
   read came back `FF04` instead of `FF00`, the module refused the plan as stale, and the case reported "the cycle did
   not latch" - testing the wrong gate. A weak cell cannot be cleared by a program cycle; that is where the fault
   belongs, so the mask is now applied at the cell on commit and the read path is clean.
2. **Frames were two bits short.** The hand-built EWEN frames wrote 11 clocks; an EWEN frame is 13 bits
   (`1 + 00 + 10 + 8 address bits`), so the model saw no complete EWEN and the case failed for the harness's reason.
3. **The termination detector could not see the bug it exists for.** `frame_end()` was told `sk == 0` *after* the
   register write, and after a simultaneous CS/SK fall the pin reads 0 - so the Build 0002 bug looked correct. It now
   receives the SK level from *before* the write (`old_sk`), which is the only state that distinguishes "SK lowered
   first" from "both fell together".
- **Verification:** all nine cases and the sweep pass (`tools/sim.sh`), and the detector case fails if `ee_end_cmd()`
  is reverted to dropping both edges at once.

**BUG-049 - Medium (the dump section claimed a repair that never happened) - FIXED 2026-12-04**

- **Symptom (run 19, artifact `b3e5564c`):** the EEPROM dump block was headed `EEPROM DUMP AFTER THE REPAIR
  STAGE` and opened with "a read-only acquisition taken after the word-0 repair of this boot". No repair happened
  on that boot, and in the UI build Check contains no repair stage at all. The exported `EEPROM_0001_0001.TXT` had
  the same header (`read after the repair stage`).
- **Cause:** text carried over from Build 0002, where `run_eeprom_dump()` really was called after the Step 1 write
  in the same boot. When Phase 4 moved the dump behind Check, the sequence changed and the wording did not.
- **Fix:** `EEPROM DUMP (build 0003)` with "a read-only acquisition; word 0 here is what the chip held when this
  read was taken, whether or not anything wrote it", and the exported image header reads "read-only acquisition".
- **Why it matters:** this is the BUG-044 class - a sentence that asserts an action which did not occur. A reader
  auditing a repair would have believed a write had taken place on this boot.

**BUG-050 - Low (the checksum hypothesis described a fault that no longer exists) - FIXED 2026-12-04**

- **Symptom (run 19):** `EEPROM CHECKSUM HYPOTHESIS (INFERRED; not proof of stored cells): word 0 high byte 0x4 ->
  0x04 makes checksum match; candidate MAC 00:04:1F:71:9B:41` printed on a chip whose high byte is already `0x04`.
  Arithmetically true, but it reads as a live fault on a healthy adapter.
- **Fix:** the block now distinguishes three cases: high byte already `0x04` -> "no correction is inferred because
  none is needed"; the `0x04` hypothesis reproduces the stored checksum -> hypothesis printed; neither -> the
  hypothesis is reported as not fitting.
- **Note:** the arithmetic itself was never wrong, which is why the verdict stayed `HEALTHY` throughout.

**BUG-069 - Low (fabricated values in the PHY0 row) - VERIFIED FIXED ON HARDWARE 2026-12-05 (run 22)**

- **Fixed in:** `15fe163d` (build 0003 REPAIR, 2,420,624 B, source fingerprint `9dd1d7a4`, `tools/sim.sh` all
  suites pass). **Run 22 on hardware confirmed the rendering**; evidence in `runs/2026-12-05_run22_15fe163d/`.
- **What changed:** `phy0_row()` in `src/main.c` prints the field row only when `phy_count > 0`; otherwise it
  prints `not probed (SMAP owns the PHY/MDIO interface)` or `no PHY answered the MDIO read`. The report line
  `PHY RESPONDERS` lost the dead `MDIO timeouts` clause (the counter is assigned `0` once in `probe.c:1561`
  and incremented nowhere) and keeps `non-responder errors`, which is real. `phy_link_text()` now points at
  `see SMAP MAC SIMULATION`, matching `PACKET I/O`. The screen branch that printed `PHY: no valid ID response;
  MDIO timeout=0 error=0` now prints `PHY: not probed (...)` when SMAP owns the EMAC.
- **Verified in the artifact:** `strings` contains `PHY0: %s`, `not probed (SMAP owns ...)`,
  `non-responder errors %u`, `see SMAP MAC SIMULATION`; `MDIO timeouts`, `see LINK above` and
  `no valid ID response` are absent.
- **Verified on hardware (run 22):** report line 13 `PHY RESPONDERS: 0 (non-responder errors 0) - NOT PROBED:
  SMAP owns the PHY/MDIO interface`, line 14 `PHY0: not probed (SMAP owns the PHY/MDIO interface)`, line 17
  `LINK: NOT PROBED (... see SMAP MAC SIMULATION)`; screen/stage line `PHY: not probed (SMAP owns the
  PHY/MDIO interface)`. A grep for `MDIO timeouts`, `see LINK above`, `no valid ID response` and
  `0xFFFF/0xFFFF` over report, screen and stage log returns nothing.
- **Remaining:** `phy_timeouts` still exists in `p2nd_probe_shm_t` / `probe.c` but nothing prints or increments
  it. Dead weight, not a lie. Remove it only if the shared struct is being touched for another reason.
- **Original report (kept for the record):** run 21 (`8cd583fa`) printed `PHY0: addr=0 id=0xFFFF/0xFFFF
  BMCR=0xFFFF BMSR=0xFFFF/0xFFFF` on an adapter where the probe issued no MDIO traffic at all. The values were
  deliberate ternary sentinels (`r->phy_count ? ... : 0xffff`), not stale memory - and `0xFFFF` is also what an
  all-ones MDIO read returns, so the fabrication was indistinguishable from a measurement. `find_phys()` sits
  inside `if (!smap_owned)` at `iop/probe/probe.c:1543-1553`, which is why every PHY counter was 0.

### 6.3 Build 0003 source audit (2026-12-01)

The Build 0003 tree was produced by another agent, so it was audited from source before any Build 0003 feature work.
Scope: the modules whose behaviour decides a repair - `iop/ee_write/ee_write.c`, `iop/smap_diag/smap.c` (the
reconstruction patch), `iop/smap_diag/main.c`, `iop/smap_diag/xfer.c` (frame capture + ARP), `iop/probe/probe.c`
(the SMAP-ownership gating), and `src/main.c` (report assembly and file export).

Verified correct, no defect found:

- **93C46 write sequence.** EWEN -> WRITE -> wait -> verify -> EWDS, with `ee_end_cmd()` lowering SK, holding, then
  CS. WRITE and EWEN/EWDS all use the same `pio_setup()` window, and `pio_restore()` runs on every read and at the
  end of the write path. ERASE/ERAL/WRAL are absent from the file entirely, and the write address is the constant
  `P2ND_EEW_WORD0` - not a parameter.
- **Read-back honesty.** `verify_word()` retries at 0/10/20 ms and returns the last value *actually read*, with
  `0xFFFFFFFF` reserved for "no read completed", so a failed read can never print as a legal word value.
- **Idempotence.** Word 0 already at `0400` logs the checksum row and exits without EWEN, without a write and without
  a fabricated post-EWDS row.
- **SMAP reconstruction.** `eeprom_data[0] = w3 - w1 - w2` is computed after the stored words are copied into the
  result page, so the report can show stored vs effective; `sim_used` distinguishes a simulated MAC from a real one.
- **Probe gating when SMAP owns the EMAC.** Every state-changing write is behind `!smap_owned`: MODE0 soft-reset
  clear, PHY reset/autoneg, `find_phys`, resource dumps, the PHY address test, the loopback test, the link watch, and
  the ADDR_HI/LO + RX/TX enable block. Only reads remain.
- **Frame capture bounds.** `P2NDCaptureFrame()` copies at most 64 rounded bytes into a 64-byte stack buffer, parses
  ARP fields only when the full 42 bytes were read, and leaves `RD_PTR` handling to the caller, which advances by the
  real frame length.

#### 6.3.1 Reproduction gate (the clean host is trustworthy)

Before any Build 0003 code was changed, the untouched tree was rebuilt on the cleaned Linux host with
`--build-id 0002` to prove the environment had lost nothing:

| Check | Expected | Result |
|---|---|---|
| source fingerprint | `d142e0b970f7642eff136cb411fd38902070c87fd61ea01b0ca179a0c19afa52` | **identical** |
| ELF size | 1,888,612 bytes | **identical** |
| ELF SHA-256 | `489e3809...` | differs - **exactly 9 bytes**, offsets 489671-489683, all inside the embedded timestamp `2026-11-30T13:52:01Z` -> `2026-12-01T08:28:27Z` |

Conclusion: the build host reproduces the frozen Build 0002 artifact byte-for-byte except the build timestamp, so a
Build 0003 difference can only come from Build 0003 changes.

#### 6.3.2 First Build 0003 artifact (the three fixes above)

`build 0003`, `PS2_NETWORK_DOCTOR.elf`, 1,889,512 bytes, sha256
`911062bab3623202d30531f50ed975d934a67b956feeb7c196e0cdfb7d422a35`, source fingerprint
`71004350acd0f60dbb14a69c8d932cae7fd8b463282b6ab3e461eaa9b5bc8a4b`, manifest
`manifests/v1.0.0-build-0003.json`, build exit status 0, Windows and Linux copies hash-identical. It contains
BUG-014, BUG-015 and BUG-017; it is not a feature build - the behaviour of a run is that of Build 0002 with truthful
labels.

### 6.4 Write-path risk assessment before the next hardware run (2026-12-01)

Operator condition: no hardware run until it is established that word 0 cannot be rewritten or overwritten. The
adapter currently holds `0400` and works perfectly. This section is the evidence for that question, taken from the
source, not from the report.

**Every path that can reach a program cycle.**

| Step | Evidence |
|---|---|
| Only one module can write | `ee_cmd_ewen()` / `ee_cmd_write_word()` are called from exactly one place, `ee_write.c:501-502`. `eeprom_dump.c` is READ-opcode only (its header, line 5), and `probe.c`'s three bit-bang engines are read-only (`probe.c:934`, `probe.c:997`). No other file in `iop/` contains EWEN or WRITE. |
| Only one entry point | `_start()` -> `run_test()` (`ee_write.c:613-633`), unconditionally, once per boot. `argv[1]` is parsed only as the SIF result-page address (`ee_write.c:622-623`); no argument can alter, enable or address a write. |
| Only one cell | `ee_cmd_write_word()` takes no address parameter; it hard-codes `P2ND_EEW_WORD0` (`ee_write.c:287`). `ERASE`, `ERAL` and `WRAL` do not exist in the module. |
| Reads cannot write | `ee_read_word()` issues READ opcode `10` only (`ee_write.c:174-236`), inside `pio_setup()`/`pio_restore()`. |
| Two guard blocks precede the writer | `ee_write.c:420-429` (all four reads must succeed) and `ee_write.c:443-468` (words 1..3 must match; word 0 must be `FF00` or `0400`). Each failure is a `goto done` with no PIO command issued. |
| Repaired board short-circuits | `ee_write.c:478-497`: if `(w0 & 0xFFFF) == 0x0400`, the module records `w0_action = 2`, logs the checksum row and `goto done`. `pio_setup()` and `ee_cmd_ewen()` are at lines 500-501, **after** that return. |

**Residual risks, with what each would actually do.**

1. **A spurious `FF00` read of a `0400` cell** would reach the writer. It is content-safe: a 93C46 program cycle
   ANDs the new data into the cell, so `0x0400 & 0x0400 = 0x0400`. The outcome is one unnecessary program cycle,
   not a changed value. This is the only way a write can occur on a repaired board.
2. **Power loss during that cycle** can leave a partially programmed word. A partial state is neither `FF00` nor
   `0400`, so the guard refuses on the next boot and the report says so; recovery would be a restore from the
   saved image (`EEPROM_0001_0001.BIN`), which is kept.
3. **Cross-module PIO interference** is the one way a command stream could be corrupted into a different command.
   The prior audit found no resident module or ISR that touches `SPD_R_PIO_DIR`/`SPD_R_PIO_DATA` (SMAP's ISR reads
   EMAC registers; `dev9` reads the EEPROM once, at driver init), and `ee_write` holds the PIO port across the whole
   EWEN/WRITE sequence (`ee_write.c:500-516`).
4. **Module load or start failure** means no writer exists in the IOP at all; the EE side reports it and the magic
   gate stops a zeroed page being read as PASS.
5. **A different adapter** is refused by the neighbours guard (`ee_write.c:443-459`), which accepts only words
   1..3 = `711F 419B B6BA`.

**Verdict.** On the repaired adapter the module cannot rewrite word 0 except through a mis-read of the cell, and
that path writes back the identical value. The risk to word 0 is nil, and the reason is structural: one entry
point, one hard-coded address, no erase opcode, guard blocks before the enable pin is touched.

**The real gap is not safety, it is policy.** `PS2NTDC.md` R04/R37.4 require the default to be read-only with
repair as a per-run opt-in. **The code does not implement that**: it writes whenever it sees `FF00`, with no
operator gate. That is unreachable on this board, but it means the shipped tool's behaviour depends on the guard
rather than on an explicit decision. Closing that gap (W1 as a gate, W2 as the derived write behind it) is the
precondition for the next run, and it is the first work item below.

### 6.5 Write gate as shipped (2026-12-01)

Operator decision: **the write capability is a build-time property.** The default artifact must be structurally
incapable of programming a cell; a repair is a different, deliberately produced artifact.

**How it is enforced, in layers:**

| Layer | Where | What it does |
|---|---|---|
| Build switch | `tools/build.sh --repair` sets `P2ND_EEW_REPAIR=1`; default 0; recorded in the header, the manifest (`repair_enabled`) and the banner | the artifact's identity states what it can do |
| Compile-time removal | `iop/ee_write/Makefile` passes `-DP2ND_EEW_REPAIR=$(P2ND_EEW_REPAIR)`; `ee_write.c` wraps `ee_end_cmd`, `ee_cmd_ewen`, `ee_cmd_ewds`, `ee_cmd_write_word` and `verify_word` in `#if EE_REPAIR_CAPABLE` | in a verify build the program sequence is **not in the binary at all** |
| Runtime lock | EE appends `'r'` (verify) or `'w'` (repair) to the result-page address token; `_start()` parses the suffix; unknown/missing suffix means verify | even a repair build writes only when asked |
| Placement | gate sits after the value guards (words 1..3 match, word 0 is `FF00` or `0400`) and before `pio_setup()` | reaching it means a repair is needed; the only question left is permission |
| Reporting | `w0_action = 4`, `rc = P2ND_EEW_ERR_GATE`, `gate_reason`; report section `WRITE GATE` + `VERDICT: NO WRITE` | a refused write can never be read as a repair, nor as a failure |

**Evidence (2026-12-01):**

- Preprocessed translation unit, `-DP2ND_EEW_REPAIR=0`: **0** occurrences of any write-path identifier
  (`ee_cmd_ewen`, `ee_cmd_ewds`, `ee_cmd_write_word`, `ee_end_cmd`, `verify_word`). With `=1`: 12.
- Compiled module: verify build 3,097 B (`cad5b1c2...`), repair build 4,505 B (`224f1d1d...`) - a 1,408-byte
  difference that is exactly the removed program path. Both compile with no warnings from this file.
- The shipped artifact `7c717876...` was built with `DP2ND_EEW_REPAIR=0` (line present in `/tmp/p2nd_build.log` at
  build time) and reports `repair_enabled: 0`, `build_mode: "VERIFY"`.
- Windows copy verified byte-identical: SHA-256 `7C717876...BDA5B`, 1,893,804 B.

**What the verify artifact does on the repaired adapter:** reads words 0..3, finds word 0 already `0400`, logs the
checksum row, reports `PASS ... nothing written, writes=0 ewen=0 ewds=0`. It cannot reach a write, because there is
no EWEN or WRITE instruction in its IOP module.

**What it does on a word-0-damaged adapter:** reports `WRITE REQUIRED BUT REFUSED - this artifact is verify-only`
with the current word, the sums, and the instruction to build with `--repair`. Nothing is written.

**Not yet done:** W2's derived `required0` (the guard still names `711F 419B B6BA`), and the repair artifact has been
compiled but not built as a full ELF or run.

## 7. Research findings (carried over; do not rediscover)

- `SPD_PIO_DIR`/`SPD_PIO_DATA` are touched only by our EEPROM module and `ee_write`. DEV9, SMAP, NETMAN, ATAD
- `SPD_PIO_DIR`/`SPD_PIO_DATA` are touched only by our EEPROM module and `ee_write`. DEV9, SMAP, NETMAN, ATAD
  and probe do not use them; the DEV9 ISR does not. Serialization is established by ordering, and the dump runs
  last.
- The 93C46 on this adapter is wired x16 (64 words). An x8 transaction shifts the device's bit counter by one
  because of the extra A6 clock, so P7 disagreement is expected evidence, not a fault.
- A write cycle starts on the falling edge of CS **with SK already low**. Dropping both in one register write is
  wrong and was the cause of BUG-011.
- `SpdGetEthernetID()` returns words cached by DEV9 at driver init. It cannot see a write made later in the same
  boot; P5 showing the old word 0 after a repair is a cache, not a second reading.
- The stock SMAP driver's integrity gate is in `smap.c` `smap_init()`: sum of `eeprom_data[0..2]` must equal
  `eeprom_data[3]`, else `-5`. That single check is what blocked all network use.
- EMAC `SMAP_R_EMAC3_STA_CTRL` is the shared MDIO command register. Reading BMSR from another thread can steal
  the driver's completion poll, make it think the link dropped, and trigger `InitPHY()` - the router LED blink.
  Poll the driver's cached `LinkStatus` instead.
- `SMapCommonStackAllocRxPacket()` needs a registered protocol stack (`ps2ip`). Without one every frame is
  dropped at allocation, so `m_Rx_Packets` stays 0 no matter what arrives. Count frames on the ring instead.
- EMAC register `0x6C` is not a received-octet counter; it climbs with no traffic. Never cite it as evidence.
- FIFO counters are instant 8-bit occupancy, not cumulative traffic.
- `tools/build.sh` auto-increments the build ID from the highest manifest. That is a trap, not permission. Pass
  the ID explicitly.
- A struct's size must be measured with the real cross compilers, never with host `gcc -D_IOP` (ps2sdk `u32` is
  `unsigned long`: 8 bytes on x86-64, 4 on MIPS o32).
- Rebuilding a lost tree can be proven exact: recompute the source fingerprint the way `build.sh` does and
  compare with the surviving manifest; then diff the rebuilt ELF against the surviving one - a true
  reconstruction differs only inside the embedded build timestamp.

### 7.1 Research repositories on the Linux host (2026-12-01)

`/home/user/ps2_research/` is the only place research material lives. This table replaces the former
`REPOSITORIES.md` in that folder; keep it here so there is one authority and no stale copy. All clones are
clean (no local modifications).

| Folder | Upstream | Commit | Used for |
|---|---|---|---|
| `ps2sdk` | `https://github.com/ps2dev/ps2sdk.git` | `37a871c4b1def9489bea6bc16439095fa9edd355` (2026-11-26) | Primary source evidence: DEV9/SPEED PIO, `read_eeprom_data`, `SpdGetEthernetID`, SMAP/NETMAN, ATAD |
| `ps2sdk-ports` | `https://github.com/ps2dev/ps2sdk-ports.git` | `6fa2ad36b1d875d70f4a4f7710fe0da7cdb0f70d` (2026-11-23) | Cross-check for USB/FAT and ported components |
| `OPL` | `https://github.com/ps2homebrew/Open-PS2-Loader.git` | `b3a2199795fe89ba7e2dd7b843354472dff2c3eb` (2026-10-12) | Community behavior for SMAP, ATA/HDD, USB, ELF launch |
| `wLaunchELF` | `https://github.com/ps2homebrew/wLaunchELF.git` | `57c20494395a6b9c83930fc678e4419b63189c05` (2026-10-12) | Launcher flow, USB/memory-card, ELF launch |
| `gsKit` | `https://github.com/ps2dev/gsKit.git` | `8ef73d05f022d14b3ded7c70cba670fe333ed61a` | The UI graphics library. `examples/basic` (setup order) and `examples/fontm` (ROM font, alpha equation) are the two files that matter; the installed copy at `/home/user/ps2dev/gsKit` is what links. |

Also in the folder, not repositories: `ee_sim/` (93C46 state-machine model and shims used to test
`ee_write.c` before hardware), `research-scripts/` (the `eeprom_research*.sh` grep scripts from the earlier
source investigation). The installed SDK that actually builds is separate: `/home/user/ps2dev/ps2sdk`.

### 7.2 Toolchain location (decided 2026-12-01)

`/home/user/ps2dev` (730 MB, installed toolchain) and `/home/user/ps2dev-builder` (460 KB, installer scripts)
**stay where they are** and are not research material. Do not move them into `ps2_research`:

- `~/.bash_profile` sets `PS2DEV="$HOME/ps2dev"`, `PS2SDK`, `GSKIT` and the `PATH` entries from that path.
- Both compilers have the install directory compiled in; `-print-search-dirs` reports
  `/home/user/ps2dev/{ee,iop}/lib/gcc/...`, so relocating the folder leaves them unable to find their own libs.
- Installed archives under `ps2dev/gsKit/lib` and `ps2dev/share/ps2-packer` contain absolute
  `/home/user/ps2dev` paths.

`ps2dev-builder` holds no absolute `/home/user` paths, so it *could* move without breaking a rebuild - it is kept
next to its output on purpose. Its `build/` staging area (6.9 GB of `ps2sdk`, `ps2sdk-ports`, `ps2toolchain`,
`ps2client`, `ps2-packer` checkouts and build logs) was deleted on 2026-12-01; rebuilding the toolchain recreates
it. It is never needed for a project build, because the installed toolchain builds the project.

When a new repository is downloaded, add a row here with its URL and commit. Do not create a second manifest
file in the research folder.

### 7.3 EE memory model and the fact struct (measured 2026-12-03)

Every result lives in a static EE `.bss` buffer. Nothing any stage consumes is stored in IOP memory, on the
memory card, on the HDD or on the USB stick - USB is output only. The whole set is about **46 KB of 32 MB**.

| Buffer (`src/main.c`) | Kind | Bytes |
|---|---|---|
| `result_page`, `early_result_page` | 64-aligned DMA pages | 12,288 each |
| `eeprom_dump_page` | dump DMA page | 10,272 |
| `ee_write_page` / `smap_page` | result DMA pages | 208 / 416 |
| `_storage` copies (dump, write, smap, `ata_summary`) | plain globals | 10,272 / 208 / 416 / 32 |

Struct sizes from the EE cross compiler: `p2nd_probe_shm_t` 10,320; `p2nd_eeprom_dump_result_t` 10,272;
`p2nd_ee_write_result_t` 208 (240 with the 16-byte alignment attribute on the SIF page); `p2nd_smap_shm_t`
416; `p2nd_ata_shm_t` 32; `p2nd_capture_t` 44. DMA pages are `aligned(64)`; the EEPROM, write and SMAP pages
are sized from `sizeof(struct)`, not from `P2ND_DMA_SIZE`. `result_page` and `early_result_page` are separate
so an early read cannot be overwritten by the main probe.

**Transfer mechanism, exactly.** The EE zeroes a 64-byte-aligned page and writes back the cache; it passes
the **physical** address (`& 0x1FFFFFFF`) to the IOP module; the module writes its result there; the EE reads
it back through the **uncached alias** (`| 0x20000000`) and copies it into the `_storage` struct. The
`_storage` copy is the authoritative record after the call returns.

**`p2nd_facts_t`** (~200 B, one EE global) is filled once at the end of Check from those copies and is
read-only for every later stage. It carries only the ~35 values a verdict or plan can depend on: adapter
presence, stored words 0..3, the derived word 0, the checksum verdict, the MAC, P3 pass count / agreement /
first difference, dump validation and image SHA-256, write capability / gate reason / actions / counters,
SMAP rc / MAC / link / ARP, and the three HDD summary fields. Register dumps, raw streams, pass tables and
interference counters stay in the evidence structs: the report renders those, and no stage ever reads them.

Two rules: the struct is a **snapshot**, never a live view of hardware; and Fix must re-read the chip and
refuse if it no longer matches (`PLAN_STALE`). Since Phase 4 the process never exits, so `SifIopReset()` at
the start of Check cannot disturb EE `.bss`, and Check's modules (dev9, netman, smap, atad, ps2hdd,
eeprom_dump, ee_write) stay resident for Fix to re-read through `ee_write.irx` without reloading anything.

## 8. Decisions

1. **Build numbers move only when the operator says so.** Current: 0003 (authorized 2026-12-01). See
   `BUILD_NUMBER_POLICY.md`.
2. **Artifact name is always `PS2_NETWORK_DOCTOR.elf`.** No version or build suffix, in any folder.
3. **Only word 0 is ever written by this tool,** and only by the repair path. Words 1..3 are read-only witnesses; a
   change to them is a failure. Widening the write scope is a separate, operator-authorized item (W2X below), not a
   side effect of W2.
4. **The default is read-only.** Repair mode is opt-in per run; verification mode never writes.
5. **When the driver owns the hardware, the probe is read-only.** Whoever owns the hardware owns it exclusively.
6. **A failure code must never discard acquired data.** Status and data are separate outputs.
7. **Inconclusive is a legitimate result.** Never label an unvalidated image validated.
8. **`F:` is read-only.** Never write to it, never copy to it. The operator wipes `F:\PS2_NETWORK_DOCTOR`
   before every run, so the folder holds only the current run's files.
9. **Output file names are frozen and keep `0001`** (`REPORT_0001.TXT`, `EEPROM_0001_0001.BIN`, ...). Operator
   decision 2026-12-01. They are not build identifiers; never derive them from the build number, never rename
   them. Recorded as R40 in `PS2NTDC.md`, and BUG-016 is closed because the names are correct as they are.
10. **No hardware run until the write path is gated.** Operator decision 2026-12-01: while the adapter holds a
    correct word 0, a run must be provably incapable of rewriting it. The risk assessment (section 6.4) shows the
    current code cannot reach a write on this board, but it reaches that conclusion through a value guard rather
    than an explicit read-only mode. Read-only becomes the default (W1 gate) before the next run.
11. **BUG-013 (HDD false negative) is CLOSED (2026-12-02).** The probe now finds the drive:
    `HDD STACK CHECK: PRESENT`, 625,142,448 sectors, one attempt. The report describes the device, not a module
    state, and the module order that boots is untouched.
12. **Write capability is a build-time switch (2026-12-01).** The default artifact is verify-only and its IOP
    module contains no EWEN/WRITE code. A repair is a separate artifact built with `tools/build.sh --repair`, and
    even then it writes only when the EE passes the repair mode character. Two locks, both required.
13. **A verify-only artifact must never be described as "unable to repair".** It is able to *diagnose* a repair and
    says so: it reports what word 0 holds, what the checksum requires and that a repair build is needed.

## 9. Build 0003 work items (authorized)

Order reflects dependency, not importance.

**W1 - R38: read-only verification mode.** Fast path: read words 0..3, print `CHECKSUM GATE: PASSED` with the
effective MAC, no reconstruction, no writes. On failure, print the derived diagnosis without writing.
Touch points: `iop/ee_write/`, `src/main.c` report and screen blocks.
Acceptance: on the repaired adapter, a run reports PASS, `writes=0 ewen=0 ewds=0`, MAC `00:04:1F:71:9B:41`, and
nothing on the console is written.
**Status 2026-12-01: implemented as the write gate (6.5).** The verify artifact reports the checksum result, the
current word and `writes=0 ewen=0 ewds=0`, and its IOP module contains no EWEN/WRITE code. What remains for full
W1 is the one-line `CHECKSUM GATE: PASSED/FAILED` summary on screen and in the report, and printing the effective
MAC in the same block (it is printed by the SMAP block today). Awaiting its first hardware run.

**W2 - R37: general repair path.** Derive `required0 = (w3 - w1 - w2) & 0xFFFF` instead of assuming
`words 1..3 = 711F 419B B6BA`. Refuse and write nothing when words 1..3 are blank or dead. Report the derived
value, current value, resulting MAC and resulting checksum before writing. Write only word 0. Handle refusal,
read-back mismatch and any change to words 1..3 truthfully.
Touch points: `iop/ee_write/ee_write.c`, `ee_write.h`, `src/main.c`.
Acceptance: on the repaired adapter it reports "already correct, nothing written" with `writes=0`; the guards are
provable by test against a synthetic image; the existing Step 1 result is reproducible on a word-0-damaged unit.
**Status 2026-12-01: implemented and verified on hardware** (`8B6EB564...`): the run derived `0400 = B6BA - 711F -
419B` from the chip and wrote nothing. Remaining: exercise the refusal paths on a damaged unit (none available) and a
synthetic-image test.

**W3 - R39: report accuracy.** Label every EEPROM image block with when it was taken and whether it is pre- or
post-repair; put each SHA-256 next to the state it describes; print `NOT MEASURED` and the reason where nothing was
measured; separate expected capability findings from failures. (The file-name item that used to sit here is closed by
operator decision - the names stay as they are, R40; the build identifier in the text is already derived, BUG-014.)
Touch points: `src/main.c` (`append_eeprom_dump_report`, SMAP block, loopback/lap text).
Acceptance: one report, read cold, cannot be misread about which image is which or what was measured.

**W2X - extended write scope (operator directive, 2026-12-01, design not yet agreed).** The operator asked for the
write procedure to be extended beyond word 0 after the risk assessment, using the same safeguards. That is not a
code change to make on assumption: words 1..3 are the adapter's identity and cannot be *derived* the way word 0 can
(word 0 is the free variable of `sum(w0..w2) == w3`; nothing determines words 1..3). Two designs exist and only one
of them is inferential:

1. **Derived word 0 only** (what W2 does): generalises the provenance guard to any self-consistent image and writes
   one word. No identity is invented.
2. **Restore from a known-good image** (the only honest way to rewrite words 1..3): the operator supplies the
   previously exported `EEPROM_0001_0001.BIN`, the module verifies it against the chip it is about to touch, and
   writes the cells that differ. This needs an image-verify path, a per-word diff report and an erase-before-write
   path (a set bit cannot be produced by a plain WRITE), so it is a larger build than W1+W2.

Until the operator picks one, W2X stays a directive with no implementation.

**Closed 2026-12-02:** BUG-013 (HDD probe false negative) is fixed and verified on hardware - the drive is found
(`PRESENT`, 625,142,448 sectors) on the first attempt.

Status (2026-12-01): W1's structural half is DONE and proven on hardware (`7C717876...`: `writes=0`), and W2 is
IMPLEMENTED (`8B6EB564...`): the target is derived per run, the identity words are no longer compared against
memorised values, a blank/dead identity is refused, and a target that would need a bit set is refused as
infeasible. Still open: the on-screen/report `CHECKSUM GATE` summary line, the remaining W3 items (`NOT MEASURED`
sweep, per-image SHA-256 lines), a hardware run of the W2 artifact, and W2X pending the operator's design choice.
The pre-work is complete: tree audit (section 6.3), reproduction gate (section 6.3.1), risk assessment (section 6.4).

**W4 - Wire View UI (operator directive, 2026-12-02).** The product moves from a linear run that ends by shutting
the console down to a persistent shell: five cards (`1 Check`, `2 Inspect`, `3 Diagnose`, `4 Fix`, `5 Exit`), Check
being the gate that loads the modules and collects the facts every other card works from.

Operator decisions taken with the directive:
1. Check is the staging area - modules, probe and dump load/run only when Check runs, and the other cards become
   available as their inputs exist.
2. **All-gsKit.** One owner of the GS and the GIF. `libdebug`/`scr_printf` must not be initialised in a UI build;
   two owners of that hardware fail intermittently, which is unreproducible. The terminal panel is a gsKit text
   panel fed by a line buffer, not a second text system.
3. One artifact, with the write path gated by verdict plus consent (Phase 7), not a separate repair binary.
4. `Exit` must power the console off. No "you may now power off". Already proven on hardware (2026-12-02).
5. Fonts: ROM font (`gsFontM`), larger for card labels, smaller for the terminal, and the smallest for status
   lines under the cards.

Phase status:

| Phase | Content | Status |
|---|---|---|
| 0 | Feasibility: gsKit, libpad, ROM font, power-off | **done** - gsKit installed at `/home/user/ps2dev/gsKit`, `libpad` present, ROM font available, power-off proven |
| 1 | Power-off via `poweroff.irx` + `libpoweroff` | **done and verified on hardware** |
| 2 | Drawing and input core: cards, highlight, terminal panel, SELECT toggle | **done and verified on hardware** |
| 3 | Stage machine and gating (IDLE/RUNNING/DONE/FAILED) | **done** - one-shot gate, cards unlock in dependency order |
| 4 | Real work behind Check; program stays alive | **done and verified on hardware** - Check runs the real pipeline, transcript streams line by line |
| 5 | Fact model, then Inspect renders it | **done and verified on hardware** - screen and `REPORT_0001.TXT` agree line for line |
| 6 | Diagnose verdict engine (`HEALTHY` / `DAMAGED` / `READY_FOR_REPAIR`) | **done and verified on hardware** - `HEALTHY`, Fix greyed out |
| 7 | Fix: consent gate over the write path | **built + simulated, awaiting its first hardware run** - artifact `b3e5564c...`, `build_mode: REPAIR` |
| 8 | Exit: `Shutting Down PS2`, shutdown | shutdown done and verified; card text pending |
| 9 | TV hardening, framebuffer screenshot per run | not started |

New source files (UI builds only, never linked into the diagnostic artifact): `src/ui.h`, `src/ui_gfx.c` (the only
gsKit caller), `src/ui_input.c` (pad edges), `src/ui_term.c` (line-buffer terminal), `src/ui_preview.c`,
`src/ui_preview.h`. Build with `bash tools/build.sh --build-id 0003 --ui-preview`; `main()` returns into
`ui_preview_run()` before any diagnostic call, so `-O2` removes that path and the preview binary contains no
diagnostic strings at all.

**Phase 7 - Fix (built 2026-12-04, artifact `b3e5564c...`, `build_mode: REPAIR`).** The one artifact now carries
the write path, unlocked by three independent conditions: the engine must return `READY_FOR_REPAIR`, the operator
must press `X` on a consent screen that shows the exact plan, and the module must re-read the chip and find the four
words the operator approved (`P2ND_EEW_ERR_PLAN_STALE` otherwise). Success is never reported from the fact that a
write was attempted: the stage re-reads the cell and the checksum before printing `REPAIRED AND VERIFIED`.

Three properties worth stating plainly, because they are the reason this is shippable:

1. **A healthy adapter never reaches the write path.** Fix stays greyed out on `HEALTHY`, so on the repaired adapter
   the only thing this build can do is show the plan is unnecessary.
2. **A verify-only build cannot write even if asked.** Proven on the host by `tests/ee_sim/verify_gate_test.c`, which
   requests a repair on a genuine `FF00` fault and gets `rc == -13`, no EWEN, no program cycle, nothing latched.
3. **The plan is re-derived, never trusted.** The consent token is the four words Diagnose displayed; if the chip
   moved - including by someone else repairing it in between - the write is refused with nothing changed.

Simulations: `bash tools/sim.sh` runs three host suites (repair-capable write path against the 93C46 model,
verify-only refusal, verdict engine on synthetic images). All pass. What the model cannot prove is that the physical
cell accepts a write: weak cells, marginal timing and non-93C46 variants need hardware, which is what the first run
on a genuinely damaged adapter is for. On this adapter the expected result is still `writes=0`.

**A UI preview run writes nothing to the USB stick, by design.** It never loads `usbd`/`bdm`, never initialises
`fileXio` and never generates a report, so an empty `F:\PS2_NETWORK_DOCTOR` after a preview run is correct
behaviour and must not be read as a failure. File output returns with Phase 4, when the diagnostic stage moves
behind the Check card.

**Preview run 1 (2026-12-02, artifact `4a0f6c7f`).** Shell drew correctly on the TV: header, five cards with Check
`RUNNING` -> `DONE` and the loading bar, hint line, terminal panel. Two defects found by the photo and fixed in
`6e59de02` - BUG-024 (terminal lines concatenated, text past the right border) and BUG-025 (no D-pad response, no
way to tell a freeze from correct behaviour). Run 1 also confirmed that a preview cannot write the EEPROM: the
embedded `ee_write.irx` is byte-identical (`34391102...`) to the verify-only module in the diagnostic artifact
`70a772e3`, whose write path was proven closed with `writes=0 ewen=0 ewds=0`.

**Preview run 2 (2026-12-03, artifact `6e59de02`).** FAILED: the TV showed a scrambled picture containing elements
of the OPL theme, not the shell. BUG-026 - the background was only painted at the first `ui_frame()`, so anything
that stalled before it left the launcher's framebuffer on screen, and the run-1 input fix had added two RPC verbs
(`padSetMainMode`, `padPortClose`) that a resident padman may never answer. Fixed in `62c04960` by painting both
buffers immediately after `gsKit_mode_switch()` and by restricting the probe to the three calls proven on this
console.

Build-system notes learned the hard way:
- gsKit needs `EE_LDFLAGS += -L$(GSKIT)/lib`; `EE_LIBDIRS` is not a ps2sdk variable.
- `-lpad` is needed for `padInit`/`padRead`.
- `padman` is loaded from `$(IRX_DIR)`, added via `IRX_MODULES += padman` under the `ifdef UI_PREVIEW` block. Do
  **not** also add `src/padman_irx.o` to `EE_OBJS`: the `patsubst` on `IRX_MODULES` is expanded lazily, so padman
  is emitted twice and the link fails with `multiple definition`.
- `make clean` removes `src/padman_irx.c` explicitly, because the generic `patsubst` clean line is empty when
  `UI_PREVIEW` is not passed, and a leftover generated `*_irx.c` trips the rule-33 fingerprint guard.
- A preview loader must treat `rc == -200` from `SifExecModuleBuffer()` as success (loadcore refusing a duplicate).
  wLaunchELF usually leaves `sio2man`/`padman` resident, so the first real run would otherwise print
  `LOAD FAILED` for modules that are present and working.
- The build script refuses to build when the manifest for that `--build-id` already exists (memory #92): move
  `manifests/v1.0.0-build-0003.json` to `/tmp/` before each rebuild.

### 9.1 Phase records and stage logging (2026-12-03)

**UI stage record on USB (added 2026-12-03, operator request)**

- **File:** `STAGES_0001.TXT`, rewritten whole every time a stage finishes. Sections are
  `===== STAGE: <name> =====` followed by that stage's transcript, exactly the lines the panel showed
  (wrapped lines stay wrapped, so the file and the screen cannot disagree).
- **Why:** inspecting a television photograph for a verdict is slow and misreading-prone; a text file on the
  stick can be read directly. Until this change only Check produced a file (`REPORT_0001.TXT`).
- **Bound:** each stage keeps up to 24 KB of text (whole file 64 KB). Overflow is stated in the file as
  `[transcript truncated: ...]` rather than silently dropped.
- **Best effort:** no stick, no `detected_root` or a write failure only loses the log; it never affects a verdict.
- **Not a substitute for `REPORT_0001.TXT`:** the report stays the authoritative Check evidence. `STAGES_0001.TXT`
  is the record of what the later stages printed, including Diagnose's verdict and Fix's refusals.
- **Consequence:** no code change. `R40` in `PS2NTDC.md` records the rule so no future session "fixes" it again.
  The build identifier lives in the report text (BUG-014, done), the manifest and the banner - never in a file
  name.

**Phase 4 - Check runs the real diagnostics - IMPLEMENTED 2026-12-03, awaiting run 11**

- **What changed:** the whole proven sequence left `main()` and became `p2nd_pipeline_run()` in `src/main.c`.
  Ctrl flow is now: `main()` -> `ui_preview_run()` -> Check card -> `p2nd_pipeline_run()` -> back to the shell, which
  offers Inspect / Diagnose / Fix / Exit. Nothing about the work changed - same order, same modules, same probe, same
  EEPROM suite, same report. The tail that used to power the console off and auto-launch wLaunchELF is gone from the
  pipeline; power-off now belongs to the Exit card only.
- **Screen:** a UI build skips `init_scr()` entirely (gsKit owns the GS/GIF). `scr_log_printf()` - the single funnel every
  diagnostic message already went through - now routes to the UI terminal panel instead of libdebug, so the transcript
  in the panel *is* the diagnostic log.
- **Progress:** `p2nd_pump()` is called at five phase boundaries (modules, HDD, network probe, EEPROM, USB/report) and
  draws one frame each time, so the Check bar advances on real work. `ui_pipeline_pump()` maps the pipeline's 5 phases
  into slices 4-6 of the six-slice bar.
- **Pad after IOP reset:** the pipeline resets the IOP, which removes the ROM pad modules Check loaded first. Check now
  reloads `rom0:SIO2MAN`/`rom0:PADMAN` and calls `ui_input_reset()` so the existing 2-second retry path re-establishes
  the controller without a reboot.
- **Build change:** gsKit and the UI objects are linked into every build now (the shell is the entry point).
  `--ui-preview` no longer selects the UI; it only compiles out the pipeline (`P2ND_UI_PREVIEW`).
- **Files still written to USB for now**, per operator instruction: reports and dumps stay until the final product
  pulls everything from RAM. Operator also flagged that the set of EEPROM facts kept for later stages must be pruned
  later - recorded, not acted on yet.

**Run 11 result (2026-12-03, artifact `6e1aa2f8`) - Phase 4 works, two presentation defects**

Verified from `F:\PS2_NETWORK_DOCTOR`: report saved, HDD present (625,142,448 sectors, 1 attempt), EEPROM word 0
`0400` with checksum `B6BA` MATCH, `writes=0 ewen=0 ewds=0`, EEPROM image `9982284d...b23c9` byte-identical to every
post-repair run, all eight files written and read back. Two defects reported:

- **BUG-036 (Medium) - controller powered off/on during Check.** Check loaded `rom0:SIO2MAN`/`rom0:PADMAN` early for
  the controller step, then the pipeline called `SifIopReset()` and wiped them; Check reloaded them afterwards. The
  controller light therefore came on, went off, and came back on. Fix: the pipeline runs FIRST (it is what resets the
  IOP); pad modules are loaded only after it returns, exactly once, and the handshake follows. Check step order is now
  display -> font -> pipeline -> pad modules -> controller -> summary.
- **BUG-037 (Low) - transcript arrived in chunks.** Every diagnostic line already reached the terminal buffer, but a
  frame was only drawn at the five phase boundaries, so a whole phase of text appeared at once. Fix:
  `ui_pipeline_tick()` is called once per logged line and draws a frame every third line with a ~16 ms pause, so the
  transcript streams the way the non-UI build did.

Rebuilt: `827222e838981096b378042fcc492695aba60a090b066f534e09089573c2edc0`, 2,310,164 B, build `0003`,
`build_mode: VERIFY`, `repair_enabled: 0`, `2026-12-03T03:43:27Z`.

**Run 12 result (2026-12-03, artifact `827222e8`) - Phase 4 CLOSED**

Operator confirmed the transcript now flows one line at a time, as in the UI-less build. Report verified on USB:
HDD present, EEPROM `0400` / checksum OK / `writes=0 ewen=0 ewds=0` / image `9982284d...b23c9` unchanged,
`ARP REPLY CONFIRMED: 192.168.1.1 at A0:B1:C2:D3:E4:F5 answered our request, addressed to our station address`,
`VALIDATION GATE: VALIDATED (3 passes agree, image not blank)`, all eight files written.

Note on run 11 vs 12: run 11 landed on the weaker `frames arrived after we transmitted` verdict purely because the
frame capture keeps only the first four frames and the ARP reply arrived after them. Run 12 captured the reply. The
verdict difference is evidence-window size, never a connection state.

**Next: Phase 6 - Diagnose (the verdict engine).**

**Phase 5 - fact model + Inspect - PROVED ON HARDWARE 2026-12-03 (run 13)**

Design decisions (operator): every module and every result stays exactly as it is; only the stages are restricted
to the relevant subset. No UI redesign - Inspect prints into the existing terminal panel.

- `src/p2nd_facts.h` / `src/p2nd_facts.c`: `p2nd_facts_t` (~200 B in EE `.bss`) holds the ~35 values any verdict
  can depend on. `p2nd_facts_fill()` derives them from the `_storage` structs that already exist - no IOP call,
  no hardware access, no file, no serialization.
- Evidence stays where it is (probe page, dump page, ee_write page, smap page, ata summary) and the report keeps
  rendering it. The snapshot deliberately does not copy register dumps, raw streams or pass tables: that is how
  screen and file would start to disagree.
- `p2nd_facts_append()` renders the RUN SUMMARY block once; it is appended to `REPORT_0001.TXT` and printed by
  the Inspect card, so the two are the same bytes by construction.
- `main.c` exposes the evidence through five read-only accessors, so nothing outside can mutate what Check
  recorded. Rule recorded in the header: the snapshot is a **snapshot**, and Fix must re-read the chip and refuse
  if it no longer matches.
- Analysis of what is consumed, with measured struct sizes: section 7.3 below.

Run 13 result: the Inspect card printed the same summary the report carries - words `0400 711F 419B B6BA`,
derived `0400`, `MATCH`, station address `00:04:1F:71:9B:41`, `VALIDATED`, image `9982284d...b23c9`, SMAP `rc=0
link=UP`, ARP reply addressed to us, HDD present/625142448/formatting YES - and EEPROM untouched
(`writes=0 ewen=0 ewds=0`). It also exposed BUG-038 and BUG-039 below.

## 10. Build and run history

| Run | Artifact | Result |
|---|---|---|
| Build 0001 runs | `D2110B8B...` | EEPROM dump validated; pre-repair image `a48ff2e7...`; word 0 `FF00`; MAC `00:FF:1F:71:9B:41` |
| 0002 Phase A, run 1-5 | `958967BB...`, `82DB4FAF...`, `5FF02AE5...` | instrument defects found and fixed; driver no longer resets the PHY |
| 0002 Phase A, run 6 | `01431AE0...` | `ARP REPLY CONFIRMED`; two hosts answered `00:04:1F:71:9B:41`; `TX-OCTETS=640` |
| 0002 Step 0 | `306d35ff...` | write/erase/read-back on word 63 PASS; MAC words untouched |
| 0002 BUG-012 pass | `e91dfad8...` | report text corrected |
| 0002 Step 1 | `2c231ddd...` | module wrote word 0 and word 63; `writes=2 erases=1` |
| 0002 Step 1 final | `489e3809...` | word 63 probe removed; `writes=1 ewen=1 ewds=1`; word 0 `FF00` -> `0400`; checksum MATCH |
| Real-world use, 2026-12-01 | `489e3809...` | PS2 online with NFS UG2 and RE Outbreak 1 & 2; HDLGameInstaller to internal HDD |
| 0003 reproduction gate | rebuilt tree == `489e3809...` | fingerprint `d142e0b9...` and size identical; 9 bytes differ, all inside the build timestamp (section 6.3.1) |
| 0003 audit fixes (first 0003 artifact) | `911062BA...` | BUG-014/015/017 fixed; embedded ID 0003; Windows and Linux copies hash-identical |
| 0003 write gate | `7C717876...` | verify-only build: 0 write-path identifiers in the preprocessed module, module 3,097 B vs 4,505 B repair; `repair_enabled: 0`; ran clean on hardware |
| 0003 W2 derived `required0` | `8B6EB564...` | verify build: still 0 write-path identifiers, module 3,113 B vs 4,473 B repair; both modes compile without new warnings; built, not run |
| 0003 verify run, 2026-12-01 cold boot | `7C717876...` | PASS on all checkpoints: `writes=0 ewen=0 ewds=0`, word 0 `0400` checksum MATCH, `write path: CLOSED`, build 0003 labels, before/after image labels, image `9982284d`, `smap rc=0`, `ARP REPLY CONFIRMED`. Evidence: `Build 0003/runs/2026-12-01_build0003_verify_gate/` |
| 0003 W2 build, 2026-12-01 | `8B6EB564...` | derived `required0`, blank-identity and not-feasible refusals added; verify build still contains no write path; built, not run |
| 0003 W2 hardware run, 2026-12-01 cold boot | `8B6EB564...` | PASS: derivation printed `0400 = B6BA - 711F - 419B`, `writes=0 ewen=0 ewds=0`, image `9982284d` byte-identical to the previous run, `smap rc=0`, ARP confirmed. Evidence: `Build 0003/runs/2026-12-01_w2_derived_target/` |
| 0003 power-off build, 2026-12-02 | `2C779CC1...` | Wire View Phase 1: `poweroff.irx` embedded and loaded, `libpoweroff` linked, exit now calls "stop USB mass -> close PFS -> DEV9 off (bounded) -> poweroffShutdown()". wLaunchELF relaunch kept only as a visible fallback. Built clean, build ID 0003, VERIFY mode. **Not yet run** |
| 0003 UI shell builds, 2026-12-02/03 | `4a0f6c7f`, `6e59de02`, `62c04960`, `adbd5f1e`, `c510575c` | Phases 2-4: cards, terminal, pad handshake, one-shot gating, Check wired to the real pipeline; BUG-024..BUG-037 found and fixed |
| 0003 fact model + Inspect, 2026-12-03 | `79caecd3`, `6fa93ea6`, `dd9307fb` | Phase 5: snapshot; BUG-038 (slot-vs-address compare invented disagreement), BUG-039, BUG-040 (ARP tally only saw four frames) |
| 0003 verdict engine, 2026-12-03/04 | `ad6841ac`, `648f79df`, `651f05f8`, `62b69900` | Phase 6 + chain audit: `HEALTHY`, Fix greyed, `writes=0`; BUG-041..BUG-045 |
| 0003 Phase 7 Fix, 2026-12-04 | `b3e5564c...` | `build_mode: REPAIR`, `repair_enabled: 1`. Consent gate, re-read/re-derive, write, read-back verify. Host simulations `tools/sim.sh` all pass. Run 19 on hardware: `write path: OPEN (this build)`, `word 0 action: not attempted (Check is read-only)`, `neighbours: not evaluated`, `HEALTHY`, Fix greyed, `writes=0`, image `9982284d`. BUG-046/047 proven fixed on hardware; BUG-049/050 found in the report text. Evidence: `runs/2026-12-04_phase7_gate/` |
| 0003 wording pass, 2026-12-04 | `c3ca17a1...` | BUG-049 (dump heading claimed a repair this boot) and BUG-050 (hypothesis printed on a chip already correct). No measurement moved. |
| 0003 consent rehearsal, 2026-12-04 | `d8613c0e`, `4b1076c9` | Modal box proven on hardware: static `WARNING / Repair Now?`, NO default, UP/DOWN only, TRIANGLE keeps the plan, YES `REFUSED`. BUG-051..BUG-063 closed. Evidence: `runs/2026-12-04_consent_static_box/` |
| 0003 **RELEASE** (feature complete), 2026-12-04 | `2ff68b2f8ccee4759218bfe71fd1afe0a4a4043b75dda05e2869dc721b5f1ca5` | 2,420,240 B, `build_mode: REPAIR`, `repair_enabled: 1`, fingerprint `455db3c9`. Real Check pipeline (UI guard removed), real verdict engine, real label-checked repair path, consent, write, read-back verify, `RECEIPT_0001.TXT`. **Run 20 passed on hardware with this exact binary** (healthy adapter: pipeline ran, Inspect/Diagnose correct, Fix grey, BUG-066/067 fixes visible, all export digests unchanged); `runs/2026-12-04_release_run20_2ff68b2f/` holds the binary. `tools/sim.sh` passes |
| 0003 BUG-069 text fix, 2026-12-05 | `15fe163d` | `phy0_row()` prints the PHY register row only when a PHY really answered; dead `MDIO timeouts` clause removed (counter never incremented); LINK cross-reference now points at `SMAP MAC SIMULATION`; screen branch no longer says `no valid ID response` for a probe that never ran. 2,420,624 B, `REPAIR`, fingerprint `9dd1d7a4`, sim.sh all pass. **Verified on hardware, run 22** |
| 0003 BUG-020 text fix, 2026-12-05 | `5823fd30` | `init_usb_stack()` no longer prints `module returned nonzero status`: positive start = `(already running, expected)`, negative start = `start FAILED`, negative id = `FAILED to load`; report `MODULES:` gains `(start=1 on a resident module = already running)`. 2,420,516 B, `REPAIR`, fingerprint `dfc3acfd`, sim.sh all pass. **Verified on hardware, run 23** |

Retained evidence folders: `Build 0002 - (READ ONLY)/runs/2026-11-30_step0_probe/`,
`Build 0002 - (READ ONLY)/runs/2026-11-30_step1_word0_write/` (copied into `Build 0003/runs/`).

Build 0001 first build, 2026-11-27 (from the retired `BUILD_0001_TIMESTAMPS.md`, the only facts in it that were
still true; its ELF `1ae28552...` and fingerprint `4e7a76e7...` were a superseded intermediate, not the frozen
artifact). Three compiler-level defects were fixed to get that first build through:
1. `iop/eeprom_dump/eeprom_dump.c` - `#undef` of `SPD_R_PIO_DIR` / `SPD_R_PIO_DATA` with no redefinition broke
   the build; the `#undef`s were removed so `speedregs.h` definitions apply.
2. `src/main.c` - a `static const struct` array initialized with member pointers is rejected by C89; it became a
   runtime-initialized array.
3. `tools/build.sh` - `p2nd_build_info.h` redefined `P2ND_TEST_CATEGORY`, already in `probe_shm.h`; an `#ifndef`
   guard was added to the template.

## 11. Next action

**This section is the only live to-do list in the project.** There is no separate checklist, plan or tracker file.

The healthy adapter is a closed case: the current artifact is run-verified (11.1) and every known report or screen
defect is closed (6.2). What remains cannot be finished on this console.

1. **Exercise Fix on a damaged adapter.** The shipped build (`5823fd30`) contains a real writer, but no damaged chip
   has ever been presented to it: the path is proved against the 93C46 wire model and by equivalence with the
   Build 0002.4 writer that repaired this adapter. Procedure and expected output: 11.2. This is the largest piece of
   unproven ground in the product.
2. **Chip survey.** Every proven write is one 93C46 in one adapter revision. 93C56/93C66 use a 7-bit address field,
   so the same frame reaches a different cell. Operator is surveying revisions; until that closes, the tool must not
   claim to handle them (11.3).
3. **Erase policy.** A target requiring a `0 -> 1` bit is refused as `NOT_FEASIBLE` because a 93C46 program cycle
   only clears bits. Decide whether to add `ERASE -> WRITE -> read-back` (11.3).
4. **Identity-dead path.** Words 1-3 blank or contradictory are refused correctly on the host model; that refusal has
   never run against real hardware (11.3).
5. **README.** Nothing currently tells a stranger what the tool is, what Fix does to their EEPROM, and what it refuses
   to do. Minimum: one page, shipped beside the ELF.
6. **BUG-022**, the one open defect in 6.1: `load_module()` still trusts `SifSearchModuleByName()`. BUG-020 removed the
   misleading report line it produced, not the false positive itself.
7. **W3 remainder and Phase 9 TV hardening.** Per-image SHA-256 is in the dump block and the `CHECKSUM GATE`
   summary line is in the snapshot; what is left is cosmetic.

Do not rely on the script to pick the ID. The Linux build tree is kept source-only (no `manifests/`, no `staged/`,
no `.o`/`.irx`/`.elf`), so `build.sh` has nothing to count and would fall back to a default; always pass
`--build-id 0003`. The manifest the build produces is copied to `Build 0003/manifests/` and then removed from the
Linux host with the rest of the build products.

Build 0003 must never write to `Build 0002 - (READ ONLY)`, `Build 0001 - (READ ONLY)` or
`Build 0034 - OLD (READ ONLY - RETIRED - DEFUNCT)`.

### 11.1 Current artifact and its evidence

`PS2_NETWORK_DOCTOR.elf` - 2,420,516 B, SHA-256 `5823fd30f1676375802c3eb96002d8b3cd838ac8a2901863e56070f1c9cf5af7`,
build 0003, `build_mode: REPAIR`, `repair_enabled: 1`, source fingerprint `dfc3acfd`. The only delta against
`15fe163d` (run 22) is the BUG-020 branch in `init_usb_stack()`: three-way load result
(`FAILED to load` / `start FAILED` / `already running, expected`) and the report annotation
`(start=1 on a resident module = already running)`. **Run 23 passed on hardware with this exact binary**
(`runs/2026-12-05_run23_5823fd30/`): `bdm id=42 start=1 (already running, expected)` on screen and in the
stage log, report `MODULES:` line annotated, no `nonzero status` anywhere, 521 lines, BIN `9982284d`,
X8 `10ae008f`, TXT `29a5fbaf` unchanged from runs 20-22. Its predecessor `15fe163d`
(run 22, `runs/2026-12-05_run22_15fe163d/`) carried the BUG-069 fix: report line 13
`PHY RESPONDERS: 0 (non-responder errors 0) - NOT PROBED: ...`, line 14 `PHY0: not probed (SMAP owns the
PHY/MDIO interface)`, line 17 `see SMAP MAC SIMULATION`, screen `PHY: not probed (SMAP owns the
PHY/MDIO interface)`.

- Run 20 (`runs/2026-12-04_release_run20_2ff68b2f/`): full pass with `2ff68b2f`.
- Run 21 (`runs/2026-12-05_run21_8cd583fa/`): full pass with `8cd583fa`; every value and EEPROM digest
  identical to run 20. The only difference between the two runs was ambient LAN traffic inside the passive
  window - one IPv4 broadcast seen in run 20 and not in run 21. Not a code decision; the report prints counters
  for exactly that reason.
- Run 22 (`runs/2026-12-05_run22_15fe163d/`): BUG-069 fix seen on screen and in the report - `PHY0: not probed
  (SMAP owns the PHY/MDIO interface)`, LINK pointing at `SMAP MAC SIMULATION`, no `no valid ID response`. 521
  lines, no TRUNCATED, BIN `9982284d`, X8 `10ae008f`, TXT `29a5fbaf` - all identical to runs 20 and 21.
- Run 23 (`runs/2026-12-05_run23_5823fd30/`): BUG-020 fix seen - `bdm id=42 start=1 (already running, expected)`
  on screen and in the stage log, report `MODULES:` line annotated, no `nonzero status` anywhere. Same 521 lines
  and same three digests.
- `tools/sim.sh` passes all three suites on current source (`ALL PASS: 0 failure(s)`).

### 11.2 Acceptance test when a faulty adapter appears

1. Cold boot the release ELF. Check -> Inspect -> Diagnose. Expect `READY FOR REPAIR` with the derived target.
2. Fix, enter the label address, consent YES. Expect EWEN / WRITE / EWDS, read-back, `REPAIRED AND VERIFIED`,
   and `RECEIPT_0001.TXT` written and read back.
3. Power-cycle (DEV9 caches the EEPROM at init, so a same-boot SMAP read still shows the old word 0).
4. Re-run Check: `SMAP MAC SIM rc=0`, `link=UP`, `ARP REPLY CONFIRMED`, word 0 = `0400` and its own checksum.
5. Archive the run folder under `runs/`; the console overwrites `REPORT_0001.TXT` every run.

### 11.3 Decisions waiting on the operator

- **Erase path (Tier 3).** A chip whose target needs a `0->1` bit is refused (`NOT_FEASIBLE`) because a 93C46
  program cycle only clears bits. Adding `ERASE -> WRITE -> read-back` would fix that class, at the cost of
  the first operation that can leave a cell blank if power is lost mid-cycle. Ship it, or keep refusing?
- **Chip variants.** Everything proven is one 93C46 in one adapter revision. 93C56/93C66 change the address
  width (6 vs 7 bits) and timing, so the same frame lands on a different cell. Operator is doing the survey.
- **Build 0004.** Scope and ID bump only on explicit instruction; until then the ID stays 0003.
- **Identity-dead path** (words 1-3 blank or contradictory): the engine refuses it correctly on the host
  model, but it has never run against real hardware. Keep as refusal-only, or exercise it on a faulty chip?

### 11.4 Operating rules that stay in force

- `F:\` is read-only for the agent in both directions. The operator moves ELFs onto the stick; the agent only
  reads reports from it, and the operator wipes `F:\PS2_NETWORK_DOCTOR` before each run.
- Every shipped artifact must pass `tools/sim.sh` (write path vs the 93C46 model, verify-gate refusal, verdict
  engine + sweep). A build that has not passed it is not a candidate.
- Build 0002 stays frozen as the build that repaired this adapter: `489e3809...`, 1,888,612 B.

## 12. Fix refusal order

**Refusal order matters when reading a result.** There are *two* refusals, and which one you see depends on the
build. In a VERIFY build the EE never calls the module: `p2nd_fix_apply()` is compiled with `P2ND_REPAIR_BUILD`
off and returns `P2ND_EEW_ERR_GATE` itself, so the console prints `NOT WRITTEN - this artifact has no write path`
and no `ewen`/`writes` counters appear anywhere. The module's own ordering (consent token compared before the
capability gate) is only reachable in a REPAIR build, where a stale plan yields `PLAN_STALE`. Confirmed on hardware
by the run archived in `runs/2026-12-04_pre_rehearsal_snapshot/` - an earlier prediction of `PLAN_STALE` for the
rehearsal was wrong for exactly this reason. Read the refusal that came back, not the one you expected.

## 13. Maintenance rules for this file

- Update on every material change: state, defect, decision, build, run, or next action.
- Never invent evidence. Quote real hashes, sizes and outputs.
- Keep the defect register current. A new defect goes in 6.1; when it closes, retitle it with its status and move it
  to 6.2.2, and add one line to the 6.2.1 register. Never reuse a `BUG-NNN`, never delete a resolved entry.
- Keep `PROJECT_MASTER.md` the only live project-state document. No extra trackers, notes or logs.
- The `.md` folder holds **exactly three files**: `PROJECT_MASTER.md`, `PS2NTDC.md`, `Breakthrough.md`. Any other
  document is merged into whichever of the three fits and then deleted - state and to-do lists here, rules in
  `PS2NTDC.md`, mechanisms and evidence in `Breakthrough.md`.
- Formatting matches `PS2NTDC.md`: plain ASCII (`-`, `...`, `section N.N`, never typographic dashes, ellipses or
  section signs), LF line endings, one blank line between blocks, no trailing whitespace, prose wrapped near 118
  columns, tables and code lines exempt, heading depth equal to numbering depth (`## 6.`, `### 6.1`, `#### 6.2.1`).
- Before ending a session, record the current state and the next concrete action here.
