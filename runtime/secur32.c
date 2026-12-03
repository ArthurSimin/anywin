/* secur32: the SSPI surface, with Schannel (TLS) implemented over the OpenSSL DLL a program ships.
 *
 * Windows programs reach HTTPS through Schannel, and libcurl's Schannel backend calls
 * InitSecurityInterfaceA/W and then drives the SSPI token loop. This module returns that function
 * table and maps the Schannel stream operations onto OpenSSL's SSL object. The OpenSSL DLLs
 * (libssl-3-x64.dll and libcrypto-3-x64.dll) are loaded with LoadLibraryA, i.e. from the program's
 * own modules; the relinker embeds them with --bundle, so the output stays one static ELF and no
 * host libssl is linked or dlopened. A program that does not ship them gets SEC_E_SECPKG_NOT_FOUND
 * and keeps running without TLS.
 *
 * The mapping is general Win32 SSPI, not an application special case. Certificates are verified by
 * OpenSSL against the host CA bundle (SSL_CERT_FILE, then /etc/ssl/...); nothing is synthesized.
 */
#include "aw.h"
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern void *WINAPI __aw_kernel32_LoadLibraryA(const char *);
extern void *WINAPI __aw_kernel32_GetProcAddress(void *, const char *);

#define OSSL WINAPI

/* ---- SSPI types ------------------------------------------------------- */
typedef struct {
    DWORD cbBuffer;
    DWORD BufferType;
    void *pvBuffer;
} SecBuffer;
typedef struct {
    DWORD ulVersion;
    DWORD cBuffers;
    SecBuffer *pBuffers;
} SecBufferDesc;
typedef struct {
    ULONG_PTR dwLower, dwUpper;
} SecHandle;
typedef SecHandle CredHandle, CtxtHandle;

#define SEC_E_OK 0
#define SEC_I_CONTINUE_NEEDED ((LONG)0x00090312)
#define SEC_I_CONTEXT_EXPIRED ((LONG)0x00090317)
#define SEC_E_INVALID_HANDLE ((LONG)0x80090301)
#define SEC_E_UNSUPPORTED_FUNCTION ((LONG)0x80090302)
#define SEC_E_INTERNAL_ERROR ((LONG)0x80090304)
#define SEC_E_SECPKG_NOT_FOUND ((LONG)0x80090305)
#define SEC_E_INVALID_TOKEN ((LONG)0x80090308)
#define SEC_E_NO_CREDENTIALS ((LONG)0x8009030E)
#define SEC_E_MESSAGE_ALTERED ((LONG)0x8009030F)
#define SEC_E_INCOMPLETE_MESSAGE ((LONG)0x80090318)
#define SEC_E_BUFFER_TOO_SMALL ((LONG)0x80090321)
#define SEC_E_WRONG_PRINCIPAL ((LONG)0x80090322)
#define SEC_E_UNTRUSTED_ROOT ((LONG)0x80090325)
#define SEC_E_ILLEGAL_MESSAGE ((LONG)0x80090326)

#define SECBUFFER_VERSION 0
#define SECBUFFER_EMPTY 0
#define SECBUFFER_DATA 1
#define SECBUFFER_TOKEN 2
#define SECBUFFER_EXTRA 5
#define SECBUFFER_STREAM_TRAILER 6
#define SECBUFFER_STREAM_HEADER 7
#define SECBUFFER_APPLICATION_PROTOCOLS 18
#define SECPKG_ATTR_STREAM_SIZES 4
#define SECPKG_ATTR_APPLICATION_PROTOCOL 35
#define SECPKG_ATTR_REMOTE_CERT_CONTEXT 0x53
#define SECPKG_CRED_OUTBOUND 2
#define SCHANNEL_SHUTDOWN 1

/* SCH_CREDENTIALS.dwFlags / SCHANNEL_CRED.dwFlags on x64. */
#define SCHANNEL_CRED_VERSION 4
#define SCH_CREDENTIALS_VERSION 5
#define SCHANNEL_CRED_FLAGS_OFF 72
#define SCH_CREDENTIALS_FLAGS_OFF 52
#define SCH_CRED_NO_SERVERNAME_CHECK 0x00000004
#define SCH_CRED_MANUAL_CRED_VALIDATION 0x00000008

/* ---- OpenSSL ---------------------------------------------------------- */
typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_st SSL;
typedef struct bio_st BIO;

#define SSL_VERIFY_NONE 0
#define SSL_VERIFY_PEER 1
#define SSL_ERROR_WANT_READ 2
#define SSL_ERROR_WANT_WRITE 3
#define SSL_ERROR_SYSCALL 5
#define SSL_ERROR_ZERO_RETURN 6
#define SSL_ERROR_SSL 1
#define TLS1_2_VERSION 0x0303
#define TLS1_3_VERSION 0x0304
#define BIO_CTRL_PENDING 10
#define SSL_CTRL_SET_TLSEXT_HOSTNAME 55
#define TLSEXT_NAMETYPE_host_name 0
#define SSL_CTRL_SET_READ_AHEAD 41
#define SSL_CTRL_SET_MIN_PROTO_VERSION 123
#define SSL_CTRL_SET_MAX_PROTO_VERSION 124

