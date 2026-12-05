/* PS2 Network Doctor - Wire View UI (Build 0003)
 *
 * Shared vocabulary for the graphics, input and terminal modules. Nothing in
 * here touches the diagnostic path: these modules are compiled only into UI
 * builds, and the diagnostic build never references them.
 *
 * The whole UI is drawn through gsKit. That is deliberate: libdebug/scr_printf
 * also drives the GS and the GIF, and two owners of the same hardware produce
 * intermittent failures that are impossible to reproduce. One owner, always.
 */

#ifndef P2ND_UI_H
#define P2ND_UI_H

#include <tamtypes.h>

/* ------------------------------------------------------------------ */
/* Screen                                                              */
/* ------------------------------------------------------------------ */
#define UI_SCREEN_W       640
#define UI_SCREEN_H       448

/* ------------------------------------------------------------------ */
/* Stage cards                                                         */
/* ------------------------------------------------------------------ */
#define UI_CARD_COUNT     5
#define UI_CARD_W         112
#define UI_CARD_H         64
#define UI_CARD_GAP       11
#define UI_CARD_X0        ((UI_SCREEN_W - (UI_CARD_COUNT * UI_CARD_W + \
                           (UI_CARD_COUNT - 1) * UI_CARD_GAP)) / 2)
#define UI_CARD_Y0        26

/* ------------------------------------------------------------------ */
/* Terminal panel                                                      */
/* ------------------------------------------------------------------ */
#define UI_TERM_X         8
#define UI_TERM_Y         136
#define UI_TERM_W         (UI_SCREEN_W - 2 * UI_TERM_X)
#define UI_TERM_H         300
#define UI_TERM_COLS      70
#define UI_TERM_ROWS      28
#define UI_TERM_SCALE     0.34f
#define UI_TERM_LEAD      1.10f   /* line height multiplier over glyph height */

/* ------------------------------------------------------------------ */
/* Stages                                                              */
/* ------------------------------------------------------------------ */
typedef enum {
    UI_STAGE_CHECK = 0,
    UI_STAGE_INSPECT,
    UI_STAGE_DIAGNOSE,
    UI_STAGE_FIX,
    UI_STAGE_EXIT
} ui_stage_t;

typedef enum {
    UI_STATE_IDLE = 0,
    UI_STATE_RUNNING,
    UI_STATE_DONE,
    UI_STATE_FAILED,
    UI_STATE_REFUSED   /* finished, but refused on purpose - not a failure and
                          never a success. Rendered amber, never green. */
} ui_stage_state_t;

typedef enum {
    UI_EVENT_NONE = 0,
    UI_EVENT_LEFT,
    UI_EVENT_RIGHT,
    UI_EVENT_UP,
    UI_EVENT_DOWN,
    UI_EVENT_CONFIRM,     /* X        */
    UI_EVENT_BACK,        /* TRIANGLE */
    UI_EVENT_TOGGLE_TERM  /* SELECT   */
} ui_event_t;

typedef struct {
    ui_stage_state_t state;
    int selectable;        /* X may select it right now */
} ui_card_t;

/* ------------------------------------------------------------------ */
/* Modal dialog                                                        */
/*                                                                     */
/* A consent question is not a line of transcript: it has to stop the  */
/* eye and it has to be answerable without reading the panel behind it.*/
/* Two buttons, one highlight, the keys named on the box itself.       */
/* ------------------------------------------------------------------ */
#define UI_DLG_LINES 6
#define UI_DLG_W     240.0f    /* box width  (-20% from 300)          */
#define UI_DLG_BTN_W 110.0f    /* stacked buttons, centred in the box */
#define UI_DLG_BTN_H  13.0f
/* Same scale as the terminal body text. A dialog the operator has to squint at
   is not a safety feature. */
#define UI_DLG_SCALE  0.34f

typedef struct {
    const char *title;                  /* e.g. "WARNING: Repair Now?"     */
    const char *line[UI_DLG_LINES];     /* body, may be fewer              */
    int         n_lines;
    const char *yes;                    /* button 0 label                  */
    const char *no;                     /* button 1 label                  */
    int         sel;                    /* 0 = YES highlighted, 1 = NO     */
    const char *hint;                   /* keys, printed under the buttons */
} ui_dialog_t;

