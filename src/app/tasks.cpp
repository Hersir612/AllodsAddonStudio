#include "app/tasks.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScrollBar>
#include <QStringList>
#include <QTabBar>
#include <QTextEdit>
#include <QThreadPool>
#include <QTimer>
#include <QUndoView>
#include <QtConcurrentRun>

#include "app/ProgressToast.h"
#include "base/job.h"

namespace aoui::app {
namespace {

struct Pending {
    base::Job job;
    Task task;
    QPointer<QObject> owner;
    QElapsedTimer age;
};

class TaskManager final : public QObject, public Tasks {
public:
    TaskManager(QWidget* host, ProgressToast* toast) : QObject(host), host_(host), toast_(toast) {
        constexpr int maxReads = 3;
        constexpr int workerStackBytes = 16 * 1024 * 1024;
        reads_.setMaxThreadCount(maxReads);
        documents_.setMaxThreadCount(1);
        // Recursive XDB graphs also have to fit on Windows worker stacks.
        for (auto* pool : {&reads_, &documents_})
            pool->setStackSize(workerStackBytes);
        connect(&timer_, &QTimer::timeout, this, [this] { update(); });
        connect(toast_, &ProgressToast::cancelRequested, this, [this] {
            if (shown_)
                shown_->job.cancel();
        });
        qApp->installEventFilter(this);
    }

    TaskManager(const TaskManager&) = delete ("the scheduler is installed once per window");
    TaskManager(TaskManager&&) = delete ("the scheduler is installed once per window");
    TaskManager&
    operator=(const TaskManager&) = delete ("the scheduler is installed once per window");
    TaskManager& operator=(TaskManager&&) = delete ("the scheduler is installed once per window");

    ~TaskManager() override {
        current() = nullptr;
        for (const auto& op : active_)
            op->job.cancel();
    }

    [[nodiscard]] bool busy() const override {
        return std::ranges::any_of(
            active_, [](const auto& op) { return op->task.access == Access::Document; });
    }

    void closeWhenIdle() override {
        closing_ = true;
        for (const auto& op : active_)
            op->job.cancel();
    }

    void submit(QObject* owner, Task task) override {
        const bool exclusive = task.access == Access::Document;
        if (closing_ || (exclusive && busy())) {
            if (task.aborted)
                task.aborted();
            return;
        }
        // An open/save/reload invalidates outstanding document queries.
        if (exclusive)
            for (const auto& op : active_)
                if (op->owner == host_ && op->task.access == Access::Read)
                    op->job.cancel();
        if (!task.key.isEmpty())
            for (const auto& op : active_)
                if (op->owner == owner && op->task.key == task.key)
                    op->job.cancel();

        const auto op = std::make_shared<Pending>();
        op->owner = owner;
        op->task = std::move(task);
        op->age.start();
        active_.push_back(op);
        if (!timer_.isActive())
            timer_.start(std::chrono::milliseconds{50});
        auto* watcher = new QFutureWatcher<void>(this);
        connect(watcher, &QFutureWatcher<void>::finished, this, [this, op, watcher] {
            watcher->deleteLater();
            std::erase(active_, op);
            if (active_.empty())
                timer_.stop();
            const bool canceled = !op->job.seal();
            const auto& error = op->job.error();
            if (shown_ == op) {
                shown_.reset();
                toast_->finish(canceled ? QObject::tr("Canceled") : QObject::tr("Done"));
            }
            if (!error.isEmpty()) {
                qWarning().noquote() << error;
                if (!canceled || op->task.access == Access::Document) {
                    emit toast_->operationFailed(error);
                    if (op->task.access == Access::Document)
                        documentErrors_.append(error);
                    else
                        pendingErrors_.append(error);
                }
            }
            if (op->owner) {
                if (!canceled && error.isEmpty()) {
                    // A fast retry can finish before the progress delay elapsed.
                    if (op->task.access == Access::Document) {
                        documentErrors_.clear();
                        toast_->dismissFailure();
                    }
                    if (op->task.ready)
                        op->task.ready();
                } else if (op->task.aborted)
                    op->task.aborted();
            }
            // A short write may fail while another panel still owns the
            // progress card. Preserve diagnostics until the card is free.
            if (active_.empty() && (!pendingErrors_.isEmpty() || !documentErrors_.isEmpty())) {
                toast_->fail((pendingErrors_ + documentErrors_).join(u'\n'));
                pendingErrors_.clear();
                documentErrors_.clear();
            }
            if (closing_ && active_.empty()) {
                closing_ = false;
                QTimer::singleShot(0, host_, &QWidget::close);
            }
        });
        watcher->setFuture(
            QtConcurrent::run(exclusive ? &documents_ : &reads_, [op] { op->task.run(op->job); }));
    }

