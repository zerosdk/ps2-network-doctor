/*
 * p2nd_facts.c - fills and renders the one snapshot the stages read.
 *
 * Everything here is derived from results Check already stored in EE RAM.
 * No IOP call, no hardware access, no file. That is the point: Inspect,
 * Diagnose and Fix cannot pull anything the report does not also have, and
 * they cannot pull a register dump they would never use.
 */

#include <tamtypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "probe_shm.h"
#include "eeprom_dump.h"
#include "ee_write.h"
#include "smap_diag.h"
#include "p2nd_build_info.h"
#include "sha256.h"
#include "p2nd_facts.h"
#include "ui.h"

/* The evidence lives in main.c. Only these are read here. */
extern const p2nd_eeprom_dump_result_t *p2nd_facts_dump(void);
extern const p2nd_ee_write_result_t    *p2nd_facts_eew(void);
extern const p2nd_smap_shm_t           *p2nd_facts_smap(void);
extern const p2nd_ata_shm_t            *p2nd_facts_ata(void);
extern const p2nd_probe_shm_t          *p2nd_facts_probe(void);
extern int                              p2nd_facts_smap_valid(void);

p2nd_facts_t p2nd_facts;

unsigned int p2nd_facts_append(char *buf, unsigned int cap, unsigned int len);

static void build_mac(const unsigned int w[4], unsigned char mac[6])
{
    /* Little-endian word serialization, low byte first: this is the order
       that turns 0400 711F 419B into 00:04:1F:71:9B:41. */
    mac[0] = (unsigned char)(w[0] & 0xFFu);
    mac[1] = (unsigned char)((w[0] >> 8) & 0xFFu);
    mac[2] = (unsigned char)(w[1] & 0xFFu);
    mac[3] = (unsigned char)((w[1] >> 8) & 0xFFu);
    mac[4] = (unsigned char)(w[2] & 0xFFu);
    mac[5] = (unsigned char)((w[2] >> 8) & 0xFFu);
}