/* ------------------------------------------------------------------ */
/* Reference entry (the station address printed on the adapter)        */
/*                                                                     */
/* A hex field, one caret, the keys named on the box. Used before a    */
/* repair so the plan is checked against the label rather than against */
/* the chip's own opinion of itself.                                   */
/* ------------------------------------------------------------------ */
#define UI_ENTRY_DIGITS 12
#define UI_ENTRY_W      300.0f

typedef struct {
    const char *title;                  /* "STATION ADDRESS"               */
    const char *digits;                 /* 12 chars, uppercase hex         */
    int         cursor;                 /* 0..11                           */
    int         complete;               /* 1 = value is 12 digits, not 0s  */
    const char *hint;                   /* keys                             */
} ui_entry_t;

typedef struct {
    ui_card_t card[UI_CARD_COUNT];
    int selected;          /* highlighted card index */
    int terminal_visible;
    float progress;        /* 0..1, the Check loading bar */
    const char *title;         /* header line, e.g. version + build */
    const char *status_text;   /* shown under the Fix card, may be NULL */
    u64 status_color;
    const char *hint;          /* small line under the cards, may be NULL */
    const ui_dialog_t *dialog; /* modal box drawn over everything, or NULL */
    const ui_entry_t  *entry;  /* reference entry panel, or NULL */
} ui_state_t;

extern const char *const ui_stage_labels[UI_CARD_COUNT];

/* ------------------------------------------------------------------ */
/* Graphics                                                            */
/* ------------------------------------------------------------------ */
int  ui_init(void);
void ui_frame(const ui_state_t *st);   /* draw + present one frame */
void ui_fatal_frame(void);             /* red screen: gsKit up, font failed */
extern int ui_pad_ok;                  /* 0 when no controller answered */

/* Text: z picks the layer. Ordinary text is 8; anything that must sit over
   existing text (a modal box) draws its own text at 24 over furniture at
   20..22. See the scale comment in ui_gfx.c. */
void ui_text_l(float x, float y, float scale, u64 color, const char *s);
void ui_text_c(float cx, float y, float scale, u64 color, const char *s);
void ui_text_lz(float x, float y, float scale, int z, u64 color,
                const char *s);
void ui_text_cz(float cx, float y, float scale, int z, u64 color,
                const char *s);
void ui_rect(float x, float y, float w, float h, int z, u64 color);

/* Colour palette, so status colours cannot drift between panels. */
u64  ui_color_text(void);
u64  ui_color_dim(void);
u64  ui_color_green(void);
u64  ui_color_red(void);
u64  ui_color_amber(void);
u64  ui_color_blue(void);

/* ------------------------------------------------------------------ */
/* Input                                                               */
/* ------------------------------------------------------------------ */
int       ui_input_init(void);
int       ui_input_step(void);   /* one slice; 1 ready, 0 busy, -1 absent */
int       ui_input_reset(void);  /* forget the port: the IOP was reset */
ui_event_t ui_poll(void);

/* Live input telemetry, drawn on screen so a photo can answer "did the pad
   speak at all?" without a file. */
extern int ui_pad_ok;
extern int ui_pad_state;
extern int ui_pad_req;
extern int ui_pad_reads;
extern u32 ui_pad_raw;

/* ------------------------------------------------------------------ */
/* Terminal panel                                                      */
/* ------------------------------------------------------------------ */
#define UI_TERM_RING 160

void ui_term_init(void);
void ui_term_clear(void);
void ui_term_printf(const char *fmt, ...);   /* feeds the on-screen panel */
void ui_term_draw(float x, float y, float w, float h, u64 edge, u64 text);

/* ---- stage transcript (what the panel showed, for the USB file) ----------
 * The ring drops old lines, which is right for the screen and wrong for the
 * record. Every finalised line is also appended to a separate buffer that is
 * only reset when a stage starts, so a stage can be written to the stick as
 * text instead of being photographed off a television.
 */
void         ui_term_stage_reset(void);
const char  *ui_term_stage_text(void);
int          ui_term_stage_length(void);
void         ui_term_stage_truncated(int *flag);

/* ------------------------------------------------------------------ */
/* Stage record on USB                                                 */
/* ------------------------------------------------------------------ */
/* Appends one stage's transcript to STAGES_0001.TXT and rewrites the file
   whole. Best effort: a missing stick, a closed fileXio path or a full FAT
   volume must never disturb a run, so failures are reported and dropped. */
void p2nd_stage_log(const char *stage, const char *text, int truncated);

#endif /* P2ND_UI_H */
