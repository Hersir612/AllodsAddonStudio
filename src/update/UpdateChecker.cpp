#include "update/UpdateChecker.h"

#include <algorithm>
#include <chrono>
#include <expected>
#include <limits>
#include <string_view>
#include <utility>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include "update/UpdatePackage.h"

namespace aoui::update {

namespace {
// Project number stays stable across repository renames.
constexpr std::string_view kLatestUrl =
    "https://gitlab.timurlyashev.su/api/v4/projects/35/releases/permalink/latest";
constexpr std::string_view kMirrorUrl =
    "https://api.github.com/repos/Hersir612/AllodsAddonStudio/releases/latest";
constexpr std::string_view kMarker = ".aoui-ready";
// Abort a stalled release-feed / download request rather than hanging forever.
constexpr std::chrono::seconds kTransferTimeout{30};

QString stripV(QString s) {
    if (s.startsWith(QLatin1Char('v')) || s.startsWith(QLatin1Char('V')))
        s.remove(0, 1);
    return s;
}

// Reject absolute paths and any ".." segment (staging-time traversal guard).
bool safeRel(const QString& p) {
    if (p.isEmpty() || QDir::isAbsolutePath(p) || p.contains(QLatin1String("..")) ||
        p.contains(QLatin1Char(':')) || p.contains(QLatin1Char('\\')) || p.contains(QChar::Null))
        return false;
    return true;
}
} // namespace

int UpdateChecker::compareVersions(const QString& a, const QString& b) {
    const auto seg = [](const QString& s) { // leading run of digits as an int
        int n = 0;
        for (const QChar c : s) {
            if (!c.isDigit())
                break;
            constexpr int kMax = std::numeric_limits<int>::max();
            if (n > (kMax - c.digitValue()) / 10)
                return kMax;
            n = n * 10 + c.digitValue();
        }
        return n;
    };
    const QStringList sa = stripV(a).split(QLatin1Char('.'));
    const QStringList sb = stripV(b).split(QLatin1Char('.'));
    for (int i = 0; i < std::max(sa.size(), sb.size()); ++i) {
        const int na = i < sa.size() ? seg(sa.at(i)) : 0;
        const int nb = i < sb.size() ? seg(sb.at(i)) : 0;
        if (na != nb)
            return na < nb ? -1 : 1;
    }
    return 0;
}

UpdateChecker::UpdateChecker(QString currentVersion, QObject* parent)
    : QObject(parent), m_current(std::move(currentVersion)),
      m_net(new QNetworkAccessManager(this)) {}

UpdateChecker::UpdateChecker(QString currentVersion, QNetworkAccessManager& transport,
                             QObject* parent)
    : QObject(parent), m_current(std::move(currentVersion)), m_net(&transport) {}

UpdateChecker::~UpdateChecker() = default;

QString UpdateChecker::stagingRoot() const {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
           QStringLiteral("/updates");
}

void UpdateChecker::startAuto() {
    const QSettings s;
    if (!s.value(QStringLiteral("updates/autoUpdate"), true).toBool())
        return;
    // Due if never checked or > the randomized 8–16 h window has passed.
    const auto last = s.value(QStringLiteral("updates/lastCheck")).toDateTime();
    const qint64 window = 8 * 3600 + QRandomGenerator::global()->bounded(8 * 3600);
    const bool overdue = !last.isValid() || last.secsTo(QDateTime::currentDateTimeUtc()) >= window;
    // Seconds in the type: the bare `window * 1000` this replaces was a qint64
    // of milliseconds handed to an int parameter.
    constexpr std::chrono::seconds kOverdueGrace{5};
    QTimer::singleShot(overdue ? kOverdueGrace : std::chrono::seconds{window}, this,
                       [this] { checkNow(CheckOrigin::Auto); });
}

void UpdateChecker::checkNow(CheckOrigin origin) {
    if (m_busy)
        return;
    m_busy = true;
    m_feed = Feed::Primary;
    m_requested.clear();
    requestLatest(origin);
}

void UpdateChecker::retryOrFail(const QString& message, CheckOrigin origin) {
    if (m_feed == Feed::Primary) {
        m_feed = Feed::Mirror;
        requestLatest(origin);
        return;
    }
    m_busy = false;
    emit failed(message, origin);
}

void UpdateChecker::requestLatest(CheckOrigin origin) {
    const auto endpoint = m_feed == Feed::Primary ? kLatestUrl : kMirrorUrl;
    QNetworkRequest req{QUrl(QString::fromLatin1(endpoint))};
    req.setRawHeader("User-Agent", "AllodsAddonStudio");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kTransferTimeout);
    QNetworkReply* reply = m_net->get(req);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, origin] { onLatestReply(reply, origin); });
}

