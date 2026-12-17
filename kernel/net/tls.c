#include <net/tls.h>
#include <net/tcp.h>
#include <net/net.h>
#include <kernel/kheap.h>
#include <arch/i386/timer.h>
#include <drivers/serial.h>
#include <libc/stdio.h>
#include <libc/string.h>

// ============================================================
// migOS Bare-Metal TLS 1.2 (RFC 5246 + RFC 7748 + RFC 5288 + RFC 7905)
// Criptografia 100% em C freestanding sem dependencias externas:
//   - SHA-256 / HMAC-SHA256 / TLS 1.2 PRF-SHA256
//   - X25519 (Curve25519 ECDHE)
//   - AES-128-GCM (0xC02F, 0xC02B)
//   - ChaCha20-Poly1305 (0xCCA8, 0xCCA9)
//   - SNI + Extended Master Secret + Extrator X.509 ASN.1 DER
// ============================================================

#define TLS_REC_CCS        20
#define TLS_REC_ALERT      21
#define TLS_REC_HANDSHAKE  22
#define TLS_REC_APPDATA    23

#define TLS_HS_CLIENT_HELLO     1
#define TLS_HS_SERVER_HELLO     2
#define TLS_HS_NEW_TICKET       4
#define TLS_HS_CERTIFICATE      11
#define TLS_HS_SERVER_KEY_EXCH  12
#define TLS_HS_CERT_REQUEST     13
#define TLS_HS_SERVER_DONE      14
#define TLS_HS_CLIENT_KEY_EXCH  16
#define TLS_HS_FINISHED         20

#define CS_ECDHE_ECDSA_AES128_GCM 0xC02B
#define CS_ECDHE_RSA_AES128_GCM   0xC02F
#define CS_ECDHE_RSA_CHACHA20     0xCCA8
#define CS_ECDHE_ECDSA_CHACHA20   0xCCA9

static inline uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static inline uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static inline uint16_t rd_be16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static inline uint32_t rd_be24(const uint8_t* p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}
static inline uint32_t rd_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline uint32_t rd_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void wr_be16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFF);
}
static inline void wr_be24(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)((v >> 16) & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)(v & 0xFF);
}
static inline void wr_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)(v & 0xFF);
}
static inline void wr_be64(uint8_t* p, uint64_t v) {
    wr_be32(p, (uint32_t)(v >> 32));
    wr_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFU));
}
static inline void wr_le32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static inline void wr_le64(uint8_t* p, uint64_t v) {
    wr_le32(p, (uint32_t)(v & 0xFFFFFFFFU));
    wr_le32(p + 4, (uint32_t)(v >> 32));
}

// ============================================================
// 1. SHA-256 (FIPS 180-4) & HMAC-SHA256 & TLS 1.2 PRF
// ============================================================

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    uint32_t buflen;
} sha256_ctx_t;

static const uint32_t SHA256_K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

static void sha256_transform(sha256_ctx_t* ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = rd_be32(block + i * 4);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1  = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch  = (e & f) ^ ((~e) & g);
        uint32_t t1  = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0  = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2  = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(sha256_ctx_t* ctx) {
    ctx->state[0] = 0x6a09e667; ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372; ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f; ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab; ctx->state[7] = 0x5be0cd19;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void sha256_update(sha256_ctx_t* ctx, const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    while (len > 0) {
        size_t take = 64 - ctx->buflen;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buflen, p, take);
        ctx->buflen += (uint32_t)take;
        p += take;
        len -= take;
        if (ctx->buflen == 64) {
            sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512;
            ctx->buflen = 0;
        }
    }
}

static void sha256_final(sha256_ctx_t* ctx, uint8_t out[32]) {
    uint64_t total_bits = ctx->bitlen + (uint64_t)ctx->buflen * 8;
    ctx->buf[ctx->buflen++] = 0x80;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) ctx->buf[ctx->buflen++] = 0;
        sha256_transform(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) ctx->buf[ctx->buflen++] = 0;
    wr_be64(ctx->buf + 56, total_bits);
    sha256_transform(ctx, ctx->buf);
    for (int i = 0; i < 8; i++) wr_be32(out + i * 4, ctx->state[i]);
}

static void sha256_digest_copy(const sha256_ctx_t* ctx, uint8_t out[32]) {
    sha256_ctx_t tmp = *ctx;
    sha256_final(&tmp, out);
}

static void hmac_sha256(const uint8_t* key, size_t klen,
                        const uint8_t* d1, size_t l1,
                        const uint8_t* d2, size_t l2,
                        uint8_t out[32]) {
    uint8_t kblk[64];
    memset(kblk, 0, sizeof(kblk));
    if (klen > 64) {
        sha256_ctx_t kh;
        sha256_init(&kh);
        sha256_update(&kh, key, klen);
        sha256_final(&kh, kblk);
    } else {
        memcpy(kblk, key, klen);
    }

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = kblk[i] ^ 0x36;
        opad[i] = kblk[i] ^ 0x5C;
    }

    sha256_ctx_t inner;
    sha256_init(&inner);
    sha256_update(&inner, ipad, 64);
    if (d1 && l1) sha256_update(&inner, d1, l1);
    if (d2 && l2) sha256_update(&inner, d2, l2);
    uint8_t ihash[32];
    sha256_final(&inner, ihash);

    sha256_ctx_t outer;
    sha256_init(&outer);
    sha256_update(&outer, opad, 64);
    sha256_update(&outer, ihash, 32);
    sha256_final(&outer, out);
}

static void tls_prf_sha256(const uint8_t* secret, size_t slen,
                           const char* label,
                           const uint8_t* seed, size_t seed_len,
                           uint8_t* out, size_t out_len) {
    size_t llen = strlen(label);
    uint8_t lseed[160];
    if (llen + seed_len > sizeof(lseed)) return;
    memcpy(lseed, label, llen);
    memcpy(lseed + llen, seed, seed_len);
    size_t lslen = llen + seed_len;

    uint8_t A[32];
    hmac_sha256(secret, slen, lseed, lslen, NULL, 0, A);

    size_t pos = 0;
    while (pos < out_len) {
        uint8_t blk[32];
        hmac_sha256(secret, slen, A, 32, lseed, lslen, blk);
        size_t take = out_len - pos;
        if (take > 32) take = 32;
        memcpy(out + pos, blk, take);
        pos += take;
        hmac_sha256(secret, slen, A, 32, NULL, 0, A);
    }
}

