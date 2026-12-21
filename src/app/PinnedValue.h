#pragma once

#include <cstdint>

#include <QFrame>
#include <QString>

class QLabel;

namespace aoui::app {

// A value out of a stopped run, kept on screen after the hover that showed it
// has gone: pinned to the line it was read on, and re-read at every stop.
//
// A tooltip answers "what is this right now" and then vanishes -- which is the
// wrong shape for the question a person actually has while stepping, "what is
// this becoming". Qt Creator answers it by letting a debugger tooltip be
// pinned; this is the same thing, a small frame parented to the editor's
// viewport that the editor keeps beside its line.
//
// It holds no reference to the run. What it shows was handed to it as text, and
// when the run moves on the last text stays, dimmed: "this is what it WAS" is
// worth more than an empty box, and it can never be mistaken for a live value.
class PinnedValue : public QFrame {
    Q_OBJECT

public:
    enum class Freshness : std::uint8_t { Fresh, Stale };

    // `line` is 0-based, the way the editor counts blocks and the hover reports
    // them. `identifier` is what to ask the debugger for at the next stop.
    PinnedValue(QString path, int line, QString identifier, QWidget* parent);
    ~PinnedValue() override = default;

    // A QWidget with live child pointers: copying/moving is meaningless.
    PinnedValue(const PinnedValue&) = delete("widgets are not copyable");
    PinnedValue& operator=(const PinnedValue&) = delete("widgets are not copyable");
    PinnedValue(PinnedValue&&) = delete("widgets are not copyable");
    PinnedValue& operator=(PinnedValue&&) = delete("widgets are not copyable");

    [[nodiscard]] QString path() const { return m_path; }
    [[nodiscard]] int line() const noexcept { return m_line; }
    [[nodiscard]] QString identifier() const { return m_identifier; }

    // What the run says it holds now, or what it last said. An empty text with
    // Stale keeps whatever was shown before -- a stop that cannot answer for
    // this name (another file's frame, a resumed run) has not disproved it.
    void setValue(const QString& text, Freshness freshness);
    [[nodiscard]] QString text() const;
    [[nodiscard]] bool isStale() const noexcept { return m_freshness == Freshness::Stale; }

signals:
    // The × was pressed. The editor owns the pin and takes it from here.
    void unpinned();

private:
    void applyFreshness();

    QString m_path;
    int m_line = 0;
    QString m_identifier;
    QLabel* m_text = nullptr;
    Freshness m_freshness = Freshness::Fresh;
};

} // namespace aoui::app
