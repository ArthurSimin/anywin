/* crypt32: certificate stores, chain engines and the string encodings around them.
 *
 * As the store note in misc_dlls.c says, a non-null store is a valid but empty collection: the
 * system stores exist (CertOpenSystemStore succeeds) and hold no certificate, so enumeration ends
 * with CRYPT_E_NOT_FOUND. A chain engine and a chain are therefore bookkeeping objects; a chain
 * over a certificate context cannot succeed because no certificate context is ever produced.
 * CryptStringToBinary is real: base64 (plain, PEM headers, URI alphabet) and hexadecimal are
 * decoded, because callers use it on data they carry themselves. PFXImportCertStore does not parse
 * PKCS #12 (there is no ASN.1/PKCS infrastructure here) and fails with CRYPT_E_NOT_FOUND. */
#include "aw.h"
#include <errno.h>

#define ERR_INVALID_PARAMETER 87
#define ERR_MORE_DATA 234
#define CRYPT_E_NOT_FOUND 0x80092004u

#define CHAIN_ENGINE_MAGIC 0x4348454Eu
#define CHAIN_MAGIC 0x4348414Eu

struct chain_engine {
    DWORD magic;
};

/* ---- system stores ----------------------------------------------------------------------- */
void *WINAPI __aw_crypt32_CertOpenStore(const void *provider, DWORD enc, ULONG_PTR prov, DWORD flags,
                                       const void *para);

API(crypt32, void *, CertOpenSystemStoreA, (ULONG_PTR prov, const char *name))
{
    (void)prov;
    (void)name;
    return __aw_crypt32_CertOpenStore(NULL, 10 /* CERT_STORE_PROV_SYSTEM_A */, 0, 0, NULL);
}

API(crypt32, void *, CertOpenSystemStoreW, (ULONG_PTR prov, const WCHAR *name))
{
    (void)prov;
    (void)name;
    return __aw_crypt32_CertOpenStore(NULL, 10, 0, 0, NULL);
}

API(crypt32, void *, CertDuplicateCertificateContext, (void *ctx)) { return ctx; }

/* No context can be created here (there is no certificate parser), so a non-null context is one
 * the caller obtained elsewhere; accepting it keeps the call's contract without inventing data. */
API(crypt32, BOOL, CertAddCertificateContextToStore, (void *store, const void *ctx, DWORD disposition, void **out))
{
    (void)disposition;
    if (out && ctx)
        *out = (void *)ctx;
    if (!store || !ctx) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    return TRUE; /* the store stays empty, as it has no certificate list */
}

/* CERT_EXTENSION (x64): pszObjId, BOOL fCritical (+padding), CRYPT_OBJID_BLOB Value */
typedef struct {
    char *oid;
    BOOL critical;
    DWORD pad;
    DWORD value_len;
    BYTE *value;
} CERT_EXTENSION_L;

API(crypt32, CERT_EXTENSION_L *, CertFindExtension, (const char *oid, DWORD count, CERT_EXTENSION_L *exts))
{
    if (!oid)
        return NULL;
    for (DWORD i = 0; exts && i < count; i++)
        if (exts[i].oid && !strcmp(exts[i].oid, oid))
            return &exts[i];
    return NULL;
}

API(crypt32, BOOL, CertGetIntendedKeyUsage, (DWORD enc, const void *ctx, BYTE *usage, DWORD cb))
{
    (void)enc;
    (void)usage;
    (void)cb;
    aw_set_last_error(ctx ? CRYPT_E_NOT_FOUND : ERR_INVALID_PARAMETER);
    return FALSE;
}

/* No certificate context exists, so no name can be read from one. */
API(crypt32, DWORD, CertGetNameStringA, (const void *ctx, DWORD type, DWORD flags, void *para, char *out, DWORD cch))
{
    (void)type;
    (void)flags;
    (void)para;
    if (out && cch)
        out[0] = 0;
    aw_set_last_error(ctx ? CRYPT_E_NOT_FOUND : ERR_INVALID_PARAMETER);
    return 0;
}

API(crypt32, DWORD, CertGetNameStringW, (const void *ctx, DWORD type, DWORD flags, void *para, WCHAR *out, DWORD cch))
{
    (void)type;
    (void)flags;
    (void)para;
    if (out && cch)
        out[0] = 0;
    aw_set_last_error(ctx ? CRYPT_E_NOT_FOUND : ERR_INVALID_PARAMETER);
    return 0;
}

