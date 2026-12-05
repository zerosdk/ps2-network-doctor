/* Read-only ATA IDENTIFY summary for PS2 Network Doctor. */
#include <types.h>
#include <irx.h>
#include <loadcore.h>
#include <thbase.h>
#include <sysclib.h>
#include <sifman.h>

#include "probe_shm.h"

IRX_ID("p2nd_atad", 1, 13);

typedef struct {
    s32 exists;
    s32 has_packet;
    u32 total_sectors;
    u32 security_status;
    u32 lba48;
    u32 total_sectors_lba48;
} p2nd_atad_devinfo_t;

extern p2nd_atad_devinfo_t *sceAtaInit(int device);

static p2nd_ata_shm_t ata_result __attribute__((aligned(64)));

static unsigned int hex_to_u32(const char *s)
{
    unsigned int value = 0;
    while (*s) {
        unsigned int d;
        if (*s >= '0' && *s <= '9') d = (unsigned int)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (unsigned int)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (unsigned int)(*s - 'A' + 10);
        else return 0;
        value = (value << 4) | d;
        ++s;
    }
    return value;
}

static int push_to_ee(void *src, unsigned int ee_addr)
{
    SifDmaTransfer_t dmat;
    int id, i;
    dmat.src = src;
    dmat.dest = (void *)ee_addr;
    dmat.size = sizeof(p2nd_ata_shm_t);
    dmat.attr = 0;
    id = sceSifSetDma(&dmat, 1);
    if (id == 0) return -1;
    for (i = 0; i < 200; ++i) {
        if (sceSifDmaStat(id) < 0) return 0;
        DelayThread(1000);
    }
    return -2;
}

int _start(int argc, char **argv)
{
    unsigned int ee_addr;
    p2nd_atad_devinfo_t *info;

    if (argc < 0) argc = -argc;
    if (argc < 2) return MODULE_NO_RESIDENT_END;
    ee_addr = hex_to_u32(argv[1]);
    if (!ee_addr) return MODULE_NO_RESIDENT_END;

    memset(&ata_result, 0, sizeof(ata_result));
    ata_result.magic = P2ND_ATA_MAGIC;
    info = sceAtaInit(0); /* master HDD; ATAD performs ATA IDENTIFY (0xEC) */
    if (!info) {
        ata_result.status = P2ND_ATA_INIT_ERROR;
    } else {
        ata_result.exists = info->exists ? 1u : 0u;
        ata_result.has_packet = info->has_packet ? 1u : 0u;
        ata_result.total_sectors = info->total_sectors;
        ata_result.security_status = info->security_status;
        ata_result.lba48 = info->lba48 ? 1u : 0u;
        ata_result.total_sectors_lba48 = info->total_sectors_lba48;
        ata_result.status = info->exists ? P2ND_ATA_IDENTIFY_OK : P2ND_ATA_NO_DEVICE;
    }
    if (push_to_ee(&ata_result, ee_addr & 0x1fffffffu) != 0)
        return MODULE_NO_RESIDENT_END;
    return MODULE_RESIDENT_END;
}
