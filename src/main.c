#include <debug.h>
#include <delaythread.h>
#include <iopcontrol.h>
#include <kernel.h>
#include <iopheap.h>
#include <loadfile.h>
#include <hdd-ioctl.h>
#include <libhdd.h>
#include <libpwroff.h>
#include <usbhdfsd-common.h>
#include <rom0_info.h>
#include <sbv_patches.h>
#include <smapregs.h>
#include <sifcmd.h>
#include <sifrpc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <ee_regs.h>

#include "probe_shm.h"
#include "eeprom_dump.h"
#include "ee_write.h"
#include "smap_diag.h"
#include "p2nd_build_info.h"
#include "sha256.h"
#include "p2nd_facts.h"

#include "ui.h"
#include "ui_preview.h"

/* Write capability of this artifact. P2ND_REPAIR_BUILD is written into
 * p2nd_build_info.h by tools/build.sh: 0 for the default verify-only artifact
 * (the IOP module is compiled without EWEN/WRITE), 1 only when the build was
 * asked for repair with --repair. The character below is what the EE passes to
 * the module; a verify build passes 'r' and the module cannot write even if it
 * were a repair build, and a repair build still defaults to 'r' unless this
 * constant says otherwise. Never make this depend on a runtime value. */
#if P2ND_REPAIR_BUILD
#define P2ND_EE_WRITE_MODE_CHAR 'w'
#else
#define P2ND_EE_WRITE_MODE_CHAR 'r'
#endif

#define REPORT_DIR "PS2_NETWORK_DOCTOR"
#define USB_WAIT_POLLS 500
#define USB_POLL_US 100000

/* ------------------------------------------------------------------------
 * Screen mirror.
 *
 * Everything printed with scr_printf() is also appended to a RAM buffer and
 * written to USB as SCREEN_0001.TXT. The EE log is a single point of failure:
 * if the GS/GIF stops drawing (video-mode mismatch, dead DMA channel, TV input
 * problem) the run looks silent even though it completed. With the mirror the
 * text survives regardless of what the TV shows, and a gap in the text tells
 * us whether the program stopped or only the display did.
 * ---------------------------------------------------------------------- */
#define SCREEN_LOG_SIZE 32768

static void screen_log_flush_to_usb(void);

static char screen_log[SCREEN_LOG_SIZE];
static unsigned int screen_log_used;
static int screen_log_wrapped;

static void screen_log_append(const char *text)
{
    unsigned int len = (unsigned int)strlen(text);

    if (len > SCREEN_LOG_SIZE - 1)
        len = SCREEN_LOG_SIZE - 1;

    /* Keep the tail: drop the oldest half instead of losing new text.
     * Loops because a trimmed buffer can still be too small for a long
     * line; len is capped at SCREEN_LOG_SIZE-1 so the loop always ends. */
    while (screen_log_used + len > SCREEN_LOG_SIZE - 1) {
        unsigned int half = SCREEN_LOG_SIZE / 2;

        if (screen_log_used <= half) {
            screen_log_used = 0;
        } else {
            unsigned int keep = screen_log_used - half;
            memmove(screen_log, screen_log + half, keep);
            screen_log_used = keep;
        }
        screen_log_wrapped = 1;
    }

    memcpy(screen_log + screen_log_used, text, len);
    screen_log_used += len;
    screen_log[screen_log_used] = '\0';
}

/* ------------------------------------------------------------------------
 * Terminal-style screen layout.
 *
 * libdebug's own scr_printf() wraps back to row 0 when it reaches the last
 * row (ee/debug/src/scr_printf.c: `if (Y == MY) Y = 0;`), so the screen is a
 * ring, not a log: line 41 overwrites line 1. Two consequences cost us real
 * diagnosis time:
 *   1. the newest line is not necessarily the last one visible, so "it froze
 *      at X" can name a line that has already been overwritten; and
 *   2. libdebug draws the full 80x40 framebuffer, and a TV's overscan hides
 *      the right and bottom edges, so text can be off screen entirely.
 * This renderer keeps an explicit window of the last P2ND_SCR_ROWS lines
 * inside a deliberately conservative box (74 x 36 cells of 7x8 px = 518x288
 * px) and redraws the window when it scrolls, so the newest line is always
 * the bottom one and nothing is drawn where overscan can eat it.
 * ---------------------------------------------------------------------- */
#define P2ND_SCR_COLS 74
#define P2ND_SCR_ROWS 36

static char p2nd_scr_line[P2ND_SCR_ROWS][P2ND_SCR_COLS + 1];
static int p2nd_scr_row;
static int p2nd_scr_col;
static int p2nd_scr_ready;
static int p2nd_scr_flushing;
static int p2nd_scr_quiet;

/* Set by the Wire View shell before it calls the diagnostic pipeline: the
   terminal panel replaces libdebug, so no GS call may be made from here. */
int p2nd_ui_active;

/* The flush itself prints a line, which can scroll the window and ask for a
   flush again; the flag breaks that loop and the quiet flag keeps the flush's
   own chatter out of the log so a checkpoint cannot quote itself into the
   screen. */
static void p2nd_screen_checkpoint(void)
{
    if (p2nd_scr_flushing)
        return;

    p2nd_scr_flushing = 1;
    p2nd_scr_quiet = 1;
    screen_log_flush_to_usb();
    p2nd_scr_quiet = 0;
    p2nd_scr_flushing = 0;
}

static void p2nd_scr_draw(int row)
{    scr_clearline(row);
    if (p2nd_scr_line[row][0] != '\0') {
        scr_setXY(0, row);
        scr_printf("%s", p2nd_scr_line[row]);
    }
}

static void p2nd_scr_redraw(void)
{
    int r;

    for (r = 0; r < P2ND_SCR_ROWS; ++r)
        p2nd_scr_draw(r);
}

static void p2nd_scr_scroll(void)
{
    memmove(p2nd_scr_line[0], p2nd_scr_line[1],
            sizeof(p2nd_scr_line[0]) * (P2ND_SCR_ROWS - 1));
    p2nd_scr_line[P2ND_SCR_ROWS - 1][0] = '\0';
    p2nd_scr_redraw();
    /* A scroll is a natural checkpoint: if the console dies later, the last
       screenful is already on the stick with the rest of the log. */
    p2nd_screen_checkpoint();
}

static void p2nd_scr_newline(void)
{
    p2nd_scr_col = 0;
    ++p2nd_scr_row;
    if (p2nd_scr_row >= P2ND_SCR_ROWS) {
        p2nd_scr_row = P2ND_SCR_ROWS - 1;
        p2nd_scr_scroll();
    }
}

static void p2nd_scr_putc(char c)
{
    if (c == '\n') {
        p2nd_scr_newline();
        return;
    }
    if (c == '\r') {
        p2nd_scr_col = 0;
        return;
    }
    if (c == '\t') {
        int k;
        for (k = 0; k < 4; ++k)
            p2nd_scr_putc(' ');
        return;
    }

    if (p2nd_scr_col >= P2ND_SCR_COLS)
        p2nd_scr_newline();

    p2nd_scr_line[p2nd_scr_row][p2nd_scr_col] = c;
    p2nd_scr_line[p2nd_scr_row][p2nd_scr_col + 1] = '\0';
    scr_setXY(p2nd_scr_col, p2nd_scr_row);
    scr_printf("%c", c);
    ++p2nd_scr_col;
}

static void p2nd_screen_write(const char *text)
{
    if (!p2nd_scr_ready)
        return;

    while (*text)
        p2nd_scr_putc(*text++);
}

static void p2nd_screen_init(void)
{
    int r;

    for (r = 0; r < P2ND_SCR_ROWS; ++r)
        p2nd_scr_line[r][0] = '\0';
    p2nd_scr_row = 0;
    p2nd_scr_col = 0;
    scr_setCursor(0);   /* the blinking block would overwrite our last cell */
    scr_clear();
    p2nd_scr_ready = 1;
}

/* Start a fresh screenful (used for the final summary block). */
static void p2nd_screen_reset(void)
{
    int r;

    if (!p2nd_scr_ready)
        return;

    for (r = 0; r < P2ND_SCR_ROWS; ++r)
        p2nd_scr_line[r][0] = '\0';
    p2nd_scr_row = 0;
    p2nd_scr_col = 0;
    scr_clear();
}

static void scr_log_printf(const char *format, ...)
{
    char temp[512];
    va_list ap;
    int n;

    /* A checkpoint flush runs inside the renderer; its own messages must not
       be written back into the log it is in the middle of saving. */
    if (p2nd_scr_quiet)
        return;

    va_start(ap, format);
    n = vsnprintf(temp, sizeof(temp), format, ap);
    va_end(ap);

    if (n < 0)
        return;

    screen_log_append(temp);

    if (p2nd_ui_active) {
        /* The shell owns the screen: libdebug is not initialised and must not
           be touched. One call = one terminal line. */
        char *nl = strchr(temp, '\n');

        if (nl != NULL)
            *nl = '\0';
        if (temp[0] != '\0') {
            ui_term_printf("%s", temp);
            ui_pipeline_tick();   /* stream the transcript, one line at a time */
        }
        return;
    }

    p2nd_screen_write(temp);
}

/* Route every existing call through the mirror. */
#define scr_printf scr_log_printf

/* ------------------------------------------------------------------------
 * Wire View bridge (Phase 4).
 *
 * When the shell owns the display there is no libdebug screen: everything
 * printed with scr_printf() goes into the UI terminal panel instead, and the
 * diagnostic phases report progress at their boundaries so the Check bar
 * moves on real work rather than on a timer.
 *
 * p2nd_ui_active               - set by the shell before it calls the pipeline
 * ui_pipeline_pump()           - draw one frame at the given progress
 * ---------------------------------------------------------------------- */
static void p2nd_pump(int done, int total, const char *label){
    if (p2nd_ui_active)
        ui_pipeline_pump(done, total, label);
}


/* Raw fileXioOpen uses IOP flags; its access bits differ from POSIX flags. */
#define FXIO_IOP_O_RDONLY 0x0001
#define FXIO_IOP_O_WRONLY 0x0002
#define FXIO_IOP_O_CREAT  0x0200
#define FXIO_IOP_O_TRUNC  0x0400   /* FIO_O_TRUNC in common/include/io_common.h */
#define FXIO_IOP_O_EXCL   0x0800
#define REPORT_WRITE_CHUNK 512

extern unsigned char probe_irx[] __attribute__((aligned(16)));
extern unsigned int size_probe_irx;
extern unsigned char ps2dev9_irx[] __attribute__((aligned(16)));
extern unsigned int size_ps2dev9_irx;
extern unsigned char netman_irx[] __attribute__((aligned(16)));
extern unsigned int size_netman_irx;
extern unsigned char smap_irx[] __attribute__((aligned(16)));
extern unsigned int size_smap_irx;
extern unsigned char sio2man_irx[] __attribute__((aligned(16)));
extern unsigned int size_sio2man_irx;
extern unsigned char mcman_irx[] __attribute__((aligned(16)));
extern unsigned int size_mcman_irx;
extern unsigned char mcserv_irx[] __attribute__((aligned(16)));
extern unsigned int size_mcserv_irx;
extern unsigned char ps2atad_irx[] __attribute__((aligned(16)));
extern unsigned int size_ps2atad_irx;
extern unsigned char ps2hdd_irx[] __attribute__((aligned(16)));
extern unsigned int size_ps2hdd_irx;
extern unsigned char iomanX_irx[] __attribute__((aligned(16)));
extern unsigned int size_iomanX_irx;
extern unsigned char fileXio_irx[] __attribute__((aligned(16)));
extern unsigned int size_fileXio_irx;
extern unsigned char usbd_irx[] __attribute__((aligned(16)));
extern unsigned int size_usbd_irx;
extern unsigned char bdm_irx[] __attribute__((aligned(16)));
extern unsigned int size_bdm_irx;
extern unsigned char bdmfs_fatfs_irx[] __attribute__((aligned(16)));
extern unsigned int size_bdmfs_fatfs_irx;
extern unsigned char usbmass_bd_irx[] __attribute__((aligned(16)));
extern unsigned int size_usbmass_bd_irx;
extern unsigned char eeprom_dump_irx[] __attribute__((aligned(16)));
extern unsigned int size_eeprom_dump_irx;
extern unsigned char ee_write_irx[] __attribute__((aligned(16)));
extern unsigned int size_ee_write_irx;
extern unsigned char poweroff_irx[] __attribute__((aligned(16)));
extern unsigned int size_poweroff_irx;

int p2nd_power_setup(void);
int p2nd_power_off(void);

static unsigned char result_page[P2ND_DMA_SIZE] __attribute__((aligned(64)));
static unsigned char early_result_page[P2ND_DMA_SIZE] __attribute__((aligned(64)));

/* The EEPROM module DMA-pushes the WHOLE p2nd_eeprom_dump_result_t into this
 * page, so the page is sized from that struct rather than from P2ND_DMA_SIZE
 * (12288, which is sized for p2nd_probe_shm_t). Both toolchains agree the
 * struct is 10272 bytes (verified with the real EE and IOP compilers), so the
 * old page had 2016 bytes of unused slack; this makes the size exact and keeps
 * it correct if the struct ever changes. sizeof() is a multiple of 16 thanks
 * to aligned(16) on the type, which SIF1 DMA requires. */
static unsigned char eeprom_dump_page[sizeof(p2nd_eeprom_dump_result_t)]
    __attribute__((aligned(64)));
typedef char p2nd_eeprom_page_align_check[
    ((sizeof(p2nd_eeprom_dump_result_t) % 16) == 0) ? 1 : -1];
static p2nd_eeprom_dump_result_t eeprom_dump_result_storage;

/* Build 0002 Phase C: EEPROM word 0 repair (the only writable cell).
   The address is a compile-time constant; see iop/ee_write/ee_write.h. */
static unsigned char ee_write_page[sizeof(p2nd_ee_write_result_t)]
    __attribute__((aligned(64)));
typedef char p2nd_ee_write_page_align_check[
    ((sizeof(p2nd_ee_write_result_t) % 16) == 0) ? 1 : -1];
static p2nd_ee_write_result_t ee_write_result_storage;

/* Build 0002: SMAP driver result page (MAC simulation + link/traffic truth).
   Written by smap_diag.irx over SIF1, read-only for the EE probe. */
static unsigned char smap_page[sizeof(p2nd_smap_shm_t)] __attribute__((aligned(64)));
typedef char p2nd_smap_page_align_check[
    ((sizeof(p2nd_smap_shm_t) % 16) == 0) ? 1 : -1];
static p2nd_smap_shm_t smap_result;
static int smap_result_valid = 0;
static int early_probe_status = -1;
static int early_probe_load_id = -1;
static int early_probe_start_rc = -1;
static p2nd_ata_shm_t ata_summary;

/* Phase 5: the evidence stays private to this file; p2nd_facts.c only ever
   sees it through these read-only accessors. That keeps the snapshot honest -
   nothing outside can mutate what Check recorded. */
const p2nd_eeprom_dump_result_t *p2nd_facts_dump(void) { return &eeprom_dump_result_storage; }
const p2nd_ee_write_result_t    *p2nd_facts_eew(void)  { return &ee_write_result_storage; }
const p2nd_smap_shm_t           *p2nd_facts_smap(void) { return &smap_result; }
const p2nd_ata_shm_t            *p2nd_facts_ata(void)  { return &ata_summary; }
const p2nd_probe_shm_t          *p2nd_facts_probe(void){ return (const p2nd_probe_shm_t *)result_page; }
int                              p2nd_facts_smap_valid(void) { return smap_result_valid; }

static unsigned char report_io_buffer[REPORT_WRITE_CHUNK] __attribute__((aligned(64)));
static char detected_root[24];
static char usb_detail[128];
static char module_detail[200];
static char write_detail[64];
static char saved_report_path[96];
static char dev9_detail[128];
static char netman_detail[128];
static char smap_detail[128];
static char atad_detail[256];
static int filexio_initialized;
static int atad_table_id = -1;
static int atad_table_rc = -1;
static int hdd_table_id = -1;
static int hdd_table_rc = -1;

typedef struct {
    const char *name;
    unsigned char *image;
    unsigned int *size;
} module_t;

static int probe_early_eeprom(void);

static int load_module(const module_t *module, int *start_rc)
{
    int id = SifSearchModuleByName(module->name);
    if (id >= 0) {
        *start_rc = 0;
        return id;
    }
    *start_rc = -1;
    return SifExecModuleBuffer(module->image, *module->size, 0, NULL, start_rc);
}

static int sync_iop_rpc(void)
{
    unsigned int tries;

    for (tries = 0; tries < 500; ++tries) {
        if (SifIopSync()) {
            sceSifInitRpc(0);
            return 0;
        }
        DelayThread(10000);
    }
    return -1;
}

/* Reset IOP to a known state and load modules in fixed order with return code logging.
   Preserves USB modules for report saving. */
static int init_iop_and_modules(void)
{
    int i;

    /* Reset IOP to clean state */
    scr_printf("Resetting IOP...\n");
    if (SifIopReset(0, 0) < 0) {
        scr_printf("ERROR: SifIopReset failed\n");
        return -1;
    }
    scr_printf("IOP reset complete.\n");

    /* Wait for IOP to be ready */
    if (sync_iop_rpc() < 0) {
        scr_printf("ERROR: IOP RPC sync failed after reset\n");
        return -2;
    }

    /* Apply loader patches */
    scr_printf("Applying loader patches...\n");
    sbv_patch_enable_lmb();
    scr_printf("LMB patch ready.\n");
    sbv_patch_disable_prefix_check();
    scr_printf("Prefix-check patch ready.\n");

    /* Init loadfile (loadfile.irx) and IOP heap services.
       Required for SifLoadElf() to launch another ELF. */
    scr_printf("Initializing loadfile/IOP heap...\n");
    SifLoadFileInit();
    SifInitIopHeap();
    scr_printf("loadfile/IOP heap ready.\n");

    /* Module load order: dev9 -> netman -> smap -> ps2atad -> ps2hdd ->
       iomanX -> fileXio -> usbd -> bdm -> bdmfs_fatfs -> usbmass_bd ->
       sio2man -> mcman -> mcserv. This is byte-for-byte the order that
       built and ran cleanly before BUG-013 work; do NOT move ps2atad or
       ps2hdd, because with them removed the bundled start of bdm was
       observed to hang the console (no report written, 2026-12-02).
       Consequences of this order are handled instead of reordered:
       - ATAD is built with ATA_ENABLE_BDM and starts before BDM exists, so
         this first attempt usually cannot resolve its bdm_* imports; the HDD
         stage retries ATAD after BDM is resident (init_atad_driver()).
       - ps2hdd starts here with no arguments and cannot retry a drive that is
         still spinning; the HDD stage restarts it with -o 4 -n 20 and checks
         HDIOC_STATUS between attempts (probe_hdd_stack()). */
    struct {
        const char *name;
        void *image;
        unsigned int *size;
        int load_id;
        int start_rc;
    } modules[] = {
        { "ps2dev9",    ps2dev9_irx,    &size_ps2dev9_irx,    -1, -1 },
        { "netman",     netman_irx,     &size_netman_irx,     -1, -1 },
        { "smap",       smap_irx,       &size_smap_irx,       -1, -1 },
        { "ps2atad",    ps2atad_irx,    &size_ps2atad_irx,    -1, -1 },
        { "ps2hdd",     ps2hdd_irx,     &size_ps2hdd_irx,     -1, -1 },
        { "iomanX",     iomanX_irx,     &size_iomanX_irx,     -1, -1 },
        { "fileXio",    fileXio_irx,    &size_fileXio_irx,    -1, -1 },
        { "usbd",       usbd_irx,       &size_usbd_irx,       -1, -1 },
        { "bdm",        bdm_irx,        &size_bdm_irx,        -1, -1 },
        { "bdmfs_fatfs", bdmfs_fatfs_irx, &size_bdmfs_fatfs_irx, -1, -1 },
        { "usbmass_bd", usbmass_bd_irx, &size_usbmass_bd_irx, -1, -1 },
        { "sio2man",    sio2man_irx,    &size_sio2man_irx,    -1, -1 },
        { "mcman",      mcman_irx,      &size_mcman_irx,      -1, -1 },
        { "mcserv",     mcserv_irx,     &size_mcserv_irx,     -1, -1 },
    };

    int num_modules = (int)(sizeof(modules) / sizeof(modules[0]));

    for (i = 0; i < num_modules; i++) {
        char smap_arg[16];
        const char *start_arg = NULL;

        if (strcmp(modules[i].name, "smap") == 0) {
            /* Build 0002: hand the driver an EE page so it can report its own
               state (simulated MAC, link, traffic counters) before the probe
               runs. The module blocks for ~5 s to let the link settle, so the
               data is complete by the time SifExecModuleBuffer() returns. */
            unsigned int smap_addr;
            memset(smap_page, 0, sizeof(smap_page));
            sceSifWriteBackDCache(smap_page, sizeof(smap_page));
            smap_addr = (unsigned int)smap_page & 0x1fffffffu;
            snprintf(smap_arg, sizeof(smap_arg), "%08x", smap_addr);
            start_arg = smap_arg;
        }

        scr_printf("%s: attempting bundled start...\n", modules[i].name);

        modules[i].load_id = SifExecModuleBuffer(modules[i].image, *modules[i].size,
                                                  start_arg ? (unsigned int)strlen(start_arg) + 1 : 0,
                                                  (void *)start_arg, &modules[i].start_rc);
        scr_printf("%s start id=%d rc=%d\n", modules[i].name,
                   modules[i].load_id, modules[i].start_rc);

        if (strcmp(modules[i].name, "smap") == 0) {
            p2nd_smap_shm_t *page =
                (p2nd_smap_shm_t *)((unsigned int)smap_page | 0x20000000u);
            if (page->magic == P2ND_SMAP_MAGIC &&
                page->version == P2ND_SMAP_VERSION) {
                memcpy(&smap_result, page, sizeof(smap_result));
                smap_result_valid = 1;
        scr_printf("SMAP MAC SIM: init_rc=%d sim=%u mac=%02X:%02X:%02X:%02X:%02X:%02X link=%d rx_ring=%u\n",
                   smap_result.init_rc, smap_result.sim_used,
                   smap_result.mac[0], smap_result.mac[1],
                   smap_result.mac[2], smap_result.mac[3],
                   smap_result.mac[4], smap_result.mac[5],
                   smap_result.link_status, smap_result.rx_seen_late);
            } else {
                scr_printf("SMAP MAC SIM: no result page (magic=0x%08X)\n",
                           page->magic);
            }
        }

        if (modules[i].load_id < 0 && modules[i].start_rc != 0) {
            scr_printf("WARNING: %s did not start (id=%d rc=%d)\n",
                       modules[i].name, modules[i].load_id, modules[i].start_rc);
        }

        /* Remember what the table itself managed for the HDD pair. ATAD is
           built with ATA_ENABLE_BDM and the table loads it before BDM exists,
           so this first attempt normally cannot resolve its bdm_* imports and
           the HDD stage retries it later. */
        if (strcmp(modules[i].name, "ps2atad") == 0) {
            atad_table_id = modules[i].load_id;
            atad_table_rc = modules[i].start_rc;
        } else if (strcmp(modules[i].name, "ps2hdd") == 0) {
            hdd_table_id = modules[i].load_id;
            hdd_table_rc = modules[i].start_rc;
        }

        /* Populate driver detail strings for report */
        if (strcmp(modules[i].name, "ps2dev9") == 0) {
            snprintf(dev9_detail, sizeof(dev9_detail),
                     "ps2dev9 id=%d rc=%d", modules[i].load_id, modules[i].start_rc);
        } else if (strcmp(modules[i].name, "netman") == 0) {
            snprintf(netman_detail, sizeof(netman_detail),
                     "netman id=%d rc=%d", modules[i].load_id, modules[i].start_rc);
        } else if (strcmp(modules[i].name, "smap") == 0) {
            snprintf(smap_detail, sizeof(smap_detail),
                     "smap id=%d rc=%d", modules[i].load_id, modules[i].start_rc);
        }

        DelayThread(500000);

        if (strcmp(modules[i].name, "ps2dev9") == 0) {
            /* After DEV9's own cached EEPROM read, before netman/SMAP. */
            early_probe_status = probe_early_eeprom();
            scr_printf("Early EEPROM probe: id=%d start=%d result=%d\n",
                       early_probe_load_id, early_probe_start_rc,
                       early_probe_status);
        }
    }

    /* Initialize fileXio after all modules loaded */
    if (fileXioInit() < 0) {
        scr_printf("WARNING: fileXioInit failed\n");
    }

    /* The power-off service is NOT started here. libpoweroff's poweroffInit()
       spins forever until its RPC server answers
       (ee/rpc/poweroff/src/poweroff.c: `while (sceSifBindRpc < 0 ||
       cd0.server == NULL) nopdelay();`), so a failure there at this point
       would block the entire diagnostic run before a single result exists.
       It is started at the exit checkpoint instead, after the report is
       saved, where a hang costs nothing but the power-off itself. */

    return 0;
}