static struct {
    void *(OSSL *TLS_client_method)(void);
    void *(OSSL *SSL_CTX_new)(void *);
    void (OSSL *SSL_CTX_free)(void *);
    int (OSSL *SSL_CTX_set_verify)(void *, int, void *);
    int (OSSL *SSL_CTX_load_verify_locations)(void *, const char *, const char *);
    int (OSSL *SSL_CTX_set_default_verify_paths)(void *);
    int (OSSL *SSL_CTX_set_cipher_list)(void *, const char *);
    int (OSSL *SSL_CTX_set_ciphersuites)(void *, const char *);
    long (OSSL *SSL_CTX_ctrl)(void *, int, long, void *);
    void *(OSSL *SSL_new)(void *);
    void (OSSL *SSL_free)(void *);
    void (OSSL *SSL_set_connect_state)(void *);
    void (OSSL *SSL_set0_rbio)(void *, BIO *);
    void (OSSL *SSL_set0_wbio)(void *, BIO *);
    int (OSSL *SSL_do_handshake)(void *);
    int (OSSL *SSL_get_error)(void *, int);
    int (OSSL *SSL_read)(void *, void *, int);
    int (OSSL *SSL_write)(void *, const void *, int);
    int (OSSL *SSL_shutdown)(void *);
    long (OSSL *SSL_ctrl)(void *, int, long, void *);
    int (OSSL *SSL_set1_host)(void *, const char *);
    long (OSSL *SSL_get_verify_result)(void *);
    int (OSSL *SSL_set_alpn_protos)(void *, const unsigned char *, unsigned int);
    int (OSSL *SSL_get0_alpn_selected)(void *, const unsigned char **, unsigned int *);
    BIO *(OSSL *BIO_new)(const void *);
    const void *(OSSL *BIO_s_mem)(void);
    BIO *(OSSL *BIO_new_mem_buf)(const void *, int);
    int (OSSL *BIO_read)(BIO *, void *, int);
    int (OSSL *BIO_write)(BIO *, const void *, int);
    long (OSSL *BIO_ctrl)(BIO *, int, long, void *);
    int (OSSL *BIO_free)(BIO *);
    int (OSSL *OPENSSL_init_ssl)(uint64_t, const void *);
} g_ossl;

static int g_ossl_ok;
static pthread_once_t g_ossl_once = PTHREAD_ONCE_INIT;

/* Runs once per process: two threads reaching TLS at the same time must not both load the DLLs, and
 * a thread must never see a half-initialised provider. */
static void ossl_once(void)
{
    void *ssl_lib = __aw_kernel32_LoadLibraryA("libssl-3-x64.dll");
    if (!ssl_lib)
        ssl_lib = __aw_kernel32_LoadLibraryA("libssl-3.dll");
    if (!ssl_lib)
        ssl_lib = __aw_kernel32_LoadLibraryA("libssl.dll");
    void *crypto_lib = __aw_kernel32_LoadLibraryA("libcrypto-3-x64.dll");
    if (!crypto_lib)
        crypto_lib = __aw_kernel32_LoadLibraryA("libcrypto-3.dll");
    if (!crypto_lib)
        crypto_lib = __aw_kernel32_LoadLibraryA("libcrypto.dll");
    if (!ssl_lib || !crypto_lib) {
        TRACE("schannel: no OpenSSL DLL (bundle libssl-3-x64.dll and libcrypto-3-x64.dll)");
        return;
    }

#define REQ(lib, name)                                                                                     \
    do {                                                                                                   \
        g_ossl.name = (void *)__aw_kernel32_GetProcAddress(lib, #name);                                    \
        if (!g_ossl.name) {                                                                                \
            TRACE("schannel: OpenSSL is missing %s", #name);                                               \
            return;                                                                                        \
        }                                                                                                  \
    } while (0)
#define OPT(lib, name) g_ossl.name = (void *)__aw_kernel32_GetProcAddress(lib, #name)

    REQ(ssl_lib, TLS_client_method);
    REQ(ssl_lib, SSL_CTX_new);
    REQ(ssl_lib, SSL_CTX_free);
    REQ(ssl_lib, SSL_CTX_set_verify);
    REQ(ssl_lib, SSL_CTX_load_verify_locations);
    OPT(ssl_lib, SSL_CTX_set_default_verify_paths);
    REQ(ssl_lib, SSL_CTX_set_cipher_list);
    OPT(ssl_lib, SSL_CTX_set_ciphersuites);
    REQ(ssl_lib, SSL_CTX_ctrl);
    REQ(ssl_lib, SSL_new);
    REQ(ssl_lib, SSL_free);
    REQ(ssl_lib, SSL_set_connect_state);
    REQ(ssl_lib, SSL_set0_rbio);
    REQ(ssl_lib, SSL_set0_wbio);
    REQ(ssl_lib, SSL_do_handshake);
    REQ(ssl_lib, SSL_get_error);
    REQ(ssl_lib, SSL_read);
    REQ(ssl_lib, SSL_write);
    REQ(ssl_lib, SSL_shutdown);
    REQ(ssl_lib, SSL_ctrl);
    OPT(ssl_lib, SSL_set1_host);
    REQ(ssl_lib, SSL_get_verify_result);
    OPT(ssl_lib, SSL_set_alpn_protos);
    OPT(ssl_lib, SSL_get0_alpn_selected);
    REQ(crypto_lib, BIO_new);
    REQ(crypto_lib, BIO_s_mem);
    REQ(crypto_lib, BIO_new_mem_buf);
    REQ(crypto_lib, BIO_read);
    REQ(crypto_lib, BIO_write);
    REQ(crypto_lib, BIO_ctrl);
    REQ(crypto_lib, BIO_free);
    OPT(crypto_lib, OPENSSL_init_ssl);
#undef REQ
#undef OPT

    if (g_ossl.OPENSSL_init_ssl)
        g_ossl.OPENSSL_init_ssl(0, NULL);
    g_ossl_ok = 1;
    TRACE("schannel: loaded OpenSSL from the program's DLLs");
}

static int load_ossl(void)
{
    pthread_once(&g_ossl_once, ossl_once);
    return g_ossl_ok;
}

/* ---- credentials and contexts ---------------------------------------- */
#define CRED_MAGIC ((ULONG_PTR)0x5343484E) /* 'SCHN' */
#define CTX_MAGIC ((ULONG_PTR)0x53435458)  /* 'SCTX' */
#define TLS_MAX_PLAIN 16384
#define TLS_MAX_TRAILER 64

typedef struct {
    SSL_CTX *ctx;
    int verify_peer, verify_host, manual;
} schannel_cred;

typedef struct {
    schannel_cred *cred;
    SSL *ssl;
    BIO *wbio;
    int handshake_done, shutdown, fed;
    unsigned char plain[TLS_MAX_PLAIN + 64];
} schannel_ctx;

static int ci_contains(const char *s, const char *needle)
{
    size_t n;
    if (!s || !needle || !(n = strlen(needle)))
        return 0;
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && (s[i] | 32) == (needle[i] | 32))
            i++;
        if (i == n)
            return 1;
    }
    return 0;
}

