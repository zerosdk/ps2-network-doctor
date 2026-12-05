/* PS2 Network Doctor - Wire View UI (Build 0003)
 *
 * The shell: five one-shot cards, D-pad highlight, SELECT toggles the terminal.
 * Behind the cards sits the real product, not a preview -
 *   Check     the whole diagnostic pipeline (main.c, unchanged, IOP reset to
 *             report written), with the bar driven by completed work
 *   Inspect   the fact snapshot, rendered from memory
 *   Diagnose  the verdict engine: HEALTHY / READY_FOR_REPAIR / DAMAGED / UNKNOWN
 *   Fix       label check -> consent -> re-read -> write word 0 -> read back
 *             -> receipt. Reachable only on READY_FOR_REPAIR.
 *   Exit      the proven power-off path in main.c
 *
 * The earlier "preview" build proved gsKit, the pad and the ROM font on the
 * real TV; the guard that skipped the pipeline for that purpose is gone.
 */

#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpwroff.h>
#include <delaythread.h>
#include <string.h>
#include <stdio.h>

#include "p2nd_build_info.h"
#include "p2nd_facts.h"
#include "p2nd_verdict.h"
#include "ui.h"
#include "ui_preview.h"

/* Set by the shell before it calls the diagnostic pipeline; the pump below
   draws a frame at each phase boundary so the Check bar tracks real work. */
extern int p2nd_ui_active;

/* Pad modules are loaded from ROM by name (see load_pad_modules), so the
   bundled images are not needed here. */

/* ~60 frames per second: gsKit_sync_flip waits for the vertical blank. */
#define FPS 60

typedef struct {
    ui_state_t st;
    int running;      /* card index being executed, -1 when idle */
    int frames_left;
    int frames_total;
    int check_step;   /* next real Check step to perform */
    int check_done;   /* steps completed */
    int check_total;
    int check_pad_rc; /* last ui_input_step() result while on the pad step */
    int step_wait;    /* frames the current step stays visible */
    int used[UI_CARD_COUNT]; /* one shot: a stage may only be started once */
    int pad_retry;    /* frames until the next controller retry */
    p2nd_diagnosis_t diag;    /* Phase 6: the one diagnosis, kept for Fix */
    int fix_phase;    /* 0 idle, 1 reference entry, 2 waiting for consent,
                         3 answered */
    int fix_declined; /* consent was refused, nothing was written */
    int fix_ok;       /* read-back verified the repair */
    /* The consent question is a modal box owned by this struct, so its text
       lives as long as the frame that draws it. */
    ui_dialog_t dlg;
    /* Reference entry: the station address off the adapter's label. */
    ui_entry_t  ent;
    char        ref_digits[UI_ENTRY_DIGITS + 1];
    int         ref_cursor;
    unsigned char ref_mac[6];
    const char *ref_source;   /* "REF_MAC.TXT" or "typed on screen" */
} preview_t;

/* Pad modules come from ROM, exactly as wLaunchELF loads them. A bundled .irx
 * can be a different build from the modules already resident, and the EE side
 * then talks to an RPC server it does not expect. The return values are logged
 * but deliberately not acted on: wLaunchELF ignores them too, and a negative
 * value here usually means "already resident", not "failed". */
static void load_pad_modules(void)
{
    int a = SifLoadModule("rom0:SIO2MAN", 0, NULL);
    int b = SifLoadModule("rom0:PADMAN", 0, NULL);

    ui_term_printf("modules: rom0:SIO2MAN id=%d", a);
    ui_term_printf("modules: rom0:PADMAN id=%d", b);
}

/* Phase 6: render the diagnosis. Lives here rather than in p2nd_verdict.c so
   the engine itself stays free of PS2 headers and can be compiled and tested
   on a host against synthetic word images. */
void p2nd_verdict_show(const p2nd_diagnosis_t *d)
{
    ui_term_printf("  DIAGNOSIS");
    ui_term_printf("  verdict       : %s", p2nd_verdict_name(d->verdict));
    ui_term_printf("  reason        : %s", p2nd_verdict_why_text(d->why));

    if (d->verdict == P2ND_VERDICT_HEALTHY) {
        ui_term_printf("  action        : nothing to do, word 0 already correct");
        return;
    }

    if (d->verdict == P2ND_VERDICT_READY_FOR_REPAIR) {
        ui_term_printf("  word 0 now    : %04X", d->current);
        ui_term_printf("  word 0 needed : %04X", d->target);
        ui_term_printf("  plan          : EWEN, WRITE %04X to word 0, EWDS,",
                       d->target);
        ui_term_printf("                  then read back and re-check the sum");
        ui_term_printf("  station addr  : %02X:%02X:%02X:%02X:%02X:%02X after repair",
                       d->plan_mac[0], d->plan_mac[1], d->plan_mac[2],
                       d->plan_mac[3], d->plan_mac[4], d->plan_mac[5]);
        ui_term_printf("  fix           : available - confirm on the Fix card");
        return;
    }

    if (d->why == P2ND_WHY_NEEDS_ERASE) {
        ui_term_printf("  word 0 now    : %04X", d->current);
        ui_term_printf("  word 0 needed : %04X", d->target);
        ui_term_printf("  bits to set   : %04X (a WRITE cannot set bits)",
                       d->repair_bits);
        ui_term_printf("  fix           : not possible without an erase");
        return;
    }

    ui_term_printf("  fix           : not offered");
}

