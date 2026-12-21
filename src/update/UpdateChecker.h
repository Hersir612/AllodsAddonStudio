#pragma once

#include <cstdint>
#include <expected>

#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

namespace aoui::update {

// In-app auto-updater (the client half). Polls the primary release service and falls back to
// GitHub. Compares the tag to the running version, and on a newer release downloads the `.aouiupd`
// asset, verifies its Ed25519 signature, and stages the new files. Nothing is applied
// automatically: when an update is staged, `readyToApply` fires and the UI offers a "Restart to
// update" action, which hands off to the platform applier (a standalone helper on Windows).
class UpdateChecker : public QObject {
    Q_OBJECT
public:
    explicit UpdateChecker(QString currentVersion, QObject* parent = nullptr);
    // A caller-supplied transport must outlive the checker.
    UpdateChecker(QString currentVersion, QNetworkAccessManager& transport,
                  QObject* parent = nullptr);
    ~UpdateChecker() override;

    // A QObject has identity (parent, connections, object name); copying or
    // moving one is never what the caller means. Spelled out so the
    // rule-of-five reads off this class instead of QObject's base.
    UpdateChecker(const UpdateChecker&) = delete ("a QObject has identity");
    UpdateChecker& operator=(const UpdateChecker&) = delete ("a QObject has identity");
    UpdateChecker(UpdateChecker&&) = delete ("a QObject has identity");
    UpdateChecker& operator=(UpdateChecker&&) = delete ("a QObject has identity");

    // Who triggered a check: a background auto-check stays quiet; a
    // user-initiated one reports its outcome in the UI.
    enum class CheckOrigin : std::uint8_t { Auto, User };
    Q_ENUM(CheckOrigin)

    // Start the randomized 8–16 h background cadence (respects the saved
    // updates/autoUpdate preference and updates/lastCheck).
    void startAuto();
    // Run a check now (used by the Help ▸ Check for updates… action).
    void checkNow(CheckOrigin origin = CheckOrigin::Auto);

    // A staged-and-verified update is waiting (marker version > current).
    [[nodiscard]] bool hasStagedUpdate() const;
    [[nodiscard]] QString stagedVersion() const;
    // Hand the staged update to the platform applier and quit. False with
    // nothing staged; otherwise a refusal (any non-Windows platform included)
    // also emits `failed`.
    [[nodiscard]] bool applyStagedUpdate();

    // Compare dotted versions by numeric segments: >0 if a>b, <0 if a<b, 0 equal.
    [[nodiscard]] static int compareVersions(const QString& a, const QString& b);

signals:
    void updateAvailable(const QString& version); // newer release found, downloading
    void upToDate(CheckOrigin origin);            // no newer release
    void readyToApply(const QString& version);    // staged, restart to apply
    void failed(const QString& error, CheckOrigin origin);
    void progress(qint64 received, qint64 total);

private:
    enum class Feed : std::uint8_t { Primary, Mirror };
    void requestLatest(CheckOrigin origin);
    void retryOrFail(const QString& message, CheckOrigin origin);
    Feed m_feed = Feed::Primary;
    QString m_requested;
    void onLatestReply(QNetworkReply* reply, CheckOrigin origin);
    void download(const QString& url, const QString& version, CheckOrigin origin);
    void onDownloadFinished(QNetworkReply* reply, const QString& version, CheckOrigin origin);
    [[nodiscard]] std::expected<void, QString> stage(const struct UpdateContents& contents);
    [[nodiscard]] QString stagingRoot() const;

    QString m_current;
    QNetworkAccessManager* m_net;
    bool m_busy = false;
};

} // namespace aoui::update
