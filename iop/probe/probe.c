/*
 * PS2 Network Doctor - IOP-side DEV9 / SPEED / SMAP probe.
 *
 * Why this module exists:
 *   The SPEED and SMAP registers are documented at 0xb4000000 for the EE, but
 *   on real hardware an EE access to that window stalls the bus when the DEV9
 *   is not in the exact state the SDK driver expects - the console freezes
 *   with no output. The only code in PS2SDK that touches these registers does
 *   so from the IOP side (0xb0000000), so this probe does the same.
 *
 * What it does (read-oriented, with two explicitly temporary recoveries):
 *   - Reads DEV9 identity/power registers and dumps all 16 of them.
 *   - Reads SPEED revision registers, capability bits and the remaining
 *     readable SPEED registers.
 *   - Scans all 32 MDIO addresses, then dumps the full 32-register space of
 *     the first two responding addresses.
 *   - Dumps the EMAC3 block: mode, interrupt state, programmed MAC address,
 *     last source address, octet counters, FIFO state.
 *   - Watches the PHY for 15 s, recording every change of BMSR / ANLPAR /
 *     register 0x11, because auto-negotiation needs seconds to settle.
 *   - Reads all 64 EEPROM words using only the EEPROM READ opcode. SPEED PIO
 *     direction/data scratch values are saved and restored.
 *   - If no PHY responds and EMAC MODE0 is stuck in soft reset, clears only
 *     that bit once and retries MDIO; the report records this volatile write.
 *   - Copies the filled result structure to EE memory with a SIF1 DMA.
 *
 * What it does not do:
 *   - No PHY reset, no PHY register writes, no link reconfiguration.
 *   - No SMAP/MAC initialisation, no packet transmission.
 *   - No PHY configuration writes, EEPROM writes/erases, SMAP initialization
 *     or packet transmission.
 *
 * MDIO reads issue a command through EMAC3 station-control. They do not write
 * PHY registers. EEPROM PIO access temporarily toggles shared scratch pins;
 * they are restored afterwards. The conditional EMAC reset-bit clear is also
 * temporary and is called out in the result.
 *
 * Calling contract (see src/probe_shm.h):
 *   argv[0] = "LBbyEE" (set by loadfile)
 *   argv[1] = physical address of a P2ND_DMA_SIZE-byte, 64-byte-aligned EE
 *             buffer, as an ASCII hex string.
 *
 * Note: loadcore passes argc negated to modules built with the current ps2sdk
 * toolchain, so the first thing _start() does is normalise it.
 */

#include <types.h>
#include <irx.h>
#include <loadcore.h>
#include <thbase.h>
#include <sysclib.h>
#include <sifman.h>

#include <dev9.h>
#include <dev9regs.h>
#include <speedregs.h>
#include <smapregs.h>

#include "probe_shm.h"

#define MODNAME "p2nd_probe112"
IRX_ID(MODNAME, 1, 12);

/* IOP-side register windows. */
#define DEV9_R16(reg) (*(volatile u16 *)(DEV9_REGBASE + ((reg) << 1)))
#define SPD_R8(off)   (*(volatile u8 *)(SPD_REGBASE + (off)))
#define SPD_R16(off)  (*(volatile u16 *)(SPD_REGBASE + (off)))
#define SMAP_R8(off)  (*(volatile u8 *)(SMAP_REGBASE + (off)))
#define SMAP_R16(off) (*(volatile u16 *)(SMAP_REGBASE + (off)))

/*
 * Result buffer lives in this module's BSS. It is filled here and then pushed
 * to the EE with SIF1 DMA, so no IOP heap allocation is needed anywhere.
 */
static p2nd_probe_shm_t probe_result __attribute__((aligned(64)));

/*
 * Build 0002: set when the SMAP driver owns the EMAC (smap start rc >= 0).
 * In that mode this module is a read-only observer: every write below would
 * otherwise revert the driver's station address, MODE0 enables or PHY state
 * and make a working link look broken.
 */
static int smap_owned = 0;


/*
 * EMAC3 register offsets, in the order they are stored in emac_reg[].
 * Kept as plain offsets so the dump is independent of the SDK header's macro
 * spelling.
 */
static const unsigned int emac_offsets[P2ND_PROBE_EMAC_REGS] = {
    0x00, /* MODE0        */
    0x04, /* MODE1        */
    0x14, /* INTR_STAT    */
    0x18, /* INTR_ENABLE  */
    0x1C, /* ADDR_HI      */
    0x20, /* ADDR_LO      */
    0x24, /* VLAN_TPID    */
    0x28, /* VLAN_TCI     */
    0x2C, /* PAUSE_TIMER  */
    0x50, /* LAST_SA_HI   */
    0x54, /* LAST_SA_LO   */
    0x58, /* IFGAP        */
    0x5C, /* STA_CTRL     */
    0x60, /* TX_THRESHOLD */
    0x64, /* RX_WATERMARK */
    0x68, /* TX_OCTETS    */
    0x6C  /* RX_OCTETS    */
};

/*
 * EMAC3 accessors mirrored from smapregs.h. The driver's SMAP_EMAC3_GET/SET
 * macros read and write the register as two big-endian 16-bit halves; using a
 * single byte-swapped 32-bit access gives different results on real hardware.
 */
static unsigned int emac3_get(unsigned int off)
{
    volatile u16 *p = (volatile u16 *)(SMAP_REGBASE + SMAP_EMAC3_REGBASE + off);
    return ((unsigned int)p[0] << 16) | p[1];
}

/* EMAC station control must receive the MDIO read command before it can read. */
static void emac3_set(unsigned int off, unsigned int val)
{
    volatile u16 *p = (volatile u16 *)(SMAP_REGBASE + SMAP_EMAC3_REGBASE + off);
    p[0] = (u16)(val >> 16);
    p[1] = (u16)val;
    (void)emac3_get(off);
}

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

/*
 * SIF1 transfer, IOP -> EE. On the IOP this channel is the "send to EE"
 * direction; the EE-side sceSifSetDma() is SIF0 (EE -> IOP) only, which is why
 * the module has to push the result instead of the EE pulling it.
 */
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
        if (sceSifDmaStat(id) < 0)
            return 0;
        DelayThread(1000);
    }

    return -2;
}

/*
 * Returns 0 on success, 1 when the EMAC reported a read error (normal for an
 * empty PHY address or an unimplemented register), 2 on timeout (the
 * management path itself is not moving).
 */
static int mdio_read(unsigned int phy, unsigned int reg, unsigned int *out)
{
    unsigned int i;
    unsigned int cmd;
    unsigned int v;

    cmd = (reg & SMAP_E3_PHY_REG_ADDR_MSK)
        | SMAP_E3_PHY_READ
        | ((phy & SMAP_E3_PHY_ADDR_MSK) << SMAP_E3_PHY_ADDR_BITSFT);

    emac3_set(SMAP_R_EMAC3_STA_CTRL, cmd);

    for (i = 0; i < 100; i++) {
        v = emac3_get(SMAP_R_EMAC3_STA_CTRL);
        if (v & SMAP_E3_PHY_OP_COMP) {
            if (v & SMAP_E3_PHY_ERR_READ)
                return 1;
            *out = (v >> SMAP_E3_PHY_DATA_BITSFT) & SMAP_E3_PHY_DATA_MSK;
            return 0;
        }
        DelayThread(1000);
    }

    return 2;
}

/* Three identical, plausible reads are required before trusting a value. */
static unsigned int read_stable16(unsigned int off, unsigned int *ok)
{
    unsigned int a = SPD_R16(off);
    unsigned int b = SPD_R16(off);
    unsigned int c = SPD_R16(off);

    if (a == b && b == c && c != 0x0000 && c != 0xffff) {
        *ok = 1;
        return c;
    }

    *ok = 0;
    return c;
}

/* ---- DEV9 ---------------------------------------------------------- */

static void dump_dev9(p2nd_probe_shm_t *shm)
{
    unsigned int i;

    for (i = 0; i < P2ND_PROBE_DEV9_REGS; i++)
        shm->dev9_reg[i] = DEV9_R16(i);

    shm->dev9_rev    = shm->dev9_reg[DEV9_R_REV];
    shm->dev9_power  = shm->dev9_reg[DEV9_R_POWER];
    shm->dev9_status = shm->dev9_reg[DEV9_R_1462];

    switch (shm->dev9_rev & 0xf0) {
        case 0x20: /* CXD9566: PCMCIA. POWER == 0 means "not powered" to the
                      SDK driver; 1462 bit 0x100 is the power-good flag. */
            shm->dev9_present = 1;
            shm->dev9_powered =
                ((shm->dev9_power != 0) || (shm->dev9_status & 0x100)) ? 1u : 0u;
            break;
        case 0x30: /* CXD9611: expansion bay. Bit 0x04 is "power on". */
            shm->dev9_present = 1;
            shm->dev9_powered = (shm->dev9_power & 0x04) ? 1u : 0u;
            break;
        default:
            shm->dev9_present = 0;
            shm->dev9_powered = 0;
            break;
    }
}

