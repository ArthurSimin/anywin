/* anywin runtime - advapi32 CryptoAPI keys and symmetric encryption.
 *
 * Builds on the provider and hash handles of stk_advapi.c.  Keys are small-integer handles over a
 * table (a stale or forged handle fails cleanly).  Algorithms, all self-contained C:
 *   - AES-128 / AES-192 / AES-256 with CBC (the CryptoAPI default, zero IV) or ECB, PKCS#7 padding
 *     applied on the Final call, IV chained across calls and reset after Final;
 *   - RC4 (key state kept across calls, reset after Final).
 * What PROV_RSA_FULL / PROV_RSA_AES also offer but is not provided: RSA keys (AT_KEYEXCHANGE,
 * AT_SIGNATURE, CALG_RSA_*), RC2, DES, 3DES, DSS/DH keys, CFB/OFB/CTS modes and HMAC-keyed hashes.
 * They fail with NTE_BAD_ALGID (or NTE_BAD_FLAGS for an unsupported mode), as a provider that does
 * not implement them would.
 * Also here, because key material is useless without them: CryptImportKey / CryptExportKey
 * (PLAINTEXTKEYBLOB only), CryptDeriveKey (from a hash, MD5 / SHA-1 / SHA-256), CryptSetKeyParam,
 * CryptGetKeyParam and CryptDuplicateKey. */
#include "aw.h"
#include <errno.h>
#include <pthread.h>
#include <sys/random.h>

#define NTE_BAD_UID ((DWORD)0x80090001)
#define NTE_BAD_KEY ((DWORD)0x80090003)
#define NTE_BAD_LEN ((DWORD)0x80090004)
#define NTE_BAD_DATA ((DWORD)0x80090005)
#define NTE_BAD_TYPE ((DWORD)0x8009000A)
#define NTE_BAD_KEY_STATE ((DWORD)0x8009000B)
#define NTE_BAD_ALGID ((DWORD)0x80090008)
#define NTE_BAD_FLAGS ((DWORD)0x80090009)
#define NTE_NO_MEMORY ((DWORD)0x8009000E)
#define NTE_FAIL ((DWORD)0x80090020)
#define ERR_MORE_DATA 234
#define ERR_INVALID_PARAMETER 87

#define CALG_RC4 0x6801
#define CALG_AES_128 0x660E
#define CALG_AES_192 0x660F
#define CALG_AES_256 0x6610

#define CRYPT_EXPORTABLE 0x1
#define CRYPT_CREATE_SALT 0x4
#define CRYPT_NO_SALT 0x10

#define PLAINTEXTKEYBLOB 0x8

#define KP_IV 1
#define KP_SALT 2
#define KP_PADDING 3
#define KP_MODE 4
#define KP_MODE_BITS 5
#define KP_PERMISSIONS 6
#define KP_ALGID 7
#define KP_BLOCKLEN 8
#define KP_KEYLEN 9
#define KP_EFFECTIVE_KEYLEN 19

#define CRYPT_MODE_CBC 1
#define CRYPT_MODE_ECB 2
#define PKCS5_PADDING 1

#define HP_ALGID 1
#define HP_HASHVAL 2
#define HP_HASHSIZE 4

int aw_crypt_prov_ok(ULONG_PTR h); /* stk_advapi.c */
BOOL WINAPI __aw_advapi32_CryptCreateHash(ULONG_PTR prov, DWORD alg, ULONG_PTR key, DWORD flags, ULONG_PTR *phash);
BOOL WINAPI __aw_advapi32_CryptHashData(ULONG_PTR hash, const BYTE *data, DWORD len, DWORD flags);
BOOL WINAPI __aw_advapi32_CryptGetHashParam(ULONG_PTR hash, DWORD param, BYTE *data, DWORD *plen, DWORD flags);
BOOL WINAPI __aw_advapi32_CryptDestroyHash(ULONG_PTR hash);

/* ---- AES ----------------------------------------------------------------------------- */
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

typedef struct {
    uint8_t rk[16 * 15];
    int nr;
} aes_key;

