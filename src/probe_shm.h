#ifndef P2ND_PROBE_SHM_H
#define P2ND_PROBE_SHM_H

/* Use unsigned int for 32-bit values - compatible with both EE and IOP sides.
 * On both MIPS targets, unsigned int is 32 bits. uint32_t may be unsigned long
 * on IOP, causing pointer type mismatches with IOP code that uses unsigned int.
 */
#ifndef P2ND_U32
#define P2ND_U32 unsigned int
#endif

/* ========================================================================
 * Build / protocol constants
 * ======================================================================== */

#define P2ND_DMA_SIZE 12288
#define P2ND_PROBE_EEPROM_WORDS 64 /* full sequential 93C46/93C66 read */

/*
 * EEPROM read history: the first four words of every read attempt, so the
 * report can show whether a failure is reproducible and which word is
 * unstable, instead of collapsing it to a single "stable yes/no".
 */
#define P2ND_EEPROM_MAX_ATTEMPTS 8

/*
 * EEPROM Bit-Bang Mode: When set, bypasses PIO serial routines and uses
 * manual bit-banging for SPI communication. Used only when PIO fails.
 */
#define P2ND_EEPROM_BIT_BANG 1
#define P2ND_EEPROM_BIT_BANG_DELAY_US 1

/* ------------------------------------------------------------------------
 * Protocol magic/version/return codes (shared between IOP probe and EE)
 * ---------------------------------------------------------------------- */

#define P2ND_PROBE_MAGIC       0x504E4450u /* 'PNDP' */
#define P2ND_PROBE_VERSION     6
#define P2ND_PROBE_RC_OK       0

#define P2ND_START_NO_ARG     -1
#define P2ND_START_BAD_ARG    -2
#define P2ND_START_DMA_FAILED -3

/* ATA probe protocol */
#define P2ND_ATA_MAGIC         0x41544150u /* 'ATAP' */
#define P2ND_ATA_HDD_PRESENT   0
#define P2ND_ATA_NO_DEVICE     1
#define P2ND_ATA_INIT_ERROR    2
#define P2ND_ATA_PROBE_ERROR   3
#define P2ND_ATA_NOT_ATTEMPTED 4

/* EEPROM status - values chosen so zero-init != any valid status */
#define P2ND_EEPROM_OK           1
#define P2ND_EEPROM_ERROR        2
#define P2ND_EEPROM_NOT_READ     3
#define P2ND_EEPROM_READ_FAILED  4

/* Loopback test status */
#define P2ND_LOOPBACK_NOT_RUN     0
#define P2ND_LOOPBACK_OK          1
#define P2ND_LOOPBACK_TX_FAIL     2
#define P2ND_LOOPBACK_RX_FAIL     3
#define P2ND_LOOPBACK_PAYLOAD_MISMATCH 4
#define P2ND_LOOPBACK_SKIPPED     5

/* ------------------------------------------------------------------------
 * Array bounds / loop limits
 * ---------------------------------------------------------------------- */

#define P2ND_PROBE_DEV9_REGS       16
#define P2ND_PROBE_MAX_PHY         2
#define P2ND_PROBE_PHY_REGS        32
#define P2ND_PROBE_PHY_DUMPS       4
#define P2ND_PROBE_EMAC_REGS       18
#define P2ND_PROBE_FIFO_REGS       6
#define P2ND_PROBE_WATCH_SAMPLES   128
#define P2ND_WATCH_MS              15000
#define P2ND_WATCH_STEP_MS         100

/* Build 0029 EEPROM comparison slots: two early and eight late records. */
#define P2ND_EEPROM_DIAG_RECORDS 10
#define P2ND_EEPROM_PHASE_EARLY  1
#define P2ND_EEPROM_PHASE_LATE   2
#define P2ND_EEPROM_TEST_REFERENCE_D1  1 /* stock PS2SDK sequence */
#define P2ND_EEPROM_TEST_REFERENCE_D10 2 /* delay change only */
#define P2ND_EEPROM_TEST_CS_D1         3 /* initial CS pulse only */
#define P2ND_EEPROM_TEST_RESTORE_D1    4 /* PIO restore only */
#define P2ND_EEPROM_TEST_CURRENT_D10   5 /* CS pulse + delay + restore */
#define P2ND_EEPROM_TEST_ADDRESSED_D10 6 /* independent words 0..3 */
#define P2ND_EEPROM_TEST_SPARSE_D10    7 /* independent words 4,16,32,63 */
#define P2ND_EEPROM_TEST_DO_BIT3       8 /* DO sampled on bit 3 (0x08) vs bit 4 (0x10) */

