/* anywin runtime - ADVAPI32 CryptoAPI subset (SuperTuxKart bring-up, worker B).
 *
 * Providers are "verify context" only: they give random bytes and hashing (MD5, SHA-1, SHA-256),
 * which is what libcurl (digest / NTLM auth) and mbedTLS (entropy) need.  Handles are small
 * integers over a table, so a stale or forged handle fails cleanly instead of crashing. */
#include "aw.h"
#include "crypt_prim.h"
#include <errno.h>
#include <pthread.h>
#include <sys/random.h>

#define NTE_BAD_ALGID ((DWORD)0x80090008)
#define NTE_BAD_FLAGS ((DWORD)0x80090009)
#define NTE_BAD_TYPE ((DWORD)0x8009000A)
#define NTE_BAD_HASH ((DWORD)0x80090002)
#define NTE_BAD_HASH_STATE ((DWORD)0x8009000C)
#define NTE_NO_KEY ((DWORD)0x8009000D)
#define NTE_BAD_PROV_TYPE ((DWORD)0x80090014)
#define NTE_BAD_KEYSET ((DWORD)0x80090016)
#define NTE_BAD_UID ((DWORD)0x80090001)
#define NTE_PROV_TYPE_NO_MATCH ((DWORD)0x8009001B)
#define NTE_NO_MEMORY ((DWORD)0x8009000E)
#define ERR_MORE_DATA 234
#define ERR_INVALID_PARAMETER 87

#define CRYPT_VERIFYCONTEXT 0xF0000000u
#define CRYPT_NEWKEYSET 0x8
#define CRYPT_DELETEKEYSET 0x10
#define CRYPT_SILENT 0x40

#define CALG_MD5 0x8003
#define CALG_SHA1 0x8004
#define CALG_SHA_256 0x800C

#define HP_ALGID 1
#define HP_HASHVAL 2
#define HP_HASHSIZE 4

/* ---- handle tables ----------------------------------------------------------------- */
typedef struct {
    DWORD alg;
    int done; /* the digest has been read: no more data */
    union {
        md5_ctx md5;
        sha1_ctx sha1;
        sha256_ctx sha256;
    } u;
    uint8_t digest[32];
    DWORD size;
} hash_obj;

#define MAX_PROV 256
#define MAX_HASH 1024
static int prov_used[MAX_PROV];
static DWORD prov_type[MAX_PROV];
static DWORD prov_alg[MAX_PROV];
static hash_obj *hashes[MAX_HASH];
static pthread_mutex_t crypt_lock = PTHREAD_MUTEX_INITIALIZER;

/* handle values: nonzero, tagged so a provider is never taken for a hash */
#define PROV_TAG 0x5043000ull
#define HASH_TAG 0x4843000ull

static ULONG_PTR slot_handle(uint64_t tag, int i) { return (ULONG_PTR)(tag + 0x10 * (uint64_t)(i + 1)); }

static int slot_index(uint64_t tag, ULONG_PTR h, int max)
{
    if (h < tag + 0x10 || (h - tag) % 0x10)
        return -1;
    uint64_t i = (h - tag) / 0x10 - 1;
    return i < (uint64_t)max ? (int)i : -1;
}

static int prov_ok(ULONG_PTR h)
{
    int i = slot_index(PROV_TAG, h, MAX_PROV);
    return i >= 0 && prov_used[i];
}

/* advapi32_crypt.c validates the provider handle of CryptGenKey and friends with this */
int aw_crypt_prov_ok(ULONG_PTR h) { return prov_ok(h); }

static BOOL cfail(DWORD e)
{
    aw_set_last_error(e);
    return FALSE;
}

/* ---- ADVAPI32 ------------------------------------------------------------------------ */
static BOOL acquire(ULONG_PTR *phprov, const char *prov_name, DWORD type, DWORD flags)
{
    (void)prov_name;
    if (!phprov)
        return cfail(ERR_INVALID_PARAMETER);
    /* types that exist on a stock Windows: RSA_FULL, RSA_SIG, RSA_SCHANNEL, DSS, DSS_DH, DH_SCHANNEL, RSA_AES */
    if (!(type == 1 || type == 2 || type == 3 || type == 12 || type == 13 || type == 18 || type == 24))
        return cfail(NTE_BAD_PROV_TYPE);
    if (flags & CRYPT_DELETEKEYSET)
        return cfail(NTE_BAD_KEYSET); /* there is no key container store */
    if (!(flags & (CRYPT_VERIFYCONTEXT)) && !(flags & CRYPT_NEWKEYSET))
        return cfail(NTE_BAD_KEYSET); /* a named container cannot exist */
    int slot = -1;
    pthread_mutex_lock(&crypt_lock);
    for (int i = 0; i < MAX_PROV; i++)
        if (!prov_used[i]) {
            prov_used[i] = 1;
            slot = i;
            break;
        }
    pthread_mutex_unlock(&crypt_lock);
    if (slot < 0)
        return cfail(NTE_NO_MEMORY);
    prov_type[slot] = type;
    *phprov = slot_handle(PROV_TAG, slot);
    return TRUE;
}