static void set_selectable(preview_t *p, int stage, int on)
{
    p->st.card[stage].selectable = on;
}

static preview_t *g_p;
static int log_frames;void ui_pipeline_pump(int done, int total, const char *label)
{
    if (g_p == NULL)
        return;

    if (total <= 0)
        total = 1;
    if (done < 0)
        done = 0;
    if (done > total)
        done = total;

    /* The pipeline occupies slices 2..4 of the six Check slices, because the
       controller is brought up after it (the pipeline resets the IOP). */
    g_p->st.progress = (2.0f + 3.0f * ((float)done / (float)total)) / 6.0f;
    if (label != NULL)
        g_p->st.hint = label;
    log_frames = 0;
    ui_frame(&g_p->st);
}

/* Called once per diagnostic line. Drawing every line would cost a full frame
   each time; drawing every third line streams the transcript instead of
   dumping it in chunks at the end of a phase. */
void ui_pipeline_tick(void)
{
    if (g_p == NULL)
        return;

    if (++log_frames < 3)
        return;

    log_frames = 0;
    ui_frame(&g_p->st);
    DelayThread(16000);   /* ~16 ms: readable pace, not a slide show */
}

static void start_stage(preview_t *p, int stage, int seconds)
{
    /* One shot: never offered again after this - except Fix, which stays
       available for the whole power-on once it has been reached. A consent
       question is not a stage that ran; a mis-pressed TRIANGLE must cost a
       keypress, not a reboot. */
    if (stage != UI_STAGE_FIX)
        p->used[stage] = 1;
    p->running = stage;
    p->frames_total = seconds * FPS;
    p->frames_left = p->frames_total;
    p->st.card[stage].state = UI_STATE_RUNNING;
    ui_term_stage_reset();
    ui_term_printf("> %s: RUNNING", ui_stage_labels[stage]);
    p->st.hint = "working - controls locked";
    /* The loading bar belongs to Check alone. Other stages must not touch it. */
}

/* ------------------------------------------------------------------ */
/* Check: real work, one step at a time.                               */
/*                                                                     */
/* The loading bar counts completed steps of actual work, not elapsed  */
/* time, so it cannot claim progress that did not happen. The display  */
/* and the font are already up by the time the shell appears, and they */
/* are counted as done - with a line in the transcript saying so.      */
/* ------------------------------------------------------------------ */
#define CHECK_STEPS 6
#define CHECK_DWELL 24  /* frames a completed step stays on screen (~0.4 s) */

static void check_begin(preview_t *p)
{
    p->check_done = 0;
    p->check_total = CHECK_STEPS;
    p->check_step = 0;
    p->check_pad_rc = 0;
    p->running = UI_STAGE_CHECK;      /* without this the stage never advances */
    p->used[UI_STAGE_CHECK] = 1;      /* automatic and one shot */
    p->st.card[UI_STAGE_CHECK].state = UI_STATE_RUNNING;
    p->st.progress = 0.0f;
    p->st.hint = "Check: verifying display and font";
    ui_term_stage_reset();
    ui_term_printf("");
    ui_term_printf("> Check: RUNNING");
}

/* One step per call, with a short dwell so the bar is observable. The dwell is
 * presentation only: a step only counts once its work has actually completed.
 * Returns 1 when the whole stage is finished. */
static int check_tick(preview_t *p)
{
    if (p->step_wait > 0) {
        p->step_wait--;
        return 0;
    }

    switch (p->check_step) {
    case 0:
        ui_term_printf("  display: ready (gsKit, GS_ONESHOT)");
        p->check_step++;
        break;

    case 1:
        ui_term_printf("  font: ready (ROM font)");
        p->check_step++;
        break;

    case 2: {
        /* The real diagnostic sequence runs FIRST, unchanged. It resets the
           IOP, so anything loaded before it would be destroyed - which is why
           the controller is brought up after this, not before. It draws its
           own frames at each phase boundary so the bar keeps moving. */
        int rc;

        p2nd_ui_active = 1;
        rc = p2nd_pipeline_run();
        ui_term_printf("  report: %s", rc == 0 ? "saved to USB"
                                              : "NOT saved");
        p->check_step++;
        break;
    }

    case 3:
        /* Pad modules come from ROM after the IOP reset that the pipeline
           performed, so they survive: loaded once, then left alone. */
        load_pad_modules();
        p->check_step++;
        break;

    case 4: {
        /* Several frames: the handshake is polled, never blocking the draw. */
        int rc = ui_input_step();

        p->check_pad_rc = rc;
        p->st.hint = ui_pad_ok
            ? "Check: controller answered"
            : "Check: looking for a controller (ports 1 and 2)";

        if (rc == 0)
            return 0;               /* still working, bar does not move */

        if (rc > 0)
            ui_term_printf("  controller: ready, %d reads so far", ui_pad_reads);
        else {
            ui_term_printf("  controller: no answer on port 1 or 2");
            ui_term_printf("  this build is display-only without a controller");
        }
        p->check_step++;
        break;
    }

    case 5:
        ui_term_printf("  checks complete - Inspect is now selectable");
        p->check_step++;
        break;

    default:
        return 1;
    }

    /* Only completed steps count, so the bar cannot run ahead of the work. */
    p->check_done++;
    p->step_wait = CHECK_DWELL;
    p->st.progress = (float)p->check_done / (float)CHECK_STEPS;
    p->st.hint = "Check: working";
    return 0;
}