// CSPRNG baseado em RDTSC + PIT + SHA-256
static uint32_t g_tls_rng_ctr = 1;
static void tls_random_bytes(uint8_t* out, size_t len) {
    uint8_t pool[32];
    size_t pos = 0;
    const net_state_t* ns = net_get_state();
    while (pos < len) {
        uint32_t lo = 0, hi = 0;
        __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
        uint32_t tk = timer_get_ticks();
        uint32_t ctr = g_tls_rng_ctr++;

        sha256_ctx_t h;
        sha256_init(&h);
        sha256_update(&h, &lo, 4);
        sha256_update(&h, &hi, 4);
        sha256_update(&h, &tk, 4);
        sha256_update(&h, &ctr, 4);
        if (ns) {
            sha256_update(&h, ns->mac, 6);
            sha256_update(&h, &ns->ip, 4);
        }
        sha256_final(&h, pool);

        size_t take = len - pos;
        if (take > 32) take = 32;
        memcpy(out + pos, pool, take);
        pos += take;
    }
}

// ============================================================
// 2. X25519 (Curve25519 ECDHE - RFC 7748 / TweetNaCl)
// ============================================================

typedef int64_t gf[16];

static void gf_set(gf o, int64_t v) {
    for (int i = 0; i < 16; i++) o[i] = 0;
    o[0] = v;
}

static void gf_car(gf o) {
    for (int i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

static void gf_sel(gf p, gf q, int b) {
    int64_t c = ~(int64_t)(b - 1);
    for (int i = 0; i < 16; i++) {
        int64_t t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void gf_unpack(gf o, const uint8_t n[32]) {
    for (int i = 0; i < 16; i++) {
        o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    }
    o[15] &= 0x7FFF;
}

static void gf_pack(uint8_t o[32], const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    gf_car(t); gf_car(t); gf_car(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xFFED;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xFFFF - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xFFFF;
        }
        m[15] = t[15] - 0x7FFF - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xFFFF;
        gf_sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i]     = (uint8_t)(t[i] & 0xFF);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void gf_add(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}
static void gf_sub(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}
static void gf_mul(gf o, const gf a, const gf b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    gf_car(o); gf_car(o);
}
static void gf_sq(gf o, const gf a) { gf_mul(o, a, a); }

static void gf_inv(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--) {
        gf_sq(c, c);
        if (a != 2 && a != 4) gf_mul(c, c, i);
    }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

static void x25519_scalarmult(uint8_t q[32], const uint8_t n[32], const uint8_t p[32]) {
    uint8_t z[32];
    memcpy(z, n, 32);
    z[0]  &= 248;
    z[31] = (uint8_t)((z[31] & 127) | 64);

    gf x, a, b, c, d, e, f, c121665;
    gf_unpack(x, p);
    gf_set(a, 1); gf_set(b, 0);
    gf_set(c, 0); gf_set(d, 1);
    for (int i = 0; i < 16; i++) b[i] = x[i];
    gf_set(c121665, 0);
    c121665[0] = 0xDB41; c121665[1] = 1;

    for (int i = 254; i >= 0; i--) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        gf_sel(a, b, r);
        gf_sel(c, d, r);
        gf_add(e, a, c);
        gf_sub(a, a, c);
        gf_add(c, b, d);
        gf_sub(b, b, d);
        gf_sq(d, e);
        gf_sq(f, a);
        gf_mul(a, c, a);
        gf_mul(c, b, e);
        gf_add(e, a, c);
        gf_sub(a, a, c);
        gf_sq(b, a);
        gf_sub(c, d, f);
        gf_mul(a, c, c121665);
        gf_add(a, a, d);
        gf_mul(c, c, a);
        gf_mul(a, d, f);
        gf_mul(d, b, x);
        gf_sq(b, e);
        gf_sel(a, b, r);
        gf_sel(c, d, r);
    }

    gf_inv(c, c);
    gf_mul(a, a, c);
    gf_pack(q, a);
}

// ============================================================
// 3. AES-128 + GCM (NIST SP 800-38D / RFC 5288)
// ============================================================

static const uint8_t AES_SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static inline uint8_t xtime(uint8_t x) {
    return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0));
}

static void aes128_expand_key(const uint8_t key[16], uint8_t rk[176]) {
    static const uint8_t rcon[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1B,0x36};
    memcpy(rk, key, 16);
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4] = { rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1] };
        if ((i % 16) == 0) {
            uint8_t tmp = t[0];
            t[0] = AES_SBOX[t[1]] ^ rcon[(i / 16) - 1];
            t[1] = AES_SBOX[t[2]];
            t[2] = AES_SBOX[t[3]];
            t[3] = AES_SBOX[tmp];
        }
        for (int j = 0; j < 4; j++) rk[i + j] = rk[i - 16 + j] ^ t[j];
    }
}

static void aes128_encrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];

    for (int round = 1; round <= 10; round++) {
        // SubBytes + ShiftRows
        uint8_t t[16];
        t[0]  = AES_SBOX[s[0]];  t[1]  = AES_SBOX[s[5]];  t[2]  = AES_SBOX[s[10]]; t[3]  = AES_SBOX[s[15]];
        t[4]  = AES_SBOX[s[4]];  t[5]  = AES_SBOX[s[9]];  t[6]  = AES_SBOX[s[14]]; t[7]  = AES_SBOX[s[3]];
        t[8]  = AES_SBOX[s[8]];  t[9]  = AES_SBOX[s[13]]; t[10] = AES_SBOX[s[2]];  t[11] = AES_SBOX[s[7]];
        t[12] = AES_SBOX[s[12]]; t[13] = AES_SBOX[s[1]];  t[14] = AES_SBOX[s[6]];  t[15] = AES_SBOX[s[11]];

        if (round < 10) {
            // MixColumns
            for (int c = 0; c < 4; c++) {
                uint8_t* col = t + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                uint8_t xr = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= xr ^ xtime(a0 ^ a1);
                col[1] ^= xr ^ xtime(a1 ^ a2);
                col[2] ^= xr ^ xtime(a2 ^ a3);
                col[3] ^= xr ^ xtime(a3 ^ a0);
            }
        }
        const uint8_t* r = rk + round * 16;
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ r[i];
    }
    memcpy(out, s, 16);
}

static void gcm_mult(uint8_t X[16], const uint8_t H[16]) {
    uint8_t Z[16], V[16];
    memset(Z, 0, 16);
    memcpy(V, H, 16);
    for (int i = 0; i < 128; i++) {
        if ((X[i >> 3] >> (7 - (i & 7))) & 1) {
            for (int k = 0; k < 16; k++) Z[k] ^= V[k];
        }
        int lsb = V[15] & 1;
        for (int k = 15; k > 0; k--) V[k] = (uint8_t)((V[k] >> 1) | (V[k - 1] << 7));
        V[0] >>= 1;
        if (lsb) V[0] ^= 0xE1;
    }
    memcpy(X, Z, 16);
}