static void aes_expand(aes_key *k, const uint8_t *key, int keylen)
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

static void aes_encrypt_block(const aes_key *k, const uint8_t in[16], uint8_t out[16])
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

static void aes_decrypt_block(const aes_key *k, const uint8_t in[16], uint8_t out[16])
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

/* ---- keys ----------------------------------------------------------------------------- */
#define MAX_KEY 1024
#define KEY_TAG 0x4B45000ull

typedef struct {
    DWORD alg;
    DWORD flags;           /* CRYPT_EXPORTABLE */
    DWORD mode, padding;
    int stream;            /* RC4 */
    int keylen;            /* bytes */
    uint8_t key[256];
    aes_key aes;
    uint8_t iv[16], chain[16];
    uint8_t s[256];        /* RC4 state */
    uint8_t i, j;
} key_obj;

static key_obj *keys[MAX_KEY];
static pthread_mutex_t key_lock = PTHREAD_MUTEX_INITIALIZER;

static BOOL cfail(DWORD e)
{
    aw_set_last_error(e);
    return FALSE;
}

static key_obj *key_get(ULONG_PTR h)
{
    if (h < KEY_TAG + 0x10 || (h - KEY_TAG) % 0x10)
        return NULL;
    uint64_t i = (h - KEY_TAG) / 0x10 - 1;
    return i < MAX_KEY ? keys[i] : NULL;
}

static int key_install(key_obj *k, ULONG_PTR *out)
{
    int slot = -1;
    pthread_mutex_lock(&key_lock);
    for (int i = 0; i < MAX_KEY; i++)
        if (!keys[i]) {
            keys[i] = k;
            slot = i;
            break;
        }
    pthread_mutex_unlock(&key_lock);
    if (slot < 0)
        return 0;
    *out = (ULONG_PTR)(KEY_TAG + 0x10 * (uint64_t)(slot + 1));
    return 1;
}

static void rc4_reset(key_obj *k)
{
    for (int i = 0; i < 256; i++)
        k->s[i] = (uint8_t)i;
    int j = 0;
    for (int i = 0; i < 256; i++) {
        j = (j + k->s[i] + k->key[i % k->keylen]) & 255;
        uint8_t t = k->s[i];
        k->s[i] = k->s[j];
        k->s[j] = t;
    }
    k->i = k->j = 0;
}

/* the key bytes are in k->key: build the cipher state */
static void key_setup(key_obj *k)
{
    if (k->stream) {
        rc4_reset(k);
    } else {
        aes_expand(&k->aes, k->key, k->keylen);
        memset(k->iv, 0, 16);
        memset(k->chain, 0, 16);
    }
}

static int alg_keylen(DWORD alg, DWORD bits_hint)
{
    switch (alg) {
    case CALG_AES_128: return 16;
    case CALG_AES_192: return 24;
    case CALG_AES_256: return 32;
    case CALG_RC4: {
        int n = bits_hint ? (int)(bits_hint / 8) : 16; /* 128 bits unless asked */
        return n >= 1 && n <= 256 ? n : 0;
    }
    }
    return 0;
}

static key_obj *key_new(DWORD alg, const uint8_t *material, int keylen, DWORD flags)
{
    key_obj *k = calloc(1, sizeof *k);
    if (!k)
        return NULL;
    k->alg = alg;
    k->flags = flags & CRYPT_EXPORTABLE;
    k->stream = alg == CALG_RC4;
    k->keylen = keylen;
    k->mode = CRYPT_MODE_CBC;
    k->padding = PKCS5_PADDING;
    memcpy(k->key, material, (size_t)keylen);
    key_setup(k);
    return k;
}

static int is_supported_alg(DWORD alg) { return alg_keylen(alg, 0) != 0; }

