#include "app/crash_handler.h"

#ifdef _WIN32

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <string_view>

// The build stamps the target with AOUI_VERSION; a report must say which build
// produced it (symbol maps differ per release).
#ifdef AOUI_VERSION
#define AOUI_CRASH_VERSION AOUI_VERSION
#else
#define AOUI_CRASH_VERSION "(unversioned)"
#endif

namespace aoui::app {

namespace {

// Precomputed at install time: inside the handler the process state is hostile
// (heap possibly corrupt), so only stack buffers + raw WinAPI are used there.
//
// A mutable global because the exception filter is a bare function pointer
// with no context argument: there is nowhere else for it to find the path
// (см. docs/guideline-exceptions.md#23).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::array<wchar_t, MAX_PATH> g_crashPath{};

constexpr int kMaxFrames = 62;
constexpr wchar_t kAsciiEnd = 128;

using ModuleName = std::array<char, MAX_PATH>;
using ReportLine = std::array<char, 512>;

// An address as the number a report prints and a module offset is computed
// from. reinterpret_cast: there is no other spelling of pointer -> integer
// (см. docs/guideline-exceptions.md#23).
[[nodiscard]] std::uintptr_t addressBits(const void* addr) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return reinterpret_cast<std::uintptr_t>(addr);
}

// The reverse, for a REGISTER value (Rip, Rsp): the CONTEXT stores them as
// integers while the module lookup and the stack read need pointers
// (см. docs/guideline-exceptions.md#23).
[[nodiscard]] const void* addressFromBits(std::uintptr_t bits) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
    return reinterpret_cast<const void*>(bits);
}

// "module + 0xoffset" for an arbitrary address, into a caller-provided buffer.
// Falls back to the raw absolute address when no module contains it (jump
// through a wild pointer, JIT-less heap, ...).
void formatAddress(const void* addr, ModuleName& name, std::uintptr_t& off) {
    name = {'?'}; // "?" and its terminator
    off = addressBits(addr);
    // NULL means "the calling process' exe" to GetModuleHandleExW, not "no
    // module contains address 0" -- never map the null-call address to a module.
    if (addr == nullptr)
        return;
    HMODULE mod = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(addr), &mod) == 0 ||
        mod == nullptr)
        return;
    std::array<wchar_t, MAX_PATH> path{};
    if (GetModuleFileNameW(mod, path.data(), MAX_PATH) > 0) {
        // Base name only, folded to ASCII (module names are ASCII). The view
        // ends at the terminator or at the buffer, whichever comes first.
        const std::wstring_view full{path.begin(), std::ranges::find(path, L'\0')};
        const std::size_t slash = full.find_last_of(L"\\/");
        const std::wstring_view base =
            slash == std::wstring_view::npos ? full : full.substr(slash + 1);
        const auto folded =
            std::ranges::transform(base.substr(0, name.size() - 1), name.begin(), [](wchar_t c) {
                return c < kAsciiEnd ? static_cast<char>(c) : '?';
            });
        *folded.out = '\0';
    }
    off = addressBits(addr) - addressBits(mod);
}

// Is [addr, addr+8) committed readable memory? VirtualQuery is a plain kernel
// call, safe inside the exception filter (no CRT, no heap).
[[nodiscard]] bool isReadable(std::uintptr_t addr) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(addressFromBits(addr), &mbi, sizeof mbi) != sizeof mbi)
        return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD) != 0)
        return false;
    constexpr DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                               PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                               PAGE_EXECUTE_WRITECOPY;
    return (mbi.Protect & readable) != 0;
}

