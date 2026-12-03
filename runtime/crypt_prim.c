/* anywin runtime - cryptographic primitives shared by advapi32 (CryptoAPI) and bcrypt (CNG):
 * MD5, SHA-1, SHA-256, SHA-384, SHA-512, HMAC, the AES block cipher and AES-GCM. Plain portable C,
 * no host library. The curves are in crypt_ecc.c. See crypt_prim.h. */
#include "crypt_prim.h"
#include <pthread.h>
#include <string.h>

/* ---- MD5 ------------------------------------------------------------------------ */
static const uint32_t md5_k[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
static const uint8_t md5_r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                                  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

static uint32_t rol32(uint32_t x, int n) { return x << n | x >> (32 - n); }
static uint32_t ror32(uint32_t x, int n) { return x >> n | x << (32 - n); }

static void md5_block(md5_ctx *c, const uint8_t *p)
{
    uint32_t w[16], a = c->s[0], b = c->s[1], cc = c->s[2], d = c->s[3];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 |
               (uint32_t)p[4 * i + 3] << 24;
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) {
            f = (b & cc) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & cc);
            g = (5 * i + 1) & 15;
        } else if (i < 48) {
            f = b ^ cc ^ d;
            g = (3 * i + 5) & 15;
        } else {
            f = cc ^ (b | ~d);
            g = (7 * i) & 15;
        }
        uint32_t t = d;
        d = cc;
        cc = b;
        b = b + rol32(a + f + md5_k[i] + w[g], md5_r[i]);
        a = t;
    }
    c->s[0] += a;
    c->s[1] += b;
    c->s[2] += cc;
    c->s[3] += d;
}

void aw_md5_init(md5_ctx *c)
{
    c->s[0] = 0x67452301;
    c->s[1] = 0xefcdab89;
    c->s[2] = 0x98badcfe;
    c->s[3] = 0x10325476;
    c->len = 0;
}

void aw_md5_update(md5_ctx *c, const uint8_t *p, size_t n)
{
    size_t have = c->len & 63;
    c->len += n;
    if (have) {
        size_t take = 64 - have < n ? 64 - have : n;
        memcpy(c->buf + have, p, take);
        p += take;
        n -= take;
        if (have + take < 64)
            return;
        md5_block(c, c->buf);
    }
    for (; n >= 64; p += 64, n -= 64)
        md5_block(c, p);
    memcpy(c->buf, p, n);
}

void aw_md5_final(md5_ctx *c, uint8_t out[16])
{
    uint64_t bits = c->len * 8;
    uint8_t pad[72] = {0x80};
    size_t padn = (c->len & 63) < 56 ? 56 - (c->len & 63) : 120 - (c->len & 63);
    aw_md5_update(c, pad, padn);
    uint8_t lb[8];
    for (int i = 0; i < 8; i++)
        lb[i] = (uint8_t)(bits >> (8 * i));
    aw_md5_update(c, lb, 8);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            out[4 * i + j] = (uint8_t)(c->s[i] >> (8 * j));
}

/* ---- SHA-1 ----------------------------------------------------------------------- */
static void sha1_block(sha1_ctx *c, const uint8_t *p)
{
    uint32_t w[80], a = c->s[0], b = c->s[1], cc = c->s[2], d = c->s[3], e = c->s[4];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & cc) | (~b & d);
            k = 0x5A827999;
        } else if (i < 40) {
            f = b ^ cc ^ d;
            k = 0x6ED9EBA1;
        } else if (i < 60) {
            f = (b & cc) | (b & d) | (cc & d);
            k = 0x8F1BBCDC;
        } else {
            f = b ^ cc ^ d;
            k = 0xCA62C1D6;
        }
        uint32_t t = rol32(a, 5) + f + e + k + w[i];
        e = d;
        d = cc;
        cc = rol32(b, 30);
        b = a;
        a = t;
    }
    c->s[0] += a;
    c->s[1] += b;
    c->s[2] += cc;
    c->s[3] += d;
    c->s[4] += e;
}

void aw_sha1_init(sha1_ctx *c)
{
    c->s[0] = 0x67452301;
    c->s[1] = 0xEFCDAB89;
    c->s[2] = 0x98BADCFE;
    c->s[3] = 0x10325476;
    c->s[4] = 0xC3D2E1F0;
    c->len = 0;
}

