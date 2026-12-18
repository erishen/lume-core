/* NOTE (lume-core): vendored third-party-style code, not lume source.
 * ChaCha20-Poly1305 per RFC 8439. Written fresh for lume-core (2026-12-18)
 * in the classic public-domain constructions of ChaCha20 (Bernstein) and
 * Poly1305 (Bernstein, 26-bit-limb / "donna" style); no upstream file was
 * copied. Public domain / CC0-style: no attribution required, no license
 * obligations. Pure portable C11: no AES-NI/CLMUL, no __uint128 (the 26-bit
 * limb arithmetic is endian-neutral and works on MSVC too), no OS or library
 * dependencies.
 *
 * Chosen over AES-GCM per docs/PII_AT_REST.md §3.3: pure C, no table-lookup
 * side channel, GHASH is easy to get wrong, and RFC 8439 §2.8 supplies
 * published test vectors so the implementation is verified, not home-grown.
 * Exists so the delegate_* task records (builtins_delegate.c) can be sealed
 * at rest without linking OpenSSL — the tree is deliberately dependency-free
 * (cf. src/compat/sha256). Keep this header intact when refreshing. */

#include <string.h>

#include "chacha20poly1305.h"

/* ── little-endian loads/stores ─────────────────────────────────────── */
static uint32_t load32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void store64_le(uint8_t *p, uint64_t v) {
    store32_le(p, (uint32_t)v);
    store32_le(p + 4, (uint32_t)(v >> 32));
}

/* ── ChaCha20 (RFC 8439 §2.4) ──────────────────────────────────────── */
static uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static void qr(uint32_t x[16], int a, int b, int c, int d) {
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 16);
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 12);
    x[a] += x[b]; x[d] = rotl32(x[d] ^ x[a], 8);
    x[c] += x[d]; x[b] = rotl32(x[b] ^ x[c], 7);
}

/* Serialize one 64-byte keystream block for (key, counter, nonce). */
static void chacha20_block(const uint8_t key[32], uint32_t counter,
                           const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t x[16];
    x[0] = 0x61707865; x[1] = 0x3320646e;
    x[2] = 0x79622d32; x[3] = 0x6b206574;
    x[4] = load32_le(key + 0);  x[5] = load32_le(key + 4);
    x[6] = load32_le(key + 8);  x[7] = load32_le(key + 12);
    x[8] = load32_le(key + 16); x[9] = load32_le(key + 20);
    x[10] = load32_le(key + 24); x[11] = load32_le(key + 28);
    x[12] = counter;
    x[13] = load32_le(nonce + 0); x[14] = load32_le(nonce + 4);
    x[15] = load32_le(nonce + 8);
    uint32_t w[16];
    memcpy(w, x, sizeof w);
    for (int i = 0; i < 10; i++) {
        qr(w, 0, 4, 8, 12);  qr(w, 1, 5, 9, 13);
        qr(w, 2, 6, 10, 14); qr(w, 3, 7, 11, 15);
        qr(w, 0, 5, 10, 15); qr(w, 1, 6, 11, 12);
        qr(w, 2, 7, 8, 13);  qr(w, 3, 4, 9, 14);
    }
    for (int i = 0; i < 16; i++) {
        uint32_t v = w[i] + x[i];
        store32_le(out + i * 4, v);
    }
}

void chacha20_xor(uint8_t *out, const uint8_t *in, size_t len,
                  const uint8_t key[32], const uint8_t nonce[12],
                  uint32_t counter) {
    uint8_t block[64];
    while (len > 0) {
        chacha20_block(key, counter++, nonce, block);
        size_t n = len < 64 ? len : 64;
        for (size_t i = 0; i < n; i++) out[i] = in[i] ^ block[i];
        out += n; in += n; len -= n;
    }
}

/* ── Poly1305 (RFC 8439 §2.5, 26-bit limbs) ────────────────────────── */
typedef struct {
    uint32_t r[5];      /* clamped multiplier, 26-bit limbs */
    uint32_t h[5];      /* accumulator, 26-bit limbs */
    uint32_t pad[4];    /* s, 32-bit words */
    uint8_t  buffer[16];
    size_t   leftover;
} poly1305_ctx;

/* r = key[0..15] clamped (RFC 8439 §2.5): clear the high 4 bits of every
 * 32-bit word and the low 2 bits of the middle three words' top bytes. */
