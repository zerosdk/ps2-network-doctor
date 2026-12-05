/* sha256.h - compact FIPS 180-4 SHA-256 for the EE side.
 *
 * Needed by build 0034 so the EEPROM dump and the raw capture data can be
 * hashed inside the report. Self-tested against the published FIPS vectors at
 * runtime (see sha256_selftest), so a wrong hash can never be reported as
 * good without the report saying so.
 */
#ifndef P2ND_SHA256_H
#define P2ND_SHA256_H

typedef struct {
    unsigned int h[8];
    unsigned int fill;
    unsigned long long total;
    unsigned char buf[64];
} sha256_ctx;

void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, unsigned int len);
void sha256_final(sha256_ctx *c, unsigned char out[32]);

/* Returns 1 when the "abc" and "" vectors match. */
int sha256_selftest(void);

/* Writes 64 lowercase hex characters plus a terminator into hex[65]. */
void sha256_hex(const unsigned char digest[32], char *hex);

#endif /* P2ND_SHA256_H */
