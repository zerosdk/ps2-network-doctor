#ifdef BUILDING_SMAP_NETMAN
#include <errno.h>
#endif
#include <stdio.h>
#include <defs.h>
#ifdef BUILDING_SMAP_PS2IP
#include <sysclib.h>
#endif
#include <loadcore.h>
#include <thbase.h>
#ifdef BUILDING_SMAP_PS2IP
#include <thevent.h>
#include <thsemap.h>
#include <intrman.h>
#endif
#ifdef BUILDING_SMAP_PS2IP
#include <ps2ip.h>
#endif
#ifdef BUILDING_SMAP_NETMAN
#include <irx.h>
#include <netman.h>
#endif

#include "main.h"
#ifdef BUILDING_SMAP_NETMAN
#include <sifman.h>
#include "smap_diag.h"
#endif
#ifdef BUILDING_SMAP_NETMAN
#include "xfer.h"
#endif

// Last SDK 3.1.0 has INET family version "2.26.0"
// SMAP module is the same as "2.25.0"
IRX_ID("SMAP_driver", 0x2, 0x1A);

#ifdef BUILDING_SMAP_PS2IP

#define IFNAME0 's'
#define IFNAME1 'm'

typedef struct ip4_addr IPAddr;
typedef struct netif NetIF;
typedef struct SMapIF SMapIF;
typedef struct pbuf PBuf;

static struct pbuf *TxHead, *TxTail;
static void EnQTxPacket(struct pbuf *tx);

static NetIF NIF;

// From lwip/err.h and lwip/tcpip.h

#define ERR_OK   0   // No error, everything OK
#define ERR_MEM  -1  // Out of memory error.
#define ERR_CONN -6  // Not connected
#define ERR_IF   -11 // Low-level netif error

// SMapLowLevelOutput():

// This function is called by the TCP/IP stack when a low-level packet should be sent. It'll be invoked in the context of the
// tcpip-thread.

static err_t
SMapLowLevelOutput(NetIF *pNetIF, PBuf *pOutput)
{
    err_t result;
    struct pbuf *pbuf;

#if USE_GP_REGISTER
    void *OldGP;

    OldGP = SetModuleGP();
#endif

    (void)pNetIF;

    result = ERR_OK;
    if (pOutput->tot_len > pOutput->len) {
        pbuf_ref(pOutput);                                          // Increment reference count because LWIP must free the PBUF, not the driver!
        if ((pbuf = pbuf_coalesce(pOutput, PBUF_RAW)) != pOutput) { // No need to increase reference count because pbuf_coalesce() does it.
            EnQTxPacket(pbuf);
            SMAPXmit();
        } else
            result = ERR_MEM;
    } else {
        pbuf_ref(pOutput); // This will be freed later.
        EnQTxPacket(pOutput);
        SMAPXmit();
    }

#if USE_GP_REGISTER
    SetGP(OldGP);
#endif

    return result;
}

// SMapIFInit():

// Should be called at the beginning of the program to set up the network interface.

static err_t
SMapIFInit(NetIF *pNetIF)
{
#if USE_GP_REGISTER
    void *OldGP;

    OldGP = SetModuleGP();
#endif

    TxHead = NULL;
    TxTail = NULL;

    pNetIF->name[0]    = IFNAME0;
    pNetIF->name[1]    = IFNAME1;
    pNetIF->output     = &etharp_output;
    pNetIF->linkoutput = &SMapLowLevelOutput;
    pNetIF->hwaddr_len = NETIF_MAX_HWADDR_LEN;
    pNetIF->flags |= (NETIF_FLAG_ETHARP | NETIF_FLAG_BROADCAST);
    pNetIF->mtu = 1500;

    // Get MAC address.
    SMAPGetMACAddress(pNetIF->hwaddr);
    DEBUG_PRINTF("MAC address : %02x:%02x:%02x:%02x:%02x:%02x\n", pNetIF->hwaddr[0], pNetIF->hwaddr[1], pNetIF->hwaddr[2],
                 pNetIF->hwaddr[3], pNetIF->hwaddr[4], pNetIF->hwaddr[5]);

    // Enable sending and receiving of data.
    SMAPInitStart();

#if USE_GP_REGISTER
    SetGP(OldGP);
#endif

    return ERR_OK;
}