static void finish_stage(preview_t *p)
{
    int stage = p->running;

    p->running = -1;
    if (stage == UI_STAGE_CHECK)
        p->st.progress = 1.0f;
    /* A stage that decided it failed or refused keeps that state; DONE is only
       the default for stages that have nothing to fail. */
    if (p->st.card[stage].state != UI_STATE_FAILED &&
        p->st.card[stage].state != UI_STATE_REFUSED)
        p->st.card[stage].state = UI_STATE_DONE;
    p->st.hint = "ready - D-PAD selects, X confirms";
    if (stage == UI_STAGE_FIX && p->fix_declined) {
        /* "DONE" after a refusal reads like a repair. The consent path must
           never be the one place where the wording flatters us. */
        ui_term_printf("< %s: CANCELLED (nothing written)",
                       ui_stage_labels[stage]);
    } else if (stage == UI_STAGE_FIX &&
               p->st.card[stage].state == UI_STATE_REFUSED) {
        /* BUG-058: the gate refusal used to fall through to DONE. A refusal is
           its own outcome - nothing was written, and it must never look like a
           completed repair. */
        ui_term_printf("< %s: REFUSED (nothing written)",
                       ui_stage_labels[stage]);
    } else {
        ui_term_printf("< %s: %s", ui_stage_labels[stage],
                       (p->st.card[stage].state == UI_STATE_FAILED) ? "FAILED"
                                                                   : "DONE");
    }

    switch (stage) {
    case UI_STAGE_CHECK:
        set_selectable(p, UI_STAGE_INSPECT, 1);
        set_selectable(p, UI_STAGE_EXIT, 1);
        if (ui_pad_ok) {
            ui_term_printf("  Inspect and Exit are now selectable");
        } else {
            /* The honest ending: nothing is frozen, there is just no input. */
            p->st.hint = "NO CONTROLLER - display-only, nothing is frozen";
            ui_term_printf("  NO CONTROLLER: the shell is live but cannot be");
            ui_term_printf("  driven. Nothing is frozen. Retrying every 2 s.");
        }
        break;
    case UI_STAGE_INSPECT:
        /* Phase 5: report what Check recorded. Nothing is re-read, nothing is
           measured here - Inspect cannot disagree with the file because both
           render the same snapshot. */
        ui_term_printf("  inspect: reading the Check snapshot");
        p2nd_facts_show();
        set_selectable(p, UI_STAGE_DIAGNOSE, 1);
        ui_term_printf("  Diagnose is now selectable");
        break;
    case UI_STAGE_DIAGNOSE:
        /* Phase 6: the verdict is computed from the snapshot, never printed as
           a constant. Fix becomes selectable only when the engine says a plain
           WRITE can finish the job. */
        if (p2nd_facts.magic != P2ND_FACTS_MAGIC) {
            /* No snapshot is not the same finding as no adapter: saying "no
               adaptor answered" here would blame the hardware for our own
               missing evidence. */
            p->st.status_text = "Network Adaptor: no snapshot";
            p->st.status_color = ui_color_amber();
            ui_term_printf("  diagnose: no Check snapshot to judge");
            ui_term_printf("  run Check first");
            break;
        }
        p2nd_verdict_compute(&p2nd_facts, &p->diag);        p2nd_verdict_show(&p->diag);
        switch (p->diag.verdict) {
        case P2ND_VERDICT_HEALTHY:
            p->st.status_text = "Network Adaptor is Healthy";
            p->st.status_color = ui_color_green();
            ui_term_printf("  Fix stays greyed out: nothing to repair");
            break;
        case P2ND_VERDICT_READY_FOR_REPAIR:
            p->st.status_text = "Network Adaptor needs word 0 repaired";
            p->st.status_color = ui_color_amber();
            set_selectable(p, UI_STAGE_FIX, 1);
            ui_term_printf("  Fix is now selectable");
            break;
        case P2ND_VERDICT_DAMAGED:
            p->st.status_text = "Network Adaptor is damaged";
            p->st.status_color = ui_color_red();
            ui_term_printf("  Fix stays greyed out: this tool cannot repair it");
            break;
        default:
            p->st.status_text = "Network Adaptor: no verdict";
            p->st.status_color = ui_color_amber();
            ui_term_printf("  Fix stays greyed out: nothing trustworthy to act on");
            break;
        }
        break;
    case UI_STAGE_FIX:
        /* The work happened in fix_apply() while the stage was still running:
           this point is only the closing line. Nothing is claimed here that
           the read-back did not already establish. */
        break;
    default:
        break;
    }

    /* Record the stage now: the panel is about to be reused by the next one,
       and a transcript only exists while the stage that produced it runs. */
    {
        int cut = 0;
        ui_term_stage_truncated(&cut);
        p2nd_stage_log(ui_stage_labels[stage], ui_term_stage_text(), cut);
    }
}

/* ------------------------------------------------------------------ */
/* Exit: real console power-off.                                       */
/*                                                                     */
/* There is exactly one implementation, in main.c: it stops USB mass,  */
/* closes PFS, switches DEV9 off, then drives the latch through        */
/* poweroff.irx. This file used to carry a second, simpler copy that   */
/* only called poweroffShutdown(); the duplicate was BUG-064, and the  */
/* UI now calls the one that was proven on hardware.                   */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Fix (Phase 7): consent, then a re-read, then the write.             */
/* Fix never acts on the snapshot. It shows the plan the snapshot      */
/* produced, asks, and then hands the four approved words to the module */
/* which re-reads the chip and refuses if anything moved. Success is   */
/* only ever reported from the read-back that follows the write.       */
/* ------------------------------------------------------------------ */