void UpdateChecker::onLatestReply(QNetworkReply* reply, CheckOrigin origin) {
    reply->deleteLater();
    QSettings().setValue(QStringLiteral("updates/lastCheck"), QDateTime::currentDateTimeUtc());
    if (reply->error() != QNetworkReply::NoError) {
        retryOrFail(reply->errorString(), origin);
        return;
    }
    const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
    const QString tag = root.value(QStringLiteral("tag_name")).toString();
    static const QRegularExpression stable(
        QStringLiteral(R"(^v[0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9}\z)"));
    if (!stable.match(tag).hasMatch()) {
        retryOrFail(tr("Invalid release metadata"), origin);
        return;
    }
    const QString version = stripV(tag);
    if (!m_requested.isEmpty() && compareVersions(version, m_requested) < 0) {
        retryOrFail(tr("The mirror does not yet have this release"), origin);
        return;
    }
    if (compareVersions(version, m_current) <= 0 ||
        compareVersions(version, stagedVersion()) <= 0) {
        m_busy = false;
        emit upToDate(origin);
        return;
    }
    m_requested = version;
    const auto assets = root.value(QStringLiteral("assets"));
    const bool mirror = m_feed == Feed::Mirror;
    const auto links =
        mirror ? assets.toArray() : assets.toObject().value(QStringLiteral("links")).toArray();
    const auto key = mirror ? QStringLiteral("browser_download_url") : QStringLiteral("url");
    const auto filename = QStringLiteral("AllodsAddonStudio-%1-windows-x64.aouiupd").arg(version);
    const auto base =
        mirror ? QStringLiteral(
                     "https://github.com/Hersir612/AllodsAddonStudio/releases/download/v%1/")
               : QStringLiteral("https://gitlab.timurlyashev.su/api/v4/projects/35/packages/"
                                "generic/allods-addon-studio/%1/");
    const QString url = base.arg(version) + filename;
    if (std::ranges::none_of(links, [&](const QJsonValue& item) {
            return item.toObject().value(key).toString() == url;
        })) {
        retryOrFail(tr("release %1 has no .aouiupd asset").arg(version), origin);
        return;
    }
    emit updateAvailable(version);
    download(url, version, origin);
}

void UpdateChecker::download(const QString& url, const QString& version, CheckOrigin origin) {
    QNetworkRequest req{QUrl(url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kTransferTimeout);
    QNetworkReply* reply = m_net->get(req);
    connect(reply, &QNetworkReply::downloadProgress, this, &UpdateChecker::progress);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, version, origin] { onDownloadFinished(reply, version, origin); });
}

void UpdateChecker::onDownloadFinished(QNetworkReply* reply, const QString& version,
                                       CheckOrigin origin) {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
        retryOrFail(reply->errorString(), origin);
        return;
    }
    m_busy = false;
    const auto contents = UpdatePackage::verifyAndUnpack(reply->readAll());
    if (!contents) {
        emit failed(contents.error(), origin);
        return;
    }
    if (contents->appVersion != version || compareVersions(version, m_current) <= 0) {
        emit failed(tr("Update package version mismatch"), origin);
        return;
    }
    if (const auto staged = stage(*contents); !staged) {
        emit failed(staged.error(), origin);
        return;
    }
    emit readyToApply(version);
}