void SMapLowLevelInput(PBuf *pBuf)
{
    // When we receive data, the interrupt-handler will invoke this function, which means we are in an interrupt-context. Pass on
    // the received data to ps2ip.

    ps2ip_input(pBuf, &NIF);
}

static void EnQTxPacket(struct pbuf *tx)
{
    int OldState;

    CpuSuspendIntr(&OldState);

    if (TxHead != NULL)
        TxHead->next = tx;

    TxHead   = tx;
    tx->next = NULL;

    if (TxTail == NULL) // Queue empty
        TxTail = TxHead;

    CpuResumeIntr(OldState);
}

int SMapTxPacketNext(void **payload)
{
    int len;

    if (TxTail != NULL) {
        *payload = TxTail->payload;
        len      = TxTail->len;
    } else
        len = 0;

    return len;
}

void SMapTxPacketDeQ(void)
{
    struct pbuf *toFree;
    int OldState;

    toFree = NULL;

    CpuSuspendIntr(&OldState);
    if (TxTail != NULL) {
        toFree = TxTail;

        if (TxTail == TxHead) {
            // Last in queue.
            TxTail = NULL;
            TxHead = NULL;
        } else {
            TxTail = TxTail->next;
        }
    }
    CpuResumeIntr(OldState);

    if (toFree != NULL) {
        toFree->next = NULL;
        pbuf_free(toFree);
    }
}

static inline int SMapInit(IPAddr *IP, IPAddr *NM, IPAddr *GW, int argc, char *argv[])
{
    if (smap_init(argc, argv) != 0) {
        return 0;
    }
    DEBUG_PRINTF("SMapInit: SMap initialized\n");

    netif_add(&NIF, IP, NM, GW, &NIF, &SMapIFInit, tcpip_input);
    netif_set_default(&NIF);
    netif_set_up(&NIF);
    DEBUG_PRINTF("SMapInit: NetIF added to ps2ip\n");

    // Return 1 (true) to indicate success.

    return 1;
}

static void
PrintIP(struct ip4_addr const *pAddr)
{
    printf("%d.%d.%d.%d", (u8)pAddr->addr, (u8)(pAddr->addr >> 8), (u8)(pAddr->addr >> 16), (u8)(pAddr->addr >> 24));
}

void PS2IPLinkStateUp(void)
{
    tcpip_callback((void *)&netif_set_link_up, &NIF);
}

void PS2IPLinkStateDown(void)
{
    tcpip_callback((void *)&netif_set_link_down, &NIF);
}
#endif

#if defined(BUILDING_SMAP_NETMAN) || defined(BUILDING_SMAP_NETDEV)
/* DECLARE_EXPORT_TABLE in iop/kernel/include/irx.h places the export
   table in .text via a section(".text\n\t#") asm trick, so the extern
   declaration needs no section attribute. (The previous section("data")
   was misleading: a bare "data" name produces an orphan ELF section the
   IRX loader does not allocate; harmless here only because the actual
   definition lives in .text.) */
extern struct irx_export_table _exp_smap;
#endif

#ifdef BUILDING_SMAP_NETMAN
/* Build 0002: parse the optional EE page address passed by the EE side.
   The module is normally started with no arguments; when an address is
   present it is the EE-side p2nd_smap_shm_t page to push results into. */
