/* pshome_crash.cpp -- Windows: a readable crash report at the end of log.txt. */
#ifdef _WIN32
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
static LPTOP_LEVEL_EXCEPTION_FILTER s_prev;
static void where(const char* tag, uint64_t a)
{
    HMODULE m = nullptr; char n[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m)) GetModuleFileNameA(m, n, sizeof n);
    const char* b = n; for (const char* p = n; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    fprintf(stderr, "[crash]   %s %s+0x%llX\n", tag, b, (unsigned long long)(a - (uint64_t)m));
}
extern "C" int ps3_host_quitting(void); extern "C" int g_sys_process_exit_called;
static LONG WINAPI report(EXCEPTION_POINTERS* e)
{
    if (ps3_host_quitting() || g_sys_process_exit_called) TerminateProcess(GetCurrentProcess(), 0);      /* it was closing anyway: a thread that trips over that is no crash */
    static LONG once; if (InterlockedExchange(&once, 1)) return s_prev ? s_prev(e) : EXCEPTION_CONTINUE_SEARCH;
    const EXCEPTION_RECORD* r = e->ExceptionRecord; CONTEXT c = *e->ContextRecord;
    fprintf(stderr, "[crash] Home is vastgelopen: code %08lX, thread %lu", r->ExceptionCode, GetCurrentThreadId());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters > 1) fprintf(stderr, ", %s adres %llX", r->ExceptionInformation[0] ? "schrijven" : "lezen", (unsigned long long)r->ExceptionInformation[1]);
    fprintf(stderr, "\n"); where("op", c.Rip); fflush(stderr);
    for (int i = 0; i < 24 && c.Rip; i++) {
        DWORD64 base; PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
        if (!f) { if (IsBadReadPtr((void*)c.Rsp, 8)) break; c.Rip = *(uint64_t*)c.Rsp; c.Rsp += 8; }
        else { void* h; DWORD64 fr; RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &h, &fr, nullptr); }
        if (c.Rip) where("via", c.Rip);
    }
    fflush(stderr); return s_prev ? s_prev(e) : EXCEPTION_CONTINUE_SEARCH;
}
extern "C" void pshome_crash_install(void) { s_prev = SetUnhandledExceptionFilter(report); }
#else
extern "C" void pshome_crash_install(void) {}
#endif
