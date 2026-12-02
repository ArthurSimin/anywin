/* anywin runtime - crypt32 cryptographic messages (PKCS #7 / Authenticode signatures).
 *
 * PKCS #7 / CMS parsing is not implemented, and the certificate stores (misc_dlls.c) are always
 * empty.  CryptQueryObject therefore reports what Windows reports for an object that holds no
 * signed message or certificate it can use: it fails with CRYPT_E_NO_MATCH after checking that the
 * file or blob can be read at all.  That is the correct answer for an unsigned file, and the
 * "no usable signature" path of a signature check for a signed one.  No message handle is ever
 * produced, so CryptMsgGetParam has nothing valid to work on (ERROR_INVALID_HANDLE) and
 * CryptMsgClose accepts only NULL. */
#include "aw.h"
#include <errno.h>
#include <stdio.h>

#define CERT_QUERY_OBJECT_FILE 1
#define CERT_QUERY_OBJECT_BLOB 2
#define CRYPT_E_NO_MATCH 0x80092009u
#define ERR_INVALID_PARAMETER 87
#define ERR_INVALID_HANDLE 6

typedef struct {
    DWORD cbData;
    BYTE *pbData;
} CRYPT_BLOB;

API(crypt32, BOOL, CryptQueryObject,
    (DWORD type, const void *object, DWORD content_flags, DWORD format_flags, DWORD flags, DWORD *enc, DWORD *content,
     DWORD *format, void **store, void **msg, const void **ctx))
{
    (void)content_flags;
    (void)format_flags;
    (void)flags;
    if (enc)
        *enc = 0;
    if (content)
        *content = 0;
    if (format)
        *format = 0;
    if (store)
        *store = NULL;
    if (msg)
        *msg = NULL;
    if (ctx)
        *ctx = NULL;
    if (!object || (type != CERT_QUERY_OBJECT_FILE && type != CERT_QUERY_OBJECT_BLOB)) {
        aw_set_last_error(ERR_INVALID_PARAMETER);
        return FALSE;
    }
    if (type == CERT_QUERY_OBJECT_BLOB) {
        const CRYPT_BLOB *b = object;
        if (!b->pbData || !b->cbData) {
            aw_set_last_error(ERR_INVALID_PARAMETER);
            return FALSE;
        }
    } else {
        char *u = aw_unix_pathW(object);
        FILE *f = u ? fopen(u, "rb") : NULL;
        int e = errno;
        free(u);
        if (!f) {
            aw_set_last_error(aw_errno_to_win(e));
            return FALSE;
        }
        fclose(f);
    }
    aw_set_last_error(CRYPT_E_NO_MATCH);
    return FALSE;
}

API(crypt32, BOOL, CryptMsgGetParam, (void *msg, DWORD param, DWORD index, void *data, DWORD *cb))
{
    (void)msg;
    (void)param;
    (void)index;
    (void)data;
    (void)cb;
    aw_set_last_error(ERR_INVALID_HANDLE);
    return FALSE;
}

API(crypt32, BOOL, CryptMsgClose, (void *msg))
{
    if (!msg)
        return TRUE; /* closing nothing succeeds, as on Windows */
    aw_set_last_error(ERR_INVALID_HANDLE);
    return FALSE;
}
