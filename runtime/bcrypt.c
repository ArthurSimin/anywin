/* anywin runtime - bcrypt (Cryptography API: Next Generation, CNG), the "Microsoft Primitive
 * Provider" subset, on the self-contained primitives of crypt_prim.c / crypt_ecc.c.
 *
 * Algorithms:
 *   - RNG (BCryptGenRandom, also with the system-preferred RNG flag);
 *   - MD5, SHA1, SHA256, SHA384, SHA512, plain or HMAC (BCRYPT_ALG_HANDLE_HMAC_FLAG); hash objects
 *     can be duplicated and are reusable after BCryptFinishHash; one-shot BCryptHash;
 *   - AES-128/192/256 in ChainingModeCBC (default), ChainingModeECB (PKCS#7 with
 *     BCRYPT_BLOCK_PADDING) and ChainingModeGCM (BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO, 12-byte
 *     nonce, 12..16-byte tag); key blobs KeyDataBlob and OpaqueKeyBlob;
 *   - ECDH_P256/P384/P521: key pairs, ECCPUBLICBLOB / ECCPRIVATEBLOB import and export, secret
 *     agreement, BCryptDeriveKey with the HASH and TRUNCATE (raw secret) KDFs;
 *   - ECDSA_P256/P384/P521: the same key handling, BCryptSignHash, BCryptVerifySignature.
 * The pseudo-handles of Windows 10 (BCRYPT_SHA256_ALG_HANDLE, ...) are accepted for these.
 *
 * Not provided (each fails cleanly, STATUS_NOT_FOUND / STATUS_NOT_SUPPORTED): RSA, DH, DSA, DES,
 * 3DES, RC2, RC4, AES-CFB/CCM/XTS, AES-CMAC/GMAC, the generic "ECDH"/"ECDSA" algorithms with a curve
 * property, chained authenticated-mode calls (BCRYPT_AUTH_MODE_CHAIN_CALLS_FLAG), the HMAC,
 * TLS_PRF, SP800-56A, HKDF KDFs, PBKDF2 and the provider/context registration functions.
 *
 * Handles are heap objects with a magic word, checked on every call; the caller's object buffers
 * (pbHashObject, pbKeyObject) are optional on Windows and are not used. */
#include "aw.h"
#include "crypt_prim.h"
#include <errno.h>
#include <sys/random.h>

#define STATUS_SUCCESS 0
#define STATUS_UNSUCCESSFUL ((LONG)0xC0000001)
#define STATUS_INVALID_HANDLE ((LONG)0xC0000008)
#define STATUS_INVALID_PARAMETER ((LONG)0xC000000D)
#define STATUS_NO_MEMORY ((LONG)0xC0000017)
#define STATUS_BUFFER_TOO_SMALL ((LONG)0xC0000023)
#define STATUS_DATA_ERROR ((LONG)0xC000003E)
#define STATUS_NOT_SUPPORTED ((LONG)0xC00000BB)
#define STATUS_INVALID_BUFFER_SIZE ((LONG)0xC0000206)
#define STATUS_NOT_FOUND ((LONG)0xC0000225)
#define STATUS_INVALID_SIGNATURE ((LONG)0xC000A000)
#define STATUS_AUTH_TAG_MISMATCH ((LONG)0xC000A002)

#define BCRYPT_PROV_DISPATCH 0x1u
#define BCRYPT_ALG_HANDLE_HMAC_FLAG 0x8u
#define BCRYPT_HASH_REUSABLE_FLAG 0x20u
#define BCRYPT_RNG_USE_ENTROPY_IN_BUFFER 0x1u
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x2u
#define BCRYPT_BLOCK_PADDING 0x1u
#define BCRYPT_AUTH_MODE_CHAIN_CALLS_FLAG 0x1u

#define BCRYPT_KEY_DATA_BLOB_MAGIC 0x4d42444bu
#define BCRYPT_KEY_DATA_BLOB_VERSION1 1u
#define ECDH_PUBLIC_MAGIC(i) (0x314b4345u + 0x02000000u * (ULONG)(i)) /* 'ECK1', 'ECK3', 'ECK5' */
#define ECDSA_PUBLIC_MAGIC(i) (0x31534345u + 0x02000000u * (ULONG)(i)) /* 'ECS1', 'ECS3', 'ECS5' */
#define PRIVATE_OF(m) ((m) + 0x01000000u)                              /* 'ECK2', 'ECS2', ... */

#define KDF_HASH_ALGORITHM 0
#define KDF_SECRET_PREPEND 1
#define KDF_SECRET_APPEND 2

typedef struct {
    ULONG cbBuffer, BufferType;
    void *pvBuffer;
} BCryptBuffer;
typedef struct {
    ULONG ulVersion, cBuffers;
    BCryptBuffer *pBuffers;
} BCryptBufferDesc;
typedef struct {
    ULONG cbSize, dwInfoVersion;
    UCHAR *pbNonce;
    ULONG cbNonce;
    UCHAR *pbAuthData;
    ULONG cbAuthData;
    UCHAR *pbTag;
    ULONG cbTag;
    UCHAR *pbMacContext;
    ULONG cbMacContext, cbAAD;
    ULONGLONG cbData;
    ULONG dwFlags;
} AUTH_INFO;
typedef struct {
    ULONG dwMinLength, dwMaxLength, dwIncrement;
} LENGTHS;

/* ---- algorithms --------------------------------------------------------------------------- */
enum kind { K_RNG, K_HASH, K_AES, K_ECDH, K_ECDSA };
enum mode { M_NA, M_CBC, M_ECB, M_GCM };
enum {
    A_RNG, A_MD5, A_SHA1, A_SHA256, A_SHA384, A_SHA512, A_AES,
    A_ECDH256, A_ECDH384, A_ECDH521, A_ECDSA256, A_ECDSA384, A_ECDSA521, A_COUNT
};
struct alg_def {
    const char *name;
    enum kind kind;
    const aw_hash_alg *hash;
    int curve;
};
static const struct alg_def defs[A_COUNT] = {
    [A_RNG] = {"RNG", K_RNG, NULL, 0},
    [A_MD5] = {"MD5", K_HASH, &aw_hash_md5, 0},
    [A_SHA1] = {"SHA1", K_HASH, &aw_hash_sha1, 0},
    [A_SHA256] = {"SHA256", K_HASH, &aw_hash_sha256, 0},
    [A_SHA384] = {"SHA384", K_HASH, &aw_hash_sha384, 0},
    [A_SHA512] = {"SHA512", K_HASH, &aw_hash_sha512, 0},
    [A_AES] = {"AES", K_AES, NULL, 0},
    [A_ECDH256] = {"ECDH_P256", K_ECDH, NULL, AW_P256},
    [A_ECDH384] = {"ECDH_P384", K_ECDH, NULL, AW_P384},
    [A_ECDH521] = {"ECDH_P521", K_ECDH, NULL, AW_P521},
    [A_ECDSA256] = {"ECDSA_P256", K_ECDSA, NULL, AW_P256},
    [A_ECDSA384] = {"ECDSA_P384", K_ECDSA, NULL, AW_P384},
    [A_ECDSA521] = {"ECDSA_P521", K_ECDSA, NULL, AW_P521},
};
static const char *const mode_names[] = {"ChainingModeN/A", "ChainingModeCBC", "ChainingModeECB", "ChainingModeGCM"};

