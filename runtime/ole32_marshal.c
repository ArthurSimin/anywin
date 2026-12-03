/* ole32: CoMarshalInterThreadInterfaceInStream / CoGetInterfaceAndReleaseStream.
 *
 * Objects of this runtime live in one address space (there is no apartment or proxy manager), so a
 * cross-apartment marshal is the interface pointer itself: the stream keeps the pointer and holds a
 * reference, and unmarshaling asks the object for the requested interface and releases the stream.
 * The stream is a real COM object with the IStream vtable, so a caller that only passes it around
 * and releases it sees the Windows lifetime rules; its Read/Write/Seek slots are not data storage
 * and fail with STG_E_INVALIDFUNCTION. */
#include "aw.h"

#define S_OK 0
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define E_OUTOFMEMORY ((HRESULT)0x8007000E)
#define STG_E_INVALIDFUNCTION ((HRESULT)0x80030001)
#define MARSHAL_MAGIC 0x4D415253u

typedef struct {
    uint32_t d1;
    uint16_t d2, d3;
    uint8_t d4[8];
} GUID_M;

typedef HRESULT(WINAPI *QI_FN)(void *, const GUID_M *, void **);
typedef ULONG(WINAPI *REF_FN)(void *);

typedef struct marshal_stream {
    const void *vtbl;
    LONG refs;
    DWORD magic;
    void *object;
    GUID_M iid;
} marshal_stream;

static ULONG WINAPI ms_addref(void *This);
static ULONG WINAPI ms_release(void *This);

static HRESULT WINAPI ms_qi(void *This, const GUID_M *iid, void **out)
{
    marshal_stream *s = This;
    if (!out)
        return E_INVALIDARG;
    if (!iid || (iid->d1 == 0 && iid->d2 == 0 && iid->d3 == 0 && !memcmp(iid->d4, "\xC0\0\0\0\0\0\0\x46", 8))) {
        ms_addref(This);
        *out = This;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI ms_addref(void *This)
{
    marshal_stream *s = This;
    return (ULONG)__atomic_add_fetch(&s->refs, 1, __ATOMIC_SEQ_CST);
}

static ULONG WINAPI ms_release(void *This)
{
    marshal_stream *s = This;
    LONG r = __atomic_sub_fetch(&s->refs, 1, __ATOMIC_SEQ_CST);
    if (r > 0)
        return (ULONG)r;
    void *object = s->object;
    s->magic = 0;
    free(s);
    if (object) { /* the reference taken by CoMarshalInterThreadInterfaceInStream */
        REF_FN release = (REF_FN)(*(const void *const *const *)object)[2];
        if (release)
            release(object);
    }
    return 0;
}

static HRESULT WINAPI ms_read(void *This, void *pv, ULONG cb, ULONG *read)
{
    (void)This;
    (void)pv;
    (void)cb;
    if (read)
        *read = 0;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_write(void *This, const void *pv, ULONG cb, ULONG *written)
{
    (void)This;
    (void)pv;
    (void)cb;
    if (written)
        *written = 0;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_seek(void *This, int64_t move, DWORD origin, uint64_t *newpos)
{
    (void)This;
    (void)move;
    (void)origin;
    if (newpos)
        *newpos = 0;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_setsize(void *This, uint64_t size)
{
    (void)This;
    (void)size;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_copyto(void *This, void *stm, uint64_t cb, uint64_t *read, uint64_t *written)
{
    (void)This;
    (void)stm;
    (void)cb;
    if (read)
        *read = 0;
    if (written)
        *written = 0;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_commit(void *This, DWORD flags)
{
    (void)This;
    (void)flags;
    return S_OK;
}

static HRESULT WINAPI ms_revert(void *This) { (void)This; return S_OK; }

static HRESULT WINAPI ms_lockregion(void *This, uint64_t off, uint64_t cb, DWORD type)
{
    (void)This;
    (void)off;
    (void)cb;
    (void)type;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_unlockregion(void *This, uint64_t off, uint64_t cb, DWORD type)
{
    (void)This;
    (void)off;
    (void)cb;
    (void)type;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_stat(void *This, void *statstg, DWORD flags)
{
    (void)This;
    (void)statstg;
    (void)flags;
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI ms_clone(void *This, void **out)
{
    (void)This;
    if (out)
        *out = NULL;
    return STG_E_INVALIDFUNCTION;
}

static const void *const marshal_vtbl[14] = {
    ms_qi, ms_addref, ms_release, ms_read, ms_write, ms_seek, ms_setsize, ms_copyto,
    ms_commit, ms_revert, ms_lockregion, ms_unlockregion, ms_stat, ms_clone,
};

API(ole32, HRESULT, CoMarshalInterThreadInterfaceInStream, (const GUID_M *iid, void *object, void **stream))
{
    if (!object || !stream)
        return E_INVALIDARG;
    marshal_stream *s = calloc(1, sizeof *s);
    if (!s)
        return E_OUTOFMEMORY;
    s->vtbl = marshal_vtbl;
    s->refs = 1;
    s->magic = MARSHAL_MAGIC;
    s->object = object;
    if (iid)
        s->iid = *iid;
    REF_FN addref = (REF_FN)(*(const void *const *const *)object)[1];
    if (addref)
        addref(object);
    *stream = s;
    return S_OK;
}

API(ole32, HRESULT, CoGetInterfaceAndReleaseStream, (void *stream, const GUID_M *iid, void **out))
{
    if (!stream || !out)
        return E_INVALIDARG;
    marshal_stream *s = stream;
    *out = NULL;
    if (s->magic != MARSHAL_MAGIC)
        return E_INVALIDARG;
    QI_FN qi = (QI_FN)(*(const void *const *const *)s->object)[0];
    HRESULT hr = qi ? qi(s->object, iid, out) : E_NOINTERFACE;
    ms_release(stream);
    return hr;
}
