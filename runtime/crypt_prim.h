/* anywin runtime - cryptographic primitives shared by advapi32 (CryptoAPI) and bcrypt (CNG).
 *
 * Self-contained C, no host library: MD5, SHA-1, SHA-256, SHA-384, SHA-512, HMAC over any of them,
 * the AES block cipher and AES-GCM (crypt_prim.c), and the NIST prime curves P-256, P-384 and P-521
 * with ECDH and ECDSA (crypt_ecc.c). Byte strings are big-endian, as in the standards. */
#ifndef AW_CRYPT_PRIM_H
#define AW_CRYPT_PRIM_H
#include <stddef.h>
#include <stdint.h>

/* ---- hashes ---------------------------------------------------------------------------- */
typedef struct {
    uint32_t s[4];
    uint64_t len;
    uint8_t buf[64];
} md5_ctx;
typedef struct {
    uint32_t s[5];
    uint64_t len;
    uint8_t buf[64];
} sha1_ctx;
typedef struct {
    uint32_t s[8];
    uint64_t len;
    uint8_t buf[64];
} sha256_ctx;
typedef struct { /* SHA-512 and SHA-384 */
    uint64_t s[8];
    uint64_t len;
    uint8_t buf[128];
} sha512_ctx;

void aw_md5_init(md5_ctx *c);
void aw_md5_update(md5_ctx *c, const uint8_t *p, size_t n);
void aw_md5_final(md5_ctx *c, uint8_t out[16]);
void aw_sha1_init(sha1_ctx *c);
void aw_sha1_update(sha1_ctx *c, const uint8_t *p, size_t n);
void aw_sha1_final(sha1_ctx *c, uint8_t out[20]);
void aw_sha256_init(sha256_ctx *c);
void aw_sha256_update(sha256_ctx *c, const uint8_t *p, size_t n);
void aw_sha256_final(sha256_ctx *c, uint8_t out[32]);
void aw_sha512_init(sha512_ctx *c);
void aw_sha384_init(sha512_ctx *c);
void aw_sha512_update(sha512_ctx *c, const uint8_t *p, size_t n);
void aw_sha512_final(sha512_ctx *c, uint8_t out[64]);
void aw_sha384_final(sha512_ctx *c, uint8_t out[48]);

typedef union {
    md5_ctx md5;
    sha1_ctx sha1;
    sha256_ctx sha256;
    sha512_ctx sha512;
} aw_hash_ctx;

/* One hash algorithm behind a common interface (the context is an aw_hash_ctx). */
typedef struct {
    unsigned digest; /* bytes */
    unsigned block;  /* bytes, for HMAC */
    void (*init)(void *ctx);
    void (*update)(void *ctx, const uint8_t *p, size_t n);
    void (*final)(void *ctx, uint8_t *out);
} aw_hash_alg;

extern const aw_hash_alg aw_hash_md5, aw_hash_sha1, aw_hash_sha256, aw_hash_sha384, aw_hash_sha512;
#define AW_HASH_MAX_DIGEST 64
#define AW_HASH_MAX_BLOCK 128

/* HMAC (RFC 2104) */
typedef struct {
    const aw_hash_alg *alg;
    aw_hash_ctx inner, outer;
} aw_hmac_ctx;
void aw_hmac_init(aw_hmac_ctx *h, const aw_hash_alg *alg, const uint8_t *key, size_t keylen);
void aw_hmac_update(aw_hmac_ctx *h, const uint8_t *p, size_t n);
void aw_hmac_final(aw_hmac_ctx *h, uint8_t *out);

/* ---- AES ------------------------------------------------------------------------------- */
typedef struct {
    uint8_t rk[16 * 15];
    int nr;
} aes_key;
void aw_aes_expand(aes_key *k, const uint8_t *key, int keylen); /* keylen 16, 24 or 32 */
void aw_aes_encrypt_block(const aes_key *k, const uint8_t in[16], uint8_t out[16]);
void aw_aes_decrypt_block(const aes_key *k, const uint8_t in[16], uint8_t out[16]);

/* AES-GCM (SP 800-38D). Encrypts or decrypts len bytes in -> out (may alias) and writes the full
 * 16-byte tag computed over aad and the ciphertext; a decrypting caller compares it. Any IV length
 * is accepted (12 bytes is the direct form). */
void aw_aes_gcm(const aes_key *k, int encrypt, const uint8_t *iv, size_t ivlen, const uint8_t *aad, size_t aadlen,
                const uint8_t *in, uint8_t *out, size_t len, uint8_t tag[16]);

/* ---- NIST prime curves (crypt_ecc.c) --------------------------------------------------- */
typedef struct aw_curve aw_curve;
enum { AW_P256, AW_P384, AW_P521 };
const aw_curve *aw_curve_get(int which);
unsigned aw_curve_bytes(const aw_curve *c); /* 32, 48 or 66: coordinate and scalar size */
#define AW_ECC_MAX_BYTES 66

/* All return 1 on success, 0 on failure. Coordinates and scalars are aw_curve_bytes() long. */
int aw_ecc_keygen(const aw_curve *c, uint8_t *d, uint8_t *x, uint8_t *y);       /* random key pair */
int aw_ecc_public(const aw_curve *c, const uint8_t *d, uint8_t *x, uint8_t *y); /* d*G; 0 if d not in [1,n-1] */
int aw_ecc_point_valid(const aw_curve *c, const uint8_t *x, const uint8_t *y);  /* on the curve, not infinity */
int aw_ecc_ecdh(const aw_curve *c, const uint8_t *d, const uint8_t *px, const uint8_t *py, uint8_t *z);
int aw_ecc_sign(const aw_curve *c, const uint8_t *d, const uint8_t *hash, size_t hashlen, uint8_t *r, uint8_t *s);
int aw_ecc_verify(const aw_curve *c, const uint8_t *qx, const uint8_t *qy, const uint8_t *hash, size_t hashlen,
                  const uint8_t *r, const uint8_t *s);

#endif
