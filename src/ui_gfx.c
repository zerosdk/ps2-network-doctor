/* PS2 Network Doctor - Wire View UI: graphics (Build 0003)
 *
 * The only module that talks to gsKit. Everything else asks it to draw.
 * Layout comes from ui.h so the input code and the drawing code cannot drift
 * apart.
 */

#include <tamtypes.h>
#include <stdio.h>
#include <string.h>

#include <gsKit.h>
#include <dmaKit.h>
#include <gsToolkit.h>

#include "ui.h"

static GSGLOBAL *gs;
static GSFONTM *fontm;
static int font_ok;

/* Input telemetry lives in ui_input.c; ui_pad_ok is defined there and
   declared in ui.h, so the drawing code and the input code share one value. */

/* Palette. Alpha 0x80 with the alpha equation set in ui_init() is the recipe
   the gsKit font example uses; lighter alpha washes text out on a CRT. */
#define C_BG        GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x80, 0x00)
#define C_CARD      GS_SETREG_RGBAQ(0x14, 0x14, 0x18, 0x80, 0x00)
#define C_CARD_SEL  GS_SETREG_RGBAQ(0x1C, 0x2C, 0x42, 0x80, 0x00)
#define C_EDGE      GS_SETREG_RGBAQ(0x50, 0x50, 0x58, 0x80, 0x00)
#define C_EDGE_SEL  GS_SETREG_RGBAQ(0x66, 0xC8, 0xFF, 0x80, 0x00)
#define C_TEXT      GS_SETREG_RGBAQ(0xE0, 0xE0, 0xE0, 0x80, 0x00)
#define C_DIM       GS_SETREG_RGBAQ(0x62, 0x62, 0x6A, 0x80, 0x00)
#define C_GREEN     GS_SETREG_RGBAQ(0x60, 0xFF, 0x60, 0x80, 0x00)
#define C_RED       GS_SETREG_RGBAQ(0xFF, 0x60, 0x60, 0x80, 0x00)
#define C_BLUE      GS_SETREG_RGBAQ(0x60, 0xC0, 0xFF, 0x80, 0x00)
#define C_AMBER     GS_SETREG_RGBAQ(0xFF, 0xC0, 0x40, 0x80, 0x00)

const char *const ui_stage_labels[UI_CARD_COUNT] = {
    "Check", "Inspect", "Diagnose", "Fix", "Exit"
};

u64 ui_color_text(void)  { return C_TEXT;  }
u64 ui_color_dim(void)   { return C_DIM;   }
u64 ui_color_green(void) { return C_GREEN; }
u64 ui_color_red(void)   { return C_RED;   }
u64 ui_color_blue(void)  { return C_BLUE;  }
u64 ui_color_amber(void) { return C_AMBER; }

/* ------------------------------------------------------------------ */
/* Primitives                                                          */
/* ------------------------------------------------------------------ */

void ui_rect(float x, float y, float w, float h, int z, u64 color)
{
    gsKit_prim_sprite(gs, x, y, x + w, y + h, z, color);
}

/* Text and rectangles are drawn in one queue sorted by z, so a higher z always
   lands on top. The scale is: panel furniture 2..3, ordinary text 8, modal box
   20..22, modal text 24. Anything meant to sit *over* existing text must go
   above 8 - a box at 4..6 hides nothing and gets mangled with the panel it is
   meant to cover (BUG-057). */
void ui_text_lz(float x, float y, float scale, int z, u64 color, const char *s)
{
    if (s == NULL || s[0] == '\0')
        return;
    fontm->Align = GSKIT_FALIGN_LEFT;
    gsKit_fontm_print_scaled(gs, fontm, x, y, z, scale, color, s);
}

void ui_text_cz(float cx, float y, float scale, int z, u64 color, const char *s)
{
    if (s == NULL || s[0] == '\0')
        return;
    fontm->Align = GSKIT_FALIGN_CENTER;
    gsKit_fontm_print_scaled(gs, fontm, cx, y, z, scale, color, s);
}

void ui_text_l(float x, float y, float scale, u64 color, const char *s)
{
    ui_text_lz(x, y, scale, 8, color, s);
}

void ui_text_c(float cx, float y, float scale, u64 color, const char *s)
{
    ui_text_cz(cx, y, scale, 8, color, s);
}

/* ------------------------------------------------------------------ */
/* Init                                                                */
/* ------------------------------------------------------------------ */