static void gcm_ghash_blocks(uint8_t Y[16], const uint8_t H[16], const uint8_t* data, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        size_t take = len - pos;
        if (take > 16) take = 16;
        for (size_t i = 0; i < take; i++) Y[i] ^= data[pos + i];
        gcm_mult(Y, H);
        pos += take;
    }
}

static void aes128_gcm_crypt(const uint8_t key[16], const uint8_t nonce[12],
                             const uint8_t* aad, size_t aad_len,
                             const uint8_t* in, uint8_t* out, size_t len,
                             uint8_t tag[16], int encrypt) {
    uint8_t rk[176], H[16], zero[16], J0[16], ctr[16], ks[16], Y[16];
    memset(zero, 0, 16);
    aes128_expand_key(key, rk);
    aes128_encrypt_block(rk, zero, H);

    memcpy(J0, nonce, 12);
    J0[12] = 0; J0[13] = 0; J0[14] = 0; J0[15] = 1;
    memcpy(ctr, J0, 16);

    memset(Y, 0, 16);
    gcm_ghash_blocks(Y, H, aad, aad_len);

    if (!encrypt) {
        // No modo decrypt, GHASH roda sobre o ciphertext original (in)
        gcm_ghash_blocks(Y, H, in, len);
    }

    uint32_t cval = 1;
    size_t pos = 0;
    while (pos < len) {
        cval++;
        wr_be32(ctr + 12, cval);
        aes128_encrypt_block(rk, ctr, ks);
        size_t take = len - pos;
        if (take > 16) take = 16;
        for (size_t i = 0; i < take; i++) out[pos + i] = in[pos + i] ^ ks[i];
        pos += take;
    }

    if (encrypt) {
        gcm_ghash_blocks(Y, H, out, len);
    }

    uint8_t len_blk[16];
    wr_be64(len_blk, (uint64_t)aad_len * 8);
    wr_be64(len_blk + 8, (uint64_t)len * 8);
    gcm_ghash_blocks(Y, H, len_blk, 16);

    aes128_encrypt_block(rk, J0, ks);
    for (int i = 0; i < 16; i++) tag[i] = Y[i] ^ ks[i];
}

// ============================================================
// 4. ChaCha20-Poly1305 (RFC 8439 / RFC 7905)
// ============================================================

#define CHACHA_QR(a, b, c, d) \
    a += b; d ^= a; d = rotl32(d, 16); \
    c += d; b ^= c; b = rotl32(b, 12); \
    a += b; d ^= a; d = rotl32(d, 8);  \
    c += d; b ^= c; b = rotl32(b, 7);

static void chacha20_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t st[16] = {
        0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
        rd_le32(key + 0),  rd_le32(key + 4),  rd_le32(key + 8),  rd_le32(key + 12),
        rd_le32(key + 16), rd_le32(key + 20), rd_le32(key + 24), rd_le32(key + 28),
        counter, rd_le32(nonce + 0), rd_le32(nonce + 4), rd_le32(nonce + 8)
    };
    uint32_t x[16];
    memcpy(x, st, sizeof(st));
    for (int i = 0; i < 10; i++) {
        CHACHA_QR(x[0], x[4], x[8],  x[12]);
        CHACHA_QR(x[1], x[5], x[9],  x[13]);
        CHACHA_QR(x[2], x[6], x[10], x[14]);
        CHACHA_QR(x[3], x[7], x[11], x[15]);
        CHACHA_QR(x[0], x[5], x[10], x[15]);
        CHACHA_QR(x[1], x[6], x[11], x[12]);
        CHACHA_QR(x[2], x[7], x[8],  x[13]);
        CHACHA_QR(x[3], x[4], x[9],  x[14]);
    }
    for (int i = 0; i < 16; i++) wr_le32(out + i * 4, x[i] + st[i]);
}

static void chacha20_xor(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12],
                         const uint8_t* in, uint8_t* out, size_t len) {
    uint8_t ks[64];
    size_t pos = 0;
    while (pos < len) {
        chacha20_block(key, counter++, nonce, ks);
        size_t take = len - pos;
        if (take > 64) take = 64;
        for (size_t i = 0; i < take; i++) out[pos + i] = in[pos + i] ^ ks[i];
        pos += take;
    }
}

typedef struct {
    uint32_t r[5], h[5], pad[4];
    uint8_t  buf[16];
    size_t   leftover;
} poly1305_ctx_t;

static void poly1305_init(poly1305_ctx_t* st, const uint8_t key[32]) {
    st->r[0] = (rd_le32(key + 0)) & 0x3FFFFFFU;
    st->r[1] = (rd_le32(key + 3) >> 2) & 0x3FFFF03U;
    st->r[2] = (rd_le32(key + 6) >> 4) & 0x3FFC0FFU;
    st->r[3] = (rd_le32(key + 9) >> 6) & 0x3F03FFFU;
    st->r[4] = (rd_le32(key + 12) >> 8) & 0x00FFFFFU;
    st->h[0] = st->h[1] = st->h[2] = st->h[3] = st->h[4] = 0;
    st->pad[0] = rd_le32(key + 16);
    st->pad[1] = rd_le32(key + 20);
    st->pad[2] = rd_le32(key + 24);
    st->pad[3] = rd_le32(key + 28);
    st->leftover = 0;
}

