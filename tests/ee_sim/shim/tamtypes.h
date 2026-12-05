/*
 * shim/tamtypes.h - the four types ee_write.h needs, for a desktop build.
 *
 * The module is compiled unmodified apart from -DP2ND_HOST_SIM; this header
 * exists only so <tamtypes.h> resolves when the target is the PC.
 */
#ifndef P2ND_SIM_TAMTYPES_H
#define P2ND_SIM_TAMTYPES_H

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;
typedef signed char        s8;
typedef signed short       s16;
typedef signed int         s32;

#endif