/* Paint the background before anything slow happens. The console may still be
 * displaying the framebuffer of whatever program launched us (OPL keeps its
 * theme on screen), so the first thing this code does after taking the GS is
 * overwrite it - twice, because the display alternates between two buffers.
 * Without this, a stall during module load or pad probing leaves the previous
 * program's picture on the TV and looks like corruption. */
static void paint_black(void)
{
    gsKit_clear(gs, C_BG);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);

    gsKit_clear(gs, C_BG);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);
}

int ui_init(void)
{
    gs = gsKit_init_global();
    if (gs == NULL)
        return -1;

    fontm = gsKit_init_fontm();
    if (fontm == NULL)
        return -2;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    gs->PrimAlphaEnable = GS_SETTING_ON;

    gsKit_init_screen(gs);
    font_ok = (gsKit_fontm_upload(gs, fontm) == 0);
    fontm->Spacing = 0.95f;

    gsKit_mode_switch(gs, GS_ONESHOT);
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);

    /* Take the screen before anything that can take time. */
    paint_black();

    /* The controller is brought up by the Check stage, not here: it is real
       work, it drives the loading bar, and it must not block the first frame. */

    /* Only unusable graphics is fatal, and the caller can still paint a red
       screen, which is distinguishable from a freeze. */
    return font_ok ? 0 : -3;
}

/* Fatal-path paint: plain red, drawn without the ROM font. A red screen means
   "gsKit is up but the font did not upload", which is a different fault from
   "nothing drew at all". */
void ui_fatal_frame(void)
{
    u64 red;

    if (gs == NULL)
        return;

    red = GS_SETREG_RGBAQ(0xC0, 0x00, 0x00, 0x80, 0x00);
    gsKit_clear(gs, red);
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
}

/* ------------------------------------------------------------------ */
/* Frame                                                               */
/* ------------------------------------------------------------------ */

static void draw_card(int i, const ui_state_t *st)
{
    float x = (float)(UI_CARD_X0 + i * (UI_CARD_W + UI_CARD_GAP));
    float y = (float)UI_CARD_Y0;
    u64 fill, edge, label;
    char number[4];
    const char *tag = NULL;

    fill  = (i == st->selected) ? C_CARD_SEL : C_CARD;
    label = st->card[i].selectable ? C_TEXT : C_DIM;

    switch (st->card[i].state) {
    case UI_STATE_RUNNING: edge = C_BLUE;  tag = "RUNNING"; break;
    case UI_STATE_DONE:    edge = C_GREEN; tag = "DONE";    break;
    case UI_STATE_FAILED:  edge = C_RED;   tag = "FAILED";  break;
    case UI_STATE_REFUSED: edge = C_AMBER; tag = "REFUSED"; break;
    default:               edge = C_EDGE;  break;
    }
    if (i == st->selected)
        edge = C_EDGE_SEL;

    ui_rect(x, y, UI_CARD_W, UI_CARD_H, 2, fill);

    ui_rect(x, y, UI_CARD_W, 1, 3, edge);
    ui_rect(x, y + UI_CARD_H - 1, UI_CARD_W, 1, 3, edge);
    ui_rect(x, y, 1, UI_CARD_H, 3, edge);
    ui_rect(x + UI_CARD_W - 1, y, 1, UI_CARD_H, 3, edge);

    snprintf(number, sizeof(number), "%d", i + 1);
    ui_text_l(x + 6.0f, y + 4.0f, 0.30f, C_DIM, number);

    ui_text_c(x + UI_CARD_W / 2.0f, y + 22.0f, 0.42f, label,
              ui_stage_labels[i]);

    if (tag != NULL) {
        u64 tagcol = C_DIM;
        if (st->card[i].state == UI_STATE_RUNNING) tagcol = C_BLUE;
        if (st->card[i].state == UI_STATE_DONE)    tagcol = C_GREEN;
        if (st->card[i].state == UI_STATE_FAILED)  tagcol = C_RED;
        ui_text_c(x + UI_CARD_W / 2.0f, y + UI_CARD_H - 17.0f, 0.26f, tagcol,
                  tag);
    }

    /* The Check card carries the loading bar the spec asks for. */
    if (i == UI_STAGE_CHECK) {
        float barw = UI_CARD_W - 16.0f;
        float fillw = barw * st->progress;
        float bx = x + 8.0f;
        float by = y + UI_CARD_H - 7.0f;
        ui_rect(bx, by, barw, 3, 3, C_EDGE);
        if (fillw > 0.0f)
            ui_rect(bx, by, fillw, 3, 3, C_BLUE);
    }
}