API(advapi32, BOOL, CryptAcquireContextA, (ULONG_PTR * phprov, const char *container, const char *provider,
                                           DWORD type, DWORD flags))
{
    (void)container;
    return acquire(phprov, provider, type, flags);
}

API(advapi32, BOOL, CryptAcquireContextW, (ULONG_PTR * phprov, const WCHAR *container, const WCHAR *provider,
                                           DWORD type, DWORD flags))
{
    (void)container;
    (void)provider;
    return acquire(phprov, NULL, type, flags);
}

API(advapi32, BOOL, CryptReleaseContext, (ULONG_PTR prov, DWORD flags))
{
    int i = slot_index(PROV_TAG, prov, MAX_PROV);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    pthread_mutex_lock(&crypt_lock);
    int ok = i >= 0 && prov_used[i];
    if (ok)
        prov_used[i] = 0;
    pthread_mutex_unlock(&crypt_lock);
    return ok ? TRUE : cfail(ERR_INVALID_PARAMETER);
}

API(advapi32, BOOL, CryptGenRandom, (ULONG_PTR prov, DWORD len, BYTE *buf))
{
    if (!prov_ok(prov) || (!buf && len))
        return cfail(ERR_INVALID_PARAMETER);
    while (len) {
        ssize_t r = getrandom(buf, len, 0);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return cfail(NTE_NO_MEMORY);
        }
        buf += r;
        len -= (DWORD)r;
    }
    return TRUE;
}

API(advapi32, BOOL, CryptCreateHash, (ULONG_PTR prov, DWORD alg, ULONG_PTR key, DWORD flags, ULONG_PTR * phash))
{
    (void)key; /* keyed hashes (HMAC) need CryptImportKey, which is not provided */
    if (!prov_ok(prov) || !phash)
        return cfail(ERR_INVALID_PARAMETER);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    if (alg != CALG_MD5 && alg != CALG_SHA1 && alg != CALG_SHA_256)
        return cfail(NTE_BAD_ALGID);
    hash_obj *h = calloc(1, sizeof *h);
    if (!h)
        return cfail(NTE_NO_MEMORY);
    h->alg = alg;
    if (alg == CALG_MD5) {
        aw_md5_init(&h->u.md5);
        h->size = 16;
    } else if (alg == CALG_SHA1) {
        aw_sha1_init(&h->u.sha1);
        h->size = 20;
    } else {
        aw_sha256_init(&h->u.sha256);
        h->size = 32;
    }
    int slot = -1;
    pthread_mutex_lock(&crypt_lock);
    for (int i = 0; i < MAX_HASH; i++)
        if (!hashes[i]) {
            hashes[i] = h;
            slot = i;
            break;
        }
    pthread_mutex_unlock(&crypt_lock);
    if (slot < 0) {
        free(h);
        return cfail(NTE_NO_MEMORY);
    }
    *phash = slot_handle(HASH_TAG, slot);
    return TRUE;
}

static hash_obj *hash_get(ULONG_PTR hh)
{
    int i = slot_index(HASH_TAG, hh, MAX_HASH);
    return i >= 0 ? hashes[i] : NULL;
}

API(advapi32, BOOL, CryptHashData, (ULONG_PTR hash, const BYTE *data, DWORD len, DWORD flags))
{
    (void)flags;
    hash_obj *h = hash_get(hash);
    if (!h)
        return cfail(NTE_BAD_HASH);
    if (h->done)
        return cfail(NTE_BAD_HASH_STATE);
    if (!data && len)
        return cfail(ERR_INVALID_PARAMETER);
    switch (h->alg) {
    case CALG_MD5: aw_md5_update(&h->u.md5, data, len); break;
    case CALG_SHA1: aw_sha1_update(&h->u.sha1, data, len); break;
    default: aw_sha256_update(&h->u.sha256, data, len); break;
    }
    return TRUE;
}

