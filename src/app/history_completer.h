#pragma once

#include <QCompleter>
#include <QLineEdit>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QStringListModel>

#include "app/settings_util.h"

// Persistent completion history for a line edit (Qt Creator's
// HistoryCompleter): what the user has submitted before, most recent first,
// kept in QSettings under `key` and offered back as completions. A filter
// field, a path field, a search field -- each remembers its own past across
// sessions, and the past of one never leaks into another.
namespace aoui::app {

constexpr int kHistoryLimitDefault = 20;

// Wire `edit` to the history under `key`. Every non-empty text committed
// with Return joins the front of the list (moving up if already there); the
// list is capped at `limit` and written back at once. The completer and its
// model are children of the edit.
inline void attachHistory(QLineEdit& edit, const QString& key, int limit = kHistoryLimitDefault) {
    auto* model = new QStringListModel(QSettings().value(key).toStringList(), &edit);
    auto* completer = new QCompleter(model, &edit);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    edit.setCompleter(completer);
    QObject::connect(&edit, &QLineEdit::returnPressed, &edit, [&edit, model, key, limit] {
        const QString text = edit.text().trimmed();
        if (text.isEmpty())
            return;
        QStringList history = model->stringList();
        history.removeAll(text);
        history.prepend(text);
        while (history.size() > limit)
            history.removeLast();
        model->setStringList(history);
        QSettings settings;
        setValueWithDefault(settings, key, history, QStringList{});
    });
}

} // namespace aoui::app