static int is_schannel_package(const char *p)
{
    /* "Schannel" and libcurl's UNISP_NAME, "Microsoft Unified Security Protocol Provider". */
    return ci_contains(p, "schannel") || ci_contains(p, "unified");
}

static schannel_cred *cred_from(void *handle)
{
    if (!handle)
        return NULL;
    ULONG_PTR *h = handle;
    if (h[1] != CRED_MAGIC)
        return NULL;
    return (schannel_cred *)h[0];
}

static schannel_ctx *ctx_from(void *handle)
{
    if (!handle)
        return NULL;
    ULONG_PTR *h = handle;
    if (h[1] != CTX_MAGIC)
        return NULL;
    return (schannel_ctx *)h[0];
}

static void set_handle(void *handle, void *ptr, ULONG_PTR magic)
{
    ULONG_PTR *h = handle;
    h[0] = (ULONG_PTR)ptr;
    h[1] = magic;
}

static DWORD cred_flags(void *auth_data)
{
    DWORD ver = 0, flags = 0;
    if (!auth_data)
        return 0;
    memcpy(&ver, auth_data, sizeof ver);
    if (ver == SCH_CREDENTIALS_VERSION)
        memcpy(&flags, (char *)auth_data + SCH_CREDENTIALS_FLAGS_OFF, sizeof flags);
    else if (ver == SCHANNEL_CRED_VERSION)
        memcpy(&flags, (char *)auth_data + SCHANNEL_CRED_FLAGS_OFF, sizeof flags);
    return flags;
}

static void load_ca(SSL_CTX *ctx)
{
    const char *file = getenv("SSL_CERT_FILE");
    if (file && *file && g_ossl.SSL_CTX_load_verify_locations(ctx, file, NULL) == 1)
        return;
    if (g_ossl.SSL_CTX_load_verify_locations(ctx, "/etc/ssl/certs/ca-certificates.crt", NULL) == 1)
        return;
    if (g_ossl.SSL_CTX_load_verify_locations(ctx, "/etc/ssl/cert.pem", NULL) == 1)
        return;
    if (g_ossl.SSL_CTX_set_default_verify_paths)
        g_ossl.SSL_CTX_set_default_verify_paths(ctx);
}

/* True only for a dotted-quad IPv4 literal. A DNS name must reach SSL_set1_host, or a hostname made
 * of hex digits and dots would silently skip certificate name checking. */
static int looks_like_ip(const char *h)
{
    int parts = 0, digits = 0, value = 0;
    if (strchr(h, ':'))
        return 1; /* IPv6 literal: SSL_set1_host only expresses DNS names */
    for (const char *p = h; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            value = value * 10 + (*p - '0');
            if (value > 255 || ++digits > 3)
                return 0;
        } else if (*p == '.') {
            if (!digits)
                return 0;
            parts++;
            digits = value = 0;
        } else {
            return 0;
        }
    }
    return parts == 3 && digits > 0;
}

static schannel_ctx *new_context(schannel_cred *cr, const char *host, int verify_host,
                                 const unsigned char *alpn, unsigned int alpn_len)
{
    TRACE("schannel: new_context host=%s verify_host=%d alpn=%u", host ? host : "(null)", verify_host,
          alpn_len);
    schannel_ctx *c = calloc(1, sizeof *c);
    if (!c)
        return NULL;
    c->cred = cr;
    c->ssl = g_ossl.SSL_new(cr->ctx);
    c->wbio = g_ossl.BIO_new(g_ossl.BIO_s_mem());
    if (!c->ssl || !c->wbio) {
        if (c->ssl)
            g_ossl.SSL_free(c->ssl);
        else if (c->wbio)
            g_ossl.BIO_free(c->wbio);
        free(c);
        return NULL;
    }
    g_ossl.SSL_set0_wbio(c->ssl, c->wbio);
    /* SSL_do_handshake needs both directions; the initial read BIO is empty and reports
     * WANT_READ after the ClientHello is written. */
    BIO *rbio = g_ossl.BIO_new(g_ossl.BIO_s_mem());
    if (!rbio) {
        g_ossl.SSL_free(c->ssl);
        free(c);
        return NULL;
    }
    g_ossl.SSL_set0_rbio(c->ssl, rbio);
    g_ossl.SSL_set_connect_state(c->ssl);
    if (host && *host) {
        if (!looks_like_ip(host))
            g_ossl.SSL_ctrl(c->ssl, SSL_CTRL_SET_TLSEXT_HOSTNAME, TLSEXT_NAMETYPE_host_name, (void *)host);
        if (cr->verify_peer && !cr->manual && verify_host && g_ossl.SSL_set1_host)
            g_ossl.SSL_set1_host(c->ssl, host);
    }
    if (alpn && alpn_len && g_ossl.SSL_set_alpn_protos)
        g_ossl.SSL_set_alpn_protos(c->ssl, alpn, alpn_len);
    return c;
}