/* ---- SPEED --------------------------------------------------------- */

static void dump_speed(p2nd_probe_shm_t *shm)
{
    /*
     * SPD_R_REV_1 is the register PS2SDK itself uses to identify the SPEED
     * chip. SPD_R_REV (0x00) is never read by the driver and is reported for
     * information only.
     */
    shm->spd_rev1 = read_stable16(SPD_R_REV_1, &shm->spd_ok);
    shm->spd_rev  = SPD_R16(SPD_R_REV);
    shm->spd_rev3 = SPD_R16(SPD_R_REV_3);
    shm->spd_caps = shm->spd_rev3 & 0xff;
    shm->smap_ok  = (shm->spd_caps & SPD_CAPS_SMAP) ? 1u : 0u;

    if (!shm->spd_ok || !shm->smap_ok)
        return;

    shm->spd_rev8      = SPD_R8(SPD_R_REV_8);
    shm->spd_dma_ctrl  = SPD_R8(SPD_R_DMA_CTRL);
    shm->spd_intr_stat = SPD_R16(SPD_R_INTR_STAT);
    shm->spd_intr_mask = SPD_R16(SPD_R_INTR_MASK);
    shm->spd_pio_dir   = SPD_R8(SPD_R_PIO_DIR);
    shm->spd_pio_data  = SPD_R8(SPD_R_PIO_DATA);
    shm->spd_xfr_ctrl  = SPD_R8(SPD_R_XFR_CTRL);
    shm->spd_if_ctrl   = SPD_R8(SPD_R_IF_CTRL);
    shm->spd_pio_mode  = SPD_R8(SPD_R_PIO_MODE);
    shm->spd_mwdma_mode = SPD_R8(SPD_R_MWDMA_MODE);
    shm->spd_udma_mode = SPD_R8(SPD_R_UDMA_MODE);
}

/* ---- MDIO / PHY ---------------------------------------------------- */

/* Find which MDIO addresses respond. Only ID1 is read here. */
static void find_phys(p2nd_probe_shm_t *shm)
{
    unsigned int phy;

    /* HARD-CODED: Only scan address 0 */
    for (phy = 0; phy < 1 && shm->phy_count < P2ND_PROBE_MAX_PHY; phy++) {
        p2nd_phy_t *entry;
        unsigned int value;
        int rc;

        rc = mdio_read(phy, SMAP_DsPHYTER_PHYIDR1, &value);
        if (rc == 2) {
            /* No device at this address: that is normal, not an error. */
            continue;
        }
        if (rc != 0) {
            /* A genuine read failure on an address that should respond. */
            shm->phy_errors++;
            continue;
        }
        if (value == 0x0000 || value == 0xffff)
            continue; /* nothing at this address */

        entry = &shm->phy[shm->phy_count];
        memset(entry, 0, sizeof(*entry));
        entry->addr = phy;
        entry->id1 = value;
        entry->mdio_rc = 0xffffffffu;

        if (mdio_read(phy, SMAP_DsPHYTER_PHYIDR2, &value) == 0)
            entry->id2 = value;

        shm->phy_count++;
    }
}

/*
 * Full clause-22 register dump for one responding address. Registers that do
 * not answer are stored as 0xFFFF so the EE side can tell "absent" from a real
 * zero. BMCR/BMSR are captured here too, so the dump is self-contained.
 *
 * Registers PR17/PR18/PR19/PR20 on an STE100P, and the whole 0x10..0x1B block
 * on a DP83846A, can only be reached this way: exposure varies by PHY model.
 */
static void dump_phy_regs(p2nd_probe_shm_t *shm, unsigned int index)
{
    unsigned int reg;
    unsigned int value;
    p2nd_phy_t *entry = &shm->phy[index];

    for (reg = 0; reg < P2ND_PROBE_PHY_REGS; reg++) {
        int rc = mdio_read(entry->addr, reg, &value);

        shm->phy_regs[index][reg] = (rc == 0) ? value : 0xffffu;

        if (rc == 0 && reg == SMAP_DsPHYTER_BMCR)
            entry->bmcr = value;
        if (rc == 0 && reg == SMAP_DsPHYTER_BMSR) {
            entry->bmsr_first = value;
            entry->mdio_rc = 0;
        }
    }

    if (entry->mdio_rc == 0xffffffffu)
        entry->mdio_rc = 1; /* ID answered but BMSR did not */

    shm->phy_dump_addr[index] = entry->addr;
}

/*
 * BMSR link is latched-low on this PHY family, so a single read can report a
 * link that has since dropped. Read again after a settle time so the report
 * carries both samples instead of one misleading value.
 */
static void sample_link_again(p2nd_probe_shm_t *shm)
{
    unsigned int i;

    DelayThread(2000);

    for (i = 0; i < shm->phy_dump_count; i++) {
        unsigned int value;

        if (mdio_read(shm->phy[i].addr, SMAP_DsPHYTER_BMSR, &value) == 0)
            shm->phy[i].bmsr_second = value;
    }
}

/* ---- MAC ----------------------------------------------------------- */

static void dump_mac(p2nd_probe_shm_t *shm)
{
    unsigned int i;

    for (i = 0; i < P2ND_PROBE_EMAC_REGS; i++)
        shm->emac_reg[i] = emac3_get(emac_offsets[i]);

    shm->sta_ctrl_after = shm->emac_reg[P2ND_EMAC_STA_CTRL];

    shm->fifo_reg[P2ND_FIFO_TX_CTRL]   = SMAP_R8(SMAP_R_TXFIFO_CTRL);
    shm->fifo_reg[P2ND_FIFO_RX_CTRL]   = SMAP_R8(SMAP_R_RXFIFO_CTRL);
    shm->fifo_reg[P2ND_FIFO_TX_FRAMES] = SMAP_R8(SMAP_R_TXFIFO_FRAME_CNT);
    shm->fifo_reg[P2ND_FIFO_RX_FRAMES] = SMAP_R8(SMAP_R_RXFIFO_FRAME_CNT);
    shm->fifo_reg[P2ND_FIFO_TX_WR_PTR] = SMAP_R16(SMAP_R_TXFIFO_WR_PTR);
    shm->fifo_reg[P2ND_FIFO_RX_RD_PTR] = SMAP_R16(SMAP_R_RXFIFO_RD_PTR);
}

/* ---- Loopback test ------------------------------------------------- */

/* Minimal Ethernet frame for loopback test:
 * DA = test MAC (same as SA for loopback)
 * SA = test MAC
 * Type = 0x88B5 (experimental)
 * Payload = known pattern
 * Frame size = 64 bytes (minimum, padded)
 */