#define FIX_REF  1
#define FIX_ASK  2
#define FIX_DONE 3

/* ------------------------------------------------------------------ */
/* Reference: the station address printed on the adapter's label.      */
/*                                                                     */
/* A chip whose identity word is corrupted but plausible would pass    */
/* the checksum test after a word-0 write and produce a station address */
/* no LAN assigned. The only outside fact that can settle it is the     */
/* label, so the label is required - from REF_MAC.TXT if present, else  */
/* typed on screen. Without it, Fix diagnoses and refuses to write.     */
/* ------------------------------------------------------------------ */
static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void digits_to_mac(const char *d, unsigned char mac[6])
{
    int i;
    for (i = 0; i < 6; ++i) {
        int hi = hexval(d[i * 2]);
        int lo = hexval(d[i * 2 + 1]);
        mac[i] = (unsigned char)((hi < 0 ? 0 : hi) << 4 | (lo < 0 ? 0 : lo));
    }
}

/* REF_MAC.TXT: 12 hex digits, colons/dashes/spaces ignored, one line.
   The file read lives in main.c (it owns the fileXio setup); the parse stays
   here so the UI decides what counts as an address. */
static int ref_load_file(char digits[UI_ENTRY_DIGITS + 1])
{
    char buf[128];
    int n, i, got = 0;

    n = p2nd_ref_file_read(buf, (int)sizeof(buf) - 1);
    if (n <= 0)
        return -1;
    buf[n] = '\0';

    for (i = 0; buf[i] != '\0' && got < UI_ENTRY_DIGITS; ++i) {
        int v = hexval(buf[i]);
        if (v >= 0) {
            digits[got++] = (char)(buf[i] >= 'a' ? buf[i] - 'a' + 'A' : buf[i]);
        } else if (buf[i] == ':' || buf[i] == '-' || buf[i] == ' ' ||
                   buf[i] == '\r' || buf[i] == '\n' || buf[i] == '\t') {
            continue;
        } else {
            return -1;          /* a character no address contains */
        }
    }
    if (got != UI_ENTRY_DIGITS)
        return -1;
    digits[UI_ENTRY_DIGITS] = '\0';
    return 0;
}

static void fix_consent(preview_t *p)
{
    unsigned int t = p->diag.target & 0xFFFFu;
    unsigned int w1 = p2nd_facts.w[1] & 0xFFFFu;
    unsigned int w2 = p2nd_facts.w[2] & 0xFFFFu;

    p->st.entry    = NULL;
    p->fix_phase   = FIX_ASK;
    p->st.hint     = "consent required - the dialog has the keys";
    p->st.status_text = "Repair available - waiting for consent";
    p->st.status_color = ui_color_amber();

    ui_term_printf("  reference : %02X:%02X:%02X:%02X:%02X:%02X  (%s)",
                   p->ref_mac[0], p->ref_mac[1], p->ref_mac[2],
                   p->ref_mac[3], p->ref_mac[4], p->ref_mac[5],
                   p->ref_source != NULL ? p->ref_source : "unknown");
    ui_term_printf("  agrees with words 1-3 and the checksum: YES");
    ui_term_printf("  the dialog above asks: YES applies it, NO returns");

    /* The box is a consent prompt, nothing else. Every number - word 0, the
       target, the resulting station address, the checksum - is already in the
       transcript behind it, printed once, from the same snapshot. Repeating it
       inside the box adds moving parts to the one screen that must never be
       ambiguous: the operator consents to a question, not to a table. */
    p->dlg.line[0] = "Repair Now?";
    p->dlg.line[1] = NULL;
    p->dlg.line[2] = NULL;
    p->dlg.line[3] = NULL;
    p->dlg.line[4] = NULL;
    p->dlg.line[5] = NULL;

    p->dlg.title   = "WARNING";
    p->dlg.n_lines = 1;
    p->dlg.yes     = "YES";
    p->dlg.no      = "NO";
    p->dlg.sel     = 1;                    /* silence means NO */
    p->dlg.hint    = "X select   TRIANGLE back";
    p->st.dialog   = &p->dlg;
    ui_term_printf("  dialog: opened, NO highlighted by default");
    (void)t; (void)w1; (void)w2;
}

/* Validates what is in ref_digits against the chip. Returns 0 and opens the
   consent box; otherwise logs the exact reason and keeps the field open, so a
   typo costs a correction rather than a re-run. */