API(advapi32, BOOL, CryptGetHashParam, (ULONG_PTR hash, DWORD param, BYTE *data, DWORD *plen, DWORD flags))
{
    hash_obj *h = hash_get(hash);
    if (!h)
        return cfail(NTE_BAD_HASH);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    if (!plen)
        return cfail(ERR_INVALID_PARAMETER);
    uint8_t tmp[32];
    const void *src;
    DWORD n;
    DWORD dw;
    switch (param) {
    case HP_ALGID:
        dw = h->alg;
        src = &dw;
        n = 4;
        break;
    case HP_HASHSIZE:
        dw = h->size;
        src = &dw;
        n = 4;
        break;
    case HP_HASHVAL:
        n = h->size;
        src = h->digest;
        break;
    default:
        return cfail(ERR_INVALID_PARAMETER);
    }
    if (!data) {
        *plen = n;
        return TRUE;
    }
    if (*plen < n) {
        *plen = n;
        return cfail(ERR_MORE_DATA);
    }
    if (param == HP_HASHVAL && !h->done) {
        switch (h->alg) {
        case CALG_MD5: aw_md5_final(&h->u.md5, tmp); break;
        case CALG_SHA1: aw_sha1_final(&h->u.sha1, tmp); break;
        default: aw_sha256_final(&h->u.sha256, tmp); break;
        }
        memcpy(h->digest, tmp, n);
        h->done = 1;
    }
    memcpy(data, src, n);
    *plen = n;
    return TRUE;
}

API(advapi32, BOOL, CryptDestroyHash, (ULONG_PTR hash))
{
    int i = slot_index(HASH_TAG, hash, MAX_HASH);
    hash_obj *h = NULL;
    if (i >= 0) {
        pthread_mutex_lock(&crypt_lock);
        h = hashes[i];
        hashes[i] = NULL;
        pthread_mutex_unlock(&crypt_lock);
    }
    if (!h)
        return cfail(NTE_BAD_HASH);
    free(h);
    return TRUE;
}

/* ---- provider information ----------------------------------------------------------------
 * The providers the runtime offers and their algorithms. Enumeration is the Windows one: an
 * index, ERROR_NO_MORE_ITEMS past the end. */
static const struct {
    DWORD type;
    const char *name;
} prov_list[] = {
    {1, "Microsoft Base Cryptographic Provider v1.0"},
    {12, "Microsoft RSA Schannel Cryptographic Provider"},
    {24, "Microsoft Enhanced RSA and AES Cryptographic Provider"},
};

static const struct {
    DWORD alg, bits;
    const char *name;
} prov_algs[] = {
    {CALG_MD5, 128, "MD5"},
    {CALG_SHA1, 160, "SHA-1"},
    {CALG_SHA_256, 256, "SHA-256"},
    {0x6801, 128, "RC4"},
    {0x660E, 128, "AES-128"},
    {0x660F, 192, "AES-192"},
    {0x6610, 256, "AES-256"},
};

API(advapi32, BOOL, CryptEnumProvidersW,
    (DWORD index, DWORD *reserved, DWORD flags, DWORD *type, WCHAR *name, DWORD *cch))
{
    if (reserved || flags)
        return cfail(ERR_INVALID_PARAMETER);
    if (index >= sizeof prov_list / sizeof prov_list[0]) {
        aw_set_last_error(259); /* ERROR_NO_MORE_ITEMS */
        return FALSE;
    }
    if (type)
        *type = prov_list[index].type;
    if (!cch)
        return cfail(ERR_INVALID_PARAMETER);
    WCHAR *w = aw_u2w(prov_list[index].name, -1);
    if (!w)
        return cfail(NTE_NO_MEMORY);
    DWORD need = (DWORD)((aw_wcslen(w) + 1) * sizeof(WCHAR));
    if (!name) {
        *cch = need;
        free(w);
        return TRUE;
    }
    if (*cch < need) {
        *cch = need;
        free(w);
        aw_set_last_error(ERR_MORE_DATA);
        return FALSE;
    }
    memcpy(name, w, need);
    *cch = need;
    free(w);
    return TRUE;
}

API(advapi32, BOOL, CryptEnumProvidersA,
    (DWORD index, DWORD *reserved, DWORD flags, DWORD *type, char *name, DWORD *cch))
{
    if (reserved || flags)
        return cfail(ERR_INVALID_PARAMETER);
    if (index >= sizeof prov_list / sizeof prov_list[0]) {
        aw_set_last_error(259);
        return FALSE;
    }
    if (type)
        *type = prov_list[index].type;
    if (!cch)
        return cfail(ERR_INVALID_PARAMETER);
    DWORD need = (DWORD)strlen(prov_list[index].name) + 1;
    if (!name) {
        *cch = need;
        return TRUE;
    }
    if (*cch < need) {
        *cch = need;
        aw_set_last_error(ERR_MORE_DATA);
        return FALSE;
    }
    memcpy(name, prov_list[index].name, need);
    *cch = need;
    return TRUE;
}

#define PP_ENUMALGS 1
#define PP_IMPTYPE 3
#define PP_NAME 4
#define PP_VERSION 5
#define PP_PROVTYPE 16
#define PP_KEYSET_TYPE 27
#define PP_SIG_KEYSIZE_INC 34
#define PP_KEYX_KEYSIZE_INC 35
#define PP_KEYSPEC 39
#define CRYPT_FIRST 1

