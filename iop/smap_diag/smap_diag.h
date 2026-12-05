#ifndef SMAP_DIAG_H
#define SMAP_DIAG_H

/*
 * Build 0002 - SMAP MAC simulation result page.
 *
 * The SMAP driver (this module) is the only component that may describe the
 * state of an EMAC it has initialised. It therefore records what it did here,
 * at the moment it did it, and pushes the page to the EE. The EE probe module
 * runs later and is restricted to reads, so nothing downstream can overwrite
 * this verdict.
 *
 * Layout must stay identical on the IOP (mipsel, -D_IOP) and the EE (r5900).
 * Every member is a 4-byte scalar or a byte array, so the layout is the same
 * on both compilers. The page is padded to a multiple of 16 bytes for SIF1.
 */

#define P2ND_SMAP_MAGIC   0x5032534Du /* 'P2SM' */
#define P2ND_SMAP_VERSION 6

/* Build 0002 - one frame, decoded.
 *
 * The diagnostic build has no protocol stack, so every frame the driver takes
 * off the ring is dropped. Dropping it unread was the last gap in the
 * evidence: "frames arrived after we asked" is not the same as "the network
 * answered us by name". So the header of the first few frames is read before
 * the descriptor is released and kept here.
 *
 * Only 4-byte scalars and byte arrays, so the layout is identical on the IOP
 * and the EE compiler. Total 44 bytes, a multiple of 4. */
typedef struct {
    unsigned int  length;     /* bytes on the wire */
    unsigned int  ethertype;  /* frame[12..13] as a big-endian value */
    unsigned char dst[6];     /* destination hardware address */
    unsigned char src[6];     /* source hardware address */
    unsigned char arp_sha[6]; /* ARP sender hardware address */
    unsigned char arp_spa[4]; /* ARP sender protocol address */
    unsigned char arp_tha[6]; /* ARP target hardware address */
    unsigned char arp_tpa[4]; /* ARP target protocol address */
    unsigned int  arp_oper;   /* 1 request, 2 reply; 0 when not ARP */
} p2nd_capture_t;

#define P2ND_CAPTURE_MAX 4