/* ------------------------------------------------------------------ */
/* Modal dialog                                                        */
/* ------------------------------------------------------------------ */
/* Text is drawn at z = 8 by ui_text_l/ui_text_c, so every rectangle that must
   sit *under* text has to stay below 8. The card furniture uses 2..3; the
   dialog uses 4..6 and inherits the guarantee for free. Getting this wrong is
   not subtle: a box drawn at z 20 over text at z 8 hides every line inside it
   while the box itself looks fine - that was BUG-055. */
#define Z_DLG_GLOW 20
#define Z_DLG_FILL 21
#define Z_DLG_EDGE 22
#define Z_DLG_TEXT 24

/* gsKit draws a fontm glyph in a 26 x 26 texel cell and advances the pen by
   exactly 26 * Spacing * scale (gsFontM->Spacing is 1.0). The INK inside a cell
   is narrower than the cell, which is why measuring a photograph makes text look
   smaller than it is: budgeting by ink is how a box ends up clipping. Every
   width below is therefore computed from the cell, never estimated. */
#define FONTM_CELL 26.0f

/* Largest scale at which the longest of n strings still fits maxw, capped. */
static float fit_scale(const char *const *lines, int n, float maxw, float cap)
{
    size_t longest = 0;
    int i;

    for (i = 0; i < n; ++i) {
        size_t l;
        if (lines[i] == NULL)
            continue;
        l = strlen(lines[i]);
        if (l > longest)
            longest = l;
    }
    if (longest == 0)
        return cap;
    {
        float sc = maxw / (FONTM_CELL * (float)longest);
        return (sc < cap) ? sc : cap;
    }
}