void aw_sha1_update(sha1_ctx *c, const uint8_t *p, size_t n)
{
    size_t have = c->len & 63;
    c->len += n;
    if (have) {
        size_t take = 64 - have < n ? 64 - have : n;
        memcpy(c->buf + have, p, take);
        p += take;
        n -= take;
        if (have + take < 64)
            return;
        sha1_block(c, c->buf);
    }
    for (; n >= 64; p += 64, n -= 64)
        sha1_block(c, p);
    memcpy(c->buf, p, n);
}

void aw_sha1_final(sha1_ctx *c, uint8_t out[20])
{
    uint64_t bits = c->len * 8;
    uint8_t pad[72] = {0x80};
    size_t padn = (c->len & 63) < 56 ? 56 - (c->len & 63) : 120 - (c->len & 63);
    aw_sha1_update(c, pad, padn);
    uint8_t lb[8];
    for (int i = 0; i < 8; i++)
        lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    aw_sha1_update(c, lb, 8);
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 4; j++)
            out[4 * i + j] = (uint8_t)(c->s[i] >> (24 - 8 * j));
}

/* ---- SHA-256 --------------------------------------------------------------------- */
static const uint32_t sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static void sha256_block(sha256_ctx *c, const uint8_t *p)
{
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(v, c->s, sizeof v);
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror32(v[4], 6) ^ ror32(v[4], 11) ^ ror32(v[4], 25);
        uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint32_t t1 = v[7] + S1 + ch + sha256_k[i] + w[i];
        uint32_t S0 = ror32(v[0], 2) ^ ror32(v[0], 13) ^ ror32(v[0], 22);
        uint32_t mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        uint32_t t2 = S0 + mj;
        memmove(v + 1, v, 7 * sizeof *v);
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++)
        c->s[i] += v[i];
}

void aw_sha256_init(sha256_ctx *c)
{
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(c->s, iv, sizeof iv);
    c->len = 0;
}

void aw_sha256_update(sha256_ctx *c, const uint8_t *p, size_t n)
{
    size_t have = c->len & 63;
    c->len += n;
    if (have) {
        size_t take = 64 - have < n ? 64 - have : n;
        memcpy(c->buf + have, p, take);
        p += take;
        n -= take;
        if (have + take < 64)
            return;
        sha256_block(c, c->buf);
    }
    for (; n >= 64; p += 64, n -= 64)
        sha256_block(c, p);
    memcpy(c->buf, p, n);
}

void aw_sha256_final(sha256_ctx *c, uint8_t out[32])
{
    uint64_t bits = c->len * 8;
    uint8_t pad[72] = {0x80};
    size_t padn = (c->len & 63) < 56 ? 56 - (c->len & 63) : 120 - (c->len & 63);
    aw_sha256_update(c, pad, padn);
    uint8_t lb[8];
    for (int i = 0; i < 8; i++)
        lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    aw_sha256_update(c, lb, 8);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 4; j++)
            out[4 * i + j] = (uint8_t)(c->s[i] >> (24 - 8 * j));
}

/* ---- SHA-512 / SHA-384 ------------------------------------------------------------ */
static const uint64_t sha512_k[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull,
};
static const uint64_t sha512_iv[8] = {
    0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
    0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull,
};
static const uint64_t sha384_iv[8] = {
    0xcbbb9d5dc1059ed8ull, 0x629a292a367cd507ull, 0x9159015a3070dd17ull, 0x152fecd8f70e5939ull,
    0x67332667ffc00b31ull, 0x8eb44a8768581511ull, 0xdb0c2e0d64f98fa7ull, 0x47b5481dbefa4fa4ull,
};

static uint64_t ror64(uint64_t x, int n) { return x >> n | x << (64 - n); }

static void sha512_block(sha512_ctx *c, const uint8_t *p)
{
    uint64_t w[80], v[8];
    for (int i = 0; i < 16; i++) {
        uint64_t x = 0;
        for (int j = 0; j < 8; j++)
            x = x << 8 | p[8 * i + j];
        w[i] = x;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(v, c->s, sizeof v);
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = ror64(v[4], 14) ^ ror64(v[4], 18) ^ ror64(v[4], 41);
        uint64_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint64_t t1 = v[7] + S1 + ch + sha512_k[i] + w[i];
        uint64_t S0 = ror64(v[0], 28) ^ ror64(v[0], 34) ^ ror64(v[0], 39);
        uint64_t mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        memmove(v + 1, v, 7 * sizeof *v);
        v[4] += t1;
        v[0] = t1 + S0 + mj;
    }
    for (int i = 0; i < 8; i++)
        c->s[i] += v[i];
}

