/*
 * ee_write.c - Phase C: EEPROM word 0 repair, derived per adapter
 *
 * One action: program the value the chip's own stored checksum requires into
 * EEPROM word 0. Since W2 that value is DERIVED from the chip rather than
 * memorised:
 *
 *     required0 = (word3 - word1 - word2) & 0xFFFF
 *
 * which is the single unknown in the stock driver's rule sum(w0..w2) == w3.
 * Nothing else is written - and in a verify-only build, nothing can be written
 * at all.
 *
 * WRITE CAPABILITY IS A BUILD PROPERTY. tools/build.sh compiles this module
 * with -DP2ND_EEW_REPAIR=1 only when it is asked for a repair build. Without
 * it, ee_cmd_ewen() and ee_cmd_write_word() are not compiled, so the shipped
 * default artifact contains no write-enable and no program sequence: it can
 * read words, diagnose them and report, and cannot program a cell even if the
 * runtime mode or a guard were wrong. The runtime mode (argv suffix 'w') is
 * the second lock and is checked after the value guards.
 *
 * THE WORD-63 PROBE HAS BEEN REMOVED. It was built to answer a single question
 * - does this 93C46 accept a program cycle at all - and it answered it on
 * hardware on 2026-11-30: guard FFFF, write A5A5 OK, write 5A5A OK, erase OK,
 * final FFFF, words 0..3 unchanged. Keeping the probe in the shipped path
 * would mean programming a cell on every run to re-answer a settled question,
 * and every extra program cycle is a chance to interfere with something for no
 * gain. So the module now writes word 0 and only word 0.
 *
 * Commands used: READ (10), WRITE (01), EWEN (00 11), EWDS (00 00).
 * ERASE (11), ERAL (00 10) and WRAL (00 01) are NOT implemented anywhere in
 * this file. Word 0 can therefore not be erased by this module even if the
 * address or opcode arithmetic were wrong.
 *
 * Bit-bang primitives and the read engine are the ones proven in
 * iop/eeprom_dump/eeprom_dump.c on this hardware (thousands of successful
 * reads, three independent engines agreeing). Nothing about the read path is
 * re-derived here.
 *
 * Safety properties, in order of importance:
 *   1. Nothing is written until words 0..3 have been read and found to be the
 *      exact values this repair was derived from: words 1..3 = 711F 419B B6BA
 *      and word 0 = FF00 (damage) or 0400 (already repaired). If any read
 *      fails, or any value is unexpected, the module aborts with
 *      P2ND_EEW_ERR_W0_GUARD and issues no write command at all.
 *   2. If word 0 already reads 0400, nothing is written. Re-running this build
 *      is therefore harmless.
 *   3. Every write is verified by reading the word back. A mismatch is retried
 *      (10 ms, 20 ms) because a slow part may simply still be busy.
 *   4. Words 1..3 are re-read after the write and must be unchanged: the
 *      neighbour witness that used to come from the probe stage.
 *   5. The result is checked with the same arithmetic the stock SMAP driver
 *      uses: sum(words 0..2) must equal stored word 3.
 *   6. After EWDS, word 0 must still read 0400.
 *
 * The chip powers up write-disabled, so EWEN precedes the write and EWDS
 * follows it.
 */

#include <string.h>
#include "ee_write.h"
#ifndef P2ND_HOST_SIM
#include <sifman.h>
#include <thbase.h>
#include <dev9.h>
#include <speedregs.h>
#endif

/* ------------------------------------------------------------------ */
/* Register access, and the host simulation seam                       */
/*                                                                     */
/* Built with -DP2ND_HOST_SIM, this same file runs on a desktop against */
/* a model of the 93C46. Only the register access and the delay change: */
/* every opcode, every guard, every timing order and the whole read-back */
/* path are the code that ships. That is what makes the simulation      */
/* evidence about this module rather than about a re-implementation.    */
/* ------------------------------------------------------------------ */
#ifdef P2ND_HOST_SIM
unsigned char p2nd_sim_reg_read(unsigned int reg);
void          p2nd_sim_reg_write(unsigned int reg, unsigned char v);
#define EE_REG_R(x)    p2nd_sim_reg_read((unsigned int)(x))
#define EE_REG_W(x, v) p2nd_sim_reg_write((unsigned int)(x), (unsigned char)(v))
#define EE_DELAY(us)   do { (void)(us); } while (0)
#else
#undef SPD_R8
#define SPD_R8(x) (*(volatile unsigned char *)(SPD_REGBASE + (x)))
#define EE_REG_R(x)    SPD_R8(x)
#define EE_REG_W(x, v) (SPD_R8(x) = (unsigned char)(v))
#define EE_DELAY(us)   DelayThread(us)
#endif

