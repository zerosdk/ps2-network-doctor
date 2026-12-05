/* PS2 Network Doctor - Wire View UI: input (Build 0003)
 *
 * This file does what wLaunchELF's pad.c does, because wLaunchELF is proven to
 * work on this exact console and this is not the place to reinvent it:
 *
 *   SifLoadModule("rom0:SIO2MAN")  + SifLoadModule("rom0:PADMAN")
 *   padInit(0)
 *   for each port: padPortOpen -> waitPadReady -> padInfoMode(PAD_MODETABLE)
 *                  -> padSetMainMode(DUALSHOCK|DIGITAL) -> waitPadReady
 *   read loop: if state is STABLE or FINDCTP1, padRead
 *
 * Two things learned the hard way on hardware, both from wLaunchELF's code:
 *
 * 1. The pad modules come from ROM (rom0:), not from a bundled .irx. A bundled
 *    IRX can be a different build from the modules already resident, and the
 *    EE side then talks to an RPC server it does not expect.
 * 2. padInfoMode() is not optional. It is the query that moves the IOP pad
 *    state machine along before padSetMainMode(); a driver that skips it sits
 *    in an intermediate state (EXECCMD, 0x05) and padRead() never succeeds
 *    while every call still returns success.
 *
 * Scanning is stepped, not blocking: ui_input_step() does a bounded slice so
 * the shell keeps drawing and the Check bar keeps moving.
 */

#include <tamtypes.h>
#include <kernel.h>
#include <delaythread.h>
#include <libpad.h>
#include <string.h>

#include "ui.h"

static char pad_area[2][256] __attribute__((aligned(64)));
static u32 last_pad;             /* buttons held last frame, 1 = down */
static int port;                 /* port that answered */

static int scan_active;
static int scan_port;
static int scan_phase;
static int scan_modes;

enum {
    PH_OPEN = 0,
    PH_WAIT_READY,      /* first waitPadReady */
    PH_INFO,            /* padInfoMode */
    PH_SETMODE,         /* padSetMainMode */
    PH_WAIT_MODE,       /* second waitPadReady */
    PH_READ
};

int ui_pad_ok;
int ui_pad_state = -1;
int ui_pad_req = -1;
int ui_pad_reads;
u32 ui_pad_raw = 0xFFFF;

static int state_readable(int st)
{
    return st == PAD_STATE_STABLE || st == PAD_STATE_FINDCTP1;
}

static int scan_next_port(void)
{
    if (scan_port >= 1) {
        scan_active = 0;
        return -1;
    }
    scan_port++;
    scan_phase = PH_OPEN;
    return 0;
}

/* One bounded slice of wLaunchELF's setupPad(). 1 = ready, 0 = busy, -1 = none */
int ui_input_step(void)
{
    int i;

    if (ui_pad_ok)
        return 1;

    if (!scan_active) {
        padInit(0);
        scan_active = 1;
        scan_port = 0;
        scan_phase = PH_OPEN;
    }

    for (i = 0; i < 8; ++i) {
        int st = padGetState(scan_port, 0);

        ui_pad_state = st;
        ui_pad_req = padGetReqState(scan_port, 0);

        switch (scan_phase) {
        case PH_OPEN:
            if (padPortOpen(scan_port, 0, pad_area[scan_port]) == 0)
                return scan_next_port();
            scan_phase = PH_WAIT_READY;
            break;

        case PH_WAIT_READY:
            /* wLaunchELF accepts anything that is not still negotiating. */
            if (state_readable(st) || st == PAD_STATE_DISCONN)
                scan_phase = PH_INFO;
            else
                DelayThread(10000);
            break;

        case PH_INFO:
            if (st == PAD_STATE_DISCONN) {
                if (scan_next_port() != 0)
                    return -1;
                break;
            }
            scan_modes = padInfoMode(scan_port, 0, PAD_MODETABLE, -1);
            scan_phase = PH_SETMODE;
            break;

        case PH_SETMODE: {
            int dshock = 0;

            if (scan_modes > 0) {
                int m;

                for (m = 0; m < scan_modes; ++m) {
                    if (padInfoMode(scan_port, 0, PAD_MODETABLE, m) ==
                        PAD_TYPE_DUALSHOCK) {
                        dshock = 1;
                        break;
                    }
                }
            }

            if (dshock)
                padSetMainMode(scan_port, 0, PAD_MMODE_DUALSHOCK,
                               PAD_MMODE_LOCK);
            else
                padSetMainMode(scan_port, 0, PAD_MMODE_DIGITAL,
                               PAD_MMODE_UNLOCK);

            scan_phase = PH_WAIT_MODE;
            break;
        }

        case PH_WAIT_MODE:
            if (state_readable(st)) {
                scan_phase = PH_READ;
            } else if (st == PAD_STATE_DISCONN || st == PAD_STATE_ERROR) {
                if (scan_next_port() != 0)
                    return -1;
            } else {
                /* Still negotiating (FINDCTP1/EXECCMD): give it a slice.
                   Without this branch the loop spun with no delay, because the
                   `else` below used to bind to the inner `if` (BUG-059). */
                DelayThread(10000);
            }
            break;

        case PH_READ:
        default: {
            struct padButtonStatus b;

            if (state_readable(st) && padRead(scan_port, 0, &b) != 0) {
                port = scan_port;
                ui_pad_ok = 1;
                ui_pad_reads = 1;
                scan_active = 0;
                ui_pad_raw = (u16)b.btns;
                /* A button already held at startup is not a new press. */
                last_pad = 0xFFFFu ^ (u32)(u16)b.btns;
                return 1;
            }
            DelayThread(10000);
            break;
        }
        }
    }

    return 0;
}

int ui_input_reset(void)
{
    ui_pad_ok = 0;
    ui_pad_reads = 0;
    ui_pad_state = -1;
    ui_pad_req = -1;
    ui_pad_raw = 0xFFFF;
    last_pad = 0xFFFF;
    scan_active = 0;
    scan_port = 0;
    scan_phase = PH_OPEN;
    return 0;
}

int ui_input_init(void)
{
    int i, r = 0;

    for (i = 0; i < 600; ++i) {
        r = ui_input_step();
        if (r != 0)
            break;
    }

    return r > 0 ? 0 : -1;
}

ui_event_t ui_poll(void)
{
    struct padButtonStatus b;
    u32 now, pressed;

    if (!ui_pad_ok)
        return UI_EVENT_NONE;

    ui_pad_state = padGetState(port, 0);
    if (!state_readable(ui_pad_state))
        return UI_EVENT_NONE;

    if (padRead(port, 0, &b) == 0)
        return UI_EVENT_NONE;

    ui_pad_reads++;
    ui_pad_raw = (u16)b.btns;

    now = 0xFFFFu ^ (u32)(u16)b.btns;
    pressed = now & ~last_pad;
    last_pad = now;

    if (pressed & PAD_LEFT)
        return UI_EVENT_LEFT;
    if (pressed & PAD_RIGHT)
        return UI_EVENT_RIGHT;
    if (pressed & PAD_UP)
        return UI_EVENT_UP;
    if (pressed & PAD_DOWN)
        return UI_EVENT_DOWN;
    if (pressed & PAD_CROSS)
        return UI_EVENT_CONFIRM;
    if (pressed & PAD_TRIANGLE)
        return UI_EVENT_BACK;
    if (pressed & PAD_SELECT)
        return UI_EVENT_TOGGLE_TERM;

    return UI_EVENT_NONE;
}
