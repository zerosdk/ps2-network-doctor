# Diagnostic SMAP 2.26.0

Source: PS2SDK `iop/network/smap`, repository commit
`329e2bb43287e16af16c4dde1c614e2662c24468` (2026-10-12).
The reference module identifies itself as `Version 2.26.0`.
License: Academic Free License version 2.0; see `LICENSE` and source headers.

## Build 0029 instrumentation

The only functional source change is in `main.c`: when `smap_init()` returns a
negative result, `_start()` returns that result instead of replacing every such
result with `MODULE_NO_RESIDENT_END` (`1`). This lets the EE report distinguish
checksum failure (`-5`), FIFO/EMAC initialization failures, and other negative
paths through `SifExecModuleBuffer`'s `start_rc` output.

All PHY, EMAC, FIFO, EEPROM, DMA, link, and packet behavior is unchanged from
the reference driver. No EEPROM-write capability is added.