static void free_context(schannel_ctx *c)
{
    if (!c)
        return;
    if (c->ssl)
        g_ossl.SSL_free(c->ssl);
    free(c);
}

static LONG drain_output(schannel_ctx *c, SecBufferDesc *out)
{
    if (out)
        for (DWORD i = 0; i < out->cBuffers; i++) {
            out->pBuffers[i].BufferType = SECBUFFER_EMPTY;
            out->pBuffers[i].cbBuffer = 0;
            out->pBuffers[i].pvBuffer = NULL;
        }
    int n = (int)g_ossl.BIO_ctrl(c->wbio, BIO_CTRL_PENDING, 0, NULL);
    if (n <= 0 || !out || out->cBuffers == 0)
        return SEC_E_OK;
    unsigned char *p = malloc((size_t)n);
    if (!p)
        return SEC_E_INTERNAL_ERROR;
    int got = g_ossl.BIO_read(c->wbio, p, n);
    if (got <= 0) {
        free(p);
        return SEC_E_INTERNAL_ERROR;
    }
    out->pBuffers[0].BufferType = SECBUFFER_TOKEN;
    out->pBuffers[0].pvBuffer = p;
    out->pBuffers[0].cbBuffer = (DWORD)got;
    return SEC_E_OK;
}

static LONG verify_error(SSL *ssl)
{
    long v = g_ossl.SSL_get_verify_result(ssl);
    if (v == 62 /* X509_V_ERR_HOSTNAME_MISMATCH */)
        return SEC_E_WRONG_PRINCIPAL;
    if (v != 0)
        return SEC_E_UNTRUSTED_ROOT;
    return SEC_E_ILLEGAL_MESSAGE;
}

/* ---- SSPI functions --------------------------------------------------- */
API(secur32, LONG, AcquireCredentialsHandleA,
    (char *principal, char *package, DWORD use, void *logon_id, void *auth_data, void *get_key,
     void *get_key_arg, void *cred_out, void *expiry))
{
    (void)principal;
    (void)use;
    (void)logon_id;
    (void)get_key;
    (void)get_key_arg;
    (void)expiry;
    if (!cred_out || !load_ossl() || !is_schannel_package(package))
        return SEC_E_SECPKG_NOT_FOUND;

    schannel_cred *cr = calloc(1, sizeof *cr);
    if (!cr)
        return SEC_E_INTERNAL_ERROR;
    DWORD flags = cred_flags(auth_data);
    cr->manual = (flags & SCH_CRED_MANUAL_CRED_VALIDATION) != 0;
    cr->verify_host = (flags & SCH_CRED_NO_SERVERNAME_CHECK) == 0;
    cr->verify_peer = 1;
    cr->ctx = g_ossl.SSL_CTX_new(g_ossl.TLS_client_method());
    if (!cr->ctx) {
        free(cr);
        return SEC_E_INTERNAL_ERROR;
    }
    g_ossl.SSL_CTX_ctrl(cr->ctx, SSL_CTRL_SET_MIN_PROTO_VERSION, TLS1_2_VERSION, NULL);
    g_ossl.SSL_CTX_ctrl(cr->ctx, SSL_CTRL_SET_MAX_PROTO_VERSION, TLS1_3_VERSION, NULL);
    g_ossl.SSL_CTX_set_verify(cr->ctx, (cr->manual || !cr->verify_peer) ? SSL_VERIFY_NONE : SSL_VERIFY_PEER,
                              NULL);
    g_ossl.SSL_CTX_set_cipher_list(cr->ctx, "ECDHE+AESGCM:ECDHE+CHACHA20:!aNULL:!MD5");
    if (g_ossl.SSL_CTX_set_ciphersuites)
        g_ossl.SSL_CTX_set_ciphersuites(cr->ctx,
                                        "TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256:"
                                        "TLS_AES_128_GCM_SHA256");
    g_ossl.SSL_CTX_ctrl(cr->ctx, SSL_CTRL_SET_READ_AHEAD, 0, NULL);
    if (!cr->manual)
        load_ca(cr->ctx);
    set_handle(cred_out, cr, CRED_MAGIC);
    return SEC_E_OK;
}

API(secur32, LONG, AcquireCredentialsHandleW,
    (WCHAR *principal, WCHAR *package, DWORD use, void *logon_id, void *auth_data, void *get_key,
     void *get_key_arg, void *cred_out, void *expiry))
{
    char *pkg = package ? aw_w2u(package, -1) : NULL;
    LONG rc = __aw_secur32_AcquireCredentialsHandleA((char *)principal, pkg, use, logon_id, auth_data, get_key,
                                                     get_key_arg, cred_out, expiry);
    free(pkg);
    return rc;
}

API(secur32, LONG, FreeCredentialsHandle, (void *cred))
{
    schannel_cred *cr = cred_from(cred);
    if (!cr)
        return SEC_E_INVALID_HANDLE;
    if (cr->ctx)
        g_ossl.SSL_CTX_free(cr->ctx);
    free(cr);
    ULONG_PTR *h = cred;
    h[0] = h[1] = 0;
    return SEC_E_OK;
}

