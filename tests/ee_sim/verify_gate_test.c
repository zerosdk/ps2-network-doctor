/*
 * verify_gate_test.c - the shipped default artifact's lock, on the host.
 *
 * tools/build.sh compiles iop/ee_write with -DP2ND_EEW_REPAIR=0 unless it is
 * asked for --repair. In that build the EWEN and WRITE sequences do not exist,
 * so the module must refuse a repair request with P2ND_EEW_ERR_GATE even though
 * the caller asked for mode REPAIR and the chip is a real FF00 fault that a
 * repair build would fix.
 *
 * This is the negative twin of ee_sim_main.c: that one proves the write works
 * when it is compiled in, this one proves it cannot happen when it is not.
 * Both must pass before a repair artifact is shipped, and this one must pass
 * for every artifact that is not a repair build.
 */

#include <stdio.h>
#include <string.h>

#include "ee_sim.h"

#include "../../iop/ee_write/ee_write.c"

static int failures;

static void check(int cond, const char *what)
{
    printf("  %-52s %s\n", what, cond ? "PASS" : "FAIL");
    if (!cond)
        failures++;
}

int main(void)
{
    static ee_sim_t s;
    u16 img[EE_SIM_WORDS];
    u32 approved[4];
    int i;

    printf("PS2 Network Doctor - VERIFY-only module cannot write, even if asked\n");

    printf("\n[0] this module really is the verify-only build\n");
    check(EE_REPAIR_CAPABLE == 0u, "EE_REPAIR_CAPABLE == 0");

    for (i = 0; i < EE_SIM_WORDS; ++i)
        img[i] = 0xFFFFu;
    img[0] = 0xFF00u;   /* the real fault: a repair build would write 0400 */
    img[1] = 0x711Fu;
    img[2] = 0x419Bu;
    img[3] = 0xB6BAu;

    ee_sim_reset(&s, img);
    approved[0] = 0xFF00u; approved[1] = 0x711Fu;
    approved[2] = 0x419Bu; approved[3] = 0xB6BAu;

    memset(&result_mem, 0, sizeof(result_mem));

    printf("\n[1] caller asks for REPAIR on a genuinely damaged chip\n");
    run_test(P2ND_EEW_MODE_REPAIR, approved);

    check(result_mem.rc == P2ND_EEW_ERR_GATE, "rc == gate (-13)");
    check(result_mem.w0_action == 4u, "action = refused");
    check(result_mem.capable == 0u, "the module reports itself not capable");
    check(result_mem.ewen_sent == 0u && result_mem.write_cycles == 0u,
          "no EWEN, no program cycle");
    check(s.op_ewen == 0u && s.op_write == 0u, "no EWEN/WRITE frame on the wire");
    check(s.committed == 0u, "nothing latched");
    check(s.cell[0] == 0xFF00u, "word 0 still reads FF00");
    check(s.op_erase == 0u && s.op_eral == 0u && s.op_wral == 0u,
          "no erase opcode was issued");

    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