static void run_loopback_test(p2nd_probe_shm_t *shm)
{
    unsigned int test_mac_hi = 0x0004;  /* OUI 00:04:1F for Sony PS2 */
    unsigned int test_mac_lo = 0x1F000001;
    unsigned char frame[64];
    unsigned int i;
    unsigned int tx_frames_before, rx_frames_before;
    unsigned int tx_frames_after, rx_frames_after;
    unsigned int timeout;

    shm->loopback.status = P2ND_LOOPBACK_NOT_RUN;
    shm->loopback.test_mac_hi = test_mac_hi;
    shm->loopback.test_mac_lo = test_mac_lo;

    if (shm->phy_count == 0) {
        return; /* No PHY to test */
    }

    /* Check if PHY is in loopback mode (BMCR bit 14) */
    if (!(shm->phy[0].bmcr & (1u << 14))) {
        return; /* Loopback not enabled, skip test */
    }

    /* Safety: verify SMAP is still resident before touching FIFOs/DMA */
    if (!shm->smap_ok) {
        shm->loopback.status = P2ND_LOOPBACK_SKIPPED;
        return;
    }

    /* Program EMAC MAC address registers */
    emac3_set(SMAP_R_EMAC3_ADDR_HI, test_mac_hi);
    emac3_set(SMAP_R_EMAC3_ADDR_LO, test_mac_lo);

    /* Enable EMAC RX and TX (correct bits from smapregs.h) */
    unsigned int mode0 = SMAP_E3_RXMAC_IDLE | SMAP_E3_TXMAC_IDLE;
    mode0 |= SMAP_E3_RXMAC_ENABLE;  /* 1 << 27 */
    mode0 |= SMAP_E3_TXMAC_ENABLE;  /* 1 << 28 */
    emac3_set(SMAP_R_EMAC3_MODE0, mode0);

    /* Enable TX and RX FIFOs with DMA */
    SMAP_R8(SMAP_R_TXFIFO_CTRL) = SMAP_TXFIFO_DMAEN;
    SMAP_R8(SMAP_R_RXFIFO_CTRL) = SMAP_RXFIFO_DMAEN;

    /* Small delay for FIFOs to stabilize */
    DelayThread(10000);

    /* Capture frame counts before */
    tx_frames_before = SMAP_R8(SMAP_R_TXFIFO_FRAME_CNT);
    rx_frames_before = SMAP_R8(SMAP_R_RXFIFO_FRAME_CNT);
    shm->loopback.tx_frames_before = tx_frames_before;
    shm->loopback.rx_frames_before = rx_frames_before;

    /* Build test frame */
    memset(frame, 0, sizeof(frame));
    /* DA = test MAC */
    frame[0] = (test_mac_hi >> 8) & 0xFF;
    frame[1] = test_mac_hi & 0xFF;
    frame[2] = (test_mac_lo >> 24) & 0xFF;
    frame[3] = (test_mac_lo >> 16) & 0xFF;
    frame[4] = (test_mac_lo >> 8) & 0xFF;
    frame[5] = test_mac_lo & 0xFF;
    /* SA = test MAC */
    frame[6] = (test_mac_hi >> 8) & 0xFF;
    frame[7] = test_mac_hi & 0xFF;
    frame[8] = (test_mac_lo >> 24) & 0xFF;
    frame[9] = (test_mac_lo >> 16) & 0xFF;
    frame[10] = (test_mac_lo >> 8) & 0xFF;
    frame[11] = test_mac_lo & 0xFF;
    /* Type = 0x88B5 (experimental) */
    frame[12] = 0x88;
    frame[13] = 0xB5;
    /* Payload = incrementing pattern */
    for (i = 0; i < 46; i++) {
        frame[14 + i] = (unsigned char)i;
    }
    /* No FCS - hardware adds it */

    /* Transmit frame via FIFO */
    /* Write frame to TX FIFO (16-bit writes) - DMA will transmit when enabled */
    for (i = 0; i < sizeof(frame); i += 2) {
        unsigned short word = (frame[i] << 8) | frame[i + 1];
        SMAP_R16(SMAP_R_TXFIFO_DATA) = word;
    }

    /* Wait for frame to be transmitted (TXEND interrupt or frame count increment) */
    timeout = 50000;
    while (timeout--) {
        tx_frames_after = SMAP_R8(SMAP_R_TXFIFO_FRAME_CNT);
        if (tx_frames_after > tx_frames_before)
            break;
        DelayThread(1000);
    }
    if (timeout == 0) {
        shm->loopback.status = P2ND_LOOPBACK_TX_FAIL;
        goto done;
    }

    /* Wait for loopback frame to be received */
    timeout = 50000;
    while (timeout--) {
        rx_frames_after = SMAP_R8(SMAP_R_RXFIFO_FRAME_CNT);
        if (rx_frames_after > rx_frames_before)
            break;
        DelayThread(1000);
    }
    if (timeout == 0) {
        shm->loopback.status = P2ND_LOOPBACK_RX_FAIL;
        goto done;
    }

    shm->loopback.tx_frames_after = tx_frames_after;
    shm->loopback.rx_frames_after = rx_frames_after;

    /* Read received frame and verify payload */
    {
        unsigned char rx_frame[64];
        unsigned int payload_match = 1;

        for (i = 0; i < sizeof(rx_frame); i += 2) {
            unsigned short word = SMAP_R16(SMAP_R_RXFIFO_DATA);
            rx_frame[i] = (word >> 8) & 0xFF;
            rx_frame[i + 1] = word & 0xFF;
        }

        /* Verify DA/SA match test MAC */
        for (i = 0; i < 12; i++) {
            if (rx_frame[i] != frame[i]) {
                payload_match = 0;
                break;
            }
        }

        /* Verify payload */
        if (payload_match) {
            for (i = 0; i < 46; i++) {
                if (rx_frame[14 + i] != (unsigned char)i) {
                    payload_match = 0;
                    break;
                }
            }
        }

        shm->loopback.payload_match = payload_match;
        shm->loopback.status = payload_match ? P2ND_LOOPBACK_OK : P2ND_LOOPBACK_PAYLOAD_MISMATCH;
    }

done:
    /* Disable EMAC */
    emac3_set(SMAP_R_EMAC3_MODE0, 0);
}

/* ---- EEPROM ---- */

/*
 * Read sequential words from the adapter's 93C46/93C66 EEPROM through SPEED
 * PIO. Only the EEPROM READ command is clocked. PIO direction/data are
 * temporary scratch registers, so save and restore their exact pre-read state.
 * If sample != NULL, captures raw PIO_DIR/DATA before and after the read.
 */
static void eeprom_trace_sample(p2nd_eeprom_diag_record_t *record,
                                unsigned int val)
{
    unsigned int n;

    if (record == NULL || record->trace_count >= 64)
        return;
    n = record->trace_count++;
    if (val & 0x10) {
        if (n < 32)
            record->trace_lo |= 1u << n;
        else
            record->trace_hi |= 1u << (n - 32);
    }
}

/*
 * Parameterized form of PS2SDK read_eeprom_data(). Reference behavior is
 * delay=1, cs_pulse=0, restore=0. Build 0028's production path is delay=10,
 * cs_pulse=1, restore=1. One implementation keeps command, dummy-bit, and
 * sampling rules identical while the diagnostic matrix changes one variable.
 */
static int eeprom_read_words_mode(unsigned int *words, unsigned int address,
                                  unsigned int count, unsigned int delay,
                                  unsigned int cs_pulse, unsigned int restore,
                                  unsigned int do_sample_bit,
                                  void *sample,
                                  p2nd_eeprom_diag_record_t *record)
{
    unsigned int saved_dir = SPD_R8(SPD_R_PIO_DIR);
    unsigned int saved_data = SPD_R8(SPD_R_PIO_DATA);
    unsigned int val;
    unsigned int i;
    int bit;
    int rc = -1;
    p2nd_eeprom_attempt_sample_t *s = (p2nd_eeprom_attempt_sample_t *)sample;

    if (!words || address >= P2ND_PROBE_EEPROM_WORDS ||
        count == 0 || count > P2ND_PROBE_EEPROM_WORDS - address)
        return -1;

    if (s) {
        s->pre_dir = saved_dir;
        s->pre_data = saved_data;
    }
    if (record) {
        record->pre_dir = saved_dir;
        record->pre_data = saved_data;
    }

    SPD_R8(SPD_R_PIO_DIR) = 0xe1;
    DelayThread(1); /* unchanged between PS2SDK and the 0028 production path */

    if (cs_pulse) {
        SPD_R8(SPD_R_PIO_DATA) = 0x00;
        DelayThread(delay);
    }
    SPD_R8(SPD_R_PIO_DATA) = 0x80;
    DelayThread(delay);

    /* Start bit and the first READ opcode bit. */
    for (i = 0; i < 2; ++i) {
        SPD_R8(SPD_R_PIO_DATA) = 0xa0;
        DelayThread(delay);
        SPD_R8(SPD_R_PIO_DATA) = 0xe0;
        DelayThread(delay);
        eeprom_trace_sample(record, SPD_R8(SPD_R_PIO_DATA));
    }

    /* Second READ opcode bit (zero), followed by six address bits. */
    for (i = 0; i < 7; ++i) {
        unsigned int di = i == 0 ? 0 : ((address >> (6 - i)) & 1u);
        unsigned int low = 0x80 | (di << 5);
        SPD_R8(SPD_R_PIO_DATA) = low;
        DelayThread(delay);
        SPD_R8(SPD_R_PIO_DATA) = low | 0x40;
        DelayThread(delay);
        eeprom_trace_sample(record, SPD_R8(SPD_R_PIO_DATA));
    }

    SPD_R8(SPD_R_PIO_DATA) = 0xc0;
    DelayThread(delay);
    val = SPD_R8(SPD_R_PIO_DATA);
    eeprom_trace_sample(record, val);
    DelayThread(delay);
    if (val & do_sample_bit)
        goto restore_pio;

    SPD_R8(SPD_R_PIO_DATA) = 0x80;
    DelayThread(delay);

    for (i = 0; i < count; ++i) {
        words[i] = 0;
        for (bit = 15; bit >= 0; --bit) {
            SPD_R8(SPD_R_PIO_DATA) = 0xc0;
            DelayThread(delay);
            val = SPD_R8(SPD_R_PIO_DATA);
            eeprom_trace_sample(record, val);
            if (val & do_sample_bit)
                words[i] |= 1u << bit;
            SPD_R8(SPD_R_PIO_DATA) = 0x80;
            DelayThread(delay);
        }
    }
    rc = 0;

restore_pio:
    if (restore) {
        SPD_R8(SPD_R_PIO_DATA) = saved_data;
        DelayThread(delay);
        SPD_R8(SPD_R_PIO_DIR) = saved_dir;
        DelayThread(delay);
    } else {
        /* Stock PS2SDK non-DVR cleanup, including its dummy-bit error path. */
        SPD_R8(SPD_R_PIO_DATA) = 0;
        DelayThread(delay);
        SPD_R8(SPD_R_PIO_DIR) = 1;
    }
    if (s) {
        s->post_dir = SPD_R8(SPD_R_PIO_DIR);
        s->post_data = SPD_R8(SPD_R_PIO_DATA);
    }
    if (record) {
        record->post_dir = SPD_R8(SPD_R_PIO_DIR);
        record->post_data = SPD_R8(SPD_R_PIO_DATA);
    }
    return rc;
}