API(secur32, LONG, InitializeSecurityContextA,
    (void *cred, void *ctx_in, const char *target, DWORD req_flags, DWORD reserved1, DWORD target_data_rep,
     void *input, DWORD reserved2, void *ctx_out, void *output, DWORD *attrs, long long *expiry))
{
    TRACE("schannel: ISC entry ctx=%p target=%s", ctx_in, target ? target : "(null)");
    (void)reserved1;
    (void)target_data_rep;
    (void)reserved2;
    schannel_cred *cr = cred_from(cred);
    if (!cr)
        return SEC_E_INVALID_HANDLE;

    schannel_ctx *c = ctx_from(ctx_in);
    SecBufferDesc *in = input, *out = output;
    if (!c) {
        if (!ctx_out)
            return SEC_E_INVALID_HANDLE;
        const unsigned char *alpn = NULL;
        unsigned int alpn_len = 0;
        if (in && in->cBuffers > 0 && in->pBuffers[0].BufferType == SECBUFFER_APPLICATION_PROTOCOLS &&
            in->pBuffers[0].cbBuffer >= 10) {
            unsigned char *b = in->pBuffers[0].pvBuffer;
            DWORD ext;
            WORD list_len;
            memcpy(&ext, b + 4, sizeof ext);
            memcpy(&list_len, b + 8, sizeof list_len);
            /* SecApplicationProtocolNegotiationExt_ALPN == 2, not 0. */
            if (ext == 2 && list_len <= in->pBuffers[0].cbBuffer - 10) {
                alpn = b + 10;
                alpn_len = list_len;
            }
        }
        c = new_context(cr, target, cr->verify_host, alpn, alpn_len);
        if (!c)
            return SEC_E_INTERNAL_ERROR;
        set_handle(ctx_out, c, CTX_MAGIC);
    } else if (c->shutdown) {
        LONG rc = drain_output(c, out);
        if (attrs)
            *attrs = req_flags;
        if (expiry)
            *expiry = 0;
        return rc;
    } else if (in && in->cBuffers > 0 && in->pBuffers[0].BufferType == SECBUFFER_TOKEN &&
               in->pBuffers[0].cbBuffer > 0) {
        BIO *rbio = g_ossl.BIO_new_mem_buf(in->pBuffers[0].pvBuffer, (int)in->pBuffers[0].cbBuffer);
        if (!rbio)
            return SEC_E_INTERNAL_ERROR;
        g_ossl.SSL_set0_rbio(c->ssl, rbio);
    }

    int r = g_ossl.SSL_do_handshake(c->ssl);
    LONG rc;
    if (r == 1) {
        c->handshake_done = 1;
        rc = SEC_E_OK;
    } else {
        int e = g_ossl.SSL_get_error(c->ssl, r);
        TRACE("schannel: ISC handshake r=%d error=%d verify=%ld", r, e, g_ossl.SSL_get_verify_result(c->ssl));
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE)
            rc = SEC_I_CONTINUE_NEEDED;
        else if (e == SSL_ERROR_ZERO_RETURN)
            rc = SEC_E_ILLEGAL_MESSAGE;
        else
            rc = verify_error(c->ssl);
    }
    if (attrs)
        *attrs = req_flags;
    if (expiry)
        *expiry = 0;
    LONG d = drain_output(c, out);
    if (d != SEC_E_OK)
        return d;
    if (ctx_out)
        set_handle(ctx_out, c, CTX_MAGIC);
    return rc;
}

API(secur32, LONG, InitializeSecurityContextW,
    (void *cred, void *ctx_in, const WCHAR *target, DWORD req_flags, DWORD reserved1, DWORD target_data_rep,
     void *input, DWORD reserved2, void *ctx_out, void *output, DWORD *attrs, long long *expiry))
{
    char *host = target ? aw_w2u(target, -1) : NULL;
    LONG rc = __aw_secur32_InitializeSecurityContextA(cred, ctx_in, host, req_flags, reserved1, target_data_rep,
                                                      input, reserved2, ctx_out, output, attrs, expiry);
    free(host);
    return rc;
}

API(secur32, LONG, DeleteSecurityContext, (void *ctx))
{
    schannel_ctx *c = ctx_from(ctx);
    if (!c)
        return SEC_E_INVALID_HANDLE;
    ULONG_PTR *h = ctx;
    h[0] = h[1] = 0;
    free_context(c);
    return SEC_E_OK;
}

API(secur32, LONG, CompleteAuthToken, (void *ctx, void *token))
{
    (void)ctx;
    (void)token;
    return SEC_E_OK;
}

API(secur32, LONG, ApplyControlToken, (void *ctx, void *msg))
{
    schannel_ctx *c = ctx_from(ctx);
    SecBufferDesc *m = msg;
    if (!c)
        return SEC_E_INVALID_HANDLE;
    if (m && m->cBuffers > 0 && m->pBuffers[0].BufferType == SECBUFFER_TOKEN &&
        m->pBuffers[0].cbBuffer >= sizeof(DWORD)) {
        DWORD shut;
        memcpy(&shut, m->pBuffers[0].pvBuffer, sizeof shut);
        if (shut == SCHANNEL_SHUTDOWN) {
            c->shutdown = 1;
            g_ossl.SSL_shutdown(c->ssl);
            return SEC_E_OK;
        }
    }
    return SEC_E_UNSUPPORTED_FUNCTION;
}

