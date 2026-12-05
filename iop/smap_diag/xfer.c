
#include <errno.h>
#include <stdio.h>
#include <dmacman.h>
#include <dev9.h>
#include <intrman.h>
#include <loadcore.h>
#include <modload.h>
#include <stdio.h>
#include <sysclib.h>
#include <thbase.h>
#include <thevent.h>
#include <thsemap.h>
#include <irx.h>

#include <smapregs.h>
#include <speedregs.h>

#include "main.h"

#include "xfer.h"
#include "ipstack.h"
#include "smap_diag.h"

static int SmapDmaTransfer(volatile u8 *smap_regbase, void *buffer, unsigned int size, int direction)
{
    unsigned int NumBlocks;
    int result;

    (void)smap_regbase;

    /*  Non-Sony: the original block size was (32*4 = 128) bytes.
        However, that resulted in slightly lower performance due to the IOP needing to copy more data.    */
    if ((NumBlocks = size >> 6) > 0) {
        if (SpdDmaTransfer(1, buffer, NumBlocks << 16 | 0x10, direction) >= 0) {
            result = NumBlocks << 6;
        } else
            result = 0;
    } else
        result = 0;

    return result;
}

static inline void CopyFromFIFO(volatile u8 *smap_regbase, void *buffer, unsigned int length, u16 RxBdPtr)
{
    int i, result;

    if (buffer == NULL) {
        return;
    }

    SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = RxBdPtr;

    /* SPD DMA requires a 4-byte aligned destination; fall back to PIO for unaligned buffers. */
    if (((uiptr)buffer & 3) == 0) {
        result = SmapDmaTransfer(smap_regbase, buffer, length, DMAC_TO_MEM);

        for (i = result; (unsigned int)i < length; i += 4) {
            ((u32 *)buffer)[i / 4] = SMAP_REG32(SMAP_R_RXFIFO_DATA);
        }
    } else {
        u8 *p = (u8 *)buffer;
        for (i = 0; (unsigned int)i < length; i += 4) {
            u32 v = SMAP_REG32(SMAP_R_RXFIFO_DATA);
            p[0] = (u8)v;
            p[1] = (u8)(v >> 8);
            p[2] = (u8)(v >> 16);
            p[3] = (u8)(v >> 24);
            p += 4;
        }
    }
}