API(advapi32, BOOL, CryptGenKey, (ULONG_PTR prov, DWORD alg, DWORD flags, ULONG_PTR *phkey))
{
    if (!aw_crypt_prov_ok(prov))
        return cfail(NTE_BAD_UID);
    if (!phkey)
        return cfail(ERR_INVALID_PARAMETER);
    if (!is_supported_alg(alg))
        return cfail(NTE_BAD_ALGID); /* RSA, RC2, DES, 3DES, DSS: not provided */
    DWORD bits = flags >> 16;
    int keylen = alg_keylen(alg, alg == CALG_RC4 ? bits : 0);
    if (!keylen || (alg != CALG_RC4 && bits && bits != (DWORD)keylen * 8))
        return cfail(NTE_BAD_FLAGS);
    uint8_t material[256];
    for (int got = 0; got < keylen;) {
        ssize_t r = getrandom(material + got, (size_t)(keylen - got), 0);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return cfail(NTE_FAIL);
        }
        got += (int)r;
    }
    key_obj *k = key_new(alg, material, keylen, flags);
    memset(material, 0, sizeof material);
    if (!k)
        return cfail(NTE_NO_MEMORY);
    if (!key_install(k, phkey)) {
        free(k);
        return cfail(NTE_NO_MEMORY);
    }
    return TRUE;
}

API(advapi32, BOOL, CryptDestroyKey, (ULONG_PTR hkey))
{
    key_obj *k = NULL;
    if (hkey >= KEY_TAG + 0x10 && !((hkey - KEY_TAG) % 0x10)) {
        uint64_t i = (hkey - KEY_TAG) / 0x10 - 1;
        if (i < MAX_KEY) {
            pthread_mutex_lock(&key_lock);
            k = keys[i];
            keys[i] = NULL;
            pthread_mutex_unlock(&key_lock);
        }
    }
    if (!k)
        return cfail(NTE_BAD_KEY);
    memset(k, 0, sizeof *k); /* key material does not linger in freed memory */
    free(k);
    return TRUE;
}

API(advapi32, BOOL, CryptDuplicateKey, (ULONG_PTR hkey, DWORD *reserved, DWORD flags, ULONG_PTR *phkey))
{
    key_obj *k = key_get(hkey);
    if (!k)
        return cfail(NTE_BAD_KEY);
    if (reserved || flags || !phkey)
        return cfail(ERR_INVALID_PARAMETER);
    key_obj *c = malloc(sizeof *c);
    if (!c)
        return cfail(NTE_NO_MEMORY);
    memcpy(c, k, sizeof *c);
    if (!key_install(c, phkey)) {
        free(c);
        return cfail(NTE_NO_MEMORY);
    }
    return TRUE;
}

/* ---- import / export / derive -------------------------------------------------------- */
API(advapi32, BOOL, CryptImportKey,
    (ULONG_PTR prov, const BYTE *blob, DWORD len, ULONG_PTR pubkey, DWORD flags, ULONG_PTR *phkey))
{
    (void)pubkey;
    if (!aw_crypt_prov_ok(prov))
        return cfail(NTE_BAD_UID);
    if (!blob || !phkey)
        return cfail(ERR_INVALID_PARAMETER);
    if (len < 12)
        return cfail(NTE_BAD_DATA);
    if (blob[0] != PLAINTEXTKEYBLOB) /* SIMPLEBLOB / PRIVATEKEYBLOB need RSA */
        return cfail(NTE_BAD_TYPE);
    DWORD alg, n;
    memcpy(&alg, blob + 4, 4);
    memcpy(&n, blob + 8, 4);
    if (n > len - 12)
        return cfail(NTE_BAD_DATA);
    if (!is_supported_alg(alg))
        return cfail(NTE_BAD_ALGID);
    if (alg == CALG_RC4 ? (n < 1 || n > 256) : (int)n != alg_keylen(alg, 0))
        return cfail(NTE_BAD_DATA);
    key_obj *k = key_new(alg, blob + 12, (int)n, flags);
    if (!k)
        return cfail(NTE_NO_MEMORY);
    if (!key_install(k, phkey)) {
        free(k);
        return cfail(NTE_NO_MEMORY);
    }
    return TRUE;
}