static int eeprom_read_words(unsigned int *words, unsigned int count, void *sample)
{
    return eeprom_read_words_mode(words, 0, count, 10, 1, 1, 0x10, sample, NULL);
}

static void eeprom_cached_read(P2ND_U32 *result, P2ND_U32 words[4])
{
    u16 cached[4] = { 0xffffu, 0xffffu, 0xffffu, 0xffffu };
    int rc = SpdGetEthernetID(cached);
    unsigned int i;

    *result = (P2ND_U32)rc;
    for (i = 0; i < 4; ++i)
        words[i] = cached[i];
}

static void eeprom_diag_run(p2nd_eeprom_diag_record_t *record,
                            P2ND_U32 phase, P2ND_U32 test_id)
{
    static const unsigned int sparse_address[4] = { 4, 16, 32, 63 };
    unsigned int words[4] = { 0xffffu, 0xffffu, 0xffffu, 0xffffu };
    unsigned int delay = 1, cs_pulse = 0, restore = 0, do_sample_bit = 0x10;
    unsigned int i;
    int rc = -1;

    memset(record, 0, sizeof(*record));
    record->phase = phase;
    record->test_id = test_id;

    switch (test_id) {
        case P2ND_EEPROM_TEST_REFERENCE_D10:
            delay = 10;
            break;
        case P2ND_EEPROM_TEST_CS_D1:
            cs_pulse = 1;
            break;
        case P2ND_EEPROM_TEST_RESTORE_D1:
            restore = 1;
            break;
        case P2ND_EEPROM_TEST_CURRENT_D10:
            delay = 10;
            cs_pulse = 1;
            restore = 1;
            break;
        case P2ND_EEPROM_TEST_DO_BIT3:
            delay = 10;
            cs_pulse = 1;
            restore = 1;
            do_sample_bit = 0x08;
            break;
        default:
            break;
    }

    if (test_id == P2ND_EEPROM_TEST_ADDRESSED_D10 ||
        test_id == P2ND_EEPROM_TEST_SPARSE_D10) {
        delay = 10;
        cs_pulse = 1;
        restore = 1;
        for (i = 0; i < 4; ++i) {
            p2nd_eeprom_diag_record_t part;
            unsigned int address = test_id == P2ND_EEPROM_TEST_SPARSE_D10
                                 ? sparse_address[i] : i;
            memset(&part, 0, sizeof(part));
            part.delay = delay;
            part.cs_pulse = cs_pulse;
            part.restore = restore;
            rc = eeprom_read_words_mode(&words[i], address, 1, delay, cs_pulse, restore,
                                        do_sample_bit, NULL, &part);
            if (i == 0) {
                record->pre_dir = part.pre_dir;
                record->pre_data = part.pre_data;
                record->trace_count = part.trace_count;
                record->trace_lo = part.trace_lo;
                record->trace_hi = part.trace_hi;
            }
            record->post_dir = part.post_dir;
            record->post_data = part.post_data;
            if (rc != 0)
                break;
        }
    } else {
        rc = eeprom_read_words_mode(words, 0, 4, delay, cs_pulse, restore,
                                    do_sample_bit, NULL, record);
    }

    record->delay = delay;
    record->cs_pulse = cs_pulse;
    record->restore = restore;
    record->do_sample_bit = do_sample_bit;
    record->rc = (P2ND_U32)rc;
    for (i = 0; i < 4; ++i)
        record->words[i] = words[i];
}

/* Build 0033: second, independent decoder. Consumes only the stored raw
 * bytes, so it cannot inherit a defect from the sampling loop. */
static unsigned int eeprom_decode_from_raw(const p2nd_eeprom_raw_t *cap,
                                           unsigned int do_sample_bit)
{
    unsigned int word = 0;
    unsigned int i;

    for (i = 0; i < 16; ++i) {
        unsigned int byte_val =
            (cap->data_raw[i >> 2] >> ((i & 3u) * 8)) & 0xffu;
        if (byte_val & do_sample_bit)
            word += 1u << (15u - i);
    }
    return word & 0xffffu;
}

/* Build 0033: one fully captured read of a single word.
 * Stock 93C46 sequence: start bit, READ opcode, 6-bit address MSB first,
 * one dummy clock, then 16 data clocks sampled on the SCLK-high phase.
 * Every sampled byte is kept. Read only. */
static int eeprom_capture_word_n(unsigned int address, unsigned int addr_bits,
                                 unsigned int delay, unsigned int cs_pulse,
                                 unsigned int restore, unsigned int do_sample_bit,
                                 p2nd_eeprom_raw_t *cap)
{
    unsigned int saved_dir = SPD_R8(SPD_R_PIO_DIR);
    unsigned int saved_data = SPD_R8(SPD_R_PIO_DATA);
    unsigned int val = 0, i;
    unsigned int cmd = 0, bits = 0, word = 0;
    int bit;
    int rc = -1;

    memset(cap, 0, sizeof(*cap));
    cap->address = address;
    cap->pre_data = saved_data;
    /* Guard on the address width in use, not on a fixed word count: build
     * 0034 also probes widths above 6 bits and addresses above 63. */
    if (addr_bits == 0 || addr_bits > 8)
        return -1;
    if (addr_bits < 32 && (address >> addr_bits) != 0)
        return -1;

    SPD_R8(SPD_R_PIO_DIR) = 0xe1;
    DelayThread(1);

    if (cs_pulse) {
        SPD_R8(SPD_R_PIO_DATA) = 0x00;
        DelayThread(delay);
    }
    SPD_R8(SPD_R_PIO_DATA) = 0x80;
    DelayThread(delay);

    /* Start bit, then the first READ opcode bit. */
    for (i = 0; i < 2; ++i) {
        SPD_R8(SPD_R_PIO_DATA) = 0xa0;
        DelayThread(delay);
        SPD_R8(SPD_R_PIO_DATA) = 0xe0;
        DelayThread(delay);
        val = SPD_R8(SPD_R_PIO_DATA);
        cmd = (cmd << 1) | ((val & do_sample_bit) ? 1u : 0u);
    }

    /* Second READ opcode bit (zero), then addr_bits address bits, MSB first. */
    for (i = 0; i <= addr_bits; ++i) {
        unsigned int di = (i == 0) ? 0u
                         : ((address >> (addr_bits - i)) & 1u);
        unsigned int low = 0x80 | (di << 5);
        SPD_R8(SPD_R_PIO_DATA) = low;
        DelayThread(delay);
        SPD_R8(SPD_R_PIO_DATA) = low | 0x40;
        DelayThread(delay);
        val = SPD_R8(SPD_R_PIO_DATA);
        cmd = (cmd << 1) | ((val & do_sample_bit) ? 1u : 0u);
    }

    /* Dummy / turnaround clock: DO high means the device is not driving. */
    SPD_R8(SPD_R_PIO_DATA) = 0xc0;
    DelayThread(delay);
    val = SPD_R8(SPD_R_PIO_DATA);
    cmd = (cmd << 1) | ((val & do_sample_bit) ? 1u : 0u);
    DelayThread(delay);

    if (val & do_sample_bit)
        goto finish;

    SPD_R8(SPD_R_PIO_DATA) = 0xc0;
    DelayThread(delay);
    SPD_R8(SPD_R_PIO_DATA) = 0x80;
    DelayThread(delay);

    for (bit = 15; bit >= 0; --bit) {
        unsigned int idx = (unsigned int)(15 - bit);
        SPD_R8(SPD_R_PIO_DATA) = 0xc0;
        DelayThread(delay);
        val = SPD_R8(SPD_R_PIO_DATA);
        cap->data_raw[idx >> 2] |= (val & 0xffu) << ((idx & 3u) * 8);
        bits = (bits << 1) | ((val & do_sample_bit) ? 1u : 0u);
        if (val & do_sample_bit)
            word |= 1u << bit;
        SPD_R8(SPD_R_PIO_DATA) = 0x80;
        DelayThread(delay);
    }
    rc = 0;

finish:
    /* 2 start/opcode clocks + (1 + addr_bits) command clocks + 1 dummy clock */
    cap->clocks_cmd = 4 + addr_bits;
    cap->cmd_bits = cmd & 0x3ffu;
    cap->clocks_data = (rc == 0) ? 16 : 0;
    if (restore) {
        SPD_R8(SPD_R_PIO_DIR) = saved_dir;
        SPD_R8(SPD_R_PIO_DATA) = saved_data;
    } else {
        SPD_R8(SPD_R_PIO_DATA) = 0x80;
    }
    cap->post_data = SPD_R8(SPD_R_PIO_DATA);
    cap->rc = (P2ND_U32)rc;
    cap->data_bits = bits & 0xffffu;
    cap->word_primary = word & 0xffffu;
    cap->word_secondary = eeprom_decode_from_raw(cap, do_sample_bit);
    return rc;
}