    bool eventFilter(QObject* obj, QEvent* e) override {
        if (!busy() || QApplication::activeModalWidget())
            return false;
        switch (e->type()) {
        case QEvent::Shortcut:
            return !obj->property("aouiNavigation").toBool();
        case QEvent::Drop:
        case QEvent::ContextMenu:
        case QEvent::InputMethod:
            return true;
        case QEvent::KeyPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
            break;
        default:
            return false;
        }
        auto* w = qobject_cast<QWidget*>(obj);
        if (!w || w->window() == toast_ || qobject_cast<QScrollBar*>(w) ||
            qobject_cast<QTabBar*>(w))
            return false;
        if (qobject_cast<QDialog*>(w->window()))
            return false;
        if (e->type() == QEvent::KeyPress) {
            if (qobject_cast<QUndoView*>(w))
                return true;
            const auto* press = dynamic_cast<QKeyEvent*>(e);
            if (!press)
                return true;
            if (press->matches(QKeySequence::Copy) || press->matches(QKeySequence::SelectAll))
                return false;
            const int key = press->key();
            return key < Qt::Key_Home || key > Qt::Key_PageDown;
        }
        if (const auto* mouse = dynamic_cast<QMouseEvent*>(e);
            mouse && mouse->button() == Qt::MiddleButton) {
            // X11 pastes the selection on release. Keep middle-button
            // panning available on the canvas.
            for (QObject* p = w; p; p = p->parent())
                if (qobject_cast<QPlainTextEdit*>(p) || qobject_cast<QTextEdit*>(p))
                    return true;
            return false;
        }
        if (e->type() == QEvent::MouseButtonRelease)
            return false;
        for (QObject* p = w; p; p = p->parent())
            if (p->inherits("ads::CDockWidgetTab") || p->property("aouiNavigation").toBool() ||
                qobject_cast<QPlainTextEdit*>(p) || qobject_cast<QTextEdit*>(p))
                return e->type() == QEvent::MouseButtonDblClick;
        return true;
    }

private:
    void update() {
        if (active_.empty())
            return;
        const auto first = std::ranges::find_if(
            active_, [](const auto& p) { return p->task.access == Access::Document; });
        const auto& op = first == active_.end() ? active_.front() : *first;
        constexpr int revealAfterMs = 200;
        if (op->age.elapsed() < revealAfterMs && !shown_)
            return;
        const auto info = op->job.progress();
        if (shown_ != op) {
            shown_ = op;
            toast_->begin(op->task.title, info.total, ProgressToast::Cancelable::Yes);
        }
        const QString extra =
            active_.size() > 1 ? QStringLiteral(" (+%1)").arg(active_.size() - 1) : QString{};
        toast_->setProgress(info.done, info.total, info.detail + extra);
    }
    QWidget* host_;
    ProgressToast* toast_;
    QTimer timer_;
    bool closing_ = false;
    QStringList pendingErrors_;
    QStringList documentErrors_;
    std::vector<std::shared_ptr<Pending>> active_;
    std::shared_ptr<Pending> shown_;
    QThreadPool reads_;
    QThreadPool documents_;
};
} // namespace

void Tasks::install(QWidget* window, ProgressToast* toast) {
    current() = new TaskManager(window, toast);
}

} // namespace aoui::app
