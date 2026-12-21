// aoui-updater.exe — a tiny, dependency-free Windows helper that applies a staged
// update after the main app exits. Statically linked (it overwrites the install
// tree, so it must not depend on any DLL there). Invoked by the app as:
//   aoui-updater --apply --pid <pid> --src <stagedDir> --dst <installDir>
//                --exe <exeName> [--relaunch] --version <v>
// It waits for <pid> to exit, copies <src> over <dst> (skipping the marker),
// refreshes the Add/Remove-Programs DisplayVersion, removes the staging dir, and
// relaunches the app.
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>

namespace {

constexpr DWORD kProcessExitWaitMs = 20'000; // for the old exe to release its files
constexpr int kCopyAttempts = 100;           // transient locks during its shutdown...
constexpr DWORD kCopyRetryDelayMs = 100;     // ...retried for up to ten seconds

// CommandLineToArgvW's vector is the caller's to LocalFree, on every way out.
struct LocalFreeDeleter {
    void operator()(wchar_t** argv) const noexcept { LocalFree(static_cast<HLOCAL>(argv)); }
};
using ArgVector = std::unique_ptr<wchar_t*, LocalFreeDeleter>;

// The argument vector as a span: (argc, argv) is one thing, and the walks below
// then carry the count instead of re-deriving `i + 1 < argc` by hand. views::drop
// skips argv[0] and is total on a short vector, so neither walk needs a guard.
std::wstring argValue(std::span<wchar_t* const> args, const wchar_t* key) {
    for (const auto [flag, value] : args | std::views::drop(1) | std::views::adjacent<2>)
        if (lstrcmpW(flag, key) == 0)
            return value;
    return L"";
}
bool hasFlag(std::span<wchar_t* const> args, const wchar_t* key) {
    for (const wchar_t* const arg : args | std::views::drop(1))
        if (lstrcmpW(arg, key) == 0)
            return true;
    return false;
}

[[nodiscard]] bool isDirectory(const WIN32_FIND_DATAW& fd) {
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

void waitForProcess(const std::wstring& pidStr) {
    const auto pid = static_cast<DWORD>(_wtoi(pidStr.c_str()));
    if (pid == 0)
        return;
    if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        WaitForSingleObject(h, kProcessExitWaitMs);
        CloseHandle(h);
    }
}

bool copyFileRetry(const std::wstring& src, const std::wstring& dst) {
    for (int i = 0; i < kCopyAttempts; ++i) {
        if (CopyFileW(src.c_str(), dst.c_str(), FALSE) != FALSE)
            return true;
        Sleep(kCopyRetryDelayMs);
    }
    return false;
}

// `dir`\`name`, built in one allocation: both walks below join once per entry.
[[nodiscard]] std::wstring joinPath(const std::wstring& dir, std::wstring_view name) {
    std::wstring path;
    path.reserve(dir.size() + 1 + name.size());
    path += dir;
    path += L'\\';
    path += name;
    return path;
}

// Recursively copy `src`\* into `dst`, creating dirs; skip the staging marker.
// Returns false if ANY file could not be copied (still-locked after retries) --
// the caller then keeps the staging tree so a later run can retry.
bool copyTree(const std::wstring& src, const std::wstring& dst) {
    CreateDirectoryW(dst.c_str(), nullptr);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(joinPath(src, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool ok = true;
    // The first entry is already in `fd`; the step fetches the next one, so a
    // `continue` moves on exactly as it did in the do-while this replaced.
    for (BOOL more = TRUE; more != FALSE; more = FindNextFileW(h, &fd)) {
        const std::wstring name = std::data(fd.cFileName);
        if (name == L"." || name == L".." || name == L".aoui-ready")
            continue;
        const std::wstring s = joinPath(src, name);
        const std::wstring d = joinPath(dst, name);
        if (isDirectory(fd))
            ok = copyTree(s, d) && ok;
        else
            ok = copyFileRetry(s, d) && ok;
    }
    FindClose(h);
    return ok;
}

void removeTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(joinPath(dir, L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        for (BOOL more = TRUE; more != FALSE; more = FindNextFileW(h, &fd)) {
            const std::wstring name = std::data(fd.cFileName);
            if (name == L"." || name == L"..")
                continue;
            const std::wstring p = joinPath(dir, name);
            if (isDirectory(fd))
                removeTree(p);
            else
                DeleteFileW(p.c_str());
        }
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

// Keep the Add/Remove-Programs DisplayVersion in sync (the NSIS installer set it
// once; updates never re-run the installer).
void writeDisplayVersion(const std::wstring& version) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AOUIEditor", 0,
                      KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        // REG_SZ data is the string's own bytes, terminator included; the API
        // spells them BYTE*, and reading an object as its bytes is the one
        // aliasing the language allows (см. docs/guideline-exceptions.md#14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const auto* const bytes = reinterpret_cast<const BYTE*>(version.c_str());
        RegSetValueExW(key, L"DisplayVersion", 0, REG_SZ, bytes,
                       static_cast<DWORD>((version.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    const ArgVector argv{CommandLineToArgvW(GetCommandLineW(), &argc)};
    if (!argv || argc < 0)
        return 2;
    const std::span<wchar_t* const> args{argv.get(), static_cast<std::size_t>(argc)};
    if (!hasFlag(args, L"--apply"))
        return 2;

    waitForProcess(argValue(args, L"--pid"));

    const std::wstring src = argValue(args, L"--src");
    const std::wstring dst = argValue(args, L"--dst");
    const std::wstring exe = argValue(args, L"--exe");
    const std::wstring version = argValue(args, L"--version");
    if (src.empty() || dst.empty())
        return 2;

    // A failed copy keeps the staging tree (the only source for a retry) and
    // skips the version bump -- a half-applied install must not claim the new
    // version.
    if (!copyTree(src, dst))
        return 1;
    if (!version.empty())
        writeDisplayVersion(version);
    removeTree(src);

    if (hasFlag(args, L"--relaunch") && !exe.empty()) {
        const std::wstring target = joinPath(dst, exe);
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, dst.c_str(), SW_SHOWNORMAL);
    }
    return 0;
}