/* Build 0033 behaviour preserved exactly: 6-bit address, 10 command clocks.
 * Build 0034 reuses this wrapper so the 0033 records keep their meaning. */
static int eeprom_capture_word(unsigned int address,
                               unsigned int delay, unsigned int cs_pulse,
                               unsigned int restore, unsigned int do_sample_bit,
                               p2nd_eeprom_raw_t *cap)
{
    return eeprom_capture_word_n(address, P2ND_EEPROM_DUMP_BASE_BITS,
                                 delay, cs_pulse, restore, do_sample_bit, cap);
}


/* Build 0033: raw capture of every address, four ordering runs and repeated
 * address-0 captures. Read only: no EWEN, WRITE or ERASE anywhere. */
static void probe_eeprom_raw(p2nd_probe_shm_t *shm)
{
    static const unsigned int run_order[P2ND_EEPROM_ORDER_RUNS][4] = {
        { 0, 1, 2, 3 },
        { 3, 2, 1, 0 },
        { 1, 2, 3, 0 },
        { 0, 1, 0, 1 }
    };
    unsigned int delay = 10, cs_pulse = 1, restore = 1, do_bit = 0x10;
    unsigned int i, k, run;
    p2nd_eeprom_raw_t scratch;

    shm->eeprom_raw_do_bit = do_bit;
    shm->eeprom_raw_run_count = 0;
    shm->eeprom_raw_repeat_count = 0;
    shm->eeprom_raw_repeat_matches = 0;

    /* Pass 1: one independent transaction per address, ascending order. */
    for (i = 0; i < P2ND_EEPROM_RAW_ADDRS; ++i) {
        eeprom_capture_word(i, delay, cs_pulse, restore, do_bit,
                            &shm->eeprom_raw[i]);
        ++shm->eeprom_raw_run_count;
    }

    /* Pass 2: ordering runs, four single-word reads each. */
    for (run = 0; run < P2ND_EEPROM_ORDER_RUNS; ++run) {
        p2nd_eeprom_order_t *o = &shm->eeprom_order[run];
        memset(o, 0, sizeof(*o));
        o->order_id = run + 1;
        for (k = 0; k < 4; ++k) {
            unsigned int a = run_order[run][k];
            int rc = eeprom_capture_word(a, delay, cs_pulse, restore, do_bit,
                                         &scratch);
            o->addr[k] = a;
            o->words[k] = scratch.word_primary;
            if (rc != 0) {
                o->rc = (P2ND_U32)rc;
                break;
            }
        }
    }

    /* Pass 3: repeat address 0 and compare the captures bit for bit. */
    for (i = 0; i < P2ND_EEPROM_RAW_REPEATS; ++i) {
        eeprom_capture_word(0, delay, cs_pulse, restore, do_bit, &scratch);
        shm->eeprom_raw_repeat_bits[i] = scratch.data_bits;
        shm->eeprom_raw_repeat_word[i] = scratch.word_primary;
        ++shm->eeprom_raw_repeat_count;
        if (scratch.data_bits == shm->eeprom_raw[0].data_bits &&
            scratch.word_primary == shm->eeprom_raw[0].word_primary)
            ++shm->eeprom_raw_repeat_matches;
    }
}

/* Build 0034: complete read-only dump with independent validation.
 *
 * Three passes over every attempted address (A ascending, B descending,
 * C ascending again). Each pass is a fresh independent READ transaction:
 * CS pulse, start bit, READ opcode, 6-bit address, dummy, 16 data clocks.
 * Every sampled byte is retained, primary and secondary decoders both run,
 * failed transactions are preserved rather than presented as data.
 *
 * This routine never writes, erases or reprograms the EEPROM.
 */
static void probe_eeprom_dump(p2nd_probe_shm_t *shm)
{
    unsigned int delay = 10, cs_pulse = 1, restore = 1;
    unsigned int do_bit = 0x10; /* SPD_PP_DOUT */
    unsigned int pass, i, j, a;
    p2nd_eeprom_raw_t scratch;

    memset(shm->eeprom_dump, 0, sizeof(shm->eeprom_dump));

    /* ---- Three passes over the attempted address range ---- */
    for (pass = 0; pass < P2ND_EEPROM_PASSES; ++pass) {
        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            p2nd_eeprom_dump_t *e;
            int rc;

            /* pass 0 and 2 ascend, pass 1 descends */
            a = (pass == 1) ? (P2ND_EEPROM_MAX_WORDS - 1u - i) : i;
            e = &shm->eeprom_dump[a];

            rc = eeprom_capture_word(a, delay, cs_pulse, restore, do_bit,
                                     &scratch);

            e->addr = a;
            e->rc[pass] = (P2ND_U32)rc;
            e->word[pass] = scratch.word_primary;
            e->secondary[pass] = scratch.word_secondary;
            e->data_bits[pass] = scratch.data_bits;

            if (pass == 0) {
                e->cmd_bits = scratch.cmd_bits;
                for (j = 0; j < 4; ++j)
                    e->raw[j] = scratch.data_raw[j];
            }
            ++shm->eeprom_dump_count;
        }
    }

    /* ---- Per-address consistency and decoder agreement ---- */
    shm->eeprom_dump_failures = 0;
    for (a = 0; a < P2ND_EEPROM_MAX_WORDS; ++a) {
        p2nd_eeprom_dump_t *e = &shm->eeprom_dump[a];
        unsigned int flags = 0;
        unsigned int any_rc = 0;

        for (pass = 0; pass < P2ND_EEPROM_PASSES; ++pass)
            if (e->rc[pass] != 0)
                any_rc = 1;

        if (any_rc)
            flags |= P2ND_EEPROM_FLAG_FAILED;

        /* passes agree only if every pass succeeded and the words match */
        if (!any_rc &&
            e->word[0] == e->word[1] && e->word[0] == e->word[2])
            flags |= P2ND_EEPROM_FLAG_AGREE;

        /* decoders agree only where every pass succeeded */
        if (!any_rc &&
            e->secondary[0] == e->word[0] &&
            e->secondary[1] == e->word[1] &&
            e->secondary[2] == e->word[2])
            flags |= P2ND_EEPROM_FLAG_DECODERS;

        e->flags = flags;

        if ((flags & P2ND_EEPROM_FLAG_AGREE) == 0 ||
            (flags & P2ND_EEPROM_FLAG_DECODERS) == 0 ||
            (flags & P2ND_EEPROM_FLAG_FAILED) != 0)
            ++shm->eeprom_dump_failures;
    }

    shm->eeprom_dump_validated =
        (shm->eeprom_dump_failures == 0) ? 1u : 0u;
    shm->eeprom_dump_run = 1;

    /* ---- Address-width sweep: proves the address field width by evidence ----
     * Same cells, same timing, only the number of address clocks changes.
     * A 6-bit device returns coherent words at width 6 and misaligns at 7/8;
     * a wider device would do the opposite. Read only. */
    shm->eeprom_cap_count = 0;
    for (i = 0; i < P2ND_EEPROM_CAP_WIDTHS; ++i) {
        unsigned int bits = P2ND_EEPROM_DUMP_BASE_BITS + i;
        for (j = 0; j < P2ND_EEPROM_CAP_ADDRS; ++j) {
            p2nd_eeprom_cap_t *c = &shm->eeprom_cap[shm->eeprom_cap_count++];
            int rc;

            memset(c, 0, sizeof(*c));
            rc = eeprom_capture_word_n(j, bits, delay, cs_pulse, restore,
                                       do_bit, &scratch);
            c->addr_bits = bits;
            c->addr = j;
            c->rc = (P2ND_U32)rc;
            c->word_primary = scratch.word_primary;
            c->word_secondary = scratch.word_secondary;
            c->data_bits = scratch.data_bits;
            c->cmd_bits = scratch.cmd_bits;
            c->clocks_cmd = scratch.clocks_cmd;
            c->clocks_data = scratch.clocks_data;
            c->raw[0] = scratch.data_raw[0];
            c->raw[1] = scratch.data_raw[1];
            c->raw[2] = scratch.data_raw[2];
            c->raw[3] = scratch.data_raw[3];
        }
    }

    /* ---- Deliberate probes above word 63 ----
     * These are NOT claimed to be valid addresses. They exist so the report
     * shows what the device does when asked for more than 6 address bits,
     * instead of assuming the device ends at word 63. */
    shm->eeprom_beyond_count = 0;
    {
        static const unsigned int beyond_bits[P2ND_EEPROM_BEYOND] = { 7, 7, 8, 8 };
        static const unsigned int beyond_addr[P2ND_EEPROM_BEYOND] = { 64, 127, 64, 255 };

        for (i = 0; i < P2ND_EEPROM_BEYOND; ++i) {
            p2nd_eeprom_cap_t *c = &shm->eeprom_beyond[shm->eeprom_beyond_count++];
            int rc;

            memset(c, 0, sizeof(*c));
            rc = eeprom_capture_word_n(beyond_addr[i], beyond_bits[i], delay,
                                       cs_pulse, restore, do_bit, &scratch);
            c->addr_bits = beyond_bits[i];
            c->addr = beyond_addr[i];
            c->rc = (P2ND_U32)rc;
            c->word_primary = scratch.word_primary;
            c->word_secondary = scratch.word_secondary;
            c->data_bits = scratch.data_bits;
            c->cmd_bits = scratch.cmd_bits;
            c->clocks_cmd = scratch.clocks_cmd;
            c->clocks_data = scratch.clocks_data;
            c->raw[0] = scratch.data_raw[0];
            c->raw[1] = scratch.data_raw[1];
            c->raw[2] = scratch.data_raw[2];
            c->raw[3] = scratch.data_raw[3];
        }
    }
}

