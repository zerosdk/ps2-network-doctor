# PS2 Network Doctor

**Release: v1.0.0 (build 0003)** - the binary prints `PS2 NETWORK DOCTOR v1.0.0 (build 0003)`.

A PlayStation 2 homebrew diagnostic and repair tool for the **Network Adaptor**
(SCPH-10281 and friends) - the Ethernet + modem expansion most fat PS2s need for
online play.

It exists for one specific, common failure: the adaptor's 93C46 EEPROM holds a
6-byte MAC address in words 0-2 and a 16-bit integrity checksum in word 3. On
many adaptors word 0 is left at its erased value `FF00`, the checksum
(`w0 + w1 + w2 == w3`) no longer matches, and the stock `smap` driver rejects
the hardware - the console then behaves exactly as if no network adaptor were
installed. The tool reads the EEPROM, explains what it found, and can program
the single missing word.

## What it does

| Card | Purpose |
|---|---|
| **Check** | Read-only survey: three independent EEPROM read passes compared byte for byte, checksum verification, MAC validation, `smap` driver status, live ARP probe, HDD detection |
| **Inspect** | All 64 EEPROM words, read-back agreement, whether the write path is open |
| **Diagnose** | Verdict engine: `HEALTHY`, `READY FOR REPAIR`, `DAMAGED`, `NO ADAPTER`, `UNKNOWN` |
| **Fix** | Guarded write of word 0 (only offered when the verdict allows it) |
| **Exit** | Saves the report, then powers the console off |

Everything is navigated with a DualShock 2 on the TV; no PC is needed at run
time. A full report and a per-stage transcript are written to a USB stick.

## Safety model

- **One word, one direction.** Only EEPROM word 0 is ever written. Words 1-3
  (the rest of the MAC and the checksum) and word 63 are never touched.
- **Derived, not assumed.** The value to program is computed from the checksum
  identity, never hard-coded.
- **No erase.** A 93C46 write can only clear bits. A target requiring a 0 -> 1
  transition is refused, because doing it would mean issuing an ERASE on a chip
  whose cell layout has not been surveyed.
- **Three gates.** The write only runs when the verdict is `READY FOR REPAIR`,
  the operator confirms on screen, and a fresh re-read of the four words matches
  the plan that was approved.
- **Proof, not optimism.** A repair is only reported after the post-write
  read-back. If the read-back does not match, the tool says so.

## Status

Honest version:

- Read path, report, UI and verdict engine: verified across 20+ runs on real
  hardware (a stock SCPH-10281 with a `FF00` word 0) and in host simulations.
- Write path: implemented, model-tested bit for bit against 93C46 timing and
  programming rules, and gated as described above - but it has **not yet been
  fired at a genuinely damaged chip** in this code base. Treat the first repair
  as an experiment.
- Only the 93C46 is supported. 93C56/93C66 variants (7-bit addressing) would
  interpret the same bit stream differently and are out of scope until surveyed.

If you do run it: cold-boot the console for every test, and keep the USB stick
in place if you want the reports.

## Building

You need [ps2sdk](https://github.com/ps2dev/ps2sdk), [gsKit](https://github.com/ps2dev/gsKit)
and the `ps2dev` toolchain. The build host is Linux or WSL.

```bash
export PS2DEV=/usr/local/ps2dev
export PS2SDK=$PS2DEV/ps2sdk

./tools/build.sh --build-id 0003              # verify-only artifact
./tools/build.sh --build-id 0003 --repair     # artifact with the real writer
./tools/sim.sh                                # host-side test suites
```

`--build-id` is required in practice: without it the script auto-increments
from `manifests/`, which is a trap for a fresh clone. The verify-only build has
no `EWEN`/`WRITE`/`EWDS` code compiled into the IOP module at all; `--repair`
compiles it in and the manifest records `repair_enabled: 1`.

Output is `PS2_NETWORK_DOCTOR.elf`, launched with wLaunchELF, FreeDVDBoot or any
other ELF loader.

## Layout

```
src/         EE side: UI, facts model, verdict engine, report writer
iop/         IOP modules: probe, eeprom_dump, ee_write, smap_diag, atad, hdd_probe
tests/       Host tests that run without a console (sim.sh)
tools/       build.sh, sim.sh
.md/         Design and engineering notes, including the repair write-up
```

## License

The original code in this repository is MIT licensed - see `LICENSE`.

It links against third-party PS2 libraries: `ps2sdk` (Academic Free License 2.0)
and `gsKit` (LGPL 2.1). `iop/smap_diag/` and `iop/atad/` are derived from ps2sdk
and keep their original license files and provenance notes. See `NOTICE` before
redistributing a built ELF.
