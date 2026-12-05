/* sha256.c - FIPS 180-4 SHA-256. Build 0034.
 * Straightforward implementation; no library dependency, because the EE link
 * line carries no crypto library and the report only needs hashing, not
 * secrecy. Verified at runtime against the published test vectors.
 */
#include <string.h>
#include "sha256.h"

static const unsigned int sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(sha256_ctx *c, const unsigned char *p)
{
    unsigned int w[64];
    unsigned int i;
    unsigned int a, b, d, e, f, g, h, cc;
    unsigned int t1, t2;

    for (i = 0; i < 16; ++i) {
        w[i] = ((unsigned int)p[i * 4] << 24)
             | ((unsigned int)p[i * 4 + 1] << 16)
             | ((unsigned int)p[i * 4 + 2] << 8)
             | (unsigned int)p[i * 4 + 3];
    }
    for (i = 16; i < 64; ++i) {
        unsigned int s0 = ROTR32(w[i - 15], 7) ^ ROTR32(w[i - 15], 18)
                        ^ (w[i - 15] >> 3);
        unsigned int s1 = ROTR32(w[i - 2], 17) ^ ROTR32(w[i - 2], 19)
                        ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
    e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];

    for (i = 0; i < 64; ++i) {
        unsigned int s1 = ROTR32(e, 6) ^ ROTR32(e, 11) ^ ROTR32(e, 25);
        unsigned int ch = (e & f) ^ ((~e) & g);
        unsigned int s0 = ROTR32(a, 2) ^ ROTR32(a, 13) ^ ROTR32(a, 22);
        unsigned int maj = (a & b) ^ (a & cc) ^ (b & cc);

        t1 = h + s1 + ch + sha256_k[i] + w[i];
        t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }

    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

void sha256_init(sha256_ctx *c)
{
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u;
    c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu;
    c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    c->fill = 0;
    c->total = 0;
    memset(c->buf, 0, sizeof(c->buf));
}

void sha256_update(sha256_ctx *c, const void *data, unsigned int len)
{
    const unsigned char *p = (const unsigned char *)data;

    c->total += (unsigned long long)len;

    while (len > 0) {
        unsigned int space = 64u - c->fill;
        unsigned int take = (len < space) ? len : space;
        memcpy(c->buf + c->fill, p, take);
        c->fill += take;
        p += take;
        len -= take;
        if (c->fill == 64u) {
            sha256_block(c, c->buf);
            c->fill = 0;
        }
    }
}

void sha256_final(sha256_ctx *c, unsigned char out[32])
{
    unsigned long long bits = c->total * 8ull;
    unsigned int i;

    c->buf[c->fill++] = 0x80;

    if (c->fill > 56u) {
        while (c->fill < 64u)
            c->buf[c->fill++] = 0x00;
        sha256_block(c, c->buf);
        c->fill = 0;
    }
    while (c->fill < 56u)
        c->buf[c->fill++] = 0x00;

    for (i = 0; i < 8; ++i)
        c->buf[56 + i] = (unsigned char)(bits >> (56 - i * 8));

    sha256_block(c, c->buf);

    for (i = 0; i < 8; ++i) {
        out[i * 4 + 0] = (unsigned char)(c->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(c->h[i]);
    }
}

static int sha256_check(const char *text, unsigned int len, const char *expect)
{
    sha256_ctx c;
    unsigned char digest[32];
    char hex[65];
    unsigned int i;

    sha256_init(&c);
    sha256_update(&c, text, len);
    sha256_final(&c, digest);
    sha256_hex(digest, hex);

    for (i = 0; i < 64; ++i) {
        if (hex[i] != expect[i])
            return 0;
    }
    return 1;
}

int sha256_selftest(void)
{
    /* FIPS 180-4 / RFC 6234 published values. */
    static const char abc_expected[] =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    static const char empty_expected[] =
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

    if (!sha256_check("abc", 3, abc_expected))
        return 0;
    if (!sha256_check("", 0, empty_expected))
        return 0;
    return 1;
}

void sha256_hex(const unsigned char digest[32], char *hex)
{
    static const char digits[] = "0123456789abcdef";
    unsigned int i;

    for (i = 0; i < 32; ++i) {
        hex[i * 2] = digits[digest[i] >> 4];
        hex[i * 2 + 1] = digits[digest[i] & 0x0f];
    }
    hex[64] = '\0';
}
