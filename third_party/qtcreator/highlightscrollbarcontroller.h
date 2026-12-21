// Copyright (C) 2017 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

// Vendored from Qt Creator (src/plugins/coreplugin/find/highlightscrollbarcontroller.h)
// — see README.md in this directory for provenance and local modifications
// (Utils::Id -> QString, Utils::Theme::Color -> QRgb, namespace Core -> qtc).

#pragma once

#include <QColor>
#include <QHash>
#include <QPointer>
#include <QString>
#include <QVector>

QT_BEGIN_NAMESPACE
class QAbstractScrollArea;
class QScrollBar;
QT_END_NAMESPACE

namespace qtc {

struct Highlight
{
    enum Priority {
        Invalid = -1,
        LowPriority = 0,
        NormalPriority = 1,
        HighPriority = 2,
        HighestPriority = 3
    };

    Highlight(QString category, int position, int length, QRgb color, Priority priority);
    Highlight() = default;

    QString category;
    int position = -1;
    int length = 0;
    QRgb color = 0xff000000;
    Priority priority = Invalid;
};

class HighlightScrollBarOverlay;

class HighlightScrollBarController
{
public:
    HighlightScrollBarController() = default;
    ~HighlightScrollBarController();

    QScrollBar *scrollBar() const;
    QAbstractScrollArea *scrollArea() const;
    void setScrollArea(QAbstractScrollArea *scrollArea);

    double visibleRange() const;
    void setVisibleRange(double visibleRange);

    double margin() const;
    void setMargin(double margin);

    QHash<QString, QVector<Highlight>> highlights() const;
    void addHighlight(Highlight highlight);

    void removeHighlights(const QString &id);
    void removeAllHighlights();

private:
    QHash<QString, QVector<Highlight> > m_highlights;
    double m_visibleRange = 0.0; // in pixels
    double m_margin = 0.0;       // in pixels
    QAbstractScrollArea *m_scrollArea = nullptr;
    QPointer<HighlightScrollBarOverlay> m_overlay;
};

} // namespace qtc