API(secur32, LONG, QueryContextAttributesA, (void *ctx, DWORD attr, void *out))
{
    schannel_ctx *c = ctx_from(ctx);
    TRACE("schannel: QueryContextAttributes attr=%u", attr);
    if (!c)
        return SEC_E_INVALID_HANDLE;
    if (attr == SECPKG_ATTR_STREAM_SIZES) {
        DWORD *s = out;
        s[0] = 5;
        s[1] = TLS_MAX_TRAILER;
        s[2] = TLS_MAX_PLAIN;
        s[3] = 4;
        s[4] = 0;
        return SEC_E_OK;
    }
    if (attr == SECPKG_ATTR_APPLICATION_PROTOCOL) {
        struct {
            LONG status, ext;
            unsigned char size;
            unsigned char id[255];
        } *p = out;
        memset(p, 0, sizeof *p);
        p->ext = 0; /* SecApplicationProtocolNegotiationExt_ALPN */
        const unsigned char *proto = NULL;
        unsigned int len = 0;
        if (g_ossl.SSL_get0_alpn_selected) {
            TRACE("schannel: alpn fn=%p", (void *)g_ossl.SSL_get0_alpn_selected);
            int got = g_ossl.SSL_get0_alpn_selected(c->ssl, &proto, &len);
            TRACE("schannel: alpn got=%d proto=%p len=%u", got, (void *)proto, len);
            if (got == 1 && len) {
                p->status = 1; /* SecApplicationProtocolNegotiationStatus_Success */
                p->ext = 2;    /* SecApplicationProtocolNegotiationExt_ALPN */
                if (len > 255)
                    len = 255;
                p->size = (unsigned char)len;
                memcpy(p->id, proto, len);
            }
        }
        TRACE("schannel: QueryContextAttributes done");
        return SEC_E_OK;
    }
    if (attr == SECPKG_ATTR_REMOTE_CERT_CONTEXT)
        return SEC_E_UNSUPPORTED_FUNCTION;
    return SEC_E_UNSUPPORTED_FUNCTION;
}

API(secur32, LONG, QueryContextAttributesW, (void *ctx, DWORD attr, void *out))
{
    return __aw_secur32_QueryContextAttributesA(ctx, attr, out);
}

API(secur32, LONG, EncryptMessage, (void *ctx, DWORD qop, void *message, DWORD seq))
{
    (void)qop;
    (void)seq;
    schannel_ctx *c = ctx_from(ctx);
    SecBufferDesc *m = message;
    if (!c || !m || m->cBuffers < 3)
        return SEC_E_INVALID_HANDLE;
    SecBuffer *h = &m->pBuffers[0], *d = &m->pBuffers[1], *t = &m->pBuffers[2];
    int len = (int)d->cbBuffer;
    TRACE("schannel: EncryptMessage len=%d", len);
    if (len < 0 || len > TLS_MAX_PLAIN)
        return SEC_E_BUFFER_TOO_SMALL;
    int w = g_ossl.SSL_write(c->ssl, d->pvBuffer, len);
    if (w != len)
        return SEC_E_INTERNAL_ERROR;
    int n = (int)g_ossl.BIO_ctrl(c->wbio, BIO_CTRL_PENDING, 0, NULL);
    if (n < 5 + len || (DWORD)n > h->cbBuffer + d->cbBuffer + t->cbBuffer) {
        /* The caller's buffers cannot hold this record (or OpenSSL produced something unexpected).
         * Drop it, or the next message would be prefixed with an old record. */
        int left = n > 0 ? n : 0;
        unsigned char tmp[512];
        while (left > 0) {
            int k = left < (int)sizeof tmp ? left : (int)sizeof tmp;
            if (g_ossl.BIO_read(c->wbio, tmp, k) != k)
                break;
            left -= k;
        }
        return n < 5 + len ? SEC_E_INTERNAL_ERROR : SEC_E_BUFFER_TOO_SMALL;
    }
    int got = g_ossl.BIO_read(c->wbio, h->pvBuffer, n);
    if (got != n)
        return SEC_E_INTERNAL_ERROR;
    TRACE("schannel: EncryptMessage n=%d got=%d", n, got);
    /* Schannel contract: the DATA buffer keeps the plaintext length (curl returns it as the number of
     * unencrypted bytes sent), the TLS record header is 5 bytes, and everything OpenSSL appended
     * after the ciphertext (TLS 1.3 inner content type + AEAD tag) becomes the trailer. AEAD keeps
     * the ciphertext the same length as the plaintext, so plain + trailer == n. */
    int plain = len;
    h->BufferType = SECBUFFER_STREAM_HEADER;
    h->cbBuffer = 5;
    d->BufferType = SECBUFFER_DATA;
    d->pvBuffer = (char *)h->pvBuffer + 5;
    d->cbBuffer = (DWORD)plain;
    t->BufferType = SECBUFFER_STREAM_TRAILER;
    t->pvBuffer = (char *)h->pvBuffer + 5 + plain;
    t->cbBuffer = (DWORD)(n - 5 - plain);
    TRACE("schannel: EncryptMessage out h=%u d=%u t=%u", h->cbBuffer, d->cbBuffer, t->cbBuffer);
    if (m->cBuffers > 3) {
        m->pBuffers[3].BufferType = SECBUFFER_EMPTY;
        m->pBuffers[3].cbBuffer = 0;
        m->pBuffers[3].pvBuffer = NULL;
    }
    return SEC_E_OK;
}

