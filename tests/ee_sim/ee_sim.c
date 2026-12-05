/*
 * ee_sim.c - the 93C46 model behind the module's bit-bang.
 *
 * See ee_sim.h for what is modelled and why. This file contains no project
 * logic: it answers the three wires the way the datasheet says the part does.
 */

#include <string.h>
#include "ee_sim.h"
#include "ee_sim_regs.h"

ee_sim_t *ee_sim_current;

void ee_sim_reset(ee_sim_t *s, const u16 *image)
{
    int i;

    memset(s, 0, sizeof(*s));
    for (i = 0; i < EE_SIM_WORDS; ++i)
        s->cell[i] = image ? image[i] : 0xFFFFu;

    ee_sim_current = s;
}

/* ------------------------------------------------------------------ */
/* Frame decoding                                                      */
/* ------------------------------------------------------------------ */

static void frame_start(ee_sim_t *s)
{
    s->nbits = 0;
    s->mode = 1;
    s->op = -1;
    s->subop = -1;
    s->addr = 0;
    s->data = 0;
    s->out_idx = 0;
    s->do_level = 0;
}

static void bit_in(ee_sim_t *s, int bit)
{
    if (s->nbits < (int)sizeof(s->bits))
        s->bits[s->nbits] = (unsigned char)(bit ? 1 : 0);
    s->nbits++;

    if (s->mode != 1)
        return;

    /* A frame that does not start with 1 is not a frame. */
    if (s->nbits == 1 && bit == 0) {
        s->bad_frames++;
        s->violations++;
        s->mode = 3;
        return;
    }

    if (s->nbits == 3) {
        s->op = (s->bits[1] << 1) | s->bits[2];
        if (s->op == 2) {
            s->op_read++;
        } else if (s->op == 1) {
            s->op_write++;
        } else if (s->op == 3) {
            s->op_erase++;
        } else {
            /* 00 is the EWEN/EWDS/ERAL/WRAL family, decoded at bit 5. */
        }
    }

    if (s->op == 2 && s->nbits == 9) {
        s->addr = (s->bits[3] << 5) | (s->bits[4] << 4) | (s->bits[5] << 3) |
                  (s->bits[6] << 2) | (s->bits[7] << 1) | s->bits[8];
        if (s->addr < 0 || s->addr >= EE_SIM_WORDS) {
            s->bad_frames++;
            s->mode = 3;
            return;
        }
        s->mode = 2;      /* read-out starts with the dummy bit */
        s->out_idx = 0;
        return;
    }

    if (s->op == 3 && s->nbits == 9) {
        s->addr = (s->bits[3] << 5) | (s->bits[4] << 4) | (s->bits[5] << 3) |
                  (s->bits[6] << 2) | (s->bits[7] << 1) | s->bits[8];
        s->mode = 3;
        return;
    }

    if (s->op == 1 && s->nbits == 9) {
        s->addr = (s->bits[3] << 5) | (s->bits[4] << 4) | (s->bits[5] << 3) |
                  (s->bits[6] << 2) | (s->bits[7] << 1) | s->bits[8];
    }
    if (s->op == 1 && s->nbits == 25) {
        int i;
        s->data = 0;
        for (i = 9; i < 25; ++i)
            s->data = (u16)((s->data << 1) | s->bits[i]);
        s->mode = 3;
        return;
    }

    if (s->op == 0 && s->nbits == 5) {
        s->subop = (s->bits[3] << 1) | s->bits[4];
        if (s->subop == 3)
            s->op_ewen++;
        else if (s->subop == 0)
            s->op_ewds++;
        else if (s->subop == 2)
            s->op_eral++;
        else
            s->op_wral++;
    }
    if (s->op == 0 && s->nbits == 13) {
        s->mode = 3;   /* EWEN/EWDS/ERAL/WRAL: 1 + 00 + 2 + 8 bits */
    }
}

/* Called on every rising SK while CS is high: the part shifts a bit out. */
static void read_out(ee_sim_t *s)
{
    if (s->mode != 2)
        return;

    if (s->out_idx == 0) {
        s->do_level = 0;          /* the dummy 0 before the data */
        s->out_idx = 1;
        return;
    }

    if (s->out_idx <= 16) {
        int bitpos = 16 - s->out_idx;

        s->do_level = (s->cell[s->addr] >> bitpos) & 1;
        s->out_idx++;
    }
}

