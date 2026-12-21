#include "app/manifest.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>
#include <QVBoxLayout>

namespace aoui::app {
namespace {
// The keywords used by the bundled 1.0.0 schema. Never follow a user-supplied $schema.
void validate(const QJsonValue& value, const QJsonObject& rule, const QString& path,
              QStringList& errors) {
    const auto type = rule.value("type").toString();
    if ((type == "object" && !value.isObject()) || (type == "string" && !value.isString()) ||
        (type == "array" && !value.isArray()) ||
        (rule.contains("const") && rule.value("const") != value) ||
        (rule.contains("enum") && !rule.value("enum").toArray().contains(value))) {
        errors << path + " has an invalid value";
        return;
    }
    if (value.isObject()) {
        const auto object = value.toObject();
        const auto fields = rule.value("properties").toObject();
        for (const auto& key : rule.value("required").toArray())
            if (!object.contains(key.toString()))
                errors << path + "." + key.toString() + " is required";
        for (const auto& key : object.keys()) {
            if (!fields.contains(key))
                errors << path + "." + key + " is unknown";
            else
                validate(object.value(key), fields.value(key).toObject(), path + "." + key, errors);
        }
    } else if (value.isArray()) {
        const auto array = value.toArray();
        if (array.size() < rule.value("minItems").toInt() ||
            array.size() > rule.value("maxItems").toInt())
            errors << path + " has an invalid item count";
        QJsonArray seen;
        for (const auto& item : array) {
            if (rule.value("uniqueItems").toBool() && seen.contains(item))
                errors << path + " contains duplicates";
            validate(item, rule.value("items").toObject(),
                     path + "[" + QString::number(seen.size()) + "]", errors);
            seen.append(item);
        }
    } else if (value.isString()) {
        const auto s = value.toString();
        const auto length = s.toUcs4().size();
        static const QRegularExpression controls(QStringLiteral(R"([\x00-\x1f\x7f])"));
        if (s != s.trimmed() || controls.match(s).hasMatch() ||
            length < rule.value("minLength").toInt() ||
            length > rule.value("maxLength").toInt(65536) ||
            (rule.contains("pattern") &&
             !QRegularExpression(rule.value("pattern").toString()).match(s).hasMatch()) ||
            (path.startsWith("manifest.tags[") && s != s.toLower()))
            errors << path + " has invalid text";
    }
}

[[nodiscard]] QByteArray readFile(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.read(65537) : QByteArray{};
}

// QJsonDocument keeps the last duplicate key. Count original object members
// outside quoted strings and compare with the parsed tree.
[[nodiscard]] qsizetype members(const QJsonValue& value) {
    qsizetype count = 0;
    for (const auto& child : value.toObject())
        count += 1 + members(child);
    for (const auto& child : value.toArray())
        count += members(child);
    return count;
}
} // namespace

bool validRegistryPath(const QString& path) {
    static const QRegularExpression invalid(QStringLiteral(R"([\x00-\x1f\\:*?"<>|])"));
    static const QRegularExpression reserved(
        QStringLiteral(R"((?i)^(?:con|prn|aux|nul|com[0-9¹²³]|lpt[0-9¹²³])$)"));
    if (path.toUcs4().size() > 500 || invalid.match(path).hasMatch())
        return false;
    for (const auto& part : path.split('/')) {
        if (part.isEmpty() || part.endsWith('.') || part.trimmed() != part ||
            reserved.match(part.section('.', 0, 0).trimmed()).hasMatch())
            return false;
    }
    return true;
}

namespace {
// The registry applies these constraints in addition to JSON Schema 1.0.0.
void checkCatalog(const QJsonObject& object, QStringList& errors) {
    for (const auto* lang : {"ru", "eng"}) {
        QSet<QString> seen;
        for (const auto& item : object.value("tags").toArray()) {
            const auto tag = item.toObject().value(lang);
            if (!tag.isString())
                continue;
            const auto name = tag.toString().toCaseFolded();
            if (seen.contains(name))
                errors << "Duplicate tag " + name;
            seen.insert(name);
        }
    }
    const auto docs = object.value("assets").toObject().value("docs").toObject();
    for (const auto& links : {docs.value("links"), object.value("donation")}) {
        for (const auto& entry : links.toArray()) {
            const QUrl url(entry.toObject().value("url").toString(), QUrl::StrictMode);
            if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() ||
                !url.userInfo().isEmpty() || url.port(443) != 443)
                errors << "Invalid HTTPS link";
        }
    }
    QStringList paths = manifestImages(object);
    paths << object.value("installName").toString(object.value("name").toString())
          << object.value("license").toObject().value("file").toString()
          << object.value("release").toObject().value("asset").toString();
    if (docs.contains("readme"))
        paths << docs.value("readme").toString();
    for (const auto& files :
         {object.value("description").toObject().value("full"), object.value("changelog")})
        for (const auto& file : files.toObject())
            paths << file.toString();
    QSet<QString> configs;
    for (const auto& dir : object.value("configs").toArray()) {
        const auto key = dir.toString().toCaseFolded();
        if (configs.contains(key))
            errors << "Duplicate config directory " + key;
        configs.insert(key);
        paths << dir.toString();
    }
    for (const auto& path : paths)
        if (!validRegistryPath(path))
            errors << "Invalid registry path " + path;
}
} // namespace