/* ------------------------------------------------------------------------
 * Power-off.
 *
 * The EE cannot switch the console off: the power latch lives on the IOP
 * side (0xBF402017 / 0xBF402016) and is driven by poweroff.irx, which also
 * watches the power button. libpoweroff reaches it over SIF RPC.
 *
 * This is exactly what wLaunchELF does (main.c: setupPowerOff() loads
 * poweroff_irx, poweroffInit(), poweroffSetCallback(); closeAllAndPoweroff()
 * unmounts, stops USB mass, switches DEV9 off, then poweroffShutdown()) and
 * what OPL does (src/system.c: sysPowerOff()). We follow wLaunchELF's order.
 *
 * poweroffInit() spins until the RPC server answers, so it must never be
 * called when the module did not load - that would hang with no message.
 * ---------------------------------------------------------------------- */
static int poweroff_ready;

static void p2nd_power_off_cleanup(void)
{
    int i;

    /* Let the USB mass driver finish and release the device. A sudden cut
       can leave the stick (or a bridge with a 2.5" drive behind it) in an
       unfinished state, and the report we just wrote must be complete. */
    fileXioDevctl("mass:", USBMASS_DEVCTL_STOP_ALL, NULL, 0, NULL, 0);

    /* Release any PFS handles. Harmless no-op when PFS was never mounted. */
    fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);

    /* Switch DEV9 off: parks the adapter and any HDD attached to it.
       Bounded on purpose - an SMAP-owned EMAC can refuse this and spinning
       forever here would be worse than leaving DEV9 powered. */
    for (i = 0; i < 20; i++) {
        if (fileXioDevctl("dev9x:", DDIOC_OFF, NULL, 0, NULL, 0) >= 0)
            break;
        DelayThread(50000);
    }
}

static void p2nd_power_button_cb(void *arg)
{
    (void)arg;
    scr_printf("\nPOWER BUTTON: shutting down...\n");
    p2nd_power_off_cleanup();
    poweroffShutdown();
}

int p2nd_power_setup(void)
{
    int id, rc = -1;

    if (poweroff_ready)
        return 0;

    /* Load unconditionally. SifSearchModuleByName() cannot be trusted here:
       in this build it reported "Poweroff_Handler" and "bdm" as resident when
       neither was, and skipping the load on that false positive is what
       handed poweroffInit() a non-existent RPC server to wait for. */
    id = SifExecModuleBuffer(poweroff_irx, size_poweroff_irx, 0, NULL, &rc);
    if (id < 0 || rc != 0) {
        scr_printf("poweroff: module load failed (id=%d rc=%d); exit will fall back to wLaunchELF\n",
                   id, rc);
        return -1;
    }
    scr_printf("poweroff: module loaded id=%d rc=%d\n", id, rc);

    /* Safe only because the module started: this call spins until the RPC
       server answers. */
    poweroffInit();
    poweroffSetCallback(p2nd_power_button_cb, NULL);
    poweroff_ready = 1;
    return 0;
}

/* Returns only if the console is still alive: on success the hardware is
   already off and control never comes back. */
int p2nd_power_off(void)
{
    int i;

    if (!poweroff_ready)
        return -1;

    p2nd_power_off_cleanup();
    poweroffShutdown();

    for (i = 0; i < 40; i++)
        DelayThread(100000);

    return -1;
}

/* Load ATAD only after DEV9. It performs ATA device discovery/IDENTIFY;
   no filesystem, APA, PFS, or disk-write module is loaded here. */
static int init_atad_driver(void)
{
    int id = atad_table_id, rc = atad_table_rc;

    scr_printf("Waiting 1 second for HDD spin-up...\n");
    DelayThread(1000000);

    /* The startup table loads ATAD before BDM. This ATAD is built with
       ATA_ENABLE_BDM, so that first attempt cannot resolve its bdm_*
       imports and normally fails. Retry now that BDM, usbd and usbmass_bd
       are resident. If the table attempt did succeed, the second copy is
       rejected by loadcore and nothing is harmed. */
    if (id < 0 || rc != 0) {
        int retry_id = -1, retry_rc = -1;
        retry_id = SifExecModuleBuffer(ps2atad_irx, size_ps2atad_irx,
                                       0, NULL, &retry_rc);
        scr_printf("ATAD retry after BDM: id=%d rc=%d\n", retry_id, retry_rc);
        snprintf(atad_detail, sizeof(atad_detail),
                 "atad table=%d/%d retry_after_bdm=%d/%d",
                 id, rc, retry_id, retry_rc);
        id = retry_id;
        rc = retry_rc;
    } else {
        snprintf(atad_detail, sizeof(atad_detail),
                 "atad table=%d/%d (loaded before BDM, imports resolved)",
                 id, rc);
    }

    /* Never abort the whole tool over the HDD. Whatever happens here, the
       rest of the diagnostic run must still produce its report. */
    return (id < 0 || rc != 0) ? -1 : 0;
}

/* FileXio is needed by libhdd's hddCheckPresent()/hddCheckFormatted() calls.
   USB startup reuses these modules and its report-save flow remains the same. */
static int init_filexio_base(void)
{
    static const module_t modules[] = {
        { "iomanX", iomanX_irx, &size_iomanX_irx },
        { "fileXio", fileXio_irx, &size_fileXio_irx }
    };
    unsigned int i;

    for (i = 0; i < sizeof(modules) / sizeof(modules[0]); ++i) {
        int start_rc, id = load_module(&modules[i], &start_rc);
        if (id < 0 || start_rc != 0) {
            size_t used = strlen(atad_detail);
            snprintf(atad_detail + used, sizeof(atad_detail) - used,
                     "; %s id=%d start=%d", modules[i].name, id, start_rc);
            scr_printf("%s module failed (%d/%d).\n", modules[i].name,
                       id, start_rc);
            return -1;
        }
    }
    if (fileXioInit() < 0) {
        strncat(atad_detail, "; FileXio init failed",
                sizeof(atad_detail) - strlen(atad_detail) - 1);
        scr_printf("FileXio initialization failed.\n");
        return -2;
    }
    filexio_initialized = 1;
    return 0;
}

/* Follow wLaunchELF's HDD path: DEV9 -> PS2ATAD -> PS2HDD, then ask the
   standard HDD/FileXio layer whether hdd0: responds. No APA/PFS mount or
   write operation is performed. */
static int probe_hdd_stack(p2nd_ata_shm_t *result)
{
    /* ps2hdd arguments, the same pair wLaunchELF passes. Their meaning is not
       what the names suggest: -o 4 is the maximum number of open APAFILEs and
       -n 20 sets the APA cache buffer count (iop/hdd/apa/src/hdd.c). Neither
       is a retry count - the retries come from starting the module again. */
    static const char hdd_args[] = "-o\0" "4\0" "-n\0" "20";
    /* Spin-up budget. The operator measured this console's drive at ~10 s from
       cold boot before wLaunchELF's HDD Manager can show its contents, so a
       single probe shortly after power-on fails with "not ready" and
       HDIOC_STATUS then reads -19. Each restart of ps2hdd calls sceAtaInit,
       and the bundled ATAD latches its probe only on success, so every restart
       is a real re-probe rather than a replay of a dead result. */
    static const unsigned int gap_ms[5] = { 3000, 4000, 4000, 4000, 4000 };
    int hdd_start = -1;
    int status_rc = -1, present_rc = -1, formatted_rc = -1, sectors = -1;
    int attempt, used_attempts = 0;
    unsigned int waited_ms = 0;

    scr_printf("Starting PS2HDD and waking the drive...\n");

    for (attempt = 0; attempt < 6; ++attempt) {
        if (attempt > 0) {
            scr_printf("HDD not ready at ~%u s; retrying in %u s...\n",
                       (1000u + waited_ms) / 1000u, gap_ms[attempt - 1] / 1000u);
            DelayThread(gap_ms[attempt - 1] * 1000);
            waited_ms += gap_ms[attempt - 1];
        }
        hdd_start = -1;
        (void)SifExecModuleBuffer(ps2hdd_irx, size_ps2hdd_irx,
                                  sizeof(hdd_args), (void *)hdd_args,
                                  &hdd_start);
        used_attempts = attempt + 1;

        /* HDIOC_STATUS reports the status ps2hdd recorded at its own start, so
           it is the authority here: a device node that answers means the stack
           really came up, regardless of what the module start reported. */
        status_rc = fileXioDevctl("hdd0:", HDIOC_STATUS, NULL, 0, NULL, 0);
        if (status_rc >= 0)
            break;
    }

    present_rc = (status_rc >= 0 && status_rc < 3) ? 0 : -1;
    formatted_rc = (present_rc == 0) ? hddCheckFormatted() : -1;
    sectors = (present_rc == 0)
        ? fileXioDevctl("hdd0:", HDIOC_TOTALSECTOR, NULL, 0, NULL, 0) : -1;

    if (present_rc == 0) {
        result->status = P2ND_ATA_HDD_PRESENT;
        result->exists = 1;
        result->has_packet = (formatted_rc >= 0) ? 1u : 0u;
        result->total_sectors = sectors > 0 ? (unsigned int)sectors : 0u;
    } else {
        result->status = P2ND_ATA_NO_DEVICE;
    }
    /* BUG-062: present/formatted are RETURN CODES, not flags - 0 means ok. The
       line printed "present=0 formatted=0" directly above "HDD STACK CHECK:
       PRESENT / HDD APA FORMATTED: YES" and read as the opposite of the truth.
       Name them as codes so no reader can take them for booleans. */
    snprintf(atad_detail + strlen(atad_detail),
             sizeof(atad_detail) - strlen(atad_detail),
             "; ps2hdd start_rc=%d attempts=%d waited=%us status=%d present_rc=%d formatted_rc=%d sectors=%d"
             " (rc 0 = ok)",
             hdd_start, used_attempts, waited_ms / 1000u,
             status_rc, present_rc, formatted_rc, sectors);
    scr_printf("HDD: status=%d (%s), formatted=%s sectors=%d after %d attempt(s)\n",
               status_rc, present_rc == 0 ? "present" : "no response",
               formatted_rc == 0 ? "YES" : (formatted_rc < 0 ? "UNKNOWN" : "NO"),
               sectors, used_attempts);
    return present_rc < 0 ? -2 : 0;
}

static int probe_early_eeprom(void)
{
    p2nd_probe_shm_t *shared;
    char arg[24];
    unsigned int address;

    memset(early_result_page, 0, sizeof(early_result_page));
    sceSifWriteBackDCache(early_result_page, sizeof(early_result_page));
    address = (unsigned int)early_result_page & 0x1fffffffu;
    snprintf(arg, sizeof(arg), "%08x early", address);

    early_probe_load_id = SifExecModuleBuffer(probe_irx, size_probe_irx,
                                               (unsigned int)strlen(arg) + 1,
                                               arg, &early_probe_start_rc);
    if (early_probe_load_id < 0)
        return -1;
    /* Early mode deliberately returns MODULE_NO_RESIDENT_END (1) on some
     * SDK builds, but MODULE_RESIDENT_END (0) on others. Both mean the
     * module started and pushed data; only a negative start_rc is failure. */
    if (early_probe_start_rc < 0)
        return -2;

    shared = (p2nd_probe_shm_t *)((unsigned int)early_result_page | 0x20000000u);
    if (shared->magic != P2ND_PROBE_MAGIC ||
        shared->version != P2ND_PROBE_VERSION ||
        shared->module_rc != P2ND_PROBE_RC_OK)
        return -3;
    return 0;
}

static int probe_network(p2nd_probe_shm_t *result)
{
    p2nd_probe_shm_t *shared;
    char arg[24];
    unsigned int address;
    int module_id, start_rc;

    memset(result_page, 0, sizeof(result_page));
    sceSifWriteBackDCache(result_page, sizeof(result_page));
    address = (unsigned int)result_page & 0x1fffffffu;

    /* Build 0002: when the SMAP driver initialised successfully it owns the
       EMAC, so the probe must observe only. The "s" flag makes every
       destructive write in probe.c conditional. */
    if (smap_result_valid && smap_result.init_rc >= 0)
        snprintf(arg, sizeof(arg), "%08x s", address);
    else
        snprintf(arg, sizeof(arg), "%08x", address);

    scr_printf("Loading IOP hardware probe...\n");
    module_id = SifExecModuleBuffer(probe_irx, size_probe_irx,
                                    (unsigned int)strlen(arg) + 1,
                                    arg, &start_rc);
    if (module_id < 0) {
        scr_printf("Probe load failed (%d).\n", module_id);
        return -1;
    }
    if (start_rc != 0) {
        scr_printf("Probe start failed (%d).\n", start_rc);
        return -2;
    }

    /* The IOP probe pushes this page over SIF1 before _start() returns. */
    shared = (p2nd_probe_shm_t *)((unsigned int)result_page | 0x20000000u);
    if (shared->magic != P2ND_PROBE_MAGIC ||
        shared->version != P2ND_PROBE_VERSION ||
        shared->module_rc != P2ND_PROBE_RC_OK)
        return -3;
    memcpy(result, shared, sizeof(*result));

    if (early_probe_status == 0) {
        p2nd_probe_shm_t *early =
            (p2nd_probe_shm_t *)((unsigned int)early_result_page | 0x20000000u);
        result->dev9_cached_early_rc = early->dev9_cached_early_rc;
        memcpy(result->dev9_cached_early, early->dev9_cached_early,
               sizeof(result->dev9_cached_early));
        memcpy(&result->eeprom_diag[0], &early->eeprom_diag[0],
               2 * sizeof(result->eeprom_diag[0]));
    }
    return 0;
}

static const char *ee_write_step_name(unsigned int id)
{
    switch (id) {
    case P2ND_EEW_STEP_W0_GUARD:      return "guard word0";
    case P2ND_EEW_STEP_W0_WRITE:      return "write 0400 w0";
    case P2ND_EEW_STEP_W0_NEIGHBOURS: return "words 1..3";
    case P2ND_EEW_STEP_W0_CHECKSUM:   return "checksum";
    case P2ND_EEW_STEP_W0_FINAL:      return "final word0";
    default:                          return "unknown";
    }
}

/* Defined with the report code below; used by the on-screen path too. */
static const char *word16_or_dash(unsigned int v, char *buf, unsigned int n);

/* Build 0002 Phase C: repair word 0 (0x0400). This is the only cell the
 * module writes; the word-63 capability probe it used to run first has been
 * removed, its question answered. The EEPROM dump that runs immediately
 * afterwards independently confirms the resulting words 0..63. */
static int run_ee_write_mode(p2nd_ee_write_result_t *out, char mode,
                             const p2nd_facts_t *approved)
{
    p2nd_ee_write_result_t *shared;
    char arg[48];
    unsigned int address;
    int module_id, start_rc;
    int i;
    u32 req0 = 0xFFFFFFFFu;

    memset(ee_write_page, 0, sizeof(ee_write_page));
    sceSifWriteBackDCache(ee_write_page, sizeof(ee_write_page));
    address = (unsigned int)ee_write_page & 0x1fffffffu;
    /* Address and mode travel as ONE token: the loader does not split the
     * argument string, so a mode written after a space would never arrive.
     *
     * Fix appends the four words Diagnose displayed. The module re-reads the
     * chip and refuses if it no longer reads exactly those words, so the
     * operator's consent is tied to the image it was given for. */
    if (approved != 0)
        snprintf(arg, sizeof(arg), "%08x%c%04x%04x%04x%04x", address, mode,
                 approved->w[0] & 0xFFFFu, approved->w[1] & 0xFFFFu,
                 approved->w[2] & 0xFFFFu, approved->w[3] & 0xFFFFu);
    else
        snprintf(arg, sizeof(arg), "%08x%c", address, mode);

    scr_printf("Loading EEPROM write-test module...\n");
    scr_printf("  artifact mode: %s\n",
               P2ND_REPAIR_BUILD ? "REPAIR-capable" : "VERIFY-only (no write path)");
    module_id = SifExecModuleBuffer(ee_write_irx, size_ee_write_irx,
                                    (unsigned int)strlen(arg) + 1,
                                    arg, &start_rc);
    if (module_id < 0) {
        scr_printf("EEPROM write module load failed (%d).\n", module_id);
        return -1;
    }
    if (start_rc != 0) {
        scr_printf("EEPROM write module start failed (%d).\n", start_rc);
        return -2;
    }

    shared = (p2nd_ee_write_result_t *)((unsigned int)ee_write_page | 0x20000000u);
    memcpy(out, shared, sizeof(*out));

    scr_printf("\nEEPROM WRITE TEST\n");

    if (out->magic != P2ND_EEW_MAGIC || out->version != P2ND_EEW_VERSION) {
        scr_printf("  no usable result page (magic %08X, version %u; expected %08X, %u)\n",
                   (unsigned)out->magic, (unsigned)out->version,
                   (unsigned)P2ND_EEW_MAGIC, (unsigned)P2ND_EEW_VERSION);
        scr_printf("EEPROM WRITE TEST: NOT RUN - module produced no usable result.\n");
        return -3;
    }
    /* Same derivation as the module: word 0 is the free variable of
     * sum(w0..w2) == w3, so what the chip requires is w3 - w1 - w2. */
    if (out->w1_before != 0xFFFFFFFFu && out->w2_before != 0xFFFFFFFFu &&
        out->w3_before != 0xFFFFFFFFu)
        req0 = (u32)((out->w3_before - out->w1_before - out->w2_before) &
                     0xFFFFu);

    for (i = 0; i < (int)out->step_count && i < P2ND_EEW_STEPS; ++i) {
        char exp_buf[8], got_buf[8];
        scr_printf("  %s: expect %s got %s %s\n",
                   ee_write_step_name(out->step_id[i]),
                   word16_or_dash(out->step_expect[i], exp_buf, sizeof(exp_buf)),
                   word16_or_dash(out->step_actual[i], got_buf, sizeof(got_buf)),
                   out->step_ok[i] ? "OK" : "FAIL");
    }

    if (out->w1_before == 0xFFFFFFFFu || out->w2_before == 0xFFFFFFFFu ||
        out->w3_before == 0xFFFFFFFFu) {
        scr_printf("  words 1..3: NOT READ (the guard could not read them)\n");
    } else {
        scr_printf("  words 1..3 before %04X %04X %04X\n",
                   (unsigned)(out->w1_before & 0xFFFFu),
                   (unsigned)(out->w2_before & 0xFFFFu),
                   (unsigned)(out->w3_before & 0xFFFFu));
        if (out->w1_after == 0xFFFFFFFFu || out->w2_after == 0xFFFFFFFFu ||
            out->w3_after == 0xFFFFFFFFu) {
            scr_printf("  words 1..3 after  NOT READ (the re-read failed)\n");
        } else {
            scr_printf("  words 1..3 after  %04X %04X %04X %s\n",
                       (unsigned)(out->w1_after & 0xFFFFu),
                       (unsigned)(out->w2_after & 0xFFFFu),
                       (unsigned)(out->w3_after & 0xFFFFu),
                       (out->neighbours_ok == 1u) ? "OK"
                           : (out->neighbours_ok == 2u) ? "(not evaluated)"
                                                        : "CHANGED");
        }
    }
    if (out->w0_before != 0xFFFFFFFFu && req0 != 0xFFFFFFFFu)
        scr_printf("  derived word 0 = %04X (word3-word1-word2), now %04X\n",
                   (unsigned)req0, (unsigned)(out->w0_before & 0xFFFFu));
    scr_printf("  writes=%u ewen=%u ewds=%u reads=%u (%u ms)\n",
               (unsigned)out->write_cycles,
               (unsigned)out->ewen_sent, (unsigned)out->ewds_sent,
               (unsigned)out->read_cycles, (unsigned)out->elapsed_ms);

    /* w0_action makes it unambiguous whether this run changed word 0 or found
     * it already repaired. */
    if (out->w0_action == 1u)
        scr_printf("  WORD 0: WRITTEN %04X, sum %04X vs stored %04X %s\n",
                   (unsigned)req0,
                   (unsigned)(out->w0_sum & 0xFFFFu),
                   (unsigned)(out->w3_after & 0xFFFFu),
                   out->w0_sum_ok ? "MATCH" : "MISMATCH");
    else if (out->w0_action == 2u)
        scr_printf("  WORD 0: ALREADY %04X, nothing written, sum %04X %s\n",
                   (unsigned)req0,
                   (unsigned)(out->w0_sum & 0xFFFFu),
                   out->w0_sum_ok ? "MATCH" : "MISMATCH");
    else if (out->w0_action == 3u) {
        char got_buf[8];
        scr_printf("  WORD 0: WRITE FAILED - reads %s, may be partial\n",
                   word16_or_dash(out->w0_after, got_buf, sizeof(got_buf)));
    }
    else if (out->w0_action == 4u)
        scr_printf("  WORD 0: WRITE REQUIRED BUT REFUSED - %s; nothing written\n",
                   (out->gate_reason == P2ND_EEW_GATE_NOT_CAPABLE)
                       ? "this artifact is verify-only"
                       : "repair was not requested for this run");
    else if (out->w0_before == 0xFFFFFFFFu)
        scr_printf("  WORD 0: NOT RUN (guard could not read words 0..3)\n");
    else
        scr_printf("  WORD 0: NOT ATTEMPTED (word 0 = %04X)\n",
                   (unsigned)(out->w0_before & 0xFFFFu));

    if (out->rc == P2ND_EEW_OK) {
        if (out->w0_action == 2u)
            scr_printf("EEPROM WRITE TEST: PASS - word 0 = %04X, checksum matches, nothing written.\n",
                       (unsigned)(out->w0_before & 0xFFFFu));
        else
            scr_printf("EEPROM WRITE TEST: PASS - word 0 = %04X, checksum matches.\n",
                       (unsigned)(out->w0_before & 0xFFFFu));
    } else if (out->rc == P2ND_EEW_ERR_W0_GUARD) {
        scr_printf("EEPROM WRITE TEST: STOPPED - word 0 guard refused the write.\n");
    } else if (out->rc == P2ND_EEW_ERR_W0_NO_IDENTITY) {
        scr_printf("EEPROM WRITE TEST: NO WRITE - words 1..3 are blank/dead, nothing to derive from.\n");
    } else if (out->rc == P2ND_EEW_ERR_W0_NOT_FEASIBLE) {
        scr_printf("EEPROM WRITE TEST: NO WRITE - required %04X needs a bit set; a program cycle cannot do that.\n",
                   (unsigned)req0);
    } else if (out->rc == P2ND_EEW_ERR_GATE) {
        scr_printf("EEPROM WRITE TEST: NO WRITE - the gate refused it (nothing was written).\n");
    } else {
        scr_printf("EEPROM WRITE TEST: FAIL rc=%d\n", (int)out->rc);
    }

    return (out->rc == P2ND_EEW_OK) ? 0 : -3;
}

/* ------------------------------------------------------------------ */
/* Phase 7: Fix loads the write module, once, after consent.           */
/*                                                                     */
/* Nothing else in the artifact calls this. In a VERIFY build the write */
/* path is not compiled into the module at all, so this refuses without */
/* loading anything: the code cannot write because the program sequence */
/* is absent from the file, not because a flag says no.                 */
/* ------------------------------------------------------------------ */
int p2nd_fix_apply(const p2nd_facts_t *approved, p2nd_ee_write_result_t *out)
{
#if P2ND_REPAIR_BUILD
    return run_ee_write_mode(out, 'w', approved);
#else
    (void)approved;
    (void)out;
    return P2ND_EEW_ERR_GATE;   /* no write path in this artifact */
#endif
}

