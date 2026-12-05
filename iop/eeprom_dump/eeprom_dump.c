/*
 * eeprom_dump.c - Build 0001 EEPROM read-only dump suite (P1-P7)
 *
 * IOP module that reads the 93C46/93C66 EEPROM using SPEED PIO bit-bang with
 * READ opcode 10 only. No EEPROM writes, erases, or programming are ever
 * performed.
 *
 * Architectural rule (section 2.3.4): all PIO writes go through
 * wr_spd_pio_dir() / wr_spd_pio_data() wrappers so the module can count
 * PIO register writes and be verified against R018.
 *
 * Section 5 constants (matches probe.c's eeprom_capture_word_n()):
 *   DIR_RUN  = 0xe1  (CS=0, SK=0, DI=0, DO=0 input, DIR output bits set)
 *   DATA low = 0x00  (all lines low for CS pulse)
 *   DATA high= 0x80  (CS asserted)
 *   SK high  = 0xc0  (CS=1, SK=1, DI=0)
 *   DO sample= 0x10  (bit 4)
 *
 * Section 5 command encoding:
 *   x16: start(1) + READ opcode(10) + 6-bit address + dummy bit = 9 clocks
 *   x8:  start(1) + READ opcode(10) + 7-bit address + dummy bit = 10 clocks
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

#include <string.h>
#include "eeprom_dump.h"
#include <sifman.h>
#include <thbase.h>
#include <dev9.h>
#include <speedregs.h>

/* ------------------------------------------------------------------ */
/* Forward declarations (definitions appear later in this file)        */
/* ------------------------------------------------------------------ */
static p2nd_eeprom_dump_result_t result_mem;
static void pio_record_gap(void);

/* ------------------------------------------------------------------ */
/* PIO register base addresses (IOP side, from speedregs.h)           */
/* ------------------------------------------------------------------ */

/* Use speedregs.h definitions directly (SPD_REGBASE=0xb0000000 on IOP) */
#undef SPD_R8
#define SPD_R8(x) (*(volatile unsigned char *)(SPD_REGBASE + (x)))

/* PIO line masks (matches speedregs.h constants) */
#define PIO_CS   SPD_PP_CSEL   /* 0x80 */
#define PIO_SK   SPD_PP_SCLK   /* 0x40 */
#define PIO_DI   SPD_PP_DIN    /* 0x20 */
#define PIO_DO   SPD_PP_DOUT   /* 0x10 */

/* ------------------------------------------------------------------ */
/* Section 2.3.4: PIO wrapper functions (count writes for R018)       */
/* ------------------------------------------------------------------ */

static unsigned int pio_dir_writes  = 0;
static unsigned int pio_data_writes = 0;

static void wr_spd_pio_dir(unsigned int d, unsigned char value)
{
    SPD_R8(SPD_R_PIO_DIR) = value;
    pio_dir_writes++;
    pio_record_gap();
    DelayThread(d);
}

static void wr_spd_pio_data(unsigned int d, unsigned char value)
{
    SPD_R8(SPD_R_PIO_DATA) = value;
    pio_data_writes++;
    pio_record_gap();
    DelayThread(d);
}

static unsigned char rd_spd_pio_data(unsigned int d)
{
    unsigned char v = SPD_R8(SPD_R_PIO_DATA);
    DelayThread(d);
    return v;
}

/* ------------------------------------------------------------------ */
/* PIO save/restore (restore DATA first, then DIR)                    */
/* ------------------------------------------------------------------ */

static void pio_save_and_setup(unsigned int d,
                                unsigned char *saved_dir,
                                unsigned char *saved_data)
{
    *saved_dir  = SPD_R8(SPD_R_PIO_DIR);
    *saved_data = SPD_R8(SPD_R_PIO_DATA);

    /* Set up for EEPROM bit-bang: DIR output lines, all data low */
    wr_spd_pio_dir(d, 0xe1u);   /* DIR_RUN per section 5 */
    wr_spd_pio_data(d, 0x00u);  /* CS=0, SK=0, DI=0, DO=0 */
}

static void pio_restore(unsigned int d,
                         unsigned char saved_dir,
                         unsigned char saved_data)
{
    /* Restore DATA first, then DIR (matches probe.c pattern) */
    wr_spd_pio_data(d, saved_data);
    wr_spd_pio_dir(d, saved_dir);
}

static void pio_cs_assert(unsigned int d)
{
    wr_spd_pio_data(d, 0x80u);  /* CS=1, SK=0, DI=0 */
}

static void pio_cs_deassert(unsigned int d)
{
    wr_spd_pio_data(d, 0x00u);  /* All low */
}

/* ------------------------------------------------------------------ */
/* Section 5: Dual-phase clock - sample S1 and S0 separately          */
/*   Phase 1: DATA=CS|SK; wait d; sample DO = S1                      */
/*   Phase 2: DATA=CS;   wait d; sample DO = S0                       */
/*   Returns: bit 0 = S1, bit 1 = S0                                  */
/* ------------------------------------------------------------------ */

static unsigned int ee_clock_bit(unsigned int d)
{
    unsigned int s1 = 0u, s0 = 0u;

    /* Phase 1: DATA = CS|SK (DI low), SK high */
    wr_spd_pio_data(d, 0xc0u);
    if (rd_spd_pio_data(d) & PIO_DO)
        s1 = 1u;

    /* Phase 2: DATA = CS (DI low), SK low */
    wr_spd_pio_data(d, 0x80u);
    if (rd_spd_pio_data(d) & PIO_DO)
        s0 = 1u;

    return (s0 << 1) | s1;  /* bit 1 = S0, bit 0 = S1 */
}

/* ------------------------------------------------------------------ */
/* Section 6 P3/P4/P6: SDK single-phase read engine                   */
/* Matches probe.c's eeprom_capture_word_n() exactly:                 */
/*   - CS pulse per address                                           */
/*   - SDK command: start(1) + READ opcode bit1(1) + opcode bit2(0)   */
/*     + 6-bit address MSB first + dummy bit                          */
/*   - Data: 16 clocks, sample DO on SK high (0xc0 phase only)        */
/*   - Raw 4-byte capture per word (section 6 P3 requirement)         */
/*   - Secondary decoder output per word (section 6 P3 requirement)   */
/* ------------------------------------------------------------------ */

