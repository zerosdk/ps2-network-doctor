/*
 * p2nd_verdict.c - Phase 6: the verdict engine.
 *
 * Order of the tests matters and is the whole design:
 *
 *   1. Is there an adapter at all?        no  -> UNKNOWN / NO_ADAPTER
 *   2. Can the read be believed?          no  -> UNKNOWN / READ_NOT_TRUSTED
 *   3. Is the identity present?           no  -> DAMAGED / IDENTITY_BLANK
 *   4. Does the checksum hold?            yes -> HEALTHY
 *   5. Is the required word 0 reachable by clearing bits only?
 *                                         yes -> READY_FOR_REPAIR
 *                                          no -> DAMAGED / NEEDS_ERASE
 *
 * Step 2 comes before every conclusion on purpose. Two passes that disagree
 * mean the value on the wire is not the value in the cell, and any verdict
 * drawn from it would be fiction - including "HEALTHY", which is the dangerous
 * one because it would leave a damaged adapter in service.
 */

#include <stdio.h>
#include <string.h>

#include "p2nd_verdict.h"

/* ------------------------------------------------------------------ */
/* Reference check: the station address printed on the adapter's label */
/*                                                                     */
/* The chip alone cannot tell "word 0 was never programmed" from "an    */
/* identity word lost a bit": three unknowns against one equation. The  */
/* label is the only outside fact available, so a repair is only ever   */
/* offered against it.                                                  */
/*                                                                     */
/* Pure function, no I/O, so every branch below is host-testable.       */
/* Returns 0 when the label agrees with the chip and the plan is safe.  */
/* ------------------------------------------------------------------ */
int p2nd_ref_check(const p2nd_facts_t *f, const unsigned char mac[6],
                   unsigned int *why, unsigned int *w0_ref)
{
    unsigned int w0 = (unsigned int)mac[0] | ((unsigned int)mac[1] << 8);
    unsigned int w1 = (unsigned int)mac[2] | ((unsigned int)mac[3] << 8);
    unsigned int w2 = (unsigned int)mac[4] | ((unsigned int)mac[5] << 8);
    unsigned int w3 = (w0 + w1 + w2) & 0xFFFFu;
    unsigned int target;

    if (w0_ref != NULL)
        *w0_ref = w0;
    if (why != NULL)
        *why = P2ND_REF_OK;

    /* An address a LAN cannot use is a typo, not a repair target. */
    if ((mac[0] & 0x01u) != 0u || (w0 == 0u && w1 == 0u && w2 == 0u)) {
        if (why != NULL) *why = P2ND_REF_MAC_INVALID;
        return -1;
    }

    /* The identity words must match the label. If one of them does not, the
       chip's identity is damaged and a write to word 0 could not mend it: it
       would only make the checksum agree with a wrong address. */
    if ((f->w[1] & 0xFFFFu) != w1 || (f->w[2] & 0xFFFFu) != w2 ||
        (f->w[3] & 0xFFFFu) != w3) {
        unsigned int bad = 1u;
        if ((f->w[1] & 0xFFFFu) == w1)
            bad = ((f->w[2] & 0xFFFFu) != w2) ? 2u : 3u;
        if (why != NULL) *why = P2ND_REF_IDENTITY_W1 + (bad - 1u);
        return -1;
    }

    /* Identity agrees, so the checksum-required word 0 is the label's word 0
       by construction. Recompute it anyway: if this ever differs, the label
       and the chip are not describing the same seven numbers. */
    target = ((f->w[3] & 0xFFFFu) - (f->w[1] & 0xFFFFu) -
              (f->w[2] & 0xFFFFu)) & 0xFFFFu;
    if (target != w0) {
        if (why != NULL) *why = P2ND_REF_CHECKSUM_MISMATCH;
        return -1;
    }

    /* A program cycle only clears bits. A target needing a 0 -> 1 change is
       not reachable without an erase, which this tool does not perform. */
    if ((w0 & ~(f->w[0] & 0xFFFFu) & 0xFFFFu) != 0u) {
        if (why != NULL) *why = P2ND_REF_NEEDS_ERASE;
        return -1;
    }

    return 0;
}

const char *p2nd_ref_text(unsigned int why)
{
    switch (why) {
    case P2ND_REF_OK:                return "label agrees with the chip";
    case P2ND_REF_MAC_INVALID:       return "not a usable unicast address";
    case P2ND_REF_IDENTITY_W1:       return "word 1 differs from the label";
    case P2ND_REF_IDENTITY_W2:       return "word 2 differs from the label";
    case P2ND_REF_IDENTITY_W3:       return "word 3 differs from the label";
    case P2ND_REF_CHECKSUM_MISMATCH: return "label is not self-consistent";
    case P2ND_REF_NEEDS_ERASE:       return "repair needs an erase (not implemented)";
    default:                         return "unknown reference result";
    }
}