static void poly1305_blocks(poly1305_ctx_t* st, const uint8_t* m, size_t bytes, int is_final) {
    uint32_t hibit = is_final ? 0 : (1U << 24);
    uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];

    while (bytes >= 16) {
        h0 += (rd_le32(m + 0)) & 0x3FFFFFFU;
        h1 += (rd_le32(m + 3) >> 2) & 0x3FFFFFFU;
        h2 += (rd_le32(m + 6) >> 4) & 0x3FFFFFFU;
        h3 += (rd_le32(m + 9) >> 6) & 0x3FFFFFFU;
        h4 += (rd_le32(m + 12) >> 8) | hibit;

        uint64_t d0 = (uint64_t)h0*r0 + (uint64_t)h1*s4 + (uint64_t)h2*s3 + (uint64_t)h3*s2 + (uint64_t)h4*s1;
        uint64_t d1 = (uint64_t)h0*r1 + (uint64_t)h1*r0 + (uint64_t)h2*s4 + (uint64_t)h3*s3 + (uint64_t)h4*s2;
        uint64_t d2 = (uint64_t)h0*r2 + (uint64_t)h1*r1 + (uint64_t)h2*r0 + (uint64_t)h3*s4 + (uint64_t)h4*s3;
        uint64_t d3 = (uint64_t)h0*r3 + (uint64_t)h1*r2 + (uint64_t)h2*r1 + (uint64_t)h3*r0 + (uint64_t)h4*s4;
        uint64_t d4 = (uint64_t)h0*r4 + (uint64_t)h1*r3 + (uint64_t)h2*r2 + (uint64_t)h3*r1 + (uint64_t)h4*r0;

        uint32_t c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3FFFFFFU;
        d1 += c; c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3FFFFFFU;
        d2 += c; c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3FFFFFFU;
        d3 += c; c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3FFFFFFU;
        d4 += c; c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3FFFFFFU;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3FFFFFFU; h1 += c;

        m += 16; bytes -= 16;
    }
    st->h[0] = h0; st->h[1] = h1; st->h[2] = h2; st->h[3] = h3; st->h[4] = h4;
}

static void poly1305_update(poly1305_ctx_t* st, const uint8_t* m, size_t bytes) {
    if (st->leftover) {
        size_t want = 16 - st->leftover;
        if (want > bytes) want = bytes;
        memcpy(st->buf + st->leftover, m, want);
        bytes -= want; m += want; st->leftover += want;
        if (st->leftover < 16) return;
        poly1305_blocks(st, st->buf, 16, 0);
        st->leftover = 0;
    }
    if (bytes >= 16) {
        size_t want = bytes & ~((size_t)15);
        poly1305_blocks(st, m, want, 0);
        m += want; bytes -= want;
    }
    if (bytes) {
        memcpy(st->buf, m, bytes);
        st->leftover = bytes;
    }
}

static void poly1305_finish(poly1305_ctx_t* st, uint8_t mac[16]) {
    if (st->leftover) {
        st->buf[st->leftover++] = 1;
        while (st->leftover < 16) st->buf[st->leftover++] = 0;
        poly1305_blocks(st, st->buf, 16, 1);
    }
    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
    uint32_t c = h1 >> 26; h1 &= 0x3FFFFFFU;
    h2 += c; c = h2 >> 26; h2 &= 0x3FFFFFFU;
    h3 += c; c = h3 >> 26; h3 &= 0x3FFFFFFU;
    h4 += c; c = h4 >> 26; h4 &= 0x3FFFFFFU;
    h0 += c * 5; c = h0 >> 26; h0 &= 0x3FFFFFFU;
    h1 += c;

    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3FFFFFFU;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3FFFFFFU;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3FFFFFFU;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3FFFFFFU;
    uint32_t g4 = h4 + c - (1U << 26);

    uint32_t mask = (g4 >> 31) - 1U;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;

    h0 = (h0) | (h1 << 26);
    h1 = (h1 >> 6)  | (h2 << 20);
    h2 = (h2 >> 12) | (h3 << 14);
    h3 = (h3 >> 18) | (h4 << 8);

    uint64_t f = (uint64_t)h0 + st->pad[0]; h0 = (uint32_t)f;
    f = (uint64_t)h1 + st->pad[1] + (f >> 32); h1 = (uint32_t)f;
    f = (uint64_t)h2 + st->pad[2] + (f >> 32); h2 = (uint32_t)f;
    f = (uint64_t)h3 + st->pad[3] + (f >> 32); h3 = (uint32_t)f;

    wr_le32(mac + 0, h0); wr_le32(mac + 4, h1);
    wr_le32(mac + 8, h2); wr_le32(mac + 12, h3);
}

static void chacha20_poly1305_crypt(const uint8_t key[32], const uint8_t nonce[12],
                                    const uint8_t* aad, size_t aad_len,
                                    const uint8_t* in, uint8_t* out, size_t len,
                                    uint8_t tag[16], int encrypt) {
    uint8_t otk[64];
    chacha20_block(key, 0, nonce, otk);

    const uint8_t* ct = in;
    if (encrypt) {
        chacha20_xor(key, 1, nonce, in, out, len);
        ct = out;
    }

    static const uint8_t zeros[16] = {0};
    poly1305_ctx_t pst;
    poly1305_init(&pst, otk);
    poly1305_update(&pst, aad, aad_len);
    if (aad_len & 15) poly1305_update(&pst, zeros, 16 - (aad_len & 15));
    poly1305_update(&pst, ct, len);
    if (len & 15) poly1305_update(&pst, zeros, 16 - (len & 15));
    uint8_t lens[16];
    wr_le64(lens, (uint64_t)aad_len);
    wr_le64(lens + 8, (uint64_t)len);
    poly1305_update(&pst, lens, 16);
    poly1305_finish(&pst, tag);

    if (!encrypt) {
        chacha20_xor(key, 1, nonce, in, out, len);
    }
}

// ============================================================
// 5. Extrator leve ASN.1 DER para Certificado X.509 (CN & Issuer)
// ============================================================

static void x509_extract_cn_fields(const uint8_t* der, size_t len,
                                   char* issuer_out, size_t isz,
                                   char* cn_out, size_t csz) {
    // OID 2.5.4.3 (CommonName) = 06 03 55 04 03
    // Em um X.509 v3, o primeiro CN e normalmente o Emissor (Issuer) e o segundo o Sujeito (Subject)
    int found = 0;
    for (size_t i = 0; i + 7 < len; i++) {
        if (der[i] == 0x06 && der[i + 1] == 0x03 &&
            der[i + 2] == 0x55 && der[i + 3] == 0x04 && der[i + 4] == 0x03) {
            uint8_t tag = der[i + 5];
            uint8_t slen = der[i + 6];
            if ((tag == 0x0C || tag == 0x13 || tag == 0x16) && i + 7 + slen <= len) {
                char* dst = (found == 0) ? issuer_out : cn_out;
                size_t dsz = (found == 0) ? isz : csz;
                size_t cp = slen;
                if (cp >= dsz) cp = dsz - 1;
                for (size_t k = 0; k < cp; k++) {
                    char c = (char)der[i + 7 + k];
                    dst[k] = (c >= 32 && c <= 126) ? c : '?';
                }
                dst[cp] = '\0';
                found++;
                if (found >= 2) break;
            }
        }
    }
    if (found == 1 && cn_out[0] == '\0') {
        strncpy(cn_out, issuer_out, csz - 1);
        cn_out[csz - 1] = '\0';
    }
}

