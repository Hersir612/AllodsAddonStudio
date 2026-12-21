#include "render/game_stylesheet.h"

#include <utility>

#include <QFile>
#include <QHash>
#include <QIODevice>
#include <QString>
#include <QXmlStreamReader>

#include "render/stylesheet.h"

// aoui_render is a static library, so nothing pulls the generated resource
// initializer in by itself; see the same note in emu/api_stubs.cpp for why it
// is a file-scope static and not in a namespace
// (docs/guideline-exceptions.md#17).
// NOLINTNEXTLINE(misc-use-anonymous-namespace)
static void initStyleResources() {
    static const bool done = [] {
        Q_INIT_RESOURCE(styles);
        return true;
    }();
    static_cast<void>(done);
}

namespace aoui::render {

namespace {

// <Item><Key>…</Key><Value>…</Value></Item> inside a selector's <Items>.
struct Property {
    QString key;
    QString value;
};

[[nodiscard]] Property readProperty(QXmlStreamReader& xr) {
    Property out;
    while (xr.readNextStartElement()) {
        if (xr.name() == u"Key")
            out.key = xr.readElementText();
        else if (xr.name() == u"Value")
            out.value = xr.readElementText();
        else
            xr.skipCurrentElement();
    }
    return out;
}

// <Item><Name>…</Name><Items>…</Items></Item> inside <Selectors>.
struct Selector {
    QString name;
    QHash<QString, QString> props;
};

[[nodiscard]] Selector readSelector(QXmlStreamReader& xr) {
    Selector out;
    while (xr.readNextStartElement()) {
        if (xr.name() == u"Name") {
            out.name = xr.readElementText();
        } else if (xr.name() == u"Items") {
            while (xr.readNextStartElement()) {
                if (xr.name() != u"Item") {
                    xr.skipCurrentElement();
                    continue;
                }
                Property property = readProperty(xr);
                if (!property.key.isEmpty())
                    out.props.insert(std::move(property.key), std::move(property.value));
            }
        } else {
            xr.skipCurrentElement();
        }
    }
    return out;
}

} // namespace

StyleSheet parseWidgetCss(QStringView xml) {
    StyleSheet out;
    QXmlStreamReader xr(xml);
    if (!xr.readNextStartElement() || xr.name() != u"WidgetCss")
        return out;
    while (xr.readNextStartElement()) {
        if (xr.name() != u"Selectors") {
            xr.skipCurrentElement();
            continue;
        }
        while (xr.readNextStartElement()) {
            if (xr.name() != u"Item") {
                xr.skipCurrentElement();
                continue;
            }
            const Selector selector = readSelector(xr);
            if (selector.name.isEmpty())
                continue;
            // A selector declared twice adds to the first, as mergeCss does.
            out.classes[selector.name].insert(selector.props);
        }
    }
    return out;
}

const StyleSheet& gameStyleSheet() {
    static const StyleSheet sheet = [] {
        initStyleResources();
        QFile file(QStringLiteral(":/styles/Game.(WidgetCss).xdb"));
        if (!file.open(QIODevice::ReadOnly))
            return StyleSheet{};
        return parseWidgetCss(QString::fromUtf8(file.readAll()));
    }();
    return sheet;
}

} // namespace aoui::render