void aw_sha512_init(sha512_ctx *c)
{
    memcpy(c->s, sha512_iv, sizeof c->s);
    c->len = 0;
}

void aw_sha384_init(sha512_ctx *c)
{
    memcpy(c->s, sha384_iv, sizeof c->s);
    c->len = 0;
}

void aw_sha512_update(sha512_ctx *c, const uint8_t *p, size_t n)
{
    size_t have = c->len & 127;
    c->len += n;
    if (have) {
        size_t take = 128 - have < n ? 128 - have : n;
        memcpy(c->buf + have, p, take);
        p += take;
        n -= take;
        if (have + take < 128)
            return;
        sha512_block(c, c->buf);
    }
    for (; n >= 128; p += 128, n -= 128)
        sha512_block(c, p);
    memcpy(c->buf, p, n);
}

/* The length field is 128 bits; messages here never reach 2^64 bits, so its top half is zero. */
static void sha512_finish(sha512_ctx *c, uint8_t *out, int words)
{
    uint64_t bits = c->len * 8;
    uint8_t pad[144] = {0x80};
    size_t padn = (c->len & 127) < 112 ? 112 - (c->len & 127) : 240 - (c->len & 127);
    aw_sha512_update(c, pad, padn + 8); /* padding, then the zero upper half of the length */
    uint8_t lb[8];
    for (int i = 0; i < 8; i++)
        lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    aw_sha512_update(c, lb, 8);
    for (int i = 0; i < words; i++)
        for (int j = 0; j < 8; j++)
            out[8 * i + j] = (uint8_t)(c->s[i] >> (56 - 8 * j));
}

void aw_sha512_final(sha512_ctx *c, uint8_t out[64]) { sha512_finish(c, out, 8); }
void aw_sha384_final(sha512_ctx *c, uint8_t out[48]) { sha512_finish(c, out, 6); }

/* ---- common interface and HMAC ---------------------------------------------------- */
#define HASH_ALG(name, ctx, dig, blk, initf, finalf)                                                    \
    static void name##_i(void *c) { initf((ctx *)c); }                                                \
    static void name##_u(void *c, const uint8_t *p, size_t n) { upd_##ctx((ctx *)c, p, n); }          \
    static void name##_f(void *c, uint8_t *out) { finalf((ctx *)c, out); }                            \
    const aw_hash_alg aw_hash_##name = {dig, blk, name##_i, name##_u, name##_f};
#define upd_md5_ctx aw_md5_update
#define upd_sha1_ctx aw_sha1_update
#define upd_sha256_ctx aw_sha256_update
#define upd_sha512_ctx aw_sha512_update
HASH_ALG(md5, md5_ctx, 16, 64, aw_md5_init, aw_md5_final)
HASH_ALG(sha1, sha1_ctx, 20, 64, aw_sha1_init, aw_sha1_final)
HASH_ALG(sha256, sha256_ctx, 32, 64, aw_sha256_init, aw_sha256_final)
HASH_ALG(sha384, sha512_ctx, 48, 128, aw_sha384_init, aw_sha384_final)
HASH_ALG(sha512, sha512_ctx, 64, 128, aw_sha512_init, aw_sha512_final)

void aw_hmac_init(aw_hmac_ctx *h, const aw_hash_alg *alg, const uint8_t *key, size_t keylen)
{
    uint8_t k[AW_HASH_MAX_BLOCK] = {0}, pad[AW_HASH_MAX_BLOCK];
    h->alg = alg;
    if (keylen > alg->block) { /* a long key is replaced by its digest */
        alg->init(&h->inner);
        alg->update(&h->inner, key, keylen);
        alg->final(&h->inner, k);
    } else if (keylen) {
        memcpy(k, key, keylen);
    }
    for (unsigned i = 0; i < alg->block; i++)
        pad[i] = (uint8_t)(k[i] ^ 0x36);
    alg->init(&h->inner);
    alg->update(&h->inner, pad, alg->block);
    for (unsigned i = 0; i < alg->block; i++)
        pad[i] = (uint8_t)(k[i] ^ 0x5c);
    alg->init(&h->outer);
    alg->update(&h->outer, pad, alg->block);
}

void aw_hmac_update(aw_hmac_ctx *h, const uint8_t *p, size_t n) { h->alg->update(&h->inner, p, n); }