typedef struct {
    unsigned int magic;          /* P2ND_SMAP_MAGIC when the page is complete */
    unsigned int version;        /* P2ND_SMAP_VERSION */

    int          init_rc;        /* value returned by smap_init() */
    unsigned int sim_used;       /* 1 = checksum gate bypassed by reconstruction */
    unsigned int stored_word[4]; /* EEPROM words 0..3 exactly as read */
    unsigned int effective_word0;/* word 0 actually programmed into the EMAC */
    unsigned char mac[6];        /* station address read back from ADDR_HI/LO */
    unsigned char mac_pad[2];

    int          link_status;    /* 1 up, 0 down, -1 unknown (last sample) */
    int          link_mode;      /* netman link-mode bits, 0 when unknown */
    unsigned int link_up_seen;   /* 1 if the link was up at any poll */

    /* --- The receive path, layer by layer -------------------------------
       rx_seen     : frames the driver took off the RX ring. Independent of
                     any protocol stack, so it works in this diagnostic build
                     where nothing is registered to receive packets.
       rx_alloc_fail: frames taken off the ring but dropped, no stack wanted
                     them. Non-zero here is expected and harmless.
       intr_events : times the interrupt thread found a SMAP interrupt bit set.
       rxend_irqs  : times it saw RXEND (a frame completed).
       rxdnv_irqs  : times it saw RXDNV (RX descriptor not valid / overrun).
       If rxend_irqs is 0 while the EMAC records received octets, the frame
       never reached the SMAP FIFO and the problem is below the driver. */
    unsigned int rx_seen;
    unsigned int rx_seen_late;
    unsigned int rx_alloc_fail;
    unsigned int rx_alloc_fail_late;
    unsigned int last_frame_len;

    unsigned int intr_events;
    unsigned int intr_events_late;
    unsigned int rxend_irqs;
    unsigned int rxend_irqs_late;
    unsigned int rxdnv_irqs;
    unsigned int rxdnv_irqs_late;

    unsigned int rx_packets;     /* frames handed to a protocol stack */
    unsigned int rx_packets_late;
    unsigned int tx_packets;     /* frames queued for transmission */
    unsigned int tx_packets_late;

    /* --- Register snapshots at each sample ------------------------------ */
    unsigned int fifo_cnt;       /* SMAP_R_RXFIFO_FRAME_CNT */
    unsigned int fifo_cnt_late;
    unsigned int fifo_ctrl;      /* SMAP_R_RXFIFO_CTRL */
    unsigned int fifo_ctrl_late;
    unsigned int fifo_size;      /* SMAP_R_RXFIFO_SIZE */
    unsigned int fifo_rd_ptr;    /* SMAP_R_RXFIFO_RD_PTR */
    unsigned int spd_intr_stat;  /* SPD_R_INTR_STAT */
    unsigned int spd_intr_stat_late;
    unsigned int spd_intr_mask;  /* SPD_R_INTR_MASK */
    unsigned int rxmode;         /* SMAP_R_EMAC3_RxMODE - address filters */
    unsigned int mode0;          /* SMAP_R_EMAC3_MODE0 - RX/TX enables */
    unsigned int last_sa_hi;     /* SMAP_R_EMAC3_ADDR_LAST_SA - last frame SA */
    unsigned int last_sa_lo;

    /* EMAC 0x6C is named RX_OCTETS in ps2sdk but is read by nothing there or
       in OPL, and its values are not frame-aligned. Treat as a hint only. */
    unsigned int raw_6c;
    unsigned int raw_6c_late;
    unsigned int raw_68;
    unsigned int raw_68_late;

    unsigned int rx_dropped;
    unsigned int rx_errors;
    unsigned int tx_dropped;

    /* Times the driver's own link check found the link bit clear and called
       InitPHY(). That call resets the PHY: the router LED goes out for about a
       second and the link renegotiates. Counting it lets the report attribute
       the blink instead of guessing. */
    unsigned int phy_resets;

    /* --- ARP probe: make the network answer ----------------------------
       A passive window can only report what the network chose to say. After
       the window the driver transmits a broadcast ARP request for a handful of
       likely gateway addresses; any host owning one of them must reply to our
       station address. That turns "nobody spoke" into a definite answer.
       arp_sent       : frames queued for transmission (0 = could not send)
       rx_seen_post   : frames the driver took off the ring after sending
       tx_packets_post: driver transmit counter after sending
       tx_pending_post: descriptors still queued; 0 means every frame retired
       emac_intr_post : EMAC3 interrupt status, where TX error bits latch */
    unsigned int arp_sent;
    unsigned int rx_seen_post;
    unsigned int tx_packets_post;
    unsigned int tx_pending_post;
    unsigned int emac_intr_post;

    unsigned int sample_gap_ms;  /* time between the two samples */

    /* --- Decoded frame headers (see p2nd_capture_t) --------------------- */
    unsigned int   capture_count;
    p2nd_capture_t capture[P2ND_CAPTURE_MAX];

    /* --- ARP replies addressed to us, counted on EVERY dropped frame ------
       The capture table is a four-frame sample: on run 14 the four slots were
       spent on unrelated ARP requests and broadcasts that arrived first, so a
       genuine reply left no trace there and the run looked like "no reply"
       while the network had in fact answered. This tally is counted in the
       drop path for every frame the driver takes off the ring, so a verdict
       never depends on what happened to arrive first.
       arp_reply_count : replies whose ARP target hardware address is ours
       arp_reply_seq   : which inspected frame carried the first one (0 = none)
       arp_reply_sha/spa: sender of the first reply, so it can be named */
    unsigned int  arp_reply_count;
    unsigned int  arp_reply_seq;
    unsigned char arp_reply_sha[8];  /* first 6 used */
    unsigned char arp_reply_spa[4];
    unsigned int  arp_reply_reserved[3];

    unsigned int   reserved[3];  /* keeps the page a multiple of 16 bytes */
} p2nd_smap_shm_t;

/* Implemented in smap.c, called from the module entry point. */
extern p2nd_smap_shm_t *P2NDSmapReport(void);
extern void P2NDSmapReportReset(void);
extern void P2NDSmapReportSample(int late);
extern void P2NDSmapReportPollLink(void);

/* Build 0002 - record the outcome of the ARP probe in the page.
   sent is the number of frames the hardware accepted. */
extern void P2NDSmapReportArpResult(int sent);
extern int  P2NDSmapLinkIsUp(void);

#endif /* SMAP_DIAG_H */