static int fix_check_reference(preview_t *p, int from_file)
{
    unsigned int why = P2ND_REF_OK;
    unsigned int w0_ref = 0;
    int i;
    int empty = 1;

    for (i = 0; i < UI_ENTRY_DIGITS; ++i)
        if (p->ref_digits[i] != '0')
            empty = 0;

    if (empty) {
        ui_term_printf("  X ignored: the address field is empty");
        return -1;
    }

    digits_to_mac(p->ref_digits, p->ref_mac);
    if (p2nd_ref_check(&p2nd_facts, p->ref_mac, &why, &w0_ref) != 0) {
        ui_term_printf("  REFERENCE REFUSED: %s", p2nd_ref_text(why));
        if (why >= P2ND_REF_IDENTITY_W1 && why <= P2ND_REF_IDENTITY_W3) {
            ui_term_printf("  chip words 1-3 : %04X %04X %04X",
                           p2nd_facts.w[1] & 0xFFFFu,
                           p2nd_facts.w[2] & 0xFFFFu,
                           p2nd_facts.w[3] & 0xFFFFu);
            ui_term_printf("  label words 1-3: %04X %04X %04X",
                           ((unsigned)p->ref_mac[2]) |
                               ((unsigned)p->ref_mac[3] << 8),
                           ((unsigned)p->ref_mac[4]) |
                               ((unsigned)p->ref_mac[5] << 8),
                           (((unsigned)p->ref_mac[0] |
                             ((unsigned)p->ref_mac[1] << 8)) +
                            ((unsigned)p->ref_mac[2] |
                             ((unsigned)p->ref_mac[3] << 8)) +
                            ((unsigned)p->ref_mac[4] |
                             ((unsigned)p->ref_mac[5] << 8))) & 0xFFFFu);
            ui_term_printf("  an identity that disagrees with the label cannot be");
            ui_term_printf("  mended by writing word 0; that needs an erase path.");
        } else if (why == P2ND_REF_NEEDS_ERASE) {
            ui_term_printf("  this chip needs an erase before a write can reach the");
            ui_term_printf("  target, and this tool does not erase.");
        }
        p->st.status_text = "Repair refused - the label does not match";
        p->st.status_color = ui_color_red();
        return -1;
    }

    p->ref_source = from_file ? "REF_MAC.TXT" : "typed on screen";
    (void)w0_ref;
    fix_consent(p);
    return 0;
}

static void fix_begin(preview_t *p)
{
    unsigned int t = p->diag.target & 0xFFFFu;
    unsigned int w1 = p2nd_facts.w[1] & 0xFFFFu;
    unsigned int w2 = p2nd_facts.w[2] & 0xFFFFu;
    unsigned int w3 = p2nd_facts.w[3] & 0xFFFFu;
    unsigned int sum = (t + w1 + w2) & 0xFFFFu;
    int i;
    start_stage(p, UI_STAGE_FIX, 0);   /* no timer: it waits for a decision */
    p->fix_phase = FIX_REF;
    p->st.hint = "reference required - the box has the keys";
    p->st.status_text = "Repair available - confirm the label first";
    p->st.status_color = ui_color_amber();

    ui_term_printf("  REPAIR PLAN (from the Check snapshot)");
    ui_term_printf("  word 0    : %04X -> %04X", p->diag.current & 0xFFFFu, t);
    ui_term_printf("  words 1-3 : %04X %04X %04X  (not written)", w1, w2, w3);
    ui_term_printf("  checksum  : %04X after, stored word 3 = %04X", sum, w3);
    ui_term_printf("  station   : %02X:%02X:%02X:%02X:%02X:%02X",
                   t & 0xFFu, (t >> 8) & 0xFFu,
                   w1 & 0xFFu, (w1 >> 8) & 0xFFu,
                   w2 & 0xFFu, (w2 >> 8) & 0xFFu);
    ui_term_printf("  One cell, one value, no erase.");
    ui_term_printf("  The chip is re-read first: if it differs, nothing is written.");
    if (!p2nd_facts.write_capable)
        ui_term_printf("  NOTE: this artifact is VERIFY-only - it shows the plan, it cannot apply it.");

    /* 1. A reference file, if the operator put one on the stick. */
    for (i = 0; i < UI_ENTRY_DIGITS; ++i)
        p->ref_digits[i] = '0';
    p->ref_digits[UI_ENTRY_DIGITS] = '\0';
    p->ref_cursor = 0;

    if (ref_load_file(p->ref_digits) == 0) {
        ui_term_printf("  reference : read from REF_MAC.TXT");
        if (fix_check_reference(p, 1) == 0)
            return;
        ui_term_printf("  REF_MAC.TXT rejected - type the address from the label");
    }

    /* 2. Otherwise the field, typed on screen. */
    p->st.entry = &p->ent;
    p->ent.title  = "STATION ADDRESS";
    p->ent.digits = p->ref_digits;
    p->ent.cursor = 0;
    p->ent.complete = 1;   /* drawn as normal text, not as an empty field */
    p->ent.hint   = "UP/DN digit  LT/RT move  X ok";
    ui_term_printf("  reference : type the address printed on the adapter's label");
    ui_term_printf("  UP/DOWN changes a digit, LEFT/RIGHT moves, X checks it");
    ui_term_printf("  nothing is written until the label and the chip agree");
}