API(advapi32, BOOL, CryptExportKey,
    (ULONG_PTR hkey, ULONG_PTR expkey, DWORD type, DWORD flags, BYTE *data, DWORD *plen))
{
    key_obj *k = key_get(hkey);
    if (!k)
        return cfail(NTE_BAD_KEY);
    if (!plen || flags)
        return cfail(ERR_INVALID_PARAMETER);
    if (type != PLAINTEXTKEYBLOB || expkey)
        return cfail(NTE_BAD_TYPE); /* wrapping needs an RSA key */
    if (!(k->flags & CRYPT_EXPORTABLE))
        return cfail(NTE_BAD_KEY_STATE);
    DWORD need = 12 + (DWORD)k->keylen;
    if (!data) {
        *plen = need;
        return TRUE;
    }
    if (*plen < need) {
        *plen = need;
        return cfail(ERR_MORE_DATA);
    }
    data[0] = PLAINTEXTKEYBLOB;
    data[1] = 2; /* CUR_BLOB_VERSION */
    data[2] = data[3] = 0;
    DWORD n = (DWORD)k->keylen;
    memcpy(data + 4, &k->alg, 4);
    memcpy(data + 8, &n, 4);
    memcpy(data + 12, k->key, n);
    *plen = need;
    return TRUE;
}

/* CryptoAPI derivation: the hash value is the key when long enough, otherwise it is stretched with
 * the 0x36 / 0x5C pad construction of the PKCS #12 style "CryptDeriveKey" (MSDN). The hash handle
 * is finalised (its digest is read); salts are not used. */
API(advapi32, BOOL, CryptDeriveKey, (ULONG_PTR prov, DWORD alg, ULONG_PTR hash, DWORD flags, ULONG_PTR *phkey))
{
    if (!aw_crypt_prov_ok(prov))
        return cfail(NTE_BAD_UID);
    if (!phkey)
        return cfail(ERR_INVALID_PARAMETER);
    if (!is_supported_alg(alg))
        return cfail(NTE_BAD_ALGID);
    DWORD bits = flags >> 16;
    int keylen = alg_keylen(alg, alg == CALG_RC4 ? bits : 0);
    if (!keylen || (alg == CALG_RC4 && keylen > 16)) /* the providers derive RC4 keys of at most 128 bits */
        return cfail(NTE_BAD_FLAGS);
    uint8_t hv[64];
    DWORD hlen = sizeof hv, halg = 0, alen = 4;
    if (!__aw_advapi32_CryptGetHashParam(hash, HP_ALGID, (BYTE *)&halg, &alen, 0))
        return FALSE; /* last error already set (NTE_BAD_HASH) */
    if (!__aw_advapi32_CryptGetHashParam(hash, HP_HASHVAL, hv, &hlen, 0))
        return FALSE;
    uint8_t material[128];
    if ((int)hlen >= keylen) {
        memcpy(material, hv, (size_t)keylen);
    } else {
        int outn = 0;
        for (int pass = 0; pass < 2 && outn < keylen; pass++) {
            uint8_t buf[64];
            memset(buf, pass ? 0x5C : 0x36, sizeof buf);
            for (DWORD i = 0; i < hlen && i < 64; i++)
                buf[i] ^= hv[i];
            ULONG_PTR h2;
            if (!__aw_advapi32_CryptCreateHash(prov, halg, 0, 0, &h2))
                return FALSE;
            uint8_t d[64];
            DWORD dl = sizeof d;
            BOOL ok = __aw_advapi32_CryptHashData(h2, buf, 64, 0) &&
                      __aw_advapi32_CryptGetHashParam(h2, HP_HASHVAL, d, &dl, 0);
            __aw_advapi32_CryptDestroyHash(h2);
            if (!ok)
                return FALSE;
            for (DWORD i = 0; i < dl && outn < keylen; i++)
                material[outn++] = d[i];
        }
        if (outn < keylen) /* two hash lengths are not enough for this key */
            return cfail(NTE_BAD_FLAGS);
    }
    key_obj *k = key_new(alg, material, keylen, flags);
    memset(material, 0, sizeof material);
    if (!k)
        return cfail(NTE_NO_MEMORY);
    if (!key_install(k, phkey)) {
        free(k);
        return cfail(NTE_NO_MEMORY);
    }
    return TRUE;
}

