/* PS2 Network Doctor - Wire View UI: terminal panel (Build 0003)
 *
 * A ring of short lines, drawn inside the panel rectangle defined in ui.h.
 * This replaces scr_printf for UI builds; the line buffer is the single source
 * of what the panel shows, so a screenshot and the buffer cannot disagree.
 */

#include <tamtypes.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "ui.h"

#define TERM_RING 160

static char ring[TERM_RING][UI_TERM_COLS + 1];
static int  ring_head;   /* slot being filled */
static int  ring_used;   /* slots that hold a line, 0..TERM_RING */
static int  cursor_col;  /* length of the line in ring_head */

/* Stage transcript: every line the panel finalised since the stage began.
   The ring above is bounded because the screen is; this is bounded too, but a
   stage that overflows it says so rather than dropping lines silently. */
#define TERM_STAGE_BYTES 24576
static char stage_buf[TERM_STAGE_BYTES];
static int  stage_len;
static int  stage_cut;

void ui_term_stage_reset(void)
{
    stage_len = 0;
    stage_cut = 0;
    stage_buf[0] = '\0';
}

const char *ui_term_stage_text(void)
{
    return stage_buf;
}

int ui_term_stage_length(void)
{
    return stage_len;
}

void ui_term_stage_truncated(int *flag)
{
    if (flag)
        *flag = stage_cut;
}

/* Copy one finalised display line into the stage transcript. Wrapped lines
   arrive here as separate lines, which is honest: the file then shows the same
   breaks the television showed. */
static void stage_append(const char *line)
{
    int n = (int)strlen(line);

    if (stage_len + n + 2 >= TERM_STAGE_BYTES) {
        stage_cut = 1;
        return;
    }

    memcpy(stage_buf + stage_len, line, (size_t)n);
    stage_len += n;
    stage_buf[stage_len++] = '\n';
    stage_buf[stage_len] = '\0';
}

void ui_term_init(void)
{
    memset(ring, 0, sizeof(ring));
    ring_head = 0;
    ring_used = 1;
    cursor_col = 0;
    ring[0][0] = '\0';
    ui_term_stage_reset();
}

void ui_term_clear(void)
{
    ui_term_init();
}

/* The ring keeps the newest TERM_RING lines and drops the oldest, which is
   what a terminal is expected to do. */
static void term_newline(void)
{
    ring[ring_head][cursor_col] = '\0';
    stage_append(ring[ring_head]);
    ring_head = (ring_head + 1) % TERM_RING;
    if (ring_used < TERM_RING)
        ring_used++;
    cursor_col = 0;
    ring[ring_head][0] = '\0';
}

static void term_putc(char c)
{
    if (c == '\r')
        return;

    if (c == '\n') {
        term_newline();
        return;
    }

    if (cursor_col >= UI_TERM_COLS)
        term_newline();

    ring[ring_head][cursor_col++] = c;
    ring[ring_head][cursor_col] = '\0';
}

void ui_term_printf(const char *fmt, ...)
{
    char temp[512];
    va_list ap;
    int i, start = 0;
    int len;

    va_start(ap, fmt);
    vsnprintf(temp, sizeof(temp), fmt, ap);
    va_end(ap);

    len = (int)strlen(temp);

    /* Wrap on a word boundary. Breaking mid-token produced lines like
       "…1572c1" / "9654c83b23c9" / "=1", which read as corruption rather than
       as a wrapped line, and a wrapped "writes=0 ewen=0 … neighbours" hid its
       last value on a line of its own. A continuation line is indented by two
       columns so it is visibly a continuation. */
    while (len - start > UI_TERM_COLS) {
        int cut = start + UI_TERM_COLS;
        int brk = cut;
        while (brk > start && temp[brk] != ' ')
            brk--;
        if (brk <= start + 8)          /* no usable space: hard break */
            brk = cut;

        for (i = start; i < brk; ++i)
            term_putc(temp[i]);
        term_newline();

        start = brk;
        while (temp[start] == ' ')
            start++;
        term_putc(' ');
        term_putc(' ');
    }

    for (i = start; i < len; ++i)
        term_putc(temp[i]);

    /* One call is one line, always. Without this the transcript runs together:
       a missing '\n' at any call site silently concatenates two entries. */
    term_newline();
}

/* Draw the panel and the newest UI_TERM_ROWS lines inside it. */
void ui_term_draw(float x, float y, float w, float h, u64 edge, u64 text)
{
    int count, first, row;

    ui_rect(x, y, w, h, 1, 0x80101014ULL);
    ui_rect(x, y, w, 1, 2, edge);
    ui_rect(x, y + h - 1, w, 1, 2, edge);
    ui_rect(x, y, 1, h, 2, edge);
    ui_rect(x + w - 1, y, 1, h, 2, edge);

    count = ring_used < UI_TERM_ROWS ? ring_used : UI_TERM_ROWS;
    first = (ring_head - count + 1 + TERM_RING) % TERM_RING;

    for (row = 0; row < count; ++row) {
        int slot = (first + row) % TERM_RING;
        ui_text_l(x + 6.0f,
                  y + 5.0f + row * (26.0f * UI_TERM_SCALE * UI_TERM_LEAD),
                  UI_TERM_SCALE, text, ring[slot]);
    }
}