static void fix_apply(preview_t *p)
{
    p2nd_ee_write_result_t r;
    unsigned int target = p->diag.target & 0xFFFFu;
    int rc;
    int ok;

    p->fix_phase = FIX_DONE;
    p->st.hint = "Fix: finished";
    p->st.dialog = NULL;      /* the question is answered; the box goes */
    memset(&r, 0, sizeof(r));

    ui_term_printf("  re-reading the chip, then writing only if the plan still matches...");
    ui_frame(&p->st);

    rc = p2nd_fix_apply(&p2nd_facts, &r);

    if (rc == P2ND_EEW_ERR_GATE) {
        ui_term_printf("  NOT WRITTEN - this artifact has no write path");
        ui_term_printf("  (VERIFY build: the program sequence is not in the file)");
        p->st.status_text = "Repair not applied - verify-only build";
        p->st.status_color = ui_color_amber();
        p->st.card[UI_STAGE_FIX].state = UI_STATE_REFUSED;
        return;
    }
    if (rc < 0 && r.magic != P2ND_EEW_MAGIC) {
        ui_term_printf("  NOT WRITTEN - the module returned no result page (rc=%d)", rc);
        p->st.status_text = "Repair not applied - module failed";
        p->st.status_color = ui_color_red();
        p->st.card[UI_STAGE_FIX].state = UI_STATE_FAILED;
        return;
    }

    if (r.w0_after != 0xFFFFFFFFu)
        ui_term_printf("  word 0 now : %04X (target %04X)",
                       r.w0_after & 0xFFFFu, target);
    else
        ui_term_printf("  word 0 now : NOT READ");

    if (r.w1_after != 0xFFFFFFFFu && r.w2_after != 0xFFFFFFFFu &&
        r.w3_after != 0xFFFFFFFFu)
        ui_term_printf("  words 1-3  : %04X %04X %04X %s",
                       r.w1_after & 0xFFFFu, r.w2_after & 0xFFFFu,
                       r.w3_after & 0xFFFFu,
                       (r.neighbours_ok == 1u) ? "UNCHANGED"
                           : (r.neighbours_ok == 3u) ? "NOT READ"
                                                     : "CHANGED");
    ui_term_printf("  checksum   : %04X vs stored %04X %s",
                   r.w0_sum & 0xFFFFu, r.w3_after & 0xFFFFu,
                   r.w0_sum_ok ? "MATCH" : "MISMATCH");
    ui_term_printf("  writes=%u ewen=%u ewds=%u",
                   r.write_cycles, r.ewen_sent, r.ewds_sent);

    /* Success is a property of the read-back, never of the fact that a write
       was attempted. All of these must hold, measured after the write. */
    ok = (r.rc == P2ND_EEW_OK) &&
         (r.w0_action == 1u) &&
         (r.w0_after != 0xFFFFFFFFu) &&
         ((r.w0_after & 0xFFFFu) == target) &&
         (r.w0_sum_ok == 1u) &&
         (r.neighbours_ok == 1u);

    if (ok) {
        p->fix_ok = 1;
        ui_term_printf("  REPAIRED AND VERIFIED: word 0 reads %04X, sum matches.",
                       r.w0_after & 0xFFFFu);
        if (p2nd_receipt_write(&p2nd_facts, &r, p->ref_mac, p->ref_source) == 0)
            ui_term_printf("  RECEIPT_0001.TXT written to the stick");
        else
            ui_term_printf("  receipt not written (no stick, or the write failed)");
        ui_term_printf("  NEXT: switch the console off, then boot again and run Check.");
        ui_term_printf("  DEV9 caches the EEPROM at start-up, so a check in THIS boot");
        ui_term_printf("  would still read the old words and look like a failure.");
        ui_term_printf("  A stock driver on the next boot starts clean.");
        p->st.status_text = "Network Adaptor repaired and verified";
        p->st.status_color = ui_color_green();
        return;
    }

    p->st.card[UI_STAGE_FIX].state = UI_STATE_FAILED;
    p->st.status_color = ui_color_red();

    if (r.rc == P2ND_EEW_ERR_PLAN_STALE) {
        ui_term_printf("  NOT WRITTEN - the chip no longer reads what you approved.");
        ui_term_printf("  Nothing was changed. Run Check again for a fresh plan.");
        p->st.status_text = "Repair refused - chip changed since Check";
    } else if (r.w0_action == 3u) {
        ui_term_printf("  WRITE ISSUED BUT READBACK FAILED - the cell may be partial.");
        ui_term_printf("  Do not run this again before re-reading the chip.");
        p->st.status_text = "Repair FAILED read-back";
    } else if (r.w0_action == 4u) {
        ui_term_printf("  NOT WRITTEN - refused before any write (rc=%d, gate=%u).",
                       (int)r.rc, r.gate_reason);
        p->st.status_text = "Repair refused";
    } else {
        ui_term_printf("  NOT VERIFIED - rc=%d, word 0 action=%u.",
                       (int)r.rc, r.w0_action);
        p->st.status_text = "Repair not verified";
    }
}

static void fix_decline(preview_t *p)
{
    p->fix_phase = 0;              /* back to idle: the card may be re-entered */
    p->fix_declined = 1;
    p->st.dialog = NULL;
    p->st.entry = NULL;
    ui_term_printf("  CANCELLED by the operator - nothing was written.");
    ui_term_printf("  The plan is kept: Fix stays available until the console");
    ui_term_printf("  is switched off. X opens it again, TRIANGLE returns.");
    p->st.status_text = "Repair available - not applied";
    p->st.status_color = ui_color_amber();
    p->st.hint = "Fix: not applied - still selectable";
}

/* After a declined or refused attempt the card goes back to being offerable.
   It is only retired by a repair the read-back actually verified. */
static void fix_keep_available(preview_t *p)
{
    if (p->fix_ok)
        return;
    p->used[UI_STAGE_FIX] = 0;
    /* A refusal is evidence: keep the amber REFUSED tag on the card while the
       card stays selectable, so the operator can retry without losing the
       record of what the last attempt did. Declining still resets to IDLE. */
    if (p->st.card[UI_STAGE_FIX].state != UI_STATE_REFUSED)
        p->st.card[UI_STAGE_FIX].state = UI_STATE_IDLE;
    p->st.card[UI_STAGE_FIX].selectable = 1;
    p->fix_phase = 0;
    p->fix_declined = 0;
}

