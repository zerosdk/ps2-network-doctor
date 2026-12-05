#ifndef P2ND_UI_PREVIEW_H
#define P2ND_UI_PREVIEW_H

#include "p2nd_facts.h"
#include "ee_write.h"

/* Wire View shell. Runs the diagnostics behind the Check card unless the
   artifact was built with --ui-preview, in which case Check only proves the
   shell (display, font, modules, controller). */
int ui_preview_run(void);

/* Implemented in main.c: the whole proven diagnostic sequence, unchanged,
   from IOP reset to report written. Returns 0 when the report was saved. */
int p2nd_pipeline_run(void);

/* Implemented in main.c (Phase 7): loads the write module once, after the
   operator has consented to a plan, handing it the four words that were on
   screen. Returns the module result code; the caller judges success only from
   the read-back the module performed. A VERIFY build returns the gate code
   without loading anything. */
int p2nd_fix_apply(const p2nd_facts_t *approved, p2nd_ee_write_result_t *out);

/* Implemented in main.c: the USB root Check detected ("mass:/" style), or an
   empty string when none was found. Read by Fix to look for REF_MAC.TXT. */
const char *p2nd_usb_root(void);

/* Implemented in main.c: writes RECEIPT_0001.TXT beside the report - the
   address that was approved, the words before, the words read back after, the
   counters. Returns 0 when the file was written and read back. */
int p2nd_receipt_write(const p2nd_facts_t *before,
                       const p2nd_ee_write_result_t *after,
                       const unsigned char mac[6], const char *source);

/* Implemented in main.c: reads PS2_NETWORK_DOCTOR/REF_MAC.TXT from the stick
   into buf. Returns the byte count, or <= 0 when there is no file. The parse
   stays in the UI so nothing here decides what an address looks like. */
int p2nd_ref_file_read(char *buf, int size);

/* Implemented in main.c: the one proven power-off path (stop USB mass, close
   PFS, DEV9 off, poweroffShutdown). p2nd_power_off() only returns if the
   console is still alive. */
int p2nd_power_setup(void);
int p2nd_power_off(void);

/* Implemented in ui_preview.c: draws one frame with the given progress so the
   Check bar advances on real work, and returns so the caller keeps working. */
void ui_pipeline_pump(int done, int total, const char *label);

/* Implemented in ui_preview.c: called once per diagnostic line so the
   transcript streams instead of arriving in chunks. */
void ui_pipeline_tick(void);

#endif /* P2ND_UI_PREVIEW_H */