LONG WINAPI writeCrashReport(EXCEPTION_POINTERS* info) {
    HANDLE file = CreateFileW(g_crashPath.data(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return EXCEPTION_CONTINUE_SEARCH;

    ReportLine buf{};
    DWORD written = 0;
    // snprintf answers the length the text WANTED; a line cut short by the
    // buffer is written as far as the buffer holds it, never past it.
    const auto out = [&](int n) {
        if (n > 0)
            WriteFile(file, buf.data(),
                      static_cast<DWORD>(std::min(n, static_cast<int>(buf.size()) - 1)), &written,
                      nullptr);
    };

    const EXCEPTION_RECORD* rec = info != nullptr ? info->ExceptionRecord : nullptr;
    ModuleName name{};
    std::uintptr_t off = 0;
    formatAddress(rec != nullptr ? rec->ExceptionAddress : nullptr, name, off);
    out(std::snprintf(buf.data(), buf.size(),
                      "Allods Addon Studio " AOUI_CRASH_VERSION " crash report\r\n"
                      "exception 0x%08lX at %s + 0x%zx (%p)\r\n\r\nstack:\r\n",
                      rec != nullptr ? rec->ExceptionCode : 0, name.data(), off,
                      rec != nullptr ? rec->ExceptionAddress : nullptr));

#if defined(__x86_64__) || defined(_M_X64)
    // Walk the FAULTING thread's stack from the exception context. Capturing the
    // handler's own stack here would only record the exception-dispatch plumbing
    // (UnhandledExceptionFilter + ntdll) -- useless for diagnosis.
    if (info != nullptr && info->ContextRecord != nullptr) {
        CONTEXT ctx = *info->ContextRecord; // copy: RtlVirtualUnwind mutates it
        for (int i = 0; i < kMaxFrames; ++i) {
            formatAddress(addressFromBits(ctx.Rip), name, off);
            out(std::snprintf(buf.data(), buf.size(), "  %2d: %s + 0x%zx\r\n", i, name.data(),
                              off));

            // Return addresses point AFTER their call; look the entry up one
            // byte back so a call ending a function still maps to it.
            const DWORD64 lookupPc = i == 0 ? ctx.Rip : ctx.Rip - 1;
            DWORD64 imageBase = 0;
            RUNTIME_FUNCTION* fn = RtlLookupFunctionEntry(lookupPc, &imageBase, nullptr);
            const DWORD64 prevSp = ctx.Rsp;
            if (fn != nullptr) {
                PVOID handlerData = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, lookupPc, fn, &ctx,
                                 &handlerData, &establisher, nullptr);
            } else {
                // No unwind info: a true leaf frame -- or a jump through a bad
                // pointer (the RIP=0 crash class), where the return address the
                // faulting `call` pushed is still on top of the stack.
                if (!isReadable(ctx.Rsp))
                    break;
                ctx.Rip = *static_cast<const DWORD64*>(addressFromBits(ctx.Rsp));
                ctx.Rsp += sizeof(DWORD64);
            }
            // Terminate on the thread-start sentinel or on a walk gone bad (a
            // stack must strictly grow upwards while unwinding).
            if (ctx.Rip == 0 || ctx.Rsp <= prevSp)
                break;
        }
    }
#else
    std::array<void*, kMaxFrames> frames{};
    const USHORT n = CaptureStackBackTrace(0, kMaxFrames, frames.data(), nullptr);
    unsigned i = 0;
    std::for_each_n(frames.begin(), n, [&](const void* frame) {
        formatAddress(frame, name, off);
        out(std::snprintf(buf.data(), buf.size(), "  %2u: %s + 0x%zx\r\n", i, name.data(), off));
        ++i;
    });
#endif
    CloseHandle(file);
    return EXCEPTION_CONTINUE_SEARCH; // let Windows finish the process as usual
}

} // namespace

void installCrashHandler() {
    std::array<wchar_t, MAX_PATH> local{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local.data(), MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return;
    std::array<wchar_t, MAX_PATH> dir{};
    std::swprintf(dir.data(), dir.size(), L"%ls\\AllodsAddonStudio", local.data());
    CreateDirectoryW(dir.data(), nullptr);
    std::swprintf(g_crashPath.data(), g_crashPath.size(), L"%ls\\crash-%lu.txt", dir.data(),
                  GetCurrentProcessId());
    SetUnhandledExceptionFilter(writeCrashReport);
}

} // namespace aoui::app

#else

namespace aoui::app {
void installCrashHandler() {}
} // namespace aoui::app

#endif
