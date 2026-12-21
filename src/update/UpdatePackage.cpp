#include "update/UpdatePackage.h"

#include "update/UpdateKey.h"

#include <array>
#include <cstring>
#include <expected>
#include <memory>
#include <utility>

#include <QDataStream>
#include <QIODevice>
#include <QtEndian>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/types.h> // BIO / EVP_PKEY / EVP_MD_CTX are typedef'd here

namespace aoui::update {

namespace {

constexpr std::array<char, 4> kMagic = {'A', 'O', 'U', '1'};
constexpr int kMagicLen = 4;
constexpr int kSigLen = 64;  // Ed25519 signature
constexpr int kSizeLen = 8;  // uint64 uncompressed size
constexpr int kHeaderLen = kMagicLen + kSigLen + kSizeLen; // 76

// Pin the wire format so a package produced by one Qt version unpacks on another.
constexpr QDataStream::Version kStreamVersion = QDataStream::Qt_6_5;

using EvpPkey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using EvpMdCtx = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

// About the reinterpret_casts below: QByteArray exposes char*, while OpenSSL
// and qTo/FromLittleEndian take unsigned char* / uchar*. Aliasing between the
// char types is always well-defined, and every cast in this file is exactly
// that byte-view conversion at a C API boundary -- no object of another type
// is ever created or written through (см. docs/guideline-exceptions.md#14).
// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)

// Ed25519 verify: `sig` (64 bytes) over `msg` under the raw 32-byte public key.
bool ed25519Verify(const QByteArray& publicKeyRaw32, const QByteArray& sig, const QByteArray& msg) {
    if (publicKeyRaw32.size() != 32 || sig.size() != kSigLen)
        return false;
    const EvpPkey pkey(EVP_PKEY_new_raw_public_key(
                           EVP_PKEY_ED25519, nullptr,
                           reinterpret_cast<const unsigned char*>(publicKeyRaw32.constData()), 32),
                       &EVP_PKEY_free);
    if (!pkey)
        return false;
    const EvpMdCtx ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!ctx)
        return false;
    // Ed25519 is one-shot and prehash-free: md = nullptr, use EVP_DigestVerify.
    if (EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) != 1)
        return false;
    return EVP_DigestVerify(ctx.get(), reinterpret_cast<const unsigned char*>(sig.constData()),
                            kSigLen, reinterpret_cast<const unsigned char*>(msg.constData()),
                            static_cast<size_t>(msg.size())) == 1;
}

// Ed25519 sign `msg` with a PEM-encoded private key. Returns the 64-byte signature.
std::expected<QByteArray, QString> ed25519Sign(const QByteArray& privateKeyPem,
                                               const QByteArray& msg) {
    const std::unique_ptr<BIO, decltype(&BIO_free)> bio(
        BIO_new_mem_buf(privateKeyPem.constData(), static_cast<int>(privateKeyPem.size())),
        &BIO_free);
    if (!bio)
        return std::unexpected(QStringLiteral("failed to read private key"));
    const EvpPkey pkey(PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr),
                       &EVP_PKEY_free);
    if (!pkey)
        return std::unexpected(QStringLiteral("invalid Ed25519 private key PEM"));

    const EvpMdCtx ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) != 1)
        return std::unexpected(QStringLiteral("DigestSignInit failed"));

    size_t sigLen = 0;
    if (EVP_DigestSign(ctx.get(), nullptr, &sigLen,
                       reinterpret_cast<const unsigned char*>(msg.constData()),
                       static_cast<size_t>(msg.size())) != 1)
        return std::unexpected(QStringLiteral("DigestSign(size) failed"));
    QByteArray sig(static_cast<qsizetype>(sigLen), Qt::Uninitialized);
    if (EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char*>(sig.data()), &sigLen,
                       reinterpret_cast<const unsigned char*>(msg.constData()),
                       static_cast<size_t>(msg.size())) != 1)
        return std::unexpected(QStringLiteral("DigestSign failed"));
    sig.resize(static_cast<qsizetype>(sigLen));
    return sig;
}

QByteArray serializePayload(const UpdateContents& c) {
    QByteArray payload;
    QDataStream s(&payload, QIODevice::WriteOnly);
    s.setVersion(kStreamVersion);
    s << UpdatePackage::kFormatVersion;
    s << c.appVersion;
    s << static_cast<quint32>(c.files.size());
    for (const auto& f : c.files)
        s << f.path << f.data;
    return payload;
}