void aw_hmac_final(aw_hmac_ctx *h, uint8_t *out)
{
    uint8_t d[AW_HASH_MAX_DIGEST];
    h->alg->final(&h->inner, d);
    h->alg->update(&h->outer, d, h->alg->digest);
    h->alg->final(&h->outer, out);
}

/* ---- AES ------------------------------------------------------------------------- */
static uint8_t sbox[256], isbox[256];
static pthread_once_t aes_once = PTHREAD_ONCE_INIT;

static uint8_t rotl8(uint8_t x, int n) { return (uint8_t)(x << n | x >> (8 - n)); }

static void aes_tables(void)
{
    uint8_t p = 1, q = 1;
    do {
        p = (uint8_t)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0)); /* p *= 3 */
        q ^= (uint8_t)(q << 1);                                  /* q /= 3 */
        q ^= (uint8_t)(q << 2);
        q ^= (uint8_t)(q << 4);
        if (q & 0x80)
            q ^= 0x09;
        sbox[p] = (uint8_t)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; i++)
        isbox[sbox[i]] = (uint8_t)i;
}

static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }

static uint8_t gmul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    while (b) {
        if (b & 1)
            r ^= a;
        a = xt(a);
        b >>= 1;
    }
    return r;
}

void aw_aes_expand(aes_key *k, const uint8_t *key, int keylen)
{
    pthread_once(&aes_once, aes_tables);
    int nk = keylen / 4;
    k->nr = nk + 6;
    int total = 4 * (k->nr + 1);
    uint8_t *w = k->rk;
    memcpy(w, key, (size_t)keylen);
    uint8_t rcon = 1;
    for (int i = nk; i < total; i++) {
        uint8_t t[4];
        memcpy(t, w + 4 * (i - 1), 4);
        if (i % nk == 0) {
            uint8_t u = t[0];
            t[0] = (uint8_t)(sbox[t[1]] ^ rcon);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[u];
            rcon = xt(rcon);
        } else if (nk > 6 && i % nk == 4) {
            for (int j = 0; j < 4; j++)
                t[j] = sbox[t[j]];
        }
        for (int j = 0; j < 4; j++)
            w[4 * i + j] = (uint8_t)(w[4 * (i - nk) + j] ^ t[j]);
    }
}

static void add_rk(uint8_t *s, const uint8_t *rk)
{
    for (int i = 0; i < 16; i++)
        s[i] ^= rk[i];
}

void aw_aes_encrypt_block(const aes_key *k, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];
    memcpy(s, in, 16);
    add_rk(s, k->rk);
    for (int r = 1; r <= k->nr; r++) {
        for (int i = 0; i < 16; i++)
            s[i] = sbox[s[i]];
        for (int c = 0; c < 4; c++)
            for (int row = 0; row < 4; row++)
                t[c * 4 + row] = s[((c + row) & 3) * 4 + row];
        if (r != k->nr) {
            for (int c = 0; c < 4; c++) {
                const uint8_t *a = t + c * 4;
                uint8_t *b = s + c * 4;
                b[0] = (uint8_t)(xt(a[0]) ^ xt(a[1]) ^ a[1] ^ a[2] ^ a[3]);
                b[1] = (uint8_t)(a[0] ^ xt(a[1]) ^ xt(a[2]) ^ a[2] ^ a[3]);
                b[2] = (uint8_t)(a[0] ^ a[1] ^ xt(a[2]) ^ xt(a[3]) ^ a[3]);
                b[3] = (uint8_t)(xt(a[0]) ^ a[0] ^ a[1] ^ a[2] ^ xt(a[3]));
            }
        } else {
            memcpy(s, t, 16);
        }
        add_rk(s, k->rk + 16 * r);
    }
    memcpy(out, s, 16);
}