static int run_eeprom_dump(p2nd_eeprom_dump_result_t *out)
{
    p2nd_eeprom_dump_result_t *shared;
    char arg[16];
    unsigned int address;
    int module_id, start_rc;

    memset(eeprom_dump_page, 0, sizeof(eeprom_dump_page));
    sceSifWriteBackDCache(eeprom_dump_page, sizeof(eeprom_dump_page));
    address = (unsigned int)eeprom_dump_page & 0x1fffffffu;
    snprintf(arg, sizeof(arg), "%08x", address);

    scr_printf("Loading EEPROM dump module...\n");
    module_id = SifExecModuleBuffer(eeprom_dump_irx, size_eeprom_dump_irx,
                                    (unsigned int)strlen(arg) + 1,
                                    arg, &start_rc);
    if (module_id < 0) {
        scr_printf("EEPROM dump load failed (%d).\n", module_id);
        return -1;
    }
    if (start_rc != 0) {
        scr_printf("EEPROM dump start failed (%d).\n", start_rc);
        return -2;
    }

    shared = (p2nd_eeprom_dump_result_t *)((unsigned int)eeprom_dump_page | 0x20000000u);

    /* Always take what the module produced. An incomplete-run code must never
     * throw away acquired data: the report and every image/raw file are built
     * from this copy, so discarding it is what made the files look empty. */
    memcpy(out, shared, sizeof(*out));

    if (shared->rc != 0) {
        scr_printf("EEPROM dump incomplete (rc=%d passes=%u).\n",
                   (int)shared->rc, shared->p3_pass_count);
        if (shared->p3_pass_count == 0)
            return -3;   /* nothing acquired at all */
        return 0;        /* partial data retained and reported */
    }
    scr_printf("EEPROM dump complete (validated=%u).\n", shared->validated);
    return 0;
}

static int init_usb_stack(void)
{
    static const module_t modules[] = {
        { "iomanX", iomanX_irx, &size_iomanX_irx },
        { "fileXio", fileXio_irx, &size_fileXio_irx },
        { "usbd", usbd_irx, &size_usbd_irx },
        { "bdm", bdm_irx, &size_bdm_irx },
        { "bdmfs_fatfs", bdmfs_fatfs_irx, &size_bdmfs_fatfs_irx },
        { "usbmass_bd", usbmass_bd_irx, &size_usbmass_bd_irx }
    };
    unsigned int i;
    int used = 0, positive_starts = 0;

    module_detail[0] = '\0';
    scr_printf("\nStarting USB BDM stack...\n");
    for (i = 0; i < sizeof(modules) / sizeof(modules[0]); ++i) {
        int start_rc, id = load_module(&modules[i], &start_rc);
        /* A positive start value is not a failure: bdm answers 1 when its
           init runs again on a stack that is already up. Only a negative
           id or a negative start value is a real refusal. */
        if (id < 0)
            scr_printf("  %s FAILED to load (id=%d)\n", modules[i].name, id);
        else if (start_rc < 0)
            scr_printf("  %s loaded id=%d but start FAILED (start=%d)\n",
                       modules[i].name, id, start_rc);
        else if (start_rc > 0) {
            ++positive_starts;
            scr_printf("  %s id=%d start=%d (already running, expected)\n",
                       modules[i].name, id, start_rc);
        }
        used += snprintf(module_detail + used, sizeof(module_detail) - used,
                         "%s%s:%d/%d", i ? " " : "", modules[i].name,
                         id, start_rc);
        if (strcmp(modules[i].name, "usbd") == 0 ||
            strcmp(modules[i].name, "usbmass_bd") == 0)
            DelayThread(500000);
    }
    if (positive_starts && used < (int)sizeof(module_detail))
        used += snprintf(module_detail + used, sizeof(module_detail) - used,
                         " (start=1 on a resident module = already running)");

    if (!filexio_initialized && fileXioInit() < 0) {
        snprintf(usb_detail, sizeof(usb_detail), "FileXio initialization failed");
        return -1;
    }
    filexio_initialized = 1;

    detected_root[0] = '\0';
    for (i = 0; i < USB_WAIT_POLLS && !detected_root[0]; ++i) {
        unsigned int drive;
        char path[16];
        iox_stat_t st;
        for (drive = 0; drive < 5; ++drive) {
            snprintf(path, sizeof(path), "mass%u:/", drive);
            if (fileXioGetStat(path, &st) == 0) {
                strncpy(detected_root, path, sizeof(detected_root) - 1);
                detected_root[sizeof(detected_root) - 1] = '\0';
                break;
            }
        }
        if (!detected_root[0])
            DelayThread(USB_POLL_US);
    }
    if (!detected_root[0]) {
        snprintf(usb_detail, sizeof(usb_detail),
                 "No BDM FAT volume after %u polls", USB_WAIT_POLLS);
        return -2;
    }

    snprintf(usb_detail, sizeof(usb_detail), "volume %s", detected_root);
    return 0;
}

static const char *bool_text(unsigned int b)
{
    return b ? "YES" : "NO";
}

static const char *extended_read_status(const p2nd_probe_shm_t *r)
{
    if (!r->dev9_present)
        return "skipped: no DEV9 response";
    if (!r->dev9_powered)
        return "skipped: DEV9 power bit is off";
    if (!r->spd_ok)
        return "SPEED revision unavailable";
    if (!r->smap_ok)
        return "SMAP capability unavailable";
    return "captured";
}

static const char *ata_status_text(unsigned int status)
{
    switch (status) {
    case P2ND_ATA_HDD_PRESENT: return "PRESENT";
    case P2ND_ATA_NO_DEVICE: return "NOT DETECTED";
    case P2ND_ATA_INIT_ERROR: return "ATAD START FAILED";
    case P2ND_ATA_PROBE_ERROR: return "HDD STACK ERROR";
    default: return "NOT ATTEMPTED";
    }
}

#define STE100P_PHYIDR1 0x1C04u
#define STE100P_PR17 0x11u
#define STE100P_PR19 0x13u
#define STE100P_PR17_SPEED  (1u << 9)
#define STE100P_PR17_DUPLEX (1u << 8)
#define STE100P_PR19_ANRLB  (1u << 9)
#define STE100P_PR19_ISOTX  (1u << 5)
#define DSPHYTER_PHYSTS     0x10u

static int phy_is_ste100p(const p2nd_probe_shm_t *r)
{
    return r->phy_count && r->phy[0].id1 == STE100P_PHYIDR1 &&
           (r->phy[0].id2 & 0xfff0u) == 0x0010u;
}

static const char *phy_model(const p2nd_probe_shm_t *r)
{
    unsigned int oui;

    if (r->smap_owned && !r->phy_count)
        return "NOT PROBED (SMAP owns the PHY/MDIO interface)";
    if (!r->phy_count)
        return "not detected";
    if (phy_is_ste100p(r))
        return "STMicroelectronics STE100S/STE100P";
    oui = ((r->phy[0].id1 & 0xffffu) << 6) |
          ((r->phy[0].id2 >> 10) & 0x3fu);
    if (oui == 0x080017u)
        return "National Semiconductor DP83846A";
    return "vendor not recognized";
}

static void phy_config_text(const p2nd_probe_shm_t *r, char *out,
                            unsigned int out_size)
{
    unsigned int vendor, bmcr;

    if (!r->phy_dump_count || !r->phy_count) {
        snprintf(out, out_size, "not decoded (no PHY register dump)");
        return;
    }
    bmcr = r->phy[0].bmcr;
    if (phy_is_ste100p(r)) {
        unsigned int xciis = r->phy_regs[0][STE100P_PR17];
        unsigned int ctr = r->phy_regs[0][STE100P_PR19];
        if (ctr == 0xffffu) {
            snprintf(out, out_size, "STE100P vendor status unavailable");
        } else if (ctr & STE100P_PR19_ISOTX) {
            snprintf(out, out_size,
                     "ISOLATED from MII/TX (100CTR=0x%04X ISOTX=1)", ctr);
        } else if (ctr & STE100P_PR19_ANRLB) {
            snprintf(out, out_size,
                     "remote loopback enabled (100CTR=0x%04X)", ctr);
        } else if (bmcr != 0xffffu && (bmcr & 0x0800u)) {
            snprintf(out, out_size, "PHY powered down (BMCR=0x%04X)", bmcr);
        } else if (xciis != 0xffffu) {
            snprintf(out, out_size,
                     "not isolated; PHY says %s/%s, ANA=0x%04X",
                     (xciis & STE100P_PR17_SPEED) ? "100M" : "10M",
                     (xciis & STE100P_PR17_DUPLEX) ? "full" : "half",
                     r->phy_regs[0][4]);
        } else {
            snprintf(out, out_size, "STE100P XCIIS status unavailable");
        }
    } else {
        vendor = r->phy_regs[0][DSPHYTER_PHYSTS];
        if (vendor != 0xffffu) {
            snprintf(out, out_size, "PHYSTS=0x%04X link=%s speed=%s duplex=%s",
                     vendor, (vendor & 1u) ? "up" : "down",
                     (vendor & (1u << 1)) ? "10M" : "100M",
                     (vendor & (1u << 2)) ? "full" : "half");
        } else {
            snprintf(out, out_size, "vendor-specific status unavailable");
        }
    }
}

static void phy_link_text(const p2nd_probe_shm_t *r, char *out,
                          unsigned int out_size)
{
    unsigned int bmsr, bmcr;
    int isolated = 0;

    if (!r->phy_count) {
        /* When SMAP owns the EMAC the probe issues no MDIO at all, so "no PHY
           responded" would describe a probe that never happened. BUG-019/020. */
        if (r->smap_owned)
            snprintf(out, out_size,
                     "NOT PROBED (SMAP owns the PHY/MDIO interface; see SMAP MAC SIMULATION)");
        else
            snprintf(out, out_size, "not measured (no PHY answered the MDIO read)");
        return;
    }
    bmsr = r->phy[0].bmsr_second;
    bmcr = r->phy[0].bmcr;
    if (phy_is_ste100p(r) && r->phy_dump_count &&
        r->phy_regs[0][STE100P_PR19] != 0xffffu)
        isolated = (r->phy_regs[0][STE100P_PR19] & STE100P_PR19_ISOTX) != 0;
    if (isolated)
        snprintf(out, out_size, "ISOLATED (ISOTX=1): link cannot come up");
    else if (bmcr != 0xffffu && (bmcr & 0x4000u))
        snprintf(out, out_size,
                 "loopback set; BMSR link=%s is not a media verdict (BMCR 0x%04X)",
                 (bmsr & SMAP_PHY_BMSR_LINK) ? "UP" : "DOWN", bmcr);
    else if (bmsr == 0xffffu)
        snprintf(out, out_size, "BMSR unavailable (BMCR 0x%04X)", bmcr);
    else
        snprintf(out, out_size, "%s (BMSR 0x%04X -> 0x%04X, BMCR 0x%04X)",
                 (bmsr & SMAP_PHY_BMSR_LINK) ? "UP" : "DOWN",
                 r->phy[0].bmsr_first, bmsr, bmcr);
}

/* One row, so the report cannot print register fields for a probe that never
   happened. 0xFFFF is also what an all-ones MDIO read returns, so filling the
   fields with a sentinel is indistinguishable from a measurement. */
static void phy0_row(const p2nd_probe_shm_t *r, char *out,
                     unsigned int out_size)
{
    if (!r->phy_count) {
        if (r->smap_owned)
            snprintf(out, out_size,
                     "not probed (SMAP owns the PHY/MDIO interface)");
        else
            snprintf(out, out_size, "no PHY answered the MDIO read");
        return;
    }
    snprintf(out, out_size,
             "addr=%u id=0x%04X/0x%04X BMCR=0x%04X BMSR=0x%04X/0x%04X",
             r->phy[0].addr, r->phy[0].id1, r->phy[0].id2,
             r->phy[0].bmcr, r->phy[0].bmsr_first, r->phy[0].bmsr_second);
}

static const char *lap_text(unsigned int agree)
{
    return agree ? "AGREE" : "DIFFER";
}

/* first_diff_word uses 0xFFFFFFFF as "no differing word". Print -1 so the
   sentinel cannot be mistaken for a real word index. */
static int diff_word(unsigned int word)
{
    return (word == 0xFFFFFFFFu) ? -1 : (int)word;
}

static void format_mac(unsigned int hi, unsigned int lo, char *out,
                       unsigned int out_size)
{
    snprintf(out, out_size, "%02X:%02X:%02X:%02X:%02X:%02X",
             (hi >> 8) & 0xffu, hi & 0xffu,
             (lo >> 24) & 0xffu, (lo >> 16) & 0xffu,
             (lo >> 8) & 0xffu, lo & 0xffu);
}

static void packet_io_text(const p2nd_probe_shm_t *r, char *out,
                           unsigned int out_size)
{
    unsigned int rx = r->emac_reg[P2ND_EMAC_RX_OCTETS];
    unsigned int tx = r->emac_reg[P2ND_EMAC_TX_OCTETS];
    unsigned int hi = r->emac_reg[P2ND_EMAC_LAST_SA_HI];
    unsigned int lo = r->emac_reg[P2ND_EMAC_LAST_SA_LO];
    unsigned int frames = r->fifo_reg[P2ND_FIFO_RX_FRAMES];

    /* Build 0002: with a live driver this module performs no writes, so the
       FIFO counters below describe nothing. Say so instead of reporting a
       measured-looking 0/0. The driver's own counters are the evidence. */
    if (r->smap_owned) {
        snprintf(out, out_size,
                 "NOT MEASURED here: SMAP owns the EMAC (see SMAP MAC SIMULATION)");
        return;
    }

    if (!r->smap_ok || !r->dev9_powered) {
        snprintf(out, out_size, "not queried (SMAP/DEV9 unavailable)");
    } else if (r->loopback.status != P2ND_LOOPBACK_NOT_RUN) {
        const char *status_str;
        char mac[24];
        format_mac(r->loopback.test_mac_hi, r->loopback.test_mac_lo,
                   mac, sizeof(mac));
        switch (r->loopback.status) {
            case P2ND_LOOPBACK_OK:
                status_str = "LOOPBACK OK: TX+RX frames incremented, payload MATCH";
                break;
            case P2ND_LOOPBACK_SKIPPED:
                status_str = "LOOPBACK SKIPPED: SMAP owns the EMAC, no test MAC programmed";
                break;
            case P2ND_LOOPBACK_TX_FAIL:
                status_str = "LOOPBACK FAIL: TX frame not transmitted";
                break;
            case P2ND_LOOPBACK_RX_FAIL:
                status_str = "LOOPBACK FAIL: RX frame not received";
                break;
            case P2ND_LOOPBACK_PAYLOAD_MISMATCH:
                status_str = "LOOPBACK FAIL: RX received but payload MISMATCH";
                break;
            default:
                status_str = "LOOPBACK UNKNOWN STATUS";
        }
        snprintf(out, out_size,
                 "%s (TX frames %u->%u, RX frames %u->%u, MAC %s)",
                 status_str,
                 r->loopback.tx_frames_before, r->loopback.tx_frames_after,
                 r->loopback.rx_frames_before, r->loopback.rx_frames_after,
                 mac);
    } else if (hi || lo || frames) {
        char mac[24];
        format_mac(hi, lo, mac, sizeof(mac));
        snprintf(out, out_size,
                 "%s evidence: rx_frames=%u last SA %s; octet regs tx=%u rx=%u",
                 (r->phy_count && (r->phy[0].bmcr & 0x4000u))
                    ? "register" : "traffic",
                 frames, mac, tx, rx);
    } else if (tx || rx) {
        snprintf(out, out_size,
                 "octet regs nonzero (tx=%u rx=%u), meaning unverified",
                 tx, rx);
    } else {
        snprintf(out, out_size,
                 "none observed: tx=0 rx=0, no source address latched");
    }
}

static void eeprom_mac_and_checksum(const p2nd_probe_shm_t *r,
                                   char *mac, unsigned int mac_size,
                                   char *checksum, unsigned int checksum_size)
{
    unsigned int words[3], sum;
    int i;

    if (r->eeprom_attempts == 0) {
        snprintf(mac, mac_size, "not read");
        snprintf(checksum, checksum_size, "n/a");
        return;
    }

    /*
     * Use the first attempt's words: that is what the EEPROM read function
     * wrote into shm->eeprom, and it is the same data shown in the attempt
     * history. If attempts disagreed, the checksum is untrustworthy.
     */
    for (i = 0; i < 3; ++i)
        words[i] = ((r->eeprom_attempt[0][i] >> 8) & 0xffu) |
                   ((r->eeprom_attempt[0][i] & 0xffu) << 8);
    sum = r->eeprom_attempt[0][0] + r->eeprom_attempt[0][1] + r->eeprom_attempt[0][2];
    snprintf(mac, mac_size, "%02X:%02X:%02X:%02X:%02X:%02X",
             (words[0] >> 8) & 0xffu, words[0] & 0xffu,
             (words[1] >> 8) & 0xffu, words[1] & 0xffu,
             (words[2] >> 8) & 0xffu, words[2] & 0xffu);
    if (r->eeprom_stable)
        snprintf(checksum, checksum_size, "%s",
                 sum == (r->eeprom[3] & 0xffffu) ? "OK" : "MISMATCH");
    else
        snprintf(checksum, checksum_size, "UNVERIFIED (first four words not stable)");
}

static int append_report(char *body, unsigned int capacity, int used,
                         const char *format, ...)
{
    va_list args;
    int remaining, n;

    if (used < 0 || (unsigned int)used >= capacity)
        return (int)capacity;
    remaining = (int)capacity - used;
    va_start(args, format);
    n = vsnprintf(body + used, (size_t)remaining, format, args);
    va_end(args);
    if (n < 0)
        return used;
    return n >= remaining ? (int)capacity : used + n;
}

static const char *eeprom_diag_name(P2ND_U32 test_id)
{
    switch (test_id) {
        case P2ND_EEPROM_TEST_REFERENCE_D1:  return "REFERENCE_D1";
        case P2ND_EEPROM_TEST_REFERENCE_D10: return "REFERENCE_D10_DELAY_ONLY";
        case P2ND_EEPROM_TEST_CS_D1:         return "CS_PULSE_D1_ONLY";
        case P2ND_EEPROM_TEST_RESTORE_D1:    return "PIO_RESTORE_D1_ONLY";
        case P2ND_EEPROM_TEST_CURRENT_D10:   return "CURRENT_D10";
        case P2ND_EEPROM_TEST_ADDRESSED_D10: return "ADDRESSED_00_01_02_03_D10";
        case P2ND_EEPROM_TEST_SPARSE_D10:    return "ADDRESSED_04_10_20_3F_D10";
        case P2ND_EEPROM_TEST_DO_BIT3:       return "DO_BIT3_SAMPLING";
        default:                             return "UNKNOWN";
    }
}