// ============================================================
// 6. Camada de Registros TLS 1.2 (Envio/Recepcao Plain e AEAD)
// ============================================================

static int tls_send_plain_record(tls_conn_t* tls, uint8_t rtype, const uint8_t* data, uint16_t len, uint32_t timeout_ms) {
    uint8_t hdr[5];
    hdr[0] = rtype;
    hdr[1] = 0x03;
    hdr[2] = 0x03;
    wr_be16(hdr + 3, len);
    if (tcp_send(tls->sock, hdr, 5, timeout_ms) < 0) return -1;
    if (len > 0 && tcp_send(tls->sock, data, len, timeout_ms) < 0) return -2;
    return 0;
}

static int tls_send_aead_record(tls_conn_t* tls, uint8_t rtype, const uint8_t* plain, uint16_t plen, uint32_t timeout_ms) {
    size_t max_out = 5 + 8 + plen + 16;
    uint8_t* pkt = (uint8_t*)kmalloc(max_out);
    if (!pkt) return -1;

    uint8_t aad[13];
    wr_be64(aad, tls->client_seq);
    aad[8]  = rtype;
    aad[9]  = 0x03;
    aad[10] = 0x03;
    wr_be16(aad + 11, plen);

    uint16_t rec_len = 0;
    if (tls->is_chacha) {
        uint8_t nonce[12];
        memcpy(nonce, tls->client_write_iv, 12);
        uint8_t seqb[8];
        wr_be64(seqb, tls->client_seq);
        for (int i = 0; i < 8; i++) nonce[4 + i] ^= seqb[i];

        uint8_t tag[16];
        chacha20_poly1305_crypt(tls->client_write_key, nonce, aad, 13, plain, pkt + 5, plen, tag, 1);
        memcpy(pkt + 5 + plen, tag, 16);
        rec_len = (uint16_t)(plen + 16);
    } else {
        uint8_t nonce[12];
        memcpy(nonce, tls->client_write_iv, 4);
        wr_be64(nonce + 4, tls->client_seq);
        memcpy(pkt + 5, nonce + 4, 8); // Explicit nonce (RFC 5288)

        uint8_t tag[16];
        aes128_gcm_crypt(tls->client_write_key, nonce, aad, 13, plain, pkt + 5 + 8, plen, tag, 1);
        memcpy(pkt + 5 + 8 + plen, tag, 16);
        rec_len = (uint16_t)(8 + plen + 16);
    }

    pkt[0] = rtype;
    pkt[1] = 0x03;
    pkt[2] = 0x03;
    wr_be16(pkt + 3, rec_len);
    tls->client_seq++;

    int rc = tcp_send(tls->sock, pkt, (size_t)(5 + rec_len), timeout_ms);
    kfree(pkt);
    return (rc < 0) ? -2 : 0;
}

static int tls_read_raw_record(tls_conn_t* tls, uint8_t* out_type, uint8_t* buf, size_t buf_sz, uint16_t* out_len, uint32_t timeout_ms) {
    uint8_t hdr[5];
    int r = tcp_recv_exact(tls->sock, hdr, 5, timeout_ms);
    if (r <= 0) return (r == 0) ? 0 : -1;
    uint16_t rlen = rd_be16(hdr + 3);
    if (rlen > buf_sz) return -2;
    if (rlen > 0) {
        r = tcp_recv_exact(tls->sock, buf, rlen, timeout_ms);
        if (r <= 0) return -3;
    }
    *out_type = hdr[0];
    *out_len  = rlen;
    return 1;
}

static int tls_decrypt_record(tls_conn_t* tls, uint8_t rtype, const uint8_t* rec, uint16_t rlen,
                              uint8_t* plain_out, uint16_t* plen_out) {
    uint16_t min_len = tls->is_chacha ? 16 : 24;
    if (rlen < min_len) return -1;

    uint16_t plen = (uint16_t)(rlen - min_len);
    uint8_t aad[13];
    wr_be64(aad, tls->server_seq);
    aad[8]  = rtype;
    aad[9]  = 0x03;
    aad[10] = 0x03;
    wr_be16(aad + 11, plen);

    uint8_t calc_tag[16];
    const uint8_t* recv_tag = rec + (rlen - 16);

    if (tls->is_chacha) {
        uint8_t nonce[12];
        memcpy(nonce, tls->server_write_iv, 12);
        uint8_t seqb[8];
        wr_be64(seqb, tls->server_seq);
        for (int i = 0; i < 8; i++) nonce[4 + i] ^= seqb[i];
        chacha20_poly1305_crypt(tls->server_write_key, nonce, aad, 13, rec, plain_out, plen, calc_tag, 0);
    } else {
        uint8_t nonce[12];
        memcpy(nonce, tls->server_write_iv, 4);
        memcpy(nonce + 4, rec, 8);
        aes128_gcm_crypt(tls->server_write_key, nonce, aad, 13, rec + 8, plain_out, plen, calc_tag, 0);
    }

    uint8_t diff = 0;
    for (int i = 0; i < 16; i++) diff |= (uint8_t)(calc_tag[i] ^ recv_tag[i]);
    if (diff != 0) return -2; // Tag AEAD invalida!

    tls->server_seq++;
    *plen_out = plen;
    return 0;
}

// Leitor de stream de mensagens Handshake (lida com fragmentacao e agrupamento de registros)
typedef struct {
    uint8_t* buf;
    size_t   cap;
    size_t   len;
    size_t   pos;
} hs_stream_t;

static int hs_fill(tls_conn_t* tls, hs_stream_t* hs, uint8_t* rec_buf, size_t rec_cap, uint32_t timeout_ms) {
    if (hs->pos > 0) {
        size_t rem = hs->len - hs->pos;
        if (rem > 0) memmove(hs->buf, hs->buf + hs->pos, rem);
        hs->len = rem;
        hs->pos = 0;
    }
    while (1) {
        uint8_t rtype = 0;
        uint16_t rlen = 0;
        int rc = tls_read_raw_record(tls, &rtype, rec_buf, rec_cap, &rlen, timeout_ms);
        if (rc <= 0) return -1;
        if (rtype == TLS_REC_ALERT) {
            snprintf(tls->last_error, sizeof(tls->last_error), "TLS Alert (%u/%u)",
                     rlen >= 1 ? rec_buf[0] : 0, rlen >= 2 ? rec_buf[1] : 0);
            return -2;
        }
        if (rtype == TLS_REC_HANDSHAKE) {
            if (hs->len + rlen > hs->cap) return -3;
            memcpy(hs->buf + hs->len, rec_buf, rlen);
            hs->len += rlen;
            return 0;
        }
    }
}

