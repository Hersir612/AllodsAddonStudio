#pragma once

#include <cstdint>
#include <exception>
#include <functional>
#include <utility>

#include <QDebug>
#include <QObject>
#include <QScopedValueRollback>

#include "base/job.h"

class QWidget;

namespace aoui::app {

class ProgressToast;
enum class Access : std::uint8_t { Read, Document };
struct Task {
    QString title{};
    std::move_only_function<void(base::Job&)> work{};
    std::move_only_function<void()> ready{};
    Access access = Access::Read;
    std::move_only_function<void()> aborted{};
    QString key{};

    // Keep probes and standalone panels on the same error and cancellation path.
    void run(base::Job& job) {
        const QScopedValueRollback scope(base::currentJob(), &job);
        try {
            if (!job.canceled() && work)
                work(job);
        } catch (const std::exception& e) {
            if (job.error().isEmpty())
                job.error() = QString::fromUtf8(e.what());
            if (job.error().isEmpty())
                job.error() = QObject::tr("Operation failed");
        } catch (...) {
            if (job.error().isEmpty())
                job.error() = QObject::tr("Operation failed");
        }
    }
};

class Tasks {
public:
    Tasks() = default;
    virtual ~Tasks() = default;
    Tasks(const Tasks&) = delete ("the scheduler belongs to its GUI thread");
    Tasks(Tasks&&) = delete ("the scheduler belongs to its GUI thread");
    Tasks& operator=(const Tasks&) = delete ("the scheduler belongs to its GUI thread");
    Tasks& operator=(Tasks&&) = delete ("the scheduler belongs to its GUI thread");
    virtual void submit(QObject* owner, Task task) = 0;
    [[nodiscard]] virtual bool busy() const = 0;
    virtual void closeWhenIdle() = 0;
    [[nodiscard]] static Tasks*& current() {
        static Tasks* service = nullptr; // GUI thread only
        return service;
    }
    static void install(QWidget* window, ProgressToast* toast);
    [[nodiscard]] static bool writing() { return current() != nullptr && current()->busy(); }
};

// Standalone panels and synchronous startup probes have no application scheduler.
inline void schedule(QObject* owner, Task task) {
    if (auto* service = Tasks::current()) {
        service->submit(owner, std::move(task));
        return;
    }
    base::Job job;
    task.run(job);
    if (job.seal() && job.error().isEmpty()) {
        if (task.ready)
            task.ready();
    } else {
        if (!job.error().isEmpty())
            qWarning().noquote() << job.error();
        if (task.aborted)
            task.aborted();
    }
}

} // namespace aoui::app