/* Build 0033: raw per-address capture, ordering runs, reproducibility.
 * Read only - these never write, erase or reprogram the EEPROM. */
#define P2ND_EEPROM_RAW_ADDRS      4
#define P2ND_EEPROM_ORDER_RUNS     4
#define P2ND_EEPROM_RAW_REPEATS    4

/* Build 0034: complete read-only dump with independent validation.
 *
 * IMPORTANT: P2ND_EEPROM_MAX_WORDS is the number of addresses this build
 * *attempts*, not an assumed capacity. Build 0034 proves the address field
 * width by sweeping it (6, 7 and 8 address bits) and reporting what the
 * device does at each width, and it probes addresses beyond 63 on purpose.
 * Nothing here assumes the device ends at word 63. */
#define P2ND_EEPROM_MAX_WORDS      64
#define P2ND_EEPROM_PASSES          3  /* A ascending, B descending, C ascending */
#define P2ND_EEPROM_CAP_WIDTHS      3  /* 6, 7 and 8 address bits */
#define P2ND_EEPROM_CAP_ADDRS       4
#define P2ND_EEPROM_BEYOND          4  /* misaligned probes above word 63 */
#define P2ND_EEPROM_DUMP_BASE_BITS  6

/* Per-address dump entry, three passes. */
typedef struct {
    P2ND_U32 addr;
    P2ND_U32 rc[P2ND_EEPROM_PASSES];
    P2ND_U32 word[P2ND_EEPROM_PASSES];
    P2ND_U32 secondary[P2ND_EEPROM_PASSES];
    P2ND_U32 data_bits[P2ND_EEPROM_PASSES];
    P2ND_U32 raw[4];      /* pass A sampled bytes, bit 4 = DO */
    P2ND_U32 cmd_bits;    /* pass A command phase samples */
    P2ND_U32 flags;       /* bit0 passes agree, bit1 decoders agree, bit2 any rc */
} p2nd_eeprom_dump_t;

/* Address-width sweep entry: same cell read at a different address width. */
typedef struct {
    P2ND_U32 addr_bits;
    P2ND_U32 addr;
    P2ND_U32 rc;
    P2ND_U32 word_primary;
    P2ND_U32 word_secondary;
    P2ND_U32 data_bits;
    P2ND_U32 cmd_bits;
    P2ND_U32 clocks_cmd;
    P2ND_U32 clocks_data;
    P2ND_U32 raw[4];
} p2nd_eeprom_cap_t;

#define P2ND_EEPROM_FLAG_AGREE     1u
#define P2ND_EEPROM_FLAG_DECODERS  2u
#define P2ND_EEPROM_FLAG_FAILED    4u


/* ------------------------------------------------------------------------
 * EMAC register indices (into emac_reg[])
 * Order matches emac_offsets[] in probe.c
 * ---------------------------------------------------------------------- */

#define P2ND_EMAC_MODE0         0
#define P2ND_EMAC_MODE1         1
#define P2ND_EMAC_INTR_STAT     2
#define P2ND_EMAC_INTR_ENABLE   3
#define P2ND_EMAC_ADDR_HI       4
#define P2ND_EMAC_ADDR_LO       5
#define P2ND_EMAC_VLAN_TPID     6
#define P2ND_EMAC_VLAN_TCI      7
#define P2ND_EMAC_PAUSE_TIMER   8
#define P2ND_EMAC_LAST_SA_HI    9
#define P2ND_EMAC_LAST_SA_LO    10
#define P2ND_EMAC_IFGAP         11
#define P2ND_EMAC_STA_CTRL      12
#define P2ND_EMAC_TX_THRESHOLD  13
#define P2ND_EMAC_RX_WATERMARK  14
#define P2ND_EMAC_TX_OCTETS     15
#define P2ND_EMAC_RX_OCTETS     16
#define P2ND_EMAC_TEST_CATEGORY 17 /* index for report text */

/* ------------------------------------------------------------------------
 * FIFO register indices (into fifo_reg[])
 * ---------------------------------------------------------------------- */