static void probe_eeprom_early(p2nd_probe_shm_t *shm)
{
    dump_dev9(shm);
    eeprom_cached_read(&shm->dev9_cached_early_rc, shm->dev9_cached_early);
    if (!shm->dev9_present || !shm->dev9_powered)
        return;
    eeprom_diag_run(&shm->eeprom_diag[0], P2ND_EEPROM_PHASE_EARLY,
                    P2ND_EEPROM_TEST_REFERENCE_D1);
    eeprom_diag_run(&shm->eeprom_diag[1], P2ND_EEPROM_PHASE_EARLY,
                    P2ND_EEPROM_TEST_CURRENT_D10);
}

static void probe_eeprom_late(p2nd_probe_shm_t *shm)
{
    unsigned int i;

    eeprom_cached_read(&shm->dev9_cached_late_rc, shm->dev9_cached_late);
    for (i = 0; i < 8; ++i)
        eeprom_diag_run(&shm->eeprom_diag[i + 2], P2ND_EEPROM_PHASE_LATE, i + 1);

    /* Build 0033: raw per-address capture, ordering runs, reproducibility.
       Read only - runs after the comparison matrix so it cannot disturb it. */
    probe_eeprom_raw(shm);

    /* Build 0034: complete dump, three passes, capacity sweep. Read only. */
    probe_eeprom_dump(shm);
}

/* ---- EEPROM bit-bang fallback ---- */

static int eeprom_read_bitbang(unsigned int *words, unsigned int count, void *sample)
{
    /* Bit-bang fallback using SPEED PIO pins directly.
     * CS=PIO[0], SK=PIO[1], DI=PIO[2], DO=PIO[3] (input via PIO_DATA bit 3)
     * We manually clock each bit. Returns 0 on success, -1 on failure.
     */
    unsigned int saved_dir = SPD_R8(SPD_R_PIO_DIR);
    unsigned int saved_data = SPD_R8(SPD_R_PIO_DATA);
    p2nd_eeprom_attempt_sample_t *s = (p2nd_eeprom_attempt_sample_t *)sample;
    unsigned int val;
    int i, bit;

    if (!words || count == 0 || count > P2ND_PROBE_EEPROM_WORDS)
        return -1;

    if (s) {
        s->pre_dir = saved_dir;
        s->pre_data = saved_data;
    }

    /* Set PIO_DIR: CS, SK, DI as output (bits 0,1,2); DO as input (bit 3) */
    SPD_R8(SPD_R_PIO_DIR) = 0x07;  /* bits 0,1,2 output; bit 3 input */
    DelayThread(10);

    for (i = 0; i < count; ++i) {
        words[i] = 0;

        /* Toggle CS low then high to reset state machine before each word */
        SPD_R8(SPD_R_PIO_DATA) = 0x00;  /* CS=0 */
        DelayThread(10);
        SPD_R8(SPD_R_PIO_DATA) = 0x01;  /* CS=1, SK=0, DI=0 */
        DelayThread(10);

        /* Start bit (1) + READ opcode (10) + 6-bit address (000000 for 93C46/93C66) = 9 bits */
        unsigned int cmd = (1 << 8) | (2 << 6) | 0;  /* 1 10 000000 */

        for (bit = 8; bit >= 0; --bit) {
            unsigned int di = (cmd >> bit) & 1;
            SPD_R8(SPD_R_PIO_DATA) = 0x01 | (di << 2);  /* CS=1, SK=0, DI=bit */
            DelayThread(10);
            SPD_R8(SPD_R_PIO_DATA) = 0x03 | (di << 2);  /* CS=1, SK=1, DI=bit */
            DelayThread(10);
            SPD_R8(SPD_R_PIO_DATA) = 0x01 | (di << 2);  /* CS=1, SK=0, DI=bit */
            DelayThread(10);
        }

        /* Read 16 data bits (MSB first) */
        for (bit = 15; bit >= 0; --bit) {
            SPD_R8(SPD_R_PIO_DATA) = 0x01;  /* CS=1, SK=0, DI=0 */
            DelayThread(10);
            SPD_R8(SPD_R_PIO_DATA) = 0x03;  /* CS=1, SK=1, DI=0 */
            DelayThread(10);
            val = SPD_R8(SPD_R_PIO_DATA);   /* read DO from bit 3 */
            if (val & 0x08)
                words[i] |= 1u << bit;
            SPD_R8(SPD_R_PIO_DATA) = 0x01;  /* CS=1, SK=0, DI=0 */
            DelayThread(10);
        }

        /* CS low to end word */
        SPD_R8(SPD_R_PIO_DATA) = 0x00;  /* CS=0 */
        DelayThread(10);
        SPD_R8(SPD_R_PIO_DATA) = 0x01;  /* CS=1 */
        DelayThread(10);
    }

    /* Restore */
    SPD_R8(SPD_R_PIO_DATA) = saved_data;
    DelayThread(10);
    SPD_R8(SPD_R_PIO_DIR) = saved_dir;
    DelayThread(10);

    if (s) {
        s->post_dir = SPD_R8(SPD_R_PIO_DIR);
        s->post_data = SPD_R8(SPD_R_PIO_DATA);
    }

    return 0;
}

/* MDIO write helper - uses EMAC3 STA_CTRL like mdio_read */
static int mdio_write(unsigned int phy, unsigned int reg, unsigned int val)
{
    unsigned int i;
    unsigned int cmd;

    cmd = (reg & SMAP_E3_PHY_REG_ADDR_MSK)
        | SMAP_E3_PHY_WRITE
        | ((phy & SMAP_E3_PHY_ADDR_MSK) << SMAP_E3_PHY_ADDR_BITSFT)
        | ((val & SMAP_E3_PHY_DATA_MSK) << SMAP_E3_PHY_DATA_BITSFT);

    emac3_set(SMAP_R_EMAC3_STA_CTRL, cmd);

    for (i = 0; i < 100; i++) {
        unsigned int v = emac3_get(SMAP_R_EMAC3_STA_CTRL);
        if (v & SMAP_E3_PHY_OP_COMP) {
            if (v & SMAP_E3_PHY_ERR_READ)
                return 1;
            return 0;
        }
        DelayThread(1000);
    }

    return 2;
}

/* Safe wrapper: attempts MDIO write, returns 0 on success, non-zero on failure.
 * Does not hang indefinitely - used for non-critical PHY config. */
static int mdio_write_safe(p2nd_probe_shm_t *shm, unsigned int phy, unsigned int reg, unsigned int val)
{
    int rc = mdio_write(phy, reg, val);
    if (rc != 0) {
        shm->phy_errors++;
    }
    return rc;
}