std::expected<void, QString> UpdateChecker::stage(const UpdateContents& contents) {
    const QString ready = stagingRoot() + QStringLiteral("/ready");
    // Wipe any previous staging entirely (subdirectories too, not just top-level
    // files -- a stale nested tree must not leak into the new install), then
    // write the files; the marker goes last.
    if (!QDir(ready).removeRecursively() || !QDir().mkpath(ready))
        return std::unexpected(tr("Cannot prepare the update folder"));
    for (const UpdateFile& f : contents.files) {
        if (!safeRel(f.path))
            return std::unexpected(QStringLiteral("unsafe path in package: %1").arg(f.path));
        const QString dst = ready + QLatin1Char('/') + f.path;
        QDir().mkpath(QFileInfo(dst).absolutePath());
        QFile out(dst);
        if (!out.open(QIODevice::WriteOnly) || out.write(f.data) != f.data.size())
            return std::unexpected(QStringLiteral("cannot write %1").arg(dst));
    }
    // The marker arms hasStagedUpdate(), so a failed write is a failed stage --
    // it must not fire readyToApply.
    QFile marker(ready + QLatin1Char('/') + QString::fromLatin1(kMarker));
    const QByteArray version = contents.appVersion.toUtf8();
    if (!marker.open(QIODevice::WriteOnly) || marker.write(version) != version.size())
        return std::unexpected(QStringLiteral("cannot write %1").arg(marker.fileName()));
    return {};
}

bool UpdateChecker::hasStagedUpdate() const {
    return compareVersions(stagedVersion(), m_current) > 0;
}

QString UpdateChecker::stagedVersion() const {
    QFile m(stagingRoot() + QStringLiteral("/ready/") + QString::fromLatin1(kMarker));
    return m.open(QIODevice::ReadOnly) ? QString::fromUtf8(m.readAll()).trimmed() : QString();
}

bool UpdateChecker::applyStagedUpdate() {
    if (!hasStagedUpdate())
        return false;
#ifdef Q_OS_WIN
    const QString installDir = QCoreApplication::applicationDirPath();
    const QString helper = installDir + QStringLiteral("/aoui-updater.exe");
    if (!QFile::exists(helper)) {
        emit failed(tr("updater helper is missing"), CheckOrigin::User);
        return false;
    }
    // Run the helper from a scratch copy so it isn't itself replaced mid-swap.
    const QString runDir = stagingRoot() + QStringLiteral("/run");
    QDir().mkpath(runDir);
    const QString runHelper = runDir + QStringLiteral("/aoui-updater.exe");
    QFile::remove(runHelper);
    if (!QFile::copy(helper, runHelper)) {
        emit failed(tr("cannot stage the updater helper"), CheckOrigin::User);
        return false;
    }
    const QStringList args{QStringLiteral("--apply"),
                           QStringLiteral("--pid"),
                           QString::number(QCoreApplication::applicationPid()),
                           QStringLiteral("--src"),
                           QDir::toNativeSeparators(stagingRoot() + QStringLiteral("/ready")),
                           QStringLiteral("--dst"),
                           QDir::toNativeSeparators(installDir),
                           QStringLiteral("--exe"),
                           QStringLiteral("aas.exe"),
                           QStringLiteral("--relaunch"),
                           QStringLiteral("--version"),
                           stagedVersion()};
    if (!QProcess::startDetached(runHelper, args)) {
        emit failed(tr("cannot launch the updater helper"), CheckOrigin::User);
        return false;
    }
    QCoreApplication::quit();
    return true;
#else
    emit failed(tr("in-place update is only supported on Windows; reinstall from the release"),
                CheckOrigin::User);
    return false;
#endif
}

} // namespace aoui::update
