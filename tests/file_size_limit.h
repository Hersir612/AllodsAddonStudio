#pragma once

// A way to make a write fail that works for root as well: permissions do not
// stop root, a full disk cannot be arranged, a file size limit can.
//
// The limit is the PROCESS's: while one of these lives every write of the
// process is under it -- a copy, a manifest, a log file. Keep nothing in its
// scope but the write that is meant to fail.
#include <QtSystemDetection>

#ifdef Q_OS_LINUX
#include <csignal>

#include <sys/resource.h>

namespace aoui::test {

// The signal a process gets for growing a file past its limit.
// почему NOLINT: имя POSIX; <csignal> его даёт, но карта заголовков clang
// относит к <csignal> только имена ISO C (см. docs/guideline-exceptions.md#9).
// NOLINTNEXTLINE(misc-include-cleaner)
constexpr int kFileTooBig = SIGXFSZ;

// While one lives, no file of this process grows past `bytes` (and the signal
// that would otherwise kill the process for trying is ignored, so the write
// fails with an error instead). The old limit and the old signal action come
// back with the destructor.
class FileSizeLimit {
public:
    explicit FileSizeLimit(rlim_t bytes)
        : m_oldHandler{std::signal(kFileTooBig, SIG_IGN)}, m_set{limitTo(bytes, m_old)} {}
    ~FileSizeLimit() {
        // Nothing to do about a failure of either: the test is over.
        if (m_set)
            static_cast<void>(setrlimit(RLIMIT_FSIZE, &m_old));
        static_cast<void>(std::signal(kFileTooBig, m_oldHandler));
    }
    FileSizeLimit(const FileSizeLimit&) = delete("the limit is one per process");
    FileSizeLimit& operator=(const FileSizeLimit&) = delete("the limit is one per process");
    FileSizeLimit(FileSizeLimit&&) = delete("the limit is one per process");
    FileSizeLimit& operator=(FileSizeLimit&&) = delete("the limit is one per process");

    [[nodiscard]] bool set() const { return m_set; }

private:
    using Handler = void (*)(int);

    [[nodiscard]] static bool limitTo(rlim_t bytes, rlimit& old) {
        if (getrlimit(RLIMIT_FSIZE, &old) != 0)
            return false;
        const rlimit limited{.rlim_cur = bytes, .rlim_max = old.rlim_max};
        return setrlimit(RLIMIT_FSIZE, &limited) == 0;
    }

    rlimit m_old{};
    Handler m_oldHandler;
    bool m_set;
};

} // namespace aoui::test
#endif