QStringList checkManifest(const QByteArray& bytes) {
    if (bytes.size() > 65536 || !bytes.isValidUtf8())
        return {"Expected a UTF-8 manifest up to 64 KiB"};
    const auto doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject())
        return {"Invalid JSON manifest"};
    bool quoted = false;
    bool escape = false;
    qsizetype count = 0;
    for (const char c : bytes) {
        if (escape)
            escape = false;
        else if (c == '\\' && quoted)
            escape = true;
        else if (c == '"')
            quoted = !quoted;
        else if (!quoted && c == ':')
            ++count;
    }
    const auto object = doc.object();
    if (members(object) != count)
        return {"Duplicate manifest key"};
    const auto schema =
        QJsonDocument::fromJson(readFile(":/registry/addon-manifest.schema.json")).object();
    QStringList errors;
    validate(object, schema, "manifest", errors);
    if (errors.isEmpty())
        checkCatalog(object, errors);
    if (object.contains("replacement") && object.value("status") != "deprecated" &&
        object.value("status") != "archived")
        errors << "replacement requires deprecated or archived status";
    return errors;
}

QStringList manifestImages(const QJsonObject& manifest) {
    const auto images = manifest.value("assets").toObject().value("images").toObject();
    QStringList result;
    for (const auto& key : {"icon", "main"})
        if (images.contains(key))
            result << images.value(key).toString();
    for (const auto& entry : images.value("carousel").toArray())
        result << entry.toString();
    return result;
}

QString resourcePath(const QString& root, const QString& relative) {
    if (relative.contains('\\') || QDir::isAbsolutePath(relative) ||
        relative.split('/').contains(".."))
        return {};
    const QFileInfo file(QDir(root), relative);
    if (!file.isFile() || !file.canonicalFilePath().startsWith(QDir(root).canonicalPath() + "/"))
        return {};
    return file.canonicalFilePath();
}

namespace {
// Keep optional translations and additional authors in the JSON document.
void editFields(QWidget* parent, QPlainTextEdit& editor) {
    auto object = QJsonDocument::fromJson(editor.toPlainText().toUtf8()).object();
    if (object.isEmpty()) {
        QMessageBox::warning(parent, QObject::tr("Manifest"), QObject::tr("Fix the JSON first."));
        return;
    }
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Catalog details"));
    QFormLayout form(&dialog);
    auto authors = object.value("authors").toArray();
    auto first = authors.isEmpty() ? QJsonObject{} : authors.first().toObject();
    auto license = object.value("license").toObject();
    auto description = object.value("description").toObject();
    auto summary = description.value("short").toObject();
    auto release = object.value("release").toObject();
    QLineEdit name(object.value("name").toString()), author(first.value("name").toString());
    QLineEdit spdx(license.value("id").toString()), notice(license.value("file").toString());
    QLineEdit text(summary.value("ru").toString()), asset(release.value("asset").toString());
    QStringList tags, configs;
    const auto previous = object.value("tags").toArray();
    for (const auto& tag : previous)
        tags << tag.toObject().value("ru").toString();
    for (const auto& dir : object.value("configs").toArray())
        configs << dir.toString();
    QLineEdit keywords(tags.join(", ")), directories(configs.join(", "));
    form.addRow(QObject::tr("Name"), &name);
    form.addRow(QObject::tr("Primary author"), &author);
    form.addRow(QObject::tr("SPDX license"), &spdx);
    form.addRow(QObject::tr("License file"), &notice);
    form.addRow(QObject::tr("Short description (ru)"), &text);
    form.addRow(QObject::tr("Tags (ru, comma separated)"), &keywords);
    form.addRow(QObject::tr("Config directories (comma separated)"), &directories);
    form.addRow(QObject::tr("Archive file name"), &asset);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form.addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(640, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted)
        return;
    object.insert("name", name.text());
    first.insert("name", author.text());
    if (!authors.isEmpty())
        authors.removeFirst();
    authors.prepend(first);
    object.insert("authors", authors);
    license.insert("id", spdx.text());
    license.insert("file", notice.text());
    object.insert("license", license);
    summary.insert("ru", text.text());
    description.insert("short", summary);
    object.insert("description", description);
    release.insert("asset", asset.text());
    object.insert("release", release);
    QJsonArray next;
    for (const auto& word : keywords.text().split(',', Qt::SkipEmptyParts)) {
        const auto i = tags.indexOf(word.trimmed());
        next.append(i < 0 ? QJsonValue(QJsonObject{{"ru", word.trimmed()}}) : previous.at(i));
    }
    object.insert("tags", next);
    configs.clear();
    for (const auto& dir : directories.text().split(',', Qt::SkipEmptyParts))
        configs << dir.trimmed();
    object.insert("configs", QJsonArray::fromStringList(configs));
    if (object != QJsonDocument::fromJson(editor.toPlainText().toUtf8()).object()) {
        editor.setPlainText(QString::fromUtf8(QJsonDocument(object).toJson()));
        editor.document()->setModified(true);
    }
}
} // namespace

