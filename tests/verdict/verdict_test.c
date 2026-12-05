/*
 * verdict_test.c - the Phase 6 verdict engine against synthetic word images.
 *
 * No hardware, no IOP, no file. p2nd_verdict.c is a pure function of
 * p2nd_facts_t, so a damaged adapter is not needed to exercise the three
 * verdicts and the refusal: the images below stand in for chips.
 *
 * Case 2 is the real fault this project was built around, and case 1 is the
 * repaired chip it produced. Both must keep producing the same answer, because
 * if the engine ever changed its mind about 0400/711F/419B/B6BA it would also
 * change its mind about someone else's adapter.
 *
 * The dangerous direction is a false HEALTHY: it leaves a damaged adapter in
 * service, and Fix stays greyed out on it. So every case here that is not
 * provably intact must NOT come back HEALTHY.
 */

#include <stdio.h>
#include <string.h>

#include "../../src/p2nd_verdict.c"   /* the function under test, unmodified */

static int failures;

static void check(int cond, const char *what)
{
    printf("  %-52s %s\n", what, cond ? "PASS" : "FAIL");
    if (!cond)
        failures++;
}

/* Fill the way p2nd_facts_fill() does, so the engine sees the same struct the
   console gives it - including the derived value, the checksum flag and the
   byte packing of the station address. Never hand the engine a half-filled
   struct: it would be testing a shape the product never produces. */
static void make(p2nd_facts_t *f, unsigned int w0, unsigned int w1,
                 unsigned int w2, unsigned int w3)
{
    memset(f, 0, sizeof(*f));
    f->magic = P2ND_FACTS_MAGIC;
    f->adapter_present = 1u;
    f->p3_pass_count = 3u;
    f->p3_agree = 1u;
    f->p3_first_diff_word = 0xFFFFFFFFu;
    f->dump_validated = 1u;
    f->w[0] = w0 & 0xFFFFu;
    f->w[1] = w1 & 0xFFFFu;
    f->w[2] = w2 & 0xFFFFu;
    f->w[3] = w3 & 0xFFFFu;
    f->w0_derived = (f->w[3] - f->w[1] - f->w[2]) & 0xFFFFu;
    f->checksum_ok = (((f->w[0] + f->w[1] + f->w[2]) & 0xFFFFu) == f->w[3])
                     ? 1u : 0u;
    f->mac[0] = (unsigned char)(f->w[0] & 0xFFu);
    f->mac[1] = (unsigned char)((f->w[0] >> 8) & 0xFFu);
    f->mac[2] = (unsigned char)(f->w[1] & 0xFFu);
    f->mac[3] = (unsigned char)((f->w[1] >> 8) & 0xFFu);
    f->mac[4] = (unsigned char)(f->w[2] & 0xFFu);
    f->mac[5] = (unsigned char)((f->w[2] >> 8) & 0xFFu);
}

static void expect(p2nd_facts_t *f, p2nd_verdict_t v, p2nd_why_t w,
                   const char *label)
{
    p2nd_diagnosis_t d;

    printf("\n%s\n", label);
    p2nd_verdict_compute(f, &d);
    check(d.verdict == v, p2nd_verdict_name(v));
    check(d.why == w, p2nd_verdict_why_text(w));
    /* Fix may only be offered when a plain WRITE can finish the job. */
    check(d.fix_allowed == (v == P2ND_VERDICT_READY_FOR_REPAIR ? 1u : 0u),
          "fix_allowed matches the verdict");
    /* Nothing but READY_FOR_REPAIR may ever unlock Fix. */
    if (v != P2ND_VERDICT_READY_FOR_REPAIR)
        check(d.fix_allowed == 0u, "Fix is not offered");
}

