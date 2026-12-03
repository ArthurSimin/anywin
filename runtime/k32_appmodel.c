/* kernel32: Windows app-model (MSIX/AppContainer) package identity. The program is not packaged:
 * there is no package SID, family name, full name or application id, which is exactly what the
 * GetCurrentPackage* family reports with APPMODEL_ERROR_NO_PACKAGE for an unpackaged process. The
 * api-ms-win-appmodel-runtime-* API sets forward here (modmap.h). */
#include "aw.h"

#define ERR_INVALID_PARAMETER 87
#define APPMODEL_ERROR_NO_PACKAGE 15700

/* GetCurrentPackageFullName / GetCurrentPackageFamilyName / GetCurrentPackageId /
 * GetCurrentPackagePath: on entry *length is the buffer size; for a process without package
 * identity nothing is copied and the error says so. */
#define NO_PACKAGE(name)                                                                                    \
    API(kernel32, LONG, name, (UINT *length, void *buffer))                                                \
    {                                                                                                       \
        (void)buffer;                                                                                       \
        if (!length)                                                                                        \
            return ERR_INVALID_PARAMETER;                                                                   \
        *length = 0;                                                                                        \
        return APPMODEL_ERROR_NO_PACKAGE;                                                                   \
    }
NO_PACKAGE(GetCurrentPackageFullName)
NO_PACKAGE(GetCurrentPackageFamilyName)
NO_PACKAGE(GetCurrentPackageId)
NO_PACKAGE(GetCurrentPackagePath)

API(kernel32, LONG, GetCurrentPackageInfo, (DWORD flags, UINT *length, BYTE *buffer, UINT *count))
{
    (void)flags;
    (void)buffer;
    if (count)
        *count = 0;
    if (!length)
        return ERR_INVALID_PARAMETER;
    *length = 0;
    return APPMODEL_ERROR_NO_PACKAGE;
}

API(kernel32, LONG, GetCurrentApplicationUserModelId, (UINT *length, WCHAR *id))
{
    (void)id;
    if (!length)
        return ERR_INVALID_PARAMETER;
    *length = 0;
    return 15703; /* APPMODEL_ERROR_NO_APPLICATION */
}

/* A package name that is not installed has no identity either. */
API(kernel32, LONG, GetPackageFullName, (HANDLE process, UINT *length, WCHAR *name))
{
    (void)process;
    (void)name;
    if (!length)
        return ERR_INVALID_PARAMETER;
    *length = 0;
    return APPMODEL_ERROR_NO_PACKAGE;
}

API(kernel32, LONG, GetPackageFamilyName, (HANDLE process, UINT *length, WCHAR *name))
{
    (void)process;
    (void)name;
    if (!length)
        return ERR_INVALID_PARAMETER;
    *length = 0;
    return APPMODEL_ERROR_NO_PACKAGE;
}

/* A desktop process initializes threads the classic way (not with WinRT). */
API(kernel32, LONG, AppPolicyGetThreadInitializationType, (HANDLE token, DWORD *policy))
{
    (void)token;
    if (!policy)
        return ERR_INVALID_PARAMETER;
    *policy = 0; /* AppPolicyThreadInitializationType_None */
    return 0;
}