static void log_help(void)
{    ui_term_printf("----------------------------------------");
    ui_term_printf("D-PAD LEFT/RIGHT : move the card highlight");
    ui_term_printf("D-PAD UP/DOWN    : choose YES or NO in a dialog");
    ui_term_printf("X                : select the highlighted card / button");
    ui_term_printf("TRIANGLE         : back / cancel");
    ui_term_printf("SELECT           : hide or show this panel");
    ui_term_printf("----------------------------------------");
}

static void init_state(preview_t *p)
{
    static char title_buf[96];
    int i;

    memset(p, 0, sizeof(*p));
    snprintf(title_buf, sizeof(title_buf), "PS2 NETWORK DOCTOR  %s (build %s)",
             P2ND_VERSION, P2ND_BUILD_ID);
    p->running = -1;
    p->st.title = title_buf;
    p->st.selected = UI_STAGE_CHECK;
    p->st.terminal_visible = 1;
    p->st.status_text = "Network Adaptor status unknown";
    p->st.status_color = ui_color_dim();
    p->st.hint = "Check in progress - controls locked";
    if (!ui_pad_ok)
        p->st.hint = "NO CONTROLLER - shell is display-only in this build";

    for (i = 0; i < UI_CARD_COUNT; ++i) {
        p->st.card[i].state = UI_STATE_IDLE;
        p->st.card[i].selectable = 0;
    }
}