API(secur32, LONG, DecryptMessage, (void *ctx, void *message, DWORD seq, DWORD *qop))
{
    (void)seq;
    schannel_ctx *c = ctx_from(ctx);
    SecBufferDesc *m = message;
    /* Schannel's contract: DATA in, then DATA out, an EMPTY and an EXTRA slot. Requiring four avoids
     * writing the EXTRA buffer past the caller's array. */
    if (!c || !m || m->cBuffers < 4)
        return SEC_E_INVALID_HANDLE;
    if (qop)
        *qop = 0;
    SecBuffer *in = &m->pBuffers[0];
    DWORD in_len = in->cbBuffer;
    TRACE("schannel: DecryptMessage in=%u fed=%d", in_len, c->fed);
    if (c->fed > (int)in_len)
        c->fed = 0;
    int new_len = (int)in_len - c->fed;
    BIO *rbio = g_ossl.BIO_new_mem_buf((char *)in->pvBuffer + c->fed, new_len);
    if (!rbio)
        return SEC_E_INTERNAL_ERROR;
    g_ossl.SSL_set0_rbio(c->ssl, rbio);
    int n = g_ossl.SSL_read(c->ssl, c->plain, sizeof c->plain);
    int pending = (int)g_ossl.BIO_ctrl(rbio, BIO_CTRL_PENDING, 0, NULL);
    int consumed = c->fed + (new_len - pending);

    if (n > 0) {
        m->pBuffers[1].BufferType = SECBUFFER_DATA;
        m->pBuffers[1].pvBuffer = c->plain;
        m->pBuffers[1].cbBuffer = (DWORD)n;
        int extra = (int)in_len - consumed;
        if (extra > 0) {
            m->pBuffers[3].BufferType = SECBUFFER_EXTRA;
            m->pBuffers[3].cbBuffer = (DWORD)extra;
            m->pBuffers[3].pvBuffer = NULL;
        } else if (m->cBuffers > 3) {
            m->pBuffers[3].BufferType = SECBUFFER_EMPTY;
            m->pBuffers[3].cbBuffer = 0;
            m->pBuffers[3].pvBuffer = NULL;
        }
        if (m->cBuffers > 2) {
            m->pBuffers[2].BufferType = SECBUFFER_EMPTY;
            m->pBuffers[2].cbBuffer = 0;
            m->pBuffers[2].pvBuffer = NULL;
        }
        c->fed = 0;
        return SEC_E_OK;
    }
    int e = g_ossl.SSL_get_error(c->ssl, n);
    if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
        /* Keep the bytes OpenSSL did not consume; libcurl will hand them back with more data. */
        c->fed = consumed;
        return SEC_E_INCOMPLETE_MESSAGE;
    }
    c->fed = 0;
    if (e == SSL_ERROR_ZERO_RETURN)
        return SEC_I_CONTEXT_EXPIRED;
    return SEC_E_MESSAGE_ALTERED;
}

API(secur32, LONG, FreeContextBuffer, (void *p))
{
    free(p);
    return SEC_E_OK;
}

typedef struct {
    DWORD fCapabilities;
    WORD wVersion, wRPCID;
    DWORD cbMaxToken;
    char *Name, *Comment;
} SecPkgInfoA;
typedef struct {
    DWORD fCapabilities;
    WORD wVersion, wRPCID;
    DWORD cbMaxToken;
    WCHAR *Name, *Comment;
} SecPkgInfoW;

static LONG make_pkg_info(void **out, int wide)
{
    if (!out)
        return SEC_E_INVALID_HANDLE;
    if (!wide) {
        size_t n = sizeof(SecPkgInfoA) + 2 * 16;
        SecPkgInfoA *p = calloc(1, n);
        if (!p)
            return SEC_E_INTERNAL_ERROR;
        p->fCapabilities = 1;
        p->wVersion = 1;
        p->cbMaxToken = TLS_MAX_PLAIN + 2048;
        p->Name = (char *)(p + 1);
        strcpy(p->Name, "Schannel");
        p->Comment = p->Name + 16;
        strcpy(p->Comment, "Schannel");
        *out = p;
    } else {
        size_t n = sizeof(SecPkgInfoW) + 2 * 16 * sizeof(WCHAR);
        SecPkgInfoW *p = calloc(1, n);
        if (!p)
            return SEC_E_INTERNAL_ERROR;
        p->fCapabilities = 1;
        p->wVersion = 1;
        p->cbMaxToken = TLS_MAX_PLAIN + 2048;
        p->Name = (WCHAR *)(p + 1);
        for (int i = 0; i < 8; i++)
            p->Name[i] = "Schannel"[i];
        p->Comment = p->Name + 16;
        for (int i = 0; i < 8; i++)
            p->Comment[i] = "Schannel"[i];
        *out = p;
    }
    return SEC_E_OK;
}

API(secur32, LONG, QuerySecurityPackageInfoA, (const char *package, void **info))
{
    if (!is_schannel_package(package))
        return SEC_E_SECPKG_NOT_FOUND;
    if (!load_ossl())
        return SEC_E_SECPKG_NOT_FOUND;
    return make_pkg_info(info, 0);
}

API(secur32, LONG, QuerySecurityPackageInfoW, (const WCHAR *package, void **info))
{
    char *p = package ? aw_w2u(package, -1) : NULL;
    if (!p || !is_schannel_package(p) || !load_ossl()) {
        free(p);
        return SEC_E_SECPKG_NOT_FOUND;
    }
    free(p);
    return make_pkg_info(info, 1);
}

API(secur32, LONG, EnumerateSecurityPackagesA, (DWORD *count, void **packages))
{
    if (!load_ossl())
        return SEC_E_SECPKG_NOT_FOUND;
    LONG rc = make_pkg_info(packages, 0);
    if (rc == SEC_E_OK && count)
        *count = 1;
    return rc;
}

API(secur32, LONG, EnumerateSecurityPackagesW, (DWORD *count, void **packages))
{
    if (!load_ossl())
        return SEC_E_SECPKG_NOT_FOUND;
    LONG rc = make_pkg_info(packages, 1);
    if (rc == SEC_E_OK && count)
        *count = 1;
    return rc;
}

