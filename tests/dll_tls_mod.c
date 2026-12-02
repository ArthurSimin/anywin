/* fixture tlsmod.dll: __declspec(thread) variables and a TLS callback (process and thread attach) */
#include <windows.h>

__declspec(thread) int tls_value = 7; /* initialized TLS: every thread starts at 7 */
__declspec(thread) int tls_counter; /* zero-filled TLS */
static volatile LONG proc_attach, thread_attach;

static void NTAPI tls_callback(PVOID h, DWORD reason, PVOID reserved)
{
    (void)h;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
        InterlockedIncrement(&proc_attach);
    else if (reason == DLL_THREAD_ATTACH)
        InterlockedIncrement(&thread_attach);
}
__attribute__((section(".CRT$XLB"))) PIMAGE_TLS_CALLBACK tls_callback_ptr = tls_callback;

__declspec(dllexport) int tls_get(void) { return tls_value; }
__declspec(dllexport) void tls_set(int v) { tls_value = v; }
__declspec(dllexport) int tls_bump(void) { return ++tls_counter; }
__declspec(dllexport) LONG tls_proc_attach(void) { return proc_attach; }
__declspec(dllexport) LONG tls_thread_attach(void) { return thread_attach; }
