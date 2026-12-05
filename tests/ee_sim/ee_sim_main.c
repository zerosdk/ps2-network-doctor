/*
 * ee_sim_main.c - the Phase 7 test harness.
 *
 * This runs the REAL iop/ee_write/ee_write.c (compiled with -DP2ND_HOST_SIM)
 * against the 93C46 model in ee_sim.c. Nothing here re-implements the module's
 * logic: run_test() is the function the IOP module calls, with the same guards,
 * the same bit-bang and the same read-back.
 *
 * Cases, in the order they run:
 *   1  healthy repair: FF00 -> 0400, one cell, read back, checksum holds
 *   2  verify mode on a faulty chip: gate refuses, no command issued
 *   3  stale plan: the chip no longer reads the approved words
 *   4  already repaired: nothing written
 *   5  write-protected chip: "wrote but readback failed", never success
 *   6  stuck bit: readback disagrees, reported as failure
 *   7  target needs a set bit: refused as not feasible
 *   8  blank identity: refused, nothing to derive from
 *   9  termination bug detector: CS and SK falling together is a violation
 *  10  no erase, no WRAL/ERAL, and no write outside word 0, in any case
 */

#include <stdio.h>
#include <string.h>

#include "ee_sim.h"

/* The module under test, unmodified. The include path is overridable so the
   same harness can be built from the project tree or from a scratch copy. */
#ifdef P2ND_SIM_MODULE
#include P2ND_SIM_MODULE
#else
#include "../../iop/ee_write/ee_write.c"
#endif

/* ------------------------------------------------------------------ */

static int failures;

static void check(int cond, const char *what)
{
    printf("  %-58s %s\n", what, cond ? "PASS" : "FAIL");
    if (!cond)
        failures++;
}

static void image(u16 *img, u16 w0, u16 w1, u16 w2, u16 w3)
{
    int i;

    for (i = 0; i < EE_SIM_WORDS; ++i)
        img[i] = 0xFFFFu;

    img[0] = w0;
    img[1] = w1;
    img[2] = w2;
    img[3] = w3;
}

static void no_side_effects(const ee_sim_t *s)
{
    check(s->op_erase == 0, "no ERASE opcode was issued");
    check(s->op_eral == 0, "no ERAL opcode was issued");
    check(s->op_wral == 0, "no WRAL opcode was issued");
    check(s->write_addr_nonzero == 0, "no write outside word 0");
}

/* ------------------------------------------------------------------ */

static void start_case(void)
{
    /* run_test() is the module's entry point and expects a zeroed page, which
       _start() normally does. Do the same here so counters never leak between
       cases - a stale counter would make a safety check pass for the wrong
       reason. */
    memset(&result_mem, 0, sizeof(result_mem));
}

static void case_healthy_repair(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[1] healthy repair: FF00 -> 0400\n");

    image(img, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    ee_sim_reset(&s, img);

    approved[0] = 0xFF00u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    start_case();
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_OK, "rc == 0");
    check(result_mem.w0_action == 1u, "word 0 was WRITTEN this run");
    check((result_mem.w0_before & 0xFFFFu) == 0xFF00u, "read FF00 before");
    check((result_mem.w0_after & 0xFFFFu) == 0x0400u, "read 0400 after");
    check(s.cell[0] == 0x0400u, "the model's cell 0 holds 0400");
    check(s.committed == 1u, "exactly one program cycle latched");
    check(s.rejected == 0u, "no cycle was refused");
    check(s.violations == 0u, "no timing violation");
    check(s.bad_frames == 0u, "no malformed frame");
    check(result_mem.w0_sum_ok == 1u, "checksum holds after the write");
    check(result_mem.neighbours_ok == 1u, "words 1..3 unchanged");
    check(s.cell[1] == 0x711Fu && s.cell[2] == 0x419Bu &&
          s.cell[3] == 0xB6BAu, "the model's words 1..3 are untouched");
    check(result_mem.ewen_sent == 1u && result_mem.ewds_sent == 1u,
          "one EWEN and one EWDS");
    check(s.ewen == 0u, "EWDS left the write latch closed");
    check(result_mem.pio_dir_writes > 0u, "PIO accounting counted writes");
    check(s.last_write_addr == 0u, "the latched address was word 0");
    no_side_effects(&s);

    /* The restored pin state: the module must leave the registers as found. */
    check(s.reg_dir == 0x00u, "PIO_DIR restored to its entry value");
}