void editManifest(QWidget* parent, const QString& root, const QString& name,
                  const QString& author) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Allods Open Addons — publication"));
    QVBoxLayout layout(&dialog);
    const auto path = QDir(root).filePath("addon-manifest.json");
    const auto original = readFile(path);
    auto bytes = original;
    if (!QFileInfo::exists(path)) {
        auto object = QJsonDocument::fromJson(readFile(":/registry/addon-manifest.json")).object();
        object.insert("name", name);
        object.insert("authors", QJsonArray{QJsonObject{{"name", author}}});
        object.insert("release", QJsonObject{{"asset", name + ".pak"}});
        object.insert("tags", QJsonArray{QJsonObject{{"ru", ""}}});
        object.insert("description", QJsonObject{{"short", QJsonObject{{"ru", ""}}}});
        bytes = QJsonDocument(object).toJson();
    } else if (original.isEmpty() || original.size() > 65536 || !original.isValidUtf8()) {
        QMessageBox::warning(parent, dialog.windowTitle(),
                             QObject::tr("Cannot edit this manifest safely."));
        return;
    }
    QPlainTextEdit editor(QString::fromUtf8(bytes));
    QListWidget preview;
    preview.setViewMode(QListView::IconMode);
    preview.setIconSize({112, 90});
    preview.setMaximumHeight(145);
    QLabel status;
    status.setWordWrap(true);
    QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    QPushButton fields(QObject::tr("Edit catalog details…"));
    QObject::connect(&fields, &QPushButton::clicked, &dialog, [&] { editFields(&dialog, editor); });
    layout.addWidget(&fields);
    layout.addWidget(&editor);
    layout.addWidget(&preview);
    layout.addWidget(&status);
    layout.addWidget(&buttons);
    const auto update = [&] {
        const auto data = editor.toPlainText().toUtf8();
        const auto errors = checkManifest(data);
        buttons.button(QDialogButtonBox::Save)->setEnabled(errors.isEmpty());
        status.setTextFormat(Qt::PlainText);
        status.setText(errors.isEmpty() ? QObject::tr("Schema 1.0.0 verified") : errors.first());
        preview.clear();
        if (data.size() > 65536)
            return;
        for (const auto& image : manifestImages(QJsonDocument::fromJson(data).object())) {
            QImageReader reader(resourcePath(root, image));
            if (reader.size().isValid() &&
                reader.size().width() * qint64{reader.size().height()} <= 12000000) {
                reader.setScaledSize(reader.size().scaled(preview.iconSize(), Qt::KeepAspectRatio));
                new QListWidgetItem(QIcon(QPixmap::fromImage(reader.read())), image, &preview);
            } else {
                preview.addItem(QObject::tr("Missing or invalid image — %1").arg(image));
            }
        }
    };
    QObject::connect(&editor, &QPlainTextEdit::textChanged, &dialog, update);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto data = editor.toPlainText().toUtf8();
        if (!checkManifest(data).isEmpty())
            return;
        if (original.isEmpty() || editor.document()->isModified()) {
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() ||
                !file.commit()) {
                QMessageBox::warning(parent, dialog.windowTitle(), file.errorString());
                return;
            }
        }
        dialog.accept();
    });
    update();
    dialog.resize(740, 760);
    if (original.isEmpty())
        editFields(&dialog, editor);
    dialog.exec();
}
} // namespace aoui::app