/* ---- chain engine and chains ------------------------------------------------------------- */
API(crypt32, BOOL, CertCreateCertificateChainEngine, (const void *config, void **engine))
{
    (void)config;
    if (!engine) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    struct chain_engine *e = calloc(1, sizeof *e);
    if (!e) {
        aw_set_last_error(8);
        return FALSE;
    }
    e->magic = CHAIN_ENGINE_MAGIC;
    *engine = e;
    return TRUE;
}

API(crypt32, void, CertFreeCertificateChainEngine, (void *engine))
{
    struct chain_engine *e = engine;
    if (e && e->magic == CHAIN_ENGINE_MAGIC)
        free(e);
}

API(crypt32, BOOL, CertGetCertificateChain,
    (void *engine, const void *cert, const void *time, void *stores, const void *para, DWORD flags, void *reserved,
     void **chain))
{
    (void)time;
    (void)stores;
    (void)para;
    (void)flags;
    (void)reserved;
    if (chain)
        *chain = NULL;
    struct chain_engine *e = engine;
    if (!e || e->magic != CHAIN_ENGINE_MAGIC || !cert || !chain) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    aw_set_last_error(CRYPT_E_NOT_FOUND); /* no issuer chain can be built from an empty store */
    return FALSE;
}

API(crypt32, void, CertFreeCertificateChain, (void *chain))
{
    DWORD *magic = chain;
    if (magic && *magic == CHAIN_MAGIC)
        free(chain);
}

/* ---- base64 / hex decoding --------------------------------------------------------------- */
#define CRYPT_STRING_BASE64HEADER 0x0
#define CRYPT_STRING_BASE64 0x1
#define CRYPT_STRING_BINARY 0x2
#define CRYPT_STRING_HEX 0x4
#define CRYPT_STRING_HEXASCII 0x5
#define CRYPT_STRING_BASE64_ANY 0x6
#define CRYPT_STRING_HEX_ANY 0x8
#define CRYPT_STRING_HEXRAW 0xC
#define CRYPT_STRING_BASE64URI 0xD
#define CRYPT_STRING_NOCRLF 0x40000000u
#define CRYPT_STRING_NOCR 0x80000000u

static int b64val(int c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+' || c == '-')
        return 62;
    if (c == '/' || c == '_')
        return 63;
    return -1;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Decodes ASCII text into out (which may be NULL for a sizing pass); returns the byte count or -1. */
static long decode_text(const char *s, int kind, uint8_t *out)
{
    long n = 0;
    if (kind == CRYPT_STRING_BINARY) {
        for (; *s; s++) {
            if (out)
                out[n] = (uint8_t)*s;
            n++;
        }
        return n;
    }
    if (kind == CRYPT_STRING_HEX || kind == CRYPT_STRING_HEXRAW || kind == CRYPT_STRING_HEX_ANY ||
        kind == CRYPT_STRING_HEXASCII) {
        int hi = -1;
        for (; *s; s++) {
            int c = (unsigned char)*s;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == ':')
                continue;
            if (kind == CRYPT_STRING_HEXASCII && (c == '-' || c == '|')) { /* the ASCII column */
                while (*s && *s != '\n')
                    s++;
                continue;
            }
            int v = hexval(c);
            if (v < 0)
                return -1;
            if (hi < 0) {
                hi = v;
            } else {
                if (out)
                    out[n] = (uint8_t)((hi << 4) | v);
                n++;
                hi = -1;
            }
        }
        return hi < 0 ? n : -1;
    }
    /* base64 family: skip PEM header/footer lines and all whitespace */
    int quad[4], qn = 0;
    for (; *s; s++) {
        int c = (unsigned char)*s;
        if (c == '-' && s[1] == '-' && s[2] == '-' && s[3] == '-') { /* -----BEGIN/END ...----- */
            while (*s && *s != '\n')
                s++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        if (c == '=') {
            while (*s == '=')
                s++;
            break;
        }
        int v = b64val(c);
        if (v < 0)
            return -1;
        quad[qn++] = v;
        if (qn == 4) {
            if (out) {
                out[n] = (uint8_t)((quad[0] << 2) | (quad[1] >> 4));
                out[n + 1] = (uint8_t)((quad[1] << 4) | (quad[2] >> 2));
                out[n + 2] = (uint8_t)((quad[2] << 6) | quad[3]);
            }
            n += 3;
            qn = 0;
        }
    }
    if (qn == 2) {
        if (out)
            out[n] = (uint8_t)((quad[0] << 2) | (quad[1] >> 4));
        n++;
    } else if (qn == 3) {
        if (out) {
            out[n] = (uint8_t)((quad[0] << 2) | (quad[1] >> 4));
            out[n + 1] = (uint8_t)((quad[1] << 4) | (quad[2] >> 2));
        }
        n += 2;
    } else if (qn == 1)
        return -1;
    return n;
}

API(crypt32, BOOL, CryptStringToBinaryW,
    (const WCHAR *str, DWORD cch, DWORD flags, BYTE *binary, DWORD *cb, DWORD *skip, DWORD *flagsout))
{
    if (!str || !cb) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    if (flagsout)
        *flagsout = 0;
    if (skip)
        *skip = 0;
    DWORD kind = flags & 0xFF;
    if (kind > CRYPT_STRING_BASE64URI && kind != CRYPT_STRING_HEX_ANY)
        kind = CRYPT_STRING_BASE64;
    char *u = aw_w2u(str, cch == 0xFFFFFFFFu ? -1 : (int)cch);
    if (!u) {
        aw_set_last_error(8);
        return FALSE;
    }
    long need = decode_text(u, (int)kind, NULL);
    if (need < 0) {
        free(u);
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!binary) {
        *cb = (DWORD)need;
        free(u);
        return TRUE;
    }
    if (*cb < (DWORD)need) {
        *cb = (DWORD)need;
        free(u);
        aw_set_last_error(ERR_MORE_DATA);
        return FALSE;
    }
    decode_text(u, (int)kind, binary);
    free(u);
    *cb = (DWORD)need;
    return TRUE;
}

/* ---- PKCS #12 ---------------------------------------------------------------------------- */
API(crypt32, void *, PFXImportCertStore, (const void *blob, const WCHAR *password, DWORD flags))
{
    (void)password;
    (void)flags;
    if (!blob) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return NULL;
    }
    aw_set_last_error(CRYPT_E_NOT_FOUND); /* PKCS #12 is not parsed */
    return NULL;
}