static void case_verify_only(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[2] verify mode on a faulty chip: the gate refuses\n");

    image(img, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    ee_sim_reset(&s, img);

    approved[0] = 0xFF00u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    start_case();
    run_test(P2ND_EEW_MODE_VERIFY, approved);

    check(result_mem.rc == P2ND_EEW_ERR_GATE, "rc == gate (-13)");
    check(result_mem.w0_action == 4u, "action = refused");
    check(result_mem.ewen_sent == 0u, "EWEN was never sent");
    check(result_mem.write_cycles == 0u, "no program cycle");
    check(s.committed == 0u, "nothing latched");
    check(s.op_ewen == 0u && s.op_write == 0u, "no EWEN/WRITE frame on the wire");
    check(s.cell[0] == 0xFF00u, "word 0 is still FF00");
    no_side_effects(&s);
}

static void case_stale_plan(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[3] stale plan: the chip changed since the operator approved\n");

    image(img, 0x0400u, 0x711Fu, 0x419Bu, 0xB6BAu);   /* already repaired */
    ee_sim_reset(&s, img);

    approved[0] = 0xFF00u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    start_case();
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_ERR_PLAN_STALE, "rc == plan stale (-16)");
    check(result_mem.w0_action == 4u, "action = refused");
    check(result_mem.gate_reason == P2ND_EEW_GATE_PLAN_STALE, "gate = plan stale");
    check(result_mem.ewen_sent == 0u && result_mem.write_cycles == 0u,
          "no EWEN, no write");
    check(s.committed == 0u, "nothing latched");
    check(s.cell[0] == 0x0400u, "word 0 untouched");
    no_side_effects(&s);
}

static void case_already_repaired(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[4] already repaired: nothing written\n");

    image(img, 0x0400u, 0x711Fu, 0x419Bu, 0xB6BAu);
    ee_sim_reset(&s, img);

    approved[0] = 0x0400u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    start_case();
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_OK, "rc == 0");
    check(result_mem.w0_action == 2u, "action = already correct");
    check(result_mem.ewen_sent == 0u && result_mem.write_cycles == 0u,
          "no EWEN, no write");
    check(s.committed == 0u, "nothing latched");
    check(result_mem.w0_sum_ok == 1u, "checksum holds");
    no_side_effects(&s);
}

static void case_write_protected(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[5] write-protected chip: failure must be reported as failure\n");

    image(img, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    ee_sim_reset(&s, img);
    s.write_protected = 1;

    approved[0] = 0xFF00u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    start_case();
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_ERR_W0_WRITE, "rc == write did not take (-9)");
    check(result_mem.w0_action == 3u, "action = wrote but unverified");
    check(s.committed == 0u && s.rejected == 1u, "the model refused the cycle");
    check((result_mem.w0_after & 0xFFFFu) == 0xFF00u, "read back FF00");
    check(result_mem.w0_sum_ok == 0u, "checksum does not hold");
    no_side_effects(&s);
}

static void case_stuck_bit(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[6] stuck bit: the cell takes 0404 instead of 0400\n");

    image(img, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    ee_sim_reset(&s, img);
    s.stuck_high = 0x0004u;   /* bit 2 cannot be cleared by a write */

    approved[0] = 0xFF00u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    start_case();
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_ERR_W0_WRITE, "rc == write did not verify");
    check(result_mem.w0_action == 3u, "action = wrote but unverified");
    check(s.committed == 1u, "the cycle did latch");
    check((result_mem.w0_after & 0xFFFFu) == 0x0404u, "read back 0404");
    check(result_mem.w0_sum_ok == 0u, "checksum does not hold");
    no_side_effects(&s);
}