void p2nd_facts_fill(void)
{
    const p2nd_eeprom_dump_result_t *d = p2nd_facts_dump();
    const p2nd_ee_write_result_t *e = p2nd_facts_eew();
    const p2nd_smap_shm_t *s = p2nd_facts_smap();
    const p2nd_ata_shm_t *a = p2nd_facts_ata();
    const p2nd_probe_shm_t *p = p2nd_facts_probe();
    unsigned int i;

    memset(&p2nd_facts, 0, sizeof(p2nd_facts));
    p2nd_facts.magic = P2ND_FACTS_MAGIC;
    p2nd_facts.build_id = (unsigned int)strtoul(P2ND_BUILD_ID, NULL, 10);
    snprintf(p2nd_facts.timestamp, sizeof(p2nd_facts.timestamp), "%s",
             P2ND_BUILD_TIMESTAMP);

    p2nd_facts.adapter_present = (p->dev9_present && p->spd_ok && p->smap_ok) ? 1u : 0u;

    /* Stored words: the independent dump is the authority when it ran,
       because it reads the chip three separate times. */
    if (d->p3_pass_count > 0) {
        for (i = 0; i < 4 && i < P2ND_EEPROM_MAX_WORDS; ++i)
            p2nd_facts.w[i] = d->p3_word[0][i] & 0xFFFFu;
    } else if (e->magic == P2ND_EEW_MAGIC) {
        p2nd_facts.w[0] = e->w0_final & 0xFFFFu;
        p2nd_facts.w[1] = e->w1_after & 0xFFFFu;
        p2nd_facts.w[2] = e->w2_after & 0xFFFFu;
        p2nd_facts.w[3] = e->w3_after & 0xFFFFu;
    } else {
        /* Neither source ran. Record "not read" rather than four zeroes: a
           zeroed word 0 with zeroed neighbours would satisfy the checksum
           arithmetic (0+0+0 == 0) and render as MATCH on nothing at all. */
        for (i = 0; i < 4; ++i)
            p2nd_facts.w[i] = 0xFFFFFFFFu;
    }

    p2nd_facts.w0_derived = (p2nd_facts.w[3] - p2nd_facts.w[1] - p2nd_facts.w[2]) & 0xFFFFu;
    p2nd_facts.checksum_ok =
        (((p2nd_facts.w[0] + p2nd_facts.w[1] + p2nd_facts.w[2]) & 0xFFFFu)
         == p2nd_facts.w[3]) ? 1u : 0u;
    build_mac(p2nd_facts.w, p2nd_facts.mac);

    /* Read confidence. Passes store words in their own order (pass 0 asc,
       pass 1 desc), so a word must be compared through its ADDRESS, never
       through its slot index. Comparing by index is how the first version of
       this block claimed word 0 disagreed while the module's own gate said the
       three passes agreed - both could not be right. */
    p2nd_facts.p3_pass_count = d->p3_pass_count;
    p2nd_facts.p3_agree = 1u;
    p2nd_facts.p3_first_diff_word = 0xFFFFFFFFu;
    {
        u32 by_addr[P2ND_EEPROM_MAX_WORDS];
        unsigned int k, pass, answered = 0;
        unsigned char image[128];
        sha256_ctx ctx;
        u32 word;

        for (k = 0; k < P2ND_EEPROM_MAX_WORDS; ++k)
            by_addr[k] = 0xFFFFFFFFu;

        if (d->p3_pass_count > 0) {
            for (k = 0; k < P2ND_EEPROM_MAX_WORDS; ++k) {
                u32 addr = d->p3_address[0][k] & 0xFFu;
                if (addr < P2ND_EEPROM_MAX_WORDS) {
                    by_addr[addr] = d->p3_word[0][k] & 0xFFFFu;
                    answered++;
                }
            }
        }
        /* A page that carries no addresses is read as already address-ordered. */
        if (answered == 0) {
            for (k = 0; k < P2ND_EEPROM_MAX_WORDS; ++k)
                by_addr[k] = d->p3_word[0][k] & 0xFFFFu;
        }

        if (d->p3_pass_count < 2) {
            p2nd_facts.p3_agree = 0u;
        } else {
            for (pass = 1; pass < d->p3_pass_count; ++pass) {
                for (k = 0; k < P2ND_EEPROM_MAX_WORDS; ++k) {
                    u32 addr = d->p3_address[pass][k] & 0xFFu;
                    u32 got, want;
                    if (addr >= P2ND_EEPROM_MAX_WORDS)
                        continue;
                    want = by_addr[addr];
                    if (want == 0xFFFFFFFFu)
                        continue;   /* address not covered by pass 0 */
                    got = d->p3_word[pass][k] & 0xFFFFu;
                    if (got != want) {
                        p2nd_facts.p3_agree = 0u;
                        if (p2nd_facts.p3_first_diff_word == 0xFFFFFFFFu ||
                            addr < p2nd_facts.p3_first_diff_word)
                            p2nd_facts.p3_first_diff_word = addr;
                    }
                }
            }
        }

        /* Image is the address-ordered read - exactly what the .BIN holds -
           so the summary hash and the exported file agree by construction. */
        p2nd_facts.image_nonblank = 0u;
        for (k = 0; k < P2ND_EEPROM_MAX_WORDS; ++k) {
            word = by_addr[k] & 0xFFFFu;
            if (word != 0xFFFFu && word != 0x0000u)
                p2nd_facts.image_nonblank = 1u;
            image[k * 2 + 0] = (unsigned char)(word & 0xFFu);
            image[k * 2 + 1] = (unsigned char)((word >> 8) & 0xFFu);
        }
        sha256_init(&ctx);
        sha256_update(&ctx, image, sizeof(image));
        sha256_final(&ctx, p2nd_facts.image_sha256);
    }
    p2nd_facts.dump_validated = d->validated ? 1u : 0u;

    /* What this artifact can do, and what it actually did.
     *
     * These are two different facts and must not be read off the same page.
     * Capability is a property of the BUILD (P2ND_REPAIR_BUILD); the ee_write
     * result page is only produced when Fix actually runs the module. Since
     * Phase 7 Check never loads that module, so its page is empty here: reading
     * capability from it reported every repair build as CLOSED.
     *
     * Counters and the word-0 action therefore come from the page only when the
     * page is present. Without it, "no neighbours evaluation" (2) is recorded
     * rather than 0, which would render as CHANGED and invent a fault. */
    p2nd_facts.write_capable = (P2ND_REPAIR_BUILD != 0) ? 1u : 0u;
    if (e->magic == P2ND_EEW_MAGIC) {
        p2nd_facts.gate_reason = e->gate_reason;
        p2nd_facts.w0_action = e->w0_action;
        p2nd_facts.writes = e->write_cycles;
        p2nd_facts.ewen = e->ewen_sent;
        p2nd_facts.ewds = e->ewds_sent;
        p2nd_facts.neighbours_ok = e->neighbours_ok;
    } else {
        p2nd_facts.gate_reason = 0u;
        p2nd_facts.w0_action = P2ND_FACT_W0_NONE;
        p2nd_facts.writes = 0u;
        p2nd_facts.ewen = 0u;
        p2nd_facts.ewds = 0u;
        p2nd_facts.neighbours_ok = 2u;   /* not evaluated */
    }

    /* What the stock driver made of it */
    if (p2nd_facts_smap_valid()) {
        p2nd_facts.smap_init_rc = s->init_rc;
        memcpy(p2nd_facts.smap_mac, s->mac, 6);
        p2nd_facts.link_up = s->link_up_seen ? 1u : 0u;
        p2nd_facts.link_mode = s->link_mode;

        /* The tally counts every dropped frame, so it does not depend on the
           four-entry capture sample. The table is the fallback for a page that
           predates the tally. */
        if (s->arp_reply_count > 0u) {
            p2nd_facts.arp_confirmed = 1u;
            p2nd_facts.arp_replies = s->arp_reply_count;
            memcpy(p2nd_facts.arp_peer_mac, s->arp_reply_sha, 6);
            memcpy(p2nd_facts.arp_peer_ip, s->arp_reply_spa, 4);
        } else {
            for (i = 0; i < s->capture_count && i < P2ND_CAPTURE_MAX; ++i) {
                const p2nd_capture_t *c = &s->capture[i];
                if (c->arp_oper != 2u)
                    continue;
                if (memcmp(c->arp_tha, p2nd_facts.smap_mac, 6) != 0)
                    continue;
                p2nd_facts.arp_confirmed = 1u;
                p2nd_facts.arp_replies = 1u;
                memcpy(p2nd_facts.arp_peer_mac, c->arp_sha, 6);
                memcpy(p2nd_facts.arp_peer_ip, c->arp_spa, 4);
                break;
            }
        }
    } else {
        p2nd_facts.smap_init_rc = -1;
    }

    p2nd_facts.hdd_present = a->exists ? 1u : 0u;
    p2nd_facts.hdd_sectors = a->total_sectors;
    p2nd_facts.hdd_formatted = a->has_packet ? 1u : 0u;
}