int ui_preview_run(void)
{
    preview_t p;

    sceSifInitRpc(0);
    ui_term_init();

    ui_term_printf("PS2 NETWORK DOCTOR  %s (build %s)", P2ND_VERSION, P2ND_BUILD_ID);
    ui_term_printf("WIRE VIEW UI  -  phase 2 preview");
    ui_term_printf("mode %s  source %s", P2ND_BUILD_MODE, P2ND_SOURCE_FINGERPRINT);
    ui_term_printf("No diagnostics run in this build.");
    ui_term_printf("");

    if (ui_init() != 0) {
        /* Graphics unusable. Paint red so the failure cannot be mistaken for a
           freeze, then stop touching the hardware. */
        ui_fatal_frame();
        for (;;)
            SleepThread();
    }

    ui_term_printf("gsKit: initialised (GS_ONESHOT)");
    ui_term_printf("font: ROM font (gsFontM) uploaded");
    ui_term_printf("controller: brought up by Check, not at boot");
    log_help();
    ui_term_printf("");

    init_state(&p);
    g_p = &p;
    check_begin(&p);

    for (;;) {
        ui_event_t ev = ui_poll();

        switch (ev) {
        /* The cards are laid out horizontally, so LEFT/RIGHT moves between
           them. The consent dialog stacks YES above NO, so it is driven by
           UP/DOWN - the direction that matches what the eye sees. */
        /* The cards are laid out horizontally, so LEFT/RIGHT moves between
           them. The consent dialog stacks YES above NO, so it is driven by
           UP/DOWN only - LEFT/RIGHT are swallowed while the box is up, so the
           card row behind a modal can never move and the answer is never
           chosen with the wrong axis (BUG-056). */
        case UI_EVENT_UP:
            if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_REF) {
                int i = p.ref_cursor;
                int v = hexval(p.ref_digits[i]);
                p.ref_digits[i] = "0123456789ABCDEF"[(v < 0 ? 0 : v + 1) & 0xF];
                p.ent.complete = 0;
            } else if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_ASK) {
                /* Logged so the transcript can settle "did the d-pad reach the
                   dialog?" without a photograph. */
                if (p.dlg.sel != 0) {
                    p.dlg.sel = 0;
                    ui_term_printf("  dialog: YES highlighted");
                }
            }
            break;
        case UI_EVENT_DOWN:
            if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_REF) {
                int i = p.ref_cursor;
                int v = hexval(p.ref_digits[i]);
                p.ref_digits[i] = "0123456789ABCDEF"[(v < 0 ? 0 : v + 15) & 0xF];
                p.ent.complete = 0;
            } else if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_ASK) {
                if (p.dlg.sel != 1) {
                    p.dlg.sel = 1;
                    ui_term_printf("  dialog: NO highlighted");
                }
            }
            break;
        case UI_EVENT_LEFT:
            if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_REF) {
                if (p.ref_cursor > 0)
                    p.ref_cursor--;
                p.ent.cursor = p.ref_cursor;
            } else if (!(p.running == UI_STAGE_FIX && p.fix_phase == FIX_ASK) &&
                       p.st.selected > 0) {
                p.st.selected--;
            }
            break;
        case UI_EVENT_RIGHT:
            if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_REF) {
                if (p.ref_cursor < UI_ENTRY_DIGITS - 1)
                    p.ref_cursor++;
                p.ent.cursor = p.ref_cursor;
            } else if (!(p.running == UI_STAGE_FIX && p.fix_phase == FIX_ASK) &&
                       p.st.selected < UI_CARD_COUNT - 1) {
                p.st.selected++;
            }
            break;
        case UI_EVENT_TOGGLE_TERM:
            if (p.running == UI_STAGE_FIX &&
                (p.fix_phase == FIX_ASK || p.fix_phase == FIX_REF))
                ui_term_printf("SELECT ignored: the box has focus");
            else
                p.st.terminal_visible = !p.st.terminal_visible;
            break;
        case UI_EVENT_BACK:
            if (p.running == UI_STAGE_FIX &&
                (p.fix_phase == FIX_ASK || p.fix_phase == FIX_REF)) {
                fix_decline(&p);
                finish_stage(&p);
                fix_keep_available(&p);
            } else if (p.running < 0) {
                ui_term_printf("TRIANGLE: nothing to go back to");
            }
            break;
        case UI_EVENT_CONFIRM:
            if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_REF) {
                /* The label is checked against the chip here, before any
                   consent question is even shown. A mismatch keeps the field
                   open - a typo costs a correction, not a re-run. */
                fix_check_reference(&p, 0);
            } else if (p.running == UI_STAGE_FIX && p.fix_phase == FIX_ASK) {
                if (p.dlg.sel != 0) {
                    /* The highlighted button is NO: X on NO is a decline, not
                       a repair. Silence must never mean yes. */
                    fix_decline(&p);
                    finish_stage(&p);
                    fix_keep_available(&p);
                    break;
                }
                /* Consent. The four words the operator just saw are the
                   approval token handed to the module. */
                fix_apply(&p);
                finish_stage(&p);
                fix_keep_available(&p);
            } else if (p.running >= 0) {
                ui_term_printf("X ignored: %s is still running",
                               ui_stage_labels[p.running]);
            } else if (p.st.selected == UI_STAGE_EXIT) {
                ui_term_stage_reset();
                ui_term_printf("");
                ui_term_printf("EXIT: shutting down the console...");
                p2nd_stage_log("Exit", ui_term_stage_text(), 0);
                ui_frame(&p.st);
                /* The proven power path from main.c: stop USB mass, close PFS,
                   DEV9 off, then poweroffShutdown(). BUG-064. */
                if (p2nd_power_setup() == 0)
                    p2nd_power_off();
                /* Only reached if the latch refused or the module failed. */
                ui_term_printf("POWER OFF DID NOT TAKE EFFECT");
                ui_term_printf("Switch the console off by hand.");
                ui_frame(&p.st);
                for (;;)
                    SleepThread();
            } else if (!p.st.card[p.st.selected].selectable) {
                ui_term_printf("X ignored: %s is not available yet",
                               ui_stage_labels[p.st.selected]);
            } else if (p.used[p.st.selected]) {
                /* One shot. Every card runs at most once per power-on, so a
                   second press cannot repeat a stage that already happened. */
                ui_term_printf("X ignored: %s has already run - one shot",
                               ui_stage_labels[p.st.selected]);
            } else if (p.st.selected == UI_STAGE_INSPECT) {
                start_stage(&p, UI_STAGE_INSPECT, 2);
            } else if (p.st.selected == UI_STAGE_DIAGNOSE) {
                start_stage(&p, UI_STAGE_DIAGNOSE, 2);
            } else if (p.st.selected == UI_STAGE_FIX) {
                /* Phase 7: Fix shows the plan and waits for X or TRIANGLE.
                   It never runs on a timer, and it never runs without a
                   READY_FOR_REPAIR diagnosis. It stays selectable for the
                   whole power-on, but a repair the read-back already
                   verified is not offered a second time. */
                if (p.fix_ok) {
                    ui_term_printf("Fix: already repaired and verified on this boot");
                    ui_term_printf("  nothing left to write; run Check again to re-read");
                } else if (p.diag.verdict != P2ND_VERDICT_READY_FOR_REPAIR) {
                    ui_term_printf("X ignored: Fix has no plan to offer");
                } else {
                    fix_begin(&p);
                }
            } else {
                ui_term_printf("X: %s has nothing to run in this preview",
                               ui_stage_labels[p.st.selected]);
            }
            break;
        default:
            break;
        }

        /* The Check stage advances one real step per frame. */
        if (p.running == UI_STAGE_CHECK) {
            if (check_tick(&p))
                finish_stage(&p);
        } else if (p.running >= 0) {
            if (p.frames_left > 0)
                p.frames_left--;
            /* A Fix waiting for the label or for consent has frames_total 0: it
               must not be finished by the timer, only by X or TRIANGLE. */
            if (p.frames_left == 0 && !(p.running == UI_STAGE_FIX &&
                                        (p.fix_phase == FIX_ASK ||
                                         p.fix_phase == FIX_REF)))
                finish_stage(&p);
        }

        /* A controller that answers late is picked up without a reboot: the
           handshake is retried every two seconds, and the check step is not
           revisited so the bar never rewinds. */
        if (!ui_pad_ok && p.running != UI_STAGE_CHECK) {
            if (p.pad_retry > 0) {
                p.pad_retry--;
            } else if (ui_input_step() == 1) {
                ui_term_printf("controller: found - controls enabled");
                p.st.hint = "ready - D-PAD selects, X confirms";
            } else {
                p.pad_retry = 2 * FPS;
            }
        }

        ui_frame(&p.st);

        /* gsKit_sync_flip waits for the GS, not for vblank, so without this the
           loop runs thousands of frames a second and every staged animation is
           over before the eye sees it. 16667 us = 60 frames a second. */
        DelayThread(16667);
    }

    return 0;
}
