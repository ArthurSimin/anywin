/* secur32: the SSPI surface, with no security packages installed.
 *
 * This runtime has no SSPI provider (no Kerberos, NTLM, Schannel or negotiate package), so every
 * call fails the way Windows fails when the named package is not present: acquiring credentials
 * gives SEC_E_NO_CREDENTIALS, a package lookup SEC_E_SECPKG_NOT_FOUND, and an operation on a
 * context that cannot exist SEC_E_INVALID_HANDLE. Querying the message functions of a missing
 * package gives SEC_E_UNSUPPORTED_FUNCTION. Callers that can use their own TLS/crypto (libcurl and
 * libssl ship one) take the failure as "SSPI not available" and continue. */
#include "aw.h"

#define SEC_E_INVALID_HANDLE ((LONG)0x80090301u)
#define SEC_E_UNSUPPORTED_FUNCTION ((LONG)0x80090302u)
#define SEC_E_SECPKG_NOT_FOUND ((LONG)0x80090305u)
#define SEC_E_NO_CREDENTIALS ((LONG)0x8009030Eu)

API(secur32, LONG, AcquireCredentialsHandleA,
    (const char *principal, const char *package, DWORD use, void *logon_id, void *auth_data, void *get_key,
     void *get_key_arg, void **cred, void *expiry))
{
    (void)principal;
    (void)package;
    (void)use;
    (void)logon_id;
    (void)auth_data;
    (void)get_key;
    (void)get_key_arg;
    (void)expiry;
    if (cred)
        *cred = NULL;
    return SEC_E_NO_CREDENTIALS;
}

API(secur32, LONG, AcquireCredentialsHandleW,
    (const WCHAR *principal, const WCHAR *package, DWORD use, void *logon_id, void *auth_data, void *get_key,
     void *get_key_arg, void **cred, void *expiry))
{
    (void)principal;
    (void)package;
    (void)use;
    (void)logon_id;
    (void)auth_data;
    (void)get_key;
    (void)get_key_arg;
    (void)expiry;
    if (cred)
        *cred = NULL;
    return SEC_E_NO_CREDENTIALS;
}

API(secur32, LONG, FreeCredentialsHandle, (void *cred))
{
    (void)cred;
    return SEC_E_INVALID_HANDLE;
}

API(secur32, LONG, InitializeSecurityContextA,
    (void *cred, void *context, const char *target, DWORD req, DWORD reserved1, DWORD reserved2, void *input,
     DWORD reserved3, void *new_context, void *output, DWORD *attrs, void *expiry))
{
    (void)cred;
    (void)context;
    (void)target;
    (void)req;
    (void)reserved1;
    (void)reserved2;
    (void)input;
    (void)reserved3;
    (void)output;
    (void)expiry;
    if (new_context)
        *(void **)new_context = NULL;
    if (attrs)
        *attrs = 0;
    return SEC_E_NO_CREDENTIALS;
}

API(secur32, LONG, InitializeSecurityContextW,
    (void *cred, void *context, const WCHAR *target, DWORD req, DWORD reserved1, DWORD reserved2, void *input,
     DWORD reserved3, void *new_context, void *output, DWORD *attrs, void *expiry))
{
    (void)cred;
    (void)context;
    (void)target;
    (void)req;
    (void)reserved1;
    (void)reserved2;
    (void)input;
    (void)reserved3;
    (void)output;
    (void)expiry;
    if (new_context)
        *(void **)new_context = NULL;
    if (attrs)
        *attrs = 0;
    return SEC_E_NO_CREDENTIALS;
}

API(secur32, LONG, DeleteSecurityContext, (void *context))
{
    (void)context;
    return SEC_E_INVALID_HANDLE;
}

API(secur32, LONG, CompleteAuthToken, (void *context, void *token))
{
    (void)context;
    (void)token;
    return SEC_E_INVALID_HANDLE;
}

API(secur32, LONG, QuerySecurityPackageInfoA, (const char *package, void **info))
{
    (void)package;
    if (info)
        *info = NULL;
    return SEC_E_SECPKG_NOT_FOUND;
}

API(secur32, LONG, QuerySecurityPackageInfoW, (const WCHAR *package, void **info))
{
    (void)package;
    if (info)
        *info = NULL;
    return SEC_E_SECPKG_NOT_FOUND;
}

API(secur32, LONG, EncryptMessage, (void *context, DWORD qop, void *message, DWORD seq))
{
    (void)qop;
    (void)message;
    (void)seq;
    return context ? SEC_E_UNSUPPORTED_FUNCTION : SEC_E_INVALID_HANDLE;
}

API(secur32, LONG, DecryptMessage, (void *context, void *message, DWORD seq, DWORD *qop))
{
    (void)message;
    (void)seq;
    if (qop)
        *qop = 0;
    return context ? SEC_E_UNSUPPORTED_FUNCTION : SEC_E_INVALID_HANDLE;
}

/* No package can be initialized, so the function table is not available (NULL, as secur32 returns
 * when none of its packages can be loaded). */
API(secur32, void *, InitSecurityInterfaceA, (void)) { return NULL; }
API(secur32, void *, InitSecurityInterfaceW, (void)) { return NULL; }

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