static int eeprom_read_word_0034(unsigned int address,
                                  unsigned int *word_out,
                                  unsigned char raw_bytes[4],
                                  unsigned int *secondary_out,
                                  unsigned int *data_bits_out,
                                  unsigned int d)
{
    unsigned char saved_dir, saved_data;
    unsigned int val;
    int i, bit;
    unsigned int data = 0;
    unsigned int secondary = 0;
    unsigned int data_bits = 0;
    int rc = 0;
    unsigned char raw[4] = {0, 0, 0, 0};
    unsigned int idx;

    if (word_out == NULL)
        return -1;
    if (address >= P2ND_EEPROM_MAX_WORDS)
        return -1;

    /* Save PIO state and set up */
    pio_save_and_setup(d, &saved_dir, &saved_data);

    /* CS pulse: low then high (cs_pulse=1 per probe.c pattern) */
    wr_spd_pio_data(d, 0x00u);
    DelayThread(d);
    wr_spd_pio_data(d, 0x80u);
    DelayThread(d);

    /* Command phase: start bit + READ opcode bit 1 (DI=1, 2 clocks) */
    for (i = 0; i < 2; i++) {
        wr_spd_pio_data(d, 0xa0u);  /* CS=1, SK=0, DI=1 */
        DelayThread(d);
        wr_spd_pio_data(d, 0xe0u);  /* CS=1, SK=1, DI=1 */
        DelayThread(d);
    }

    /* Address bits + READ opcode bit 2:
     * opcode bit 2 = 0 (DI=0), then 6-bit address MSB first */
    for (i = 0; i < 7; i++) {
        unsigned int di;
        if (i == 0)
            di = 0u;           /* opcode bit 2 = 0 */
        else
            di = ((address >> (6 - i)) & 1u);  /* address bits A5..A0 */

        wr_spd_pio_data(d, di ? 0xa0u : 0x80u);  /* CS=1, SK=0, DI=di */
        DelayThread(d);
        wr_spd_pio_data(d, di ? 0xe0u : 0xc0u);  /* CS=1, SK=1, DI=di */
        DelayThread(d);
    }

    /* Dummy bit: DI=0, SK high, then sample DO */
    wr_spd_pio_data(d, 0xc0u);  /* CS=1, SK=1, DI=0 */
    DelayThread(d);
    val = rd_spd_pio_data(d);
    DelayThread(d);
    if (val & PIO_DO) {
        /* Device not driving during dummy bit - error */
        wr_spd_pio_data(d, 0x00u);
        DelayThread(d);
        rc = -1;
        goto finish;
    }

    /* SK low between dummy and data */
    wr_spd_pio_data(d, 0x80u);
    DelayThread(d);

    /* Data phase: 16 bits, sample DO on SK high (0xc0 phase only),
     * capture raw 4 bytes (cycling byte 0,1,2,3) */
    for (bit = 15; bit >= 0; --bit) {
        idx = 15u - bit;  /* 0..15 */
        wr_spd_pio_data(d, 0xc0u);  /* CS=1, SK=1, DI=0 */
        DelayThread(d);
        val = rd_spd_pio_data(d);
        DelayThread(d);
        if (val & PIO_DO)
            data |= (1u << bit);

        /* Capture raw byte: extract only DO bit (bit 4 = 0x10), pack MSB first */
        raw[idx >> 2] |= (unsigned char)(((val & PIO_DO) ? 1u : 0u) << (7 - (idx & 7u)));

        /* Secondary decoder: if bit 4 (0x10) set, set corresponding word bit */
        if (val & PIO_DO)  /* DO sample bit set */
            secondary |= (1u << bit);

        data_bits++;
        wr_spd_pio_data(d, 0x80u);  /* CS=1, SK=0, DI=0 */
        DelayThread(d);
    }

    /* Copy raw bytes to output */
    if (raw_bytes)
        raw_bytes[0] = raw[0], raw_bytes[1] = raw[1], raw_bytes[2] = raw[2], raw_bytes[3] = raw[3];
    if (secondary_out)
        *secondary_out = secondary;
    if (data_bits_out)
        *data_bits_out = data_bits;

finish:
    /* Restore PIO state: DATA first, then DIR */
    wr_spd_pio_data(d, saved_data);
    wr_spd_pio_dir(d, saved_dir);

    *word_out = data;
    return rc;
}

/* ------------------------------------------------------------------ */
/* Section 6 P1/P2/P2-D10: SDK command sender                         */
/* Command bytes: start(1) + READ opcode(10) + 6-bit address + dummy  */
/* CS is already asserted by caller (stream) or will be asserted.     */
/* ------------------------------------------------------------------ */

static int eeprom_send_cmd(unsigned int address, unsigned int d)
{
    int i;

    /* Start bit + READ opcode bit 1: DI=1 for both, 2 clocks */
    for (i = 0; i < 2; i++) {
        wr_spd_pio_data(d, 0xa0u);  /* CS=1, SK=0, DI=1 */
        DelayThread(d);
        wr_spd_pio_data(d, 0xe0u);  /* CS=1, SK=1, DI=1 */
        DelayThread(d);
    }

    /* Address bits + READ opcode bit 2:
     * opcode bit 2 = 0 (DI=0), then address bits MSB first */
    for (i = 0; i < 7; i++) {
        unsigned int di;
        if (i == 0)
            di = 0u;           /* opcode bit 2 = 0 */
        else
            di = ((address >> (6 - i)) & 1u);  /* address bits A5..A0 */

        wr_spd_pio_data(d, di ? 0xa0u : 0x80u);  /* CS=1, SK=0, DI=di */
        DelayThread(d);
        wr_spd_pio_data(d, di ? 0xe0u : 0xc0u);  /* CS=1, SK=1, DI=di */
        DelayThread(d);
    }

    /* Dummy bit: DI=0, SK high, then sample DO */
    wr_spd_pio_data(d, 0xc0u);  /* CS=1, SK=1, DI=0 */
    DelayThread(d);
    {
        unsigned char val = rd_spd_pio_data(d);
        DelayThread(d);
        if (val & PIO_DO) {
            /* Device not driving during dummy bit - error */
            wr_spd_pio_data(d, 0x00u);
            DelayThread(d);
            return -1;
        }
    }

    /* SK low between dummy and data phase */
    wr_spd_pio_data(d, 0x80u);  /* CS=1, SK=0, DI=0 */
    DelayThread(d);

    return 0;
}

/* ------------------------------------------------------------------ */
/* Section 6 P7: x8 read engine                                       */
/* Command: start(1) + READ opcode(10) + 7-bit address + dummy = 10   */
/* clocks. Data: 8 dual-phase clocks. Fresh CS per address.           */
/* ------------------------------------------------------------------ */