#define MAGIC_ALG 0x41435241u    /* 'ARCA' */
#define MAGIC_HASH 0x48435241u   /* 'ARCH' */
#define MAGIC_KEY 0x4b435241u    /* 'ARCK' */
#define MAGIC_SECRET 0x53435241u /* 'ARCS' */

struct alg {
    ULONG magic;
    const struct alg_def *def;
    int hmac, pseudo;
    enum mode mode;
};

struct hash {
    ULONG magic;
    const struct alg_def *def;
    int hmac;
    aw_hash_ctx ctx;
    aw_hmac_ctx hctx;
    ULONG keylen;
    uint8_t *key; /* kept so the object can restart after BCryptFinishHash */
};

struct key {
    ULONG magic;
    const struct alg_def *def;
    /* AES */
    enum mode mode;
    ULONG keylen;
    uint8_t secret[32];
    aes_key aes;
    uint8_t iv[16]; /* chaining state when the caller passes no IV */
    /* ECC */
    const aw_curve *curve;
    ULONG bytes;
    int finalized, has_private;
    uint8_t d[AW_ECC_MAX_BYTES], x[AW_ECC_MAX_BYTES], y[AW_ECC_MAX_BYTES];
};

struct secret {
    ULONG magic;
    ULONG len;
    uint8_t z[AW_ECC_MAX_BYTES]; /* big-endian x coordinate */
};

/* Windows 10 pseudo-handles of the algorithms provided */
static struct alg pseudo_algs[] = {
    {MAGIC_ALG, &defs[A_MD5], 0, 1, M_NA},       {MAGIC_ALG, &defs[A_SHA1], 0, 1, M_NA},
    {MAGIC_ALG, &defs[A_SHA256], 0, 1, M_NA},    {MAGIC_ALG, &defs[A_SHA384], 0, 1, M_NA},
    {MAGIC_ALG, &defs[A_SHA512], 0, 1, M_NA},    {MAGIC_ALG, &defs[A_RNG], 0, 1, M_NA},
    {MAGIC_ALG, &defs[A_MD5], 1, 1, M_NA},       {MAGIC_ALG, &defs[A_SHA1], 1, 1, M_NA},
    {MAGIC_ALG, &defs[A_SHA256], 1, 1, M_NA},    {MAGIC_ALG, &defs[A_SHA384], 1, 1, M_NA},
    {MAGIC_ALG, &defs[A_SHA512], 1, 1, M_NA},    {MAGIC_ALG, &defs[A_AES], 0, 1, M_CBC},
    {MAGIC_ALG, &defs[A_AES], 0, 1, M_ECB},      {MAGIC_ALG, &defs[A_AES], 0, 1, M_GCM},
    {MAGIC_ALG, &defs[A_ECDH256], 0, 1, M_NA},   {MAGIC_ALG, &defs[A_ECDH384], 0, 1, M_NA},
    {MAGIC_ALG, &defs[A_ECDH521], 0, 1, M_NA},   {MAGIC_ALG, &defs[A_ECDSA256], 0, 1, M_NA},
    {MAGIC_ALG, &defs[A_ECDSA384], 0, 1, M_NA},  {MAGIC_ALG, &defs[A_ECDSA521], 0, 1, M_NA},
};
static const uint16_t pseudo_vals[] = {0x21,  0x31,  0x41,  0x51,  0x61,  0x81,  0x91,  0xa1,  0xb1,  0xc1,
                                       0xd1,  0x1a1, 0x1b1, 0x1e1, 0x2a1, 0x2b1, 0x2c1, 0x2e1, 0x2f1, 0x301};

static struct alg *get_alg(void *h)
{
    uintptr_t v = (uintptr_t)h;
    if (v && v < 0x1000) {
        for (size_t i = 0; i < sizeof pseudo_vals / sizeof *pseudo_vals; i++)
            if (pseudo_vals[i] == v)
                return &pseudo_algs[i];
        return NULL;
    }
    struct alg *a = h;
    return a && a->magic == MAGIC_ALG ? a : NULL;
}

static struct hash *get_hash(void *h)
{
    struct hash *o = h;
    return (uintptr_t)h >= 0x1000 && o->magic == MAGIC_HASH ? o : NULL;
}

static struct key *get_key(void *h)
{
    struct key *o = h;
    return (uintptr_t)h >= 0x1000 && o->magic == MAGIC_KEY ? o : NULL;
}

static struct secret *get_secret(void *h)
{
    struct secret *o = h;
    return (uintptr_t)h >= 0x1000 && o->magic == MAGIC_SECRET ? o : NULL;
}

/* ---- small helpers ------------------------------------------------------------------------ */
static int wide_ieq(const WCHAR *w, const char *a) /* ASCII, case-insensitive */
{
    for (;; w++, a++) {
        WCHAR c = *w;
        char d = *a;
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (d >= 'a' && d <= 'z')
            d -= 32;
        if (c != (WCHAR)(uint8_t)d)
            return 0;
        if (!d)
            return 1;
    }
}

static int wide_eq(const WCHAR *w, const char *a)
{
    for (; *a; w++, a++)
        if (*w != (WCHAR)(uint8_t)*a)
            return 0;
    return *w == 0;
}

/* a string property value of cb bytes, NUL-terminated or not */
static int wide_eq_n(const UCHAR *v, ULONG cb, const char *a)
{
    ULONG n = cb / 2, i = 0;
    for (; i < n; i++) {
        WCHAR c = (WCHAR)(v[2 * i] | v[2 * i + 1] << 8);
        if (!c)
            break;
        if (!a[i] || c != (WCHAR)(uint8_t)a[i])
            return 0;
    }
    return a[i] == 0;
}