static void case_not_feasible(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[7] target needs a set bit: refused, no erase exists\n");

    /* word 0 = 0000 needs 0400, which requires bit 10 to go 0 -> 1. */
    image(img, 0x0000u, 0x711Fu, 0x419Bu, 0xB6BAu);
    ee_sim_reset(&s, img);

    approved[0] = 0x0000u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    start_case();
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_ERR_W0_NOT_FEASIBLE, "rc == not feasible (-15)");
    check(result_mem.ewen_sent == 0u && result_mem.write_cycles == 0u,
          "no EWEN, no write");
    check(s.committed == 0u, "nothing latched");
    check(s.op_erase == 0u, "no erase was attempted as a workaround");
    no_side_effects(&s);
}

static void case_blank_identity(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];

    printf("\n[8] blank identity: nothing to derive from\n");

    image(img, 0xFF00u, 0xFFFFu, 0xFFFFu, 0xFFFFu);
    ee_sim_reset(&s, img);

    approved[0] = 0xFF00u; approved[1] = 0xFFFFu;
    approved[2] = 0xFFFFu; approved[3] = 0xFFFFu;

    start_case();
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_ERR_W0_NO_IDENTITY, "rc == no identity (-14)");
    check(result_mem.ewen_sent == 0u && result_mem.write_cycles == 0u,
          "no EWEN, no write");
    check(s.committed == 0u, "nothing latched");
    no_side_effects(&s);
}

/*
 * The detector itself. Build 0002 shipped a write cycle that dropped CS and SK
 * in one register write; the part starts its cycle on CS falling with SK low,
 * so that sequence is not a commit edge. This case drives the model directly -
 * not through the module - to prove the detector still fires, so a future
 * regression in ee_end_cmd() cannot pass unnoticed.
 */
static void case_termination_detector(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    int i;

    printf("\n[9] termination detector: CS and SK falling together is a violation\n");

    image(img, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    ee_sim_reset(&s, img);

    /* Hand-built EWEN, correct termination. */
    p2nd_sim_reg_write(SPD_R_PIO_DIR, 0xE1u);
    p2nd_sim_reg_write(SPD_R_PIO_DATA, 0x00u);
    p2nd_sim_reg_write(SPD_R_PIO_DATA, 0x80u);          /* CS high */
    for (i = 0; i < 13; ++i) {
        int bit = (i == 0) ? 1 : ((i == 1 || i == 2) ? 0
                                  : (i == 3 || i == 4) ? 1 : 0);
        p2nd_sim_reg_write(SPD_R_PIO_DATA, bit ? 0xA0u : 0x80u);
        p2nd_sim_reg_write(SPD_R_PIO_DATA, bit ? 0xE0u : 0xC0u);
    }
    p2nd_sim_reg_write(SPD_R_PIO_DATA, 0x80u);          /* SK low */
    p2nd_sim_reg_write(SPD_R_PIO_DATA, 0x00u);          /* then CS low */
    check(s.ewen == 1u, "a correctly terminated EWEN is accepted");
    check(s.violations == 0u, "no violation on the correct edge");

    /* The Build 0002 bug: CS and SK dropped in the same write. */
    p2nd_sim_reg_write(SPD_R_PIO_DATA, 0x80u);
    for (i = 0; i < 13; ++i) {
        int bit = (i == 0) ? 1 : ((i == 1 || i == 2) ? 0
                                  : (i == 3 || i == 4) ? 1 : 0);
        p2nd_sim_reg_write(SPD_R_PIO_DATA, bit ? 0xA0u : 0x80u);
        p2nd_sim_reg_write(SPD_R_PIO_DATA, bit ? 0xE0u : 0xC0u);
    }
    p2nd_sim_reg_write(SPD_R_PIO_DATA, 0x00u);          /* both edges at once */
    check(s.violations >= 1u, "the same drop is caught as a violation");
}

int main(void)
{
    printf("PS2 Network Doctor - Phase 7 write path, against a 93C46 model\n");
    printf("module under test: iop/ee_write/ee_write.c (P2ND_HOST_SIM)\n");

    /* A harness built against the verify-only module would report the gate
       refusing everything and look like a passing safety test. Fail loudly. */
    check(EE_REPAIR_CAPABLE == 1u, "harness linked the repair-capable module");

    case_healthy_repair();
    case_verify_only();
    case_stale_plan();
    case_already_repaired();
    case_write_protected();
    case_stuck_bit();
    case_not_feasible();
    case_blank_identity();
    case_termination_detector();

    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