static int hs_next_msg(tls_conn_t* tls, hs_stream_t* hs, uint8_t* rec_buf, size_t rec_cap,
                       uint8_t* out_type, const uint8_t** out_body, uint32_t* out_len,
                       sha256_ctx_t* transcript, uint32_t timeout_ms) {
    while ((hs->len - hs->pos) < 4) {
        if (hs_fill(tls, hs, rec_buf, rec_cap, timeout_ms) != 0) return -1;
    }
    uint8_t mtype = hs->buf[hs->pos];
    uint32_t mlen = rd_be24(hs->buf + hs->pos + 1);
    if (mlen + 4 > hs->cap) return -2;
    while ((hs->len - hs->pos) < (4 + mlen)) {
        if (hs_fill(tls, hs, rec_buf, rec_cap, timeout_ms) != 0) return -3;
    }

    const uint8_t* msg = hs->buf + hs->pos;
    if (transcript) {
        sha256_update(transcript, msg, 4 + mlen);
    }
    *out_type = mtype;
    *out_body = msg + 4;
    *out_len  = mlen;
    hs->pos += 4 + mlen;
    return 0;
}

// ============================================================
// 7. Handshake Completo TLS 1.2 (ClientHello -> Finished)
// ============================================================

int tls_connect(tls_conn_t* tls, uint32_t dst_ip, uint16_t dst_port, const char* hostname, uint32_t timeout_ms) {
    if (!tls || !hostname) return -1;
    memset(tls, 0, sizeof(tls_conn_t));
    tls->sock = -1;

    int sock = tcp_connect(dst_ip, dst_port, timeout_ms);
    if (sock < 0) {
        strcpy(tls->last_error, (sock == -10) ? "Bloqueado pelo Firewall migFW" : "Falha na conexao TCP");
        return sock;
    }
    tls->sock = sock;

    uint8_t* rec_buf = (uint8_t*)kmalloc(18432);
    uint8_t* hs_buf  = (uint8_t*)kmalloc(32768);
    if (!rec_buf || !hs_buf) {
        if (rec_buf) kfree(rec_buf);
        if (hs_buf)  kfree(hs_buf);
        tcp_close(sock);
        tls->sock = -1;
        strcpy(tls->last_error, "Sem memoria RAM para TLS");
        return -2;
    }

    sha256_ctx_t transcript;
    sha256_init(&transcript);

    // 1) Monta ClientHello com SNI, X25519 (0x001D), Extended Master Secret (0x0017) e Signature Algorithms
    uint8_t client_random[32];
    tls_random_bytes(client_random, 32);

    uint8_t ch[512];
    size_t p = 4; // Reserva cabecalho Handshake (4 bytes)
    ch[p++] = 0x03; ch[p++] = 0x03; // TLS 1.2
    memcpy(ch + p, client_random, 32); p += 32;
    ch[p++] = 0; // Session ID length = 0

    // Cipher Suites (4 suites modernas AEAD + SHA-256)
    wr_be16(ch + p, 8); p += 2;
    wr_be16(ch + p, CS_ECDHE_RSA_AES128_GCM);   p += 2;
    wr_be16(ch + p, CS_ECDHE_ECDSA_AES128_GCM); p += 2;
    wr_be16(ch + p, CS_ECDHE_RSA_CHACHA20);     p += 2;
    wr_be16(ch + p, CS_ECDHE_ECDSA_CHACHA20);   p += 2;

    // Compression methods: null
    ch[p++] = 1; ch[p++] = 0;

    // Extensoes
    size_t ext_len_pos = p;
    p += 2;

    // Ext 0x0000: SNI (Server Name Indication)
    size_t hlen = strlen(hostname);
    if (hlen > 0 && hlen < 200) {
        wr_be16(ch + p, 0x0000); p += 2;
        wr_be16(ch + p, (uint16_t)(hlen + 5)); p += 2;
        wr_be16(ch + p, (uint16_t)(hlen + 3)); p += 2;
        ch[p++] = 0; // host_name
        wr_be16(ch + p, (uint16_t)hlen); p += 2;
        memcpy(ch + p, hostname, hlen); p += hlen;
    }

    // Ext 0x000A: supported_groups -> x25519 (0x001D)
    wr_be16(ch + p, 0x000A); p += 2;
    wr_be16(ch + p, 4); p += 2;
    wr_be16(ch + p, 2); p += 2;
    wr_be16(ch + p, 0x001D); p += 2;

    // Ext 0x000B: ec_point_formats -> uncompressed (0)
    wr_be16(ch + p, 0x000B); p += 2;
    wr_be16(ch + p, 2); p += 2;
    ch[p++] = 1; ch[p++] = 0;

    // Ext 0x000D: signature_algorithms (RSA-PSS, RSA-PKCS1, ECDSA com SHA-256/384/512)
    static const uint16_t sigalgs[] = {
        0x0403, 0x0503, 0x0804, 0x0805, 0x0806, 0x0401, 0x0501, 0x0601
    };
    wr_be16(ch + p, 0x000D); p += 2;
    wr_be16(ch + p, (uint16_t)(2 + sizeof(sigalgs))); p += 2;
    wr_be16(ch + p, (uint16_t)(sizeof(sigalgs))); p += 2;
    for (size_t i = 0; i < sizeof(sigalgs) / 2; i++) {
        wr_be16(ch + p, sigalgs[i]); p += 2;
    }

    // Ext 0x0017: extended_master_secret (RFC 7627)
    wr_be16(ch + p, 0x0017); p += 2;
    wr_be16(ch + p, 0); p += 2;

    wr_be16(ch + ext_len_pos, (uint16_t)(p - ext_len_pos - 2));
    ch[0] = TLS_HS_CLIENT_HELLO;
    wr_be24(ch + 1, (uint32_t)(p - 4));

    sha256_update(&transcript, ch, p);
    if (tls_send_plain_record(tls, TLS_REC_HANDSHAKE, ch, (uint16_t)p, timeout_ms) != 0) {
        strcpy(tls->last_error, "Erro enviando ClientHello");
        goto fail;
    }

    // 2) Recebe ServerHello -> Certificate -> ServerKeyExchange -> ServerHelloDone
    hs_stream_t hs = { hs_buf, 32768, 0, 0 };
    uint8_t server_random[32];
    uint8_t server_pub[32];
    int got_sh = 0, got_ske = 0, got_done = 0;

    while (!got_done) {
        uint8_t mtype = 0;
        const uint8_t* mbody = NULL;
        uint32_t mlen = 0;
        if (hs_next_msg(tls, &hs, rec_buf, 18432, &mtype, &mbody, &mlen, &transcript, timeout_ms) != 0) {
            if (!tls->last_error[0]) strcpy(tls->last_error, "Timeout/Erro no handshake TLS");
            goto fail;
        }

        if (mtype == TLS_HS_SERVER_HELLO) {
            if (mlen < 38) { strcpy(tls->last_error, "ServerHello invalido"); goto fail; }
            memcpy(server_random, mbody + 2, 32);
            uint8_t sid_len = mbody[34];
            size_t off = 35 + sid_len;
            if (off + 3 > mlen) { strcpy(tls->last_error, "ServerHello truncado"); goto fail; }
            tls->cipher_suite = rd_be16(mbody + off);
            off += 3; // cipher(2) + compression(1)

            if (tls->cipher_suite == CS_ECDHE_RSA_AES128_GCM) {
                tls->is_chacha = 0; strcpy(tls->cipher_name, "ECDHE-RSA-AES128-GCM");
            } else if (tls->cipher_suite == CS_ECDHE_ECDSA_AES128_GCM) {
                tls->is_chacha = 0; strcpy(tls->cipher_name, "ECDHE-ECDSA-AES128-GCM");
            } else if (tls->cipher_suite == CS_ECDHE_RSA_CHACHA20) {
                tls->is_chacha = 1; strcpy(tls->cipher_name, "ECDHE-RSA-CHACHA20");
            } else if (tls->cipher_suite == CS_ECDHE_ECDSA_CHACHA20) {
                tls->is_chacha = 1; strcpy(tls->cipher_name, "ECDHE-ECDSA-CHACHA20");
            } else {
                snprintf(tls->last_error, sizeof(tls->last_error), "Cifra nao suportada 0x%04x", tls->cipher_suite);
                goto fail;
            }

            // Verifica se o servidor negociou Extended Master Secret (0x0017)
            if (off + 2 <= mlen) {
                uint16_t exts_len = rd_be16(mbody + off);
                off += 2;
                size_t end_ext = off + exts_len;
                if (end_ext > mlen) end_ext = mlen;
                while (off + 4 <= end_ext) {
                    uint16_t et = rd_be16(mbody + off);
                    uint16_t el = rd_be16(mbody + off + 2);
                    off += 4;
                    if (et == 0x0017) tls->use_ems = 1;
                    off += el;
                }
            }
            got_sh = 1;
        } else if (mtype == TLS_HS_CERTIFICATE && mlen >= 6) {
            uint32_t list_len = rd_be24(mbody);
            size_t off = 3;
            uint32_t count = 0;
            while (off + 3 <= mlen && off < 3 + list_len) {
                uint32_t clen = rd_be24(mbody + off);
                off += 3;
                if (off + clen > mlen) break;
                if (count == 0) {
                    x509_extract_cn_fields(mbody + off, clen,
                                           tls->cert_issuer, sizeof(tls->cert_issuer),
                                           tls->cert_cn, sizeof(tls->cert_cn));
                }
                off += clen;
                count++;
            }
            tls->cert_count = count;
        } else if (mtype == TLS_HS_SERVER_KEY_EXCH) {
            // curve_type(1)==3 (named_curve), named_curve(2)==0x001D (x25519), publen(1)==32, pub(32)
            if (mlen < 36 || mbody[0] != 3 || rd_be16(mbody + 1) != 0x001D || mbody[3] != 32) {
                strcpy(tls->last_error, "Curva ECDHE diferente de X25519");
                goto fail;
            }
            memcpy(server_pub, mbody + 4, 32);
            got_ske = 1;
        } else if (mtype == TLS_HS_SERVER_DONE) {
            got_done = 1;
        }
    }

    if (!got_sh || !got_ske) {
        strcpy(tls->last_error, "Handshake TLS incompleto");
        goto fail;
    }

    // 3) Gera par efemero X25519 e calcula Pre-Master Secret (ECDH)
    uint8_t client_priv[32], client_pub[32], pms[32];
    uint8_t basepoint[32];
    memset(basepoint, 0, 32);
    basepoint[0] = 9;

    tls_random_bytes(client_priv, 32);
    x25519_scalarmult(client_pub, client_priv, basepoint);
    x25519_scalarmult(pms, client_priv, server_pub);

    // 4) Envia ClientKeyExchange (32 bytes public key X25519)
    uint8_t cke[4 + 1 + 32];
    cke[0] = TLS_HS_CLIENT_KEY_EXCH;
    wr_be24(cke + 1, 33);
    cke[4] = 32;
    memcpy(cke + 5, client_pub, 32);
    sha256_update(&transcript, cke, sizeof(cke));

    if (tls_send_plain_record(tls, TLS_REC_HANDSHAKE, cke, (uint16_t)sizeof(cke), timeout_ms) != 0) {
        strcpy(tls->last_error, "Erro enviando ClientKeyExchange");
        goto fail;
    }

    // 5) Deriva Master Secret + Key Block (AES-128-GCM ou ChaCha20-Poly1305)
    uint8_t master_secret[48];
    if (tls->use_ems) {
        uint8_t sess_hash[32];
        sha256_digest_copy(&transcript, sess_hash);
        tls_prf_sha256(pms, 32, "extended master secret", sess_hash, 32, master_secret, 48);
    } else {
        uint8_t seed[64];
        memcpy(seed, client_random, 32);
        memcpy(seed + 32, server_random, 32);
        tls_prf_sha256(pms, 32, "master secret", seed, 64, master_secret, 48);
    }

    uint8_t kseed[64];
    memcpy(kseed, server_random, 32);
    memcpy(kseed + 32, client_random, 32);
    uint8_t key_block[96];
    size_t kb_len = tls->is_chacha ? 88 : 40;
    tls_prf_sha256(master_secret, 48, "key expansion", kseed, 64, key_block, kb_len);

    if (tls->is_chacha) {
        memcpy(tls->client_write_key, key_block + 0,  32);
        memcpy(tls->server_write_key, key_block + 32, 32);
        memcpy(tls->client_write_iv,  key_block + 64, 12);
        memcpy(tls->server_write_iv,  key_block + 76, 12);
    } else {
        memcpy(tls->client_write_key, key_block + 0,  16);
        memcpy(tls->server_write_key, key_block + 16, 16);
        memcpy(tls->client_write_iv,  key_block + 32, 4);
        memcpy(tls->server_write_iv,  key_block + 36, 4);
    }
    tls->client_seq = 0;
    tls->server_seq = 0;

    // 6) Envia ChangeCipherSpec + Client Finished (cifrado AEAD!)
    uint8_t ccs_byte = 1;
    if (tls_send_plain_record(tls, TLS_REC_CCS, &ccs_byte, 1, timeout_ms) != 0) {
        strcpy(tls->last_error, "Erro enviando ChangeCipherSpec");
        goto fail;
    }

    uint8_t thash[32];
    sha256_digest_copy(&transcript, thash);
    uint8_t cfin[16];
    cfin[0] = TLS_HS_FINISHED;
    wr_be24(cfin + 1, 12);
    tls_prf_sha256(master_secret, 48, "client finished", thash, 32, cfin + 4, 12);
    sha256_update(&transcript, cfin, 16);

    if (tls_send_aead_record(tls, TLS_REC_HANDSHAKE, cfin, 16, timeout_ms) != 0) {
        strcpy(tls->last_error, "Erro enviando Client Finished");
        goto fail;
    }

    // 7) Aguarda ChangeCipherSpec + Server Finished do servidor e valida verify_data!
    int got_ccs = 0, got_sfin = 0;
    while (!got_sfin) {
        uint8_t rtype = 0;
        uint16_t rlen = 0;
        int rc = tls_read_raw_record(tls, &rtype, rec_buf, 18432, &rlen, timeout_ms);
        if (rc <= 0) {
            strcpy(tls->last_error, "Timeout aguardando Server Finished");
            goto fail;
        }
        if (rtype == TLS_REC_ALERT) {
            snprintf(tls->last_error, sizeof(tls->last_error), "Server TLS Alert (%u/%u)",
                     rlen >= 1 ? rec_buf[0] : 0, rlen >= 2 ? rec_buf[1] : 0);
            goto fail;
        }
        if (rtype == TLS_REC_CCS) {
            got_ccs = 1;
        } else if (rtype == TLS_REC_HANDSHAKE && !got_ccs) {
            // NewSessionTicket (RFC 5077) pode chegar antes do ChangeCipherSpec -> entra no transcript!
            sha256_update(&transcript, rec_buf, rlen);
        } else if (rtype == TLS_REC_HANDSHAKE && got_ccs) {
            uint16_t plen = 0;
            if (tls_decrypt_record(tls, TLS_REC_HANDSHAKE, rec_buf, rlen, hs_buf, &plen) != 0) {
                strcpy(tls->last_error, "Falha AEAD no Server Finished");
                goto fail;
            }
            if (plen < 16 || hs_buf[0] != TLS_HS_FINISHED) {
                strcpy(tls->last_error, "Server Finished malformado");
                goto fail;
            }
            uint8_t shash[32], expect[12];
            sha256_digest_copy(&transcript, shash);
            tls_prf_sha256(master_secret, 48, "server finished", shash, 32, expect, 12);
            if (memcmp(expect, hs_buf + 4, 12) != 0) {
                strcpy(tls->last_error, "VerifyData do servidor invalido");
                goto fail;
            }
            got_sfin = 1;
        }
    }

    kfree(rec_buf);
    kfree(hs_buf);
    tls->app_buf = (uint8_t*)kmalloc(18432);
    if (!tls->app_buf) {
        strcpy(tls->last_error, "Sem memoria para app_buf TLS");
        tcp_close(tls->sock);
        tls->sock = -1;
        return -3;
    }
    tls->app_len = 0;
    tls->app_pos = 0;
    tls->active  = 1;
    return 0;

fail:
    kfree(rec_buf);
    kfree(hs_buf);
    tcp_close(tls->sock);
    tls->sock = -1;
    return -4;
}