static void draw_dialog(const ui_dialog_t *d)
{
    /* 240 wide. Every string is drawn at UI_DLG_SCALE, the same scale the
       terminal body uses (0.34), so the box is exactly as legible as the panel
       behind it. fit_scale() only shrinks a string that would not fit, which
       with the strings this dialog is given it never has to do. */
    const float w = UI_DLG_W;
    const float x = (UI_SCREEN_W - w) / 2.0f;
    const float y = 104.0f;
    const float pad = 8.0f;
    const float bw = w - 2.0f * pad;
    const char *btn[2];
    float s_title, s_line, s_btn, s_hint, lh;
    float by;
    int i;

    btn[0] = (d->yes != NULL) ? d->yes : "";
    btn[1] = (d->no != NULL) ? d->no : "";

    s_title = fit_scale(&d->title, 1, bw, UI_DLG_SCALE);
    s_line  = fit_scale((const char *const *)d->line, d->n_lines, bw,
                        UI_DLG_SCALE);
    s_btn   = fit_scale((const char *const *)btn, 2, UI_DLG_BTN_W - 16.0f,
                        UI_DLG_SCALE);
    s_hint  = fit_scale(&d->hint, 1, bw, UI_DLG_SCALE);

    lh = FONTM_CELL * s_line + 4.0f;     /* one text row, cell height + gap */

    /* Layout is derived top-down from the scales above, so a longer warning
       grows the box instead of overrunning it. */
    {
        float y_title = y + 5.0f;
        float y_first = y_title + FONTM_CELL * s_title + 4.0f;
        float y_btn0  = y_first + (float)d->n_lines * lh + 6.0f;
        float y_hint  = y_btn0 + 2.0f * (UI_DLG_BTN_H + 4.0f) + 6.0f;
        float h = (y_hint - y) + FONTM_CELL * s_hint + 4.0f;

        by = y_btn0;

        /* Fill first, then a bright frame: the box must be unmistakably on
           top of the panel behind it, on any television. */
        ui_rect(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, Z_DLG_GLOW, C_EDGE_SEL);
        ui_rect(x, y, w, h, Z_DLG_FILL, C_BG);
        ui_rect(x, y, w, 1, Z_DLG_EDGE, C_EDGE_SEL);
        ui_rect(x, y + h - 1, w, 1, Z_DLG_EDGE, C_EDGE_SEL);
        ui_rect(x, y, 1, h, Z_DLG_EDGE, C_EDGE_SEL);
        ui_rect(x + w - 1, y, 1, h, Z_DLG_EDGE, C_EDGE_SEL);

        ui_text_cz(x + w / 2.0f, y_title, s_title, Z_DLG_TEXT, C_AMBER,
                   d->title);

        for (i = 0; i < d->n_lines; ++i) {
            if (d->line[i] != NULL)
                ui_text_cz(x + w / 2.0f, y_first + (float)i * lh, s_line,
                           Z_DLG_TEXT, C_TEXT, d->line[i]);
        }

        for (i = 0; i < 2; ++i) {
            /* Buttons are narrow and centred in the box, not full width: a
               110-wide bar with a 3-character label reads as a button, a
               276-wide one reads as a banner. */
            float bx = x + (w - UI_DLG_BTN_W) / 2.0f;
            float byy = by + (float)i * (UI_DLG_BTN_H + 4.0f);
            u64 fill = (i == d->sel) ? C_CARD_SEL : C_BG;
            u64 edge = (i == d->sel) ? C_EDGE_SEL : C_EDGE;
            u64 text = (i == d->sel) ? C_TEXT : C_DIM;
            int thick = (i == d->sel) ? 2 : 1;

            ui_rect(bx, byy, UI_DLG_BTN_W, UI_DLG_BTN_H, Z_DLG_FILL, fill);
            ui_rect(bx, byy, UI_DLG_BTN_W, (float)thick, Z_DLG_EDGE, edge);
            ui_rect(bx, byy + UI_DLG_BTN_H - (float)thick, UI_DLG_BTN_W,
                    (float)thick, Z_DLG_EDGE, edge);
            ui_rect(bx, byy, (float)thick, UI_DLG_BTN_H, Z_DLG_EDGE, edge);
            ui_rect(bx + UI_DLG_BTN_W - (float)thick, byy, (float)thick,
                    UI_DLG_BTN_H, Z_DLG_EDGE, edge);

            /* Glyph centred both ways inside the bar: the cell is
               26 * s_btn tall, so centre on the cell, not on the ink. */
            {
                float ty = byy + (UI_DLG_BTN_H - FONTM_CELL * s_btn) / 2.0f;
                ui_text_cz(bx + UI_DLG_BTN_W / 2.0f, ty, s_btn, Z_DLG_TEXT,
                           text, btn[i]);
            }

            /* The highlight must be legible without reading a word: a cyan
               underline inside the bar, plus the marker in the left margin. */
            if (i == d->sel) {
                ui_rect(bx + 3.0f, byy + UI_DLG_BTN_H - 3.0f,
                        UI_DLG_BTN_W - 6.0f, 1.0f, Z_DLG_EDGE, C_EDGE_SEL);
                ui_text_lz(bx - 10.0f, byy + 1.0f, s_btn, Z_DLG_TEXT,
                           C_EDGE_SEL, ">");
            }
        }

        if (d->hint != NULL)
            ui_text_cz(x + w / 2.0f, y_hint, s_hint, Z_DLG_TEXT, C_DIM,
                       d->hint);
    }
}

/* Reference entry: a hex field the operator fills from the adapter's label.
   Same furniture and the same z-layers as the consent box, so it cannot be
   drawn under anything (BUG-055 / BUG-057), and the same scale, so it is as
   legible as the terminal. */
