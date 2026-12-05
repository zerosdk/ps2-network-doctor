/*
 * p2nd_facts.h - the single snapshot the later stages are allowed to read.
 *
 * Check collects a lot: register dumps, FIFO counters, raw EEPROM streams,
 * pass-by-pass tables, interference statistics. None of that belongs in a
 * verdict. Inspect, Diagnose and Fix read THIS struct and nothing else, so a
 * stage can never accidentally depend on evidence that was only meant to make
 * a report readable.
 *
 * The full evidence stays where it already is (probe page, eeprom_dump page,
 * ee_write page, smap page, ata summary) and the report keeps rendering it.
 * This struct does not copy it.
 *
 * Rule for Fix: this is a SNAPSHOT taken by Check, not a live view of the
 * hardware. Fix must re-read the EEPROM and re-derive its plan, and refuse if
 * the chip no longer matches what is recorded here.
 */

#ifndef P2ND_FACTS_H
#define P2ND_FACTS_H

#define P2ND_FACTS_MAGIC 0x46435431u /* 'FCT1' */

/* w0_action values (mirror of p2nd_ee_write_result_t) */
#define P2ND_FACT_W0_NONE      0u
#define P2ND_FACT_W0_WRITTEN   1u
#define P2ND_FACT_W0_ALREADY   2u
#define P2ND_FACT_W0_UNVERIFIED 3u
#define P2ND_FACT_W0_REFUSED   4u

typedef struct {
    unsigned int magic;              /* P2ND_FACTS_MAGIC when Check completed */
    unsigned int build_id;           /* build that produced this snapshot    */
    char         timestamp[24];      /* P2ND_BUILD_TIMESTAMP                 */

    /* --- Adapter identity and the checksum constraint ------------------- */
    unsigned int adapter_present;    /* dev9 + speed + smap answered         */
    unsigned int w[4];               /* stored words 0..3 as read            */
    unsigned int w0_derived;         /* (w3 - w1 - w2) & 0xFFFF              */
    unsigned int checksum_ok;        /* sum(w0..w2) == w3                    */
    unsigned char mac[6];            /* station address the words produce    */
    unsigned char mac_pad[2];

    /* --- How much the read can be trusted ------------------------------- */
    unsigned int p3_pass_count;      /* 0..3 independent passes completed    */
    unsigned int p3_agree;           /* 1 = every pass agreed address by addr*/
    unsigned int p3_first_diff_word; /* 0xFFFFFFFF when none                 */
    unsigned int dump_validated;     /* the suite's own gate                 */
    unsigned int image_nonblank;     /* at least one word is not FFFF        */
    unsigned char image_sha256[32];  /* SHA-256 of the 128-byte image        */

    /* --- What this artifact did to the chip ----------------------------- */
    unsigned int write_capable;      /* 1 = this build contains a write path */
    unsigned int gate_reason;        /* why a write was not attempted        */
    unsigned int w0_action;          /* P2ND_FACT_W0_*                       */
    unsigned int writes;             /* program cycles issued                */
    unsigned int ewen;               /* EWEN issued                          */
    unsigned int ewds;               /* EWDS issued                          */
    unsigned int neighbours_ok;      /* 1 intact, 0 changed, 2 n/a, 3 unread */

    /* --- What the stock driver made of it ------------------------------- */
    int          smap_init_rc;       /* smap_init() return value             */
    unsigned char smap_mac[6];       /* address read back from the EMAC      */
    unsigned char smap_pad[2];
    unsigned int link_up;            /* link was up at any sample            */
    unsigned int link_mode;          /* netman link-mode bits                */
    unsigned int arp_confirmed;      /* 1 = a reply was addressed to us      */
    unsigned int arp_replies;        /* how many were counted, 0 = none      */
    unsigned char arp_peer_mac[6];   /* who answered                         */
    unsigned char arp_peer_ip[4];

    /* --- Mass storage (summary only; no verdict depends on it) ---------- */
    unsigned int hdd_present;
    unsigned int hdd_sectors;
    unsigned int hdd_formatted;
} p2nd_facts_t;

extern p2nd_facts_t p2nd_facts;

/* Fills p2nd_facts from the results Check already collected. Called once at
   the end of the pipeline. Does no I/O and touches no hardware. */
void p2nd_facts_fill(void);

/* Renders the summary from p2nd_facts. The report and the Inspect card both
   call this, so the screen and the file cannot disagree. */
unsigned int p2nd_facts_append(char *buf, unsigned int cap, unsigned int len);

/* Prints the same lines to the Wire View terminal panel. */
void p2nd_facts_show(void);

#endif /* P2ND_FACTS_H */