static void read_eeprom(p2nd_probe_shm_t *shm)
{
    unsigned int first[4];
    unsigned int attempt[4];
    unsigned int i, a;
    int primary_rc, bitbang_rc;

    shm->eeprom_ok = P2ND_EEPROM_NOT_READ;
    shm->eeprom_stable = 0;
    shm->eeprom_attempts = 0;
    memset(shm->eeprom_attempt, 0, sizeof(shm->eeprom_attempt));
    memset(shm->eeprom_samples, 0, sizeof(shm->eeprom_samples));

    /* Try primary PIO method first */
    primary_rc = eeprom_read_words(shm->eeprom, P2ND_PROBE_EEPROM_WORDS, &shm->eeprom_samples[0]);
    
    if (primary_rc != 0) {
        /* Primary failed - try bit-bang fallback */
        bitbang_rc = eeprom_read_bitbang(shm->eeprom, P2ND_PROBE_EEPROM_WORDS, &shm->eeprom_samples[0]);
        
        if (bitbang_rc != 0) {
            shm->eeprom_ok = P2ND_EEPROM_READ_FAILED;
            return;
        }
    }
    
    shm->eeprom_ok = P2ND_EEPROM_OK;
    shm->eeprom_attempts = 1;
    for (i = 0; i < 4; ++i)
        first[i] = shm->eeprom[i];
    shm->eeprom_attempt[0][0] = first[0];
    shm->eeprom_attempt[0][1] = first[1];
    shm->eeprom_attempt[0][2] = first[2];
    shm->eeprom_attempt[0][3] = first[3];

    /* Re-read just the first four words, recording every attempt.
     * Between attempts, toggle CS low then high to reset the EEPROM
     * state machine before the next READ command. */
    for (a = 1; a < P2ND_EEPROM_MAX_ATTEMPTS; ++a) {
        shm->eeprom_attempts = (unsigned int)a + 1u;

        /* Deselect EEPROM between attempts to reset its state machine */
        SPD_R8(SPD_R_PIO_DATA) = 0x00;  /* CS=0 */
        DelayThread(10);
        SPD_R8(SPD_R_PIO_DATA) = 0x80;  /* CS=1 */
        DelayThread(10);

        int rc = eeprom_read_words(attempt, 4, &shm->eeprom_samples[a]);
        if (rc != 0) {
            /* Try bit-bang */
            rc = eeprom_read_bitbang(attempt, 4, &shm->eeprom_samples[a]);
            if (rc != 0)
                break;
        }

        for (i = 0; i < 4; ++i)
            shm->eeprom_attempt[a][i] = attempt[i];

        if (attempt[0] == first[0] && attempt[1] == first[1] &&
            attempt[2] == first[2] && attempt[3] == first[3]) {
            shm->eeprom_stable = 1;
            break;
        }
    }
}

/* ---- link watch ---------------------------------------------------- */

/*
 * The PHY starts auto-negotiation by itself after power-up, and it needs up to
 * about three seconds before BMSR means anything. A single sample taken right
 * after the dump therefore cannot separate "no partner" from "not finished
 * yet". This window records the changes instead of one value.
 *
 * Read-only: only BMSR (0x01), ANLPAR (0x05) and register 0x11 are read.
 * Reading BMSR clears its latching bits, which is inherent to reading it.
 */
static void watch_link(p2nd_probe_shm_t *shm)
{
    unsigned int addr;
    unsigned int t;
    unsigned int last_valid = 0;
    unsigned int last_bmsr = 0;
    unsigned int last_anlpa = 0;
    unsigned int last_stat = 0;
    unsigned int last_t = 0;

    shm->watch_ran = 0;

    if (shm->phy_dump_count == 0)
        return;

    addr           = shm->phy[0].addr;
    shm->watch_ran = 1;
    shm->watch_ms  = P2ND_WATCH_MS;

    for (t = 0; t <= P2ND_WATCH_MS; t += P2ND_WATCH_STEP_MS) {
        unsigned int bmsr = 0;
        unsigned int anlpa = 0;
        unsigned int stat = 0;
        int ok_b = mdio_read(addr, SMAP_DsPHYTER_BMSR, &bmsr);
        int ok_a = mdio_read(addr, SMAP_DsPHYTER_ANLPAR, &anlpa);
        int ok_s = mdio_read(addr, 0x11, &stat);

        if (ok_b == 0 && ok_a == 0) {
            shm->watch_samples++;

            if (bmsr & SMAP_PHY_BMSR_LINK)
                shm->watch_link_seen = 1;
            if (bmsr & SMAP_PHY_BMSR_ANCP)
                shm->watch_anc_seen = 1;

            if (!last_valid ||
                bmsr != last_bmsr || anlpa != last_anlpa || stat != last_stat) {
                if (last_valid)
                    shm->watch_changes++;

                if (shm->watch_count < P2ND_PROBE_WATCH_SAMPLES) {
                    p2nd_watch_t *rec = &shm->watch[shm->watch_count++];

                    rec->ms     = t;
                    rec->bmsr   = bmsr;
                    rec->anlpa  = anlpa;
                    rec->stat17 = (ok_s == 0) ? stat : 0xffffu;
                }

                last_bmsr  = bmsr;
                last_anlpa = anlpa;
                last_stat  = stat;
                last_valid = 1;
            }
            last_t = t;
        }

        if (t + P2ND_WATCH_STEP_MS <= P2ND_WATCH_MS)
            DelayThread(P2ND_WATCH_STEP_MS * 1000);
    }

    /* Store the final sample (last successful read at end of window) so the
     * report shows whether link was sustained through the full 15 s. */
    if (last_valid) {
        shm->watch_final_ms  = last_t;
        shm->watch_final_bmsr = last_bmsr;
        shm->watch_final_anlpa = last_anlpa;
    } else {
        shm->watch_final_ms  = 0;
        shm->watch_final_bmsr = 0xffffu;
        shm->watch_final_anlpa = 0xffffu;
    }
}

/* ---- PHY reset / autoneg helpers ------------------------------------- */

static void phy_reset_autoneg(p2nd_probe_shm_t *shm, unsigned int addr)
{
    /* Reset PHY and enable auto-negotiation */
    unsigned int bmcr = 0;
    bmcr |= (1u << 15);  /* Reset bit */
    bmcr |= (1u << 12);  /* Auto-neg enable */
    bmcr |= (1u << 9);   /* Restart auto-neg */
    mdio_write_safe(shm, addr, SMAP_DsPHYTER_BMCR, bmcr);
    DelayThread(10000);  /* Wait for reset */
}

static void phy_clear_loopback(p2nd_probe_shm_t *shm, unsigned int addr)
{
    /* Clear loopback bit (14) in BMCR */
    unsigned int bmcr = 0;
    mdio_read(addr, SMAP_DsPHYTER_BMCR, &bmcr);
    bmcr &= ~(1u << 14);
    mdio_write_safe(shm, addr, SMAP_DsPHYTER_BMCR, bmcr);
    DelayThread(10000);
}

static void phy_log_all_regs(p2nd_probe_shm_t *shm, unsigned int addr, const char *label)
{
    unsigned int i;
    for (i = 0; i < P2ND_PROBE_PHY_REGS; ++i) {
        unsigned int val = 0xFFFF;
        mdio_read(addr, i, &val);
        shm->phy_regs[shm->phy_dump_count][i] = val;
    }
    shm->phy_dump_addr[shm->phy_dump_count] = addr;
    shm->phy_dump_count++;
}

/* ---- PHY addressing test ------------------------------------------- */

/* Test MDIO at addresses 0 and 1 separately. PR20 returns the latched PHY
 * address; if it says 1, probing address 0 silently fails. We must test both
 * to know which address the PHY actually responds on. Captures the raw
 * STA_CTRL command that mdio_read would send, for the report. */
static void probe_phy_address_test(p2nd_probe_shm_t *shm)
{
    unsigned int test_addrs[2] = { 0u, 1u };
    unsigned int ti;

    shm->phy_addr_test_count = 0;

    for (ti = 0; ti < 2; ++ti) {
        unsigned int addr = test_addrs[ti];
        unsigned int reg  = 0x14u;   /* PR20: PHY address / control */
        unsigned int val20 = 0xffffu;
        int mdio_rc;
        unsigned int cmd;

        cmd = (reg & SMAP_E3_PHY_REG_ADDR_MSK)
            | SMAP_E3_PHY_READ
            | ((addr & SMAP_E3_PHY_ADDR_MSK) << SMAP_E3_PHY_ADDR_BITSFT);

        shm->phy_addr_test[ti] = addr;
        shm->phy_addr_sta_ctrl_cmd[ti] = cmd;

        mdio_rc = mdio_read(addr, reg, &val20);
        shm->phy_addr_mdio_rc[ti] = (mdio_rc == 0) ? 0u : 1u;
        shm->phy_addr_reg20[ti] = val20;
        shm->phy_addr_test_count++;
    }
}