void aw_aes_decrypt_block(const aes_key *k, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];
    memcpy(s, in, 16);
    add_rk(s, k->rk + 16 * k->nr);
    for (int r = k->nr - 1; r >= 0; r--) {
        for (int c = 0; c < 4; c++)
            for (int row = 0; row < 4; row++)
                t[c * 4 + row] = s[((c - row + 4) & 3) * 4 + row];
        for (int i = 0; i < 16; i++)
            t[i] = isbox[t[i]];
        add_rk(t, k->rk + 16 * r);
        if (r) {
            for (int c = 0; c < 4; c++) {
                const uint8_t *a = t + c * 4;
                uint8_t *b = s + c * 4;
                b[0] = (uint8_t)(gmul(a[0], 14) ^ gmul(a[1], 11) ^ gmul(a[2], 13) ^ gmul(a[3], 9));
                b[1] = (uint8_t)(gmul(a[0], 9) ^ gmul(a[1], 14) ^ gmul(a[2], 11) ^ gmul(a[3], 13));
                b[2] = (uint8_t)(gmul(a[0], 13) ^ gmul(a[1], 9) ^ gmul(a[2], 14) ^ gmul(a[3], 11));
                b[3] = (uint8_t)(gmul(a[0], 11) ^ gmul(a[1], 13) ^ gmul(a[2], 9) ^ gmul(a[3], 14));
            }
        } else {
            memcpy(s, t, 16);
        }
    }
    memcpy(out, s, 16);
}

/* ---- AES-GCM ----------------------------------------------------------------------- */
typedef struct {
    uint64_t hi, lo;
} be128;

static be128 load128(const uint8_t *p)
{
    be128 r = {0, 0};
    for (int i = 0; i < 8; i++) {
        r.hi = r.hi << 8 | p[i];
        r.lo = r.lo << 8 | p[8 + i];
    }
    return r;
}

static void store128(uint8_t *p, be128 v)
{
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)(v.hi >> (56 - 8 * i));
        p[8 + i] = (uint8_t)(v.lo >> (56 - 8 * i));
    }
}

/* x * h in GF(2^128) with the GCM bit order; no branch on data */
static be128 gf_mul(be128 x, be128 h)
{
    be128 z = {0, 0}, v = h;
    for (int i = 0; i < 128; i++) {
        uint64_t bit = i < 64 ? x.hi >> (63 - i) : x.lo >> (127 - i);
        uint64_t m = 0 - (bit & 1);
        z.hi ^= v.hi & m;
        z.lo ^= v.lo & m;
        uint64_t r = 0 - (v.lo & 1);
        v.lo = v.lo >> 1 | v.hi << 63;
        v.hi = (v.hi >> 1) ^ (0xE100000000000000ull & r);
    }
    return z;
}

static void ghash(be128 *y, be128 h, const uint8_t *p, size_t n)
{
    for (; n; ) {
        uint8_t blk[16] = {0};
        size_t t = n < 16 ? n : 16;
        memcpy(blk, p, t);
        be128 b = load128(blk);
        y->hi ^= b.hi;
        y->lo ^= b.lo;
        *y = gf_mul(*y, h);
        p += t;
        n -= t;
    }
}

static void ghash_lengths(be128 *y, be128 h, uint64_t a, uint64_t b)
{
    y->hi ^= a * 8;
    y->lo ^= b * 8;
    *y = gf_mul(*y, h);
}

void aw_aes_gcm(const aes_key *k, int encrypt, const uint8_t *iv, size_t ivlen, const uint8_t *aad, size_t aadlen,
                const uint8_t *in, uint8_t *out, size_t len, uint8_t tag[16])
{
    uint8_t zero[16] = {0}, hb[16], j0[16], ctr[16], ks[16];
    aw_aes_encrypt_block(k, zero, hb);
    be128 h = load128(hb);
    if (ivlen == 12) {
        memcpy(j0, iv, 12);
        j0[12] = j0[13] = j0[14] = 0;
        j0[15] = 1;
    } else {
        be128 y = {0, 0};
        ghash(&y, h, iv, ivlen);
        ghash_lengths(&y, h, 0, ivlen);
        store128(j0, y);
    }
    be128 s = {0, 0};
    ghash(&s, h, aad, aadlen);
    if (!encrypt)
        ghash(&s, h, in, len);
    memcpy(ctr, j0, 16);
    for (size_t o = 0; o < len; o += 16) {
        for (int i = 15; i >= 12; i--) /* inc32 */
            if (++ctr[i])
                break;
        aw_aes_encrypt_block(k, ctr, ks);
        size_t t = len - o < 16 ? len - o : 16;
        for (size_t i = 0; i < t; i++)
            out[o + i] = (uint8_t)(in[o + i] ^ ks[i]);
    }
    if (encrypt)
        ghash(&s, h, out, len);
    ghash_lengths(&s, h, aadlen, len);
    aw_aes_encrypt_block(k, j0, ks);
    store128(tag, s);
    for (int i = 0; i < 16; i++)
        tag[i] ^= ks[i];
}