#define P2ND_FIFO_TX_CTRL     0
#define P2ND_FIFO_RX_CTRL     1
#define P2ND_FIFO_TX_FRAMES   2
#define P2ND_FIFO_RX_FRAMES   3
#define P2ND_FIFO_TX_WR_PTR   4
#define P2ND_FIFO_RX_RD_PTR   5

/* ------------------------------------------------------------------------
 * Test category (for report header)
 * ---------------------------------------------------------------------- */

#define P2ND_TEST_CATEGORY    "hardware-probe"

/* ========================================================================
 * Shared memory structures
 * ======================================================================== */

/* PHY entry (one per responding MDIO address) */
typedef struct {
    P2ND_U32 addr;         /* MDIO address 0..31 */
    P2ND_U32 id1;          /* PHYIDR1 */
    P2ND_U32 id2;          /* PHYIDR2 */
    P2ND_U32 bmcr;         /* BMCR (0x00) */
    P2ND_U32 bmsr_first;   /* BMSR (0x01) first read */
    P2ND_U32 bmsr_second;  /* BMSR (0x01) second read after settle */
    P2ND_U32 mdio_rc;      /* 0=OK, 1=ID answered but BMSR failed, 0xffffffff=timeout */
} p2nd_phy_t;

/* Link watch record (one per observed change) */
typedef struct {
    P2ND_U32 ms;       /* elapsed ms since watch start */
    P2ND_U32 bmsr;     /* BMSR value */
    P2ND_U32 anlpa;    /* ANLPAR value */
    P2ND_U32 stat17;   /* PHY register 0x11 (0xffff = unavailable) */
} p2nd_watch_t;

/* ATA/HDD probe result (EE side only, but magic is shared) */
typedef struct {
    P2ND_U32 magic;
    P2ND_U32 status;             /* P2ND_ATA_* */
    P2ND_U32 exists;             /* 1 if HDD present */
    P2ND_U32 has_packet;         /* 1 if APA formatted */
    P2ND_U32 total_sectors;      /* 28-bit LBA sectors */
    P2ND_U32 security_status;    /* HDIOC_STATUS return */
    P2ND_U32 lba48;              /* 1 if LBA48 supported */
    P2ND_U32 total_sectors_lba48;/* 48-bit LBA sectors */
} p2nd_ata_shm_t;

/* EEPROM per-attempt sample (raw PIO direction/data at key points) */
typedef struct {
    P2ND_U32 pre_dir;      /* PIO_DIR before read */
    P2ND_U32 pre_data;     /* PIO_DATA before read */
    P2ND_U32 post_dir;     /* PIO_DIR after read */
    P2ND_U32 post_data;    /* PIO_DATA after read */
} p2nd_eeprom_attempt_sample_t;

/* One EEPROM sequence comparison. Trace bit 0 is the first rising-edge DO
 * sample, including command/address clocks; trace_lo holds samples 0..31. */
typedef struct {
    P2ND_U32 phase;       /* P2ND_EEPROM_PHASE_*; zero = unused slot */
    P2ND_U32 test_id;     /* P2ND_EEPROM_TEST_* */
    P2ND_U32 rc;          /* signed int result, stored as u32 */
    P2ND_U32 words[4];
    P2ND_U32 pre_dir;
    P2ND_U32 pre_data;
    P2ND_U32 post_dir;
    P2ND_U32 post_data;
    P2ND_U32 delay;         /* actual DelayThread value used (ticks) */
    P2ND_U32 cs_pulse;      /* 1 = CS toggled between instructions */
    P2ND_U32 restore;       /* 1 = PIO direction/data restored after read */
    P2ND_U32 do_sample_bit; /* PIO_DATA bit mask sampled for DO (0x10=bit4, 0x08=bit3) */
    P2ND_U32 trace_count; /* 0..64 */
    P2ND_U32 trace_lo;
    P2ND_U32 trace_hi;
} p2nd_eeprom_diag_record_t;

/* Build 0033: one independent, fully captured EEPROM transaction.
 * Every sampled PIO byte is retained so the word can be decoded twice from the
 * same capture: once while sampling (primary) and again afterwards from the
 * stored bytes by separate code (secondary). */