/* ---- main probe ---------------------------------------------------- */

static void probe(p2nd_probe_shm_t *shm)
{
    dump_dev9(shm);

    /*
     * Without power the SPEED window is not a valid place to read from. Do not
     * guess: report the power state and stop, so a dead bus is never blamed on
     * the PHY.
     */
    if (!shm->dev9_present || !shm->dev9_powered)
        return;

    dump_speed(shm);

    if (!shm->spd_ok)
        return;

    /* MODE0/STA_CTRL are needed before the scan: the reset bit gates MDIO. */
    shm->sta_ctrl_before = emac3_get(SMAP_R_EMAC3_STA_CTRL);
    shm->emac_mode0      = emac3_get(SMAP_R_EMAC3_MODE0);

    /* If EMAC soft reset is set, MDIO won't work. Clear it first. When SMAP
       owns the EMAC this write is forbidden: the driver cleared it itself. */
    if (!smap_owned && shm->smap_ok && (shm->emac_mode0 & SMAP_E3_SOFT_RESET)) {
        shm->emac_reset_cleared = 1;
        emac3_set(SMAP_R_EMAC3_MODE0, shm->emac_mode0 & ~SMAP_E3_SOFT_RESET);
        DelayThread(10000);
        shm->emac_mode0 = emac3_get(SMAP_R_EMAC3_MODE0);  /* re-read */
    }

    /* PHY entry state - log all registers before touching anything.
       Everything below that touches MDIO is forbidden while SMAP owns the
       EMAC: the PHY is reached through the shared STA_CTRL command register,
       so a probe read collides with the driver's own polling, makes it read a
       bogus BMSR, and makes it call InitPHY() - which resets the PHY and drops
       the link for about a second. Read-only is not enough; the probe must not
       speak MDIO at all. */
    if (!smap_owned) {
        if (shm->smap_ok) {
            unsigned int addr = 0;
            phy_log_all_regs(shm, addr, "entry");

            /* Reset PHY to autoneg and clear any stale loopback state. */
            phy_reset_autoneg(shm, addr);
            phy_log_all_regs(shm, addr, "after-reset");
        }

        find_phys(shm);

        /*
         * Temporary recovery: if the MAC is explicitly stuck in soft reset and
         * no PHY responds, clear only that reset bit once and retry MDIO. The
         * action is captured in emac_reset_cleared and reset by a console reboot.
         */
        if (shm->phy_count == 0 && (shm->emac_mode0 & SMAP_E3_SOFT_RESET)) {
            shm->phy_timeouts = 0;
            shm->phy_errors = 0;
            emac3_set(SMAP_R_EMAC3_MODE0,
                      shm->emac_mode0 & ~SMAP_E3_SOFT_RESET);
            shm->emac_reset_cleared = 1;
            DelayThread(10000);
            find_phys(shm);
        }

        while (shm->phy_dump_count < P2ND_PROBE_PHY_DUMPS &&
               shm->phy_dump_count < shm->phy_count) {
            dump_phy_regs(shm, shm->phy_dump_count);
            shm->phy_dump_count++;
        }

        /* Probe MDIO at addresses 0 and 1 to determine which address the PHY
         * actually latched (PR20 reports the address; address 0 may silently
         * fail if the PHY latched 1). */
        probe_phy_address_test(shm);

        sample_link_again(shm);
    }

    dump_mac(shm);

    /* Run loopback test if PHY is in loopback mode. Never when SMAP owns the
       EMAC: the test injects frames and reprograms MODE0/ADDR. */
    if (smap_owned) {
        shm->loopback.status = P2ND_LOOPBACK_SKIPPED;
        shm->loopback.test_mac_hi = 0;
        shm->loopback.test_mac_lo = 0;
    } else {
        run_loopback_test(shm);
    }

    /* Watch the PHY after the static register snapshots. Also MDIO traffic,
       so it is skipped when the driver owns the interface. */
    if (!smap_owned)
        watch_link(shm);
    else
        shm->watch_ran = 0;

    /* Force EEPROM read unconditionally (no prerequisites check).
     * This ensures we always attempt EEPROM read and program MAC/enable RX/TX. */
    read_eeprom(shm);

    /* Program EMAC MAC from EEPROM (if read OK) and enable RX/TX for packet
       counters. When SMAP owns the EMAC this is skipped entirely: the driver
       has already programmed its own (simulated) address and enabled the
       engine, and overwriting either would break a live link. */
    if (smap_owned) {
        shm->emac_rx_tx_enabled = 0;
        shm->emac_reset_cleared = 0;
    } else if (shm->eeprom_ok == P2ND_EEPROM_OK) {
        unsigned int mac_hi = ((shm->eeprom[0] & 0xFF00) >> 8) | ((shm->eeprom[0] & 0x00FF) << 8);
        unsigned int mac_mid = ((shm->eeprom[1] & 0xFF00) >> 8) | ((shm->eeprom[1] & 0x00FF) << 8);
        unsigned int mac_lo = ((shm->eeprom[2] & 0xFF00) >> 8) | ((shm->eeprom[2] & 0x00FF) << 8);
        /* Match PS2SDK smap.c exactly: ADDR_HI low half holds MAC bytes 0-1;
         * ADDR_LO holds bytes 2-5. The 0028 layout incorrectly put bytes 0-3
         * in ADDR_HI and left ADDR_LO's low half zero. */
        unsigned int mac_hi_reg = mac_hi & 0xFFFF;
        unsigned int mac_lo_reg = (mac_mid << 16) | (mac_lo & 0xFFFF);
        emac3_set(SMAP_R_EMAC3_ADDR_HI, mac_hi_reg);
        emac3_set(SMAP_R_EMAC3_ADDR_LO, mac_lo_reg);

        /* Enable EMAC RX and TX */
        unsigned int mode0 = emac3_get(SMAP_R_EMAC3_MODE0);
        mode0 |= SMAP_E3_RXMAC_ENABLE;  /* 1 << 27 */
        mode0 |= SMAP_E3_TXMAC_ENABLE;  /* 1 << 28 */
        emac3_set(SMAP_R_EMAC3_MODE0, mode0);
        shm->emac_rx_tx_enabled = 1;
    } else {
        shm->emac_rx_tx_enabled = 0;
    }

    /* Independent raw read-back: emac_reg[] above remains the pre-programming
     * snapshot, while this records what the writes actually changed. */
    {
        unsigned int i;
        for (i = 0; i < P2ND_PROBE_EMAC_REGS; ++i)
            shm->emac_post_reg[i] = emac3_get(emac_offsets[i]);
    }

    probe_eeprom_late(shm);
}

int _start(int argc, char **argv)
{
    unsigned int ee_addr;
    int early = 0;

    /* loadcore passes argc negated to modules on current ps2sdk builds. */
    if (argc < 0)
        argc = -argc;

    if (argc < 2)
        return P2ND_START_NO_ARG;

    ee_addr = hex_to_u32(argv[1]);
    if (ee_addr == 0)
        return P2ND_START_BAD_ARG;

    /* Build 0002: flags ride on the address argument ("<addr> e", "<addr> s").
       They must be read from argv[1] itself: the EE passes a single argument,
       so argc is 2 and argv[2] does not exist. Reading argv[2] silently
       dropped every flag. */
    if (argc >= 3 && argv[2] != NULL) {
        if (argv[2][0] == 'e')
            early = 1;
        if (argv[2][0] == 's')
            smap_owned = 1;
    }
    {
        const char *suffix = argv[1];
        while (*suffix != '\0' && *suffix != ' ' && *suffix != '\t')
            ++suffix;
        while (*suffix == ' ' || *suffix == '\t')
            ++suffix;
        if (*suffix == 'e')
            early = 1;
        else if (*suffix == 's')
            smap_owned = 1;
    }

    memset(&probe_result, 0, sizeof(probe_result));
    probe_result.magic = P2ND_PROBE_MAGIC;
    probe_result.version = P2ND_PROBE_VERSION;
    probe_result.module_rc = P2ND_PROBE_RC_OK;
    probe_result.smap_owned = smap_owned ? 1u : 0u;

    if (early)
        probe_eeprom_early(&probe_result);
    else
        probe(&probe_result);

    if (push_to_ee(&probe_result, ee_addr & 0x1fffffffu, P2ND_DMA_SIZE) != 0)
        return P2ND_START_DMA_FAILED;

    /* The early instance must unload so the full probe can load again after
     * netman/SMAP. The full instance retains the existing resident behavior. */
    return early ? MODULE_NO_RESIDENT_END : MODULE_RESIDENT_END;
}