unsigned int p2nd_facts_append(char *buf, unsigned int cap, unsigned int len)
{
    const p2nd_facts_t *f = &p2nd_facts;
    char img_hex[65];
    char firstdiff[16];
    const char *neigh_text;
    const char *w0_action_text;
    char arp_text[80];

    if (len >= cap)
        return len;

    sha256_hex(f->image_sha256, img_hex);
    if (f->p3_first_diff_word == 0xFFFFFFFFu)
        snprintf(firstdiff, sizeof(firstdiff), "none");
    else
        snprintf(firstdiff, sizeof(firstdiff), "word %u",
                 f->p3_first_diff_word);

    switch (f->neighbours_ok) {
    case 0:  neigh_text = "CHANGED (words 1..3 differ)"; break;
    case 1:  neigh_text = "UNCHANGED (words 1..3)"; break;
    case 3:  neigh_text = "NOT READ (re-read failed)"; break;
    default: neigh_text = "not evaluated"; break;
    }

    /* The build property and what the module actually did are two different
       facts. Printing them on one line read as one fact: a run that found word
       0 already correct (action=2) looked as though a write had been gated. */
    switch (f->w0_action) {
    case 1:  w0_action_text = "WRITTEN and read back"; break;
    case 2:  w0_action_text = "ALREADY CORRECT, nothing written"; break;
    case 3:  w0_action_text = "WROTE BUT READBACK FAILED"; break;
    case 4:  w0_action_text = "REFUSED before writing"; break;
    default: w0_action_text = "not attempted (Check is read-only)"; break;
    }

    if (f->arp_confirmed) {
        snprintf(arp_text, sizeof(arp_text),
                 "CONFIRMED x%u, %u.%u.%u.%u at %02X:%02X:%02X:%02X:%02X:%02X",
                 f->arp_replies,
                 f->arp_peer_ip[0], f->arp_peer_ip[1],
                 f->arp_peer_ip[2], f->arp_peer_ip[3],
                 f->arp_peer_mac[0], f->arp_peer_mac[1], f->arp_peer_mac[2],
                 f->arp_peer_mac[3], f->arp_peer_mac[4], f->arp_peer_mac[5]);
    } else {
        snprintf(arp_text, sizeof(arp_text), "no reply seen");
    }

    len += (unsigned int)snprintf(buf + len, cap - len,
        "\r\nRUN SUMMARY (what Inspect, Diagnose, Fix may read)\r\n"
        "snapshot      : %s build %04u\r\n"
        "adapter       : %s\r\n"
        "words         : w0=%04X w1=%04X w2=%04X w3=%04X\r\n"
        "word 0 needed : %04X (w3 - w1 - w2)\r\n"
        "checksum      : %s (w0+w1+w2=%04X vs w3=%04X)\r\n"
        "CHECKSUM GATE : %s\r\n"
        "station addr  : %02X:%02X:%02X:%02X:%02X:%02X\r\n"
        "read passes   : %u/3, agree=%s, first difference=%s\r\n"
        "dump gate     : %s, image %s\r\n"
        "image sha256  :\r\n"
        "  %s\r\n"
        "write path    : %s (this build)\r\n"
        "word 0 action : %s\r\n"
        "writes        : %u cycles, ewen=%u ewds=%u\r\n"
        "neighbours    : %s\r\n"
        "smap          : rc=%d mac=%02X:%02X:%02X:%02X:%02X:%02X link=%s\r\n"
        "arp           : %s\r\n"
        "hdd           : %s, %u sectors, formatted=%s\r\n",
        f->timestamp, f->build_id,
        f->adapter_present ? "PRESENT" : "NOT SEEN",
        f->w[0], f->w[1], f->w[2], f->w[3],
        f->w0_derived,
        f->checksum_ok ? "MATCH" : "MISMATCH",
        (f->w[0] + f->w[1] + f->w[2]) & 0xFFFFu, f->w[3],
        f->checksum_ok ? "PASSED (w0+w1+w2 = w3)"
                       : "FAILED (w0+w1+w2 != w3)",
        f->mac[0], f->mac[1], f->mac[2], f->mac[3], f->mac[4], f->mac[5],
        f->p3_pass_count,
        f->p3_agree ? "YES" : "NO",
        firstdiff,
        f->dump_validated ? "VALIDATED" : "NOT VALIDATED",
        f->image_nonblank ? "not blank" : "blank (all FFFF or all 0000)",
        img_hex,
        f->write_capable ? "OPEN" : "CLOSED",
        w0_action_text,
        f->writes, f->ewen, f->ewds,
        neigh_text,
        f->smap_init_rc,
        f->smap_mac[0], f->smap_mac[1], f->smap_mac[2],
        f->smap_mac[3], f->smap_mac[4], f->smap_mac[5],
        f->link_up ? "UP" : "DOWN",
        arp_text,        f->hdd_present ? "PRESENT" : "NOT SEEN",
        f->hdd_sectors,
        f->hdd_formatted ? "YES" : "NO");

    return len;
}

void p2nd_facts_show(void)
{
    char buf[2048];
    char *line;
    char *next;

    if (p2nd_facts.magic != P2ND_FACTS_MAGIC) {
        ui_term_printf("  no snapshot: Check has not completed");
        return;
    }

    p2nd_facts_append(buf, sizeof(buf), 0);
    line = buf;
    while (line != NULL && *line != '\0') {
        next = strchr(line, '\n');
        if (next != NULL) {
            *next = '\0';
            ++next;
        }
        if ((unsigned char)line[0] == '\r')
            ++line;
        if (*line != '\0')
            ui_term_printf("  %s", line);
        line = next;
    }
}
