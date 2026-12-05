/*
 * eeprom_dump.h - Build 0001 EEPROM read-only dump suite (P1-P7)
 *
 * IOP module that reads the 93C46/93C66 EEPROM using SPEED PIO bit-bang with
 * READ opcode 10 only. No EEPROM writes, erases, or programming are ever
 * performed. PIO direction/data are saved/restored around every pass.
 *
 * Follows the same register access pattern as ps2dev9.c's read_eeprom_data()
 * and probe.c's eeprom_read_words_mode(): uses SPD_R8() macro with
 * SPD_REGBASE constant (IOP-side, 0xb0000000), matching the existing codebase.
 *
 * Section 2.3.4: all new PIO writes go through wr_spd_pio_dir() /
 * wr_spd_pio_data() wrapper functions.
 *
 * Section 5: Dual-phase clock ee_clock_bit(d):
 *   DATA=CS|SK (DI low); wait d; sample DO bit 4 = S1;
 *   DATA=CS (DI low); wait d; sample DO bit 4 = S0.
 *
 * Section 6 P1/P2/P2-D10: CS held throughout stream (one READ command,
 * one initial dummy zero, 3072 data clocks, no new commands between words).
 * P3/P4/P6: preserved 0034 independent-address engine (SDK single-phase
 * sequence per address, CS pulse per address).
 *
 * Section 7 raw stream samples: 3,072 S1 bits packed MSB first (384 bytes),
 * then 3,072 S0 bits packed MSB first (384 bytes) - contiguous per stream.
 * Lap A (words 00-3F), Lap B (next 64), Lap C (next 64) tracked per stream.
 */

#ifndef P2ND_EEPROM_DUMP_H
#define P2ND_EEPROM_DUMP_H

#include <tamtypes.h>

/* EEPROM READ opcode 10 (never WRITE/ERASE/EWEN/EWDS/WRAL/ERAL) */
#define P2ND_EEPROM_OP_READ 0x2u

/* S1 / S0 bit masks (stored separately, never averaged) */
/* Convention: ee_clock_bit() returns bit 0 = S1, bit 1 = S0 */
/* These constants are not used in code; defined here for documentation only */

/* Addresses 00-3F for 64-word device; P4 extends to d=50/d=200.
 * Defined in probe_shm.h as well; guard here to avoid redefinition
 * when main.c includes both headers. */
#ifndef P2ND_EEPROM_MAX_WORDS
#define P2ND_EEPROM_MAX_WORDS 64
#endif

/* P1/P2/P2-D10 stream laps: 3 laps x 64 words x 16 bits */
#define P2ND_STREAM_LAPS 3
#define P2ND_STREAM_WORDS 64
#define P2ND_STREAM_BITS_PER_WORD 16
#define P2ND_STREAM_TOTAL_BITS (P2ND_STREAM_LAPS * P2ND_STREAM_WORDS * P2ND_STREAM_BITS_PER_WORD)

/* Raw stream samples: 3,072 S1 bits + 3,072 S0 bits per stream = 384 bytes each */
#define P2ND_STREAM_RAW_BYTES (P2ND_STREAM_TOTAL_BITS / 8)

/* P3: three independent-address passes at d=10 */
#define P2ND_P3_PASSES 3

/* P4: two independent-delay reads */
#define P2ND_P4_DELAYS 2

/* P6 order runs */
#define P2ND_P6_ORDER_RUNS 4

/* P7: x8 test, 3 passes over addresses 00-7F */
#define P2ND_P7_PASSES 3
#define P2ND_P7_ADDRS 128

/* Interference tracking */
#define P2ND_MAX_INTERFERENCE 16

/* S1/S0 mismatch tracking per stream */
#define P2ND_MAX_MISMATCHES 16

/*
 * Result structure. Each IOP-side pass writes into its own field set.
 * S1 and S0 bit values are stored separately in their own fields; the
 * report generator never averages or votes between them.
 *
 * Total size 10272 bytes (0x2820), identical on the EE and IOP compilers:
 * 3 x 768-byte raw stream pairs, 3 x 64-word P3 tables, 3 x 128-word P7
 * tables and the small scalar blocks. The EE-side page is sized from
 * sizeof(this struct), not from P2ND_DMA_SIZE.
 */
