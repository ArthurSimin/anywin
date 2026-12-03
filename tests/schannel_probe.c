/* Schannel regression probe: drives the SSPI surface runtime/secur32.c exposes to libcurl and checks
 * the buffer contract a TLS program depends on. It is relinked with a stub OpenSSL
 * (tests/schannel_fake_openssl.c) so the token loop and the header/data/trailer split are observable
 * without real crypto or a network. The bug this guards: EncryptMessage must report the plaintext
 * length in the DATA buffer, not the ciphertext record length. */
#define SECURITY_WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sspi.h>
#include <stdio.h>
#include <string.h>

/* libcurl's Schannel backend asks for this package by name; Mingw headers do not define it. */
#define UNISP_NAME_W L"Microsoft Unified Security Protocol Provider"

static int fails;
#define CHECK(c, msg)                                                                                      \
    do {                                                                                                   \
        if (c)                                                                                             \
            printf("ok   %s\n", msg);                                                                      \
        else {                                                                                             \
            printf("FAIL %s\n", msg);                                                                      \
            fails++;                                                                                       \
        }                                                                                                  \
    } while (0)

#define CHECKHR(x, want, msg)                                                                              \
    do {                                                                                                   \
        SECURITY_STATUS st_ = (x);                                                                         \
        if (st_ == (want))                                                                                 \
            printf("ok   %s\n", msg);                                                                      \
        else {                                                                                             \
            printf("FAIL %s (hr 0x%08lx want 0x%08lx)\n", msg, (unsigned long)st_, (unsigned long)(want));  \
            fails++;                                                                                       \
        }                                                                                                  \
    } while (0)

static void set_buf(SecBuffer *b, DWORD type, void *p, DWORD n)
{
    b->BufferType = type;
    b->pvBuffer = p;
    b->cbBuffer = n;
}