std::expected<UpdateContents, QString> parsePayload(const QByteArray& payload) {
    QDataStream s(payload);
    s.setVersion(kStreamVersion);
    quint32 fmt = 0;
    s >> fmt;
    if (fmt != UpdatePackage::kFormatVersion)
        return std::unexpected(
            QStringLiteral("unsupported package format version %1").arg(fmt));
    UpdateContents c;
    quint32 count = 0;
    s >> c.appVersion >> count;
    for (quint32 i = 0; i < count; ++i) {
        UpdateFile f;
        s >> f.path >> f.data;
        if (s.status() != QDataStream::Ok)
            return std::unexpected(QStringLiteral("truncated package payload"));
        c.files.push_back(std::move(f));
    }
    if (s.status() != QDataStream::Ok)
        return std::unexpected(QStringLiteral("truncated package payload"));
    return c;
}

} // namespace

std::expected<QByteArray, QString> UpdatePackage::pack(const UpdateContents& contents,
                                                       const QByteArray& privateKeyPem) {
    const QByteArray payload = serializePayload(contents);
    const QByteArray compressed = qCompress(payload, 9);

    QByteArray sizeField(kSizeLen, Qt::Uninitialized);
    qToLittleEndian<quint64>(static_cast<quint64>(payload.size()),
                             reinterpret_cast<uchar*>(sizeField.data()));

    // The signed message is exactly the bytes after the signature: the size field
    // then the compressed payload.
    QByteArray signed_ = sizeField;
    signed_.append(compressed);

    const auto sig = ed25519Sign(privateKeyPem, signed_);
    if (!sig)
        return std::unexpected(sig.error());

    QByteArray pkg;
    pkg.reserve(kHeaderLen + compressed.size());
    pkg.append(kMagic.data(), kMagicLen);
    pkg.append(*sig);
    pkg.append(signed_);
    return pkg;
}

std::expected<UpdatePackage::KeyPair, QString> UpdatePackage::generateKeypair() {
    const EvpPkey pkey(EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519"), &EVP_PKEY_free);
    if (!pkey)
        return std::unexpected(QStringLiteral("Ed25519 keygen failed"));

    const std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()), &BIO_free);
    if (!bio ||
        PEM_write_bio_PrivateKey(bio.get(), pkey.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1)
        return std::unexpected(QStringLiteral("failed to serialise private key"));
    char* data = nullptr;
    const long len = BIO_get_mem_data(bio.get(), &data);

    KeyPair kp;
    kp.priv = QByteArray(data, static_cast<qsizetype>(len));
    size_t rawLen = 32;
    kp.pub.resize(32);
    if (EVP_PKEY_get_raw_public_key(pkey.get(), reinterpret_cast<unsigned char*>(kp.pub.data()),
                                    &rawLen) != 1 ||
        rawLen != 32)
        return std::unexpected(QStringLiteral("failed to extract raw public key"));
    return kp;
}

std::expected<UpdateContents, QString> UpdatePackage::verifyAndUnpack(const QByteArray& package) {
    return verifyAndUnpack(package,
                           QByteArray(reinterpret_cast<const char*>(kUpdatePublicKey.data()), 32));
}

std::expected<UpdateContents, QString>
UpdatePackage::verifyAndUnpack(const QByteArray& package, const QByteArray& publicKeyRaw32) {
    if (package.size() < kHeaderLen)
        return std::unexpected(QStringLiteral("package too small"));
    if (std::memcmp(package.constData(), kMagic.data(), kMagicLen) != 0)
        return std::unexpected(QStringLiteral("bad package magic"));

    const QByteArray sig = package.mid(kMagicLen, kSigLen);
    const QByteArray signed_ = package.mid(kHeaderLen - kSizeLen); // size field + compressed

    // Verify the signature over the still-compressed bytes BEFORE touching them.
    if (!ed25519Verify(publicKeyRaw32, sig, signed_))
        return std::unexpected(QStringLiteral("update package signature verification failed"));

    // The size field IS the first eight bytes of the signed region, so read it
    // from there rather than re-deriving the same offset on the raw pointer.
    const auto origSize =
        qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(signed_.constData()));
    // Compare unsigned: qint64(origSize) would wrap for origSize >= 2^63.
    if (origSize == 0 || origSize > static_cast<quint64>(kMaxUncompressed))
        return std::unexpected(QStringLiteral("implausible payload size"));

    const QByteArray compressed = package.mid(kHeaderLen);
    const QByteArray payload = qUncompress(compressed);
    if (payload.isEmpty() || std::cmp_not_equal(payload.size(), origSize))
        return std::unexpected(QStringLiteral("package decompression failed"));

    return parsePayload(payload);
}
// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)

} // namespace aoui::update