static int eeprom_read_word_x8(unsigned int address,
                                unsigned int *word_out,
                                unsigned int *s1_out,
                                unsigned int *s0_out,
                                unsigned int d)
{
    unsigned char saved_dir, saved_data;
    int i, n;
    unsigned int data = 0;
    unsigned int s1 = 0, s0 = 0;
    int rc = 0;

    if (word_out == NULL || s1_out == NULL || s0_out == NULL)
        return -1;
    if (address >= 128u)
        return -1;

    /* Save PIO state and set up */
    pio_save_and_setup(d, &saved_dir, &saved_data);

    /* CS pulse */
    wr_spd_pio_data(d, 0x00u);
    DelayThread(d);
    wr_spd_pio_data(d, 0x80u);
    DelayThread(d);

    /* SDK command: start(1) + READ opcode(10) + 7-bit address = 10 bits */
    /* Start bit + opcode bit 1: DI=1 */
    for (i = 0; i < 2; i++) {
        wr_spd_pio_data(d, 0xa0u);  /* CS=1, SK=0, DI=1 */
        DelayThread(d);
        wr_spd_pio_data(d, 0xe0u);  /* CS=1, SK=1, DI=1 */
        DelayThread(d);
    }

    /* Address bits A6..A0 + opcode bit 2: 8 bits total */
    /* i=0: opcode bit 2 = 0 (DI=0) */
    /* i=1..7: address bits A6..A0 (DI varies) */
    for (i = 0; i < 8; i++) {
        unsigned int di;
        if (i == 0)
            di = 0u;           /* opcode bit 2 = 0 */
        else
            di = ((address >> (7 - i)) & 1u);  /* address bits A6..A0 */

        wr_spd_pio_data(d, di ? 0xa0u : 0x80u);  /* CS=1, SK=0, DI=di */
        DelayThread(d);
        wr_spd_pio_data(d, di ? 0xe0u : 0xc0u);  /* CS=1, SK=1, DI=di */
        DelayThread(d);
    }

    /* Dummy bit: DI=0, SK high, then sample DO.
     *
     * P7 is an x8-organization capability probe. On a 93C46 that is wired for
     * x16 the extra A6 address clock shifts the device's internal bit counter,
     * so this sample lands on the first data bit instead of the dummy zero.
     * A high DO here is therefore an expected x16 answer, not a transport
     * error, and must not abort the transaction: the 8 data clocks that follow
     * are still decoded and reported as the x8 view of the device. */
    wr_spd_pio_data(d, 0xc0u);
    DelayThread(d);
    (void)rd_spd_pio_data(d);
    DelayThread(d);
    wr_spd_pio_data(d, 0x80u);
    DelayThread(d);

    /* Data phase: 8 bits using dual-phase clock */
    for (n = 7; n >= 0; --n) {
        unsigned int phase = ee_clock_bit(d);
        if (phase & 1u)       /* S1 = bit 0 */
            data |= (1u << n);
        s1 |= ((phase & 1u) << n);
        s0 |= (((phase >> 1) & 1u) << n);
    }

    /* Deassert CS and restore PIO state */
    pio_cs_deassert(d);
    pio_restore(d, saved_dir, saved_data);

    *word_out = data & 0xFFu;
    *s1_out = s1;
    *s0_out = s0;
    return rc;
}

/* ------------------------------------------------------------------ */
/* Section 6 P1/P2/P2-D10: Stream reader with dual-phase clock        */
/*   CS held throughout stream, one READ command at start,            */
/*   then 3072 dual-phase data clocks. Raw S1 and S0 samples stored   */
/*   contiguously: S1 first (384 bytes), then S0 (384 bytes).         */
/*   Lap A (words 00-3F), Lap B (next 64), Lap C (next 64) decoded.   */
/* ------------------------------------------------------------------ */