static void trace_wide(const char *what, const WCHAR *w)
{
    if (!aw_debug)
        return;
    char buf[64];
    size_t i = 0;
    for (; w && w[i] && i < sizeof buf - 1; i++)
        buf[i] = w[i] < 128 ? (char)w[i] : '?';
    buf[i] = 0;
    aw_log("bcrypt: %s not provided: %s", what, buf);
}

/* write a property / blob: size always reported, data when there is room */
static LONG put(UCHAR *out, ULONG cbout, ULONG *pcb, const void *data, ULONG len)
{
    if (!pcb)
        return STATUS_INVALID_PARAMETER;
    *pcb = len;
    if (!out)
        return STATUS_SUCCESS;
    if (cbout < len)
        return STATUS_BUFFER_TOO_SMALL;
    memcpy(out, data, len);
    return STATUS_SUCCESS;
}

static ULONG put_wide(uint8_t *buf, const char *s) /* UTF-16LE with NUL, returns bytes */
{
    ULONG n = 0;
    do {
        buf[2 * n] = (uint8_t)s[n];
        buf[2 * n + 1] = 0;
    } while (s[n++]);
    return 2 * n;
}

static int random_bytes(uint8_t *buf, size_t cb)
{
    for (size_t off = 0; off < cb;) {
        ssize_t r = getrandom(buf + off, cb - off, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return 0;
        off += (size_t)r;
    }
    return 1;
}

/* ---- providers ---------------------------------------------------------------------------- */
API(bcrypt, LONG, BCryptOpenAlgorithmProvider, (void **ph, const WCHAR *id, const WCHAR *impl, ULONG flags))
{
    if (!ph || !id)
        return STATUS_INVALID_PARAMETER;
    if (flags & ~(BCRYPT_PROV_DISPATCH | BCRYPT_ALG_HANDLE_HMAC_FLAG | BCRYPT_HASH_REUSABLE_FLAG))
        return STATUS_INVALID_PARAMETER;
    if (impl && !wide_ieq(impl, "Microsoft Primitive Provider")) {
        trace_wide("provider", impl);
        return STATUS_NOT_FOUND;
    }
    const struct alg_def *def = NULL;
    for (int i = 0; i < A_COUNT; i++)
        if (wide_ieq(id, defs[i].name))
            def = &defs[i];
    if (!def) {
        trace_wide("algorithm", id);
        return STATUS_NOT_FOUND;
    }
    if ((flags & BCRYPT_ALG_HANDLE_HMAC_FLAG) && def->kind != K_HASH)
        return STATUS_NOT_SUPPORTED;
    struct alg *a = calloc(1, sizeof *a);
    if (!a)
        return STATUS_NO_MEMORY;
    a->magic = MAGIC_ALG;
    a->def = def;
    a->hmac = !!(flags & BCRYPT_ALG_HANDLE_HMAC_FLAG);
    a->mode = def->kind == K_AES ? M_CBC : M_NA;
    *ph = a;
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptCloseAlgorithmProvider, (void *h, ULONG flags))
{
    (void)flags;
    struct alg *a = get_alg(h);
    if (!a || a->pseudo)
        return STATUS_INVALID_HANDLE;
    a->magic = 0;
    free(a);
    return STATUS_SUCCESS;
}

/* The system RNG; the entropy flag only mixes in what the caller put in the buffer, so it is
 * accepted and the buffer is simply overwritten. An RNG algorithm handle is required unless the
 * system-preferred RNG is asked for. */
API(bcrypt, LONG, BCryptGenRandom, (void *alg, BYTE *buf, ULONG cb, ULONG flags))
{
    if (flags & ~(BCRYPT_RNG_USE_ENTROPY_IN_BUFFER | BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        return STATUS_INVALID_PARAMETER;
    if (!(flags & BCRYPT_USE_SYSTEM_PREFERRED_RNG)) {
        struct alg *a = get_alg(alg);
        if (!a || a->def->kind != K_RNG)
            return STATUS_INVALID_HANDLE;
    }
    if (!buf && cb)
        return STATUS_INVALID_PARAMETER;
    return random_bytes(buf, cb) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/* ---- properties --------------------------------------------------------------------------- */
static LONG alg_property(const struct alg_def *def, int hmac, enum mode mode, const struct key *k, const WCHAR *prop,
                         UCHAR *out, ULONG cbout, ULONG *pcb)
{
    uint8_t buf[64];
    DWORD v;
    LENGTHS l;
    if (wide_eq(prop, "AlgorithmName"))
        return put(out, cbout, pcb, buf, put_wide(buf, def->name));
    switch (def->kind) {
    case K_HASH:
        if (wide_eq(prop, "HashDigestLength"))
            return v = def->hash->digest, put(out, cbout, pcb, &v, 4);
        if (wide_eq(prop, "HashBlockLength"))
            return v = def->hash->block, put(out, cbout, pcb, &v, 4);
        if (wide_eq(prop, "ObjectLength"))
            return v = sizeof(struct hash), put(out, cbout, pcb, &v, 4);
        if (wide_eq(prop, "IsKeyedHash"))
            return v = (DWORD)hmac, put(out, cbout, pcb, &v, 4);
        if (wide_eq(prop, "IsReusableHash"))
            return v = 1, put(out, cbout, pcb, &v, 4);
        break;
    case K_AES:
        if (wide_eq(prop, "BlockLength"))
            return v = 16, put(out, cbout, pcb, &v, 4);
        if (wide_eq(prop, "ChainingMode"))
            return put(out, cbout, pcb, buf, put_wide(buf, mode_names[mode]));
        if (!k && (wide_eq(prop, "ObjectLength") || wide_eq(prop, "KeyObjectLength")))
            return v = sizeof(struct key), put(out, cbout, pcb, &v, 4);
        if (!k && wide_eq(prop, "KeyLengths"))
            return l = (LENGTHS){128, 256, 64}, put(out, cbout, pcb, &l, sizeof l);
        if (k && (wide_eq(prop, "KeyLength") || wide_eq(prop, "KeyStrength")))
            return v = 8 * k->keylen, put(out, cbout, pcb, &v, 4);
        if (!k && wide_eq(prop, "AuthTagLength") && mode == M_GCM) /* not on a key */
            return l = (LENGTHS){12, 16, 1}, put(out, cbout, pcb, &l, sizeof l);
        break;
    case K_ECDH:
    case K_ECDSA: {
        unsigned bytes = aw_curve_bytes(aw_curve_get(def->curve));
        DWORD bits = bytes == 66 ? 521 : 8 * bytes;
        if (!k && (wide_eq(prop, "ObjectLength") || wide_eq(prop, "KeyObjectLength")))
            return v = sizeof(struct key), put(out, cbout, pcb, &v, 4);
        if (!k && wide_eq(prop, "KeyLengths"))
            return l = (LENGTHS){bits, bits, 0}, put(out, cbout, pcb, &l, sizeof l);
        if (k && (wide_eq(prop, "KeyLength") || wide_eq(prop, "KeyStrength")))
            return v = bits, put(out, cbout, pcb, &v, 4);
        if (def->kind == K_ECDSA && wide_eq(prop, "SignatureLength"))
            return v = 2 * bytes, put(out, cbout, pcb, &v, 4);
        break;
    }
    case K_RNG:
        break;
    }
    trace_wide("property", prop);
    return STATUS_NOT_SUPPORTED;
}

API(bcrypt, LONG, BCryptGetProperty, (void *h, const WCHAR *prop, UCHAR *out, ULONG cbout, ULONG *pcb, ULONG flags))
{
    (void)flags;
    if (!prop || !pcb)
        return STATUS_INVALID_PARAMETER;
    struct alg *a;
    struct hash *hs;
    struct key *k;
    if ((a = get_alg(h)))
        return alg_property(a->def, a->hmac, a->mode, NULL, prop, out, cbout, pcb);
    if ((hs = get_hash(h)))
        return alg_property(hs->def, hs->hmac, M_NA, NULL, prop, out, cbout, pcb);
    if ((k = get_key(h)))
        return alg_property(k->def, 0, k->mode, k, prop, out, cbout, pcb);
    return STATUS_INVALID_HANDLE;
}

API(bcrypt, LONG, BCryptSetProperty, (void *h, const WCHAR *prop, UCHAR *in, ULONG cbin, ULONG flags))
{
    (void)flags;
    if (!prop)
        return STATUS_INVALID_PARAMETER;
    struct alg *a = get_alg(h);
    struct key *k = a ? NULL : get_key(h);
    if (!a && !k)
        return get_hash(h) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_HANDLE;
    if (a && a->pseudo)
        return STATUS_INVALID_HANDLE;
    const struct alg_def *def = a ? a->def : k->def;
    if (def->kind == K_AES && wide_eq(prop, "ChainingMode")) {
        if (!in)
            return STATUS_INVALID_PARAMETER;
        for (int m = M_CBC; m <= M_GCM; m++)
            if (wide_eq_n(in, cbin, mode_names[m])) {
                if (a)
                    a->mode = (enum mode)m;
                else
                    k->mode = (enum mode)m;
                return STATUS_SUCCESS;
            }
        if (aw_debug) {
            WCHAR tmp[32] = {0};
            memcpy(tmp, in, cbin < sizeof tmp - 2 ? cbin : sizeof tmp - 2);
            trace_wide("chaining mode", tmp);
        }
        return STATUS_NOT_SUPPORTED;
    }
    trace_wide("settable property", prop);
    return STATUS_NOT_SUPPORTED;
}

/* ---- hashes ------------------------------------------------------------------------------- */
static void hash_restart(struct hash *h)
{
    if (h->hmac)
        aw_hmac_init(&h->hctx, h->def->hash, h->key, h->keylen);
    else
        h->def->hash->init(&h->ctx);
}

API(bcrypt, LONG, BCryptCreateHash, (void *alg, void **ph, UCHAR *obj, ULONG cbobj, UCHAR *secret, ULONG cbsecret,
                                     ULONG flags))
{
    (void)obj;
    (void)cbobj;
    struct alg *a = get_alg(alg);
    if (!a)
        return STATUS_INVALID_HANDLE;
    if (a->def->kind != K_HASH)
        return STATUS_NOT_SUPPORTED;
    if (!ph || (flags & ~BCRYPT_HASH_REUSABLE_FLAG) || (!secret && cbsecret))
        return STATUS_INVALID_PARAMETER;
    struct hash *h = calloc(1, sizeof *h);
    if (!h)
        return STATUS_NO_MEMORY;
    h->magic = MAGIC_HASH;
    h->def = a->def;
    h->hmac = a->hmac;
    if (h->hmac && cbsecret) {
        if (!(h->key = malloc(cbsecret))) {
            free(h);
            return STATUS_NO_MEMORY;
        }
        memcpy(h->key, secret, cbsecret);
        h->keylen = cbsecret;
    }
    hash_restart(h);
    *ph = h;
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptHashData, (void *hh, UCHAR *in, ULONG cb, ULONG flags))
{
    (void)flags;
    struct hash *h = get_hash(hh);
    if (!h)
        return STATUS_INVALID_HANDLE;
    if (!in && cb)
        return STATUS_INVALID_PARAMETER;
    if (h->hmac)
        aw_hmac_update(&h->hctx, in, cb);
    else
        h->def->hash->update(&h->ctx, in, cb);
    return STATUS_SUCCESS;
}

/* The digest size must be exact. The object starts over afterwards (as a reusable hash does). */
API(bcrypt, LONG, BCryptFinishHash, (void *hh, UCHAR *out, ULONG cb, ULONG flags))
{
    (void)flags;
    struct hash *h = get_hash(hh);
    if (!h)
        return STATUS_INVALID_HANDLE;
    if (!out || cb != h->def->hash->digest)
        return STATUS_INVALID_PARAMETER;
    if (h->hmac)
        aw_hmac_final(&h->hctx, out);
    else
        h->def->hash->final(&h->ctx, out);
    hash_restart(h);
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptDuplicateHash, (void *hh, void **ph, UCHAR *obj, ULONG cbobj, ULONG flags))
{
    (void)obj;
    (void)cbobj;
    (void)flags;
    struct hash *h = get_hash(hh);
    if (!h)
        return STATUS_INVALID_HANDLE;
    if (!ph)
        return STATUS_INVALID_PARAMETER;
    struct hash *d = malloc(sizeof *d);
    if (!d)
        return STATUS_NO_MEMORY;
    *d = *h;
    if (h->key) {
        if (!(d->key = malloc(h->keylen))) {
            free(d);
            return STATUS_NO_MEMORY;
        }
        memcpy(d->key, h->key, h->keylen);
    }
    *ph = d;
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptDestroyHash, (void *hh))
{
    struct hash *h = get_hash(hh);
    if (!h)
        return STATUS_INVALID_PARAMETER; /* not STATUS_INVALID_HANDLE, unlike the other calls */
    if (h->key) {
        memset(h->key, 0, h->keylen);
        free(h->key);
    }
    memset(h, 0, sizeof *h);
    free(h);
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptHash, (void *alg, UCHAR *secret, ULONG cbsecret, UCHAR *in, ULONG cbin, UCHAR *out, ULONG cbout))
{
    void *h;
    LONG st = __aw_bcrypt_BCryptCreateHash(alg, &h, NULL, 0, secret, cbsecret, 0);
    if (st)
        return st;
    if (!(st = __aw_bcrypt_BCryptHashData(h, in, cbin, 0)))
        st = __aw_bcrypt_BCryptFinishHash(h, out, cbout, 0);
    __aw_bcrypt_BCryptDestroyHash(h);
    return st;
}

/* ---- keys --------------------------------------------------------------------------------- */
static struct key *key_new(const struct alg *a)
{
    struct key *k = calloc(1, sizeof *k);
    if (!k)
        return NULL;
    k->magic = MAGIC_KEY;
    k->def = a->def;
    k->mode = a->mode;
    if (a->def->kind == K_ECDH || a->def->kind == K_ECDSA) {
        k->curve = aw_curve_get(a->def->curve);
        k->bytes = aw_curve_bytes(k->curve);
    }
    return k;
}

static LONG aes_key_new(const struct alg *a, void **pk, const UCHAR *secret, ULONG cb)
{
    if (!pk || !secret || (cb != 16 && cb != 24 && cb != 32))
        return STATUS_INVALID_PARAMETER;
    struct key *k = key_new(a);
    if (!k)
        return STATUS_NO_MEMORY;
    k->keylen = cb;
    memcpy(k->secret, secret, cb);
    aw_aes_expand(&k->aes, k->secret, (int)cb);
    *pk = k;
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptGenerateSymmetricKey, (void *alg, void **pk, UCHAR *obj, ULONG cbobj, UCHAR *secret,
                                               ULONG cbsecret, ULONG flags))
{
    (void)obj;
    (void)cbobj;
    (void)flags;
    struct alg *a = get_alg(alg);
    if (!a)
        return STATUS_INVALID_HANDLE;
    if (a->def->kind != K_AES)
        return STATUS_NOT_SUPPORTED;
    return aes_key_new(a, pk, secret, cbsecret > 32 ? 32 : cbsecret); /* a longer secret: its first 32 bytes */
}

API(bcrypt, LONG, BCryptImportKey, (void *alg, void *wrap, const WCHAR *type, void **pk, UCHAR *obj, ULONG cbobj,
                                    UCHAR *in, ULONG cbin, ULONG flags))
{
    (void)obj;
    (void)cbobj;
    (void)flags;
    struct alg *a = get_alg(alg);
    if (!a)
        return STATUS_INVALID_HANDLE;
    if (a->def->kind != K_AES)
        return STATUS_NOT_SUPPORTED;
    if (!type || !in)
        return STATUS_INVALID_PARAMETER;
    if (wrap)
        return STATUS_NOT_SUPPORTED;
    if (!wide_eq(type, "KeyDataBlob") && !wide_eq(type, "OpaqueKeyBlob")) {
        trace_wide("key blob", type);
        return STATUS_NOT_SUPPORTED;
    }
    ULONG hdr[3];
    if (cbin < sizeof hdr)
        return STATUS_INVALID_PARAMETER;
    memcpy(hdr, in, sizeof hdr);
    if (hdr[0] != BCRYPT_KEY_DATA_BLOB_MAGIC || hdr[1] != BCRYPT_KEY_DATA_BLOB_VERSION1 || hdr[2] > cbin - sizeof hdr)
        return STATUS_INVALID_PARAMETER;
    return aes_key_new(a, pk, in + sizeof hdr, hdr[2]);
}

static ULONG ecc_public_magic(const struct key *k)
{
    int i = k->def->curve;
    return k->def->kind == K_ECDH ? ECDH_PUBLIC_MAGIC(i) : ECDSA_PUBLIC_MAGIC(i);
}

API(bcrypt, LONG, BCryptExportKey, (void *hk, void *wrap, const WCHAR *type, UCHAR *out, ULONG cbout, ULONG *pcb,
                                    ULONG flags))
{
    (void)flags;
    struct key *k = get_key(hk);
    if (!k)
        return STATUS_INVALID_HANDLE;
    if (!type || !pcb)
        return STATUS_INVALID_PARAMETER;
    if (wrap)
        return STATUS_NOT_SUPPORTED;
    uint8_t blob[8 + 3 * AW_ECC_MAX_BYTES];
    ULONG hdr[3], len;
    if (k->def->kind == K_AES) {
        if (!wide_eq(type, "KeyDataBlob") && !wide_eq(type, "OpaqueKeyBlob")) {
            trace_wide("key blob", type);
            return STATUS_NOT_SUPPORTED;
        }
        hdr[0] = BCRYPT_KEY_DATA_BLOB_MAGIC;
        hdr[1] = BCRYPT_KEY_DATA_BLOB_VERSION1;
        hdr[2] = k->keylen;
        memcpy(blob, hdr, sizeof hdr);
        memcpy(blob + sizeof hdr, k->secret, k->keylen);
        len = sizeof hdr + k->keylen;
    } else {
        int priv;
        if (wide_eq(type, "ECCPUBLICBLOB") || wide_eq(type, "PUBLICBLOB"))
            priv = 0;
        else if (wide_eq(type, "ECCPRIVATEBLOB") || wide_eq(type, "PRIVATEBLOB"))
            priv = 1;
        else {
            trace_wide("key blob", type);
            return STATUS_NOT_SUPPORTED;
        }
        if (!k->finalized)
            return STATUS_INVALID_HANDLE;
        if (priv && !k->has_private)
            return STATUS_INVALID_PARAMETER;
        hdr[0] = priv ? PRIVATE_OF(ecc_public_magic(k)) : ecc_public_magic(k);
        hdr[1] = k->bytes;
        memcpy(blob, hdr, 8);
        memcpy(blob + 8, k->x, k->bytes);
        memcpy(blob + 8 + k->bytes, k->y, k->bytes);
        if (priv)
            memcpy(blob + 8 + 2 * k->bytes, k->d, k->bytes);
        len = 8 + (priv ? 3 : 2) * k->bytes;
    }
    LONG st = put(out, cbout, pcb, blob, len);
    memset(blob, 0, sizeof blob);
    return st;
}

static int ecc_alg(const struct alg *a) { return a->def->kind == K_ECDH || a->def->kind == K_ECDSA; }

API(bcrypt, LONG, BCryptGenerateKeyPair, (void *alg, void **pk, ULONG bits, ULONG flags))
{
    (void)flags;
    struct alg *a = get_alg(alg);
    if (!a)
        return STATUS_INVALID_HANDLE;
    if (!ecc_alg(a))
        return STATUS_NOT_SUPPORTED;
    unsigned bytes = aw_curve_bytes(aw_curve_get(a->def->curve));
    if (!pk || bits != (bytes == 66 ? 521u : 8 * bytes))
        return STATUS_INVALID_PARAMETER;
    struct key *k = key_new(a);
    if (!k)
        return STATUS_NO_MEMORY;
    *pk = k;
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptFinalizeKeyPair, (void *hk, ULONG flags))
{
    (void)flags;
    struct key *k = get_key(hk);
    if (!k)
        return STATUS_INVALID_HANDLE;
    if (!k->curve || k->finalized)
        return STATUS_INVALID_HANDLE;
    if (!aw_ecc_keygen(k->curve, k->d, k->x, k->y))
        return STATUS_UNSUCCESSFUL;
    k->finalized = k->has_private = 1;
    return STATUS_SUCCESS;
}

/* ECCPUBLICBLOB / ECCPRIVATEBLOB (BCRYPT_ECCKEY_BLOB, then X, Y and for a private key d). The magic
 * must name the algorithm and its curve: an ECDH blob does not import into ECDSA, nor the reverse. */
API(bcrypt, LONG, BCryptImportKeyPair, (void *alg, void *wrap, const WCHAR *type, void **pk, UCHAR *in, ULONG cbin,
                                        ULONG flags))
{
    (void)flags;
    struct alg *a = get_alg(alg);
    if (!a)
        return STATUS_INVALID_HANDLE;
    if (!type || !pk || !in)
        return STATUS_INVALID_PARAMETER;
    if (!ecc_alg(a)) {
        trace_wide("key pair blob", type);
        return STATUS_NOT_SUPPORTED;
    }
    if (wrap)
        return STATUS_NOT_SUPPORTED;
    int priv;
    if (wide_eq(type, "ECCPUBLICBLOB") || wide_eq(type, "PUBLICBLOB"))
        priv = 0;
    else if (wide_eq(type, "ECCPRIVATEBLOB") || wide_eq(type, "PRIVATEBLOB"))
        priv = 1;
    else {
        trace_wide("key pair blob", type);
        return STATUS_NOT_SUPPORTED;
    }
    const aw_curve *c = aw_curve_get(a->def->curve);
    ULONG bytes = aw_curve_bytes(c), hdr[2];
    if (cbin < 8)
        return STATUS_INVALID_PARAMETER;
    memcpy(hdr, in, 8);
    ULONG magic = a->def->kind == K_ECDH ? ECDH_PUBLIC_MAGIC(a->def->curve) : ECDSA_PUBLIC_MAGIC(a->def->curve);
    if (priv)
        magic = PRIVATE_OF(magic);
    if (hdr[0] != magic || hdr[1] != bytes || cbin < 8 + (priv ? 3 : 2) * bytes)
        return STATUS_INVALID_PARAMETER;
    struct key *k = key_new(a);
    if (!k)
        return STATUS_NO_MEMORY;
    memcpy(k->x, in + 8, bytes);
    memcpy(k->y, in + 8 + bytes, bytes);
    LONG st = STATUS_SUCCESS;
    if (priv) {
        uint8_t px[AW_ECC_MAX_BYTES], py[AW_ECC_MAX_BYTES];
        memcpy(k->d, in + 8 + 2 * bytes, bytes);
        if (!aw_ecc_public(c, k->d, px, py))
            st = STATUS_INVALID_PARAMETER;
        else {
            uint8_t any = 0;
            for (ULONG i = 0; i < bytes; i++)
                any |= k->x[i] | k->y[i];
            if (!any) { /* public part left out: computed */
                memcpy(k->x, px, bytes);
                memcpy(k->y, py, bytes);
            } else if (memcmp(px, k->x, bytes) || memcmp(py, k->y, bytes)) {
                st = STATUS_INVALID_PARAMETER;
            }
        }
        k->has_private = 1;
    } else if (!aw_ecc_point_valid(c, k->x, k->y)) {
        st = STATUS_INVALID_PARAMETER;
    }
    if (st) {
        memset(k, 0, sizeof *k);
        free(k);
        return st;
    }
    k->finalized = 1;
    *pk = k;
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptDestroyKey, (void *hk))
{
    struct key *k = get_key(hk);
    if (!k)
        return STATUS_INVALID_HANDLE;
    memset(k, 0, sizeof *k);
    free(k);
    return STATUS_SUCCESS;
}

/* ---- symmetric encryption ----------------------------------------------------------------- */
static LONG gcm_check(const void *padinfo, const AUTH_INFO **pai)
{
    const AUTH_INFO *ai = padinfo;
    if (!ai || ai->cbSize < sizeof *ai || ai->dwInfoVersion != 1)
        return STATUS_INVALID_PARAMETER;
    if (ai->dwFlags & BCRYPT_AUTH_MODE_CHAIN_CALLS_FLAG) {
        TRACE("bcrypt: chained authenticated-mode calls not provided");
        return STATUS_NOT_SUPPORTED;
    }
    if (!ai->pbNonce || ai->cbNonce != 12 || !ai->pbTag || ai->cbTag < 12 || ai->cbTag > 16 ||
        (!ai->pbAuthData && ai->cbAuthData))
        return STATUS_INVALID_PARAMETER;
    *pai = ai;
    return STATUS_SUCCESS;
}

/* ECB / CBC over whole blocks with the key's chaining state; in and out may be the same buffer */
static void aes_blocks(struct key *k, int enc, const UCHAR *in, UCHAR *out, ULONG len)
{
    uint8_t blk[16], prev[16];
    for (ULONG o = 0; o < len; o += 16) {
        memcpy(blk, in + o, 16);
        if (enc) {
            if (k->mode == M_CBC)
                for (int i = 0; i < 16; i++)
                    blk[i] ^= k->iv[i];
            aw_aes_encrypt_block(&k->aes, blk, out + o);
            if (k->mode == M_CBC)
                memcpy(k->iv, out + o, 16);
        } else {
            memcpy(prev, blk, 16);
            aw_aes_decrypt_block(&k->aes, blk, out + o);
            if (k->mode == M_CBC) {
                for (int i = 0; i < 16; i++)
                    out[o + i] ^= k->iv[i];
                memcpy(k->iv, prev, 16);
            }
        }
    }
}

static LONG gcm_crypt(int enc, struct key *k, UCHAR *in, ULONG cbin, void *padinfo, UCHAR *out, ULONG cbout,
                      ULONG *pcb, ULONG flags)
{
    const AUTH_INFO *ai;
    *pcb = cbin;
    if (flags & BCRYPT_BLOCK_PADDING) { /* refused, after the size check of a padded mode */
        *pcb = (cbin / 16 + 1) * 16;
        return out && cbout < *pcb ? STATUS_BUFFER_TOO_SMALL : STATUS_INVALID_PARAMETER;
    }
    LONG st = gcm_check(padinfo, &ai);
    if (st)
        return st;
    if (!out)
        return STATUS_SUCCESS;
    if (cbout < cbin)
        return STATUS_BUFFER_TOO_SMALL;
    uint8_t tag[16];
    if (enc) {
        aw_aes_gcm(&k->aes, 1, ai->pbNonce, 12, ai->pbAuthData, ai->cbAuthData, in, out, cbin, tag);
        memcpy(ai->pbTag, tag, ai->cbTag);
        return STATUS_SUCCESS;
    }
    UCHAR *tmp = malloc(cbin ? cbin : 1);
    if (!tmp)
        return STATUS_NO_MEMORY;
    aw_aes_gcm(&k->aes, 0, ai->pbNonce, 12, ai->pbAuthData, ai->cbAuthData, in, tmp, cbin, tag);
    uint8_t diff = 0;
    for (ULONG i = 0; i < ai->cbTag; i++)
        diff |= tag[i] ^ ai->pbTag[i];
    if (!diff) /* no plaintext is released when the tag does not match */
        memcpy(out, tmp, cbin);
    memset(tmp, 0, cbin);
    free(tmp);
    return diff ? STATUS_AUTH_TAG_MISMATCH : STATUS_SUCCESS;
}

/* ECB and CBC, as Windows does them: *pcb starts as the input size and is reported on failure too;
 * the key holds the CBC chaining state, which every call advances. A caller's IV is loaded into it
 * first and receives the final state; with no IV the call continues from the previous one. ECB
 * takes no IV. A padded decryption first needs room for all but the last block, then for the
 * plaintext. A failed call leaves the chaining state as it was. */
static LONG crypt_common(int enc, void *hk, UCHAR *in, ULONG cbin, void *padinfo, UCHAR *iv, ULONG cbiv, UCHAR *out,
                         ULONG cbout, ULONG *pcb, ULONG flags)
{
    struct key *k = get_key(hk);
    if (!k)
        return STATUS_INVALID_HANDLE;
    if (k->def->kind != K_AES)
        return STATUS_NOT_SUPPORTED;
    if (!pcb || (!in && cbin))
        return STATUS_INVALID_PARAMETER;
    if (k->mode == M_GCM)
        return gcm_crypt(enc, k, in, cbin, padinfo, out, cbout, pcb, flags);

    *pcb = cbin;
    if (flags & ~BCRYPT_BLOCK_PADDING)
        return STATUS_INVALID_PARAMETER;
    int pad = !!(flags & BCRYPT_BLOCK_PADDING);
    if (cbin % 16 && (!enc || !pad))
        return STATUS_INVALID_BUFFER_SIZE;
    if (iv && (k->mode == M_ECB || cbiv != 16))
        return STATUS_INVALID_PARAMETER;
    ULONG need = enc && pad ? (cbin / 16 + 1) * 16 : cbin;
    *pcb = need;
    if (!out)
        return STATUS_SUCCESS;
    if (cbout < (!enc && pad ? (cbin >= 16 ? cbin - 16 : 0) : need))
        return STATUS_BUFFER_TOO_SMALL;
    if (!enc && pad && !cbin)
        return STATUS_DATA_ERROR;

    uint8_t saved[16];
    memcpy(saved, k->iv, 16);
    if (iv)
        memcpy(k->iv, iv, 16);
    LONG st = STATUS_SUCCESS;
    if (enc) {
        ULONG whole = cbin & ~15u;
        aes_blocks(k, 1, in, out, whole);
        if (pad) {
            uint8_t last[16];
            ULONG rest = cbin - whole;
            memcpy(last, in + whole, rest);
            memset(last + rest, (int)(16 - rest), 16 - rest);
            aes_blocks(k, 1, last, out + whole, 16);
        }
    } else if (!pad) {
        aes_blocks(k, 0, in, out, cbin);
    } else {
        UCHAR *tmp = malloc(cbin);
        if (!tmp) {
            memcpy(k->iv, saved, 16);
            return STATUS_NO_MEMORY;
        }
        aes_blocks(k, 0, in, tmp, cbin);
        UCHAR p = tmp[cbin - 1];
        int bad = p < 1 || p > 16;
        for (ULONG i = 0; !bad && i < p; i++)
            bad = tmp[cbin - 1 - i] != p;
        if (bad)
            st = STATUS_DATA_ERROR;
        else {
            *pcb = cbin - p;
            if (cbout < cbin - p)
                st = STATUS_BUFFER_TOO_SMALL;
            else
                memcpy(out, tmp, cbin - p);
        }
        memset(tmp, 0, cbin);
        free(tmp);
    }
    if (st)
        memcpy(k->iv, saved, 16);
    else if (iv)
        memcpy(iv, k->iv, 16);
    return st;
}

API(bcrypt, LONG, BCryptEncrypt, (void *hk, UCHAR *in, ULONG cbin, void *padinfo, UCHAR *iv, ULONG cbiv, UCHAR *out,
                                  ULONG cbout, ULONG *pcb, ULONG flags))
{
    return crypt_common(1, hk, in, cbin, padinfo, iv, cbiv, out, cbout, pcb, flags);
}

API(bcrypt, LONG, BCryptDecrypt, (void *hk, UCHAR *in, ULONG cbin, void *padinfo, UCHAR *iv, ULONG cbiv, UCHAR *out,
                                  ULONG cbout, ULONG *pcb, ULONG flags))
{
    return crypt_common(0, hk, in, cbin, padinfo, iv, cbiv, out, cbout, pcb, flags);
}

/* ---- signatures --------------------------------------------------------------------------- */
API(bcrypt, LONG, BCryptSignHash, (void *hk, void *padinfo, UCHAR *hash, ULONG cbhash, UCHAR *out, ULONG cbout,
                                   ULONG *pcb, ULONG flags))
{
    (void)padinfo;
    (void)flags;
    struct key *k = get_key(hk);
    if (!k)
        return STATUS_INVALID_HANDLE;
    if (k->def->kind != K_ECDSA)
        return STATUS_NOT_SUPPORTED;
    if (!pcb || !hash || !cbhash)
        return STATUS_INVALID_PARAMETER;
    if (!k->finalized || !k->has_private)
        return STATUS_INVALID_HANDLE;
    *pcb = 2 * k->bytes;
    if (!out)
        return STATUS_SUCCESS;
    if (cbout < 2 * k->bytes)
        return STATUS_BUFFER_TOO_SMALL;
    return aw_ecc_sign(k->curve, k->d, hash, cbhash, out, out + k->bytes) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/* signature: r then s, each as long as a coordinate */
API(bcrypt, LONG, BCryptVerifySignature, (void *hk, void *padinfo, UCHAR *hash, ULONG cbhash, UCHAR *sig, ULONG cbsig,
                                          ULONG flags))
{
    (void)padinfo;
    (void)flags;
    struct key *k = get_key(hk);
    if (!k)
        return STATUS_INVALID_HANDLE;
    if (k->def->kind != K_ECDSA)
        return STATUS_NOT_SUPPORTED;
    if (!hash || !cbhash || !sig)
        return STATUS_INVALID_PARAMETER;
    if (!k->finalized)
        return STATUS_INVALID_HANDLE;
    if (cbsig != 2 * k->bytes)
        return STATUS_INVALID_SIGNATURE;
    return aw_ecc_verify(k->curve, k->x, k->y, hash, cbhash, sig, sig + k->bytes) ? STATUS_SUCCESS
                                                                                 : STATUS_INVALID_SIGNATURE;
}

/* ---- key agreement ------------------------------------------------------------------------ */
API(bcrypt, LONG, BCryptSecretAgreement, (void *hpriv, void *hpub, void **psecret, ULONG flags))
{
    (void)flags;
    struct key *priv = get_key(hpriv), *pub = get_key(hpub);
    if (!priv || !pub)
        return STATUS_INVALID_HANDLE;
    if (priv->def->kind != K_ECDH || pub->def->kind != K_ECDH)
        return STATUS_NOT_SUPPORTED;
    if (!psecret || priv->curve != pub->curve || !priv->has_private || !priv->finalized || !pub->finalized)
        return STATUS_INVALID_PARAMETER;
    struct secret *s = calloc(1, sizeof *s);
    if (!s)
        return STATUS_NO_MEMORY;
    s->magic = MAGIC_SECRET;
    s->len = priv->bytes;
    if (!aw_ecc_ecdh(priv->curve, priv->d, pub->x, pub->y, s->z)) {
        free(s);
        return STATUS_INVALID_PARAMETER;
    }
    *psecret = s;
    return STATUS_SUCCESS;
}

API(bcrypt, LONG, BCryptDestroySecret, (void *hs))
{
    struct secret *s = get_secret(hs);
    if (!s)
        return STATUS_INVALID_HANDLE;
    memset(s, 0, sizeof *s);
    free(s);
    return STATUS_SUCCESS;
}

static void hash_buffers(const aw_hash_alg *alg, aw_hash_ctx *ctx, const BCryptBufferDesc *params, ULONG type)
{
    for (ULONG i = 0; params && params->pBuffers && i < params->cBuffers; i++) {
        const BCryptBuffer *b = &params->pBuffers[i];
        if (b->BufferType == type && b->pvBuffer)
            alg->update(ctx, b->pvBuffer, b->cbBuffer);
    }
}

/* HASH: hash(prepend || Z || append), SHA1 unless KDF_HASH_ALGORITHM names another, Z big-endian.
 * TRUNCATE: the raw secret, little-endian as Windows gives it. The result is cut to cbout. */
API(bcrypt, LONG, BCryptDeriveKey, (void *hs, const WCHAR *kdf, BCryptBufferDesc *params, UCHAR *out, ULONG cbout,
                                    ULONG *pcb, ULONG flags))
{
    (void)flags;
    struct secret *s = get_secret(hs);
    if (!s)
        return STATUS_INVALID_HANDLE;
    if (!kdf || !pcb)
        return STATUS_INVALID_PARAMETER;
    uint8_t res[AW_HASH_MAX_DIGEST > AW_ECC_MAX_BYTES ? AW_HASH_MAX_DIGEST : AW_ECC_MAX_BYTES];
    ULONG len;
    if (wide_eq(kdf, "TRUNCATE")) {
        for (ULONG i = 0; i < s->len; i++)
            res[i] = s->z[s->len - 1 - i];
        len = s->len;
    } else if (wide_eq(kdf, "HASH")) {
        const aw_hash_alg *alg = &aw_hash_sha1;
        for (ULONG i = 0; params && params->pBuffers && i < params->cBuffers; i++) {
            const BCryptBuffer *b = &params->pBuffers[i];
            if (b->BufferType == KDF_HASH_ALGORITHM) {
                if (!b->pvBuffer)
                    return STATUS_INVALID_PARAMETER;
                int found = 0;
                for (int j = A_MD5; j <= A_SHA512; j++)
                    if (wide_eq_n(b->pvBuffer, b->cbBuffer, defs[j].name)) {
                        alg = defs[j].hash;
                        found = 1;
                    }
                if (!found)
                    return STATUS_NOT_SUPPORTED;
            } else if (b->BufferType != KDF_SECRET_PREPEND && b->BufferType != KDF_SECRET_APPEND) {
                TRACE("bcrypt: HASH KDF parameter %u not provided", b->BufferType);
                return STATUS_NOT_SUPPORTED;
            }
        }
        aw_hash_ctx ctx;
        alg->init(&ctx);
        hash_buffers(alg, &ctx, params, KDF_SECRET_PREPEND); /* several are concatenated in order */
        alg->update(&ctx, s->z, s->len);
        hash_buffers(alg, &ctx, params, KDF_SECRET_APPEND);
        alg->final(&ctx, res);
        len = alg->digest;
    } else {
        trace_wide("KDF", kdf);
        return STATUS_NOT_SUPPORTED;
    }
    if (!out) {
        *pcb = len;
        return STATUS_SUCCESS;
    }
    *pcb = cbout < len ? cbout : len;
    memcpy(out, res, *pcb);
    memset(res, 0, sizeof res);
    return STATUS_SUCCESS;
}