typedef struct {
    /* P1: continuous stream at d=1 */
    u32 p1_stream_clock_count;
    u32 p1_stream_word_count;
    u32 p1_stream_s1_bits;   /* S1 bit samples (never averaged) */
    u32 p1_stream_s0_bits;   /* S0 bit samples (never averaged) */
    u32 p1_stream_rc;
    u8  p1_saved_dir;        /* saved PIO_DIR for stream restore */
    u8  p1_saved_data;       /* saved PIO_DATA for stream restore */
    u8  p1_s1_raw[P2ND_STREAM_RAW_BYTES];  /* raw S1 bits, packed MSB first (384 bytes) */
    u8  p1_s0_raw[P2ND_STREAM_RAW_BYTES];  /* raw S0 bits, packed MSB first (384 bytes) */
    u32 p1_s1_mismatch_count;              /* S1!=S0 mismatch count */
    u32 p1_s1_mismatch_pos[P2ND_MAX_MISMATCHES];
    u32 p1_s0_mismatch_pos[P2ND_MAX_MISMATCHES];
    /* Lap comparison (section 7): Lap A=words 00-3F, B=next 64, C=next 64 */
    u8  p1_lap_agree[3];                   /* lap B==A, lap C==A, lap C==B */
    u32 p1_first_diff_word[3];             /* first differing word index per lap pair */
    u32 p1_first_diff_val_a[3];            /* value from lap A at first diff */
    u32 p1_first_diff_val_b[3];            /* value from lap B at first diff */
    u32 p1_first_diff_val_c[3];            /* value from lap C at first diff */
    u8  p1_wrap_observed;                  /* WRAP: OBSERVED if laps repeat */

    /* P2: continuous stream at d=2 */
    u32 p2_stream_clock_count;
    u32 p2_stream_word_count;
    u32 p2_stream_s1_bits;
    u32 p2_stream_s0_bits;
    u32 p2_stream_rc;
    u8  p2_saved_dir;
    u8  p2_saved_data;
    u8  p2_s1_raw[P2ND_STREAM_RAW_BYTES];
    u8  p2_s0_raw[P2ND_STREAM_RAW_BYTES];
    u32 p2_s1_mismatch_count;
    u32 p2_s1_mismatch_pos[P2ND_MAX_MISMATCHES];
    u32 p2_s0_mismatch_pos[P2ND_MAX_MISMATCHES];
    u8  p2_lap_agree[3];
    u32 p2_first_diff_word[3];
    u32 p2_first_diff_val_a[3];
    u32 p2_first_diff_val_b[3];
    u32 p2_first_diff_val_c[3];
    u8  p2_wrap_observed;

    /* P2-D10: continuous stream at d=10 */
    u32 p2d10_stream_clock_count;
    u32 p2d10_stream_word_count;
    u32 p2d10_stream_s1_bits;
    u32 p2d10_stream_s0_bits;
    u32 p2d10_stream_rc;
    u8  p2d10_saved_dir;
    u8  p2d10_saved_data;
    u8  p2d10_s1_raw[P2ND_STREAM_RAW_BYTES];
    u8  p2d10_s0_raw[P2ND_STREAM_RAW_BYTES];
    u32 p2d10_s1_mismatch_count;
    u32 p2d10_s1_mismatch_pos[P2ND_MAX_MISMATCHES];
    u32 p2d10_s0_mismatch_pos[P2ND_MAX_MISMATCHES];
    u8  p2d10_lap_agree[3];
    u32 p2d10_first_diff_word[3];
    u32 p2d10_first_diff_val_a[3];
    u32 p2d10_first_diff_val_b[3];
    u32 p2d10_first_diff_val_c[3];
    u8  p2d10_wrap_observed;

    /* P3: three independent-address passes at d=10, all 64 words per pass */
    u32 p3_address[P2ND_P3_PASSES][P2ND_EEPROM_MAX_WORDS];
    u32 p3_word[P2ND_P3_PASSES][P2ND_EEPROM_MAX_WORDS];
    u32 p3_rc[P2ND_P3_PASSES];
    u32 p3_pass_count;
    /* Raw 4-byte capture per word per pass (section 6 P3) */
    u8  p3_raw[P2ND_P3_PASSES][P2ND_EEPROM_MAX_WORDS][4];
    /* Secondary decoder output per word per pass */
    u16 p3_secondary[P2ND_P3_PASSES][P2ND_EEPROM_MAX_WORDS];
    u32 p3_data_bits[P2ND_P3_PASSES][P2ND_EEPROM_MAX_WORDS];
    u32 p3_cmd_bits[P2ND_P3_PASSES];

    /* P4: independent reads at d=50 and d=200 */
    u32 p4_delay[P2ND_P4_DELAYS];
    u32 p4_word[P2ND_P4_DELAYS * P2ND_EEPROM_MAX_WORDS];
    u32 p4_rc[P2ND_P4_DELAYS];

    /* P5: DEV9 SpdGetEthernetID() cached read.
     * Stored as four 16-bit words: writing them through a (u16*) cast into a
     * u32 array aliased pairs of words and made the report show 8-digit
     * values plus a false P5-vs-P3 mismatch. */
    u32 p5_dev9_rc;
    u16 p5_dev9_word[4];

    /* P6: order tests + address-zero repeats */
    u32 p6_order_addr[P2ND_P6_ORDER_RUNS][4];
    u32 p6_order_word[P2ND_P6_ORDER_RUNS][4];
    u32 p6_order_rc[P2ND_P6_ORDER_RUNS];
    u32 p6_repeat_word[4];
    u32 p6_repeat_rc[4];

    /* P7: x8 test, 3 passes over addresses 00-7F */
    u32 p7_address[P2ND_P7_PASSES][P2ND_P7_ADDRS];
    u32 p7_word[P2ND_P7_PASSES][P2ND_P7_ADDRS];
    u32 p7_rc[P2ND_P7_PASSES];
    u32 p7_pass_count;

    /* Interference stats (IOP timer based) */
    u32 interference_count;
    u32 interference_max_gap;
    u32 interference_long_phases;

    /* R018: PIO register write accounting (EEPROM module only) */
    u32 pio_dir_writes;
    u32 pio_data_writes;

    /* Semaphore flag: 1 = suite in progress, prevents concurrent runs */
    u32 suite_in_progress;

    /* Overall status */
    u32 rc;
    u32 validated;
} __attribute__((aligned(16))) p2nd_eeprom_dump_result_t;
/* aligned(16) also rounds sizeof() up to a multiple of 16, which SIF1 DMA
 * requires for the transfer length (the module sends sizeof(result_mem)
 * verbatim). main.c asserts that invariant at compile time. */

/* Exported by the IOP module, called by EE side via DMA pull */
void p2nd_eeprom_dump_run(void);

#endif /* P2ND_EEPROM_DUMP_H */