/* ---- DER decoding ------------------------------------------------------------------------ */
/* No ASN.1 decoder is linked. A caller that asks for a decoded structure gets an explicit
 * "not supported" rather than a short or fabricated buffer. */
API(crypt32, BOOL, CryptDecodeObjectEx,
    (DWORD enc, const char *type, const BYTE *encoded, DWORD len, DWORD flags, void *params, DWORD *struct_len,
     void *info))
{
    (void)enc;
    (void)type;
    (void)flags;
    (void)params;
    (void)info;
    if (!struct_len)
        return (aw_set_last_error(ERR_INVALID_PARAMETER), FALSE);
    *struct_len = 0;
    if (!encoded || !len) {
        aw_set_last_error(CRYPT_E_NOT_FOUND);
        return FALSE;
    }
    aw_set_last_error(50); /* ERROR_NOT_SUPPORTED: no ASN.1 decoder */
    return FALSE;
}

/* ---- adding encoded certificates and verifying a chain policy ---------------------------- */
/* Certificates are never parsed (no ASN.1 decoder here), so an encoded certificate cannot be
 * turned into a context and put in the store: the call fails with the documented "not supported"
 * error instead of accepting data it would then not hand back. */
#define E_NOT_SUPPORTED_HR ((HRESULT)0x80070032u) /* HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) */

API(crypt32, BOOL, CertAddEncodedCertificateToStore,
    (void *store, DWORD type, const BYTE *data, DWORD cb, DWORD disposition, void **out))
{
    (void)type;
    (void)data;
    (void)cb;
    (void)disposition;
    if (out)
        *out = NULL;
    if (!store || !data || !cb) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    aw_set_last_error(E_NOT_SUPPORTED_HR);
    return FALSE;
}

/* CERT_CHAIN_POLICY_STATUS is {DWORD cbSize; DWORD dwError; LPVOID pChainContext; ...}; the
 * documented failure for a chain that could not be built leaves it zeroed. */
API(crypt32, BOOL, CertVerifyCertificateChainPolicy, (const char *policy, void *chain, const void *params,
                                                     void *status))
{
    (void)chain;
    (void)params;
    if (status)
        memset(status, 0, 8 + 2 * sizeof(void *));
    if (!policy) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    aw_set_last_error(CRYPT_E_NOT_FOUND); /* no chain exists to verify a policy against */
    return FALSE;
}
