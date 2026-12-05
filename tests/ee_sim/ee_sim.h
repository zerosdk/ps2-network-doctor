/*
 * ee_sim.h - a model of one 93C46 (x16, 64 words) on the other side of the
 * three wires the module bit-bangs.
 *
 * What it models, and why each part matters:
 *
 *   framing      a frame must start with a 1, and carry the full opcode,
 *                address and data fields. A malformed frame is ignored, as the
 *                real part ignores it - and counted, so the test can see it.
 *   EWEN         a WRITE without a preceding EWEN is refused. The real chip
 *                does this; so does the model, which is how "did we forget to
 *                enable?" becomes a test failure instead of a silent no-op.
 *   commit edge  the self-timed cycle starts on CS falling with SK already low.
 *                Two edges at once is not that, and is counted as a violation.
 *                This is the Build 0002 bug, kept as a permanent guard.
 *   bit clearing a program cycle ANDs the cell. It cannot set a bit, so a
 *                target that needs 0 -> 1 is unreachable here too.
 *   erase        ERASE sets the word to FFFF. The model implements it so that
 *                "the module never issues one" can be asserted rather than
 *                assumed.
 *   read-out     after the READ opcode and address the part drives a dummy 0
 *                and then 16 data bits, MSB first, sampled while SK is high.
 *
 * Faults can be injected (write protect, a stuck bit) so the module's failure
 * reporting is exercised, not just its success path.
 */
#ifndef P2ND_EE_SIM_H
#define P2ND_EE_SIM_H

#include <tamtypes.h>

#define EE_SIM_WORDS 64

typedef struct {
    /* Storage */
    u16 cell[EE_SIM_WORDS];

    /* Injection */
    int write_protected;   /* every WRITE is accepted then ignored        */
    u16 stuck_high;        /* bits a program cycle cannot clear (weak cell)  */

    /* Observed */
    unsigned int committed;    /* writes that latched                      */
    unsigned int rejected;     /* writes refused (no EWEN, bad frame)      */
    unsigned int violations;   /* CS fell with SK high, or bad framing     */
    unsigned int bad_frames;
    unsigned int reads;
    unsigned int op_read, op_write, op_ewen, op_ewds, op_erase, op_other;
    unsigned int op_eral, op_wral;
    unsigned int ewen;         /* write-enable latch, cleared by EWDS       */
    unsigned int last_write_addr;
    unsigned int write_addr_mask;  /* OR of every address written           */
    unsigned int write_addr_nonzero;

    /* Live bus state */
    unsigned char reg_dir;
    unsigned char reg_data;
    int do_level;

    /* Frame state */
    int nbits;
    unsigned char bits[32];
    int mode;          /* 0 idle, 1 command, 2 read-out, 3 frame done     */
    int op;            /* 0 ewds/ewen/erase family, 1 write, 2 read       */
    int subop;
    int addr;
    u16 data;
    int out_idx;
    int cs_was_high;
    int sk_was_high;
} ee_sim_t;

/* Reset to erased (all FFFF) or load an image, then clear all counters. */
void ee_sim_reset(ee_sim_t *s, const u16 *image);

/* Register seam used by ee_write.c under P2ND_HOST_SIM. */
unsigned char p2nd_sim_reg_read(unsigned int reg);
void          p2nd_sim_reg_write(unsigned int reg, unsigned char v);

/* The instance the register seam talks to. */
extern ee_sim_t *ee_sim_current;

#endif