/* PROV_ENUMALGS: ALG_ID, DWORD bit length, DWORD name length, CHAR name[20] */
API(advapi32, BOOL, CryptGetProvParam,
    (ULONG_PTR prov, DWORD param, BYTE *data, DWORD *len, DWORD flags))
{
    int slot = slot_index(PROV_TAG, prov, MAX_PROV);
    if (slot < 0 || !prov_used[slot])
        return cfail(NTE_BAD_UID);
    if (!len)
        return cfail(ERR_INVALID_PARAMETER);
    if (flags & ~(DWORD)(CRYPT_FIRST | 2)) /* CRYPT_FIRST | CRYPT_NEXT */
        return cfail(NTE_BAD_FLAGS);
    DWORD need;
    const void *src = NULL;
    DWORD dw;
    uint8_t enumbuf[32];
    if (param == PP_NAME) {
        src = prov_list[2].name;
        for (size_t i = 0; i < sizeof prov_list / sizeof prov_list[0]; i++)
            if (prov_list[i].type == prov_type[slot])
                src = prov_list[i].name;
        need = (DWORD)strlen((const char *)src) + 1;
    } else if (param == PP_VERSION) {
        dw = 0x0200;
        src = &dw;
        need = 4;
    } else if (param == PP_PROVTYPE) {
        dw = prov_type[slot];
        src = &dw;
        need = 4;
    } else if (param == PP_IMPTYPE) {
        dw = 3; /* CRYPT_IMPL_MIXED */
        src = &dw;
        need = 4;
    } else if (param == PP_KEYSET_TYPE) {
        dw = 0;
        src = &dw;
        need = 4;
    } else if (param == PP_KEYSPEC) {
        dw = 2; /* AT_SIGNATURE */
        src = &dw;
        need = 4;
    } else if (param == PP_SIG_KEYSIZE_INC || param == PP_KEYX_KEYSIZE_INC) {
        dw = 64;
        src = &dw;
        need = 4;
    } else if (param == PP_ENUMALGS) {
        if (flags & CRYPT_FIRST)
            prov_alg[slot] = 0;
        DWORD i = prov_alg[slot];
        if (i >= sizeof prov_algs / sizeof prov_algs[0]) {
            aw_set_last_error(259); /* ERROR_NO_MORE_ITEMS */
            return FALSE;
        }
        size_t n = strlen(prov_algs[i].name) + 1;
        if (n > 20)
            n = 20;
        memset(enumbuf, 0, sizeof enumbuf);
        memcpy(enumbuf + 0, &prov_algs[i].alg, 4);
        memcpy(enumbuf + 4, &prov_algs[i].bits, 4);
        *(DWORD *)(enumbuf + 8) = (DWORD)n;
        memcpy(enumbuf + 12, prov_algs[i].name, n);
        prov_alg[slot] = i + 1;
        src = enumbuf;
        need = (DWORD)sizeof enumbuf;
    } else {
        return cfail(ERR_INVALID_PARAMETER);
    }
    if (!data) {
        *len = need;
        return TRUE;
    }
    if (*len < need) {
        *len = need;
        aw_set_last_error(ERR_MORE_DATA);
        return FALSE;
    }
    memcpy(data, src, need);
    *len = need;
    return TRUE;
}

/* SetHashParam with HP_HASHVAL installs a precomputed digest (what a caller that signed or hashed
 * elsewhere passes to CryptSignHash). The digest is also what CryptSignHashW would sign. */
#define HP_HASHVAL 2
API(advapi32, BOOL, CryptSetHashParam, (ULONG_PTR hash, DWORD param, const BYTE *data, DWORD flags))
{
    hash_obj *h = hash_get(hash);
    if (!h)
        return cfail(NTE_BAD_HASH);
    if (flags)
        return cfail(NTE_BAD_FLAGS);
    if (param != HP_HASHVAL)
        return cfail(NTE_BAD_TYPE);
    if (!data)
        return cfail(ERR_INVALID_PARAMETER);
    memcpy(h->digest, data, h->size);
    h->done = 1;
    return TRUE;
}

/* No asymmetric key container exists, so there is no signing key: a valid hash still has nothing
 * to sign with (NTE_NO_KEY, as on a provider with no key container). */
API(advapi32, BOOL, CryptSignHashW,
    (ULONG_PTR hash, DWORD keyspec, const WCHAR *description, DWORD flags, BYTE *sig, DWORD *siglen))
{
    (void)keyspec;
    (void)description;
    (void)flags;
    (void)sig;
    if (!hash_get(hash))
        return cfail(NTE_BAD_HASH);
    if (!siglen)
        return cfail(ERR_INVALID_PARAMETER);
    *siglen = 0;
    return cfail(NTE_NO_KEY);
}
