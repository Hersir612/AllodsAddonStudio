#pragma once

#include <cstddef>
#include <vector>

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace aoui::io {

// The embedded Allods API documentation (resources/apidocs/api.json, generated
// from the ModdingDocuments Markdown corpus by scripts/build-api-db.py):
// per-field docs of the widget resource types for the inspector tooltips, and
// the function/event/enum cards for the API help dock and the script editor.
// Russian-only, like the official docs it is built from.

struct ApiFieldDoc {
    QString type;         // declaring XDB type ("Widget", "WidgetLayer", ...)
    QString name;         // field name, exact case
    QString sig;          // documented type ("boolean", "number (enum ...)")
    QString doc;          // description
    QString defaultValue; // extracted "по умолчанию ..." value, may be empty
    QStringList values;   // allowed enum constants, may be empty
    QString page;         // widget page the field is documented on
};

struct ApiSymbolDoc {
    enum class Kind : std::uint8_t { Function, Event, Enum, Type };
    Kind kind = Kind::Function;
    QString name;       // callable/base name: "GetChildChecked", "EVENT_..."
    QString qual;       // qualified spelling: "avatar.GetId", "GetChildChecked"
    QString sig;        // full call signature, functions only
    QString brief;      // first paragraph of the card
    QString md;         // the whole card, Markdown
    QString lib;        // owning Lua library ("avatar", "common", ...), if any
    QString file;       // source card stem, e.g. "WidgetGetChildChecked"
    QStringList values; // string enum constants, enums only
};

class ApiDocs {
public:
    // The lazily-parsed singleton; loaded() is false when the resource is
    // missing or malformed (every lookup then just misses).
    [[nodiscard]] static const ApiDocs& instance() {
        static const ApiDocs docs;
        return docs;
    }

    [[nodiscard]] bool loaded() const { return loaded_; }

    // Field docs for the inspector: exact (declaring type, field) first, then
    // a case-insensitive match within the type, then a field name unique
    // across all types. Null when unknown.
    [[nodiscard]] const ApiFieldDoc* fieldDoc(QStringView ownerType, QStringView field) const {
        const QString exact = fieldKey(ownerType.toString(), field.toString());
        if (const auto it = fields_.constFind(exact); it != fields_.constEnd())
            return &*it;
        const auto byKeyAlias = [this](const QHash<QString, QString>& index,
                                       const QString& aliasKey) -> const ApiFieldDoc* {
            const auto a = index.constFind(aliasKey);
            if (a == index.constEnd())
                return nullptr;
            const auto it = fields_.constFind(*a);
            return it != fields_.constEnd() ? &*it : nullptr;
        };
        if (const auto* fd = byKeyAlias(fieldsFold_, exact.toLower()))
            return fd;
        return byKeyAlias(uniqueField_, field.toString().toLower());
    }

    // The full Markdown page a widget type is documented on ("" if none).
    // Nested types resolve through their fields' page (WidgetPlacement lives
    // on the WidgetPlacementXY page).
    [[nodiscard]] QString widgetPage(QStringView type) const {
        return pages_.value(type.toString());
    }

    // The widget pages by the stem the cards link them with
    // ("../widgets/sEffectsPlayEffectTemplate.md"): what an effect card
    // defers its parameters to.
    [[nodiscard]] const QHash<QString, QString>& pagesByFile() const { return pagesByFile_; }

    // A function/event/enum/type card by name, qualified name, or card stem.
    [[nodiscard]] const ApiSymbolDoc* symbol(QStringView name) const {
        const auto it = symbolIndex_.constFind(name.toString());
        if (it == symbolIndex_.constEnd())
            return nullptr;
        // почему это безопасно: значения symbolIndex_ пишет единственное место —
        // `symbolIndex_.insert(key, idx)` в ctor, где idx это позиция только что
        // добавленного в symbols_ элемента; symbols_ не уменьшается никогда;
        // см. docs/guideline-exceptions.md#13.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        return &symbols_[*it];
    }

    // Every card, functions first — the script editor's completion source.
    [[nodiscard]] const std::vector<ApiSymbolDoc>& symbols() const { return symbols_; }

private:
    ApiDocs() {
        QFile f(QStringLiteral(":/apidocs/api.json"));
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isObject())
            return;
        const QJsonObject root = doc.object();

        const auto addSymbols = [this](const QJsonArray& arr, ApiSymbolDoc::Kind kind) {
            for (const auto& v : arr) {
                const QJsonObject o = v.toObject();
                ApiSymbolDoc s;
                s.kind = kind;
                s.name = o.value(QLatin1String("name")).toString();
                s.qual = o.value(QLatin1String("qual")).toString(s.name);
                s.sig = o.value(QLatin1String("sig")).toString();
                s.brief = o.value(QLatin1String("brief")).toString();
                s.md = o.value(QLatin1String("md")).toString();
                s.lib = o.value(QLatin1String("lib")).toString();
                s.file = o.value(QLatin1String("file")).toString();
                for (const auto& val : o.value(QLatin1String("values")).toArray())
                    s.values << val.toString();
                const std::size_t idx = symbols_.size();
                symbols_.push_back(std::move(s));
                const ApiSymbolDoc& ref = symbols_.back();
                // First writer wins: functions are inserted first, so a
                // function shadows a same-named event/enum in plain lookups.
                for (const QString& key : {ref.name, ref.qual, ref.file})
                    if (!key.isEmpty() && !symbolIndex_.contains(key))
                        symbolIndex_.insert(key, idx);
            }
        };
        addSymbols(root.value(QLatin1String("functions")).toArray(), ApiSymbolDoc::Kind::Function);
        addSymbols(root.value(QLatin1String("events")).toArray(), ApiSymbolDoc::Kind::Event);
        addSymbols(root.value(QLatin1String("enums")).toArray(), ApiSymbolDoc::Kind::Enum);
        addSymbols(root.value(QLatin1String("types")).toArray(), ApiSymbolDoc::Kind::Type);

        const QJsonObject pages = root.value(QLatin1String("widgetPages")).toObject();
        for (auto it = pages.constBegin(); it != pages.constEnd(); ++it) {
            const QJsonObject page = it.value().toObject();
            const QString md = page.value(QLatin1String("md")).toString();
            pages_.insert(it.key(), md);
            if (const QString file = page.value(QLatin1String("file")).toString();
                !file.isEmpty() && !pagesByFile_.contains(file))
                pagesByFile_.insert(file, md);
        }

        for (const auto& v : root.value(QLatin1String("widgetFields")).toArray()) {
            const QJsonObject o = v.toObject();
            ApiFieldDoc fd;
            fd.type = o.value(QLatin1String("type")).toString();
            fd.name = o.value(QLatin1String("name")).toString();
            fd.sig = o.value(QLatin1String("sig")).toString();
            fd.doc = o.value(QLatin1String("doc")).toString();
            fd.defaultValue = o.value(QLatin1String("default")).toString();
            for (const auto& val : o.value(QLatin1String("values")).toArray())
                fd.values << val.toString();
            fd.page = o.value(QLatin1String("page")).toString();
            const QString key = fieldKey(fd.type, fd.name);
            // A nested type documented mid-page still gets a help page: point
            // it at the page its fields appear on (never pin an empty page —
            // a later field of the same type may know a real one).
            if (const QString pageMd = pages_.value(fd.page);
                !pageMd.isEmpty() && !pages_.contains(fd.type))
                pages_.insert(fd.type, pageMd);
            const QString bare = fd.name.toLower();
            fields_.insert(key, std::move(fd));
            fieldsFold_.insert(key.toLower(), key);
            // Track fields whose bare name is unique across all types — the
            // any-type fallback may only use unambiguous names.
            if (const auto it = uniqueField_.find(bare); it == uniqueField_.end())
                uniqueField_.insert(bare, key);
            else if (*it != key)
                *it = QString(); // ambiguous -> disabled
        }
        uniqueField_.removeIf([](const auto& it) { return it.value().isEmpty(); });
        loaded_ = true;
    }

    [[nodiscard]] static QString fieldKey(const QString& type, const QString& name) {
        return type + QLatin1Char('/') + name;
    }

    bool loaded_ = false;
    std::vector<ApiSymbolDoc> symbols_;
    QHash<QString, std::size_t> symbolIndex_; // name / qual / card stem -> index
    QHash<QString, ApiFieldDoc> fields_; // "Type/field" -> doc
    QHash<QString, QString> fieldsFold_; // lowercased key -> exact key
    QHash<QString, QString> uniqueField_; // bare lowercased field -> exact key
    QHash<QString, QString> pages_;      // widget type -> page markdown
    QHash<QString, QString> pagesByFile_; // page file stem -> page markdown
};

} // namespace aoui::io
