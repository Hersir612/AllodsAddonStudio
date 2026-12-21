#pragma once

#include <expected>

#include <QByteArray>
#include <QList>
#include <QString>

// Signed, compressed self-update package (the `.aouiupd` format) -- adapted from
// the Allods Addon Manager's `.aamupd` (itself a modernised Telegram-Desktop blob),
// using Ed25519 over OpenSSL.
//
// On-disk byte layout:
//   [0   .. 4)   magic "AOU1"
//   [4   .. 68)  Ed25519 signature (64 bytes) over everything from offset 68 to EOF
//   [68  .. 76)  uint64 LE  uncompressed payload size (decompression-bomb guard)
//   [76  .. EOF) qCompress(payload)            (zlib)
//
// The payload (a QDataStream pinned to Qt_6_5) is:
//   quint32 formatVersion (=1)
//   QString appVersion
//   quint32 fileCount
//   { QString relativePath; QByteArray data } * fileCount
//
// The signature covers the *compressed* bytes (+ the size field), so a package is
// verified BEFORE a single byte is decompressed or written to disk.
namespace aoui::update {

// One file inside an update package: a forward-slash relative path plus its bytes.
struct UpdateFile {
    QString path;
    QByteArray data;
};

// The decoded, signature-verified contents of an update package.
struct UpdateContents {
    QString appVersion;      // the version this package upgrades the app to
    QList<UpdateFile> files; // every file of the new install bundle
};

class UpdatePackage {
public:
    static constexpr quint32 kFormatVersion = 1;
    static constexpr qint64 kMaxUncompressed = 512LL * 1024 * 1024; // 512 MiB guard

    // Signer side (`--make-update`): serialise + compress + sign with the Ed25519
    // private key (PEM). Returns the full package bytes or an error message.
    [[nodiscard]] static std::expected<QByteArray, QString> pack(const UpdateContents& contents,
                                                                 const QByteArray& privateKeyPem);

    // App side: verify against the embedded public key, then decompress + parse.
    [[nodiscard]] static std::expected<UpdateContents, QString>
    verifyAndUnpack(const QByteArray& package);

    // Verify against an explicit raw 32-byte public key (tests / --verify-update).
    [[nodiscard]] static std::expected<UpdateContents, QString>
    verifyAndUnpack(const QByteArray& package, const QByteArray& publicKeyRaw32);

    // A freshly generated Ed25519 keypair: the PEM private key (keep secret) and
    // the raw 32-byte public key (to embed in UpdateKey.h).
    struct KeyPair {
        QByteArray priv; // PEM
        QByteArray pub;  // raw 32 bytes
    };

    // Generate a fresh Ed25519 keypair. Used by `--gen-update-key`.
    [[nodiscard]] static std::expected<KeyPair, QString> generateKeypair();
};

} // namespace aoui::update