int tls_send(tls_conn_t* tls, const void* data, size_t len, uint32_t timeout_ms) {
    if (!tls || !tls->active) return -1;
    const uint8_t* p = (const uint8_t*)data;
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 8192) chunk = 8192;
        if (tls_send_aead_record(tls, TLS_REC_APPDATA, p + sent, (uint16_t)chunk, timeout_ms) != 0) {
            return -2;
        }
        sent += chunk;
    }
    return (int)sent;
}

int tls_recv(tls_conn_t* tls, void* out, size_t max_len, uint32_t timeout_ms) {
    if (!tls || !tls->active || !out || max_len == 0) return -1;

    if (tls->app_pos < tls->app_len) {
        size_t take = tls->app_len - tls->app_pos;
        if (take > max_len) take = max_len;
        memcpy(out, tls->app_buf + tls->app_pos, take);
        tls->app_pos += take;
        return (int)take;
    }
    if (tls->eof) return 0;

    uint8_t* rec_buf = (uint8_t*)kmalloc(18432);
    if (!rec_buf) return -2;

    while (1) {
        uint8_t rtype = 0;
        uint16_t rlen = 0;
        int rc = tls_read_raw_record(tls, &rtype, rec_buf, 18432, &rlen, timeout_ms);
        if (rc == 0) {
            tls->eof = 1;
            kfree(rec_buf);
            return 0;
        }
        if (rc < 0) {
            kfree(rec_buf);
            return -3;
        }

        uint16_t plen = 0;
        if (tls_decrypt_record(tls, rtype, rec_buf, rlen, tls->app_buf, &plen) != 0) {
            kfree(rec_buf);
            return -4;
        }

        if (rtype == TLS_REC_ALERT) {
            // close_notify (1, 0) = EOF limpo
            tls->eof = 1;
            kfree(rec_buf);
            return 0;
        }
        if (rtype == TLS_REC_APPDATA && plen > 0) {
            tls->app_len = plen;
            tls->app_pos = 0;
            size_t take = plen;
            if (take > max_len) take = max_len;
            memcpy(out, tls->app_buf, take);
            tls->app_pos = take;
            kfree(rec_buf);
            return (int)take;
        }
    }
}

void tls_close(tls_conn_t* tls) {
    if (!tls) return;
    if (tls->active && tls->sock >= 0) {
        uint8_t close_alert[2] = { 1, 0 }; // warning, close_notify
        tls_send_aead_record(tls, TLS_REC_ALERT, close_alert, 2, 500);
    }
    if (tls->app_buf) {
        kfree(tls->app_buf);
        tls->app_buf = NULL;
    }
    if (tls->sock >= 0) {
        tcp_close(tls->sock);
        tls->sock = -1;
    }
    tls->active = 0;
}
