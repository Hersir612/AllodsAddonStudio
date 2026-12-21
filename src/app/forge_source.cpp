#include "app/forge_source.h"

#include <expected>

#include <QDir>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>
#include <QTimer>
#include <QUrl>

#include "base/fs_util.h"
#include "base/job.h"
#include "io/pak.h"

namespace aoui::app::deps {
namespace {
constexpr qint64 maxArchive = qint64{64} * 1024 * 1024;
constexpr int timeoutMs = 60000;

[[nodiscard]] QString api(const Source& source) {
    if (source.host == github)
        return "https://api.github.com/repos/" + source.project;
    return "https://gitlab.timurlyashev.su/api/v4/projects/" +
           QString::fromLatin1(QUrl::toPercentEncoding(source.project)) + "/repository";
}

// Runs only in the worker thread or the headless process.
[[nodiscard]] std::expected<QByteArray, QString> get(const QString& url, base::Job& job) {
    QNetworkAccessManager net;
    QNetworkRequest request{QUrl(url)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    request.setTransferTimeout(timeoutMs);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("AllodsAddonStudio"));
    QEventLoop loop;
    auto* reply = net.get(request);
    QByteArray bytes;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, reply, [&] {
        if (job.canceled())
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        bytes += reply->readAll();
        if (bytes.size() > maxArchive)
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    poll.start(100);
    QTimer::singleShot(timeoutMs, reply, &QNetworkReply::abort);
    if (!reply->isFinished())
        loop.exec();
    if (reply->error() != QNetworkReply::NoError ||
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
        bytes.size() > maxArchive)
        return std::unexpected(url + ": " + reply->errorString());
    return bytes;
}
} // namespace
bool validName(const QString& name) {
    static const QRegularExpression allowed(R"(\A[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}\z)");
    return allowed.match(name).hasMatch() && !name.endsWith('.');
}
bool validRevision(const QString& sha) {
    static const QRegularExpression revision(R"(\A[0-9a-f]{40}\z)");
    return revision.match(sha).hasMatch();
}
bool Source::valid() const {
    return (host == github || host == gitlab) && project.count('/') == 1 &&
           validName(project.section('/', 0, 0)) && validName(project.section('/', 1));
}
std::expected<QString, QString> Source::latest(base::Job& job) const {
    if (!valid())
        return std::unexpected("Invalid source " + project);
    const auto data = get(api(*this) + "/tags", job);
    if (!data)
        return std::unexpected(data.error());
    const auto tags = QJsonDocument::fromJson(*data).array();
    if (tags.empty())
        return std::unexpected("No tags for " + project);
    return tags.first().toObject().value("name").toString();
}
std::expected<QString, QString> Source::resolve(const QString& tag, base::Job& job) const {
    if (!valid() || !validName(tag))
        return std::unexpected("Invalid project or tag " + project + " " + tag);
    const auto data = get(api(*this) +
                              (host == github  ? "/commits/"
                               : tag == "main" ? "/branches/"
                                               : "/tags/") +
                              tag,
                          job);
    if (!data)
        return std::unexpected(data.error());
    const auto object = QJsonDocument::fromJson(*data).object();
    QString sha = host == github ? object.value("sha").toString()
                                 : object.value("commit").toObject().value("id").toString();
    if (!validRevision(sha))
        return std::unexpected("Invalid revision for " + project);
    return sha;
}
std::expected<io::PakArchive, QString> Source::archive(const QString& sha, AccessMode mode,
                                                       base::Job& job) const {
    if (!valid() || !validRevision(sha))
        return std::unexpected("Invalid revision for " + project);
    const QString cache = qEnvironmentVariable(
        "AAS_DEPS_CACHE", QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
                              "/AllodsAddonStudio/forge");
    const auto path = QDir(cache).filePath(host + "/" + project + "/" + sha + ".zip");
    if (!QFileInfo::exists(path)) {
        if (mode == AccessMode::Local)
            return std::unexpected("Missing cached archive " + path);
        const auto url = host == github ? "https://codeload.github.com/" + project + "/zip/" + sha
                                        : api(*this) + "/archive.zip?sha=" + sha;
        const auto data = get(url, job);
        if (!data)
            return std::unexpected(data.error());
        QSaveFile file(path);
        if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !file.open(QIODevice::WriteOnly) ||
            file.write(*data) != data->size() || !file.commit())
            return std::unexpected("Cannot cache " + path);
    }
    if (QFileInfo(path).size() > maxArchive)
        return std::unexpected("Archive too large " + path);
    return io::PakArchive::open(io::toPath(path));
}
} // namespace aoui::app::deps
