/*
 * ee_write.h - Build 0002 Phase C: EEPROM word 0 repair
 *
 * ONE action, one address: program P2ND_EEW_WORD0_TARGET (0x0400) into EEPROM
 * word 0, the value the adapter's own stored checksum requires.
 *
 * THE WORD-63 PROBE IS GONE. Stage 0 existed to answer one question - does this
 * 93C46 accept a program cycle at all - and it answered it on hardware on
 * 2026-11-30 (all six steps OK, words 0..3 unchanged, word 63 left FFFF). A
 * question that is already answered does not need re-asking on every run, and
 * re-asking it means programming a cell that has no reason to be programmed.
 * This module now writes word 0 and nothing else.
 *
 * What the removal bought, all by construction rather than by discipline:
 *   * There is no ERASE command anywhere in this module. The erase opcode (11)
 *     is not implemented, so word 0 cannot be erased by this code even if the
 *     address arithmetic were wrong.
 *   * ERAL (00 10) and WRAL (00 01) are likewise not implemented.
 *   * The commands issued are exactly: READ (10), EWEN (00 11), WRITE (01),
 *     EWDS (00 00).
 *
 * Guards, in order. Every failure aborts with NO write issued:
 *   1. words 0..3 must all read successfully.
 *   2. words 1..3 must not be a blank/dead identity (all FFFF or all 0000):
 *      there would be nothing to derive from.
 *   3. the target is DERIVED from the chip, not remembered:
 *          required0 = (word3 - word1 - word2) & 0xFFFF
 *      which is the value the stock driver's own checksum equation demands.
 *      Any adapter whose identity words are self-consistent is diagnosable.
 *   4. the target must be reachable by a program cycle, which only clears
 *      bits: (word0 & target) == target. Otherwise a bit would have to go
 *      0 -> 1, which needs an erase and is refused.
 *   5. If word 0 already equals the target, nothing is written at all, so
 *      re-running cannot keep reprogramming the MAC cell.
 *
 * Verification after the write, in this order:
 *   5. word 0 must read back 0x0400.
 *   6. words 1..3 must still read 711F 419B B6BA (the write did not disturb
 *      its neighbours).
 *   7. the 16-bit sum of words 0..2 must equal the stored word 3 (B6BA). That
 *      is the checksum the stock SMAP driver itself computes.
 *   8. after EWDS, word 0 must still read 0x0400.
 *
 * All fields are u32: the struct layout is identical under the IOP and the EE
 * compiler (no longs, no enums, no padding).
 */

#ifndef P2ND_EE_WRITE_H
#define P2ND_EE_WRITE_H

#include <tamtypes.h>

#define P2ND_EEW_MAGIC   0x45455731u   /* "EEW1" */
#define P2ND_EEW_VERSION 5u            /* 5 = consent token (approved words)   */

/* Build-time write capability. `tools/build.sh --repair` compiles the IOP
 * module with P2ND_EEW_REPAIR=1; every other build compiles it with 0, and in
 * that build the EWEN and WRITE code does not exist in the binary at all. The
 * runtime mode below is the second lock: a repair-capable build still writes
 * only when the EE side asks for repair. A verify-only build cannot write even
 * if the runtime mode were somehow wrong. */
#ifndef P2ND_EEW_REPAIR
#define P2ND_EEW_REPAIR 0
#endif
#if (P2ND_EEW_REPAIR != 0) && (P2ND_EEW_REPAIR != 1)
#error "P2ND_EEW_REPAIR must be 0 or 1"
#endif

/* Runtime mode, passed by the EE side as a suffix character on argv[1]. */
#define P2ND_EEW_MODE_VERIFY 0u
#define P2ND_EEW_MODE_REPAIR 1u

/* Why the gate stopped a write that the guards had allowed. 0 = no refusal. */
#define P2ND_EEW_GATE_NONE        0u
#define P2ND_EEW_GATE_NOT_CAPABLE 1u  /* this build has no write path        */
#define P2ND_EEW_GATE_NOT_ASKED   2u  /* repair-capable, EE asked for verify */
#define P2ND_EEW_GATE_PLAN_STALE  3u  /* chip changed since the plan was shown */

/* The only writable address in this module. Word 0 is read by the stock driver
 * as the first two MAC bytes; its high byte was never programmed at the
 * factory, leaving FF00 where the stored checksum requires 0400. These are not
 * adjustable at run time. */
#define P2ND_EEW_WORD0          0u
#define P2ND_EEW_WORD0_DAMAGE   0xFF00u   /* what this adapter reads today      */
#define P2ND_EEW_WORD0_TARGET   0x0400u   /* what its own checksum requires     */

/* Words 1..3 as measured on this adapter (2026-11-27). These are reference
 * values from the primary unit, kept for the record only: since W2 the guard
 * derives the target from the chip instead of comparing against them. No code
 * refuses an adapter because its identity differs. */
#define P2ND_EEW_W1_EXPECT      0x711Fu
#define P2ND_EEW_W2_EXPECT      0x419Bu
#define P2ND_EEW_W3_EXPECT      0xB6BAu   /* also this unit's stored checksum */