static inline void CopyToFIFO(volatile u8 *smap_regbase, const void *buffer, unsigned int length)
{
    int i, result;

    if (buffer == NULL) {
        return;
    }

    /* SPD DMA requires a 4-byte aligned source, and the PIO loop below does
       word-sized loads from the buffer. If the pbuf payload is only halfword-
       aligned (which lwIP 2.2.1 can produce for some TX paths), a plain lw
       raises an IOP Address Error. Detect that and take an unaligned path. */
    if (((uiptr)buffer & 3) == 0) {
        result = SmapDmaTransfer(smap_regbase, (void *)buffer, length, DMAC_FROM_MEM);

        for (i = result; (unsigned int)i < length; i += 4) {
            SMAP_REG32(SMAP_R_TXFIFO_DATA) = ((u32 *)buffer)[i / 4];
        }
    } else {
        const u8 *p = (const u8 *)buffer;
        for (i = 0; (unsigned int)i < length; i += 4) {
            u32 v = (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
            SMAP_REG32(SMAP_R_TXFIFO_DATA) = v;
            p += 4;
        }
    }
}

/* ------------------------------------------------------------------------
 * Build 0002 - capture the header of a frame the driver is about to drop.
 *
 * This build registers no protocol stack, so every frame ends up in the drop
 * path. Reading its header before the descriptor is released is what turns
 * "frames arrived" into "this host answered us, and here is its address".
 *
 * The read uses the same CopyFromFIFO the delivered path uses, and the caller
 * still advances RD_PTR by the same rounded length, so the FIFO ends up in the
 * state the driver expects.
 * ------------------------------------------------------------------------ */

#define P2ND_CAPTURE_BYTES 64

static void P2NDCaptureFrame(struct SmapDriverData *SmapDrivPrivData, u16 pointer, u16 length)
{
    p2nd_smap_shm_t *rep;
    p2nd_capture_t tmp;
    unsigned char buf[P2ND_CAPTURE_BYTES];
    unsigned int want;
    int i;

    rep = P2NDSmapReport();

    /* Read whole words, never past the frame: this is exactly the span the
       caller will release. */
    want = ((unsigned int)length + 3) & ~3u;
    if (want > P2ND_CAPTURE_BYTES)
        want = P2ND_CAPTURE_BYTES;

    CopyFromFIFO(SmapDrivPrivData->smap_regbase, buf, want, pointer);

    memset(&tmp, 0, sizeof(tmp));
    tmp.length = length;

    if (want >= 14) {
        for (i = 0; i < 6; i++) {
            tmp.dst[i] = buf[i];
            tmp.src[i] = buf[6 + i];
        }
        tmp.ethertype = ((unsigned int)buf[12] << 8) | (unsigned int)buf[13];
    }

    if (tmp.ethertype == 0x0806 && want >= 42) {
        tmp.arp_oper = ((unsigned int)buf[20] << 8) | (unsigned int)buf[21];
        for (i = 0; i < 6; i++) {
            tmp.arp_sha[i] = buf[22 + i];
            tmp.arp_tha[i] = buf[32 + i];
        }
        for (i = 0; i < 4; i++) {
            tmp.arp_spa[i] = buf[28 + i];
            tmp.arp_tpa[i] = buf[38 + i];
        }

        /* Counted for EVERY frame, not just the four the table can hold: a
           reply that arrives fifth is still a reply, and a verdict must not
           depend on which frame happened to arrive first. */
        if (tmp.arp_oper == 2u) {
            int ours = 1;
            for (i = 0; i < 6; i++)
                if (tmp.arp_tha[i] != rep->mac[i])
                    ours = 0;
            if (ours) {
                if (rep->arp_reply_count == 0u) {
                    rep->arp_reply_seq = rep->capture_count;
                    for (i = 0; i < 6; i++)
                        rep->arp_reply_sha[i] = tmp.arp_sha[i];
                    rep->arp_reply_sha[6] = 0;
                    rep->arp_reply_sha[7] = 0;
                    for (i = 0; i < 4; i++)
                        rep->arp_reply_spa[i] = tmp.arp_spa[i];
                }
                rep->arp_reply_count++;
            }
        }
    }

    if (rep->capture_count < P2ND_CAPTURE_MAX) {
        rep->capture[rep->capture_count] = tmp;
        rep->capture_count++;
    }
}

int HandleRxIntr(struct SmapDriverData *SmapDrivPrivData)
{
    USE_SMAP_RX_BD;
    int NumPacketsReceived, i;
    volatile smap_bd_t *PktBdPtr;
    // cppcheck-suppress constVariablePointer
    volatile u8 *smap_regbase;
    u16 ctrl_stat, length, pointer, LengthRounded;

    smap_regbase = SmapDrivPrivData->smap_regbase;

    NumPacketsReceived = 0;

    /*  Non-Sony: Workaround for the hardware BUG whereby the Rx FIFO of the MAL becomes unresponsive or loses frames when under load.
        Check that there are frames to process, before accessing the BD registers. */
    while (SMAP_REG8(SMAP_R_RXFIFO_FRAME_CNT) > 0) {
        PktBdPtr  = &rx_bd[SmapDrivPrivData->RxBDIndex % SMAP_BD_MAX_ENTRY];
        ctrl_stat = PktBdPtr->ctrl_stat;
        if (!(ctrl_stat & SMAP_BD_RX_EMPTY)) {
            length        = PktBdPtr->length;
            LengthRounded = (length + 3) & ~3;
            pointer       = PktBdPtr->pointer;

            /* Build 0002: count the frame the moment it is taken off the RX
               ring. This happens before any protocol stack is consulted, so
               it is valid in this build even though nothing registers a stack
               to receive the packets. */
            SmapDrivPrivData->P2NDRxSeen++;
            SmapDrivPrivData->P2NDLastFrameLen = length;

            if (ctrl_stat & (SMAP_BD_RX_INRANGE | SMAP_BD_RX_OUTRANGE | SMAP_BD_RX_FRMTOOLONG | SMAP_BD_RX_BADFCS | SMAP_BD_RX_ALIGNERR | SMAP_BD_RX_SHORTEVNT | SMAP_BD_RX_RUNTFRM | SMAP_BD_RX_OVERRUN)) {
                for (i = 0; i < 16; i++)
                    if ((ctrl_stat >> i) & 1) {
                        SmapDrivPrivData->RuntimeStats.RxErrorCount++;
#ifdef BUILDING_SMAP_NETDEV
                        SmapDrivPrivData->RuntimeStats_NetDev.m_RxErrorVarious[i] += 1;
#endif
                    }

                SmapDrivPrivData->RuntimeStats.RxDroppedFrameCount++;
#ifdef BUILDING_SMAP_NETDEV
                SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Errors += 1;
#endif

                if (ctrl_stat & SMAP_BD_RX_OVERRUN) {
                    SmapDrivPrivData->RuntimeStats.RxFrameOverrunCount++;
#ifdef BUILDING_SMAP_NETDEV
                    SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Over_Er += 1;
#endif
                }
                if (ctrl_stat & (SMAP_BD_RX_INRANGE | SMAP_BD_RX_OUTRANGE | SMAP_BD_RX_FRMTOOLONG | SMAP_BD_RX_SHORTEVNT | SMAP_BD_RX_RUNTFRM)) {
                    SmapDrivPrivData->RuntimeStats.RxFrameBadLengthCount++;
#ifdef BUILDING_SMAP_NETDEV
                    SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Length_Er += 1;
#endif
                }
                if (ctrl_stat & SMAP_BD_RX_BADFCS) {
                    SmapDrivPrivData->RuntimeStats.RxFrameBadFCSCount++;
#ifdef BUILDING_SMAP_NETDEV
                    SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Crc_Er += 1;
#endif
                }
                if (ctrl_stat & SMAP_BD_RX_ALIGNERR) {
                    SmapDrivPrivData->RuntimeStats.RxFrameBadAlignmentCount++;
#ifdef BUILDING_SMAP_NETDEV
                    SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Frame_Er += 1;
#endif
                }

                // Original did this whenever a frame is dropped.
                SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = pointer + LengthRounded;
            } else {
                void *pbuf, *payload;

                if ((pbuf = SMapCommonStackAllocRxPacket(SmapDrivPrivData, LengthRounded, &payload)) != NULL) {
                    CopyFromFIFO(SmapDrivPrivData->smap_regbase, payload, length, pointer);
#ifdef BUILDING_SMAP_NETDEV
                    SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Packets += 1;
                    SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Bytes += length;
                    if ((*((u8 *)payload) & 1) != 0) {
                        SmapDrivPrivData->RuntimeStats_NetDev.m_Multicast += 1;
                        if (*(u32 *)payload == (u32)-1 && *((u16 *)payload + 2) == 0xFFFF) {
                            SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Broadcast_Packets += 1;
                            SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Broadcast_Bytes += length;
                        } else {
                            SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Multicast_Packets += 1;
                            SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Multicast_Bytes += length;
                        }
                    }
#endif
                    SMapStackEnQRxPacket(SmapDrivPrivData, pbuf, length);
                    /* Build 0002: cumulative counter, independent of the
                       8-bit FIFO occupancy register the probe used to read. */
                    SmapDrivPrivData->P2NDRxPackets++;
                    NumPacketsReceived++;
                } else {
                    SmapDrivPrivData->RuntimeStats.RxAllocFail++;
                    SmapDrivPrivData->P2NDRxAllocFail++;
#ifdef BUILDING_SMAP_NETDEV
                    SmapDrivPrivData->RuntimeStats_NetDev.m_Rx_Dropped += 1;
#endif
                    /* Build 0002: nothing registers a stack in this build, so
                       every frame dies here. Read its header first. */
                    P2NDCaptureFrame(SmapDrivPrivData, pointer, length);
                    // Original did this whenever a frame is dropped.
                    SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = pointer + LengthRounded;
                }
            }

            SMAP_REG8(SMAP_R_RXFIFO_FRAME_DEC) = 0;
            PktBdPtr->ctrl_stat                = SMAP_BD_RX_EMPTY;
            SmapDrivPrivData->RxBDIndex++;
        } else
            break;
    }

#ifdef BUILDING_SMAP_NETDEV
    if (NumPacketsReceived) {
        SetEventFlag(SmapDrivPrivData->m_devops.evfid, sceInetDevEFP_Recv);
    }
#endif

    return NumPacketsReceived;
}

int HandleTxReqs(struct SmapDriverData *SmapDrivPrivData)
{
    int result;
    void *data;
    void *pbuf;
    USE_SMAP_TX_BD;
    volatile smap_bd_t *BD_ptr;
    u16 BD_data_ptr;
    unsigned int SizeRounded;
    volatile u8 *smap_regbase;

    result       = 0;
    smap_regbase = SmapDrivPrivData->smap_regbase;
    while (1) {
        int length;

        data = NULL;
        if ((length = SMAPCommonTxPacketNext(SmapDrivPrivData, &data, &pbuf)) < 1) {
            return result;
        }
        SmapDrivPrivData->packetToSend = pbuf;

        if (SmapDrivPrivData->NumPacketsInTx >= SMAP_BD_MAX_ENTRY) {
            return result; // Queue full
        }
        SizeRounded = (length + 3) & ~3;

        if (SmapDrivPrivData->TxBufferSpaceAvailable < SizeRounded) {
            return result; // Out of FIFO space
        }

#ifdef BUILDING_SMAP_NETDEV
        if ((*((u8 *)data) & 1) != 0) {
            if (*(u32 *)data == (u32)-1 && *((u16 *)data + 2) == 0xFFFF) {
                SmapDrivPrivData->RuntimeStats_NetDev.m_Tx_Broadcast_Packets += 1;
                SmapDrivPrivData->RuntimeStats_NetDev.m_Tx_Broadcast_Bytes += length;
            } else {
                SmapDrivPrivData->RuntimeStats_NetDev.m_Tx_Multicast_Packets += 1;
                SmapDrivPrivData->RuntimeStats_NetDev.m_Tx_Multicast_Bytes += length;
            }
        }
#endif

        BD_data_ptr = SMAP_REG16(SMAP_R_TXFIFO_WR_PTR) + SMAP_TX_BASE;
        BD_ptr      = &tx_bd[SmapDrivPrivData->TxBDIndex % SMAP_BD_MAX_ENTRY];

        CopyToFIFO(smap_regbase, data, length);

        result++;
        BD_ptr->length                     = length;
        BD_ptr->pointer                    = BD_data_ptr;
        SMAP_REG8(SMAP_R_TXFIFO_FRAME_INC) = 0;
        BD_ptr->ctrl_stat                  = SMAP_BD_TX_READY | SMAP_BD_TX_GENFCS | SMAP_BD_TX_GENPAD;
        SmapDrivPrivData->TxBDIndex++;
        SmapDrivPrivData->NumPacketsInTx++;
        SmapDrivPrivData->TxBufferSpaceAvailable -= SizeRounded;
        SmapDrivPrivData->P2NDTxPackets++;

#ifdef BUILDING_SMAP_NETDEV
        SmapDrivPrivData->RuntimeStats_NetDev.m_Tx_Bytes += length;
        SmapDrivPrivData->RuntimeStats_NetDev.m_Tx_Packets += 1;
#endif

        SmapDrivPrivData->packetToSend = NULL;
        SMAPCommonTxPacketDeQ(SmapDrivPrivData, &data, &pbuf);
    }
}

/* ------------------------------------------------------------------------
 * Build 0002 - ARP probe.
 *
 * The passive window can only report what the network chose to say. On a
 * quiet segment that is "nothing", which proves nothing. So after the window
 * the driver asks a question that the network is obliged to answer: a
 * broadcast ARP request for the gateway.
 *
 * "Who has 192.168.1.1? Tell 00:04:1F:71:9B:41" is addressed to every station
 * on the segment, and the one that owns that address must reply, addressed
 * specifically to our station address. If the reply arrives, the whole chain
 * is proven end to end: transmit, our station address being accepted, the
 * wire in both directions, and the receive path.
 *
 * The frame goes out through the driver's own transmit path - the same FIFO
 * copy, the same descriptor, the same counters - so the driver's interrupt
 * handler retires it exactly like a stack packet. Nothing is written to the
 * EEPROM and no driver state is altered.
 *
 * The source address field is left at 0.0.0.0: that is the standard way to
 * probe before an address is assigned, and hosts answer it normally.
 * ------------------------------------------------------------------------ */

static unsigned int P2NDArpTargets[] = {
    (192u << 24) | (168u << 16) | (0u << 8) | 1u,
    (192u << 24) | (168u << 16) | (0u << 8) | 254u,
    (192u << 24) | (168u << 16) | (1u << 8) | 1u,
    (192u << 24) | (168u << 16) | (1u << 8) | 254u,
    (192u << 24) | (168u << 16) | (2u << 8) | 1u,
    (192u << 24) | (168u << 16) | (10u << 8) | 1u,
    (192u << 24) | (168u << 16) | (100u << 8) | 1u,
    (10u << 24) | (0u << 16) | (0u << 8) | 1u,
    (10u << 24) | (0u << 16) | (1u << 8) | 1u,
    (172u << 24) | (16u << 16) | (0u << 8) | 1u,
};

#define P2ND_ARP_TARGET_COUNT (sizeof(P2NDArpTargets) / sizeof(P2NDArpTargets[0]))

/* Queue one raw Ethernet frame for transmission. Returns 0 when the frame was
   handed to the hardware, negative when it was refused (no link, no room). */
int P2NDSendRawFrame(struct SmapDriverData *SmapDrivPrivData, const void *frame, unsigned int length)
{
    USE_SMAP_TX_BD;
    USE_SMAP_EMAC3_REGS;
    volatile smap_bd_t *BD_ptr;
    u16 BD_data_ptr;
    unsigned int SizeRounded;
    volatile u8 *smap_regbase;

    if (SmapDrivPrivData == NULL || frame == NULL)
        return -1;
    if (length < 14 || length > 1514)
        return -2;
    if (!SmapDrivPrivData->LinkStatus)
        return -3;

    smap_regbase = SmapDrivPrivData->smap_regbase;

    if (SmapDrivPrivData->NumPacketsInTx >= SMAP_BD_MAX_ENTRY)
        return -4;

    SizeRounded = (length + 3) & ~3;
    if (SmapDrivPrivData->TxBufferSpaceAvailable < SizeRounded)
        return -5;

    /* The write pointer has to be read before the FIFO copy moves it. */
    BD_data_ptr = SMAP_REG16(SMAP_R_TXFIFO_WR_PTR) + SMAP_TX_BASE;
    BD_ptr      = &tx_bd[SmapDrivPrivData->TxBDIndex % SMAP_BD_MAX_ENTRY];

    CopyToFIFO(smap_regbase, frame, length);

    BD_ptr->length                     = (u16)length;
    BD_ptr->pointer                    = BD_data_ptr;
    SMAP_REG8(SMAP_R_TXFIFO_FRAME_INC) = 0;
    BD_ptr->ctrl_stat                  = SMAP_BD_TX_READY | SMAP_BD_TX_GENFCS | SMAP_BD_TX_GENPAD;
    SmapDrivPrivData->TxBDIndex++;
    SmapDrivPrivData->NumPacketsInTx++;
    SmapDrivPrivData->TxBufferSpaceAvailable -= SizeRounded;
    SmapDrivPrivData->P2NDTxPackets++;

    /* Same kick the driver uses: tell transmit channel 0 there is work, and
       enable TXDNV so the completion interrupt retires the descriptor. */
    SMAP_EMAC3_SET32(SMAP_R_EMAC3_TxMODE0, SMAP_E3_TX_GNP_0);
    SpdIntrEnable(SMAP_INTR_TXDNV);

    return 0;
}

/* Send one broadcast ARP request per target address, 200 ms apart, and return
   the number of frames the hardware accepted. */
int P2NDSmapArpProbe(struct SmapDriverData *SmapDrivPrivData)
{
    USE_SMAP_EMAC3_REGS;
    unsigned char frame[64];
    unsigned int mac_hi, mac_lo;
    unsigned int i;
    int sent;

    if (SmapDrivPrivData == NULL || !SmapDrivPrivData->LinkStatus)
        return 0;

    mac_hi = SMAP_EMAC3_GET32(SMAP_R_EMAC3_ADDR_HI);
    mac_lo = SMAP_EMAC3_GET32(SMAP_R_EMAC3_ADDR_LO);

    sent = 0;

    for (i = 0; i < P2ND_ARP_TARGET_COUNT; i++) {
        unsigned int target;

        target = P2NDArpTargets[i];

        memset(frame, 0, sizeof(frame));

        /* Ethernet header */
        frame[0]  = 0xFF;
        frame[1]  = 0xFF;
        frame[2]  = 0xFF;
        frame[3]  = 0xFF;
        frame[4]  = 0xFF;
        frame[5]  = 0xFF;
        frame[6]  = (unsigned char)(mac_hi >> 8);
        frame[7]  = (unsigned char)mac_hi;
        frame[8]  = (unsigned char)(mac_lo >> 24);
        frame[9]  = (unsigned char)(mac_lo >> 16);
        frame[10] = (unsigned char)(mac_lo >> 8);
        frame[11] = (unsigned char)mac_lo;
        frame[12] = 0x08; /* EtherType 0x0806 = ARP */
        frame[13] = 0x06;

        /* ARP payload: Ethernet/IPv4, request */
        frame[14] = 0x00;
        frame[15] = 0x01; /* hardware type: Ethernet */
        frame[16] = 0x08;
        frame[17] = 0x00; /* protocol type: IPv4 */
        frame[18] = 6;    /* hardware address length */
        frame[19] = 4;    /* protocol address length */
        frame[20] = 0x00;
        frame[21] = 0x01; /* operation: request */

        /* sender hardware address */
        frame[22] = frame[6];
        frame[23] = frame[7];
        frame[24] = frame[8];
        frame[25] = frame[9];
        frame[26] = frame[10];
        frame[27] = frame[11];
        /* sender protocol address stays 0.0.0.0 */
        /* target hardware address stays 00:00:00:00:00:00 */
        frame[38] = (unsigned char)(target >> 24);
        frame[39] = (unsigned char)(target >> 16);
        frame[40] = (unsigned char)(target >> 8);
        frame[41] = (unsigned char)target;

        if (P2NDSendRawFrame(SmapDrivPrivData, frame, 42) == 0)
            sent++;

        DelayThread(200000);
    }

    return sent;
}