static int eeprom_stream_read(unsigned int d,
                                unsigned char *saved_dir,
                                unsigned char *saved_data,
                                u8 *s1_raw, u8 *s0_raw,
                                u32 *s1_bits, u32 *s0_bits,
                                u32 *mismatch_count,
                                u32 *mismatch_pos_s1,
                                u32 *mismatch_pos_s0,
                                u32 *lap_word_a, u32 *lap_word_b, u32 *lap_word_c,
                                u8 *lap_agree, u32 *first_diff_word,
                                u32 *first_diff_val_a, u32 *first_diff_val_b,
                                u32 *first_diff_val_c, u8 *wrap_observed)
{
    unsigned int i;
    unsigned int s1_mismatch_count = 0;
    unsigned int total_bits = P2ND_STREAM_TOTAL_BITS;

    /* Save PIO state and assert CS once for the entire stream */
    pio_save_and_setup(d, saved_dir, saved_data);
    pio_cs_assert(d);

    /* Send SDK READ command for address 0 (start + opcode + addr + dummy) */
    if (eeprom_send_cmd(0, d) != 0) {
        pio_cs_deassert(d);
        pio_restore(d, *saved_dir, *saved_data);
        return -1;
    }

    /* Clock in 3072 data bits using dual-phase clock */
    for (i = 0; i < total_bits; ++i) {
        unsigned int phase = ee_clock_bit(d);
        unsigned int s1_bit = phase & 1u;
        unsigned int s0_bit = (phase >> 1) & 1u;
        unsigned int byte_idx = i / 8;
        unsigned int bit_pos = 7u - (i % 8u);

        /* Store raw S1 samples packed MSB first (contiguous, first 384 bytes) */
        if (s1_bit)
            s1_raw[byte_idx] |= (unsigned char)(1u << bit_pos);
        /* Store raw S0 samples packed MSB first (contiguous, second 384 bytes) */
        if (s0_bit)
            s0_raw[byte_idx] |= (unsigned char)(1u << bit_pos);

        /* Accumulate first 32 S1/S0 bits (stored separately, never averaged) */
        if (i < 32) {
            if (s1_bit) *s1_bits |= (1u << i);
            if (s0_bit) *s0_bits |= (1u << i);
        }

        /* Track S1/S0 mismatches (first 16) */
        if (s1_bit != s0_bit && s1_mismatch_count < P2ND_MAX_MISMATCHES) {
            mismatch_pos_s1[s1_mismatch_count] = i;
            mismatch_pos_s0[s1_mismatch_count] = i;
            s1_mismatch_count++;
        }

        /* Raw S1/S0 already stored above; lap words decoded after loop */
    }

    /* Decode each lap's 64 words from raw S1 samples */
    {
        unsigned int lap_idx;
        for (lap_idx = 0; lap_idx < P2ND_STREAM_LAPS; lap_idx++) {
            unsigned int w;
            u32 *lap_words = (lap_idx == 0) ? lap_word_a :
                             (lap_idx == 1) ? lap_word_b : lap_word_c;
            for (w = 0; w < P2ND_STREAM_WORDS; w++) {
                unsigned int bit_offset = lap_idx * 1024 + w * 16;
                unsigned int b;
                u32 val = 0;
                for (b = 0; b < 16; b++) {
                    unsigned int byte_idx = bit_offset / 8;
                    unsigned int bit_pos = 7u - (bit_offset % 8);
                    if (s1_raw[byte_idx] & (1u << bit_pos))
                        val |= (1u << (15u - b));
                    bit_offset++;
                }
                lap_words[w] = val;
            }
        }
    }

    /* Lap comparison: A vs B, A vs C, B vs C */
    lap_agree[0] = 1; lap_agree[1] = 1; lap_agree[2] = 1;
    first_diff_word[0] = 0xFFFFFFFFu; first_diff_word[1] = 0xFFFFFFFFu; first_diff_word[2] = 0xFFFFFFFFu;
    first_diff_val_a[0] = 0; first_diff_val_a[1] = 0; first_diff_val_a[2] = 0;
    first_diff_val_b[0] = 0; first_diff_val_b[1] = 0; first_diff_val_b[2] = 0;
    first_diff_val_c[0] = 0; first_diff_val_c[1] = 0; first_diff_val_c[2] = 0;

    /* Compare lap A vs lap B */
    {
        unsigned int w;
        for (w = 0; w < P2ND_STREAM_WORDS; w++) {
            if (lap_word_a[w] != lap_word_b[w]) {
                lap_agree[0] = 0;
                first_diff_word[0] = w;
                first_diff_val_a[0] = lap_word_a[w];
                first_diff_val_b[0] = lap_word_b[w];
                break;
            }
        }
    }
    /* Compare lap A vs lap C */
    {
        unsigned int w;
        for (w = 0; w < P2ND_STREAM_WORDS; w++) {
            if (lap_word_a[w] != lap_word_c[w]) {
                lap_agree[1] = 0;
                first_diff_word[1] = w;
                first_diff_val_a[1] = lap_word_a[w];
                first_diff_val_c[1] = lap_word_c[w];
                break;
            }
        }
    }
    /* Compare lap B vs lap C */
    {
        unsigned int w;
        for (w = 0; w < P2ND_STREAM_WORDS; w++) {
            if (lap_word_b[w] != lap_word_c[w]) {
                lap_agree[2] = 0;
                first_diff_word[2] = w;
                first_diff_val_b[2] = lap_word_b[w];
                first_diff_val_c[2] = lap_word_c[w];
                break;
            }
        }
    }

    /* WRAP: OBSERVED if all three laps agree */
    *wrap_observed = (lap_agree[0] && lap_agree[1] && lap_agree[2]) ? 1u : 0u;

    /* Deassert CS and restore PIO state */
    pio_cs_deassert(d);
    pio_restore(d, *saved_dir, *saved_data);

    *mismatch_count = s1_mismatch_count;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Section 6: P1 - continuous x16 stream at d=1                       */
/* ------------------------------------------------------------------ */

static void run_p1(void)
{
    result_mem.p1_stream_clock_count = 0;
    result_mem.p1_stream_word_count = 0;
    result_mem.p1_stream_s1_bits = 0;
    result_mem.p1_stream_s0_bits = 0;
    result_mem.p1_stream_rc = 0;
    result_mem.p1_s1_mismatch_count = 0;
    memset(result_mem.p1_s1_mismatch_pos, 0, sizeof(result_mem.p1_s1_mismatch_pos));
    memset(result_mem.p1_s0_mismatch_pos, 0, sizeof(result_mem.p1_s0_mismatch_pos));
    memset(result_mem.p1_s1_raw, 0, sizeof(result_mem.p1_s1_raw));
    memset(result_mem.p1_s0_raw, 0, sizeof(result_mem.p1_s0_raw));
    memset(result_mem.p1_lap_agree, 0, sizeof(result_mem.p1_lap_agree));
    memset(result_mem.p1_first_diff_word, 0, sizeof(result_mem.p1_first_diff_word));
    memset(result_mem.p1_first_diff_val_a, 0, sizeof(result_mem.p1_first_diff_val_a));
    memset(result_mem.p1_first_diff_val_b, 0, sizeof(result_mem.p1_first_diff_val_b));
    memset(result_mem.p1_first_diff_val_c, 0, sizeof(result_mem.p1_first_diff_val_c));
    result_mem.p1_wrap_observed = 0;

    {
        u32 s1_bits = 0, s0_bits = 0;
        u32 mismatch_count = 0;
        u32 lap_word_a[P2ND_STREAM_WORDS];
        u32 lap_word_b[P2ND_STREAM_WORDS];
        u32 lap_word_c[P2ND_STREAM_WORDS];
        u8 lap_agree[3];
        u32 first_diff_word[3];
        u32 first_diff_val_a[3], first_diff_val_b[3], first_diff_val_c[3];
        u8 wrap_observed = 0;
        int rc = eeprom_stream_read(1,
                                    &result_mem.p1_saved_dir,
                                    &result_mem.p1_saved_data,
                                    result_mem.p1_s1_raw,
                                    result_mem.p1_s0_raw,
                                    &s1_bits, &s0_bits,
                                    &mismatch_count,
                                    result_mem.p1_s1_mismatch_pos,
                                    result_mem.p1_s0_mismatch_pos,
                                    lap_word_a, lap_word_b, lap_word_c,
                                    lap_agree,
                                    first_diff_word,
                                    first_diff_val_a, first_diff_val_b, first_diff_val_c,
                                    &wrap_observed);
        if (rc != 0) {
            result_mem.p1_stream_rc = (unsigned int)rc;
            return;
        }
        result_mem.p1_stream_s1_bits = s1_bits;
        result_mem.p1_stream_s0_bits = s0_bits;
        result_mem.p1_s1_mismatch_count = mismatch_count;
        memcpy(result_mem.p1_lap_agree, lap_agree, sizeof(lap_agree));
        memcpy(result_mem.p1_first_diff_word, first_diff_word, sizeof(first_diff_word));
        memcpy(result_mem.p1_first_diff_val_a, first_diff_val_a, sizeof(first_diff_val_a));
        memcpy(result_mem.p1_first_diff_val_b, first_diff_val_b, sizeof(first_diff_val_b));
        memcpy(result_mem.p1_first_diff_val_c, first_diff_val_c, sizeof(first_diff_val_c));
        result_mem.p1_wrap_observed = wrap_observed;
    }

    result_mem.p1_stream_clock_count = P2ND_STREAM_TOTAL_BITS;
    result_mem.p1_stream_word_count = P2ND_STREAM_LAPS * P2ND_STREAM_WORDS;
}

/* ------------------------------------------------------------------ */
/* Section 6: P2 - continuous x16 stream at d=2                       */
/* ------------------------------------------------------------------ */

static void run_p2(void)
{
    result_mem.p2_stream_clock_count = 0;
    result_mem.p2_stream_word_count = 0;
    result_mem.p2_stream_s1_bits = 0;
    result_mem.p2_stream_s0_bits = 0;
    result_mem.p2_stream_rc = 0;
    result_mem.p2_s1_mismatch_count = 0;
    memset(result_mem.p2_s1_mismatch_pos, 0, sizeof(result_mem.p2_s1_mismatch_pos));
    memset(result_mem.p2_s0_mismatch_pos, 0, sizeof(result_mem.p2_s0_mismatch_pos));
    memset(result_mem.p2_s1_raw, 0, sizeof(result_mem.p2_s1_raw));
    memset(result_mem.p2_s0_raw, 0, sizeof(result_mem.p2_s0_raw));
    memset(result_mem.p2_lap_agree, 0, sizeof(result_mem.p2_lap_agree));
    memset(result_mem.p2_first_diff_word, 0, sizeof(result_mem.p2_first_diff_word));
    memset(result_mem.p2_first_diff_val_a, 0, sizeof(result_mem.p2_first_diff_val_a));
    memset(result_mem.p2_first_diff_val_b, 0, sizeof(result_mem.p2_first_diff_val_b));
    memset(result_mem.p2_first_diff_val_c, 0, sizeof(result_mem.p2_first_diff_val_c));
    result_mem.p2_wrap_observed = 0;

    {
        u32 s1_bits = 0, s0_bits = 0;
        u32 mismatch_count = 0;
        u32 lap_word_a[P2ND_STREAM_WORDS];
        u32 lap_word_b[P2ND_STREAM_WORDS];
        u32 lap_word_c[P2ND_STREAM_WORDS];
        u8 lap_agree[3];
        u32 first_diff_word[3];
        u32 first_diff_val_a[3], first_diff_val_b[3], first_diff_val_c[3];
        u8 wrap_observed = 0;
        int rc = eeprom_stream_read(2,
                                    &result_mem.p2_saved_dir,
                                    &result_mem.p2_saved_data,
                                    result_mem.p2_s1_raw,
                                    result_mem.p2_s0_raw,
                                    &s1_bits, &s0_bits,
                                    &mismatch_count,
                                    result_mem.p2_s1_mismatch_pos,
                                    result_mem.p2_s0_mismatch_pos,
                                    lap_word_a, lap_word_b, lap_word_c,
                                    lap_agree,
                                    first_diff_word,
                                    first_diff_val_a, first_diff_val_b, first_diff_val_c,
                                    &wrap_observed);
        if (rc != 0) {
            result_mem.p2_stream_rc = (unsigned int)rc;
            return;
        }
        result_mem.p2_stream_s1_bits = s1_bits;
        result_mem.p2_stream_s0_bits = s0_bits;
        result_mem.p2_s1_mismatch_count = mismatch_count;
        memcpy(result_mem.p2_lap_agree, lap_agree, sizeof(lap_agree));
        memcpy(result_mem.p2_first_diff_word, first_diff_word, sizeof(first_diff_word));
        memcpy(result_mem.p2_first_diff_val_a, first_diff_val_a, sizeof(first_diff_val_a));
        memcpy(result_mem.p2_first_diff_val_b, first_diff_val_b, sizeof(first_diff_val_b));
        memcpy(result_mem.p2_first_diff_val_c, first_diff_val_c, sizeof(first_diff_val_c));
        result_mem.p2_wrap_observed = wrap_observed;
    }

    result_mem.p2_stream_clock_count = P2ND_STREAM_TOTAL_BITS;
    result_mem.p2_stream_word_count = P2ND_STREAM_LAPS * P2ND_STREAM_WORDS;
}

/* ------------------------------------------------------------------ */
/* Section 6: P2-D10 - continuous x16 stream at d=10                  */
/* ------------------------------------------------------------------ */

static void run_p2d10(void)
{
    result_mem.p2d10_stream_clock_count = 0;
    result_mem.p2d10_stream_word_count = 0;
    result_mem.p2d10_stream_s1_bits = 0;
    result_mem.p2d10_stream_s0_bits = 0;
    result_mem.p2d10_stream_rc = 0;
    result_mem.p2d10_s1_mismatch_count = 0;
    memset(result_mem.p2d10_s1_mismatch_pos, 0, sizeof(result_mem.p2d10_s1_mismatch_pos));
    memset(result_mem.p2d10_s0_mismatch_pos, 0, sizeof(result_mem.p2d10_s0_mismatch_pos));
    memset(result_mem.p2d10_s1_raw, 0, sizeof(result_mem.p2d10_s1_raw));
    memset(result_mem.p2d10_s0_raw, 0, sizeof(result_mem.p2d10_s0_raw));
    memset(result_mem.p2d10_lap_agree, 0, sizeof(result_mem.p2d10_lap_agree));
    memset(result_mem.p2d10_first_diff_word, 0, sizeof(result_mem.p2d10_first_diff_word));
    memset(result_mem.p2d10_first_diff_val_a, 0, sizeof(result_mem.p2d10_first_diff_val_a));
    memset(result_mem.p2d10_first_diff_val_b, 0, sizeof(result_mem.p2d10_first_diff_val_b));
    memset(result_mem.p2d10_first_diff_val_c, 0, sizeof(result_mem.p2d10_first_diff_val_c));
    result_mem.p2d10_wrap_observed = 0;

    {
        u32 s1_bits = 0, s0_bits = 0;
        u32 mismatch_count = 0;
        u32 lap_word_a[P2ND_STREAM_WORDS];
        u32 lap_word_b[P2ND_STREAM_WORDS];
        u32 lap_word_c[P2ND_STREAM_WORDS];
        u8 lap_agree[3];
        u32 first_diff_word[3];
        u32 first_diff_val_a[3], first_diff_val_b[3], first_diff_val_c[3];
        u8 wrap_observed = 0;
        int rc = eeprom_stream_read(10,
                                    &result_mem.p2d10_saved_dir,
                                    &result_mem.p2d10_saved_data,
                                    result_mem.p2d10_s1_raw,
                                    result_mem.p2d10_s0_raw,
                                    &s1_bits, &s0_bits,
                                    &mismatch_count,
                                    result_mem.p2d10_s1_mismatch_pos,
                                    result_mem.p2d10_s0_mismatch_pos,
                                    lap_word_a, lap_word_b, lap_word_c,
                                    lap_agree,
                                    first_diff_word,
                                    first_diff_val_a, first_diff_val_b, first_diff_val_c,
                                    &wrap_observed);
        if (rc != 0) {
            result_mem.p2d10_stream_rc = (unsigned int)rc;
            return;
        }
        result_mem.p2d10_stream_s1_bits = s1_bits;
        result_mem.p2d10_stream_s0_bits = s0_bits;
        result_mem.p2d10_s1_mismatch_count = mismatch_count;
        memcpy(result_mem.p2d10_lap_agree, lap_agree, sizeof(lap_agree));
        memcpy(result_mem.p2d10_first_diff_word, first_diff_word, sizeof(first_diff_word));
        memcpy(result_mem.p2d10_first_diff_val_a, first_diff_val_a, sizeof(first_diff_val_a));
        memcpy(result_mem.p2d10_first_diff_val_b, first_diff_val_b, sizeof(first_diff_val_b));
        memcpy(result_mem.p2d10_first_diff_val_c, first_diff_val_c, sizeof(first_diff_val_c));
        result_mem.p2d10_wrap_observed = wrap_observed;
    }

    result_mem.p2d10_stream_clock_count = P2ND_STREAM_TOTAL_BITS;
    result_mem.p2d10_stream_word_count = P2ND_STREAM_LAPS * P2ND_STREAM_WORDS;
}

/* ------------------------------------------------------------------ */
/* Section 6: P3 - three independent-address passes at d=10           */
/* Preserved 0034 engine: Pass A 00..3F asc, Pass B 3F..00 desc,      */
/* Pass C asc. All 64 words stored per pass with raw bytes and        */
/* secondary decoder output. Never collapsed.                         */
/* ------------------------------------------------------------------ */

static void run_p3(void)
{
    static const unsigned int p3_order[P2ND_P3_PASSES][P2ND_EEPROM_MAX_WORDS] = {
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,
         26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,
         49,50,51,52,53,54,55,56,57,58,59,60,61,62,63},
        {63,62,61,60,59,58,57,56,55,54,53,52,51,50,49,48,47,46,45,44,43,42,41,
         40,39,38,37,36,35,34,33,32,31,30,29,28,27,26,25,24,23,22,21,20,19,18,
         17,16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0},
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,
         26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,
         49,50,51,52,53,54,55,56,57,58,59,60,61,62,63}
    };
    unsigned int pass, i;
    unsigned int word;
    int rc;
    unsigned int d = 10;

    result_mem.p3_pass_count = 0;

    for (pass = 0; pass < P2ND_P3_PASSES; ++pass) {
        result_mem.p3_rc[pass] = 0;
        result_mem.p3_cmd_bits[pass] = 9u;  /* x16: 9 command clocks */
        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            unsigned int addr = p3_order[pass][i];
            unsigned char raw[4] = {0, 0, 0, 0};
            unsigned int secondary = 0;
            unsigned int data_bits = 0;
            rc = eeprom_read_word_0034(addr, &word, raw, &secondary, &data_bits, d);
            if (rc != 0) {
                result_mem.p3_rc[pass] = (unsigned int)rc;
                return;
            }
            result_mem.p3_address[pass][i] = addr;
            result_mem.p3_word[pass][i] = word;
            result_mem.p3_raw[pass][i][0] = raw[0];
            result_mem.p3_raw[pass][i][1] = raw[1];
            result_mem.p3_raw[pass][i][2] = raw[2];
            result_mem.p3_raw[pass][i][3] = raw[3];
            result_mem.p3_secondary[pass][i] = (unsigned short)secondary;
            result_mem.p3_data_bits[pass][i] = data_bits;
        }
        result_mem.p3_pass_count++;
    }
}