static void poly1305_init(poly1305_ctx *c, const uint8_t key[32]) {
    c->h[0] = c->h[1] = c->h[2] = c->h[3] = c->h[4] = 0;
    c->leftover = 0;
    uint32_t k0 = load32_le(key + 0), k1 = load32_le(key + 4);
    uint32_t k2 = load32_le(key + 8), k3 = load32_le(key + 12);
    c->r[0] = k0 & 0x3ffffff;
    c->r[1] = (k0 >> 26 | k1 << 6) & 0x3ffff03;
    c->r[2] = (k1 >> 20 | k2 << 12) & 0x3ffc0ff;
    c->r[3] = (k2 >> 14 | k3 << 18) & 0x3f03fff;
    c->r[4] = (k3 >> 8) & 0x00fffff;
    c->pad[0] = load32_le(key + 16); c->pad[1] = load32_le(key + 20);
    c->pad[2] = load32_le(key + 24); c->pad[3] = load32_le(key + 28);
}

/* One block: h += m (with optional +2^128 bit); h = h*r mod (2^130-5). */
static void poly1305_block(poly1305_ctx *c, const uint8_t m[16], int add_2p128) {
    uint32_t r0 = c->r[0], r1 = c->r[1], r2 = c->r[2], r3 = c->r[3], r4 = c->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = c->h[0], h1 = c->h[1], h2 = c->h[2], h3 = c->h[3], h4 = c->h[4];

    uint32_t m0 = load32_le(m + 0), m1 = load32_le(m + 4);
    uint32_t m2 = load32_le(m + 8), m3 = load32_le(m + 12);
    h0 += (m0) & 0x3ffffff;
    h1 += ((m0 >> 26) | (m1 << 6)) & 0x3ffffff;
    h2 += ((m1 >> 20) | (m2 << 12)) & 0x3ffffff;
    h3 += ((m2 >> 14) | (m3 << 18)) & 0x3ffffff;
    h4 += (m3 >> 8) & 0xffffff;
    if (add_2p128) h4 += 1u << 24;

    /* h*r (mod 2^130-5), 26-bit limb schoolbook with 64-bit intermediates. */
    uint64_t d0 = (uint64_t)h0*r0 + (uint64_t)h1*s4 + (uint64_t)h2*s3 + (uint64_t)h3*s2 + (uint64_t)h4*s1;
    uint64_t d1 = (uint64_t)h0*r1 + (uint64_t)h1*r0 + (uint64_t)h2*s4 + (uint64_t)h3*s3 + (uint64_t)h4*s2;
    uint64_t d2 = (uint64_t)h0*r2 + (uint64_t)h1*r1 + (uint64_t)h2*r0 + (uint64_t)h3*s4 + (uint64_t)h4*s3;
    uint64_t d3 = (uint64_t)h0*r3 + (uint64_t)h1*r2 + (uint64_t)h2*r1 + (uint64_t)h3*r0 + (uint64_t)h4*s4;
    uint64_t d4 = (uint64_t)h0*r4 + (uint64_t)h1*r3 + (uint64_t)h2*r2 + (uint64_t)h3*r1 + (uint64_t)h4*r0;

    uint32_t cc;
    cc = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff; d1 += cc;
    cc = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff; d2 += cc;
    cc = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff; d3 += cc;
    cc = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff; d4 += cc;
    cc = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff; h0 += cc * 5;
    cc = h0 >> 26; h0 &= 0x3ffffff; h1 += cc;

    c->h[0] = h0; c->h[1] = h1; c->h[2] = h2; c->h[3] = h3; c->h[4] = h4;
}

static void poly1305_update(poly1305_ctx *c, const uint8_t *p, size_t len) {
    if (c->leftover) {
        size_t want = 16 - c->leftover;
        if (want > len) want = len;
        memcpy(c->buffer + c->leftover, p, want);
        c->leftover += want; p += want; len -= want;
        if (c->leftover == 16) {
            poly1305_block(c, c->buffer, 1);
            c->leftover = 0;
        }
    }
    while (len >= 16) {
        poly1305_block(c, p, 1);
        p += 16; len -= 16;
    }
    if (len) {
        memcpy(c->buffer, p, len);
        c->leftover = len;
    }
}