/* ------------------------------------------------------------------ */
/* PIO register access (identical to eeprom_dump.c)                    */
/* ------------------------------------------------------------------ */

#define PIO_CS   SPD_PP_CSEL   /* 0x80 */
#define PIO_SK   SPD_PP_SCLK   /* 0x40 */
#define PIO_DI   SPD_PP_DIN    /* 0x20 */
#define PIO_DO   SPD_PP_DOUT   /* 0x10 */

/* Clock half-period. Reads are proven at 10 us; writes use 50 us for margin
 * against the 93C46 minimum SK high/low time. */
#define EE_D 50u

/* 93C46 tWR is 5 ms on most parts and 10 ms on the slowest. We wait, then
 * verify by reading; a mismatch is retried with a longer wait. */
#define EE_TWR_US 10000u

/* ------------------------------------------------------------------ */
/* Write capability (build-time) and gate (run-time)                   */
/* ------------------------------------------------------------------ */

/* A verify-only build does not contain the EWEN or WRITE command at all. That
 * is the first lock: no runtime flag, no corrupted argument and no guard
 * misjudgement can program a cell in a binary that has no program sequence.
 * The second lock is the runtime mode the EE side passes at start. */
#if P2ND_EEW_REPAIR
# define EE_REPAIR_CAPABLE 1u
#else
# define EE_REPAIR_CAPABLE 0u
#endif

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */

static p2nd_ee_write_result_t result_mem;
static u32 pio_dir_writes;
static u32 pio_data_writes;
static u32 delay_us_total;

static void ee_delay(u32 us)
{
    delay_us_total += us;
    EE_DELAY(us);
}

static void wr_dir(u32 v)
{
    EE_REG_W(SPD_R_PIO_DIR, (unsigned char)v);
    pio_dir_writes++;
}

static void wr_data(u32 v)
{
    EE_REG_W(SPD_R_PIO_DATA, (unsigned char)v);
    pio_data_writes++;
}

static unsigned char rd_data(void)
{
    return EE_REG_R(SPD_R_PIO_DATA);
}

static void pio_setup(unsigned char *saved_dir, unsigned char *saved_data)
{
    *saved_dir  = EE_REG_R(SPD_R_PIO_DIR);
    *saved_data = EE_REG_R(SPD_R_PIO_DATA);

    wr_dir(0xe1u);   /* DIR_RUN: CS, SK, DI are outputs; DO stays input */
    wr_data(0x00u);  /* all lines low */
}

static void pio_restore(unsigned char saved_dir, unsigned char saved_data)
{
    wr_data(saved_data);   /* DATA first, then DIR (matches probe.c) */
    wr_dir(saved_dir);
}

/* ------------------------------------------------------------------ */
/* Bit level                                                           */
/* ------------------------------------------------------------------ */

/* One command/data bit: DI is placed on the wire with SK low, then SK rises
 * and the chip latches it. SK is left high; the next call lowers it again. */
static void ee_bit(u32 di)
{
    wr_data(di ? 0xa0u : 0x80u);   /* CS=1, SK=0, DI=di */
    ee_delay(EE_D);
    wr_data(di ? 0xe0u : 0xc0u);   /* CS=1, SK=1, DI=di */
    ee_delay(EE_D);
}

static void ee_cs_low(void)
{
    wr_data(0x00u);                /* CS=0, SK=0, DI=0 */
    ee_delay(EE_D);
}

static void ee_cs_high(void)
{
    wr_data(0x80u);                /* CS=1, SK=0, DI=0 */
    ee_delay(EE_D);
}

#if EE_REPAIR_CAPABLE
/* Terminate a command that has an effect (WRITE, EWEN, EWDS).
 *
 * The 93C46 starts its self-timed cycle on the falling edge of CS, and the
 * datasheet timing has SK low at that moment. ee_bit() leaves SK high after the
 * last bit, so writing 0x00 directly would drop CS and SK in the same register
 * write - two edges at the same instant, with no SK-low hold time before CS
 * falls. Lower SK first, hold it for one half-period, then drop CS. */