API(secur32, LONG, QueryCredentialsAttributesA, (void *cred, DWORD attr, void *out))
{
    (void)cred;
    (void)attr;
    (void)out;
    return SEC_E_UNSUPPORTED_FUNCTION;
}
API(secur32, LONG, QueryCredentialsAttributesW, (void *cred, DWORD attr, void *out))
{
    return __aw_secur32_QueryCredentialsAttributesA(cred, attr, out);
}
API(secur32, LONG, ImpersonateSecurityContext, (void *ctx))
{
    (void)ctx;
    return SEC_E_UNSUPPORTED_FUNCTION;
}
API(secur32, LONG, RevertSecurityContext, (void *ctx))
{
    (void)ctx;
    return SEC_E_UNSUPPORTED_FUNCTION;
}
API(secur32, LONG, MakeSignature, (void *ctx, DWORD qop, void *msg, DWORD seq))
{
    (void)ctx;
    (void)qop;
    (void)msg;
    (void)seq;
    return SEC_E_UNSUPPORTED_FUNCTION;
}
API(secur32, LONG, VerifySignature, (void *ctx, void *msg, DWORD seq, DWORD *qop))
{
    (void)ctx;
    (void)msg;
    (void)seq;
    (void)qop;
    return SEC_E_UNSUPPORTED_FUNCTION;
}
API(secur32, LONG, AcceptSecurityContext, (void *a, void *b, void *c, DWORD d, DWORD e, void *f, void *g,
                                           void *h, DWORD *i, long long *j))
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    (void)g;
    (void)h;
    (void)i;
    (void)j;
    return SEC_E_UNSUPPORTED_FUNCTION;
}

/* ---- the function table libcurl's Schannel backend asks for ---------- */
typedef struct {
    DWORD dwVersion;
    void *EnumerateSecurityPackages;
    void *QueryCredentialsAttributes;
    void *AcquireCredentialsHandle;
    void *FreeCredentialHandle;
    void *Reserved2;
    void *InitializeSecurityContext;
    void *AcceptSecurityContext;
    void *CompleteAuthToken;
    void *DeleteSecurityContext;
    void *ApplyControlToken;
    void *QueryContextAttributes;
    void *ImpersonateSecurityContext;
    void *RevertSecurityContext;
    void *MakeSignature;
    void *VerifySignature;
    void *FreeContextBuffer;
    void *QuerySecurityPackageInfo;
    void *Reserved3;
    void *Reserved4;
    void *ExportSecurityContext;
    void *ImportSecurityContext;
    void *AddCredentials;
    void *Reserved8;
    void *QuerySecurityContextToken;
    void *EncryptMessage;
    void *DecryptMessage;
    void *SetContextAttributes;
    void *SetCredentialsAttributes;
    void *ChangeAccountPassword;
    void *QueryContextAttributesEx;
    void *QueryCredentialsAttributesEx;
} SecurityFunctionTable;

static const SecurityFunctionTable g_table_a = {
    1,
    (void *)__aw_secur32_EnumerateSecurityPackagesA,
    (void *)__aw_secur32_QueryCredentialsAttributesA,
    (void *)__aw_secur32_AcquireCredentialsHandleA,
    (void *)__aw_secur32_FreeCredentialsHandle,
    NULL,
    (void *)__aw_secur32_InitializeSecurityContextA,
    (void *)__aw_secur32_AcceptSecurityContext,
    (void *)__aw_secur32_CompleteAuthToken,
    (void *)__aw_secur32_DeleteSecurityContext,
    (void *)__aw_secur32_ApplyControlToken,
    (void *)__aw_secur32_QueryContextAttributesA,
    (void *)__aw_secur32_ImpersonateSecurityContext,
    (void *)__aw_secur32_RevertSecurityContext,
    (void *)__aw_secur32_MakeSignature,
    (void *)__aw_secur32_VerifySignature,
    (void *)__aw_secur32_FreeContextBuffer,
    (void *)__aw_secur32_QuerySecurityPackageInfoA,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    (void *)__aw_secur32_EncryptMessage,
    (void *)__aw_secur32_DecryptMessage,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
};

static const SecurityFunctionTable g_table_w = {
    1,
    (void *)__aw_secur32_EnumerateSecurityPackagesW,
    (void *)__aw_secur32_QueryCredentialsAttributesW,
    (void *)__aw_secur32_AcquireCredentialsHandleW,
    (void *)__aw_secur32_FreeCredentialsHandle,
    NULL,
    (void *)__aw_secur32_InitializeSecurityContextW,
    (void *)__aw_secur32_AcceptSecurityContext,
    (void *)__aw_secur32_CompleteAuthToken,
    (void *)__aw_secur32_DeleteSecurityContext,
    (void *)__aw_secur32_ApplyControlToken,
    (void *)__aw_secur32_QueryContextAttributesW,
    (void *)__aw_secur32_ImpersonateSecurityContext,
    (void *)__aw_secur32_RevertSecurityContext,
    (void *)__aw_secur32_MakeSignature,
    (void *)__aw_secur32_VerifySignature,
    (void *)__aw_secur32_FreeContextBuffer,
    (void *)__aw_secur32_QuerySecurityPackageInfoW,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    (void *)__aw_secur32_EncryptMessage,
    (void *)__aw_secur32_DecryptMessage,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
};

API(secur32, void *, InitSecurityInterfaceA, (void))
{
    if (!load_ossl())
        return NULL;
    return (void *)&g_table_a;
}

API(secur32, void *, InitSecurityInterfaceW, (void))
{
    if (!load_ossl())
        return NULL;
    return (void *)&g_table_w;
}

/* The APC-Ex helper in quserex.dll exports these; without the kernel driver QueueUserAPCEx_Init
 * returns FALSE (pthreads-win32 then uses its ordinary cancellation path), and QUSEREX.DLL loads
 * successfully as it does on a Windows machine that has the DLL but not the driver. */
API(quserex, BOOL, QueueUserAPCEx, (void *fn, HANDLE thread, DWORD flags))
{
    (void)fn;
    (void)thread;
    (void)flags;
    return (aw_set_last_error(50 /* ERROR_NOT_SUPPORTED */), FALSE);
}

API(quserex, BOOL, QueueUserAPCEx_Init, (void))
{
    return (aw_set_last_error(50), FALSE);
}

API(quserex, BOOL, QueueUserAPCEx_Fini, (void)) { return TRUE; }