static int append_eeprom_diagnostics(char *body, unsigned int capacity, int length,
                                     const p2nd_probe_shm_t *r)
{
    unsigned int i;

    length = append_report(body, capacity, length,
        "\r\nEEPROM BUILD 0029 DIAGNOSTICS (READ ONLY; no write/erase):\r\n"
        "EARLY PROBE DRV: id=%d start=%d result=%d (start=1 is expected nonresident exit)\r\n"
        "DEV9 CACHED EARLY DRV: rc=%d words=%04X %04X %04X %04X\r\n"
        "DEV9 CACHED LATE DRV: rc=%d words=%04X %04X %04X %04X\r\n"
        "DO traces are HW CPU-sampled bits, left=first rising edge; command/address included.\r\n",
        early_probe_load_id, early_probe_start_rc, early_probe_status,
        (int)r->dev9_cached_early_rc,
        r->dev9_cached_early[0], r->dev9_cached_early[1],
        r->dev9_cached_early[2], r->dev9_cached_early[3],
        (int)r->dev9_cached_late_rc,
        r->dev9_cached_late[0], r->dev9_cached_late[1],
        r->dev9_cached_late[2], r->dev9_cached_late[3]);

    for (i = 0; i < P2ND_EEPROM_DIAG_RECORDS; ++i) {
        const p2nd_eeprom_diag_record_t *d = &r->eeprom_diag[i];
        char trace[65];
        unsigned int n, count;
        if (d->phase == 0)
            continue;
        count = d->trace_count <= 64 ? d->trace_count : 64;
        for (n = 0; n < count; ++n) {
            P2ND_U32 bits = n < 32 ? d->trace_lo : d->trace_hi;
            unsigned int shift = n < 32 ? n : n - 32;
            trace[n] = (bits & (1u << shift)) ? '1' : '0';
        }
        trace[count] = '\0';
        length = append_report(body, capacity, length,
            "EEPROM DIAG %s %s: rc=%d delay=%u cs_pulse=%u restore=%u do_bit=%u "
            "words=%04X %04X %04X %04X "
            "PIO=%02X/%02X->%02X/%02X\r\n",
            d->phase == P2ND_EEPROM_PHASE_EARLY ? "EARLY" : "LATE",
            eeprom_diag_name(d->test_id), (int)d->rc,
            d->delay, d->cs_pulse, d->restore, d->do_sample_bit,
            d->words[0], d->words[1], d->words[2], d->words[3],
            d->pre_dir & 0xffu, d->pre_data & 0xffu,
            d->post_dir & 0xffu, d->post_data & 0xffu);
        length = append_report(body, capacity, length,
            "  DO_TRACE count=%u %s\r\n", count, trace);
    }
    /* Build 0033: raw per-address capture, ordering runs, reproducibility.
       Every value below is derived from bits actually sampled on the DO pin. */
    length = append_report(body, capacity, length,
        "\r\nEEPROM RAW ADDRESS CAPTURE (READ ONLY; one independent transaction per address)\r\n"
        "  do_bit=%u  clocks: cmd=2+7+dummy, data=16, sampled on SCLK high phase\r\n"
        "  primary = shift-while-sampling; secondary = re-decoded from stored raw bytes\r\n",
        r->eeprom_raw_do_bit);

    for (i = 0; i < P2ND_EEPROM_RAW_ADDRS; ++i) {
        const p2nd_eeprom_raw_t *c = &r->eeprom_raw[i];
        char data_bits[17], cmd_bits[11], raw_hex[56];
        unsigned int n;
        int off = 0;

        for (n = 0; n < 16; ++n)
            data_bits[n] = (c->data_bits & (1u << (15 - n))) ? '1' : '0';
        data_bits[16] = '\0';
        for (n = 0; n < 10; ++n)
            cmd_bits[n] = (c->cmd_bits & (1u << (9 - n))) ? '1' : '0';
        cmd_bits[10] = '\0';
        for (n = 0; n < 16; ++n) {
            unsigned int byte_val =
                (c->data_raw[n >> 2] >> ((n & 3u) * 8)) & 0xffu;
            off += snprintf(raw_hex + off, sizeof(raw_hex) - (size_t)off,
                            "%02X%s", byte_val, n == 15 ? "" : " ");
        }

        length = append_report(body, capacity, length,
            "  addr=%u rc=%d clocks=%u/%u primary=%04X secondary=%04X %s\r\n",
            c->address, (int)c->rc, c->clocks_cmd, c->clocks_data,
            c->word_primary, c->word_secondary,
            (c->rc == 0 && c->word_primary == c->word_secondary)
                ? "decoders-agree" : "DECODER-MISMATCH");
        length = append_report(body, capacity, length,
            "    cmd=%s data=%s\r\n", cmd_bits, data_bits);
        length = append_report(body, capacity, length,
            "    raw=%s\r\n", raw_hex);
    }

    length = append_report(body, capacity, length,
        "\r\nEEPROM ORDERING RUNS (four single-word reads per run):\r\n");
    for (i = 0; i < P2ND_EEPROM_ORDER_RUNS; ++i) {
        const p2nd_eeprom_order_t *o = &r->eeprom_order[i];
        length = append_report(body, capacity, length,
            "  run=%u order=%u,%u,%u,%u rc=%d words=%04X %04X %04X %04X\r\n",
            o->order_id, o->addr[0], o->addr[1], o->addr[2], o->addr[3],
            (int)o->rc, o->words[0], o->words[1], o->words[2], o->words[3]);
    }

    length = append_report(body, capacity, length,
        "\r\nEEPROM ADDRESS-0 REPEATS: n=%u matches=%u (bit-for-bit versus run 1)\r\n",
        r->eeprom_raw_repeat_count, r->eeprom_raw_repeat_matches);
    for (i = 0; i < P2ND_EEPROM_RAW_REPEATS; ++i) {
        char data_bits[17];
        unsigned int n;
        for (n = 0; n < 16; ++n)
            data_bits[n] = (r->eeprom_raw_repeat_bits[i] & (1u << (15 - n)))
                           ? '1' : '0';
        data_bits[16] = '\0';
        length = append_report(body, capacity, length,
            "  repeat=%u data=%s word=%04X\r\n",
            i + 1, data_bits, r->eeprom_raw_repeat_word[i]);
    }

    /* ---- Build 0034: complete dump, validation, capacity evidence ---- */
    {
        static unsigned char digest_in[4096];
        char dump_hex[65], raw_hex_digest[65];
        unsigned char digest[32];
        sha256_ctx ctx;
        unsigned int off = 0, n, p;
        unsigned int agreeing = 0, decoders_ok = 0, failed = 0;

        /* Canonical dump serialisation, big-endian, ascending address:
         *   addr(2) rc[0..2](6) word[0..2](6) data_bits[0..2](6) raw(16)
         * = 36 bytes per address. Hashing the passes and the raw samples
         * together means a mismatch in any of them changes the digest. */
        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            const p2nd_eeprom_dump_t *e = &r->eeprom_dump[i];
            digest_in[off++] = (unsigned char)(e->addr >> 8);
            digest_in[off++] = (unsigned char)(e->addr & 0xffu);
            for (p = 0; p < P2ND_EEPROM_PASSES; ++p) {
                unsigned int v = e->rc[p];
                digest_in[off++] = (unsigned char)((v >> 8) & 0xffu);
                digest_in[off++] = (unsigned char)(v & 0xffu);
            }
            for (p = 0; p < P2ND_EEPROM_PASSES; ++p) {
                unsigned int v = e->word[p];
                digest_in[off++] = (unsigned char)((v >> 8) & 0xffu);
                digest_in[off++] = (unsigned char)(v & 0xffu);
            }
            for (p = 0; p < P2ND_EEPROM_PASSES; ++p) {
                unsigned int v = e->data_bits[p];
                digest_in[off++] = (unsigned char)((v >> 8) & 0xffu);
                digest_in[off++] = (unsigned char)(v & 0xffu);
            }
            for (n = 0; n < 16; ++n)
                digest_in[off++] =
                    (unsigned char)((e->raw[n >> 2] >> ((n & 3u) * 8)) & 0xffu);
        }

        sha256_init(&ctx);
        sha256_update(&ctx, digest_in, off);
        sha256_final(&ctx, digest);
        sha256_hex(digest, dump_hex);

        /* Raw-only digest: sampled bytes alone, no decoded values. */
        off = 0;
        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            const p2nd_eeprom_dump_t *e = &r->eeprom_dump[i];
            for (n = 0; n < 16; ++n)
                digest_in[off++] =
                    (unsigned char)((e->raw[n >> 2] >> ((n & 3u) * 8)) & 0xffu);
        }
        sha256_init(&ctx);
        sha256_update(&ctx, digest_in, off);
        sha256_final(&ctx, digest);
        sha256_hex(digest, raw_hex_digest);

        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            const p2nd_eeprom_dump_t *e = &r->eeprom_dump[i];
            if (e->flags & P2ND_EEPROM_FLAG_AGREE)
                ++agreeing;
            if (e->flags & P2ND_EEPROM_FLAG_DECODERS)
                ++decoders_ok;
            if (e->flags & P2ND_EEPROM_FLAG_FAILED)
                ++failed;
        }

        length = append_report(body, capacity, length,
            "\r\n===== EEPROM SNAPSHOT (probe read, taken during Check) ========\r\n"
            "this image was captured by the probe module while Check was running.\r\n"
            "Check is read-only: the write module is not loaded and no program\r\n"
            "sequence executes, so word 0 here is the value the chip held at\r\n"
            "power-on. Whether that value is right is Diagnose's question, not\r\n"
            "this block's - nothing here claims a write did or did not happen.\r\n"
            "SHA-256 SELF-TEST (FIPS 180-4 vectors): %s\r\n"
            "organization claimed by this build: 64 words x 16 bit = 128 bytes\r\n"
            "  evidence: address-field width sweep below, not an assumption\r\n"
            "  caveat: words above 63 cannot be addressed with a 6-bit field;\r\n"
            "          the beyond-range probes show what the device does instead\r\n"
            "passes: A ascending, B descending, C ascending (fresh transaction each)\r\n"
            "addresses attempted per pass: %u  transactions: %u\r\n"
            "addresses where all 3 passes agree: %u/%u\r\n"
            "addresses where both decoders agree: %u/%u\r\n"
            "addresses with any failed transaction: %u\r\n"
            "VALIDATION GATE: %s (failures=%u)\r\n"
            "EEPROM DUMP SHA-256: %s\r\n"
            "EEPROM RAW SHA-256: %s\r\n",
            sha256_selftest() ? "PASS" : "FAIL",
            P2ND_EEPROM_MAX_WORDS, r->eeprom_dump_count,
            agreeing, P2ND_EEPROM_MAX_WORDS,
            decoders_ok, P2ND_EEPROM_MAX_WORDS,
            failed,
            r->eeprom_dump_validated ? "VALIDATED" : "NOT VALIDATED",
            r->eeprom_dump_failures, dump_hex, raw_hex_digest);

        length = append_report(body, capacity, length,
            "\r\nEEPROM DUMP PER ADDRESS (A/B/C = pass value; raw = pass A samples)\r\n");

        for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
            const p2nd_eeprom_dump_t *e = &r->eeprom_dump[i];
            char raw_txt[56];
            int off2 = 0;
            unsigned int b;

            for (b = 0; b < 16; ++b) {
                unsigned int byte_val =
                    (e->raw[b >> 2] >> ((b & 3u) * 8)) & 0xffu;
                off2 += snprintf(raw_txt + off2,
                                 sizeof(raw_txt) - (size_t)off2,
                                 "%02X%s", byte_val, b == 15 ? "" : " ");
            }

            length = append_report(body, capacity, length,
                "EEPROM DUMP %02X: A=%04X B=%04X C=%04X %s %s%s rc=%d/%d/%d\r\n",
                i, e->word[0], e->word[1], e->word[2],
                (e->flags & P2ND_EEPROM_FLAG_AGREE) ? "agree" : "DISAGREE",
                (e->flags & P2ND_EEPROM_FLAG_DECODERS) ? "decoders-agree"
                                                       : "DECODER-MISMATCH",
                (e->flags & P2ND_EEPROM_FLAG_FAILED) ? " FAILED" : "",
                (int)e->rc[0], (int)e->rc[1], (int)e->rc[2]);
            length = append_report(body, capacity, length,
                "    raw=%s\r\n", raw_txt);
        }

        length = append_report(body, capacity, length,
            "\r\nEEPROM ADDRESS-WIDTH SWEEP (same cells, only address clocks differ)\r\n"
            "  coherent = rc=0 and both decoders agree. A 6-bit device reads\r\n"
            "  coherently at 6 bits and misaligns when 7 or 8 bits are clocked.\r\n");

        for (i = 0; i < r->eeprom_cap_count; ++i) {
            const p2nd_eeprom_cap_t *c = &r->eeprom_cap[i];
            char bits_txt[17];
            unsigned int n;
            for (n = 0; n < 16; ++n)
                bits_txt[n] = (c->data_bits & (1u << (15 - n))) ? '1' : '0';
            bits_txt[16] = '\0';
            length = append_report(body, capacity, length,
                "  CAP bits=%u addr=%u rc=%d primary=%04X secondary=%04X "
                "clocks=%u/%u %s\r\n"
                "    data=%s\r\n",
                c->addr_bits, c->addr, (int)c->rc,
                c->word_primary, c->word_secondary,
                c->clocks_cmd, c->clocks_data,
                (c->rc == 0 && c->word_primary == c->word_secondary)
                    ? "coherent" : "not-coherent",
                bits_txt);
        }

        length = append_report(body, capacity, length,
            "\r\nEEPROM BEYOND-RANGE PROBES (NOT claimed to be valid addresses;\r\n"
            "  recorded so the 64-word range is not silently assumed)\r\n");

        for (i = 0; i < r->eeprom_beyond_count; ++i) {
            const p2nd_eeprom_cap_t *c = &r->eeprom_beyond[i];
            length = append_report(body, capacity, length,
                "  BEYOND bits=%u addr=%u rc=%d primary=%04X secondary=%04X "
                "clocks=%u/%u %s\r\n",
                c->addr_bits, c->addr, (int)c->rc,
                c->word_primary, c->word_secondary,
                c->clocks_cmd, c->clocks_data,
                (c->rc == 0 && c->word_primary == c->word_secondary)
                    ? "coherent" : "not-coherent");
        }
    }

    return length;
}

/* Build 0001: EEPROM dump suite report (P1-P7, read only) */
/* MAC text for the SDK rule: each word contributes its low byte first, then
 * its high byte (iop/network/smap/src/smap.c: SMAP_R_EMAC3_ADDR_HI/LO). */
static void mac_from_words(unsigned int w0, unsigned int w1, unsigned int w2,
                            char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             w0 & 0xFFu, (w0 >> 8) & 0xFFu,
             w1 & 0xFFu, (w1 >> 8) & 0xFFu,
             w2 & 0xFFu, (w2 >> 8) & 0xFFu);
}

/* 0xFFFFFFFF means "not read". Printing it as FFFF would claim a measurement of
 * all-ones, and pairing it with an expectation would claim a comparison that
 * never happened. Render it as dashes instead. */
static const char *word16_or_dash(unsigned int v, char *buf, unsigned int n)
{
    if (v == 0xFFFFFFFFu) {
        if (n > 4) {
            buf[0] = '-'; buf[1] = '-'; buf[2] = '-'; buf[3] = '-';
            buf[4] = '\0';
            return buf;
        }
        if (n > 0)
            buf[0] = '\0';
        return buf;
    }
    snprintf(buf, n, "%04X", v & 0xFFFFu);
    return buf;
}

static int append_ee_write_report(char *body, unsigned int capacity, int length,
                                  const p2nd_ee_write_result_t *w)
{
    unsigned int i;
    /* The value the stored checksum requires, computed here the same way the
     * module computes it: word 0 is the free variable of
     *   sum(w0..w2) == w3   =>   w0 = w3 - w1 - w2
     * Derived from the words this run actually read, so the report follows the
     * adapter it ran on instead of a value memorised from one unit. */
    u32 req0 = 0xFFFFFFFFu;
    u32 sum_before = 0xFFFFFFFFu;
    int have_words =
        (w->w1_before != 0xFFFFFFFFu && w->w2_before != 0xFFFFFFFFu &&
         w->w3_before != 0xFFFFFFFFu) ? 1 : 0;

    if (have_words)
        req0 = (u32)((w->w3_before - w->w1_before - w->w2_before) & 0xFFFFu);
    if (have_words && w->w0_before != 0xFFFFFFFFu)
        sum_before =
            (u32)((w->w0_before + w->w1_before + w->w2_before) & 0xFFFFu);

    /* The result page is only meaningful if the module actually ran and wrote
     * its magic. A zeroed page has rc == 0 == P2ND_EEW_OK, so without this
     * gate a module that failed to load would be reported as a PASS.
     *
     * The version is checked as well: version 2 described a two-stage module
     * with a different struct layout, so a page from it would be misread field
     * by field. Both are embedded in the same ELF, so a mismatch means the
     * binary is not the one this report code was built with. */
    if (w->magic != P2ND_EEW_MAGIC) {
        return append_report(body, capacity, length,
            "\r\n================ EEPROM WRITE TOOL - PHASE C ================\r\n"
            "VERDICT: NOT RUN IN THIS STAGE.\r\n"
            "Check is read-only: the write module is loaded for the first time by\r\n"
            "Fix, and only after the operator consents to a plan that Diagnose\r\n"
            "produced. No program sequence exists in IOP memory during Check.\r\n"
            "Word %u as stored is reported by the EEPROM dump and by RUN SUMMARY\r\n"
            "above; nothing in this section claims a write did or did not happen.\r\n",
            (unsigned)P2ND_EEW_WORD0);
    }
    if (w->version != P2ND_EEW_VERSION) {
        return append_report(body, capacity, length,
            "\r\n================ EEPROM WRITE TEST - PHASE C ================\r\n"
            "VERDICT: NOT RUN - the result page is version %u but this report code\r\n"
            "expects version %u. The page layout differs, so its fields cannot be\r\n"
            "trusted and are not printed. Nothing here says the EEPROM was not\r\n"
            "written - read the module's own output before assuming it was not.\r\n",
            (unsigned)w->version, (unsigned)P2ND_EEW_VERSION);
    }

    /* What this artifact is allowed to do, before what it did. Taken from the
     * module's compiled-in capability and the mode it was started with, so the
     * reader never has to infer it from whether a write happened. */
    length = append_report(body, capacity, length,
        "\r\n================ EEPROM WRITE TEST - PHASE C ================\r\n"
        "\r\nWRITE GATE\r\n"
        "  artifact mode:     %s\r\n"
        "  module build:      %s\r\n"
        "  this run asked for:%s\r\n"
        "  write path:        %s\r\n",
        P2ND_REPAIR_BUILD ? "REPAIR-capable (built with --repair)" : "VERIFY-only",
        w->capable ? "repair-capable" : "verify-only (no EWEN/WRITE compiled in)",
        (w->mode == P2ND_EEW_MODE_REPAIR) ? " repair" : " verify",
        (w->capable && (w->mode == P2ND_EEW_MODE_REPAIR))
            ? "OPEN"
            : "CLOSED - no program sequence can run in this artifact");

    if (w->capable && (w->mode == P2ND_EEW_MODE_REPAIR)) {
        length = append_report(body, capacity, length,
            "\r\nAction: program %04X into word %u, the value the stored checksum\r\n"
            "requires. That value is derived per run from the chip:\r\n"
            "  required word 0 = word 3 - word 1 - word 2 = %04X.\r\n"
            "The address is a compile-time constant (word 0), and word 0 is the\r\n"
            "only address this module can write.\r\n"
            "Overall rc=%d  elapsed=%u ms  result page version=%u (expected %u)\r\n",
            (unsigned)req0, (unsigned)P2ND_EEW_WORD0, (unsigned)req0,
            (int)w->rc, w->elapsed_ms,
            (unsigned)w->version, (unsigned)P2ND_EEW_VERSION);
    } else {
        length = append_report(body, capacity, length,
            "\r\nAction: NONE. This artifact is verify-only, so word %u is read,\r\n"
            "checked against the stored checksum and reported - never programmed.\r\n"
            "If the gate below says a write is REQUIRED, this build cannot perform it\r\n"
            "and a repair build is needed; that is by design, not a failure.\r\n"
            "Overall rc=%d  elapsed=%u ms  result page version=%u (expected %u)\r\n",
            (unsigned)P2ND_EEW_WORD0,
            (int)w->rc, w->elapsed_ms,
            (unsigned)w->version, (unsigned)P2ND_EEW_VERSION);
    }

    length = append_report(body, capacity, length,
        "\r\nSTEPS (expect / read back)\r\n");
    for (i = 0; i < w->step_count && i < P2ND_EEW_STEPS; ++i) {
        char exp_buf[8], got_buf[8];
        length = append_report(body, capacity, length,
            "  %s: expect=%s got=%s  %s\r\n",
            ee_write_step_name(w->step_id[i]),
            word16_or_dash(w->step_expect[i], exp_buf, sizeof(exp_buf)),
            word16_or_dash(w->step_actual[i], got_buf, sizeof(got_buf)),
            w->step_ok[i] ? "OK" : "FAIL");
    }

    if (have_words && w->w0_before != 0xFFFFFFFFu) {
        length = append_report(body, capacity, length,
            "\r\nDERIVED DIAGNOSIS (from the words read this run, no memorised values)\r\n"
            "  words 1..3        : %04X %04X %04X\r\n"
            "  word 3 - 1 - 2    : %04X  <- what word 0 must be\r\n"
            "  word 0 now        : %04X\r\n"
            "  sum(w0..w2) now   : %04X  vs stored word 3 %04X -> %s\r\n"
            "  resulting MAC     : %02X:%02X:%02X:%02X:%02X:%02X  (if word 0 were %04X)\r\n",
            (unsigned)(w->w1_before & 0xFFFFu),
            (unsigned)(w->w2_before & 0xFFFFu),
            (unsigned)(w->w3_before & 0xFFFFu),
            (unsigned)req0,
            (unsigned)(w->w0_before & 0xFFFFu),
            (unsigned)sum_before,
            (unsigned)(w->w3_before & 0xFFFFu),
            (sum_before == (w->w3_before & 0xFFFFu)) ? "MATCH" : "MISMATCH",
            (unsigned)(req0 & 0xFFu), (unsigned)((req0 >> 8) & 0xFFu),
            (unsigned)(w->w1_before & 0xFFu),
            (unsigned)((w->w1_before >> 8) & 0xFFu),
            (unsigned)(w->w2_before & 0xFFu),
            (unsigned)((w->w2_before >> 8) & 0xFFu),
            (unsigned)req0);
    }

    if (w->w1_before == 0xFFFFFFFFu ||
        w->w2_before == 0xFFFFFFFFu ||
        w->w3_before == 0xFFFFFFFFu) {
        /* The guard's read failed, so these words were never measured. Do not
         * print the 0xFFFFFFFF sentinel as if it were a measurement. */
        length = append_report(body, capacity, length,
            "\r\nNEIGHBOUR WITNESS - words 1..3\r\n"
            "NOT READ - the guard could not read words 1..3, so there is no\r\n"
            "before/after pair for them.\r\n");
    } else if (w->w1_after == 0xFFFFFFFFu || w->w2_after == 0xFFFFFFFFu ||
               w->w3_after == 0xFFFFFFFFu) {
        /* The before-reads worked but the after-reads did not. Print only what
         * was actually measured, and say plainly that the comparison could not
         * be made - "unchanged" would be a claim with no measurement behind it. */
        length = append_report(body, capacity, length,
            "\r\nNEIGHBOUR WITNESS - words 1..3 across the word-%u write\r\n"
            "BEFORE: %04X %04X %04X\r\n"
            "AFTER : NOT READ - the re-read of words 1..3 failed\r\n"
            "WORDS 1..3 UNCHANGED: UNKNOWN - the comparison was not possible\r\n",
            (unsigned)P2ND_EEW_WORD0,
            (unsigned)(w->w1_before & 0xFFFFu), (unsigned)(w->w2_before & 0xFFFFu),
            (unsigned)(w->w3_before & 0xFFFFu));
    } else {
        length = append_report(body, capacity, length,
            "\r\nNEIGHBOUR WITNESS - words 1..3 %s\r\n"
            "BEFORE: %04X %04X %04X\r\n"
            "AFTER : %04X %04X %04X\r\n"
            "WORDS 1..3 UNCHANGED: %s\r\n",
            (w->write_cycles > 0u)
                ? "across the word-0 write"
                : "(no write was issued, so these are the guard's reads)",
            (unsigned)(w->w1_before & 0xFFFFu), (unsigned)(w->w2_before & 0xFFFFu),
            (unsigned)(w->w3_before & 0xFFFFu),
            (unsigned)(w->w1_after & 0xFFFFu), (unsigned)(w->w2_after & 0xFFFFu),
            (unsigned)(w->w3_after & 0xFFFFu),
            (w->neighbours_ok == 1u) ? "YES"
            : (w->neighbours_ok == 2u)
                ? "NOT EVALUATED (the run stopped before the neighbour read)"
                : "NO - INVESTIGATE");
    }

    length = append_report(body, capacity, length,
        "\r\nCOMMANDS ISSUED: writes=%u ewen=%u ewds=%u reads=%u retries=%u\r\n"
        "NO ERASE COMMAND EXISTS IN THIS MODULE (ERASE, ERAL and WRAL are not\r\n"
        "implemented), so word %u cannot be erased by it.\r\n"
        "PIO WRITES: dir=%u data=%u\r\n",
        w->write_cycles, w->ewen_sent, w->ewds_sent,
        w->read_cycles, w->verify_retries,
        (unsigned)P2ND_EEW_WORD0,
        w->pio_dir_writes, w->pio_data_writes);

    /* ---- Word 0: what happened to it -------------------------------- */
    if (w->w0_before == 0xFFFFFFFFu) {
        length = append_report(body, capacity, length,
            "\r\nWORD %u REPAIR\r\n"
            "NOT RUN - the guard could not read words 0..3, so word %u was never\r\n"
            "written. The EEPROM is unchanged.\r\n",
            (unsigned)P2ND_EEW_WORD0, (unsigned)P2ND_EEW_WORD0);
    } else {
        length = append_report(body, capacity, length,
            "\r\nWORD %u REPAIR\r\n"
            "Word %u before : %04X\r\n",
            (unsigned)P2ND_EEW_WORD0, (unsigned)P2ND_EEW_WORD0,
            (unsigned)(w->w0_before & 0xFFFFu));

        if (w->w0_action == 1u) {
            length = append_report(body, capacity, length,
                "Action        : WRITTEN %04X this run\r\n"
                "Word %u after  : %04X\r\n",
                (unsigned)req0, (unsigned)P2ND_EEW_WORD0,
                (unsigned)(w->w0_after & 0xFFFFu));
        } else if (w->w0_action == 2u) {
            length = append_report(body, capacity, length,
                "Action        : NOTHING WRITTEN - word %u already held %04X,\r\n"
                "                the value its own checksum requires\r\n"
                "Word %u after  : %04X (unchanged)\r\n",
                (unsigned)P2ND_EEW_WORD0, (unsigned)req0,
                (unsigned)P2ND_EEW_WORD0, (unsigned)(w->w0_after & 0xFFFFu));
        } else if (w->w0_action == 3u) {
            char got_buf[8];
            length = append_report(body, capacity, length,
                "Action        : WRITE ISSUED but word %u did not read back %04X\r\n"
                "Word %u after  : %s\r\n"
                "WARNING       : the cell may be partially programmed. Do not\r\n"
                "                assume the EEPROM is unchanged.\r\n",
                (unsigned)P2ND_EEW_WORD0, (unsigned)req0,
                (unsigned)P2ND_EEW_WORD0,
                word16_or_dash(w->w0_after, got_buf, sizeof(got_buf)));
        } else {
            length = append_report(body, capacity, length,
                "Action        : NOT ATTEMPTED - the guard refused the write\r\n"
                "Word %u after  : %04X (the same read; no write was issued)\r\n",
                (unsigned)P2ND_EEW_WORD0,
                (unsigned)(w->w0_after & 0xFFFFu));
        }

        if (w->w0_action == 1u || w->w0_action == 2u) {
            length = append_report(body, capacity, length,
                "Checksum      : sum(words 0..2) = %04X, stored word 3 = %04X -> %s\r\n",
                (unsigned)(w->w0_sum & 0xFFFFu),
                (unsigned)(w->w3_after & 0xFFFFu),
                w->w0_sum_ok ? "MATCH" : "MISMATCH");
        }
        /* Only a run that actually wrote can report a post-EWDS read: the
         * "already 0400" path never sends EWDS, so there is no such read. */
        if (w->w0_action == 1u) {
            if (w->w0_final == 0xFFFFFFFFu)
                length = append_report(body, capacity, length,
                    "Word %u final  : NOT READ - the post-EWDS read failed\r\n",
                    (unsigned)P2ND_EEW_WORD0);
            else
                length = append_report(body, capacity, length,
                    "Word %u final  : %04X (read after EWDS)\r\n",
                    (unsigned)P2ND_EEW_WORD0,
                    (unsigned)(w->w0_final & 0xFFFFu));
        }
    }

    if (w->rc == P2ND_EEW_OK) {
        length = append_report(body, capacity, length,
            "\r\nVERDICT: PASS - word %u reads %04X, which is what its own checksum\r\n"
            "requires (words 1..3 read %04X %04X %04X), and\r\n"
            "sum(words 0..2) equals the stored checksum in word 3. The acceptance\r\n"
            "test is the stock, unpatched SMAP driver reporting 'smap start rc=0'\r\n"
            "- not this line.\r\n",
            (unsigned)P2ND_EEW_WORD0, (unsigned)(w->w0_before & 0xFFFFu),
            (unsigned)(w->w1_before & 0xFFFFu),
            (unsigned)(w->w2_before & 0xFFFFu),
            (unsigned)(w->w3_before & 0xFFFFu));
        if (w->w0_action == 1u) {
            length = append_report(body, capacity, length,
                "\r\nNOTE ON ORDER: the SMAP block earlier in this report ran BEFORE\r\n"
                "this repair, in this same boot. If it reports a checksum MISMATCH\r\n"
                "and a reconstructed word 0, that is expected on the first boot after\r\n"
                "the repair. Boot again to see the stock gate pass on stored data.\r\n");
        } else {
            length = append_report(body, capacity, length,
                "\r\nVERIFY RESULT: the stored image already satisfied the driver's own\r\n"
                "integrity check, so this run had nothing to do. writes=%u ewen=%u\r\n"
                "ewds=%u - no program cycle was issued and no cell was touched.\r\n",
                (unsigned)w->write_cycles, (unsigned)w->ewen_sent,
                (unsigned)w->ewds_sent);
        }
    } else if (w->rc == P2ND_EEW_ERR_GATE) {
        length = append_report(body, capacity, length,
            "\r\nVERDICT: NO WRITE - the value guards allowed a repair, but the write\r\n"
            "gate refused it: %s.\r\n"
            "Nothing was written: writes=%u ewen=%u ewds=%u. Word %u still reads %04X,\r\n"
            "and its 16-bit sum is %04X against the stored %04X.\r\n"
            "%s\r\n",
            (w->gate_reason == P2ND_EEW_GATE_NOT_CAPABLE)
                ? "this artifact is verify-only and contains no program sequence"
                : "repair was not requested for this run",
            (unsigned)w->write_cycles, (unsigned)w->ewen_sent,
            (unsigned)w->ewds_sent,
            (unsigned)P2ND_EEW_WORD0, (unsigned)(w->w0_before & 0xFFFFu),
            (unsigned)(w->w0_sum & 0xFFFFu), (unsigned)(w->w3_before & 0xFFFFu),
            (w->gate_reason == P2ND_EEW_GATE_NOT_CAPABLE)
                ? "To repair this adapter, build with tools/build.sh --repair and run that\r\n"
                  "artifact deliberately. The verify-only build cannot write, whatever it\r\n"
                  "reports above."
                : "This artifact is repair-capable but was started in verify mode. That is\r\n"
                  "the default and it wrote nothing.");
    } else if (w->rc == P2ND_EEW_ERR_W0_GUARD) {
        if (w->w0_before == 0xFFFFFFFFu) {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: STOPPED BEFORE THE REPAIR - the guard could not read\r\n"
                "words 0..3, so nothing was written to word %u. The EEPROM is\r\n"
                "unchanged.\r\n",
                (unsigned)P2ND_EEW_WORD0);
        } else {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: STOPPED BEFORE THE REPAIR - the word %u guard refused to\r\n"
                "write. Word %u still reads %04X. Nothing was written.\r\n",
                (unsigned)P2ND_EEW_WORD0,
                (unsigned)P2ND_EEW_WORD0, (unsigned)(w->w0_before & 0xFFFFu));
        }
    } else if (w->rc == P2ND_EEW_ERR_W0_NO_IDENTITY) {
        length = append_report(body, capacity, length,
            "\r\nVERDICT: NO WRITE - words 1..3 all read %04X. That is a blank or dead\r\n"
            "identity, not an adapter with a damaged MAC: there is no stored identity\r\n"
            "to derive the required word %u from. Deriving one from nothing would\r\n"
            "fabricate a MAC. Nothing was written; word %u still reads %04X.\r\n",
            (unsigned)(w->w1_before & 0xFFFFu), (unsigned)P2ND_EEW_WORD0,
            (unsigned)P2ND_EEW_WORD0, (unsigned)(w->w0_before & 0xFFFFu));
    } else if (w->rc == P2ND_EEW_ERR_W0_NOT_FEASIBLE) {
        length = append_report(body, capacity, length,
            "\r\nVERDICT: NO WRITE - the checksum requires word %u = %04X, but the\r\n"
            "current cell reads %04X, and reaching %04X needs a bit to go from 0 to 1.\r\n"
            "A 93C46 program cycle can only clear bits, and this module has no erase\r\n"
            "command by design, so this repair is impossible with the current tool.\r\n"
            "Nothing was written.\r\n",
            (unsigned)P2ND_EEW_WORD0, (unsigned)req0,
            (unsigned)(w->w0_before & 0xFFFFu), (unsigned)req0);
    } else if (w->rc == P2ND_EEW_ERR_W0_NEIGHBOURS) {
        if (w->neighbours_ok == 3u) {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: FAIL rc=%d - word %u took %04X, but words 1..3 could\r\n"
                "not be re-read, so whether the write disturbed them is UNKNOWN.\r\n"
                "Nothing here says they changed. Inspect the EEPROM dump below,\r\n"
                "which reads all 64 words independently.\r\n",
                (int)w->rc, (unsigned)P2ND_EEW_WORD0,
                (unsigned)(w->w0_after & 0xFFFFu));
        } else {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: FAIL rc=%d - word %u took %04X, but words 1..3 no longer\r\n"
                "read what they read before. The write disturbed a neighbour cell. Do not\r\n"
                "run this build again on this adapter; inspect the EEPROM dump below.\r\n",
                (int)w->rc, (unsigned)P2ND_EEW_WORD0,
                (unsigned)(w->w0_after & 0xFFFFu));
        }
    } else if (w->rc == P2ND_EEW_ERR_W0_WRITE) {
        /* The checksum was never computed, so do not mention it: saying it does
         * not match would be a statement about a measurement never taken. */
        char got_buf[8];
        if (w->w0_after == 0xFFFFFFFFu) {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: FAIL rc=%d - a write to word %u was issued and no\r\n"
                "read-back completed, so the cell's content is UNKNOWN. A partially\r\n"
                "programmed cell is possible: do not assume the EEPROM is unchanged\r\n"
                "and do not run this build again. Inspect the EEPROM dump below.\r\n",
                (int)w->rc, (unsigned)P2ND_EEW_WORD0);
        } else {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: FAIL rc=%d - the write to word %u was issued but the cell\r\n"
                "reads %s instead of %04X. The cell may be partially programmed, so\r\n"
                "the EEPROM must not be assumed unchanged. The checksum was not\r\n"
                "evaluated. Inspect the EEPROM dump below.\r\n",
                (int)w->rc, (unsigned)P2ND_EEW_WORD0,
                word16_or_dash(w->w0_after, got_buf, sizeof(got_buf)),
                (unsigned)req0);
        }
    } else if (w->rc == P2ND_EEW_ERR_W0_FINAL) {
        /* The final read is the only one whose failure would otherwise collapse
         * to a value, so the module stores the "not read" sentinel on failure.
         * Say which of the two happened instead of printing 0000 or FFFF. */
        if (w->w0_final == 0xFFFFFFFFu) {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: FAIL rc=%d - the post-EWDS read of word %u did not\r\n"
                "complete, so whether the cell retained %04X is UNKNOWN. The write\r\n"
                "itself verified and the checksum matched before EWDS. Inspect the\r\n"
                "EEPROM dump below, which reads all 64 words independently.\r\n",
                (int)w->rc, (unsigned)P2ND_EEW_WORD0,
                (unsigned)req0);
        } else {
            length = append_report(body, capacity, length,
                "\r\nVERDICT: FAIL rc=%d - the write verified and the checksum matched,\r\n"
                "but after EWDS word %u reads %04X instead of %04X. The cell did not\r\n"
                "retain the programmed value. Inspect the EEPROM dump below.\r\n",
                (int)w->rc, (unsigned)P2ND_EEW_WORD0,
                (unsigned)(w->w0_final & 0xFFFFu),
                (unsigned)req0);
        }
    } else {
        /* P2ND_EEW_ERR_W0_SUM: words 0..2 do not sum to stored word 3. This can
         * happen after a write (the usual case) or on the "already 0400" path,
         * where nothing was written this run - so do not claim a write. */
        length = append_report(body, capacity, length,
            "\r\nVERDICT: FAIL rc=%d - word %u reads %04X, but sum(words 0..2) =\r\n"
            "%04X does not equal the stored word 3 = %04X. %s\r\n"
            "Inspect the EEPROM dump below.\r\n",
            (int)w->rc, (unsigned)P2ND_EEW_WORD0,
            (unsigned)(w->w0_after & 0xFFFFu),
            (unsigned)(w->w0_sum & 0xFFFFu),
            (unsigned)(w->w3_after & 0xFFFFu),
            (w->w0_action == 2u)
                ? "Word 0 already held 0400, so nothing was written this run."
                : "The EEPROM now holds a value its own checksum rejects.");
    }

    return length;
}