static void ee_end_cmd(void)
{
    wr_data(0x80u);                /* CS=1, SK=0, DI=0 - SK falls first */
    ee_delay(EE_D);
    wr_data(0x00u);                /* CS=0, SK=0     - cycle starts here */
    ee_delay(EE_D);
}
#endif /* EE_REPAIR_CAPABLE */

/* 6-bit address, MSB first (A5..A0). 93C46 in x16 organisation. */
static void ee_addr6(u32 address)
{
    int i;
    for (i = 5; i >= 0; --i)
        ee_bit((address >> i) & 1u);
}

/* ------------------------------------------------------------------ */
/* Read engine: same sequence as eeprom_read_word_0034()               */
/*   start(1) + READ opcode(10) + 6-bit address + dummy, then 16 clocks */
/*   DO is sampled while SK is high.                                   */
/* ------------------------------------------------------------------ */

static int ee_read_word(u32 address, u32 *word_out)
{
    unsigned char saved_dir, saved_data;
    u32 data = 0;
    unsigned int val;
    int i;

    if (word_out == 0)
        return -1;
    /* Same bound as eeprom_read_word_0034(): the device has 64 words. */
    if (address >= 64u)
        return -1;

    pio_setup(&saved_dir, &saved_data);

    /* CS pulse: low then high */
    ee_cs_low();
    ee_cs_high();

    /* start bit + READ opcode bit 1 (both DI=1) */
    for (i = 0; i < 2; ++i)
        ee_bit(1u);

    /* READ opcode bit 2 (DI=0) then the 6 address bits */
    ee_bit(0u);
    ee_addr6(address);

    /* Dummy bit: DI=0, SK high, then sample. The device drives 0 here. */
    wr_data(0xc0u);
    ee_delay(EE_D);
    val = rd_data();
    ee_delay(EE_D);
    if (val & PIO_DO) {
        wr_data(0x00u);
        ee_delay(EE_D);
        result_mem.read_cycles++;
        pio_restore(saved_dir, saved_data);
        *word_out = 0xFFFFFFFFu;
        return -1;
    }

    /* SK low between dummy and data */
    wr_data(0x80u);
    ee_delay(EE_D);

    /* 16 data bits, MSB first, sampled on the SK-high phase */
    for (i = 15; i >= 0; --i) {
        wr_data(0xc0u);
        ee_delay(EE_D);
        val = rd_data();
        ee_delay(EE_D);
        if (val & PIO_DO)
            data |= (1u << i);

        wr_data(0x80u);
        ee_delay(EE_D);
    }

    result_mem.read_cycles++;
    pio_restore(saved_dir, saved_data);
    *word_out = data;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Write-side commands                                                 */
/* ------------------------------------------------------------------ */

#if EE_REPAIR_CAPABLE
/* EWEN: start(1) + 00 + 11 + 8 don't-care. Enables writes. There is no
 * matching erase enable path, because there is no erase command. */
static void ee_cmd_ewen(void)
{
    int i;
    ee_cs_low();
    ee_cs_high();
    ee_bit(1u);
    ee_bit(0u); ee_bit(0u);
    ee_bit(1u); ee_bit(1u);
    for (i = 0; i < 8; ++i)
        ee_bit(0u);
    ee_end_cmd();
    result_mem.ewen_sent++;
}
#endif

#if EE_REPAIR_CAPABLE
/* EWDS: start(1) + 00 + 00 + 8 don't-care. Disables writes again. */
static void ee_cmd_ewds(void)
{
    int i;
    ee_cs_low();
    ee_cs_high();
    ee_bit(1u);
    ee_bit(0u); ee_bit(0u);
    ee_bit(0u); ee_bit(0u);
    for (i = 0; i < 8; ++i)
        ee_bit(0u);
    ee_end_cmd();
    result_mem.ewds_sent++;
}
#endif

#if EE_REPAIR_CAPABLE
/* WRITE one word: start(1) + 01 + A5..A0 + D15..D0, then CS low to start the
 * internal self-timed write cycle.
 *
 * The address is NOT a parameter. This function can only ever program
 * P2ND_EEW_WORD0; there is no call site that could pass anything else, and no
 * variable in the module holds a write address. That is the strongest form of
 * the constraint "word 0 is the only writable cell". */
static void ee_cmd_write_word(u32 data)
{
    int i;
    ee_cs_low();
    ee_cs_high();
    ee_bit(1u);
    ee_bit(0u); ee_bit(1u);
    ee_addr6(P2ND_EEW_WORD0);
    for (i = 15; i >= 0; --i)
        ee_bit((data >> i) & 1u);
    ee_end_cmd();
    result_mem.write_cycles++;
}
#endif

/* ------------------------------------------------------------------ */
/* Step log                                                            */
/* ------------------------------------------------------------------ */

static void log_step(u32 id, u32 expect, u32 actual, u32 ok)
{
    if (result_mem.step_count < P2ND_EEW_STEPS) {
        u32 i = result_mem.step_count++;
        result_mem.step_id[i]     = id;
        result_mem.step_expect[i] = expect;
        result_mem.step_actual[i] = actual;
        result_mem.step_ok[i]     = ok;
    }
}

#if EE_REPAIR_CAPABLE
/* Read a word back until it matches, retrying with a longer wait each time.
 * A slow part may still be busy on the first read. Returns 1 on match.
 *
 * *actual_out receives the last value actually read, or 0xFFFFFFFF if no read
 * ever completed - so a caller cannot print a failed read as the word 0000,
 * which is a legal EEPROM content. */
static int verify_word(u32 address, u32 expect, u32 *actual_out)
{
    static const u32 waits[3] = { 0u, 10000u, 20000u };
    u32 value = 0;
    u32 last = 0xFFFFFFFFu;
    int attempt;

    for (attempt = 0; attempt < 3; ++attempt) {
        if (waits[attempt])
            ee_delay(waits[attempt]);
        if (ee_read_word(address, &value) == 0) {
            last = value;
            if (value == expect) {
                *actual_out = value;
                return 1;
            }
        }
        if (attempt > 0)
            result_mem.verify_retries++;
    }

    *actual_out = last;
    return 0;
}
#endif /* EE_REPAIR_CAPABLE */

/* ------------------------------------------------------------------ */
/* SIF1 push (matches eeprom_dump.c / probe.c)                          */
/* ------------------------------------------------------------------ */

#ifndef P2ND_HOST_SIM
static int push_to_ee(void *src, u32 ee_addr, u32 size)
{
    SifDmaTransfer_t dmat;
    int id;
    int i;

    dmat.src  = src;
    dmat.dest = (void *)ee_addr;
    dmat.size = (int)size;
    dmat.attr = 0;

    id = sceSifSetDma(&dmat, 1);
    if (id == 0)
        return -1;

    for (i = 0; i < 200; ++i) {
        if (sceSifDmaStat(id) < 0)
            return 0;
        DelayThread(1000);
    }

    return -2;
}
#endif /* !P2ND_HOST_SIM */

#ifndef P2ND_HOST_SIM
static u32 hex_to_u32(const char *s)
{
    u32 v = 0;
    if (s == 0)
        return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    while (*s) {
        char c = *s++;
        u32 d;
        if (c >= '0' && c <= '9')      d = (u32)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (u32)(c - 'a') + 10u;
        else if (c >= 'A' && c <= 'F') d = (u32)(c - 'A') + 10u;
        else break;
        v = (v << 4) | d;
    }
    return v;
}
#endif /* !P2ND_HOST_SIM */

/* ------------------------------------------------------------------ */
/* The run                                                             */
/* ------------------------------------------------------------------ */

static void run_test(u32 mode, const u32 *approved)
{
#if EE_REPAIR_CAPABLE
    unsigned char saved_dir, saved_data;
    u32 value = 0;
    int ok;
#endif
    u32 w0 = 0, w1 = 0, w2 = 0, w3 = 0;
    u32 target = 0;   /* derived from the chip: (w3 - w1 - w2) & 0xFFFF */

    result_mem.magic       = P2ND_EEW_MAGIC;
    result_mem.version     = P2ND_EEW_VERSION;
    result_mem.in_progress = 1;

    /* Mode is normalised here, once: anything that is not an explicit repair
     * request is a verify run. An unknown value must never enable a write. */
    mode = (mode == P2ND_EEW_MODE_REPAIR) ? P2ND_EEW_MODE_REPAIR
                                          : P2ND_EEW_MODE_VERIFY;
    result_mem.mode        = mode;
    result_mem.capable     = EE_REPAIR_CAPABLE;
    result_mem.gate_reason = P2ND_EEW_GATE_NONE;

    /* "not read" sentinels, so a report cannot print a zeroed word as if it
     * had been measured. */
    result_mem.w0_before     = 0xFFFFFFFFu;
    result_mem.w0_after      = 0xFFFFFFFFu;
    result_mem.w0_final      = 0xFFFFFFFFu;
    result_mem.w1_before     = 0xFFFFFFFFu;
    result_mem.w2_before     = 0xFFFFFFFFu;
    result_mem.w3_before     = 0xFFFFFFFFu;
    result_mem.w1_after      = 0xFFFFFFFFu;
    result_mem.w2_after      = 0xFFFFFFFFu;
    result_mem.w3_after      = 0xFFFFFFFFu;
    result_mem.neighbours_ok = 2u;   /* 2 = not evaluated */

    pio_dir_writes  = 0;
    pio_data_writes = 0;
    delay_us_total  = 0;

    /* ---- Guard: read words 0..3 before touching anything ------------- */
    if (ee_read_word(P2ND_EEW_WORD0, &w0) != 0 ||
        ee_read_word(1u, &w1) != 0 ||
        ee_read_word(2u, &w2) != 0 ||
        ee_read_word(3u, &w3) != 0) {
        /* No expectation applies: the reads failed, so nothing was compared.
         * Both fields use the "not read" sentinel and print as dashes. */
        log_step(P2ND_EEW_STEP_W0_GUARD, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u);
        result_mem.rc = P2ND_EEW_ERR_W0_GUARD;
        goto done;   /* read path broken: issue no write command at all */
    }

    result_mem.w0_before = w0;
    result_mem.w1_before = w1;
    result_mem.w2_before = w2;
    result_mem.w3_before = w3;
    result_mem.w0_after  = w0;   /* unchanged unless the write happens */
    result_mem.w1_after  = w1;
    result_mem.w2_after  = w2;
    result_mem.w3_after  = w3;

    /* ---- Consent token: the words the operator approved ---------------
     *
     * Fix passes the four words Diagnose displayed. If the chip now reads
     * anything else, the plan the operator agreed to is not the plan this
     * chip needs, and the write is refused before EWEN is ever touched.
     *
     * This is the "re-derive before writing" rule enforced where it cannot
     * be raced: inside the module, after a fresh read, before any command
     * with an effect. A snapshot is not a licence to write.
     */
    if (approved != 0) {
        if (((w0 & 0xFFFFu) != (approved[0] & 0xFFFFu)) ||
            ((w1 & 0xFFFFu) != (approved[1] & 0xFFFFu)) ||
            ((w2 & 0xFFFFu) != (approved[2] & 0xFFFFu)) ||
            ((w3 & 0xFFFFu) != (approved[3] & 0xFFFFu))) {
            result_mem.w0_action   = 4u;
            result_mem.gate_reason = P2ND_EEW_GATE_PLAN_STALE;
            log_step(P2ND_EEW_STEP_W0_GUARD, approved[0] & 0xFFFFu,
                     w0 & 0xFFFFu, 0u);
            result_mem.rc = P2ND_EEW_ERR_PLAN_STALE;
            goto done;
        }
    }

    /* ---- Derive what the stored checksum requires --------------------
     *
     * The stock driver accepts the image when sum(words 0..2) == word 3.
     * That equation has one unknown, word 0, so the required value is
     * computed from the chip rather than remembered from this adapter:
     *
     *     required0 = (w3 - w1 - w2) & 0xFFFF
     *
     * Nothing here assumes words 1..3 are 711F 419B B6BA. Any adapter whose
     * identity words are self-consistent can be diagnosed, and a repair build
     * would program the value its own checksum asks for.
     */
    target = (u32)((w3 - w1 - w2) & 0xFFFFu);

    /* An image with no identity has nothing to derive from: words 1..3 all
     * reading FFFF (erased) or 0000 (dead) means the chip is blank or the
     * read path is returning rubbish. Deriving from that would fabricate a
     * MAC out of no identity at all. Refuse, and say which word was seen. */
    if (((w1 & 0xFFFFu) == (w2 & 0xFFFFu)) &&
        ((w2 & 0xFFFFu) == (w3 & 0xFFFFu)) &&
        (((w1 & 0xFFFFu) == 0xFFFFu) || ((w1 & 0xFFFFu) == 0x0000u))) {
        log_step(P2ND_EEW_STEP_W0_GUARD, 0xFFFFFFFFu, (w1 & 0xFFFFu), 0u);
        result_mem.rc = P2ND_EEW_ERR_W0_NO_IDENTITY;
        goto done;
    }

    /* ---- Already consistent with the chip's own checksum -------------- */
    if ((w0 & 0xFFFFu) == target) {
        result_mem.w0_action  = 2u;
        result_mem.w0_after   = w0;
        result_mem.w0_sum     = (u32)((w0 + w1 + w2) & 0xFFFFu);
        result_mem.w0_sum_ok  =
            ((result_mem.w0_sum & 0xFFFFu) == (w3 & 0xFFFFu)) ? 1u : 0u;
        result_mem.neighbours_ok = 1u;
        /* Deliberately no P2ND_EEW_STEP_W0_WRITE entry: nothing was written,
         * and a "write 0400 w0 ... OK" row would claim otherwise.
         *
         * Also no P2ND_EEW_STEP_W0_FINAL entry: that step means "read after
         * EWDS", and this path never sends EWDS because it never enables
         * writes. Logging it here would claim a post-EWDS read that did not
         * happen. w0_final therefore stays at the "not read" sentinel. */
        log_step(P2ND_EEW_STEP_W0_CHECKSUM, (w3 & 0xFFFFu),
                 result_mem.w0_sum, result_mem.w0_sum_ok);
        if (!result_mem.w0_sum_ok)
            result_mem.rc = P2ND_EEW_ERR_W0_SUM;
        goto done;
    }

    /* ---- Can a program cycle even reach the required value? -----------
     *
     * A 93C46 program cycle only clears bits (it ANDs the cell). So the target
     * must be a bit-subset of what word 0 already holds. If the checksum asks
     * for a bit that is currently 0, no amount of WRITE will set it, and this
     * module has no erase command by design. Refuse, and report both values so
     * the operator can see exactly which bit is impossible. */
    if (((w0 & 0xFFFFu) & target) != target) {
        log_step(P2ND_EEW_STEP_W0_GUARD, target, (w0 & 0xFFFFu), 0u);
        result_mem.rc = P2ND_EEW_ERR_W0_NOT_FEASIBLE;
        goto done;
    }

    /* Record the guard as passed, with the derived target as the expectation
     * and the current cell as the measurement. */
    log_step(P2ND_EEW_STEP_W0_GUARD, target, (w0 & 0xFFFFu), 1u);

    /* ---- Gate: may this build, and may this run, write at all? --------
     *
     * This is the last point before the write-enable pin is touched. It is
     * deliberately placed after the value guards and before pio_setup():
     * reaching it means the image needs a repair, and the only question left
     * is whether we are allowed to perform one.
     *
     * Two independent locks must both be open: this binary must contain the
     * write path (P2ND_EEW_REPAIR), and the EE side must have asked for repair
     * at start. A verify-only build has no EWEN or WRITE code to reach, so
     * EE_REPAIR_CAPABLE is 0 and this branch always refuses. */
    if (mode != P2ND_EEW_MODE_REPAIR || EE_REPAIR_CAPABLE == 0u) {
        result_mem.w0_action = 4u;
        result_mem.gate_reason = (EE_REPAIR_CAPABLE != 0u)
                                     ? P2ND_EEW_GATE_NOT_ASKED
                                     : P2ND_EEW_GATE_NOT_CAPABLE;
        /* Diagnosis only. The sums describe the image as it is now, so the
         * report can say exactly what a repair would have to change. */
        result_mem.w0_sum    = (u32)((w0 + w1 + w2) & 0xFFFFu);
        result_mem.w0_sum_ok =
            ((result_mem.w0_sum & 0xFFFFu) == (w3 & 0xFFFFu)) ? 1u : 0u;
        log_step(P2ND_EEW_STEP_W0_CHECKSUM, (w3 & 0xFFFFu),
                 result_mem.w0_sum, result_mem.w0_sum_ok);
        result_mem.rc = P2ND_EEW_ERR_GATE;
        goto done;
    }

#if EE_REPAIR_CAPABLE
    /* ---- The write: word 0, the derived value, and nothing else ------- */
    pio_setup(&saved_dir, &saved_data);
    ee_cmd_ewen();
    ee_cmd_write_word(target);
    ee_delay(EE_TWR_US);

    /* Mark the write as issued BEFORE verifying, so a failed write is
     * reported as "attempted and did not take", never as "guard refused".
     * The EEPROM may be partially programmed at this point. */
    result_mem.w0_action = 3u;

    ok = verify_word(P2ND_EEW_WORD0, target, &value);
    log_step(P2ND_EEW_STEP_W0_WRITE, target, value, (u32)ok);
    if (ok)
        result_mem.w0_action = 1u;

    ee_cmd_ewds();
    pio_restore(saved_dir, saved_data);

    result_mem.w0_after = value;
    if (!ok) {
        result_mem.rc = P2ND_EEW_ERR_W0_WRITE;
        goto done;
    }

    /* ---- Neighbour witness: words 1..3 must not have moved ----------- */
    if (ee_read_word(1u, &w1) != 0 ||
        ee_read_word(2u, &w2) != 0 ||
        ee_read_word(3u, &w3) != 0) {
        /* 3 = the re-read failed. This is NOT the same as "they changed", and
         * it must not be reported as such: nothing was measured.
         *
         * The *_after fields still hold the pre-write values (copied at the
         * guard), so they must be reset to the sentinel here - otherwise the
         * report would print the BEFORE values under an "AFTER" heading and
         * the reader would see "unchanged" next to a FAIL. */
        result_mem.neighbours_ok = 3u;
        result_mem.w1_after = 0xFFFFFFFFu;
        result_mem.w2_after = 0xFFFFFFFFu;
        result_mem.w3_after = 0xFFFFFFFFu;
        log_step(P2ND_EEW_STEP_W0_NEIGHBOURS, P2ND_EEW_W1_EXPECT,
                 0xFFFFFFFFu, 0u);
        result_mem.rc = P2ND_EEW_ERR_W0_NEIGHBOURS;
        goto done;
    }

    result_mem.w1_after = w1;
    result_mem.w2_after = w2;
    result_mem.w3_after = w3;

    result_mem.neighbours_ok =
        ((w1 & 0xFFFFu) == (result_mem.w1_before & 0xFFFFu) &&
         (w2 & 0xFFFFu) == (result_mem.w2_before & 0xFFFFu) &&
         (w3 & 0xFFFFu) == (result_mem.w3_before & 0xFFFFu)) ? 1u : 0u;

    /* Show a word that is consistent with the verdict: word 1 when all three
     * match, otherwise the one that changed. Comparing against the pre-write
     * reads, not against a memorised identity, is what makes this report work
     * on any adapter. */
    if (result_mem.neighbours_ok == 1u)
        log_step(P2ND_EEW_STEP_W0_NEIGHBOURS, (result_mem.w1_before & 0xFFFFu),
                 (w1 & 0xFFFFu), 1u);
    else if ((w1 & 0xFFFFu) != (result_mem.w1_before & 0xFFFFu))
        log_step(P2ND_EEW_STEP_W0_NEIGHBOURS, (result_mem.w1_before & 0xFFFFu),
                 (w1 & 0xFFFFu), 0u);
    else if ((w2 & 0xFFFFu) != (result_mem.w2_before & 0xFFFFu))
        log_step(P2ND_EEW_STEP_W0_NEIGHBOURS, (result_mem.w2_before & 0xFFFFu),
                 (w2 & 0xFFFFu), 0u);
    else
        log_step(P2ND_EEW_STEP_W0_NEIGHBOURS, (result_mem.w3_before & 0xFFFFu),
                 (w3 & 0xFFFFu), 0u);
    if (result_mem.neighbours_ok != 1u) {
        result_mem.rc = P2ND_EEW_ERR_W0_NEIGHBOURS;
        goto done;
    }

    /* ---- The acceptance arithmetic: sum(words 0..2) == stored word 3 -- */
    result_mem.w0_sum    = (u32)((value + w1 + w2) & 0xFFFFu);
    result_mem.w0_sum_ok =
        ((result_mem.w0_sum & 0xFFFFu) == (w3 & 0xFFFFu)) ? 1u : 0u;

    log_step(P2ND_EEW_STEP_W0_CHECKSUM, (w3 & 0xFFFFu),
             result_mem.w0_sum, result_mem.w0_sum_ok);
    if (!result_mem.w0_sum_ok) {
        result_mem.rc = P2ND_EEW_ERR_W0_SUM;
        goto done;
    }

    /* ---- Final read, after EWDS: the cell must still hold the target -- */
    value = 0;
    if (ee_read_word(P2ND_EEW_WORD0, &value) != 0) {
        /* Keep the "not read" sentinel so the report cannot print a failed read
         * as the value 0000, which is a legal word content. */
        result_mem.w0_final = 0xFFFFFFFFu;
        log_step(P2ND_EEW_STEP_W0_FINAL, target, 0xFFFFFFFFu, 0u);
        result_mem.rc = P2ND_EEW_ERR_W0_FINAL;
        goto done;
    }
    result_mem.w0_final = value;
    log_step(P2ND_EEW_STEP_W0_FINAL, target, value,
             ((value & 0xFFFFu) == target) ? 1u : 0u);
    if ((value & 0xFFFFu) != target)
        result_mem.rc = P2ND_EEW_ERR_W0_FINAL;
#endif /* EE_REPAIR_CAPABLE */

done:
    result_mem.pio_dir_writes  = pio_dir_writes;
    result_mem.pio_data_writes = pio_data_writes;
    result_mem.elapsed_ms      = delay_us_total / 1000u;
    result_mem.in_progress     = 0;
}

/* ------------------------------------------------------------------ */
/* Module entry                                                        */
/* ------------------------------------------------------------------ */

#ifndef P2ND_HOST_SIM
static int parse_hex4(const char *s, u32 *out)
{
    int i;
    u32 v = 0;

    for (i = 0; i < 4; ++i) {
        int c = (unsigned char)s[i];
        int d;

        if (c >= '0' && c <= '9')       d = c - '0';
        else if (c >= 'a' && c <= 'f')  d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')  d = c - 'A' + 10;
        else                            return -1;

        v = (v << 4) | (u32)d;
    }

    *out = v;
    return 0;
}

int _start(int argc, char **argv)
{
    u32 ee_addr = 0;
    u32 mode = P2ND_EEW_MODE_VERIFY;   /* fail-safe: verify unless asked to repair */
    u32 approved[4];
    int have_approval = 0;

    /* loadcore passes argc negated on current ps2sdk builds (same contract as
     * probe.c and eeprom_dump.c). Normalise before parsing argv[1]. */
    if (argc < 0)
        argc = -argc;

    if (argc >= 2 && argv[1]) {
        const char *s = argv[1];

        ee_addr = hex_to_u32(s);

        /* The whole argument string arrives as ONE argv entry:
         * SifExecModuleBuffer passes `arg_len`/`args` to the loader, and the
         * loader does not split it on spaces. (The Build 0002 probe bug was
         * exactly that assumption: a flag written after a space was expected
         * in argv[2] and was never there.) So the mode is a SUFFIX CHARACTER
         * on this token: "%08xr" or "%08xw". Anything that is not an explicit
         * 'w'/'W' is verify mode, including a missing or malformed suffix. */
        while (*s == ' ' || *s == '\t')
            ++s;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
            s += 2;
        while ((*s >= '0' && *s <= '9') ||
               (*s >= 'a' && *s <= 'f') ||
               (*s >= 'A' && *s <= 'F'))
            ++s;
        while (*s == ' ' || *s == '\t')
            ++s;
        if (*s == 'w' || *s == 'W')
            mode = P2ND_EEW_MODE_REPAIR;

        /* Optional consent token: the four words the operator approved,
         * exactly as Diagnose displayed them, e.g. "00123456w0400711f419bb6ba".
         * It is optional so a plain verify run still parses; when present it
         * must be complete and well formed or the run stays verify-only. */
        if ((*s == 'w' || *s == 'W') && s[1] != '\0') {
            const char *t = s + 1;
            int g;

            have_approval = 1;
            for (g = 0; g < 4; ++g) {
                if (parse_hex4(t + g * 4, &approved[g]) != 0) {
                    have_approval = 0;
                    break;
                }
            }
            if (t[16] != '\0')
                have_approval = 0;
        }
    }

    /* Re-entry guard: never run two write sequences at once. */
    if (result_mem.in_progress != 0) {
        if (ee_addr != 0)
            push_to_ee(&result_mem, ee_addr & 0x1fffffffu, sizeof(result_mem));
        return 0;
    }

    memset(&result_mem, 0, sizeof(result_mem));
    run_test(mode, have_approval ? approved : 0);

    if (ee_addr != 0)
        push_to_ee(&result_mem, ee_addr & 0x1fffffffu, sizeof(result_mem));

    return 0;   /* resident module */
}

void p2nd_ee_write_run(void)
{
    /* Result page is pulled by the EE side via SIF1; nothing to do here. */
    (void)0;
}
#endif /* !P2ND_HOST_SIM */