void p2nd_verdict_compute(const p2nd_facts_t *f, p2nd_diagnosis_t *d)
{
    unsigned int i;
    unsigned int mac_word[4];
    int mac_zero = 1, mac_ff = 1;

    memset(d, 0, sizeof(*d));

    if (!f->adapter_present) {
        d->verdict = P2ND_VERDICT_UNKNOWN;
        d->why = P2ND_WHY_NO_ADAPTER;
        return;
    }

    /* The snapshot must carry three completed, agreeing passes and the dump
       suite's own gate. Anything less and we decline to judge. */
    if (f->p3_pass_count < 3u || !f->p3_agree || !f->dump_validated) {
        d->verdict = P2ND_VERDICT_UNKNOWN;
        d->why = P2ND_WHY_READ_NOT_TRUSTED;
        return;
    }

    d->target = f->w0_derived & 0xFFFFu;
    d->current = f->w[0] & 0xFFFFu;

    /* Plan MAC: the address the target word 0 would produce with the identity
       words as read. Same little-endian packing the facts layer uses. */
    mac_word[0] = d->target;
    mac_word[1] = f->w[1] & 0xFFFFu;
    mac_word[2] = f->w[2] & 0xFFFFu;
    mac_word[3] = 0;
    for (i = 0; i < 6; ++i) {
        unsigned int wd = mac_word[i >> 1];
        d->plan_mac[i] = (unsigned char)((i & 1) ? ((wd >> 8) & 0xFFu)
                                                 : (wd & 0xFFu));
        if (d->plan_mac[i] != 0x00u)
            mac_zero = 0;
        if (d->plan_mac[i] != 0xFFu)
            mac_ff = 0;
    }

    /* Identity = words 1..3. Blank means nothing to derive from and nothing to
       restore: the chip cannot tell us who it is. */
    if ((f->w[1] == 0xFFFFu && f->w[2] == 0xFFFFu && f->w[3] == 0xFFFFu) ||
        (f->w[1] == 0x0000u && f->w[2] == 0x0000u && f->w[3] == 0x0000u)) {
        d->verdict = P2ND_VERDICT_DAMAGED;
        d->why = P2ND_WHY_IDENTITY_BLANK;
        return;
    }

    if (f->checksum_ok) {
        /* Checksum holds. The address it produces must still be one a LAN can
           use: a multicast "station address" means the identity words are
           wrong in a way no write to word 0 can mend, so calling this healthy
           would be the more misleading answer. */
        if (f->mac[0] & 0x01u) {
            d->verdict = P2ND_VERDICT_DAMAGED;
            d->why = P2ND_WHY_MAC_INVALID;
            return;
        }
        d->verdict = P2ND_VERDICT_HEALTHY;
        d->why = P2ND_WHY_CHECKSUM_MATCH;
        return;
    }

    /* One blank identity word is as fatal as three. A partly blank chip can be
       made checksum-consistent by arithmetic - the sum would hold while the
       address it produced was fiction - and the tool would then call the
       adapter repaired. Only checked once the checksum has already failed, so
       a working adapter is never second-guessed. */
    for (i = 1; i < 4; ++i) {
        if (f->w[i] == 0xFFFFu || f->w[i] == 0x0000u) {
            d->verdict = P2ND_VERDICT_DAMAGED;
            d->why = P2ND_WHY_IDENTITY_INCOMPLETE;
            return;
        }
    }

    /* The plan must produce a usable unicast station address. Multicast or
       broadcast here would mean the identity words are wrong in a way no write
       to word 0 can mend. */
    if ((d->plan_mac[0] & 0x01u) || mac_zero || mac_ff) {
        d->verdict = P2ND_VERDICT_DAMAGED;
        d->why = P2ND_WHY_MAC_INVALID;
        return;
    }

    /* The repair is a plain WRITE, and a 93C46 WRITE can only clear bits
       (AND, not assignment). Bits the target needs set would require an ERASE,
       which this module deliberately does not implement. */
    d->repair_bits = d->target & ~d->current & 0xFFFFu;

    if (d->repair_bits == 0u) {
        d->verdict = P2ND_VERDICT_READY_FOR_REPAIR;
        d->why = P2ND_WHY_WORD0_MISMATCH_REPAIRABLE;
        d->fix_allowed = 1u;
    } else {
        d->verdict = P2ND_VERDICT_DAMAGED;
        d->why = P2ND_WHY_NEEDS_ERASE;
    }
}

const char *p2nd_verdict_name(p2nd_verdict_t v)
{
    switch (v) {
    case P2ND_VERDICT_HEALTHY:          return "HEALTHY";
    case P2ND_VERDICT_READY_FOR_REPAIR: return "READY FOR REPAIR";
    case P2ND_VERDICT_DAMAGED:          return "DAMAGED";
    default:                            return "UNKNOWN";
    }
}

const char *p2nd_verdict_why_text(p2nd_why_t w)
{
    switch (w) {
    case P2ND_WHY_NO_ADAPTER:
        return "no Network Adaptor answered on DEV9";
    case P2ND_WHY_READ_NOT_TRUSTED:
        return "read not trustworthy (passes disagree or dump gate failed)";
    case P2ND_WHY_CHECKSUM_MATCH:
        return "checksum holds: word0 + word1 + word2 = word3";
    case P2ND_WHY_WORD0_MISMATCH_REPAIRABLE:
        return "word 0 is wrong but the required value only clears bits";
    case P2ND_WHY_IDENTITY_BLANK:
        return "words 1..3 are blank: the chip cannot state its identity";
    case P2ND_WHY_IDENTITY_INCOMPLETE:
        return "an identity word reads blank: the sum would hold on fiction";
    case P2ND_WHY_MAC_INVALID:
        return "the repaired word would make a non-unicast station address";
    case P2ND_WHY_NEEDS_ERASE:
        return "required word 0 needs a bit set 0->1: erase not implemented";
    case P2ND_WHY_WRITE_UNVERIFIED:
        return "written value did not read back";
    default:
        return "no finding";
    }
}
