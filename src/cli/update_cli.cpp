#include "cli/modes.h"

// почему NOLINT: `stdout` -- макрос; хостовая карта заголовков clang относит
// его к <stdio.h> и зовёт <cstdio> лишним, а на mingw-полосе без <cstdio> имя
// ничьё (см. docs/guideline-exceptions.md#9).
#include <cstdio> // NOLINT(misc-include-cleaner)
#include <expected>
#include <utility>


#include <QByteArray>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTextStream>

#include "update/UpdatePackage.h"

namespace aoui::cli {

// ---- update-package CLI (headless; for the release scripts) ----------------

// `--gen-update-key <priv.pem> [snippet.txt]`: generate an Ed25519 keypair,
// write the secret PEM, and print the C array to paste into UpdateKey.h.
int genUpdateKey(const QString& privPath, const QString& snippetPath) {
    QTextStream out(stdout);
    if (privPath.isEmpty()) {
        out << "usage: --gen-update-key <private-key.pem> [pubkey-snippet.txt]\n";
        return 2;
    }
    const auto keys = aoui::update::UpdatePackage::generateKeypair();
    if (!keys) {
        out << "keygen failed: " << keys.error() << "\n";
        return 1;
    }
    const QByteArray& privPem = keys->priv;
    const QByteArray& pubRaw = keys->pub;
    QFile pf(privPath);
    if (!pf.open(QIODevice::WriteOnly)) {
        out << "cannot write private key to " << privPath << "\n";
        return 1;
    }
    // Owner-only BEFORE the secret hits the disk (no world-readable window).
    pf.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (pf.write(privPem) != privPem.size()) {
        out << "cannot write private key to " << privPath << "\n";
        return 1;
    }
    pf.close();

    QString snippet =
        QStringLiteral("inline constexpr std::array<unsigned char, 32> kUpdatePublicKey = {\n");
    for (int i = 0; i < pubRaw.size(); ++i) {
        if (i % 8 == 0)
            snippet += QStringLiteral("    ");
        snippet +=
            QStringLiteral("0x%1,").arg(static_cast<quint8>(pubRaw.at(i)), 2, 16,
                                        QLatin1Char('0'));
        snippet += (i % 8 == 7) ? QStringLiteral("\n") : QStringLiteral(" ");
    }
    snippet += QStringLiteral("};\n");
    out << "Private key written to " << privPath << " (keep it secret!)\n"
        << "Embed in src/update/UpdateKey.h:\n\n" << snippet;
    if (!snippetPath.isEmpty())
        if (QFile sf(snippetPath); sf.open(QIODevice::WriteOnly))
            sf.write(snippet.toUtf8());
    return 0;
}

// `--make-update <version> <bundleDir> <out.aouiupd> <priv.pem>`: pack every file
// under bundleDir into a signed update package.
int makeUpdate(const QString& version, const QString& bundleDir, const QString& outPath,
               const QString& privPath) {
    QTextStream out(stdout);
    if (version.isEmpty() || bundleDir.isEmpty() || outPath.isEmpty() || privPath.isEmpty()) {
        out << "usage: --make-update <version> <bundleDir> <out.aouiupd> <private-key.pem>\n";
        return 2;
    }
    QFile kf(privPath);
    if (!kf.open(QIODevice::ReadOnly)) {
        out << "cannot read private key: " << privPath << "\n";
        return 1;
    }
    const QByteArray privPem = kf.readAll();
    const QDir root(QDir(bundleDir).absolutePath());
    if (!root.exists()) {
        out << "bundle dir does not exist: " << bundleDir << "\n";
        return 1;
    }
    aoui::update::UpdateContents contents;
    contents.appVersion = version;
    QDirIterator it(root.absolutePath(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString abs = QFileInfo(it.next()).absoluteFilePath();
        QFile f(abs);
        if (!f.open(QIODevice::ReadOnly)) {
            out << "cannot read " << abs << "\n";
            return 1;
        }
        aoui::update::UpdateFile uf;
        uf.path = root.relativeFilePath(abs); // forward slashes everywhere
        uf.data = f.readAll();
        contents.files.push_back(std::move(uf));
    }
    if (contents.files.isEmpty()) {
        out << "bundle dir is empty\n";
        return 1;
    }
    const auto pkg = aoui::update::UpdatePackage::pack(contents, privPem);
    if (!pkg) {
        out << "pack failed: " << pkg.error() << "\n";
        return 1;
    }
    QFile of(outPath);
    if (!of.open(QIODevice::WriteOnly) || of.write(*pkg) != pkg->size()) {
        out << "cannot write package: " << outPath << "\n";
        return 1;
    }
    out << "Wrote " << outPath << "  (" << contents.files.size() << " files, " << pkg->size()
        << " bytes, signed)\n";
    return 0;
}

// `--verify-update <pkg.aouiupd>`: verify against the embedded public key and list
// the contents (CI guard against a signing/embedded-key mismatch).
int verifyUpdate(const QString& pkgPath) {
    QTextStream out(stdout);
    QFile f(pkgPath);
    if (!f.open(QIODevice::ReadOnly)) {
        out << "cannot read package: " << pkgPath << "\n";
        return 1;
    }
    const auto c = aoui::update::UpdatePackage::verifyAndUnpack(f.readAll());
    if (!c) {
        out << "INVALID: " << c.error() << "\n";
        return 1;
    }
    out << "OK — signature valid (embedded key). version " << c->appVersion << ", "
        << c->files.size() << " files:\n";
    for (const auto& uf : c->files)
        out << "  " << uf.path << "  (" << uf.data.size() << " B)\n";
    return 0;
}

} // namespace aoui::cli