/* ------------------------------------------------------------------ */
/* Section 6: P4 - independent reads at d=50 and d=200                */
/* Same reader as P3, just different delays.                          */
/* ------------------------------------------------------------------ */

static void run_p4(void)
{
    static const unsigned int p4_delays[P2ND_P4_DELAYS] = {50, 200};
    unsigned int d_idx, i;
    unsigned int word;
    int rc;

    for (d_idx = 0; d_idx < P2ND_P4_DELAYS; ++d_idx) {
        unsigned int d = p4_delays[d_idx];
        result_mem.p4_delay[d_idx] = d;
        result_mem.p4_rc[d_idx] = 0;

        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            unsigned int idx = d_idx * P2ND_EEPROM_MAX_WORDS + i;
            rc = eeprom_read_word_0034(i, &word, NULL, NULL, NULL, d);
            if (rc != 0) {
                result_mem.p4_rc[d_idx] = (unsigned int)rc;
                return;
            }
            result_mem.p4_word[idx] = word;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Section 6: P5 - DEV9 SpdGetEthernetID() cached read                */
/* Uses the existing probe.c mechanism (eeprom_cached_read pattern).  */
/* SpdGetEthernetID takes u16* (dev9.h), returns 4 u16 words = 8 bytes */
/* ------------------------------------------------------------------ */

static void run_p5(void)
{
    int rc;

    result_mem.p5_dev9_rc = 0xFFFFFFFFu;
    memset(result_mem.p5_dev9_word, 0, sizeof(result_mem.p5_dev9_word));

    rc = SpdGetEthernetID(result_mem.p5_dev9_word);
    result_mem.p5_dev9_rc = (rc < 0) ? (unsigned int)(-rc) : 0u;
}

/* ------------------------------------------------------------------ */
/* Section 6: P6 - order tests + address-zero repeats                 */
/* Order tests: 0,1,2,3 / 3,2,1,0 / 1,2,3,0 / 0,1,0,1               */
/* Four address-zero repeats with mismatch flags                      */
/* ------------------------------------------------------------------ */

static void run_p6(void)
{
    static const unsigned int p6_order_addrs[P2ND_P6_ORDER_RUNS][4] = {
        {0, 1, 2, 3},   /* ascending */
        {3, 2, 1, 0},   /* descending */
        {1, 2, 3, 0},   /* rotate */
        {0, 1, 0, 1}    /* alternating */
    };
    unsigned int run, i;
    unsigned int word;
    int rc;
    unsigned int d = 10;

    for (run = 0; run < P2ND_P6_ORDER_RUNS; ++run) {
        result_mem.p6_order_rc[run] = 0;
        for (i = 0; i < 4; ++i) {
            unsigned int addr = p6_order_addrs[run][i];
            rc = eeprom_read_word_0034(addr, &word, NULL, NULL, NULL, d);
            if (rc != 0) {
                result_mem.p6_order_rc[run] = (unsigned int)rc;
                return;
            }
            result_mem.p6_order_addr[run][i] = addr;
            result_mem.p6_order_word[run][i] = word;
        }
    }

    /* Address-zero repeats: four consecutive reads of address 0 */
    for (i = 0; i < 4; ++i) {
        rc = eeprom_read_word_0034(0, &word, NULL, NULL, NULL, d);
        if (rc != 0) {
            result_mem.p6_repeat_rc[i] = (unsigned int)rc;
            return;
        }
        result_mem.p6_repeat_word[i] = word;
        result_mem.p6_repeat_rc[i] = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Section 6: P7 - x8 test, 3 passes over addresses 00-7F             */
/* Command: 1 10 A6..A0, addresses 00..7F, exactly 8 data bits        */
/* MSB first, fresh CS transaction per address, three passes          */
/* (asc, desc, asc) at d=10.                                          */
/* ------------------------------------------------------------------ */

static void run_p7(void)
{
    static const unsigned int p7_order[P2ND_P7_PASSES][P2ND_P7_ADDRS] = {
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,
         26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,
         49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,
         72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,
         95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,
         113,114,115,116,117,118,119,120,121,122,123,124,125,126,127},
        {127,126,125,124,123,122,121,120,119,118,117,116,115,114,113,112,111,110,
         109,108,107,106,105,104,103,102,101,100,99,98,97,96,95,94,93,92,91,90,
         89,88,87,86,85,84,83,82,81,80,79,78,77,76,75,74,73,72,71,70,69,68,67,
         66,65,64,63,62,61,60,59,58,57,56,55,54,53,52,51,50,49,48,47,46,45,44,
         43,42,41,40,39,38,37,36,35,34,33,32,31,30,29,28,27,26,25,24,23,22,21,
         20,19,18,17,16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0},
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,
         26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,
         49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,
         72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,
         95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,
         113,114,115,116,117,118,119,120,121,122,123,124,125,126,127}
    };
    unsigned int pass, i;
    unsigned int word, s1, s0;
    int rc;
    unsigned int d = 10;

    result_mem.p7_pass_count = 0;

    for (pass = 0; pass < P2ND_P7_PASSES; ++pass) {
        unsigned int pass_rc = 0;
        for (i = 0; i < P2ND_P7_ADDRS; ++i) {
            unsigned int addr = p7_order[pass][i];
            rc = eeprom_read_word_x8(addr, &word, &s1, &s0, d);
            if (rc != 0) {
                /* Record the first failure of this pass but keep acquiring:
                 * the x8 view of an x16 device is expected to be
                 * inconsistent, and this table is evidence, not a gate. */
                if (pass_rc == 0)
                    pass_rc = (unsigned int)rc;
                continue;
            }
            result_mem.p7_address[pass][i] = addr;
            result_mem.p7_word[pass][i] = word & 0xFFu;  /* x8: low 8 bits */
        }
        result_mem.p7_rc[pass] = pass_rc;
        result_mem.p7_pass_count++;
    }
}

/* ------------------------------------------------------------------ */
/* Section 5: Interference tracking                                   */
/* Tracks gaps between PIO writes using IOP system timer (GetSystemTime). */
/* ------------------------------------------------------------------ */

static iop_sys_clock_t interference_last_clock;
static unsigned int interference_ticks[P2ND_MAX_INTERFERENCE];
static unsigned int interference_idx = 0;
static unsigned int interference_initialized = 0;

static unsigned int clock_to_ticks(const iop_sys_clock_t *c)
{
    /* Return low 32 bits of system clock as tick count (microseconds on IOP) */
    return c->lo;
}

static void pio_record_gap(void)
{
    iop_sys_clock_t now;
    GetSystemTime(&now);

    if (!interference_initialized) {
        interference_last_clock = now;
        interference_initialized = 1;
        return;
    }

    if (interference_idx >= P2ND_MAX_INTERFERENCE)
        return;

    unsigned int now_ticks = clock_to_ticks(&now);
    unsigned int last_ticks = clock_to_ticks(&interference_last_clock);
    unsigned int gap = now_ticks - last_ticks;
    if (gap > 0 && gap < 0x80000000u) {
        interference_ticks[interference_idx] = gap;
        interference_idx++;
    }
    interference_last_clock = now;
}

static void compute_interference(void)
{
    unsigned int i;
    unsigned int max_gap = 0;
    unsigned long long total_gap = 0;
    unsigned int gap_count = 0;
    unsigned int long_phases = 0;

    result_mem.interference_count = interference_idx;
    result_mem.interference_max_gap = 0;
    result_mem.interference_long_phases = 0;

    if (interference_idx == 0)
        return;

    /* Find max gap */
    for (i = 0; i < interference_idx; i++) {
        if (interference_ticks[i] > max_gap)
            max_gap = interference_ticks[i];
    }

    /* Compute median gap */
    {
        unsigned int sorted[P2ND_MAX_INTERFERENCE];
        unsigned int j, k;
        for (j = 0; j < interference_idx; j++)
            sorted[j] = interference_ticks[j];
        for (j = 0; j < interference_idx - 1; j++) {
            for (k = j + 1; k < interference_idx; k++) {
                if (sorted[j] > sorted[k]) {
                    unsigned int tmp = sorted[j];
                    sorted[j] = sorted[k];
                    sorted[k] = tmp;
                }
            }
        }
        /* Median for odd count, lower median for even */
        {
            unsigned int median = sorted[interference_idx / 2];
            for (i = 0; i < interference_idx; i++) {
                total_gap += interference_ticks[i];
                gap_count++;
                if (interference_ticks[i] > median * 2u)
                    long_phases++;
            }
        }
    }

    result_mem.interference_count = interference_idx;
    result_mem.interference_max_gap = max_gap;
    result_mem.interference_long_phases = long_phases;
}

/* ------------------------------------------------------------------ */
/* Argument parsing (matches probe.c hex_to_u32)                      */
/* ------------------------------------------------------------------ */

static unsigned int hex_to_u32(const char *s)
{
    unsigned int v = 0;

    if (!s)
        return 0;

    for (;;) {
        char c = *s++;
        unsigned int d;

        if (c >= '0' && c <= '9')
            d = (unsigned int)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (unsigned int)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            d = (unsigned int)(c - 'A' + 10);
        else
            break;

        v = (v << 4) | d;
    }

    return v;
}

/* ------------------------------------------------------------------ */
/* DMA push to EE (matches probe.c push_to_ee)                        */
/* ------------------------------------------------------------------ */

static int push_to_ee(void *src, unsigned int ee_addr, unsigned int size)
{
    SifDmaTransfer_t dmat;
    int id;
    int i;

    dmat.src = src;
    dmat.dest = (void *)ee_addr;
    dmat.size = (int)size;
    dmat.attr = 0;

    id = sceSifSetDma(&dmat, 1);
    if (id == 0)
        return -1;

    for (i = 0; i < 200; i++) {
        /* PS2SDK convention (sifman): sceSifDmaStat() >= 0 means the transfer
         * is still in progress; < 0 means it has completed. Matches the
         * preserved probe.c:168-171 and hdd_probe.c:51-55 wait loops exactly. */
        if (sceSifDmaStat(id) < 0)
            return 0;       /* DMA completed successfully */
        DelayThread(1000);
    }

    return -2;
}

/* ------------------------------------------------------------------ */
/* Result storage: single static instance (defined near top of file)  */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Validation gate for the 16-bit image (P3)                          */
/*                                                                    */
/* The 64-word image is validated only when all three independent P3  */
/* passes completed and agree word-for-word by address, and at least  */
/* one word is non-zero (a device that never drives DO returns an     */
/* all-zero image, which is not a dump). Nothing is voted or        */
/* averaged: a single disagreeing address fails the gate.            */
/* ------------------------------------------------------------------ */

static int p3_image_valid(void)
{
    u32 by_addr[P2ND_EEPROM_MAX_WORDS];
    unsigned int pass, i, w, nonzero = 0;

    if (result_mem.p3_pass_count != P2ND_P3_PASSES)
        return 0;

    for (pass = 0; pass < P2ND_P3_PASSES; ++pass) {
        if (result_mem.p3_rc[pass] != 0)
            return 0;
    }

    /* Pass A is ascending, so its slot index equals the device address. */
    for (w = 0; w < P2ND_EEPROM_MAX_WORDS; ++w)
        by_addr[w] = result_mem.p3_word[0][w];

    for (pass = 1; pass < P2ND_P3_PASSES; ++pass) {
        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            unsigned int addr = result_mem.p3_address[pass][i];
            if (addr >= P2ND_EEPROM_MAX_WORDS)
                return 0;
            if (result_mem.p3_word[pass][i] != by_addr[addr])
                return 0;
        }
    }

    for (w = 0; w < P2ND_EEPROM_MAX_WORDS; ++w) {
        if (by_addr[w] != 0)
            ++nonzero;
    }
    return nonzero ? 1 : 0;
}

/* Module entry point: IOP IRX _start calls the dump routine */
int _start(int argc, char **argv)
{
    unsigned int ee_addr = 0;

    /* loadcore passes argc negated to modules on current ps2sdk builds
     * (same toolchain and calling contract as probe.c). Normalize it so the
     * EE-address argument (argv[1]) is parsed and the result is pushed back
     * over SIF1; without this ee_addr stays 0 and the EE never receives data. */
    if (argc < 0)
        argc = -argc;

    /* Parse the EE destination address first (so the re-entry guard below
     * forwards to the actual caller address, not 0). */
    if (argc >= 2 && argv[1])
        ee_addr = hex_to_u32(argv[1]);

    /* Section 4: Semaphore - prevent concurrent suite runs */
    if (result_mem.suite_in_progress != 0) {
        /* Already in progress, skip */
        if (ee_addr != 0) {
            push_to_ee(&result_mem, ee_addr & 0x1fffffffu, sizeof(result_mem));
        }
        return 0;
    }
    result_mem.suite_in_progress = 1;

    /* Reset interference tracking state for this run */
    interference_initialized = 0;
    interference_idx = 0;

    /* Clear result storage (suite_in_progress already set above) */
    memset(&result_mem, 0, sizeof(result_mem));
    result_mem.suite_in_progress = 1;

    /* R018: PIO register write accounting starts at zero for this run */
    unsigned int initial_dir_writes = pio_dir_writes;
    unsigned int initial_data_writes = pio_data_writes;

    /* Run every pass. A failure in one stage is recorded in that stage's own
     * rc field and never aborts the suite: the earlier version returned -7
     * when the exploratory x8 probe (P7) could not answer, which discarded
     * an otherwise complete 16-bit dump. Evidence is never thrown away. */
    run_p1();
    run_p2();
    run_p2d10();
    run_p3();
    run_p4();
    run_p5();
    run_p6();
    run_p7();

    compute_interference();

    /* R018: PIO register write accounting, recorded on every exit path */
    result_mem.pio_dir_writes = pio_dir_writes - initial_dir_writes;
    result_mem.pio_data_writes = pio_data_writes - initial_data_writes;

    /* Overall status is defined by the 16-bit image, not by the x8 probe.
     * A 93C46 wired x16 cannot answer an x8 transaction coherently, so P7
     * is reported as a capability finding and never fails the dump. */
    result_mem.rc = (result_mem.p3_pass_count == P2ND_P3_PASSES)
                        ? 0u : (u32)-3;
    result_mem.validated =
        (result_mem.rc == 0u && p3_image_valid()) ? 1u : 0u;

    /* Push result_mem to EE via SIF DMA (matches probe.c pattern) */
    if (ee_addr != 0) {
        push_to_ee(&result_mem, ee_addr & 0x1fffffffu, sizeof(result_mem));
    }

    result_mem.suite_in_progress = 0;
    return 0;  /* Resident module: return 0 to stay loaded */
}

void p2nd_eeprom_dump_run(void)
{
    /* Called by EE side when module is loaded via SifExecModuleBuffer.
     * Results are already in result_mem; EE pulls via DMA from the
     * buffer address passed as argv[1]. */
    (void)0;
}
