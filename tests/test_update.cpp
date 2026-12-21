#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "app/profile_migration.h"
#include "update/UpdateChecker.h"

using aoui::update::UpdateChecker;

namespace {

// Route requests to local data or a missing file. No public endpoint is contacted.
class Transport final : public QNetworkAccessManager {
public:
    QList<QUrl> responses;
    QList<QUrl> requests;
    static QUrl json(const QString& text) {
        return QUrl(QStringLiteral("data:application/json,") +
                    QString::fromLatin1(QUrl::toPercentEncoding(text)));
    }
    static QUrl release(const QString& field, const QString& base) {
        const auto asset =
            QStringLiteral(R"({"%1":"%2AllodsAddonStudio-0.48.0-windows-x64.aouiupd"})")
                .arg(field, base);
        const auto list = QStringLiteral("[%1]").arg(asset);
        const auto assets =
            field == QStringLiteral("url") ? QStringLiteral(R"({"links":%1})").arg(list) : list;
        return json(QStringLiteral(R"({"tag_name":"v0.48.0","assets":%1})").arg(assets));
    }
    static QUrl primary() {
        return release(QStringLiteral("url"),
                       QStringLiteral("https://gitlab.timurlyashev.su/api/v4/projects/35/packages/"
                                      "generic/allods-addon-studio/0.48.0/"));
    }
    static QUrl mirror() {
        return release(
            QStringLiteral("browser_download_url"),
            QStringLiteral(
                "https://github.com/Hersir612/AllodsAddonStudio/releases/download/v0.48.0/"));
    }

protected:
    QNetworkReply* createRequest(Operation op, const QNetworkRequest& req,
                                 QIODevice* body) override {
        requests.append(req.url());
        const auto response = responses.isEmpty() ? QUrl() : responses.takeFirst();
        return QNetworkAccessManager::createRequest(op, QNetworkRequest(response), body);
    }
};

class TestUpdate final : public QObject {
    Q_OBJECT
    QTemporaryDir m_root;
private slots:
    void initTestCase() {
        QVERIFY(m_root.isValid());
        const auto home = m_root.path().toUtf8();
        qputenv("XDG_CONFIG_HOME", home);
        qputenv("XDG_DATA_HOME", home);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_root.path());
        QCoreApplication::setOrganizationName(QStringLiteral("UpdateTest"));
        QCoreApplication::setApplicationName(QStringLiteral("UpdateTest"));
    }
    void bothUnavailable() {
        Transport net;
        UpdateChecker checker(QStringLiteral("0.47.0"), net);
        const QSignalSpy failure(&checker, &UpdateChecker::failed);
        checker.checkNow();
        checker.checkNow();
        QTRY_COMPARE(failure.count(), 1);
        QCOMPARE(net.requests.size(), 2);
        QCOMPARE(net.requests.last().host(), QStringLiteral("api.github.com"));
    }
    void primaryCurrent() {
        Transport net;
        net.responses << Transport::primary();
        UpdateChecker checker(QStringLiteral("0.49.0"), net);
        const QSignalSpy current(&checker, &UpdateChecker::upToDate);
        checker.checkNow();
        QTRY_COMPARE(current.count(), 1);
        QCOMPARE(net.requests.size(), 1);
    }
    void mirrorAfterInvalidMetadata() {
        Transport net;
        net.responses << Transport::json(QStringLiteral("{}")) << Transport::mirror();
        UpdateChecker checker(QStringLiteral("0.48.0"), net);
        const QSignalSpy current(&checker, &UpdateChecker::upToDate);
        checker.checkNow();
        QTRY_COMPARE(current.count(), 1);
        QCOMPARE(net.requests.size(), 2);
    }
    void badSignatureStops() {
        Transport net;
        net.responses << Transport::primary() << Transport::json(QStringLiteral("corrupt"));
        UpdateChecker checker(QStringLiteral("0.47.0"), net);
        const QSignalSpy failure(&checker, &UpdateChecker::failed);
        checker.checkNow();
        QTRY_COMPARE(failure.count(), 1);
        QCOMPARE(net.requests.size(), 2);
        QVERIFY(!checker.hasStagedUpdate());
    }
    void olderMirrorIsNotAnUpgrade() {
        Transport net;
        net.responses << Transport::primary() << QUrl()
                      << Transport::json(QStringLiteral(R"({"tag_name":"v0.47.0"})"));
        UpdateChecker checker(QStringLiteral("0.46.0"), net);
        const QSignalSpy failure(&checker, &UpdateChecker::failed);
        checker.checkNow();
        QTRY_COMPARE(failure.count(), 1);
        QCOMPARE(net.requests.size(), 3);
        QVERIFY(!checker.hasStagedUpdate());
    }
    void mismatchedPackageVersion() {
        const auto fixture = qEnvironmentVariable("AAS_UPDATE_FIXTURE");
        if (fixture.isEmpty())
            QSKIP("Set AAS_UPDATE_FIXTURE to the signed 0.48.0 package");
        Transport net;
        const auto newer = Transport::primary().toString().replace(QStringLiteral("0.48.0"),
                                                                   QStringLiteral("0.49.0"));
        net.responses << QUrl(newer) << QUrl::fromLocalFile(fixture);
        UpdateChecker checker(QStringLiteral("0.47.0"), net);
        const QSignalSpy failure(&checker, &UpdateChecker::failed);
        checker.checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(failure.count(), 1, 20000);
        QCOMPARE(net.requests.size(), 2);
        QCOMPARE(failure.first().first().toString(),
                 QStringLiteral("Update package version mismatch"));
        QVERIFY(!checker.hasStagedUpdate());
    }
    void mirrorDownload() {
        Transport net;
        net.responses << Transport::primary() << QUrl() << Transport::mirror();
        const auto fixture = qEnvironmentVariable("AAS_UPDATE_FIXTURE");
        if (!fixture.isEmpty())
            net.responses << QUrl::fromLocalFile(fixture);
        UpdateChecker checker(QStringLiteral("0.47.0"), net);
        const QSignalSpy failure(&checker, &UpdateChecker::failed);
        const QSignalSpy ready(&checker, &UpdateChecker::readyToApply);
        checker.checkNow();
        QTRY_COMPARE_WITH_TIMEOUT(ready.count() + failure.count(), 1, 20000);
        QCOMPARE(net.requests.size(), 4);
        QCOMPARE(net.requests.last().host(), QStringLiteral("github.com"));
        QCOMPARE(checker.hasStagedUpdate(), !fixture.isEmpty());
    }
    void migration() {
#ifndef Q_OS_WIN
        QCoreApplication::setOrganizationName(QStringLiteral("ltr"));
        QCoreApplication::setApplicationName(QStringLiteral("AOUIEditor"));
        QSettings old;
        old.setValue(QStringLiteral("ui/language"), QStringLiteral("ru"));
        old.setValue(QStringLiteral("demo"), 10);
        old.sync();
        const QDir source(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        QVERIFY(source.mkpath(QStringLiteral("plugins/one")));
        QFile file(source.filePath(QStringLiteral("plugins/one/app.lua")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("return 1"), 8);
        file.close();
        QCoreApplication::setOrganizationName(QStringLiteral("Hersir"));
        QCoreApplication::setApplicationName(QStringLiteral("AllodsAddonStudio"));
        QSettings().setValue(QStringLiteral("demo"), 20);
        aoui::app::initializeProfile();
        QCOMPARE(QSettings().value(QStringLiteral("ui/language")).toString(), QStringLiteral("ru"));
        QCOMPARE(QSettings().value(QStringLiteral("demo")).toInt(), 20);
        QDir target(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        QVERIFY(target.remove(QStringLiteral("plugins/one/app.lua")));
        aoui::app::initializeProfile();
        QVERIFY(!target.exists(QStringLiteral("plugins/one/app.lua")));
        QVERIFY(file.exists());
#endif
    }
};
} // namespace

QTEST_GUILESS_MAIN(TestUpdate)
#include "test_update.moc"