typedef struct {
    P2ND_U32 address;
    P2ND_U32 rc;             /* 0 = data captured, -1 = aborted at dummy bit */
    P2ND_U32 cmd_bits;       /* 10 command/address/dummy samples, bit 9 = first */
    P2ND_U32 data_bits;      /* 16 data samples, bit 15 = first sampled (MSB) */
    P2ND_U32 data_raw[4];    /* the 16 sampled PIO_DATA bytes, packed 4 per word */
    P2ND_U32 word_primary;   /* decoded while sampling */
    P2ND_U32 word_secondary; /* decoded afterwards from data_raw[] */
    P2ND_U32 clocks_cmd;     /* clocks issued in the command phase */
    P2ND_U32 clocks_data;    /* clocks issued in the data phase */
    P2ND_U32 pre_data;
    P2ND_U32 post_data;
} p2nd_eeprom_raw_t;

/* Build 0033: one ordering run - four single-word reads in a given order. */
typedef struct {
    P2ND_U32 order_id;
    P2ND_U32 addr[4];
    P2ND_U32 words[4];
    P2ND_U32 rc;
} p2nd_eeprom_order_t;

/* Loopback test result */
typedef struct {
    P2ND_U32 status;           /* P2ND_LOOPBACK_* */
    P2ND_U32 tx_frames_before; /* TX frame count before test */
    P2ND_U32 rx_frames_before; /* RX frame count before test */
    P2ND_U32 tx_frames_after;  /* TX frame count after test */
    P2ND_U32 rx_frames_after;  /* RX frame count after test */
    P2ND_U32 payload_match;    /* 1 = payload byte-for-byte match */
    P2ND_U32 test_mac_hi;      /* MAC used for test (high 16 bits) */
    P2ND_U32 test_mac_lo;      /* MAC used for test (low 32 bits) */
} p2nd_loopback_t;