static unsigned int p2nd_hex(const char *s)
{
    unsigned int v = 0;

    if (s == NULL)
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

/* SIF1, IOP -> EE. Same mechanism the hardware probe uses; the result page
   lives in this module's BSS so no IOP heap allocation is needed. */
static int p2nd_push(unsigned int ee_addr)
{
    SifDmaTransfer_t dmat;
    int id;
    int i;

    dmat.src  = (void *)P2NDSmapReport();
    dmat.dest = (void *)(ee_addr & 0x1fffffffu);
    dmat.size = (int)sizeof(p2nd_smap_shm_t);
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
#endif

#ifdef BUILDING_SMAP_MODULAR
extern struct irx_export_table _exp_smapmodu;
#endif

int _start(int argc, char *argv[])
{
#ifdef BUILDING_SMAP_PS2IP
    IPAddr IP;
    IPAddr NM;
    IPAddr GW;
    int numArgs;
    char **pArgv;
#endif
#if defined(BUILDING_SMAP_NETMAN) || defined(BUILDING_SMAP_NETDEV)
    int result;
#endif
#ifdef BUILDING_SMAP_NETMAN
    unsigned int p2nd_page;
    char *p2nd_argv[2];
#endif

#ifdef BUILDING_SMAP_NETDEV
    if (argc < 0) {
        result = smap_deinit();
        if (result == MODULE_NO_RESIDENT_END) {
#ifdef BUILDING_SMAP_MODULAR
            ReleaseLibraryEntries(&_exp_smapmodu);
#endif
            ReleaseLibraryEntries(&_exp_smap);
        }
        return result;
    }
#endif

#if defined(BUILDING_SMAP_NETMAN) || defined(BUILDING_SMAP_NETDEV)
    if (RegisterLibraryEntries(&_exp_smap) != 0) {
        DEBUG_PRINTF("module already loaded\n");
        return MODULE_NO_RESIDENT_END;
    }
#endif

#ifdef BUILDING_SMAP_MODULAR
    if (RegisterLibraryEntries(&_exp_smapmodu) != 0) {
        DEBUG_PRINTF("module already loaded\n");
        return MODULE_NO_RESIDENT_END;
    }
#endif

    DisplayBanner();

    // This code was present in SMAP, but cannot be implemented with the default IOP kernel due to MODLOAD missing these functions.
    // It may be necessary to prevent SMAP from linking with an old DEV9 module.

    /* if ((ModuleID = SearchModuleByName("dev9")) < 0) {
        sceInetPrintf("dev9 module not found\n");
        return MODULE_NO_RESIDENT_END;
    }
    if (ReferModuleStatus(ModuleID, &ModStatus) < 0) {
        sceInetPrintf("can't get dev9 module status\n");
        return MODULE_NO_RESIDENT_END;
    }

    if (ModStatus.version < 0x204) {
        sceInetPrintf("dev9 module version must be 2.4 or later\n");
        return MODULE_NO_RESIDENT_END;
    } */

    (void)argc;
    (void)argv;
#ifdef BUILDING_SMAP_NETMAN
    /* Build 0002: consume the optional EE result page address. loadcore
       passes argc negated to modules built with the current ps2sdk. */
    if (argc < 0)
        argc = -argc;

    p2nd_page = 0;
    if (argc >= 2 && argv != NULL && argv[1] != NULL) {
        p2nd_page = p2nd_hex(argv[1]);
        if (p2nd_page != 0) {
            /* Never let the address reach smap_init()'s option parser: hand
               it an empty argument list instead. */
            p2nd_argv[0] = "smap";
            p2nd_argv[1] = NULL;
            argc        = 1;
            argv        = p2nd_argv;
        }
    }
    /* smap_init() re-applies its own argc--/argv++ for the netman build, so
       passing argc=1 with our stub argv leaves it an empty option list. */

    P2NDSmapReportReset();
#endif
#ifdef BUILDING_SMAP_PS2IP
    // Parse IP args.
    DEBUG_PRINTF("argc %d\n", argc);

    if (argc >= 4) {
        DEBUG_PRINTF("%s %s %s\n", argv[1], argv[2], argv[3]);
        IP.addr = inet_addr(argv[1]);
        NM.addr = inet_addr(argv[2]);
        GW.addr = inet_addr(argv[3]);

        numArgs = argc - 4;
        pArgv   = &argv[4];
    } else {
        // Set some defaults.

        IP4_ADDR(&IP, 192, 168, 0, 80);
        IP4_ADDR(&NM, 255, 255, 255, 0);
        IP4_ADDR(&GW, 192, 168, 0, 1);

        numArgs = argc - 1;
        pArgv   = &argv[1];
    }
#endif

#if defined(BUILDING_SMAP_NETMAN) || defined(BUILDING_SMAP_NETDEV)
    if ((result = smap_init(argc, argv)) < 0) {
        DEBUG_PRINTF("smap_init -> %d\n", result);
#ifdef BUILDING_SMAP_NETMAN
        if (p2nd_page != 0) {
            P2NDSmapReport()->init_rc = result;
            P2NDSmapReport()->magic   = P2ND_SMAP_MAGIC;
            p2nd_push(p2nd_page);
        }
#endif
        ReleaseLibraryEntries(&_exp_smap);
        /* Build 0029 diagnostics: preserve the exact initialization failure
         * for SifExecModuleBuffer(start_rc) instead of collapsing it to 1. */
        return result;
    }
#ifdef BUILDING_SMAP_NETMAN
    if (p2nd_page != 0) {
        p2nd_smap_shm_t *rep = P2NDSmapReport();
        int k, up = 0;
        int arp_sent;

        /* The PHY is still auto-negotiating when smap_init() returns, so a
           sample taken now would describe a link that does not exist yet.
           Wait for the link (up to 10 s) before the first sample, otherwise
           the window measures nothing. The wait reads the driver's own cached
           link state - never MDIO, which the driver is using. */
        for (k = 0; k < 40; k++) {
            if (SmapDriverData.SmapIsInitialized && SmapDriverData.LinkStatus) {
                up = 1;
                break;
            }
            DelayThread(250000);
        }

        P2NDSmapReportSample(0);

        /* 20 s window, polled at 500 ms. A home LAN is bursty: 4 s proved
           nothing on this network (the EMAC's last-source-address register was
           still zero at the end of it, then went non-zero a few seconds
           later). 20 s costs 16 s of startup and gives the window a real
           chance to see a broadcast frame. */
        for (k = 0; k < 40; k++) {
            DelayThread(500000);
            P2NDSmapReportPollLink();
        }

        P2NDSmapReportSample(1);

        /* ARP probe. The passive window above measured what the network chose
           to say; on this segment that was nothing, which proves nothing. Now
           the driver asks a question the network must answer. Frames go out
           through the driver's own transmit path, then we wait 5 s for a reply
           and record the result. */
        arp_sent = P2NDSmapArpProbe(&SmapDriverData);

        for (k = 0; k < 10; k++) {
            DelayThread(500000);
            P2NDSmapReportPollLink();
        }

        P2NDSmapReportArpResult(arp_sent);

        rep->sample_gap_ms = 20000;
        rep->init_rc       = result;
        rep->magic         = P2ND_SMAP_MAGIC; /* page complete */

        sceInetPrintf("smap: sim=%u mac=%02x:%02x:%02x:%02x:%02x:%02x link=%d wait=%d rx_seen=%u->%u allocfail=%u rxend=%u->%u raw6C=%u->%u phyreset=%u\n",
                      rep->sim_used,
                      rep->mac[0], rep->mac[1], rep->mac[2],
                      rep->mac[3], rep->mac[4], rep->mac[5],
                      rep->link_status, up,
                      rep->rx_seen, rep->rx_seen_late,
                      rep->rx_alloc_fail,
                      rep->rxend_irqs, rep->rxend_irqs_late,
                      rep->raw_6c, rep->raw_6c_late,
                      rep->phy_resets);

        sceInetPrintf("smap: arp sent=%u rx_after=%u tx=%u pending=%u intr=0x%08x\n",
                      rep->arp_sent, rep->rx_seen_post,
                      rep->tx_packets_post, rep->tx_pending_post,
                      rep->emac_intr_post);

        if (p2nd_push(p2nd_page) != 0)
            sceInetPrintf("smap: result page push failed\n");
    }
#endif
#endif

#ifdef BUILDING_SMAP_PS2IP
    if (!SMapInit(&IP, &NM, &GW, numArgs, pArgv)) {

        // Something went wrong, return 1 to indicate failure.
        return MODULE_NO_RESIDENT_END;
    }

    printf("Initialized OK, IP: ");
    PrintIP(&IP);
    printf(", NM: ");
    PrintIP(&NM);
    printf(", GW: ");
    PrintIP(&GW);
    printf("\n");

    // Initialized ok.
#endif

    return MODULE_RESIDENT_END;
}