/* CS falling: the self-timed cycle starts here, and only if SK is low. */
static void frame_end(ee_sim_t *s, int sk_low)
{
    if (!sk_low) {
        /* CS and SK fell together: not the edge the part acts on. */
        s->violations++;
        s->mode = 0;
        return;
    }

    if (s->mode == 2) {
        s->reads++;
    } else if (s->mode == 3) {
        if (s->op == 1 && s->nbits == 25) {
            if (s->addr >= EE_SIM_WORDS) {
                s->bad_frames++;
            } else if (!s->ewen) {
                s->rejected++;   /* no EWEN: the part ignores the cycle */
            } else if (s->write_protected) {
                s->rejected++;   /* accepted the frame, ignored the cycle */
            } else {
                /* A program cycle only clears bits. A weak cell cannot be
                 * cleared at all: whatever stuck_high marks stays 1, so the
                 * cell latches a value the module did not intend and its
                 * read-back must catch it. Applied here, at the cell, not at
                 * the read path - a stuck DO would corrupt the diagnosis read
                 * too, which is a different (and also worth catching) fault. */
                s->cell[s->addr] =
                    (u16)((s->cell[s->addr] & s->data) | s->stuck_high);
                s->committed++;
                s->last_write_addr = (unsigned int)s->addr;
                s->write_addr_mask |= (unsigned int)s->addr;
                if (s->addr != 0)
                    s->write_addr_nonzero++;
            }
        } else if (s->op == 0) {
            if (s->subop == 3)
                s->ewen = 1;
            else if (s->subop == 0)
                s->ewen = 0;
            else if (s->subop == 2) {
                int i;
                for (i = 0; i < EE_SIM_WORDS; ++i)   /* ERAL */
                    s->cell[i] = 0xFFFFu;
            } else {
                int i;
                for (i = 0; i < EE_SIM_WORDS; ++i)   /* WRAL */
                    if (!s->write_protected)
                        s->cell[i] = (u16)(s->cell[i] & s->data);
            }
        } else if (s->op == 3) {
            if (s->addr >= 0 && s->addr < EE_SIM_WORDS)
                s->cell[s->addr] = 0xFFFFu;          /* ERASE */
        }
    }

    s->mode = 0;
    s->nbits = 0;
}

/* ------------------------------------------------------------------ */
/* Register seam                                                       */
/* ------------------------------------------------------------------ */

unsigned char p2nd_sim_reg_read(unsigned int reg)
{
    ee_sim_t *s = ee_sim_current;

    if (s == 0)
        return 0xFFu;

    if (reg == SPD_R_PIO_DIR)
        return s->reg_dir;

    if (reg == SPD_R_PIO_DATA)
        return (unsigned char)((s->reg_data & 0xEFu) |
                               (s->do_level ? SPD_PP_DOUT : 0u));

    return 0xFFu;
}

void p2nd_sim_reg_write(unsigned int reg, unsigned char v)
{
    ee_sim_t *s = ee_sim_current;
    int cs, sk, di, old_cs, old_sk;

    if (s == 0)
        return;

    if (reg == SPD_R_PIO_DIR) {
        s->reg_dir = v;
        return;
    }
    if (reg != SPD_R_PIO_DATA)
        return;

    old_cs = (s->reg_data & SPD_PP_CSEL) ? 1 : 0;
    old_sk = (s->reg_data & SPD_PP_SCLK) ? 1 : 0;
    s->reg_data = v;

    cs = (v & SPD_PP_CSEL) ? 1 : 0;
    sk = (v & SPD_PP_SCLK) ? 1 : 0;
    di = (v & SPD_PP_DIN) ? 1 : 0;

    if (cs && !old_cs)
        frame_start(s);

    if (cs && sk && !old_sk) {
        bit_in(s, di);
        read_out(s);
    }

    /* The part acts only if SK was ALREADY low when CS fell. Comparing the new
     * SK level cannot tell "SK was lowered first" from "both fell together" -
     * after a simultaneous fall the pin simply reads 0. So pass the state SK
     * held before this register write. */
    if (!cs && old_cs)
        frame_end(s, old_sk == 0);

    if (!cs) {
        s->mode = 0;
        s->nbits = 0;
        s->do_level = 0;
    }
}
