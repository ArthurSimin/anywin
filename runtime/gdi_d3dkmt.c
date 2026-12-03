/* gdi32 D3DKMT* kernel thunks (the user-mode entry points of the Windows display driver model).
 *
 * There is no WDDM kernel adapter under anywin: graphics go to the host GPU through Vulkan (vulkan_1.c)
 * or OpenGL (opengl32.c), never through a kernel-mode display driver.  So no adapter, device, allocation,
 * keyed mutex or synchronization object can be opened or created here.  Every thunk fails with the
 * NTSTATUS Windows returns for an unsupported or unknown object, which callers (D3D runtimes such as
 * DXVK, which use them for cross-process resource sharing, GDI interop and vendor escapes) treat as
 * "feature not available". */
#include "aw.h"

typedef LONG NTSTATUS;
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BB)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)

/* opening or creating an object: nothing to open */
#define KMT_UNSUPPORTED(name)                                                                              \
    API(gdi32, NTSTATUS, name, (void *desc))                                                               \
    {                                                                                                      \
        return desc ? STATUS_NOT_SUPPORTED : STATUS_INVALID_PARAMETER;                                     \
    }
/* closing or querying a handle: no handle can exist */
#define KMT_NO_HANDLE(name)                                                                                \
    API(gdi32, NTSTATUS, name, (void *desc))                                                               \
    {                                                                                                      \
        (void)desc;                                                                                        \
        return STATUS_INVALID_PARAMETER;                                                                   \
    }

KMT_UNSUPPORTED(D3DKMTOpenAdapterFromLuid)
KMT_UNSUPPORTED(D3DKMTOpenAdapterFromHdc)
KMT_UNSUPPORTED(D3DKMTOpenAdapterFromGdiDisplayName)
KMT_UNSUPPORTED(D3DKMTOpenAdapterFromDeviceName)
KMT_UNSUPPORTED(D3DKMTCreateDevice)
KMT_UNSUPPORTED(D3DKMTCreateDCFromMemory)
KMT_UNSUPPORTED(D3DKMTCreateKeyedMutex)
KMT_UNSUPPORTED(D3DKMTCreateKeyedMutex2)
KMT_UNSUPPORTED(D3DKMTOpenKeyedMutex)
KMT_UNSUPPORTED(D3DKMTOpenKeyedMutex2)
KMT_UNSUPPORTED(D3DKMTCreateSynchronizationObject)
KMT_UNSUPPORTED(D3DKMTCreateSynchronizationObject2)
KMT_UNSUPPORTED(D3DKMTOpenSynchronizationObject)
KMT_UNSUPPORTED(D3DKMTOpenSyncObjectFromNtHandle)
KMT_UNSUPPORTED(D3DKMTOpenSyncObjectFromNtHandle2)
KMT_UNSUPPORTED(D3DKMTOpenResource)
KMT_UNSUPPORTED(D3DKMTOpenResource2)
KMT_UNSUPPORTED(D3DKMTOpenResourceFromNtHandle)
KMT_UNSUPPORTED(D3DKMTQueryResourceInfo)
KMT_UNSUPPORTED(D3DKMTQueryResourceInfoFromNtHandle)
KMT_UNSUPPORTED(D3DKMTShareObjects)
KMT_UNSUPPORTED(D3DKMTEnumAdapters)
KMT_UNSUPPORTED(D3DKMTEnumAdapters2)
KMT_UNSUPPORTED(D3DKMTQueryAdapterInfo)
KMT_UNSUPPORTED(D3DKMTQueryVideoMemoryInfo)
KMT_UNSUPPORTED(D3DKMTQueryStatistics)
KMT_UNSUPPORTED(D3DKMTEscape)
KMT_UNSUPPORTED(D3DKMTSetVidPnSourceOwner)
KMT_UNSUPPORTED(D3DKMTCheckVidPnExclusiveOwnership)
KMT_UNSUPPORTED(D3DKMTWaitForVerticalBlankEvent)
KMT_UNSUPPORTED(D3DKMTGetDisplayModeList)
KMT_NO_HANDLE(D3DKMTCloseAdapter)
KMT_NO_HANDLE(D3DKMTDestroyDevice)
KMT_NO_HANDLE(D3DKMTDestroyDCFromMemory)
KMT_NO_HANDLE(D3DKMTDestroyAllocation)
KMT_NO_HANDLE(D3DKMTDestroyAllocation2)
KMT_NO_HANDLE(D3DKMTDestroyKeyedMutex)
KMT_NO_HANDLE(D3DKMTDestroySynchronizationObject)
