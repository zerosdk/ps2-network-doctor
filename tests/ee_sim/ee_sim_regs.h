/*
 * ee_sim_regs.h - the SPEED register names the module uses, for a desktop build.
 *
 * Force-included (-include) when ee_write.c is compiled with P2ND_HOST_SIM, so
 * <speedregs.h> (which describes real hardware) is never needed. The values are
 * distinct and arbitrary: the model keys on them, it does not depend on their
 * numbers. The PP_* bit masks are NOT arbitrary - they are the ones the real
 * header defines, and the module's bit-bang is written against them.
 */
#ifndef P2ND_SIM_REGS_H
#define P2ND_SIM_REGS_H

#define SPD_REGBASE      0u          /* unused in simulation */
#define SPD_R_PIO_DIR    0x48u
#define SPD_R_PIO_DATA   0x4Cu

#define SPD_PP_CSEL      0x80u
#define SPD_PP_SCLK      0x40u
#define SPD_PP_DIN       0x20u
#define SPD_PP_DOUT      0x10u

#endif
