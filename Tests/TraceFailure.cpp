// Test executable only. No process-wide exception hooks in the renderer.
// Preserve module offsets for an unhandled Windows access violation even
// when the faulting instruction pointer is null. A matching linker map
// can resolve the caller without collecting a process memory dump.
#if defined(_WIN32) && defined(_MSC_VER) && defined(_M_X64)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>

namespace {
LPTOP_LEVEL_EXCEPTION_FILTER previous{};

void writeError(const char* line, int count) {
    if (count < 1) return;
    DWORD written{};
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),line,DWORD(count),&written,nullptr);
}

void reportFrame(unsigned depth, DWORD64 pc) {
    char module[MAX_PATH]{}, line[MAX_PATH+96]{};
    HMODULE handle{};
    const char* name = pc ? "unknown" : "null";
    DWORD64 offset{};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<const char*>(pc),&handle) &&
        GetModuleFileNameA(handle,module,MAX_PATH)) {
        module[MAX_PATH-1] = 0;
        name = module;
        for (auto p = module; *p; ++p) if (*p == '\\') name = p+1;
        offset = pc-reinterpret_cast<DWORD64>(handle);
    }
    writeError(line,std::snprintf(line,sizeof(line),"  [%u] %s+0x%llx\n",depth,name,offset));
}

LONG WINAPI reportFault(EXCEPTION_POINTERS* info) {
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        __try {
            char line[128];
            writeError(line,std::snprintf(line,sizeof(line),
                "Unhandled access violation on test thread %lu\n",GetCurrentThreadId()));
            auto context = *info->ContextRecord;
            for (unsigned i = 0; i < 48; ++i) {
                reportFrame(i,context.Rip);
                const auto sp = context.Rsp;
                DWORD64 base{};
                auto entry = RtlLookupFunctionEntry(context.Rip,&base,nullptr);
                if (entry) {
                    void* data{};
                    DWORD64 frame{};
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,entry,&context,&data,&frame,nullptr);
                } else {
                    context.Rip = *reinterpret_cast<DWORD64*>(sp);
                    context.Rsp += sizeof(DWORD64);
                }
                if (!context.Rip || context.Rsp <= sp) break;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            // An invalid stack must never replace the original failure.
        }
    }
    return previous ? previous(info) : EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

void traceTestFailures() { previous = SetUnhandledExceptionFilter(reportFault); }
#else
void traceTestFailures() {}
#endif