/* Main probe result (pushed from IOP -> EE via SIF1 DMA) */
typedef struct {
    /* Protocol */
    P2ND_U32 magic;
    P2ND_U32 version;
    P2ND_U32 module_rc; /* P2ND_PROBE_RC_OK on success */

    /* DEV9 */
    P2ND_U32 dev9_present;
    P2ND_U32 dev9_rev;
    P2ND_U32 dev9_powered;
    P2ND_U32 dev9_power;
    P2ND_U32 dev9_status;
    P2ND_U32 dev9_reg[P2ND_PROBE_DEV9_REGS];

    /* SPEED */
    P2ND_U32 spd_ok;
    P2ND_U32 spd_rev;
    P2ND_U32 spd_rev1;
    P2ND_U32 spd_rev3;
    P2ND_U32 spd_rev8;
    P2ND_U32 spd_caps;
    P2ND_U32 spd_dma_ctrl;
    P2ND_U32 spd_intr_stat;
    P2ND_U32 spd_intr_mask;
    P2ND_U32 spd_pio_dir;
    P2ND_U32 spd_pio_data;
    P2ND_U32 spd_xfr_ctrl;
    P2ND_U32 spd_if_ctrl;
    P2ND_U32 spd_pio_mode;
    P2ND_U32 spd_mwdma_mode;
    P2ND_U32 spd_udma_mode;

    /* SMAP */
    P2ND_U32 smap_ok;

    /* PHY */
    P2ND_U32 phy_count;
    P2ND_U32 phy_timeouts;
    P2ND_U32 phy_errors;
    p2nd_phy_t phy[P2ND_PROBE_MAX_PHY];
    P2ND_U32 phy_regs[P2ND_PROBE_MAX_PHY][P2ND_PROBE_PHY_REGS];
    P2ND_U32 phy_dump_count;
    P2ND_U32 phy_dump_addr[P2ND_PROBE_PHY_DUMPS];

    /* PHY addressing test: probe MDIO at addresses 0 and 1 separately */
    P2ND_U32 phy_addr_test_count;       /* number of addresses tested */
    P2ND_U32 phy_addr_test[2];          /* addresses tested */
    P2ND_U32 phy_addr_mdio_rc[2];       /* mdio_read return code per address */
    P2ND_U32 phy_addr_reg20[2];         /* PHY register 20 value per address */
    P2ND_U32 phy_addr_sta_ctrl_cmd[2];  /* raw STA_CTRL command per address */

    /* EMAC */
    P2ND_U32 emac_reg[P2ND_PROBE_EMAC_REGS];
    P2ND_U32 sta_ctrl_before;
    P2ND_U32 sta_ctrl_after;
    P2ND_U32 emac_mode0;
    P2ND_U32 emac_reset_cleared;
    P2ND_U32 emac_rx_tx_enabled;
    P2ND_U32 emac_post_reg[P2ND_PROBE_EMAC_REGS]; /* raw post-programming snapshot */

    /* FIFO */
    P2ND_U32 fifo_reg[P2ND_PROBE_FIFO_REGS];

    /* Link watch */
    P2ND_U32 watch_ran;
    P2ND_U32 watch_ms;
    P2ND_U32 watch_samples;
    P2ND_U32 watch_changes;
    P2ND_U32 watch_link_seen;
    P2ND_U32 watch_anc_seen;
    P2ND_U32 watch_count;
    p2nd_watch_t watch[P2ND_PROBE_WATCH_SAMPLES];

    /* Link watch final sample (end of window) */
    P2ND_U32 watch_final_ms;
    P2ND_U32 watch_final_bmsr;
    P2ND_U32 watch_final_anlpa;

    /* EEPROM */
    P2ND_U32 eeprom_ok;                 /* P2ND_EEPROM_* */
    P2ND_U32 eeprom_stable;
    P2ND_U32 eeprom_attempts;
    P2ND_U32 eeprom[P2ND_PROBE_EEPROM_WORDS];
    P2ND_U32 eeprom_attempt[P2ND_EEPROM_MAX_ATTEMPTS][4]; /* first 4 words of each attempt */
    p2nd_eeprom_attempt_sample_t eeprom_samples[P2ND_EEPROM_MAX_ATTEMPTS]; /* raw PIO samples per attempt */

    /* DEV9's cached words (the exact data exposed to SMAP), early and late. */
    P2ND_U32 dev9_cached_early_rc; /* signed int result, stored as u32 */
    P2ND_U32 dev9_cached_early[4];
    P2ND_U32 dev9_cached_late_rc;
    P2ND_U32 dev9_cached_late[4];
    p2nd_eeprom_diag_record_t eeprom_diag[P2ND_EEPROM_DIAG_RECORDS];

    /* Build 0033: raw capture, ordering and reproducibility (read only). */
    p2nd_eeprom_raw_t eeprom_raw[P2ND_EEPROM_RAW_ADDRS];
    p2nd_eeprom_order_t eeprom_order[P2ND_EEPROM_ORDER_RUNS];
    P2ND_U32 eeprom_raw_repeat_bits[P2ND_EEPROM_RAW_REPEATS];
    P2ND_U32 eeprom_raw_repeat_word[P2ND_EEPROM_RAW_REPEATS];
    P2ND_U32 eeprom_raw_run_count;
    P2ND_U32 eeprom_raw_repeat_count;
    P2ND_U32 eeprom_raw_repeat_matches;
    P2ND_U32 eeprom_raw_do_bit;

    /* Build 0034: complete read-only dump, three passes, capacity sweep. */
    p2nd_eeprom_dump_t eeprom_dump[P2ND_EEPROM_MAX_WORDS];
    p2nd_eeprom_cap_t eeprom_cap[P2ND_EEPROM_CAP_WIDTHS * P2ND_EEPROM_CAP_ADDRS];
    p2nd_eeprom_cap_t eeprom_beyond[P2ND_EEPROM_BEYOND];
    P2ND_U32 eeprom_beyond_count;
    P2ND_U32 eeprom_cap_count;
    P2ND_U32 eeprom_dump_count;
    P2ND_U32 eeprom_dump_failures;
    P2ND_U32 eeprom_dump_validated;
    P2ND_U32 eeprom_dump_run;

    /* Loopback test */
    p2nd_loopback_t loopback;

    /* ATA (filled by EE after probe returns) */
    P2ND_U32 ata_probe_status;
    P2ND_U32 ata_exists;
    P2ND_U32 ata_has_packet;
    P2ND_U32 ata_total_sectors;
    P2ND_U32 ata_security_status;
    P2ND_U32 ata_lba48;
    P2ND_U32 ata_total_sectors_lba48;

    /* Build 0002: set when the SMAP driver owns the EMAC. The probe then
       performs reads only, because its write sequences would undo the
       driver's MAC/MODE0/PHY state and invalidate the experiment. */
    P2ND_U32 smap_owned;
} p2nd_probe_shm_t;

typedef char p2nd_probe_shm_size_check[
    (sizeof(p2nd_probe_shm_t) <= P2ND_DMA_SIZE) ? 1 : -1];

#endif /* P2ND_PROBE_SHM_H */