/* ---- parameters ---------------------------------------------------------------------- */
API(advapi32, BOOL, CryptSetKeyParam, (ULONG_PTR hkey, DWORD param, const BYTE *data, DWORD flags))
{
    key_obj *k = key_get(hkey);
    if (!k)
        return cfail(NTE_BAD_KEY);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    if (!data)
        return cfail(ERR_INVALID_PARAMETER);
    DWORD v;
    switch (param) {
    case KP_IV:
        if (k->stream)
            return cfail(NTE_BAD_TYPE);
        memcpy(k->iv, data, 16);
        memcpy(k->chain, data, 16);
        return TRUE;
    case KP_MODE:
        memcpy(&v, data, 4);
        if (k->stream || (v != CRYPT_MODE_CBC && v != CRYPT_MODE_ECB))
            return cfail(NTE_BAD_DATA); /* CFB / OFB / CTS are not provided */
        k->mode = v;
        return TRUE;
    case KP_PADDING:
        memcpy(&v, data, 4);
        if (v != PKCS5_PADDING)
            return cfail(NTE_BAD_DATA);
        return TRUE;
    case KP_SALT:
    case KP_MODE_BITS:
    case KP_EFFECTIVE_KEYLEN:
        return TRUE; /* accepted, not used */
    }
    return cfail(NTE_BAD_TYPE);
}

API(advapi32, BOOL, CryptGetKeyParam, (ULONG_PTR hkey, DWORD param, BYTE *data, DWORD *plen, DWORD flags))
{
    key_obj *k = key_get(hkey);
    if (!k)
        return cfail(NTE_BAD_KEY);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    if (!plen)
        return cfail(ERR_INVALID_PARAMETER);
    DWORD v = 0;
    const void *src = &v;
    DWORD n = 4;
    switch (param) {
    case KP_ALGID: v = k->alg; break;
    case KP_KEYLEN: v = (DWORD)k->keylen * 8; break;
    case KP_BLOCKLEN: v = k->stream ? 0 : 128; break;
    case KP_MODE: v = k->stream ? 0 : k->mode; break;
    case KP_MODE_BITS: v = 8; break;
    case KP_PADDING: v = PKCS5_PADDING; break;
    case KP_PERMISSIONS: v = 0xFF; break;
    case KP_IV:
        if (k->stream)
            return cfail(NTE_BAD_TYPE);
        src = k->iv;
        n = 16;
        break;
    case KP_SALT:
        src = &v;
        n = 0;
        break;
    default: return cfail(NTE_BAD_TYPE);
    }
    if (!data) {
        *plen = n;
        return TRUE;
    }
    if (*plen < n) {
        *plen = n;
        return cfail(ERR_MORE_DATA);
    }
    memcpy(data, src, n);
    *plen = n;
    return TRUE;
}

/* ---- encryption ---------------------------------------------------------------------- */
static void rc4_crypt(key_obj *k, uint8_t *p, DWORD n)
{
    uint8_t i = k->i, j = k->j;
    while (n--) {
        i = (uint8_t)(i + 1);
        j = (uint8_t)(j + k->s[i]);
        uint8_t t = k->s[i];
        k->s[i] = k->s[j];
        k->s[j] = t;
        *p++ ^= k->s[(uint8_t)(k->s[i] + k->s[j])];
    }
    k->i = i;
    k->j = j;
}