static void poly1305_finish(poly1305_ctx *c, uint8_t mac[16]) {
    if (c->leftover) {
        size_t i = c->leftover;
        c->buffer[i++] = 1;              /* implicit 2^(8*leftover) bit */
        while (i < 16) c->buffer[i++] = 0;
        poly1305_block(c, c->buffer, 0); /* 1-bit already in the buffer */
    }
    uint32_t h0 = c->h[0], h1 = c->h[1], h2 = c->h[2], h3 = c->h[3], h4 = c->h[4];

    /* fully carry h */
    uint32_t cc;
    cc = h1 >> 26; h1 &= 0x3ffffff; h2 += cc;
    cc = h2 >> 26; h2 &= 0x3ffffff; h3 += cc;
    cc = h3 >> 26; h3 &= 0x3ffffff; h4 += cc;
    cc = h4 >> 26; h4 &= 0x3ffffff; h0 += cc * 5;
    cc = h0 >> 26; h0 &= 0x3ffffff; h1 += cc;

    /* g = h + 5 - 2^130 (i.e. h - (2^130-5)); select g if no borrow (h >= p). */
    uint32_t g0 = h0 + 5; cc = g0 >> 26; g0 &= 0x3ffffff;
    uint32_t g1 = h1 + cc; cc = g1 >> 26; g1 &= 0x3ffffff;
    uint32_t g2 = h2 + cc; cc = g2 >> 26; g2 &= 0x3ffffff;
    uint32_t g3 = h3 + cc; cc = g3 >> 26; g3 &= 0x3ffffff;
    uint32_t g4 = h4 + cc - (1u << 26);
    uint32_t mask = (g4 >> 31) - 1;      /* borrow → 0 (use h); else ~0 (use g) */
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2; h3 = (h3 & mask) | g3;
    h4 = (h4 & mask) | g4;

    /* serialize h (130 bits → 128), then add s mod 2^128 */
    uint32_t t0 = h0 | (h1 << 26);
    uint32_t t1 = (h1 >> 6) | (h2 << 20);
    uint32_t t2 = (h2 >> 12) | (h3 << 14);
    uint32_t t3 = (h3 >> 18) | (h4 << 8);
    uint64_t carry = (uint64_t)t0 + c->pad[0]; store32_le(mac + 0, (uint32_t)carry);
    carry = (uint64_t)t1 + c->pad[1] + (carry >> 32); store32_le(mac + 4, (uint32_t)carry);
    carry = (uint64_t)t2 + c->pad[2] + (carry >> 32); store32_le(mac + 8, (uint32_t)carry);
    carry = (uint64_t)t3 + c->pad[3] + (carry >> 32); store32_le(mac + 12, (uint32_t)carry);
}

/* ── AEAD (RFC 8439 §2.8) ──────────────────────────────────────────── */
static void poly1305_key(const uint8_t key[32], const uint8_t nonce[12],
                         uint8_t otk[32]) {
    uint8_t block[64];
    chacha20_block(key, 0, nonce, block);
    memcpy(otk, block, 32);
}

static void poly1305_mac(const uint8_t otk[32], const uint8_t *aad, size_t aadlen,
                         const uint8_t *ct, size_t ctlen, uint8_t tag[16]) {
    poly1305_ctx pc;
    poly1305_init(&pc, otk);
    poly1305_update(&pc, aad, aadlen);
    if (aadlen % 16) { static const uint8_t z[16] = {0}; poly1305_update(&pc, z, 16 - (aadlen % 16)); }
    poly1305_update(&pc, ct, ctlen);
    if (ctlen % 16) { static const uint8_t z[16] = {0}; poly1305_update(&pc, z, 16 - (ctlen % 16)); }
    uint8_t lb[16];
    store64_le(lb + 0, aadlen); store64_le(lb + 8, ctlen);
    poly1305_update(&pc, lb, 16);
    poly1305_finish(&pc, tag);
}

int chacha20poly1305_seal(const uint8_t key[32], const uint8_t nonce[12],
                          const uint8_t *aad, size_t aadlen,
                          const uint8_t *plain, size_t plen,
                          uint8_t *ct, uint8_t tag[16]) {
    uint8_t otk[32];
    poly1305_key(key, nonce, otk);
    chacha20_xor(ct, plain, plen, key, nonce, 1);
    poly1305_mac(otk, aad, aadlen, ct, plen, tag);
    return 0;
}

int chacha20poly1305_open(const uint8_t key[32], const uint8_t nonce[12],
                          const uint8_t *aad, size_t aadlen,
                          const uint8_t *ct, size_t ctlen,
                          const uint8_t tag[16], uint8_t *plain) {
    uint8_t otk[32], expect[16];
    poly1305_key(key, nonce, otk);
    poly1305_mac(otk, aad, aadlen, ct, ctlen, expect);
    uint8_t diff = 0;
    for (int i = 0; i < 16; i++) diff |= (uint8_t)(expect[i] ^ tag[i]);
    if (diff != 0) return -1;           /* constant-time; do not decrypt */
    chacha20_xor(plain, ct, ctlen, key, nonce, 1);
    return 0;
}