#define P2ND_EEW_STEPS 5
/* Step identifiers recorded in step_id[] */
#define P2ND_EEW_STEP_W0_GUARD      1u  /* words 1..3 match, word 0 is known    */
#define P2ND_EEW_STEP_W0_WRITE      2u  /* write 0x0400 to word 0, read back    */
#define P2ND_EEW_STEP_W0_NEIGHBOURS 3u  /* words 1..3 still 711F 419B B6BA      */
#define P2ND_EEW_STEP_W0_CHECKSUM   4u  /* sum(words 0..2) == stored word 3     */
#define P2ND_EEW_STEP_W0_FINAL      5u  /* word 0 still 0x0400 after EWDS       */

/* rc values. Anything non-zero means the adapter is in a state no worse than
 * the start, except P2ND_EEW_ERR_W0_WRITE, P2ND_EEW_ERR_W0_NEIGHBOURS and
 * P2ND_EEW_ERR_W0_FINAL, which all mean a write was issued. */
#define P2ND_EEW_OK                 0
#define P2ND_EEW_ERR_W0_GUARD      -8    /* words 1..3 or word 0 unknown: NOTHING WRITTEN */
#define P2ND_EEW_ERR_W0_WRITE      -9    /* write issued, word 0 did not take 0x0400 */
#define P2ND_EEW_ERR_W0_NEIGHBOURS -10   /* word 0 took, but words 1..3 either
                                          * moved or could not be re-read -
                                          * see neighbours_ok to tell which   */
#define P2ND_EEW_ERR_W0_SUM        -11   /* word 0 took, checksum still wrong   */
#define P2ND_EEW_ERR_W0_FINAL      -12   /* word 0 lost 0x0400 after EWDS       */
#define P2ND_EEW_ERR_GATE          -13   /* the guards allowed a write but this
                                          * build/run may not write: NOTHING
                                          * WAS WRITTEN - see gate_reason      */
#define P2ND_EEW_ERR_W0_NO_IDENTITY -14  /* words 1..3 are all FFFF (erased) or
                                          * all 0000 (dead): nothing to derive
                                          * the required word 0 from - NOTHING
                                          * WAS WRITTEN                       */
#define P2ND_EEW_ERR_W0_NOT_FEASIBLE -15 /* the derived word 0 needs a bit set
                                          * that is currently clear. A program
                                          * cycle can only clear bits and this
                                          * module has no erase: NOTHING WAS
                                          * WRITTEN                           */
#define P2ND_EEW_ERR_PLAN_STALE    -16   /* the chip no longer reads the words
                                          * the operator approved: the plan is
                                          * stale, so NOTHING WAS WRITTEN     */

typedef struct {
    u32 magic;
    u32 version;
    u32 rc;
    u32 in_progress;

    /* Gate state. `capable` is compiled in (P2ND_EEW_REPAIR), `mode` is what
     * the EE side asked for at start. A verify-only artifact reports
     * mode=0 capable=0, and a repair-capable artifact asked for verify reports
     * mode=0 capable=1. Either way a write is impossible unless both are 1. */
    u32 mode;
    u32 capable;
    u32 gate_reason;   /* P2ND_EEW_GATE_*: why a write was not attempted       */

    /* w0_action: 0 = not attempted, 1 = written this run, 2 = word 0 already
     * equalled the derived target so nothing was written, 3 = the write was
     * issued but did not verify (the cell may be partially programmed), 4 = a
     * write was REQUIRED but the gate refused it (verify-only build, or repair
     * not requested by the EE).
     * Case 2 is what makes re-runs harmless; case 3 must never be reported as
     * "nothing written"; case 4 must never be reported as a repair.
     *
     * 0xFFFFFFFF in w0_before / w0_after / w0_final means "not read". */
    u32 w0_action;
    u32 w0_before;
    u32 w0_after;
    u32 w0_final;
    u32 w0_sum;        /* sum of words 0..2 as read after the write        */
    u32 w0_sum_ok;     /* w0_sum == stored word 3                          */

    /* Neighbour witness: words 1..3 read before the write and again after it.
     * They must be identical to each other and to the expected values. This is
     * the evidence that programming word 0 did not disturb the rest of the
     * MAC, now that there is no separate probe stage to provide it. */
    u32 w1_before, w2_before, w3_before;
    u32 w1_after,  w2_after,  w3_after;
    u32 neighbours_ok; /* 1 = intact, 0 = changed, 2 = not evaluated,
                        * 3 = the re-read failed (nothing measured)          */

    /* Step log: one entry per attempted step, in execution order. */
    u32 step_count;
    u32 step_id[P2ND_EEW_STEPS];
    u32 step_expect[P2ND_EEW_STEPS];
    u32 step_actual[P2ND_EEW_STEPS];
    u32 step_ok[P2ND_EEW_STEPS];

    /* Command accounting: proves what was actually issued. There is no
     * erase_cycles field because this module cannot issue an erase. */
    u32 ewen_sent;
    u32 ewds_sent;
    u32 write_cycles;
    u32 read_cycles;
    u32 verify_retries;

    /* PIO register write accounting (same discipline as eeprom_dump). */
    u32 pio_dir_writes;
    u32 pio_data_writes;

    u32 elapsed_ms;
} __attribute__((aligned(16))) p2nd_ee_write_result_t;
/* aligned(16) also rounds sizeof() up to a multiple of 16, which SIF1 DMA
 * requires for the transfer length (the module sends sizeof(result_mem)
 * verbatim). main.c asserts that invariant at compile time. */

#endif /* P2ND_EE_WRITE_H */