API(advapi32, BOOL, CryptEncrypt,
    (ULONG_PTR hkey, ULONG_PTR hash, BOOL final, DWORD flags, BYTE *data, DWORD *plen, DWORD buflen))
{
    key_obj *k = key_get(hkey);
    if (!k)
        return cfail(NTE_BAD_KEY);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    if (!plen)
        return cfail(ERR_INVALID_PARAMETER);
    DWORD len = *plen, need;
    if (k->stream)
        need = len;
    else if (final)
        need = (len / 16 + 1) * 16;
    else if (len % 16)
        return cfail(NTE_BAD_DATA);
    else
        need = len;
    if (!data) { /* size query */
        *plen = need;
        return TRUE;
    }
    if (buflen < need) {
        *plen = need;
        return cfail(ERR_MORE_DATA);
    }
    if (len && !data)
        return cfail(ERR_INVALID_PARAMETER);
    if (hash && !__aw_advapi32_CryptHashData(hash, data, len, 0))
        return FALSE;
    if (k->stream) {
        rc4_crypt(k, data, len);
        if (final)
            rc4_reset(k);
        return TRUE;
    }
    if (final) {
        uint8_t pad = (uint8_t)(16 - len % 16);
        memset(data + len, pad, pad);
    }
    for (DWORD o = 0; o < need; o += 16) {
        uint8_t blk[16];
        if (k->mode == CRYPT_MODE_CBC) {
            for (int i = 0; i < 16; i++)
                blk[i] = (uint8_t)(data[o + i] ^ k->chain[i]);
            aes_encrypt_block(&k->aes, blk, data + o);
            memcpy(k->chain, data + o, 16);
        } else {
            aes_encrypt_block(&k->aes, data + o, blk);
            memcpy(data + o, blk, 16);
        }
    }
    if (final)
        memcpy(k->chain, k->iv, 16);
    *plen = need;
    return TRUE;
}

API(advapi32, BOOL, CryptDecrypt, (ULONG_PTR hkey, ULONG_PTR hash, BOOL final, DWORD flags, BYTE *data, DWORD *plen))
{
    key_obj *k = key_get(hkey);
    if (!k)
        return cfail(NTE_BAD_KEY);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    if (!plen || (!data && *plen))
        return cfail(ERR_INVALID_PARAMETER);
    DWORD len = *plen;
    if (k->stream) {
        rc4_crypt(k, data, len);
        if (final)
            rc4_reset(k);
        if (hash && !__aw_advapi32_CryptHashData(hash, data, len, 0))
            return FALSE;
        return TRUE;
    }
    if (len % 16 || (final && !len))
        return cfail(NTE_BAD_DATA);
    uint8_t prev[16];
    memcpy(prev, k->chain, 16);
    for (DWORD o = 0; o < len; o += 16) {
        uint8_t in[16], blk[16];
        memcpy(in, data + o, 16);
        aes_decrypt_block(&k->aes, in, blk);
        if (k->mode == CRYPT_MODE_CBC) {
            for (int i = 0; i < 16; i++)
                data[o + i] = (uint8_t)(blk[i] ^ prev[i]);
            memcpy(prev, in, 16);
        } else {
            memcpy(data + o, blk, 16);
        }
    }
    if (final) {
        uint8_t pad = len ? data[len - 1] : 0;
        BOOL ok = pad >= 1 && pad <= 16 && pad <= len;
        for (DWORD i = 0; ok && i < pad; i++)
            ok = data[len - 1 - i] == pad;
        memcpy(k->chain, k->iv, 16);
        if (!ok)
            return cfail(NTE_BAD_DATA);
        len -= pad;
    } else {
        memcpy(k->chain, prev, 16);
    }
    if (hash && !__aw_advapi32_CryptHashData(hash, data, len, 0))
        return FALSE;
    *plen = len;
    return TRUE;
}

/* No key container / asymmetric key exists, so there is no user key to hand out. */
API(advapi32, BOOL, CryptGetUserKey, (ULONG_PTR prov, DWORD keyspec, ULONG_PTR *phkey))
{
    if (phkey)
        *phkey = 0;
    if (!aw_crypt_prov_ok(prov))
        return cfail(NTE_BAD_UID);
    if (keyspec != 1 && keyspec != 2) /* AT_KEYEXCHANGE, AT_SIGNATURE */
        return cfail(ERR_INVALID_PARAMETER);
    return cfail(0x8009000Du /* NTE_NO_KEY */);
}