static void draw_entry(const ui_entry_t *e)
{
    const float w = UI_ENTRY_W;
    const float x = (UI_SCREEN_W - w) / 2.0f;
    const float y = 104.0f;
    const float pad = 10.0f;
    const float bw = w - 2.0f * pad;
    const float sc = UI_DLG_SCALE;
    const float cell = FONTM_CELL * sc;
    const float s_title = fit_scale(&e->title, 1, bw, sc);
    const float s_hint  = fit_scale(&e->hint, 1, bw, sc);
    char addr[24];
    char caret[24];
    float y_title = y + 5.0f;
    float y_addr  = y_title + cell + 6.0f;
    float y_hint  = y_addr + cell + 12.0f;
    float h = (y_hint - y) + FONTM_CELL * s_hint + 6.0f;
    int i, c;

    /* "00:04:1F:71:9B:41" - 17 cells, 6 groups of 2 digits. */
    for (i = 0, c = 0; i < UI_ENTRY_DIGITS; ++i) {
        addr[c++] = e->digits[i];
        if ((i & 1) && i != UI_ENTRY_DIGITS - 1)
            addr[c++] = ':';
    }
    addr[c] = '\0';

    /* The caret is a second string of the same length and advance, with a
       marker under the selected digit: alignment is arithmetic, not eyeballed. */
    {
        int pos = e->cursor;
        int out = 0;
        for (i = 0; i < UI_ENTRY_DIGITS; ++i) {
            caret[out++] = (i == pos) ? '^' : ' ';
            if ((i & 1) && i != UI_ENTRY_DIGITS - 1)
                caret[out++] = ' ';
        }
        caret[out] = '\0';
    }

    ui_rect(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, Z_DLG_GLOW, C_EDGE_SEL);
    ui_rect(x, y, w, h, Z_DLG_FILL, C_BG);
    ui_rect(x, y, w, 1, Z_DLG_EDGE, C_EDGE_SEL);
    ui_rect(x, y + h - 1, w, 1, Z_DLG_EDGE, C_EDGE_SEL);
    ui_rect(x, y, 1, h, Z_DLG_EDGE, C_EDGE_SEL);
    ui_rect(x + w - 1, y, 1, h, Z_DLG_EDGE, C_EDGE_SEL);

    ui_text_cz(x + w / 2.0f, y_title, s_title, Z_DLG_TEXT, C_AMBER,
               e->title != NULL ? e->title : "STATION ADDRESS");

    /* The field itself is centred as a block, so a 17-character address sits
       symmetrically in a 300-wide box. */
    ui_text_cz(x + w / 2.0f, y_addr, sc, Z_DLG_TEXT,
               e->complete ? C_TEXT : C_DIM, addr);
    ui_text_cz(x + w / 2.0f, y_addr + cell + 2.0f, sc, Z_DLG_TEXT,
               C_EDGE_SEL, caret);

    if (e->hint != NULL)
        ui_text_cz(x + w / 2.0f, y_hint, s_hint, Z_DLG_TEXT, C_DIM, e->hint);

    (void)bw;
}

void ui_frame(const ui_state_t *st)
{
    int i;

    gsKit_clear(gs, C_BG);

    /* Header */
    ui_text_l(8.0f, 3.0f, 0.30f, C_DIM,
              st->title != NULL ? st->title : "PS2 NETWORK DOCTOR");

    for (i = 0; i < UI_CARD_COUNT; ++i)
        draw_card(i, st);

    /* Status text sits under the Fix card, as the spec requires. */
    if (st->status_text != NULL) {
        float fx = (float)(UI_CARD_X0 + UI_STAGE_FIX * (UI_CARD_W + UI_CARD_GAP)
                           + UI_CARD_W / 2);
        ui_text_c(fx, (float)(UI_CARD_Y0 + UI_CARD_H + 10), 0.34f,
                  st->status_color, st->status_text);
    }

    if (st->hint != NULL) {
        ui_text_c(UI_SCREEN_W / 2.0f, (float)(UI_CARD_Y0 + UI_CARD_H + 32),
                  0.30f, C_DIM, st->hint);
    }

    if (st->terminal_visible) {
        char padrec[64];

        ui_term_draw((float)UI_TERM_X, (float)UI_TERM_Y, (float)UI_TERM_W,
                     (float)UI_TERM_H, C_EDGE, C_TEXT);
        ui_text_l((float)(UI_TERM_X + 6), (float)(UI_TERM_Y + UI_TERM_H + 2),
                  0.26f, C_DIM, "TERMINAL - SELECT hides this panel");

        /* Proof of life for the controller: if these numbers change when a
           button is pressed, the UI is alive and only the mapping is wrong.
           rq is padGetReqState - a request stuck below COMPLETE explains a port
           that never becomes usable while every other call succeeds. */
        snprintf(padrec, sizeof(padrec), "PAD st=%d rq=%d rd=%d raw=%04X",
                 ui_pad_state, ui_pad_req, ui_pad_reads, (unsigned)ui_pad_raw);
        ui_text_l(316.0f, (float)(UI_TERM_Y + UI_TERM_H + 2), 0.26f, C_DIM,
                  padrec);
    }

    /* Last, so nothing can be drawn over a question that is waiting for an
       answer. */
    if (st->dialog != NULL)
        draw_dialog(st->dialog);

    /* Same rule for the reference field: it has focus while it is up. */
    if (st->entry != NULL)
        draw_entry(st->entry);

    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
    gsKit_TexManager_nextFrame(gs);
}