int main(void)
{
    p2nd_facts_t f;
    p2nd_diagnosis_t d;
    int i;

    printf("PS2 Network Doctor - verdict engine, synthetic word images\n");

    /* 1. The repaired chip this project produced, as every run since reads it. */
    make(&f, 0x0400u, 0x711Fu, 0x419Bu, 0xB6BAu);
    expect(&f, P2ND_VERDICT_HEALTHY, P2ND_WHY_CHECKSUM_MATCH,
           "[1] healthy as shipped: 0400 711F 419B B6BA");
    check(f.checksum_ok == 1u, "the image satisfies the checksum");

    /* 2. The real fault: word 0 never programmed. Target 0400 only clears bits
          from FF00 (0xFF & 0x04 = 0x04, 0x00 & 0x00 = 0x00). */
    make(&f, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    p2nd_verdict_compute(&f, &d);
    expect(&f, P2ND_VERDICT_READY_FOR_REPAIR, P2ND_WHY_WORD0_MISMATCH_REPAIRABLE,
           "[2] the real fault: word 0 = FF00");
    check(d.target == 0x0400u, "derived target is 0400");
    check(d.repair_bits == 0u, "no bit has to be set");
    check(d.plan_mac[0] == 0x00u && d.plan_mac[1] == 0x04u &&
          d.plan_mac[2] == 0x1Fu && d.plan_mac[3] == 0x71u &&
          d.plan_mac[4] == 0x9Bu && d.plan_mac[5] == 0x41u,
          "plan makes 00:04:1F:71:9B:41");

    /* 3. Word 0 zeroed: 0000 -> 0400 needs bit 10 to go 0 -> 1. No erase. */
    make(&f, 0x0000u, 0x711Fu, 0x419Bu, 0xB6BAu);
    expect(&f, P2ND_VERDICT_DAMAGED, P2ND_WHY_NEEDS_ERASE,
           "[3] a set bit is required: 0000 -> 0400");

    /* 4. Identity gone entirely. */
    make(&f, 0xFF00u, 0xFFFFu, 0xFFFFu, 0xFFFFu);
    expect(&f, P2ND_VERDICT_DAMAGED, P2ND_WHY_IDENTITY_BLANK,
           "[4] identity blank: words 1..3 all FFFF");

    /* 5. One identity word blank. The sum can still be made to hold, which is
          exactly why this must be refused before the arithmetic is trusted. */
    make(&f, 0xFF00u, 0x711Fu, 0xFFFFu, 0xB6BAu);
    expect(&f, P2ND_VERDICT_DAMAGED, P2ND_WHY_IDENTITY_INCOMPLETE,
           "[5] one identity word blank");

    /* 6..8. The read cannot be believed. */
    make(&f, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    f.p3_agree = 0u;
    f.p3_first_diff_word = 0u;
    expect(&f, P2ND_VERDICT_UNKNOWN, P2ND_WHY_READ_NOT_TRUSTED,
           "[6] read passes disagree");

    make(&f, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    f.p3_pass_count = 2u;
    expect(&f, P2ND_VERDICT_UNKNOWN, P2ND_WHY_READ_NOT_TRUSTED,
           "[7] only two passes completed");

    make(&f, 0xFF00u, 0x711Fu, 0x419Bu, 0xB6BAu);
    f.dump_validated = 0u;
    expect(&f, P2ND_VERDICT_UNKNOWN, P2ND_WHY_READ_NOT_TRUSTED,
           "[8] dump suite gate failed");

    /* 9. Nothing answered on DEV9. */
    make(&f, 0x0400u, 0x711Fu, 0x419Bu, 0xB6BAu);
    f.adapter_present = 0u;
    expect(&f, P2ND_VERDICT_UNKNOWN, P2ND_WHY_NO_ADAPTER,
           "[9] no adapter answered");

    /* 10. Checksum holds, but the address is multicast: a chip whose identity
           is wrong in a way no word-0 write can mend. */
    make(&f, 0x0401u, 0x711Fu, 0x419Bu, 0xB6BBu);
    expect(&f, P2ND_VERDICT_DAMAGED, P2ND_WHY_MAC_INVALID,
           "[10] checksum holds but the address is multicast");

    /* 11. All-zero chip: the checksum "holds" on nothing at all. */
    make(&f, 0x0000u, 0x0000u, 0x0000u, 0x0000u);
    expect(&f, P2ND_VERDICT_DAMAGED, P2ND_WHY_IDENTITY_BLANK,
           "[11] all-zero chip satisfies 0+0+0=0");

    /* 12. A different, healthy adapter. The engine must not be specific to the
           chip this project happened to repair. */
    make(&f, 0x1234u, 0x5678u, 0x9ABCu, 0x0368u);
    expect(&f, P2ND_VERDICT_HEALTHY, P2ND_WHY_CHECKSUM_MATCH,
           "[12] a different healthy adapter");

    /* 13. A different damaged adapter whose target also needs a set bit.
           target = 7733 - 1111 - 2222 = 4400; word 0 reads 0F00, so bit 14 has
           to go 0 -> 1. 4400 & ~0F00 = 4000, which no plain WRITE can do. */
    make(&f, 0x0F00u, 0x1111u, 0x2222u, 0x7733u);
    p2nd_verdict_compute(&f, &d);
    printf("\n[13] another adapter, target needs a set bit\n");
    check(d.target == 0x4400u, "derived target is 4400");
    check(d.repair_bits != 0u, "bits would have to be set");
    check(d.verdict == P2ND_VERDICT_DAMAGED, "DAMAGED, not repairable");
    check(d.fix_allowed == 0u, "Fix is not offered");

    /* A last sweep: whatever the image, HEALTHY must imply the checksum really
       holds and the address really is unicast. Cheap, and it is the one
       property that protects a user. */
    printf("\n[14] sweep: every image judged HEALTHY must satisfy its own rule\n");
    {
        static const unsigned int w1[4] = { 0x711Fu, 0x5678u, 0x1111u, 0x0000u };
        int bad = 0, healthy = 0;
        unsigned int a, b;

        for (i = 0; i < 4; ++i) {
            for (a = 0; a < 0x10000u; a = a + 0x0FFFu) {
                unsigned int w3 = (a + w1[i] + 0x419Bu) & 0xFFFFu;
                make(&f, a, w1[i], 0x419Bu, w3);
                p2nd_verdict_compute(&f, &d);
                if (d.verdict != P2ND_VERDICT_HEALTHY)
                    continue;
                healthy++;
                b = (f.w[0] + f.w[1] + f.w[2]) & 0xFFFFu;
                if (b != f.w[3])
                    bad++;
                if (d.plan_mac[0] & 0x01u)
                    bad++;
            }
        }
        printf("  %d images came back HEALTHY, %d violated the rule\n",
               healthy, bad);
        check(healthy > 0, "the sweep produced HEALTHY answers at all");
        check(bad == 0, "no HEALTHY answer violates checksum or unicast");
    }

    printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
