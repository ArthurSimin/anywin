/* kernel32: job objects. A job is a handle with no enforcement behind it: Linux has no per-job
 * accounting imposed from outside the process, and the runtime does not throttle or limit its
 * children. AssignProcessToJobObject and SetInformationJobObject validate their handles and report
 * success, which is what programs that put themselves (or a helper process) in a job to keep it
 * from outliving them use it for. CreateJobObjectW with a name creates an unnamed job: job names
 * live in a per-session namespace that has no counterpart here. */
#include "aw.h"
#include "k32.h"

#define ERR_INVALID_HANDLE 6

API(kernel32, HANDLE, CreateJobObjectW, (void *sa, const WCHAR *name))
{
    (void)sa;
    (void)name;
    aw_object *o = aw_object_new(H_JOB);
    HANDLE h = aw_handle_alloc(H_JOB, o);
    if (!h) {
        free(o);
        aw_set_last_error(8);
        return NULL;
    }
    aw_set_last_error(0);
    return h;
}

API(kernel32, BOOL, AssignProcessToJobObject, (HANDLE job, HANDLE process))
{
    if (!aw_handle_get(job, H_JOB) ||
        (process != (HANDLE)(intptr_t)-1 && !aw_handle_get(process, H_PROCESS))) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    aw_set_last_error(0);
    return TRUE;
}

API(kernel32, BOOL, SetInformationJobObject, (HANDLE job, int cls, const void *info, DWORD len))
{
    (void)cls;
    (void)info;
    (void)len;
    if (!aw_handle_get(job, H_JOB)) {
        aw_set_last_error(ERR_INVALID_HANDLE);
        return FALSE;
    }
    aw_set_last_error(0);
    return TRUE;
}