int main(void)
{
    PSecurityFunctionTableW t = InitSecurityInterfaceW();
    CHECK(t != NULL, "InitSecurityInterfaceW returns a table");
    if (!t)
        return 1;
    CHECK(t->dwVersion == SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION, "table version");

    PSecPkgInfoW pkg = NULL;
    CHECKHR(t->QuerySecurityPackageInfoW((SEC_WCHAR *)UNISP_NAME_W, &pkg), SEC_E_OK,
            "QuerySecurityPackageInfoW UNISP");
    CHECK(pkg && pkg->fCapabilities != 0 && pkg->cbMaxToken > 0 && pkg->Name &&
              !wcscmp(pkg->Name, L"Schannel"),
          "package info filled");
    t->FreeContextBuffer(pkg);

    CredHandle cred;
    TimeStamp exp;
    memset(&cred, 0, sizeof cred);
    CHECKHR(t->AcquireCredentialsHandleW(NULL, (SEC_WCHAR *)UNISP_NAME_W, SECPKG_CRED_OUTBOUND, NULL, NULL,
                                        NULL, NULL, &cred, &exp),
            SEC_E_OK, "AcquireCredentialsHandleW UNISP");

    /* First call: produce the ClientHello. */
    SecBuffer tok;
    SecBufferDesc out;
    set_buf(&tok, SECBUFFER_EMPTY, NULL, 0);
    out.ulVersion = SECBUFFER_VERSION;
    out.cBuffers = 1;
    out.pBuffers = &tok;
    CtxtHandle ctx;
    ULONG attrs = 0;
    TimeStamp exp2;
    memset(&ctx, 0, sizeof ctx);
    CHECKHR(t->InitializeSecurityContextW(&cred, NULL, (SEC_WCHAR *)L"example.com", ISC_REQ_ALLOCATE_MEMORY, 0,
                                          SECURITY_NATIVE_DREP, NULL, 0, &ctx, &out, &attrs, &exp2),
            SEC_I_CONTINUE_NEEDED, "ISC first call needs more data");
    CHECK(tok.BufferType == SECBUFFER_TOKEN && tok.cbBuffer == 12, "ISC wrote the ClientHello token");
    DWORD hello_len = tok.cbBuffer;
    void *hello = tok.pvBuffer;
    if (hello)
        t->FreeContextBuffer(hello);

    /* Second call: feed the server token, handshake completes. */
    char server[] = "SRVH";
    SecBuffer in;
    SecBufferDesc in_desc;
    set_buf(&in, SECBUFFER_TOKEN, server, sizeof server - 1);
    in_desc.ulVersion = SECBUFFER_VERSION;
    in_desc.cBuffers = 1;
    in_desc.pBuffers = &in;
    set_buf(&tok, SECBUFFER_EMPTY, NULL, 0);
    out.pBuffers = &tok;
    CHECKHR(t->InitializeSecurityContextW(&cred, &ctx, (SEC_WCHAR *)L"example.com", ISC_REQ_ALLOCATE_MEMORY, 0,
                                          SECURITY_NATIVE_DREP, &in_desc, 0, &ctx, &out, &attrs, &exp2),
            SEC_E_OK, "ISC second call completes the handshake");
    if (tok.pvBuffer)
        t->FreeContextBuffer(tok.pvBuffer);
    CHECK(attrs == ISC_REQ_ALLOCATE_MEMORY, "ISC reports the requested flags");

    SecPkgContext_ApplicationProtocol alpn;
    memset(&alpn, 0, sizeof alpn);
    CHECKHR(t->QueryContextAttributesW(&ctx, SECPKG_ATTR_APPLICATION_PROTOCOL, &alpn), SEC_E_OK,
            "QueryContextAttributes APPLICATION_PROTOCOL");
    CHECK(alpn.ProtoNegoStatus == SecApplicationProtocolNegotiationStatus_Success &&
              alpn.ProtoNegoExt == SecApplicationProtocolNegotiationExt_ALPN && alpn.ProtocolIdSize == 8 &&
              !memcmp(alpn.ProtocolId, "http/1.1", 8),
          "ALPN reports http/1.1");

    SecPkgContext_StreamSizes sizes;
    memset(&sizes, 0, sizeof sizes);
    CHECKHR(t->QueryContextAttributesW(&ctx, SECPKG_ATTR_STREAM_SIZES, &sizes), SEC_E_OK, "STREAM_SIZES");
    CHECK(sizes.cbHeader == 5 && sizes.cbMaximumMessage >= 16384, "stream sizes usable");

    const char req[] = "GET / HTTP/1.1\r\nHost: example.com\r\n\r\n";
    DWORD n = (DWORD)sizeof req - 1;
    DWORD cap = sizes.cbHeader + n + sizes.cbTrailer;
    unsigned char *rec = calloc(1, cap);
    SecBuffer sb[4];
    SecBufferDesc msg;
    set_buf(&sb[0], SECBUFFER_STREAM_HEADER, rec, sizes.cbHeader);
    set_buf(&sb[1], SECBUFFER_DATA, rec + sizes.cbHeader, n);
    set_buf(&sb[2], SECBUFFER_STREAM_TRAILER, rec + sizes.cbHeader + n, sizes.cbTrailer);
    set_buf(&sb[3], SECBUFFER_EMPTY, NULL, 0);
    msg.ulVersion = SECBUFFER_VERSION;
    msg.cBuffers = 4;
    msg.pBuffers = sb;
    memcpy(sb[1].pvBuffer, req, n);

    CHECKHR(t->EncryptMessage(&ctx, 0, &msg, 0), SEC_E_OK, "EncryptMessage");
    CHECK(sb[1].cbBuffer == n, "DATA keeps the plaintext length");
    CHECK(sb[0].cbBuffer == 5, "header is 5 bytes");
    CHECK(sb[2].cbBuffer == 17, "trailer holds the AEAD tag");
    CHECK(sb[0].cbBuffer + sb[1].cbBuffer + sb[2].cbBuffer == 5 + n + 17, "header + plain + trailer == record");
    CHECK(sb[1].pvBuffer == rec + 5, "DATA points after the header");

    /* Decrypt the record the way libcurl does and get the request back. */
    unsigned char *copy = malloc(5 + n + 17);
    memcpy(copy, rec, 5 + n + 17);
    SecBuffer db[4];
    SecBufferDesc dm;
    set_buf(&db[0], SECBUFFER_DATA, copy, 5 + n + 17);
    set_buf(&db[1], SECBUFFER_EMPTY, NULL, 0);
    set_buf(&db[2], SECBUFFER_EMPTY, NULL, 0);
    set_buf(&db[3], SECBUFFER_EMPTY, NULL, 0);
    dm.ulVersion = SECBUFFER_VERSION;
    dm.cBuffers = 4;
    dm.pBuffers = db;
    DWORD qop = 0xdeadbeef;
    CHECKHR(t->DecryptMessage(&ctx, &dm, 0, &qop), SEC_E_OK, "DecryptMessage");
    CHECK(db[1].BufferType == SECBUFFER_DATA && db[1].cbBuffer == n && !memcmp(db[1].pvBuffer, req, n),
          "decrypted DATA is the request");
    CHECK(qop == 0, "qop cleared");
    free(copy);

    /* A split record must come back INCOMPLETE_MESSAGE and then still complete. */
    CHECKHR(t->EncryptMessage(&ctx, 0, &msg, 0), SEC_E_OK, "EncryptMessage (second record)");
    DWORD rec_len = 5 + n + 17;
    copy = malloc(rec_len);
    memcpy(copy, rec, rec_len);
    set_buf(&db[0], SECBUFFER_DATA, copy, rec_len / 2);
    set_buf(&db[1], SECBUFFER_EMPTY, NULL, 0);
    set_buf(&db[2], SECBUFFER_EMPTY, NULL, 0);
    set_buf(&db[3], SECBUFFER_EMPTY, NULL, 0);
    CHECKHR(t->DecryptMessage(&ctx, &dm, 0, &qop), SEC_E_INCOMPLETE_MESSAGE, "split record is incomplete");
    set_buf(&db[0], SECBUFFER_DATA, copy, rec_len);
    set_buf(&db[1], SECBUFFER_EMPTY, NULL, 0);
    CHECKHR(t->DecryptMessage(&ctx, &dm, 0, &qop), SEC_E_OK, "rest of the split record completes it");
    CHECK(db[1].BufferType == SECBUFFER_DATA && db[1].cbBuffer == n && !memcmp(db[1].pvBuffer, req, n),
          "split record decrypts to the request");
    free(copy);
    free(rec);

    /* Too little room for the trailer must be refused up front, so nothing is queued and the next
     * record still encrypts cleanly. */
    unsigned char small[5 + 8];
    SecBuffer ssb[3];
    SecBufferDesc smsg;
    set_buf(&ssb[0], SECBUFFER_STREAM_HEADER, small, 5);
    set_buf(&ssb[1], SECBUFFER_DATA, small + 5, 8);
    set_buf(&ssb[2], SECBUFFER_STREAM_TRAILER, NULL, 0);
    smsg.ulVersion = SECBUFFER_VERSION;
    smsg.cBuffers = 3;
    smsg.pBuffers = ssb;
    memcpy(ssb[1].pvBuffer, "12345678", 8);
    CHECKHR(t->EncryptMessage(&ctx, 0, &smsg, 0), SEC_E_BUFFER_TOO_SMALL, "trailer-less message refused");

    /* A descriptor without the EXTRA slot must be refused, not written past. */
    unsigned char junk[64] = {0};
    SecBuffer few[3];
    SecBufferDesc fdesc;
    set_buf(&few[0], SECBUFFER_DATA, junk, sizeof junk);
    set_buf(&few[1], SECBUFFER_EMPTY, NULL, 0);
    set_buf(&few[2], SECBUFFER_EMPTY, NULL, 0);
    fdesc.ulVersion = SECBUFFER_VERSION;
    fdesc.cBuffers = 3;
    fdesc.pBuffers = few;
    CHECKHR(t->DecryptMessage(&ctx, &fdesc, 0, &qop), SEC_E_INVALID_HANDLE, "3-buffer descriptor refused");

    CHECKHR(t->DeleteSecurityContext(&ctx), SEC_E_OK, "DeleteSecurityContext");
    CHECKHR(t->FreeCredentialsHandle(&cred), SEC_E_OK, "FreeCredentialsHandle");
    CHECK(hello_len == 12, "ClientHello length");

    if (fails) {
        printf("schannel_probe: FAIL (%d)\n", fails);
        return 1;
    }
    printf("schannel_probe: ok\n");
    return 0;
}