/*
 * p2nd_verdict.h - the one function that decides what the adapter is.
 *
 * Phase 6 of the Wire View UI. It reads the Check snapshot and nothing else:
 * no hardware, no I/O, no report text. Because it is a pure function of
 * p2nd_facts_t, it can be exercised against synthetic word images on a host,
 * which is how the three verdicts are tested without a damaged adapter.
 *
 * Three outcomes plus one refusal to answer:
 *
 *   HEALTHY           checksum holds, identity is not blank, read confirmed
 *   READY_FOR_REPAIR  checksum fails, identity usable, target reachable by
 *                     clearing bits only (a plain WRITE can do it)
 *   DAMAGED           identity blank/contradictory, or the only path needs an
 *                     erase (0 -> 1), which this tool does not perform
 *   UNKNOWN           the read itself is not trustworthy, or no adapter
 *
 * UNKNOWN is not a fourth diagnosis, it is the absence of one. A verdict built
 * on disagreeing read passes would be a guess dressed as a finding.
 */

#ifndef P2ND_VERDICT_H
#define P2ND_VERDICT_H

#include "p2nd_facts.h"

typedef enum {
    P2ND_VERDICT_UNKNOWN = 0,
    P2ND_VERDICT_HEALTHY,
    P2ND_VERDICT_READY_FOR_REPAIR,
    P2ND_VERDICT_DAMAGED
} p2nd_verdict_t;

typedef enum {
    P2ND_WHY_NONE = 0,
    P2ND_WHY_NO_ADAPTER,
    P2ND_WHY_READ_NOT_TRUSTED,
    P2ND_WHY_CHECKSUM_MATCH,
    P2ND_WHY_WORD0_MISMATCH_REPAIRABLE,
    P2ND_WHY_IDENTITY_BLANK,
    P2ND_WHY_IDENTITY_INCOMPLETE,
    P2ND_WHY_MAC_INVALID,
    P2ND_WHY_NEEDS_ERASE,
    P2ND_WHY_WRITE_UNVERIFIED
} p2nd_why_t;

typedef struct {
    p2nd_verdict_t verdict;
    p2nd_why_t     why;
    unsigned int   target;        /* word 0 the checksum requires, 0..0xFFFF */
    unsigned int   current;       /* word 0 as read                          */
    unsigned int   repair_bits;   /* bits that must go 0 -> 1 (0 = plain write)*/
    unsigned int   fix_allowed;   /* 1 only when a plain WRITE can finish it */
    unsigned char  plan_mac[6];   /* station address the plan would create   */
    unsigned char  plan_mac_pad[2];
} p2nd_diagnosis_t;

/* Pure. Same facts in, same diagnosis out, always. */
void p2nd_verdict_compute(const p2nd_facts_t *f, p2nd_diagnosis_t *d);

const char *p2nd_verdict_name(p2nd_verdict_t v);
const char *p2nd_verdict_why_text(p2nd_why_t w);

/* ------------------------------------------------------------------ */
/* Reference (the station address printed on the adapter's label)      */
/*                                                                     */
/* The identity words cannot be derived from the chip, so a repair of  */
/* word 0 is only offered against an outside fact. This check is pure  */
/* and is the gate that turns "the checksum can be satisfied" into     */
/* "the address this produces is the one on the label".               */
/* ------------------------------------------------------------------ */
#define P2ND_REF_OK                 0u
#define P2ND_REF_MAC_INVALID        1u
#define P2ND_REF_IDENTITY_W1        2u
#define P2ND_REF_IDENTITY_W2        3u
#define P2ND_REF_IDENTITY_W3        4u
#define P2ND_REF_CHECKSUM_MISMATCH  5u
#define P2ND_REF_NEEDS_ERASE        6u

int  p2nd_ref_check(const p2nd_facts_t *f, const unsigned char mac[6],
                    unsigned int *why, unsigned int *w0_ref);
const char *p2nd_ref_text(unsigned int why);

/* Prints the diagnosis to the Wire View panel (and therefore to
   STAGES_0001.TXT). */
void p2nd_verdict_show(const p2nd_diagnosis_t *d);

#endif /* P2ND_VERDICT_H */