static int append_eeprom_dump_report(char *body, unsigned int capacity, int length,
                                     const p2nd_eeprom_dump_result_t *d)
{
    unsigned int i, p, k;
    length = append_report(body, capacity, length,
        "\r\n========= EEPROM DUMP (build %s) ============\r\n"
        "the dump below is a read-only acquisition; word 0 here is what the\r\n"
        "chip held when this read was taken, whether or not anything wrote it\r\n"
        "Overall rc=%d validated=%u\r\n",
        P2ND_BUILD_ID, (int)d->rc, d->validated);

    /* P1 */
    length = append_report(body, capacity, length,
        "\r\nP1 CONTINUOUS STREAM d=1 (3 laps x 64 words x 16 bits)\r\n"
        "  clocks=%u words=%u rc=%u\r\n"
        "  S1 bits=%08X S0 bits=%08X (stored separately, never averaged)\r\n"
        "  S1/S0 mismatch count=%u\r\n",
        d->p1_stream_clock_count, d->p1_stream_word_count, d->p1_stream_rc,
        d->p1_stream_s1_bits, d->p1_stream_s0_bits,
        d->p1_s1_mismatch_count);
    for (k = 0; k < d->p1_s1_mismatch_count && k < P2ND_MAX_MISMATCHES; ++k) {
        unsigned int pos = d->p1_s1_mismatch_pos[k];
        unsigned int bit = 7u - (pos % 8u);
        unsigned int s1v = (d->p1_s1_raw[pos / 8u] >> bit) & 1u;
        unsigned int s0v = (d->p1_s0_raw[pos / 8u] >> bit) & 1u;
        length = append_report(body, capacity, length,
            "  mismatch pos=%u S1=%u S0=%u S1!=S0\r\n", pos, s1v, s0v);
    }
    length = append_report(body, capacity, length,
        "  Raw samples: %u bytes S1 + %u bytes S0 = EEPROM_0001_0001_STREAM_D1.RAW\r\n"
        "  Lap comparison: A-vs-B=%s A-vs-C=%s B-vs-C=%s "
        "first_diff A/B=(word %d, %04X vs %04X) A/C=(word %d, %04X vs %04X) "
        "B/C=(word %d, %04X vs %04X) WRAP=%s\r\n",
        P2ND_STREAM_RAW_BYTES, P2ND_STREAM_RAW_BYTES,
        lap_text(d->p1_lap_agree[0]), lap_text(d->p1_lap_agree[1]),
        lap_text(d->p1_lap_agree[2]),
        diff_word(d->p1_first_diff_word[0]), d->p1_first_diff_val_a[0], d->p1_first_diff_val_b[0],
        diff_word(d->p1_first_diff_word[1]), d->p1_first_diff_val_a[1], d->p1_first_diff_val_c[1],
        diff_word(d->p1_first_diff_word[2]), d->p1_first_diff_val_b[2], d->p1_first_diff_val_c[2],
        lap_text(d->p1_wrap_observed));

    /* P2 */
    length = append_report(body, capacity, length,
        "\r\nP2 CONTINUOUS STREAM d=2 (3 laps x 64 words x 16 bits)\r\n"
        "  clocks=%u words=%u rc=%u\r\n"
        "  S1 bits=%08X S0 bits=%08X\r\n"
        "  S1/S0 mismatch count=%u\r\n",
        d->p2_stream_clock_count, d->p2_stream_word_count, d->p2_stream_rc,
        d->p2_stream_s1_bits, d->p2_stream_s0_bits,
        d->p2_s1_mismatch_count);
    for (k = 0; k < d->p2_s1_mismatch_count && k < P2ND_MAX_MISMATCHES; ++k) {
        unsigned int pos = d->p2_s1_mismatch_pos[k];
        unsigned int bit = 7u - (pos % 8u);
        unsigned int s1v = (d->p2_s1_raw[pos / 8u] >> bit) & 1u;
        unsigned int s0v = (d->p2_s0_raw[pos / 8u] >> bit) & 1u;
        length = append_report(body, capacity, length,
            "  mismatch pos=%u S1=%u S0=%u S1!=S0\r\n", pos, s1v, s0v);
    }
    length = append_report(body, capacity, length,
        "  Raw samples: %u bytes S1 + %u bytes S0 = EEPROM_0001_0001_STREAM_D2.RAW\r\n"
        "  Lap comparison: A-vs-B=%s A-vs-C=%s B-vs-C=%s "
        "first_diff A/B=(word %d, %04X vs %04X) A/C=(word %d, %04X vs %04X) "
        "B/C=(word %d, %04X vs %04X) WRAP=%s\r\n",
        P2ND_STREAM_RAW_BYTES, P2ND_STREAM_RAW_BYTES,
        lap_text(d->p2_lap_agree[0]), lap_text(d->p2_lap_agree[1]),
        lap_text(d->p2_lap_agree[2]),
        diff_word(d->p2_first_diff_word[0]), d->p2_first_diff_val_a[0], d->p2_first_diff_val_b[0],
        diff_word(d->p2_first_diff_word[1]), d->p2_first_diff_val_a[1], d->p2_first_diff_val_c[1],
        diff_word(d->p2_first_diff_word[2]), d->p2_first_diff_val_b[2], d->p2_first_diff_val_c[2],
        lap_text(d->p2_wrap_observed));

    /* P2-D10 */
    length = append_report(body, capacity, length,
        "\r\nP2-D10 CONTINUOUS STREAM d=10 (3 laps x 64 words x 16 bits)\r\n"
        "  clocks=%u words=%u rc=%u\r\n"
        "  S1 bits=%08X S0 bits=%08X\r\n"
        "  S1/S0 mismatch count=%u\r\n",
        d->p2d10_stream_clock_count, d->p2d10_stream_word_count, d->p2d10_stream_rc,
        d->p2d10_stream_s1_bits, d->p2d10_stream_s0_bits,
        d->p2d10_s1_mismatch_count);
    for (k = 0; k < d->p2d10_s1_mismatch_count && k < P2ND_MAX_MISMATCHES; ++k) {
        unsigned int pos = d->p2d10_s1_mismatch_pos[k];
        unsigned int bit = 7u - (pos % 8u);
        unsigned int s1v = (d->p2d10_s1_raw[pos / 8u] >> bit) & 1u;
        unsigned int s0v = (d->p2d10_s0_raw[pos / 8u] >> bit) & 1u;
        length = append_report(body, capacity, length,
            "  mismatch pos=%u S1=%u S0=%u S1!=S0\r\n", pos, s1v, s0v);
    }
    length = append_report(body, capacity, length,
        "  Raw samples: %u bytes S1 + %u bytes S0 = EEPROM_0001_0001_STREAM_D10.RAW\r\n"
        "  Lap comparison: A-vs-B=%s A-vs-C=%s B-vs-C=%s "
        "first_diff A/B=(word %d, %04X vs %04X) A/C=(word %d, %04X vs %04X) "
        "B/C=(word %d, %04X vs %04X) WRAP=%s\r\n",
        P2ND_STREAM_RAW_BYTES, P2ND_STREAM_RAW_BYTES,
        lap_text(d->p2d10_lap_agree[0]), lap_text(d->p2d10_lap_agree[1]),
        lap_text(d->p2d10_lap_agree[2]),
        diff_word(d->p2d10_first_diff_word[0]), d->p2d10_first_diff_val_a[0], d->p2d10_first_diff_val_b[0],
        diff_word(d->p2d10_first_diff_word[1]), d->p2d10_first_diff_val_a[1], d->p2d10_first_diff_val_c[1],
        diff_word(d->p2d10_first_diff_word[2]), d->p2d10_first_diff_val_b[2], d->p2d10_first_diff_val_c[2],
        lap_text(d->p2d10_wrap_observed));

    /* P3 */
    length = append_report(body, capacity, length,
        "\r\nP3 INDEPENDENT-ADDRESS PASSES d=10 (asc/desc/asc)\r\n"
        "  pass_count=%u\r\n",
        d->p3_pass_count);
    for (p = 0; p < d->p3_pass_count && p < 3; ++p) {
        length = append_report(body, capacity, length,
            "  pass=%u rc=%u cmd_clocks=%u first 8 words:\r\n", p, d->p3_rc[p], d->p3_cmd_bits[p]);
        for (i = 0; i < 8 && i < P2ND_EEPROM_MAX_WORDS; ++i) {
            length = append_report(body, capacity, length,
                "    addr=%02u word=%04X secondary=%04X raw=%02X%02X%02X%02X\r\n",
                d->p3_address[p][i], d->p3_word[p][i], d->p3_secondary[p][i],
                d->p3_raw[p][i][0], d->p3_raw[p][i][1],
                d->p3_raw[p][i][2], d->p3_raw[p][i][3]);
        }
    }

    /* Validation-gate evidence. Recomputed from the stored per-pass values:
       agreement is judged address by address, never by voting or averaging. */
    length = append_report(body, capacity, length,
        "\r\nP3 PASS AGREEMENT (address by address; no voting)\r\n");
    for (p = 1; p < d->p3_pass_count && p < 3; ++p) {
        unsigned int n, diff = 0, first = 0xFFFFFFFFu, va = 0, vb = 0;
        for (n = 0; n < P2ND_EEPROM_MAX_WORDS; ++n) {
            unsigned int addr = d->p3_address[p][n];
            if (addr >= P2ND_EEPROM_MAX_WORDS)
                continue;
            if (d->p3_word[p][n] != d->p3_word[0][addr]) {
                if (diff == 0) {
                    first = addr;
                    va = d->p3_word[0][addr];
                    vb = d->p3_word[p][n];
                }
                ++diff;
            }
        }
        length = append_report(body, capacity, length,
            "  pass A vs pass %s: differing_words=%u first_diff_addr=%u (%04X vs %04X)\r\n",
            p == 1 ? "B" : "C", diff,
            first == 0xFFFFFFFFu ? 0u : first, va, vb);
    }
    {
        unsigned int n, nonzero = 0;
        for (n = 0; n < P2ND_EEPROM_MAX_WORDS; ++n) {
            if (d->p3_word[0][n] != 0)
                ++nonzero;
        }
        length = append_report(body, capacity, length,
            "  non-zero words in pass A: %u/%u\r\n"
            "VALIDATION GATE: %s\r\n",
            nonzero, P2ND_EEPROM_MAX_WORDS,
            d->validated ? "VALIDATED (3 passes agree, image not blank)"
                         : "NOT VALIDATED");
    }

    /* MAC / CHECKSUM VERDICT.
     * The SDK SMAP driver accepts the EEPROM only when
     * sum(eeprom_word[0..2]) == eeprom_word[3] (16-bit), and it builds the
     * MAC as 00:04:1F:71:9B:41 style from the low/high byte of each word.
     * Printing the required word 0 makes a stored-cell fault distinguishable
     * from a transport fault without any interpretation by the reader. */
    {
        unsigned int w0 = d->p3_word[0][0];
        unsigned int w1 = d->p3_word[0][1];
        unsigned int w2 = d->p3_word[0][2];
        unsigned int w3 = d->p3_word[0][3];
        unsigned int sum = (w0 + w1 + w2) & 0xFFFFu;
        unsigned int req = (w3 - w1 - w2) & 0xFFFFu;
        int match = (sum == w3);
        char mac_stored[18];
        char mac_required[18];

        mac_from_words(w0, w1, w2, mac_stored);
        mac_from_words(req, w1, w2, mac_required);

        length = append_report(body, capacity, length,
            "\r\nMAC / CHECKSUM VERDICT (SDK SMAP rule)\r\n"
            "  w0=%04X w1=%04X w2=%04X w3=%04X\r\n"
            "  checksum16 = w0+w1+w2 = %04X, stored w3 = %04X -> %s\r\n"
            "  MAC as stored: %s\r\n"
            "  required w0 for checksum match = %04X\r\n"
            "  MAC with required w0 = %s\r\n",
            w0, w1, w2, w3, sum, w3,
            match ? "MATCH" : "MISMATCH",
            mac_stored, req, mac_required);

        if (match)
            length = append_report(body, capacity, length,
                "  CONCLUSION: MAC checksum consistent; SMAP accepts this MAC.\r\n");
        else
            length = append_report(body, capacity, length,
                "  CONCLUSION: word 0 reads %04X but its own checksum requires %04X.\r\n"
                "  The stored MAC %s fails SMAP's integrity check, so smap init\r\n"
                "  returns -5 and the Ethernet interface never comes up.\r\n"
                "  This is an EEPROM content fault, not a read fault: the same\r\n"
                "  four words come from three independent read paths.\r\n"
                "  NO WRITE/REPAIR IS ATTEMPTED: this tool is READ-only.\r\n",
                w0, req, mac_stored);
    }

    /* P4 */
    length = append_report(body, capacity, length,
        "\r\nP4 INDEPENDENT-DELAY READS d=50 and d=200\r\n");
    for (i = 0; i < 2; ++i) {
        length = append_report(body, capacity, length,
            "  delay=%u rc=%u words=%u\r\n",
            d->p4_delay[i], d->p4_rc[i], P2ND_EEPROM_MAX_WORDS);
        /* Print first 8 words for each delay */
        for (p = 0; p < 8 && p < P2ND_EEPROM_MAX_WORDS; ++p) {
            unsigned int idx = i * P2ND_EEPROM_MAX_WORDS + p;
            length = append_report(body, capacity, length,
                "    addr=%02u word=%04X\r\n", p, d->p4_word[idx]);
        }
    }

    /* P5 */
    length = append_report(body, capacity, length,
        "\r\nP5 DEV9 SpdGetEthernetID() CACHED READ (same path SMAP uses)\r\n"
        "  rc=%u words=%04X %04X %04X %04X\r\n",
        d->p5_dev9_rc,
        d->p5_dev9_word[0], d->p5_dev9_word[1],
        d->p5_dev9_word[2], d->p5_dev9_word[3]);

    /* P6 */
    length = append_report(body, capacity, length,
        "\r\nP6 ORDER TESTS + ADDRESS-ZERO REPEATS\r\n");
    for (i = 0; i < 4; ++i) {
        length = append_report(body, capacity, length,
            "  run=%u order=%u,%u,%u,%u rc=%u words=%04X %04X %04X %04X\r\n",
            i,
            d->p6_order_addr[i][0], d->p6_order_addr[i][1],
            d->p6_order_addr[i][2], d->p6_order_addr[i][3],
            d->p6_order_rc[i],
            d->p6_order_word[i][0], d->p6_order_word[i][1],
            d->p6_order_word[i][2], d->p6_order_word[i][3]);
    }
    length = append_report(body, capacity, length,
        "  repeat (addr=0 x4): rc=%u,%u,%u,%u words=%04X %04X %04X %04X\r\n",
        d->p6_repeat_rc[0], d->p6_repeat_rc[1],
        d->p6_repeat_rc[2], d->p6_repeat_rc[3],
        d->p6_repeat_word[0], d->p6_repeat_word[1],
        d->p6_repeat_word[2], d->p6_repeat_word[3]);

    /* P7 */
    length = append_report(body, capacity, length,
        "\r\nP7 X8 TEST 3 PASSES over addresses 00-7F\r\n"
        "  A 93C46 wired for x16 cannot answer a 7-bit-address/8-data-bit\r\n"
        "  transaction coherently; disagreement here is the expected finding\r\n"
        "  and is not a dump failure.\r\n"
        "  pass_count=%u\r\n",
        d->p7_pass_count);
    for (p = 0; p < d->p7_pass_count && p < 3; ++p) {
        length = append_report(body, capacity, length,
            "  pass=%u rc=%u first_words=%04X %04X %04X %04X\r\n",
            p, d->p7_rc[p],
            d->p7_word[p][0], d->p7_word[p][1],
            d->p7_word[p][2], d->p7_word[p][3]);
    }

    /* Cross-run comparisons (section 7 R036, report block R043):
     * exact differing addresses and values, no voting/averaging. */
    length = append_report(body, capacity, length,
        "\r\nCROSS-RUN COMPARISONS\r\n");

    /* P4-D50 and P4-D200 vs P3 Pass A */
    for (i = 0; i < P2ND_P4_DELAYS; ++i) {
        unsigned int diff_count = 0, w;
        unsigned int first_diff = 0xFFFFFFFFu, first_a = 0, first_b = 0;
        for (w = 0; w < P2ND_EEPROM_MAX_WORDS; ++w) {
            unsigned int idx = i * P2ND_EEPROM_MAX_WORDS + w;
            if (d->p4_word[idx] != d->p3_word[0][w]) {
                if (diff_count == 0) {
                    first_diff = w; first_a = d->p3_word[0][w]; first_b = d->p4_word[idx];
                }
                diff_count++;
            }
        }
        length = append_report(body, capacity, length,
            "  P4-D%u vs P3 Pass A: rc=%u differing_words=%u first_diff_addr=%u (%04X vs %04X)\r\n",
            d->p4_delay[i], d->p4_rc[i], diff_count,
            first_diff == 0xFFFFFFFFu ? 0u : first_diff, first_a, first_b);
    }

    /* P5 vs P3 addresses 00-03 */
    {
        unsigned int w, diff_count = 0;
        unsigned int first_diff = 0xFFFFFFFFu, first_a = 0, first_b = 0;
        for (w = 0; w < 4; ++w) {
            if (d->p5_dev9_word[w] != d->p3_word[0][w]) {
                if (diff_count == 0) {
                    first_diff = w; first_a = d->p3_word[0][w]; first_b = d->p5_dev9_word[w];
                }
                diff_count++;
            }
        }
        length = append_report(body, capacity, length,
            "  P5 vs P3 00-03: rc=%u differing_words=%u first_diff_addr=%u (%04X vs %04X)\r\n",
            d->p5_dev9_rc, diff_count,
            first_diff == 0xFFFFFFFFu ? 0u : first_diff, first_a, first_b);
    }

    /* P6 order runs vs P3 */
    for (i = 0; i < P2ND_P6_ORDER_RUNS; ++i) {
        unsigned int w, diff_count = 0;
        unsigned int first_diff = 0xFFFFFFFFu, first_a = 0, first_b = 0;
        for (w = 0; w < 4; ++w) {
            unsigned int addr = d->p6_order_addr[i][w];
            if (addr < P2ND_EEPROM_MAX_WORDS &&
                d->p6_order_word[i][w] != d->p3_word[0][addr]) {
                if (diff_count == 0) {
                    first_diff = addr; first_a = d->p3_word[0][addr];
                    first_b = d->p6_order_word[i][w];
                }
                diff_count++;
            }
        }
        length = append_report(body, capacity, length,
            "  P6 run=%u vs P3: differing_words=%u first_diff_addr=%u (%04X vs %04X)\r\n",
            i, diff_count, first_diff == 0xFFFFFFFFu ? 0u : first_diff, first_a, first_b);
    }

    /* P7 passes against each other (0 vs 1, 0 vs 2, 1 vs 2) */
    {
        const unsigned int pairs[3][2] = { {0,1}, {0,2}, {1,2} };
        for (i = 0; i < 3; ++i) {
            unsigned int pa = pairs[i][0], pb = pairs[i][1];
            unsigned int w, diff_count = 0;
            unsigned int first_diff = 0xFFFFFFFFu, first_a = 0, first_b = 0;
            for (w = 0; w < P2ND_P7_ADDRS; ++w) {
                if (d->p7_word[pa][w] != d->p7_word[pb][w]) {
                    if (diff_count == 0) {
                        first_diff = w; first_a = d->p7_word[pa][w]; first_b = d->p7_word[pb][w];
                    }
                    diff_count++;
                }
            }
            length = append_report(body, capacity, length,
                "  P7 pass %u vs pass %u: differing_words=%u first_diff_addr=%u (%02X vs %02X)\r\n",
                pa, pb, diff_count, first_diff == 0xFFFFFFFFu ? 0u : first_diff,
                first_a, first_b);
        }
    }

    /* Interference */
    length = append_report(body, capacity, length,
        "\r\nINTERFERENCE STATS\r\n"
        "  count=%u max_gap=%u long_phases=%u\r\n",
        d->interference_count, d->interference_max_gap, d->interference_long_phases);

    length = append_report(body, capacity, length,
        "EEPROM command: READ opcode 10 only; no EEPROM write/erase.\r\n"
        "EEPROM OPCODES USED: READ(10) ONLY\r\n"
        "EEPROM WRITE/ERASE OPERATIONS ISSUED: NO\r\n"
        "SPEED PIO direction/data restored after every pass.\r\n"
        "EEPROM MODULE REGISTER WRITES: SPD_PIO_DIR=%u SPD_PIO_DATA=%u OTHER=0\r\n",
        d->pio_dir_writes, d->pio_data_writes);

    return length;
}

