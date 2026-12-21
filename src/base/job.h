#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>

#include <QString>

namespace aoui::base {

// Worker-side channel. No GUI objects, even when called deep inside a reader.
class Job {
public:
    struct Progress {
        QString detail;
        int done = 0;
        int total = 0;
    };
    void report(QString text, int done = 0, int total = 0) {
        const std::scoped_lock lock(m_mutex);
        m_progress = {.detail = std::move(text), .done = done, .total = total};
    }
    [[nodiscard]] Progress progress() const {
        const std::scoped_lock lock(m_mutex);
        return m_progress;
    }
    void cancel() {
        State running = State::Running;
        m_state.compare_exchange_strong(running, State::Canceled);
    }
    [[nodiscard]] bool canceled() const { return m_state == State::Canceled; }
    // Linearization point between Cancel and handing a committed result to the UI.
    [[nodiscard]] bool seal() {
        State running = State::Running;
        return m_state.compare_exchange_strong(running, State::Done) || running == State::Done;
    }
    // Written by the worker and read on the GUI thread only after completion.
    [[nodiscard]] QString& error() { return m_error; }

private:
    QString m_error;
    enum class State : std::uint8_t { Running, Canceled, Done };
    std::atomic<State> m_state{State::Running};
    mutable std::mutex m_mutex;
    Progress m_progress;
};

// Scoped to a worker call. Synchronous CLI readers pay only a null check.
[[nodiscard]] inline Job*& currentJob() {
    static thread_local Job* current = nullptr;
    return current;
}
[[nodiscard]] inline bool canceled() {
    return currentJob() != nullptr && currentJob()->canceled();
}
inline void progress(const QString& text, int done = 0, int total = 0) {
    if (auto* job = currentJob())
        job->report(text, done, total);
}

} // namespace aoui::base