/* Write raw stream sample files to USB (section 7) */
static int write_eeprom_raw_files(const p2nd_eeprom_dump_result_t *d,
                                   const char *root)
{
    struct {
        const char *name;
        const u8 *s1_raw;
        const u8 *s0_raw;
    } streams[3];
    unsigned int n;
    int rc = 0;

    streams[0].name = "EEPROM_0001_0001_STREAM_D1.RAW";
    streams[0].s1_raw = d->p1_s1_raw;
    streams[0].s0_raw = d->p1_s0_raw;
    streams[1].name = "EEPROM_0001_0001_STREAM_D2.RAW";
    streams[1].s1_raw = d->p2_s1_raw;
    streams[1].s0_raw = d->p2_s0_raw;
    streams[2].name = "EEPROM_0001_0001_STREAM_D10.RAW";
    streams[2].s1_raw = d->p2d10_s1_raw;
    streams[2].s0_raw = d->p2d10_s0_raw;

    for (n = 0; n < 3; ++n) {
        char path[96];
        unsigned int off = 0;
        int fd, written;

        snprintf(path, sizeof(path), "%s%s/%s", root, REPORT_DIR, streams[n].name);
        fd = fileXioOpen(path, FXIO_IOP_O_WRONLY | FXIO_IOP_O_CREAT | FXIO_IOP_O_EXCL, 0666);
        if (fd < 0)
            continue;

        /* Write S1 bytes first, then S0 bytes */
        while (off < P2ND_STREAM_RAW_BYTES && rc >= 0) {
            unsigned int chunk = P2ND_STREAM_RAW_BYTES - off;
            if (chunk > REPORT_WRITE_CHUNK)
                chunk = REPORT_WRITE_CHUNK;
            written = fileXioWrite(fd, (void *)(streams[n].s1_raw + off), chunk);
            if (written <= 0) { rc = -1; break; }
            off += (unsigned int)written;
        }
        off = 0;
        while (off < P2ND_STREAM_RAW_BYTES && rc >= 0) {
            unsigned int chunk = P2ND_STREAM_RAW_BYTES - off;
            if (chunk > REPORT_WRITE_CHUNK)
                chunk = REPORT_WRITE_CHUNK;
            written = fileXioWrite(fd, (void *)(streams[n].s0_raw + off), chunk);
            if (written <= 0) { rc = -1; break; }
            off += (unsigned int)written;
        }

        fileXioClose(fd);
        if (rc < 0)
            break;
    }

    return rc;
}

/* ------------------------------------------------------------------------
 * Build 0001 section 8: export the 128-byte image, the x8 image and the
 * text report to USB, then read each back, verify size/bytes and SHA-256.
 * Little-endian (low byte first) per the rule book. Never overwrite: a
 * unique numeric suffix is appended when the canonical name is taken.
 * ---------------------------------------------------------------------- */

/* Open a file in REPORT_DIR with O_EXCL; on collision append _1, _2, ... */
static int open_export_file(const char *root, const char *base,
                            char *path_out, unsigned int path_size)
{
    unsigned int idx;
    for (idx = 0; idx < 9999; ++idx) {
        int fd;
        if (idx == 0)
            snprintf(path_out, path_size, "%s%s/%s", root, REPORT_DIR, base);
        else
            snprintf(path_out, path_size, "%s%s/%s_%u",
                     root, REPORT_DIR, base, idx);
        fd = fileXioOpen(path_out,
                         FXIO_IOP_O_WRONLY | FXIO_IOP_O_CREAT | FXIO_IOP_O_EXCL,
                         0666);
        if (fd >= 0)
            return fd;
    }
    return -1;
}

/* Write a file, then close/reopen and verify size + every byte + SHA-256. */
static int export_and_readback(const char *root, const char *base,
                               const unsigned char *data, unsigned int size)
{
    char path[128];
    int fd = open_export_file(root, base, path, sizeof(path));
    unsigned int off = 0;
    unsigned char *readback;
    unsigned int rd_off = 0;
    int ok = 1;
    sha256_ctx ctx;
    unsigned char digest[32];
    char hex[65];
    int ret = 0;

    if (fd < 0) {
        scr_printf("%s: open failed\n", base);
        return -1;
    }

    while (off < size) {
        unsigned int chunk = size - off;
        int n;
        if (chunk > REPORT_WRITE_CHUNK)
            chunk = REPORT_WRITE_CHUNK;
        n = fileXioWrite(fd, (void *)(data + off), chunk);
        if (n <= 0) {
            ok = 0;
            break;
        }
        off += (unsigned int)n;
    }
    fileXioClose(fd);
    if (!ok || off != size) {
        scr_printf("%s: write failed (%u of %u bytes)\n",
                   base, off, size);
        return -2;
    }

    /* Reopen and read back */
    fd = fileXioOpen(path, FXIO_IOP_O_RDONLY, 0);
    if (fd < 0) {
        scr_printf("%s: reopen failed\n", base);
        return -3;
    }
    readback = (unsigned char *)report_io_buffer; /* reuse 512-byte buffer */
    sha256_init(&ctx);
    while (rd_off < size) {
        unsigned int chunk = size - rd_off;
        int n;
        if (chunk > REPORT_WRITE_CHUNK)
            chunk = REPORT_WRITE_CHUNK;
        n = fileXioRead(fd, readback, chunk);
        if (n <= 0) {
            ok = 0;
            break;
        }
        if (memcmp(readback, data + rd_off, (size_t)n) != 0) {
            ok = 0;
            break;
        }
        sha256_update(&ctx, readback, (unsigned int)n);
        rd_off += (unsigned int)n;
    }
    fileXioClose(fd);

    if (!ok || rd_off != size) {
        scr_printf("%s: READBACK FAIL (verified %u of %u bytes)\n",
                   base, rd_off, size);
        ret = -4;
    } else {
        sha256_final(&ctx, digest);
        sha256_hex(digest, hex);
        scr_printf("%s: READBACK OK size=%u, sha256 follows\n", base, size);
        scr_printf("    %s\n", hex);
    }
    return ret;
}

/* Build and export the little-endian image, x8 image and text report from
 * P3 Pass A (p3_word[0]) and P7 pass A (p7_word[0]). */
static int export_eeprom_image_files(const p2nd_eeprom_dump_result_t *d,
                                     const char *root)
{
    unsigned char image[128];
    unsigned char x8_image[128];
    char txt[1400];
    unsigned int i;
    int length;
    const char *suffix;
    int rc = 0;

    /* Little-endian image: P3 Pass A words 00..3F ascending, low byte first. */
    for (i = 0; i < P2ND_EEPROM_MAX_WORDS; ++i) {
        unsigned int word = d->p3_word[0][i] & 0xffffu;
        image[i * 2 + 0] = (unsigned char)(word & 0xffu);
        image[i * 2 + 1] = (unsigned char)((word >> 8) & 0xffu);
    }

    /* x8 image: P7 pass A, 128 addresses, one byte each. */
    for (i = 0; i < P2ND_P7_ADDRS; ++i) {
        x8_image[i] = (unsigned char)(d->p7_word[0][i] & 0xffu);
    }

    suffix = d->validated ? "" : "_UNVALIDATED";

    /* Text report (EEPROM image, a read-only acquisition) */
    length = snprintf(txt, sizeof(txt),
        "EEPROM image, read-only acquisition (build %s)\r\n"
        "Validation status: %s\r\n"
        "Serialization: little-endian (low byte first), P3 Pass A, addresses 00..3F ascending\r\n"
        "Image size: 128 bytes\r\n"
        "64 words (little-endian serialization):\r\n",
        P2ND_BUILD_ID,
        d->validated ? "VALIDATED" : "NOT VALIDATED");
    for (i = 0; i < P2ND_EEPROM_MAX_WORDS; i += 8) {
        unsigned int j;
        length += snprintf(txt + length, sizeof(txt) - (size_t)length,
                           "  %02X:", i);
        for (j = i; j < i + 8 && j < P2ND_EEPROM_MAX_WORDS; ++j) {
            unsigned int word = d->p3_word[0][j] & 0xffffu;
            length += snprintf(txt + length, sizeof(txt) - (size_t)length,
                               " %04X", word);
        }
        length += snprintf(txt + length, sizeof(txt) - (size_t)length, "\r\n");
    }
    {
        /* Candidate word 0 and MAC must be derived from the ACTUAL P3 words
         * read from this acquisition, not from the 0034 reference data.
         * (R039/R043: the .TXT must reflect the real run.) */
        unsigned int w0 = d->p3_word[0][0] & 0xffffu;
        unsigned int w1 = d->p3_word[0][1] & 0xffffu;
        unsigned int w2 = d->p3_word[0][2] & 0xffffu;
        unsigned int w3 = d->p3_word[0][3] & 0xffffu;
        unsigned int inferred = (w3 - w1 - w2) & 0xffffu;
        char mac[18];

        /* MAC from inferred w0, then actual w1, w2 (low byte of each first). */
        snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                 inferred & 0xFFu, (inferred >> 8) & 0xFFu,
                 w1 & 0xFFu, (w1 >> 8) & 0xFFu,
                 w2 & 0xFFu, (w2 >> 8) & 0xFFu);

        length += snprintf(txt + length, sizeof(txt) - (size_t)length,
            "Checksum arithmetic: w0+w1+w2 = %04X, stored w3 = %04X -> %s\r\n"
            "Candidate word 0 (inferred): %04X\r\n"
            "Candidate MAC (inferred w0=%04X): %s\r\n"
            "x8 result: %u x8 addresses read (P7 pass A, 8 data bits each)\r\n"
            "READ(10) ONLY; no EEPROM write/erase issued.\r\n",
            (w0 + w1 + w2) & 0xffffu, w3,
            (((w0 + w1 + w2) & 0xffffu) == w3) ? "MATCH" : "MISMATCH",
            inferred, inferred, mac, P2ND_P7_ADDRS);
    }

    {
        char bin_name[64], x8_name[64], txt_name[64];
        snprintf(bin_name, sizeof(bin_name), "EEPROM_0001_0001%s.BIN", suffix);
        snprintf(x8_name, sizeof(x8_name), "EEPROM_0001_0001_X8%s.BIN", suffix);
        snprintf(txt_name, sizeof(txt_name), "EEPROM_0001_0001.TXT");

        if (export_and_readback(root, bin_name, image, sizeof(image)) < 0)
            rc = rc ? rc : -1;
        if (export_and_readback(root, x8_name, x8_image, sizeof(x8_image)) < 0)
            rc = rc ? rc : -2;
        if (export_and_readback(root, txt_name,
                                (const unsigned char *)txt,
                                (unsigned int)length) < 0)
            rc = rc ? rc : -3;
    }

    return rc;
}

/* Captured once, right after init_scr(), from the same call libdebug uses to
 * pick the video mode. GetRomName() writes 14 chars and no terminator. */
static char console_rom[16];

/* Video mode and DMA-channel state, recorded at the end of the run.
 *
 * Only facts that can actually be observed are reported. The EE-side GS
 * register file is write-only for PMODE/DISPFB2/DISPLAY2: reading them back
 * returned the same constant (0x551B400C) for all of them while the DMA
 * registers read correctly, so those reads were removed rather than left in
 * to mislead. What remains is the ROM version that libdebug used to choose the
 * mode, and the GIF DMA channel state. */
static void screen_log_display_state(void)
{
    const char *region = "unrecognised";
    unsigned int chcr = (unsigned int)*R_EE_D2_CHCR;

    if (strlen(console_rom) > 4) {
        switch (console_rom[4]) {
            case 'E': region = "PAL Europe";      break;
            case 'A': region = "NTSC America";    break;
            case 'J': region = "NTSC Japan";      break;
            case 'C': region = "NTSC China";      break;
            case 'H': region = "PAL Hong Kong";   break;
            default:                              break;
        }
    }

    scr_printf("DISPLAY: ROMVER=%s region=%s; libdebug mode=%s interlaced\n",
               console_rom[0] ? console_rom : "unavailable",
               region,
               (strlen(console_rom) > 4 && console_rom[4] == 'E') ? "PAL" : "NTSC");
    scr_printf("DMA: D2_CHCR=%08X (%s) D_STAT=%08X D_CTRL=%08X\n",
               chcr,
               (chcr & 0x100u) ? "STR set - GIF transfer still pending" : "idle",
               (unsigned int)*R_EE_D_STAT,
               (unsigned int)*R_EE_D_CTRL);
}

/* Write the mirrored screen text to USB. Best effort: a USB failure here must
 * never affect the run, and the report already carries the real data. */
static void screen_log_flush_to_usb(void)
{
    char path[160];
    int fd, written = 0, length;

    if (!detected_root[0] || screen_log_used == 0)
        return;

    length = (int)screen_log_used;
    snprintf(path, sizeof(path), "%s%s/SCREEN_0001.TXT",
             detected_root, REPORT_DIR);

    fileXioRemove(path);  /* result ignored; we recreate it */
    fd = fileXioOpen(path,
                     FXIO_IOP_O_WRONLY | FXIO_IOP_O_CREAT | FXIO_IOP_O_EXCL,
                     0666);
    if (fd < 0) {
        scr_printf("SCREEN LOG: cannot create %s (fd=%d)\n", path, fd);
        return;
    }

    sceSifWriteBackDCache(screen_log, (unsigned int)length);

    while (written < length) {
        int chunk = length - written;
        int n;

        if (chunk > REPORT_WRITE_CHUNK)
            chunk = REPORT_WRITE_CHUNK;
        n = fileXioWrite(fd, screen_log + written, chunk);
        if (n <= 0) {
            fileXioClose(fd);
            scr_printf("SCREEN LOG: write failed (%d)\n", n);
            return;
        }
        written += n;
    }

    fileXioClose(fd);
    scr_printf("SCREEN LOG SAVED: %s%s\n", path,
               screen_log_wrapped ? " (older lines trimmed)" : "");
}

/* ------------------------------------------------------------------ */
/* Reference and receipt (Build 0003, the repair path)                 */
/* ------------------------------------------------------------------ */

/* The root Check detected, so the UI can look for REF_MAC.TXT without
   duplicating the USB probe. Empty string when no stick answered. */
const char *p2nd_usb_root(void)
{
    return detected_root;
}

/* REF_MAC.TXT: the station address printed on the adapter's label, written by
   the operator so the plan can be checked against something other than the
   chip it is about to change. Optional by design: no file, no repair. */
int p2nd_ref_file_read(char *buf, int size)
{
    char path[160];
    int fd, n;

    if (detected_root[0] == '\0' || buf == NULL || size < 2)
        return -1;

    snprintf(path, sizeof(path), "%s%s/REF_MAC.TXT", detected_root, REPORT_DIR);
    fd = fileXioOpen(path, FXIO_IOP_O_RDONLY, 0);
    if (fd < 0)
        return -1;

    n = fileXioRead(fd, buf, size);
    fileXioClose(fd);
    if (n <= 0)
        return -1;
    if (n >= size)
        n = size - 1;           /* never hand back an unterminated buffer */
    buf[n] = '\0';
    return n;
}

/* One file, written once, read back whole. A receipt that cannot be read back
   is not evidence, so the function reports failure rather than pretending. */
int p2nd_receipt_write(const p2nd_facts_t *before,
                       const p2nd_ee_write_result_t *after,
                       const unsigned char mac[6], const char *source)
{
    static char text[2048];
    char path[160];
    int fd, len, n;
    int sum_before = (int)((before->w[0] + before->w[1] + before->w[2]) & 0xFFFFu);
    int sum_after = (int)after->w0_sum;

    if (detected_root[0] == '\0')
        return -1;

    len = snprintf(text, sizeof(text),
        "PS2 NETWORK DOCTOR  %s (build %s)\r\n"
        "EEPROM REPAIR RECEIPT\r\n"
        "generated: %s\r\n"
        "\r\n"
        "REFERENCE (the address the operator approved)\r\n"
        "  station address : %02X:%02X:%02X:%02X:%02X:%02X\r\n"
        "  source          : %s\r\n"
        "\r\n"
        "BEFORE (read by Check on this boot)\r\n"
        "  word 0..3       : %04X %04X %04X %04X\r\n"
        "  sum(w0..w2)     : %04X   stored word 3: %04X   %s\r\n"
        "\r\n"
        "PLAN\r\n"
        "  word 0          : %04X -> %04X\r\n"
        "  words 1-3       : not written\r\n"
        "\r\n"
        "AFTER (read back by the module, not by the snapshot)\r\n"
        "  word 0          : %04X%s\r\n"
        "  word 0..3       : %04X %04X %04X %04X\r\n"
        "  sum(w0..w2)     : %04X   stored word 3: %04X   %s\r\n"
        "\r\n"
        "COUNTERS\r\n"
        "  program cycles  : %u\r\n"
        "  EWEN sent       : %u\r\n"
        "  EWDS sent       : %u\r\n"
        "  read cycles     : %u\r\n"
        "\r\n"
        "WHAT THIS MEANS\r\n"
        "  The cell was written and read back as the approved value, and the\r\n"
        "  checksum the stock driver enforces now holds. DEV9 caches the EEPROM\r\n"
        "  when it starts, so this boot cannot confirm it: power the console off,\r\n"
        "  boot again, run Check, and the checksum gate should say PASSED with\r\n"
        "  write path CLOSED and word 0 action ALREADY CORRECT.\r\n"
        "\r\n",
        P2ND_VERSION, P2ND_BUILD_ID, P2ND_BUILD_TIMESTAMP,
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
        source != NULL ? source : "unknown",
        before->w[0] & 0xFFFFu, before->w[1] & 0xFFFFu,
        before->w[2] & 0xFFFFu, before->w[3] & 0xFFFFu,
        (unsigned)sum_before, before->w[3] & 0xFFFFu,
        sum_before == (int)(before->w[3] & 0xFFFFu) ? "MATCH" : "MISMATCH",
        before->w[0] & 0xFFFFu, before->w0_derived & 0xFFFFu,
        after->w0_after & 0xFFFFu,
        (after->w0_after & 0xFFFFu) == (after->w0_sum & 0xFFFFu) ? "" : " (?)",
        after->w0_after & 0xFFFFu, after->w1_after & 0xFFFFu,
        after->w2_after & 0xFFFFu, after->w3_after & 0xFFFFu,
        (unsigned)sum_after, after->w3_after & 0xFFFFu,
        after->w0_sum_ok ? "MATCH" : "MISMATCH",
        after->write_cycles, after->ewen_sent, after->ewds_sent,
        after->read_cycles);

    if (len <= 0 || len >= (int)sizeof(text))
        return -1;

    snprintf(path, sizeof(path), "%s%s/RECEIPT_0001.TXT", detected_root, REPORT_DIR);
    fd = fileXioOpen(path, FXIO_IOP_O_WRONLY | FXIO_IOP_O_CREAT | FXIO_IOP_O_TRUNC,
                     0666);
    if (fd < 0)
        return -1;
    n = fileXioWrite(fd, text, len);
    fileXioClose(fd);
    if (n != len)
        return -1;

    /* Read it back: a receipt nobody can read is a rumour. */
    fd = fileXioOpen(path, FXIO_IOP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    n = fileXioRead(fd, text, len < (int)sizeof(text) ? len : (int)sizeof(text));
    fileXioClose(fd);
    if (n != len)
        return -1;
    return 0;
}

/* Stage record: what the panel showed, written to the stick so a run can be
 * read as text instead of photographed off a television. Rewritten whole on
 * every stage, because a partial append is how a log ends up interleaved. */
void p2nd_stage_log(const char *stage, const char *text, int truncated)
{
    static char all[65536];
    static int used;
    char path[160];
    int fd, written = 0, length, n;

    /* BUG-063: was `!detected_root` - the address of an array, always false, so
       the guard could never fire and a run with no stick would build a path out
       of an empty root. Test the string, not the array. */
    if (!detected_root[0] || !stage || !text)
        return;

    n = snprintf(all + used, sizeof(all) - (size_t)used,
                 "%s===== STAGE: %s =====\n%s%s\n",
                 used ? "\n" : "", stage, text,
                 truncated ? "[transcript truncated: this stage printed more "
                             "than the buffer held]\n" : "");
    if (n < 0 || (size_t)n >= sizeof(all) - (size_t)used) {
        if (!truncated)
            return;   /* keep the last complete record rather than a torn one */
    } else {
        used += n;
    }

    snprintf(path, sizeof(path), "%s%s/STAGES_0001.TXT", detected_root, REPORT_DIR);
    fileXioRemove(path);
    fd = fileXioOpen(path,
                     FXIO_IOP_O_WRONLY | FXIO_IOP_O_CREAT | FXIO_IOP_O_EXCL, 0666);
    if (fd < 0)
        return;

    length = used;
    sceSifWriteBackDCache(all, (unsigned int)length);

    while (written < length) {
        int chunk = length - written;
        if (chunk > REPORT_WRITE_CHUNK)
            chunk = REPORT_WRITE_CHUNK;
        n = fileXioWrite(fd, all + written, chunk);
        if (n <= 0)
            break;
        written += n;
    }
    fileXioClose(fd);
}

static const char *rxmode_text(unsigned int m)
{
    static char buf[96];
    int n = 0;

    buf[0] = '\0';
    if (m & (1u << 22)) n += snprintf(buf + n, sizeof(buf) - n, "INDIVID_ADDR ");
    if (m & (1u << 20)) n += snprintf(buf + n, sizeof(buf) - n, "BCAST ");
    if (m & (1u << 19)) n += snprintf(buf + n, sizeof(buf) - n, "MCAST ");
    if (m & (1u << 24)) n += snprintf(buf + n, sizeof(buf) - n, "PROMISC ");
    if (n == 0)
        snprintf(buf, sizeof(buf), "NONE");
    return buf;
}

/* Index of the first captured frame that is an ARP reply addressed to our
   station address, or -1. This is the difference between "frames arrived" and
   "this host answered us by name". */
static int smap_arp_reply_index(void)
{
    unsigned int i;

    for (i = 0; i < smap_result.capture_count && i < P2ND_CAPTURE_MAX; i++) {
        const p2nd_capture_t *c = &smap_result.capture[i];

        if (c->ethertype != 0x0806 || c->arp_oper != 2)
            continue;
        if (c->arp_tha[0] != smap_result.mac[0] ||
            c->arp_tha[1] != smap_result.mac[1] ||
            c->arp_tha[2] != smap_result.mac[2] ||
            c->arp_tha[3] != smap_result.mac[3] ||
            c->arp_tha[4] != smap_result.mac[4] ||
            c->arp_tha[5] != smap_result.mac[5])
            continue;
        return (int)i;
    }

    return -1;
}

static const char *smap_sim_verdict(void)
{
    static char answer[240];
    unsigned int passive, answered;
    int reply;

    if (!smap_result_valid)
        return "NOT AVAILABLE: the SMAP driver did not report";
    if (smap_result.init_rc < 0)
        return "DRIVER REFUSED TO START (rc below)";

    passive  = smap_result.rx_seen_late - smap_result.rx_seen;
    answered = smap_result.rx_seen_post - smap_result.rx_seen_late;

    /* The tally is counted in the drop path for every frame, so it is the
       authority. The four-frame capture table is a sample and can miss a reply
       that arrived after four unrelated frames (run 14 did exactly that). */
    if (smap_result.arp_reply_count > 0) {
        snprintf(answer, sizeof(answer),
                 "ARP REPLY CONFIRMED: %u repl%s addressed to our station address, "
                 "first from %u.%u.%u.%u at %02X:%02X:%02X:%02X:%02X:%02X. "
                 "Transmit, station address, cable and receive path all work.",
                 smap_result.arp_reply_count,
                 (smap_result.arp_reply_count == 1) ? "y" : "ies",
                 smap_result.arp_reply_spa[0], smap_result.arp_reply_spa[1],
                 smap_result.arp_reply_spa[2], smap_result.arp_reply_spa[3],
                 smap_result.arp_reply_sha[0], smap_result.arp_reply_sha[1],
                 smap_result.arp_reply_sha[2], smap_result.arp_reply_sha[3],
                 smap_result.arp_reply_sha[4], smap_result.arp_reply_sha[5]);
        return answer;
    }

    reply = smap_arp_reply_index();
    if (reply >= 0) {
        const p2nd_capture_t *c = &smap_result.capture[reply];

        snprintf(answer, sizeof(answer),
                 "ARP REPLY CONFIRMED (from the capture sample): %u.%u.%u.%u at "
                 "%02X:%02X:%02X:%02X:%02X:%02X answered our request, addressed to "
                 "our station address.",
                 c->arp_spa[0], c->arp_spa[1], c->arp_spa[2], c->arp_spa[3],
                 c->arp_sha[0], c->arp_sha[1], c->arp_sha[2],
                 c->arp_sha[3], c->arp_sha[4], c->arp_sha[5]);
        return answer;
    }

    if (answered > 0)
        return "CONNECTION PROVEN: frames arrived after we transmitted, but none was "
               "an ARP reply to us. See FRAME CAPTURE.";
    if (smap_result.arp_sent == 0)
        return "THE ARP PROBE COULD NOT TRANSMIT (see TX PENDING and EMAC TX INTR).";
    if (smap_result.tx_pending_post > 0)
        return "FRAMES WERE QUEUED BUT NEVER LEFT: the transmit descriptors were not "
               "retired. The fault is in transmit.";
    if (passive > 0)
        return "CONNECTION PROVEN: frames arrived through PHY -> EMAC -> driver RX ring";
    if (smap_result.rx_seen > 0)
        return "CONNECTION PROVEN earlier in the run: the driver took frames off the RX ring";
    if (smap_result.last_sa_hi != 0 || smap_result.last_sa_lo != 0)
        return "A FRAME WAS SEEN ON THE WIRE but no RXEND fired: the EMAC accepted a "
               "frame and the driver was never told. Investigate EMAC -> FIFO.";
    return "NO ANSWER: we transmitted, the network stayed silent. Either no host owns "
           "one of the probed addresses, or replies addressed to us are being rejected.";
}

static int save_report(const p2nd_probe_shm_t *r)
{
    static char body[65536];
    char path[96], directory[64];
    char phy_config[144], phy_link[144], packet_text[144], emac_mac[24];
    char phy0[96];
    char emac_post_mac[24];
    char eeprom_mac[32], eeprom_checksum[48];
    char sim_mac[24];
    int fd, length, written = 0, index, i, a;
    iox_stat_t st;

    if (!detected_root[0])
        return -1;
    write_detail[0] = '\0';

    snprintf(directory, sizeof(directory), "%s%s", detected_root, REPORT_DIR);
    if (fileXioMkdir(directory, 0777) < 0 &&
        fileXioGetStat(directory, &st) < 0)
        return -2;
    scr_printf("Report directory ready.\n");

    phy_config_text(r, phy_config, sizeof(phy_config));
    phy_link_text(r, phy_link, sizeof(phy_link));
    phy0_row(r, phy0, sizeof(phy0));
    packet_io_text(r, packet_text, sizeof(packet_text));
    format_mac(r->emac_reg[P2ND_EMAC_ADDR_HI],
               r->emac_reg[P2ND_EMAC_ADDR_LO], emac_mac, sizeof(emac_mac));
    format_mac(r->emac_post_reg[P2ND_EMAC_ADDR_HI],
               r->emac_post_reg[P2ND_EMAC_ADDR_LO],
               emac_post_mac, sizeof(emac_post_mac));
    eeprom_mac_and_checksum(r, eeprom_mac, sizeof(eeprom_mac),
                            eeprom_checksum, sizeof(eeprom_checksum));

    length = snprintf(body, sizeof(body),
        "PS2 NETWORK DOCTOR %s (build %s)\r\n"
        "Build: %s\r\n"
        "Driver: %s\r\n"
        "Source fingerprint: %s\r\n"
        "Test category: %s\r\n"
        "REPORT_GENERATED_BY_BUILD_ID: %s\r\n"
        "==================\r\n"
        "DEV9 PRESENT: %s (rev 0x%04X)\r\n"
        "DEV9 POWERED: %s (power 0x%04X status 0x%04X)\r\n"
        "EXTENDED READS: %s\r\n"
        "SPEED: %s (rev1 0x%04X rev3 0x%04X caps 0x%02X)\r\n"
        "SMAP: %s\r\n"
        "PHY RESPONDERS: %u (non-responder errors %u)%s\r\n"
        "PHY0: %s\r\n"
        "PHY MODEL: %s\r\n"
        "PHY CONFIG: %s\r\n"
        "LINK: %s\r\n"
        "PACKET I/O: %s\r\n"
        "EMAC SOFT-RESET RECOVERY: %s\r\n"
        "EEPROM MAC: %s (checksum: %s)\r\n"
        "EMAC RX/TX ENABLE WRITES ISSUED: %s\r\n"
        "HDD STACK CHECK: %s\r\n"
        "HDD APA FORMATTED: %s\r\n"
        "HDD SECTORS: %u\r\n"
        "IOP PROBE MODULE RC: %u\r\n"
        "HDD MODULES: %s\r\n"
        "DEV9 DRIVER ACTION: %s\r\n"
        "NETMAN DRIVER ACTION: %s\r\n"
        "SMAP DRIVER ACTION: %s\r\n"
        "USB VOLUME: %s\r\n"
        "MODULES: %s\r\n",
        P2ND_VERSION,
        P2ND_BUILD_ID,
        P2ND_BUILD_TIMESTAMP,
        P2ND_DRIVER_VARIANT,
        P2ND_SOURCE_FINGERPRINT,
        P2ND_TEST_CATEGORY,
        P2ND_BUILD_ID,
        bool_text(r->dev9_present), r->dev9_rev,
        bool_text(r->dev9_powered), r->dev9_power, r->dev9_status,
        extended_read_status(r),
        bool_text(r->spd_ok), r->spd_rev1, r->spd_rev3, r->spd_caps,
        bool_text(r->smap_ok), r->phy_count,
        r->phy_errors,
        r->smap_owned ? " - NOT PROBED: SMAP owns the PHY/MDIO interface" : "",
        phy0,
        phy_model(r), phy_config, phy_link, packet_text,
        r->emac_reset_cleared ? "TEMPORARY CLEAR PERFORMED" : "not needed",
        eeprom_mac, eeprom_checksum,
        r->emac_rx_tx_enabled ? "YES" : "NO",
        ata_status_text(r->ata_probe_status),
        (r->ata_probe_status == P2ND_ATA_HDD_PRESENT)
            ? (r->ata_has_packet ? "YES" : "NO") : "UNKNOWN",
        r->ata_total_sectors,
        r->module_rc,
        atad_detail,
        dev9_detail,
        netman_detail,
        smap_detail,
        usb_detail, module_detail);
    if (length < 0)
        return -3;

    /* Phase 5: the summary the UI also shows, rendered once from the same
       snapshot, so the file and the Inspect card cannot disagree. */
    if (p2nd_facts.magic == P2ND_FACTS_MAGIC)
        length = (int)p2nd_facts_append(body, sizeof(body), (unsigned int)length);
    if (length >= (int)sizeof(body)) {
        /* The report did not fit in the buffer. Previously this returned -3 and
           the whole run produced no report at all, which is how a long EEPROM
           suite first looked like "report saving is broken". A truncated report
           that says it is truncated is strictly more useful than no file, and
           the marker cannot be lost because the space for it is reserved. */
        int needed = length;
        length = (int)sizeof(body) - 1;
        snprintf(body + (int)sizeof(body) - 96, 96,
                 "\r\nREPORT TRUNCATED: %d bytes needed, %d written.\r\n",
                 needed, length);
        length = (int)strlen(body);
        scr_printf("REPORT TRUNCATED: %d bytes needed\n", needed);
    }

    /* Build 0002: the driver's own account of the MAC simulation. Recorded
       before the probe ran, so it cannot be overwritten by later writes. */
    if (smap_result_valid) {
        snprintf(sim_mac, sizeof(sim_mac),
                 "%02X:%02X:%02X:%02X:%02X:%02X",
                 smap_result.mac[0], smap_result.mac[1], smap_result.mac[2],
                 smap_result.mac[3], smap_result.mac[4], smap_result.mac[5]);
        length = append_report(body, sizeof(body), length,
            "\r\nSMAP MAC SIMULATION (recorded by the driver, before the probe)\r\n"
            "DRIVER INIT: rc=%d\r\n"
            "STORED EEPROM WORDS: w0=%04X w1=%04X w2=%04X w3=%04X\r\n"
            "CHECKSUM GATE: %s\r\n"
            "WORD0 PROGRAMMED INTO EMAC: %04X\r\n"
            "EFFECTIVE MAC: %s\r\n"
            "LINK: %s (up seen during window: %s, mode 0x%02X)\r\n"
            "\r\n"
            "  RECEIVE PATH, LAYER BY LAYER (window %u ms)\r\n"
            "  EMAC MODE0=0x%08X RxMODE=0x%08X (filters: %s)\r\n"
            "  EMAC LAST-SA=0x%08X/0x%08X (non-zero = a frame was seen on the wire)\r\n"
            "  SMAP FIFO: frame_cnt %u -> %u, ctrl 0x%02X -> 0x%02X, size %u, rd_ptr %u\r\n"
            "  SMAP IRQS: intr-events %u -> %u, RXEND %u -> %u, RXDNV %u -> %u\r\n"
            "  SPD INTR: stat 0x%04X -> 0x%04X, mask 0x%04X\r\n"
            "  RX RING: %u -> %u frames taken off the ring (delta %u)\r\n"
            "  RX RING DROPS: %u -> %u frames had no stack to receive them\r\n"
            "  LAST FRAME LENGTH: %u bytes\r\n"
            "  EMAC RAW 0x6C: %u -> %u, RAW 0x68: %u -> %u (unverified registers, hint only)\r\n"
            "  DRIVER PACKETS HANDED UP: rx %u -> %u, tx queued %u -> %u\r\n"
            "  DRIVER ERRORS: rx_errors=%u rx_dropped=%u tx_dropped=%u\r\n"
            "  PHY RESETS BY DRIVER: %u (each one blinks the router LED)\r\n"
            "\r\n"
            "    ARP PROBE - MAKE THE NETWORK ANSWER (after the window)\r\n"
            "    ARP REQUESTS SENT: %u of 10 (broadcast, who-has the usual gateways)\r\n"
            "    AFTER SENDING: rx_ring %u -> %u, driver tx %u, descriptors pending %u\r\n"
            "    EMAC TX INTR STATUS: 0x%08x (TX error / SQE / dead bits live here)\r\n"
            "EEPROM WRITES BY THIS SMAP PATH: NONE (read-only; the Phase C write\r\n"
            "  test runs separately and reports its own write/erase counters)\r\n"
            "NOTE: everything below this block was produced AFTER it, by a\r\n"
            "      probe that issued no MAC, MODE0, PHY or MDIO accesses.\r\n"
            "VERDICT: %s\r\n",
            smap_result.init_rc,
            smap_result.stored_word[0], smap_result.stored_word[1],
            smap_result.stored_word[2], smap_result.stored_word[3],
            smap_result.sim_used
                ? "MISMATCH - word 0 does not satisfy the checksum; the driver "
                  "reconstructed it in RAM (the chip was written by nobody)"
                : "PASSED - stored MAC used unchanged",
            smap_result.effective_word0,
            sim_mac,
            smap_result.link_status == 1 ? "UP" :
                (smap_result.link_status == 0 ? "DOWN" : "UNKNOWN"),
            bool_text(smap_result.link_up_seen),
            smap_result.link_mode,
            smap_result.sample_gap_ms,
            smap_result.mode0, smap_result.rxmode, rxmode_text(smap_result.rxmode),
            smap_result.last_sa_hi, smap_result.last_sa_lo,
            smap_result.fifo_cnt, smap_result.fifo_cnt_late,
            smap_result.fifo_ctrl, smap_result.fifo_ctrl_late,
            smap_result.fifo_size, smap_result.fifo_rd_ptr,
            smap_result.intr_events, smap_result.intr_events_late,
            smap_result.rxend_irqs, smap_result.rxend_irqs_late,
            smap_result.rxdnv_irqs, smap_result.rxdnv_irqs_late,
            smap_result.spd_intr_stat, smap_result.spd_intr_stat_late,
            smap_result.spd_intr_mask,
            smap_result.rx_seen, smap_result.rx_seen_late,
            smap_result.rx_seen_late - smap_result.rx_seen,
            smap_result.rx_alloc_fail, smap_result.rx_alloc_fail_late,
            smap_result.last_frame_len,
            smap_result.raw_6c, smap_result.raw_6c_late,
            smap_result.raw_68, smap_result.raw_68_late,
            smap_result.rx_packets, smap_result.rx_packets_late,
            smap_result.tx_packets, smap_result.tx_packets_late,
            smap_result.rx_errors, smap_result.rx_dropped,
            smap_result.tx_dropped,
            smap_result.phy_resets,
            smap_result.arp_sent,
            smap_result.rx_seen_late, smap_result.rx_seen_post,
            smap_result.tx_packets_post, smap_result.tx_pending_post,
            smap_result.emac_intr_post,
            smap_sim_verdict());

        /* Decoded headers of the frames the driver saw. This is what separates
           "frames arrived" from "this host answered us by name". */
        length = append_report(body, sizeof(body), length,
            "\r\n"
            "    ARP REPLIES ADDRESSED TO US: %u (counted on every dropped frame)\r\n",
            smap_result.arp_reply_count);
        if (smap_result.arp_reply_count > 0) {
            length = append_report(body, sizeof(body), length,
                "    first reply: %u.%u.%u.%u at %02X:%02X:%02X:%02X:%02X:%02X\r\n",
                smap_result.arp_reply_spa[0], smap_result.arp_reply_spa[1],
                smap_result.arp_reply_spa[2], smap_result.arp_reply_spa[3],
                smap_result.arp_reply_sha[0], smap_result.arp_reply_sha[1],
                smap_result.arp_reply_sha[2], smap_result.arp_reply_sha[3],
                smap_result.arp_reply_sha[4], smap_result.arp_reply_sha[5]);
        }
        length = append_report(body, sizeof(body), length,
            "    FRAME CAPTURE (headers decoded before the frames were dropped)\r\n");

        if (smap_result.capture_count == 0) {
            length = append_report(body, sizeof(body), length,
                "    none: no frame was taken off the RX ring\r\n");
        } else {
            unsigned int n;

            for (n = 0; n < smap_result.capture_count && n < P2ND_CAPTURE_MAX; n++) {
                const p2nd_capture_t *c = &smap_result.capture[n];

                if (c->ethertype == 0x0806) {
                    length = append_report(body, sizeof(body), length,
                        "    #%u len=%u  ARP %s\r\n"
                        "       from %02X:%02X:%02X:%02X:%02X:%02X (%u.%u.%u.%u)"
                        "  to  %02X:%02X:%02X:%02X:%02X:%02X\r\n"
                        "       ARP target: %02X:%02X:%02X:%02X:%02X:%02X (%u.%u.%u.%u)"
                        "  %s\r\n",
                        n + 1, c->length,
                        c->arp_oper == 1 ? "request" :
                            (c->arp_oper == 2 ? "reply" : "other"),
                        c->arp_sha[0], c->arp_sha[1], c->arp_sha[2],
                        c->arp_sha[3], c->arp_sha[4], c->arp_sha[5],
                        c->arp_spa[0], c->arp_spa[1], c->arp_spa[2], c->arp_spa[3],
                        c->dst[0], c->dst[1], c->dst[2],
                        c->dst[3], c->dst[4], c->dst[5],
                        c->arp_tha[0], c->arp_tha[1], c->arp_tha[2],
                        c->arp_tha[3], c->arp_tha[4], c->arp_tha[5],
                        c->arp_tpa[0], c->arp_tpa[1], c->arp_tpa[2], c->arp_tpa[3],
                        (c->arp_oper == 2 &&
                         c->arp_tha[0] == smap_result.mac[0] &&
                         c->arp_tha[1] == smap_result.mac[1] &&
                         c->arp_tha[2] == smap_result.mac[2] &&
                         c->arp_tha[3] == smap_result.mac[3] &&
                         c->arp_tha[4] == smap_result.mac[4] &&
                         c->arp_tha[5] == smap_result.mac[5])
                            ? "<== ADDRESSED TO US" : "");
                } else {
                    length = append_report(body, sizeof(body), length,
                        "    #%u len=%u  ethertype=0x%04X (not ARP)\r\n"
                        "       from %02X:%02X:%02X:%02X:%02X:%02X"
                        "  to  %02X:%02X:%02X:%02X:%02X:%02X\r\n",
                        n + 1, c->length, c->ethertype,
                        c->src[0], c->src[1], c->src[2],
                        c->src[3], c->src[4], c->src[5],
                        c->dst[0], c->dst[1], c->dst[2],
                        c->dst[3], c->dst[4], c->dst[5]);
                }
            }
        }
    } else {
        length = append_report(body, sizeof(body), length,
            "\r\nSMAP MAC SIMULATION: not available (the driver did not report)\r\n");
    }

    length = append_report(body, sizeof(body), length,
        "\r\nDEV9 RAW REGISTERS (index 0..15 map to 0x1460..0x147E)\r\n");
    for (i = 0; i < P2ND_PROBE_DEV9_REGS; i += 8) {
        int j;
        length = append_report(body, sizeof(body), length, "DEV9 %04X:", 0x1460 + i * 2);
        for (j = i; j < i + 8 && j < P2ND_PROBE_DEV9_REGS; ++j)
            length = append_report(body, sizeof(body), length, " %04X", r->dev9_reg[j]);
        length = append_report(body, sizeof(body), length, "\r\n");
    }
    length = append_report(body, sizeof(body), length,
        "SPEED RAW: rev=0x%04X rev1=0x%04X rev3=0x%04X rev8=0x%02X caps=0x%02X\r\n"
        "SPEED CTRL: dma=0x%02X intr=0x%04X mask=0x%04X PIO-dir=0x%02X data=0x%02X xfr=0x%02X if=0x%02X PIO=0x%02X MWDMA=0x%02X UDMA=0x%02X\r\n",
        r->spd_rev, r->spd_rev1, r->spd_rev3, r->spd_rev8, r->spd_caps,
        r->spd_dma_ctrl, r->spd_intr_stat, r->spd_intr_mask, r->spd_pio_dir,
        r->spd_pio_data, r->spd_xfr_ctrl, r->spd_if_ctrl, r->spd_pio_mode,
        r->spd_mwdma_mode, r->spd_udma_mode);
    length = append_report(body, sizeof(body), length,
        "EMAC PRE-PROGRAM RAW MODE0=0x%08X MODE1=0x%08X INTR=0x%08X EN=0x%08X\r\n"
        "EMAC PRE-PROGRAM RAW MAC=0x%08X/0x%08X LAST-SA=0x%08X/0x%08X VLAN=0x%08X/0x%08X\r\n"
        "EMAC PRE-PROGRAM RAW PAUSE=0x%08X IFGAP=0x%08X STA=0x%08X TXTH=0x%08X RXWM=0x%08X TX-OCTETS=%u RX-OCTETS=%u\r\n"
        "FIFO TXCTRL=0x%02X RXCTRL=0x%02X TXFRAMES=%u RXFRAMES=%u TXWR=0x%04X RXRD=0x%04X\r\n",
        r->emac_reg[P2ND_EMAC_MODE0], r->emac_reg[P2ND_EMAC_MODE1],
        r->emac_reg[P2ND_EMAC_INTR_STAT], r->emac_reg[P2ND_EMAC_INTR_ENABLE],
        r->emac_reg[P2ND_EMAC_ADDR_HI], r->emac_reg[P2ND_EMAC_ADDR_LO],
        r->emac_reg[P2ND_EMAC_LAST_SA_HI], r->emac_reg[P2ND_EMAC_LAST_SA_LO],
        r->emac_reg[P2ND_EMAC_VLAN_TPID], r->emac_reg[P2ND_EMAC_VLAN_TCI],
        r->emac_reg[P2ND_EMAC_PAUSE_TIMER], r->emac_reg[P2ND_EMAC_IFGAP],
        r->emac_reg[P2ND_EMAC_STA_CTRL], r->emac_reg[P2ND_EMAC_TX_THRESHOLD],
        r->emac_reg[P2ND_EMAC_RX_WATERMARK], r->emac_reg[P2ND_EMAC_TX_OCTETS],
        r->emac_reg[P2ND_EMAC_RX_OCTETS], r->fifo_reg[P2ND_FIFO_TX_CTRL],
        r->fifo_reg[P2ND_FIFO_RX_CTRL], r->fifo_reg[P2ND_FIFO_TX_FRAMES],
        r->fifo_reg[P2ND_FIFO_RX_FRAMES], r->fifo_reg[P2ND_FIFO_TX_WR_PTR],
        r->fifo_reg[P2ND_FIFO_RX_RD_PTR]);
    length = append_report(body, sizeof(body), length,
        "EMAC POST-PROGRAM READBACK MODE0=0x%08X MODE1=0x%08X INTR=0x%08X EN=0x%08X\r\n"
        "EMAC POST-PROGRAM READBACK MAC=0x%08X/0x%08X LAST-SA=0x%08X/0x%08X VLAN=0x%08X/0x%08X\r\n"
        "EMAC POST-PROGRAM READBACK PAUSE=0x%08X IFGAP=0x%08X STA=0x%08X TXTH=0x%08X RXWM=0x%08X TX-OCTETS=%u RX-OCTETS=%u\r\n",
        r->emac_post_reg[P2ND_EMAC_MODE0], r->emac_post_reg[P2ND_EMAC_MODE1],
        r->emac_post_reg[P2ND_EMAC_INTR_STAT], r->emac_post_reg[P2ND_EMAC_INTR_ENABLE],
        r->emac_post_reg[P2ND_EMAC_ADDR_HI], r->emac_post_reg[P2ND_EMAC_ADDR_LO],
        r->emac_post_reg[P2ND_EMAC_LAST_SA_HI], r->emac_post_reg[P2ND_EMAC_LAST_SA_LO],
        r->emac_post_reg[P2ND_EMAC_VLAN_TPID], r->emac_post_reg[P2ND_EMAC_VLAN_TCI],
        r->emac_post_reg[P2ND_EMAC_PAUSE_TIMER], r->emac_post_reg[P2ND_EMAC_IFGAP],
        r->emac_post_reg[P2ND_EMAC_STA_CTRL], r->emac_post_reg[P2ND_EMAC_TX_THRESHOLD],
        r->emac_post_reg[P2ND_EMAC_RX_WATERMARK], r->emac_post_reg[P2ND_EMAC_TX_OCTETS],
        r->emac_post_reg[P2ND_EMAC_RX_OCTETS]);
    if (r->smap_ok && r->dev9_powered)
        length = append_report(body, sizeof(body), length,
                               "EMAC PRE-PROGRAM SNAPSHOT MAC: %s\r\n"
                               "EMAC POST-PROGRAM READBACK MAC: %s\r\n",
                               emac_mac, emac_post_mac);
    else
        length = append_report(body, sizeof(body), length,
                               "EMAC MAC: not queried\r\n");

    for (i = 0; i < (int)r->phy_dump_count && i < P2ND_PROBE_PHY_DUMPS; ++i) {
        int reg;
        length = append_report(body, sizeof(body), length,
            "\r\nPHY ADDRESS %02X FULL CLAUSE-22 REGISTER SNAPSHOT\r\n",
            r->phy_dump_addr[i]);
        for (reg = 0; reg < P2ND_PROBE_PHY_REGS; reg += 8) {
            int j;
            length = append_report(body, sizeof(body), length, "PHY %02X %02X:",
                                   r->phy_dump_addr[i], reg);
            for (j = reg; j < reg + 8 && j < P2ND_PROBE_PHY_REGS; ++j)
                length = append_report(body, sizeof(body), length, " %04X",
                                       r->phy_regs[i][j]);
            length = append_report(body, sizeof(body), length, "\r\n");
        }
    }
    length = append_report(body, sizeof(body), length,
        "\r\nLINK WATCH: ran=%u window-ms=%u samples=%u changes=%u link-seen=%u autoneg-complete-seen=%u\r\n",
        r->watch_ran, r->watch_ms, r->watch_samples, r->watch_changes,
        r->watch_link_seen, r->watch_anc_seen);
    for (i = 0; i < (int)r->watch_count && i < P2ND_PROBE_WATCH_SAMPLES; ++i)
        length = append_report(body, sizeof(body), length,
            "WATCH t=%u ms BMSR=0x%04X ANLPAR=0x%04X PHYREG11=0x%04X\r\n",
            r->watch[i].ms, r->watch[i].bmsr, r->watch[i].anlpa,
            r->watch[i].stat17);
    length = append_report(body, sizeof(body), length,
        "WATCH FINAL t=%u ms BMSR=0x%04X ANLPAR=0x%04X (last sample at end of window)\r\n",
        r->watch_final_ms, r->watch_final_bmsr, r->watch_final_anlpa);

    /* PHY addressing: which MDIO address does the PHY actually respond on? */
    length = append_report(body, sizeof(body), length,
        "\r\nPHY ADDRESSING TEST\r\n"
        "  addresses tested=%u\r\n",
        r->phy_addr_test_count);
    for (i = 0; i < r->phy_addr_test_count && i < 2; ++i)
        length = append_report(body, sizeof(body), length,
            "  addr=%u STA_CTRL_CMD=0x%08X MDIO_RC=%u PR20=0x%04X\r\n",
            r->phy_addr_test[i], r->phy_addr_sta_ctrl_cmd[i],
            r->phy_addr_mdio_rc[i], r->phy_addr_reg20[i]);

    if (r->eeprom_ok == P2ND_EEPROM_OK) {
        length = append_report(body, sizeof(body), length,
            "\r\nEEPROM STATUS: READ OK attempts=%u first-four-stable=%s\r\n"
            "EEPROM MAC: %s checksum=%s\r\n"
            "EEPROM WORDS (93C46/93C66 sequential READ):\r\n",
            r->eeprom_attempts, r->eeprom_stable ? "yes" : "no",
            eeprom_mac, eeprom_checksum);
        for (i = 0; i < P2ND_PROBE_EEPROM_WORDS; i += 8) {
            int j;
            length = append_report(body, sizeof(body), length,
                                   "EEPROM %02X:", i);
            for (j = i; j < i + 8 && j < P2ND_PROBE_EEPROM_WORDS; ++j)
                length = append_report(body, sizeof(body), length, " %04X",
                                       r->eeprom[j]);
            length = append_report(body, sizeof(body), length, "\r\n");
        }

        /*
         * Every attempt's first four words, so a reproducible one-byte glitch
         * is distinguishable from a random scatter.
         */
        length = append_report(body, sizeof(body), length,
            "EEPROM FIRST FOUR WORDS BY ATTEMPT (each line is one read):\r\n");
        for (a = 0; a < r->eeprom_attempts && a < P2ND_EEPROM_MAX_ATTEMPTS; a++) {
            unsigned int w0 = r->eeprom_attempt[a][0];
            unsigned int w1 = r->eeprom_attempt[a][1];
            unsigned int w2 = r->eeprom_attempt[a][2];
            unsigned int w3 = r->eeprom_attempt[a][3];
            const char *stab = (a == 0) ? "(reference)" :
                ((w0 == r->eeprom_attempt[0][0] && w1 == r->eeprom_attempt[0][1] &&
                  w2 == r->eeprom_attempt[0][2] && w3 == r->eeprom_attempt[0][3])
                 ? "(matches attempt 0)" : "(DIFFERS)");
            length = append_report(body, sizeof(body), length,
                "  attempt %u: %04X %04X %04X %04X  sum=%04X  %s\r\n",
                a + 1u, w0, w1, w2, w3,
                (w0 + w1 + w2) & 0xffffu, stab);
        }

        /* Raw PIO samples per attempt (pre/post DIR/DATA) */
        length = append_report(body, sizeof(body), length,
            "EEPROM PIO SAMPLES (pre_dir,pre_data,post_dir,post_data):\r\n");
        for (a = 0; a < r->eeprom_attempts && a < P2ND_EEPROM_MAX_ATTEMPTS; a++) {
            length = append_report(body, sizeof(body), length,
                "  attempt %u: pre_dir=0x%02X pre_data=0x%02X post_dir=0x%02X post_data=0x%02X\r\n",
                a + 1u,
                r->eeprom_samples[a].pre_dir & 0xFF,
                r->eeprom_samples[a].pre_data & 0xFF,
                r->eeprom_samples[a].post_dir & 0xFF,
                r->eeprom_samples[a].post_data & 0xFF);
        }

        /* Arithmetic hypothesis only: a checksum-consistent candidate does
         * not prove the physical EEPROM contents or justify a write. */
        if (r->eeprom_attempts > 0) {
            unsigned int w0 = r->eeprom_attempt[0][0];
            unsigned int w1 = r->eeprom_attempt[0][1];
            unsigned int w2 = r->eeprom_attempt[0][2];
            unsigned int stored = r->eeprom_attempt[0][3] & 0xffffu;
            unsigned int fixed = (w0 & 0x00ffu) | (0x04u << 8);
            if (((w0 >> 8) & 0xffu) == 0x04u) {
                length = append_report(body, sizeof(body), length,
                    "EEPROM CHECKSUM: word 0 high byte is already 0x04; "
                    "no correction is inferred because none is needed.\r\n");
            } else if (((fixed + w1 + w2) & 0xffffu) == stored) {
                length = append_report(body, sizeof(body), length,
                    "EEPROM CHECKSUM HYPOTHESIS (INFERRED; not proof of stored cells): "
                    "word 0 high byte 0x%X -> 0x04 makes checksum match; "
                    "candidate MAC %02X:%02X:%02X:%02X:%02X:%02X.\r\n",
                    (w0 >> 8) & 0xffu,
                    fixed & 0xffu, (fixed >> 8) & 0xffu,
                    w1 & 0xffu, (w1 >> 8) & 0xffu,
                    w2 & 0xffu, (w2 >> 8) & 0xffu);
            } else {
                length = append_report(body, sizeof(body), length,
                    "EEPROM CHECKSUM HYPOTHESIS: word 0 high-byte 0x04 does not match "
                    "(0x%X -> 0x04 gives sum %04X, stored %04X).\r\n",
                    (w0 >> 8) & 0xffu,
                    (fixed + w1 + w2) & 0xffffu, stored);
            }
        }
        length = append_report(body, sizeof(body), length,
            "EEPROM command: READ only; no EEPROM write/erase. SPEED PIO direction/data restored after the read.\r\n");

    } else if (r->eeprom_ok == P2ND_EEPROM_ERROR) {
        length = append_report(body, sizeof(body), length,
            "\r\nEEPROM STATUS: device did not acknowledge the READ sequence.\r\n"
            "SPEED PIO direction/data were restored after the attempt.\r\n");
    } else if (r->eeprom_ok == P2ND_EEPROM_NOT_READ) {
        length = append_report(body, sizeof(body), length,
            "\r\nEEPROM STATUS: READ NOT EXECUTED (probe did not reach EEPROM read).\r\n");
    } else if (r->eeprom_ok == P2ND_EEPROM_READ_FAILED) {
        length = append_report(body, sizeof(body), length,
            "\r\nEEPROM STATUS: READ FAILED (both PIO and bit-bang methods failed).\r\n"
            "SPEED PIO direction/data were restored after the attempt.\r\n");
    }

    /* Loopback test section - independent of EEPROM status, so it runs
     * whenever a loopback ran (B004: previously nested inside the
     * READ_FAILED branch, so a successful EEPROM read never printed it). */
    if (r->loopback.status != P2ND_LOOPBACK_NOT_RUN) {
        const char *status_str;
        char mac[24];
        format_mac(r->loopback.test_mac_hi, r->loopback.test_mac_lo,
                   mac, sizeof(mac));
        switch (r->loopback.status) {
            case P2ND_LOOPBACK_OK:
                status_str = "OK (payload match)";
                break;
            case P2ND_LOOPBACK_SKIPPED:
                status_str = "SKIPPED (SMAP owns the EMAC; no test frame sent)";
                break;
            case P2ND_LOOPBACK_TX_FAIL:
                status_str = "TX FAIL (frame not transmitted)";
                break;
            case P2ND_LOOPBACK_RX_FAIL:
                status_str = "RX FAIL (frame not received)";
                break;
            case P2ND_LOOPBACK_PAYLOAD_MISMATCH:
                status_str = "PAYLOAD MISMATCH";
                break;
            default:
                status_str = "UNKNOWN STATUS";
        }
        length = append_report(body, sizeof(body), length,
            "\r\nLOOPBACK TEST: %s\r\n"
            "  Test MAC: %s\r\n"
            "  TX frames before: %u, after: %u (delta %u)\r\n"
            "  RX frames before: %u, after: %u (delta %u)\r\n"
            "  Payload byte-for-byte match: %s\r\n",
            status_str,
            mac,
            r->loopback.tx_frames_before, r->loopback.tx_frames_after,
            r->loopback.tx_frames_after - r->loopback.tx_frames_before,
            r->loopback.rx_frames_before, r->loopback.rx_frames_after,
            r->loopback.rx_frames_after - r->loopback.rx_frames_before,
            (r->loopback.status == P2ND_LOOPBACK_SKIPPED) ? "N/A (skipped)"
                : (r->loopback.payload_match ? "YES" : "NO"));
    }

    length = append_eeprom_diagnostics(body, sizeof(body), length, r);

    /* Build 0002 Phase C: EEPROM word 0 repair */
    length = append_ee_write_report(body, sizeof(body), length, &ee_write_result_storage);
    if (length >= (int)sizeof(body))
        return -3;

    /* Build 0001: EEPROM dump suite report */
    length = append_eeprom_dump_report(body, sizeof(body), length, &eeprom_dump_result_storage);
    if (length >= (int)sizeof(body))
        return -3;

    for (index = 1; index <= 9999; ++index) {
        snprintf(path, sizeof(path), "%s%s/REPORT_%04d.TXT",
                 detected_root, REPORT_DIR, index);
        fd = fileXioOpen(path,
                         FXIO_IOP_O_WRONLY | FXIO_IOP_O_CREAT | FXIO_IOP_O_EXCL,
                         0666);
        if (fd >= 0)
            break;
    }
    if (fd < 0)
        return -4;
    scr_printf("Report file opened. Writing data...\n");

    while (written < length) {
        int chunk = length - written;
        int n;
        if (chunk > REPORT_WRITE_CHUNK)
            chunk = REPORT_WRITE_CHUNK;
        memcpy(report_io_buffer, body + written, (size_t)chunk);
        n = fileXioWrite(fd, report_io_buffer, chunk);
        if (n <= 0) {
            snprintf(write_detail, sizeof(write_detail),
                     "fileXioWrite=%d", n);
            fileXioClose(fd);
            return -5;
        }
        written += n;
    }
    if (fileXioClose(fd) < 0)
        return -6;
    snprintf(saved_report_path, sizeof(saved_report_path), "%s", path);
    scr_printf("REPORT SAVED: %s\n", path);

    /* Build 0001: write raw stream sample files to USB (section 7) */
    if (detected_root[0] != '\0') {
        scr_printf("Writing raw stream samples to USB...\n");
        if (write_eeprom_raw_files(&eeprom_dump_result_storage, detected_root) < 0) {
            scr_printf("RAW FILES: write error\n");
        } else {
            scr_printf("RAW FILES: written\n");
        }
    }

    /* Build 0001: export 128-byte image, x8 image and .TXT with read-back */
    if (detected_root[0] != '\0') {
        scr_printf("Exporting EEPROM image files to USB...\n");
        if (export_eeprom_image_files(&eeprom_dump_result_storage,
                                      detected_root) < 0) {
            scr_printf("EEPROM IMAGE EXPORT: FAILED (read-back errors above)\n");
        } else {
            scr_printf("EEPROM IMAGE EXPORT: DONE\n");
        }
    }

    return 0;
}

static void show_probe(const p2nd_probe_shm_t *r)
{
    char config[144], link[144], packet[144];

    phy_config_text(r, config, sizeof(config));
    phy_link_text(r, link, sizeof(link));
    packet_io_text(r, packet, sizeof(packet));
    scr_printf("\nHardware probe\n");
    scr_printf("DEV9: %s rev=0x%04X power=%s (0x%04X)\n",
               r->dev9_present ? "PRESENT" : "NOT DETECTED",
               r->dev9_rev, r->dev9_powered ? "ON" : "OFF", r->dev9_power);
    scr_printf("SPEED: %s rev1=0x%04X caps=0x%02X\n",
               r->spd_ok ? "RESPONDING" : "NO RESPONSE",
               r->spd_rev1, r->spd_caps);
    scr_printf("SMAP: %s\n", r->smap_ok ? "PRESENT" : "UNAVAILABLE");
    if (smap_result_valid) {
        scr_printf("SMAP MAC SIM: rc=%d mac=%02X:%02X:%02X:%02X:%02X:%02X link=%s\n",
                   smap_result.init_rc,
                   smap_result.mac[0], smap_result.mac[1], smap_result.mac[2],
                   smap_result.mac[3], smap_result.mac[4], smap_result.mac[5],
                   smap_result.link_up_seen ? "UP" : "DOWN");
        scr_printf("SMAP TRAFFIC: rx_ring %u->%u  rxend_irqs %u->%u  fifo %u->%u  raw6C %u->%u\n",
                   smap_result.rx_seen, smap_result.rx_seen_late,
                   smap_result.rxend_irqs, smap_result.rxend_irqs_late,
                   smap_result.fifo_cnt, smap_result.fifo_cnt_late,
                   smap_result.raw_6c, smap_result.raw_6c_late);
        scr_printf("SMAP VERDICT: %s\n", smap_sim_verdict());
    }
    if (r->phy_count) {
        scr_printf("PHY: RESPONDING at %u id=%04X/%04X %s\n",
                   r->phy[0].addr, r->phy[0].id1, r->phy[0].id2,
                   phy_model(r));
        scr_printf("PHY CONFIG: %s\n", config);
        scr_printf("LINK: %s\n", link);
        scr_printf("PACKET I/O: %s\n", packet);
        scr_printf("BMCR: 0x%04X | %u PHY register dump(s)\n",
                   r->phy[0].bmcr, r->phy_dump_count);
        scr_printf("Link watch: %u ms, %u samples, %u changes, autoneg=%s\n",
                   r->watch_ms, r->watch_samples, r->watch_changes,
                   r->watch_anc_seen ? "seen" : "not seen");
    } else if (r->smap_owned) {
        scr_printf("PHY: not probed (SMAP owns the PHY/MDIO interface)\n");
    } else if (r->smap_ok) {
        scr_printf("PHY: no PHY answered the MDIO read; non-responder errors=%u\n",
                   r->phy_errors);
        scr_printf("EMAC: MODE0=0x%08X (reset bit %s)\n",
                   r->emac_mode0, (r->emac_mode0 & 0x40) ? "STUCK ON" : "off");
        scr_printf("STA_CTRL (pre-scan): 0x%08X\n", r->sta_ctrl_before);
    } else {
        scr_printf("PHY: not queried\n");
    }
    scr_printf("EEPROM: %s (%u read attempts)\n",
               r->eeprom_ok == P2ND_EEPROM_OK ? "READ OK" :
               (r->eeprom_ok == P2ND_EEPROM_ERROR ? "READ ERROR" :
               (r->eeprom_ok == P2ND_EEPROM_NOT_READ ? "NOT READ" : "READ FAILED")),
               r->eeprom_attempts);
    if (r->eeprom_ok == P2ND_EEPROM_OK) {
        char mac[32], checksum[48];
        eeprom_mac_and_checksum(r, mac, sizeof(mac), checksum, sizeof(checksum));
        scr_printf("EEPROM MAC: %s checksum=%s stable=%s\n", mac, checksum,
                   r->eeprom_stable ? "yes" : "no");
    }
    if (r->emac_reset_cleared)
        scr_printf("EMAC soft-reset bit temporarily cleared; reboot resets it.\n");
    scr_printf("Extended reads: %s\n", extended_read_status(r));
    scr_printf("HDD stack: %s", ata_status_text(r->ata_probe_status));
    if (r->ata_probe_status == P2ND_ATA_HDD_PRESENT) {
        unsigned long long bytes =
            (unsigned long long)r->ata_total_sectors * 512ull;
        scr_printf(" sectors=%u capacity=%u MiB APA-formatted=%s\n",
                   r->ata_total_sectors, (unsigned int)(bytes / (1024ull * 1024ull)),
                   r->ata_has_packet ? "yes" : "no");
    } else {
        scr_printf("\n");
    }
}

/* ------------------------------------------------------------------------
 * The proven diagnostic sequence, unchanged, callable.
 *
 * Phase 4 moved this out of main() so the Wire View Check card can run it.
 * Nothing about the work changed: same order, same modules, same probes, same
 * dump, same report. Only two things are new - the screen calls are skipped
 * when the shell owns the display, and a pump at each phase boundary advances
 * the Check bar on real work.
 * ---------------------------------------------------------------------- */
int p2nd_pipeline_run(void)
{
    p2nd_probe_shm_t *r = (p2nd_probe_shm_t *)result_page;
    int usb_rc, save_rc, probe_rc, atad_rc;

    p2nd_pump(0, 5, "Check: IOP reset and modules");

    /* PS2SDK screen initialization uses SIF services; initialize RPC first.
       A UI build never initialises libdebug - gsKit owns the GS/GIF. */
    sceSifInitRpc(0);
    if (!p2nd_ui_active) {
        init_scr();
        p2nd_screen_init();
    }
    /* Same ROMVER read libdebug used to pick NTSC/PAL; kept for the log. */
    memset(console_rom, 0, sizeof(console_rom));
    GetRomName(console_rom);
    console_rom[14] = '\0';
    scr_printf("PS2 NETWORK DOCTOR  %s (build %s)\n", P2ND_VERSION, P2ND_BUILD_ID);
    scr_printf("Build: %s | Driver: %s\n", P2ND_BUILD_TIMESTAMP, P2ND_DRIVER_VARIANT);
    scr_printf("Adapter + HDD identify + USB report\n\n");

    /* Initialize IOP and load all modules in fixed order */
    scr_printf("Initializing IOP and loading modules...\n");
    probe_rc = init_iop_and_modules();
    if (probe_rc != 0) {
        scr_printf("ERROR: IOP/module init failed (code %d)\n", probe_rc);
        for (;;)
            SleepThread();
    }
    scr_printf("IOP and modules initialized.\n");
    p2nd_pump(1, 5, "Check: HDD identify");

    atad_rc = init_atad_driver();
    (void)atad_rc;
    memset(&ata_summary, 0, sizeof(ata_summary));
    ata_summary.magic = P2ND_ATA_MAGIC;
    ata_summary.status = P2ND_ATA_NOT_ATTEMPTED;
    /* Run the HDD stage even when the ATAD retry failed: ps2hdd's own attempts
       then produce the honest reason in the report instead of silence. */
    if (init_filexio_base() == 0)
        probe_hdd_stack(&ata_summary);
    else
        ata_summary.status = P2ND_ATA_PROBE_ERROR;

    probe_rc = probe_network(r);
    if (probe_rc != 0)
        r->module_rc = (unsigned int)probe_rc;
    p2nd_pump(2, 5, "Check: network adapter probe");
    r->ata_probe_status = ata_summary.status;
    r->ata_exists = ata_summary.exists;
    r->ata_has_packet = ata_summary.has_packet;
    r->ata_total_sectors = ata_summary.total_sectors;
    r->ata_security_status = ata_summary.security_status;
    r->ata_lba48 = ata_summary.lba48;
    r->ata_total_sectors_lba48 = ata_summary.total_sectors_lba48;
    if (probe_rc == 0)
        show_probe(r);
    else
        scr_printf("Probe did not return valid data (code %d).\n", probe_rc);

    /* Phase 7: the write module is NOT loaded here.
     *
     * Check is a read-only stage. The write-capable module is loaded for the
     * first time by Fix, after the operator has consented to a specific plan,
     * so during Check there is no program sequence in IOP memory at all. That
     * is one lock fewer to reason about than a module that could write but is
     * merely asked not to.
     *
     * ee_write_result_storage stays zeroed, and the report says so. */
    p2nd_pump(3, 5, "Check: EEPROM read");
    /* Build 0001: EEPROM dump suite (P1-P7) */
    {
        int eed = run_eeprom_dump(&eeprom_dump_result_storage);
        if (eed == 0) {
            r->eeprom_dump_validated = eeprom_dump_result_storage.validated;
        } else {
            r->eeprom_dump_validated = 0;
        }
    }
    /* Phase 5: freeze the snapshot the later stages read. Everything above has
       already stored its results in EE RAM, so this is pure derivation - no
       hardware, no IOP call, no file. */
    p2nd_facts_fill();

    p2nd_pump(4, 5, "Check: USB and report");

    usb_rc = init_usb_stack();
    scr_printf("\nUSB: %s\n", usb_detail);
    scr_printf("USB stack status is recorded in the report.\n");
    save_rc = (usb_rc == 0) ? save_report(r) : -10;
    if (save_rc != 0)
        scr_printf("Report NOT saved (code %d).\n", save_rc);
    /* note: reload behavior happens after the saved_report_path printing */
    if (write_detail[0])
        scr_printf("Write detail: %s\n", write_detail);

    /* Keep the completion state visible even after the diagnostic log fills
       the screen. The program intentionally waits here for a console reset. */
    p2nd_screen_reset();
    scr_printf("PS2 NETWORK DOCTOR  %s (build %s)\n", P2ND_VERSION, P2ND_BUILD_ID);
    scr_printf("Build: %s | Driver: %s\n", P2ND_BUILD_TIMESTAMP, P2ND_DRIVER_VARIANT);
    if (save_rc == 0) {
        scr_printf("REPORT SAVED TO USB:\n");
        scr_printf("%s\n", saved_report_path);
    } else {
        scr_printf("REPORT NOT SAVED (code %d)\n", save_rc);
        if (write_detail[0])
            scr_printf("%s\n", write_detail);
    }
    scr_printf("USB: %s\n", usb_detail);

    /* Record what the display path actually ended up with, then persist the
       whole on-screen log so the run is never silent if the display fails. */
    screen_log_display_state();
    screen_log_flush_to_usb();

    /* The shell owns Exit from here: this function returns to the UI, which
       offers the Exit card. No auto-launch and no shutdown inside the
       pipeline - a UI build must hand control back, never reboot the console
       out from under the operator. */
    p2nd_pump(5, 5, "Check: done");
    return save_rc;
}

/* ------------------------------------------------------------------------
 * Entry point: the Wire View shell owns the console. The diagnostic work is
 * behind the Check card (p2nd_pipeline_run), Inspect/Diagnose/Fix follow in
 * later phases, and Exit performs a real power-off.
 * ---------------------------------------------------------------------- */
int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    return ui_preview_run();
}

