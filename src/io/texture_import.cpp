#include "io/texture_import.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>
#include <zconf.h>

#include <zlib.h>

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>

#include "base/contracts.h"
#include "base/fs_util.h"
#include "io/psd.h"
#include "io/texture_loader.h"
#include "io/texture_source.h"
#include "io/dxt_encode.h"

namespace aoui::io {

namespace texdetail {
namespace {

// One mip-halving step: the downsampled pixels and their dimensions.
struct HalvedRGBA {
    std::vector<std::uint32_t> px;
    int w = 0, h = 0;
};

// Box-downsample an RGBA buffer to half size (min 1 per axis), averaging in
// premultiplied alpha so transparent texels don't bleed colour into the mip.
[[nodiscard]] HalvedRGBA halveRGBA(std::span<const std::uint32_t> src, int w, int h)
    AOUI_PRE(w > 0 && h > 0)
        AOUI_PRE(src.size() == static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {
    const int nw = std::max(1, w / 2);
    const int nh = std::max(1, h / 2);
    const auto srcStride = static_cast<std::size_t>(w);
    const auto dstStride = static_cast<std::size_t>(nw);
    std::vector<std::uint32_t> dst(dstStride * static_cast<std::size_t>(nh));
    const std::span<std::uint32_t> out{dst};
    for (int y = 0; y < nh; ++y) {
        // Both buffers are walked one row at a time, so a texel index is only
        // ever taken inside the row it belongs to.
        auto texel = out.subspan(static_cast<std::size_t>(y) * dstStride, dstStride).begin();
        for (int x = 0; x < nw; ++x) {
            unsigned ra = 0, ga = 0, ba = 0, aa = 0;
            for (int dy = 0; dy < 2; ++dy) {
                const auto sy = static_cast<std::size_t>(std::min(y * 2 + dy, h - 1));
                const auto srcRow = src.subspan(sy * srcStride, srcStride);
                for (int dx = 0; dx < 2; ++dx) {
                    const auto sx = static_cast<std::size_t>(std::min(x * 2 + dx, w - 1));
                    const std::uint32_t p = srcRow.subspan(sx, 1).front();
                    const unsigned a = (p >> 24u) & 0xffu;
                    ra += ((p >> 16u) & 0xffu) * a;
                    ga += ((p >> 8u) & 0xffu) * a;
                    ba += (p & 0xffu) * a;
                    aa += a;
                }
            }
            const unsigned a = aa / 4;
            const unsigned r = aa != 0 ? ra / aa : 0, g = aa != 0 ? ga / aa : 0,
                           b = aa != 0 ? ba / aa : 0;
            *texel++ = (a << 24u) | (r << 16u) | (g << 8u) | b;
        }
    }
    return {.px = std::move(dst), .w = nw, .h = nh};
}

[[nodiscard]] constexpr int nextPow2(int n) {
    int p = 4; // DXT needs a multiple of 4; 4 is the smallest sensible storage
    while (p < n)
        p *= 2;
    return p;
}

// Load an image to ARGB32. Qt handles JPEG/PNG; PSD goes through our reader.
QImage loadImage(const QString& path, QString& error) {
    if (path.endsWith(QLatin1String(".psd"), Qt::CaseInsensitive)) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            error = QStringLiteral("cannot open %1").arg(path);
            return {};
        }
        const auto psd = readPsd(f.readAll());
        if (!psd) {
            error = psd.error();
            return {};
        }
        return *psd;
    }
    QImageReader r(path);
    const QImage img = r.read();
    if (img.isNull())
        error = r.errorString();
    return img;
}

} // namespace
} // namespace texdetail

QString uiTextureXml(const UITextureDesc& d) {
    return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<UITexture>\n"
                          "\t<mipSW>-1</mipSW>\n\t<mipsNumber>%10</mipsNumber>\n"
                          "\t<generateMipChain>false</generateMipChain>\n"
                          "\t<type>%1</type>\n\t<width>%2</width>\n\t<height>%3</height>\n"
                          "\t<realWidth>%4</realWidth>\n\t<realHeight>%5</realHeight>\n"
                          "\t<disableLODControl>false</disableLODControl>\n"
                          "\t<alphaTex>%6</alphaTex>\n\t<binaryFileSize>%7</binaryFileSize>\n"
                          "\t<binaryFile href=\"%8\" />\n"
                          "\t<binaryFileSize2>0</binaryFileSize2>\n\t<binaryFile2 href=\"\" />\n"
                          "\t<sourceFile href=\"%9\" />\n\t<sourceFileCRC>-1</sourceFileCRC>\n"
                          "\t<wrap>false</wrap>\n\t<atlasPart>false</atlasPart>\n"
                          "\t<isRealTimeLoading>false</isRealTimeLoading>\n\t<pool>UNDEFINED</pool>\n"
                          "</UITexture>\n")
        .arg(d.type)
        .arg(d.storW)
        .arg(d.storH)
        .arg(d.realW)
        .arg(d.realH)
        // alphaTex: DXT1 carries at most a 1-bit punch-through, DXT3 and DXT5
        // carry a real alpha channel. The importer only ever emits DXT1/DXT5,
        // so this matches what it wrote before; DXT3 only reaches here from a
        // pak texture whose format was chosen by hand.
        .arg(d.type == QLatin1String("DXT1") ? QStringLiteral("false") : QStringLiteral("true"))
        .arg(d.binarySize)
        .arg(d.binaryName, d.sourceName)
        .arg(d.mips);
}

QString uiSingleTextureXml(const QString& textureXdbName, const QString& sourceName) {
    return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<UISingleTexture>\n"
                          "\t<singleTexture href=\"%1#xpointer(/UITexture)\" />\n"
                          "\t<permanentCache>0</permanentCache>\n"
                          "\t<sourceFile href=\"%2\" />\n"
                          "\t<sourceFileCRC>-1</sourceFileCRC>\n"
                          "</UISingleTexture>\n")
        .arg(textureXdbName, sourceName);
}

TextureImportResult importImageAsTexture(const QString& imagePath, const QString& outXdbPath,
                                         const QString& forceType, Mipmaps mipmaps) {
    TextureImportResult res;
    QString err;
    const QImage loaded = texdetail::loadImage(imagePath, err);
    if (loaded.isNull()) {
        res.error = err.isEmpty() ? QStringLiteral("cannot read image") : err;
        return res;
    }
    const bool alphaFormat = loaded.hasAlphaChannel();
    const QImage src = loaded.convertToFormat(QImage::Format_ARGB32);
    res.realW = src.width();
    res.realH = src.height();
    res.storW = texdetail::nextPow2(res.realW);
    res.storH = texdetail::nextPow2(res.realH);
    // The power-of-two storage must stay within the Direct3D 11 limit, else the
    // texture won't load in-game / in the editor's D3D backend.
    if (res.storW > kMaxTextureDim || res.storH > kMaxTextureDim) {
        res.error = QStringLiteral("image too large: %1x%2 needs %3x%4 storage, over the "
                                   "%5 texture limit")
                        .arg(res.realW)
                        .arg(res.realH)
                        .arg(res.storW)
                        .arg(res.storH)
                        .arg(kMaxTextureDim);
        return res;
    }

    // DXT5 when the image actually uses alpha (any pixel < 255), else DXT1 --
    // unless the caller forced a type.
    bool hasAlpha = false;
    if (alphaFormat)
        for (int y = 0; y < res.realH && !hasAlpha; ++y) {
            // A scan line as the span of the pixels that are really in it; the
            // uchar -> QRgb view is the form Qt documents (реестр #14).
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
            const std::span<const QRgb> line{reinterpret_cast<const QRgb*>(src.constScanLine(y)),
                                             static_cast<std::size_t>(res.realW)};
            hasAlpha = std::ranges::any_of(line, [](QRgb px) { return qAlpha(px) < 255; });
        }
    res.type = forceType.isEmpty() ? (hasAlpha ? QStringLiteral("DXT5") : QStringLiteral("DXT1"))
                                   : forceType.toUpper();

    // Build the power-of-two RGBA buffer with edge-clamped padding.
    const auto stride = static_cast<std::size_t>(res.storW);
    std::vector<std::uint32_t> rgba(stride * static_cast<std::size_t>(res.storH));
    const std::span<std::uint32_t> padded{rgba};
    for (int y = 0; y < res.storH; ++y) {
        const int sy = std::min(y, res.realH - 1);
        // The same documented uchar -> QRgb scan-line view (реестр #14).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        const std::span<const QRgb> line{reinterpret_cast<const QRgb*>(src.constScanLine(sy)),
                                         static_cast<std::size_t>(res.realW)};
        auto texel = padded.subspan(static_cast<std::size_t>(y) * stride, stride).begin();
        for (int x = 0; x < res.storW; ++x)
            *texel++ = line.subspan(static_cast<std::size_t>(std::min(x, res.realW - 1)), 1).front();
    }

    const bool isDxt5 = res.type == QLatin1String("DXT5");
    if (!isDxt5 && res.type != QLatin1String("DXT1")) {
        res.error = QStringLiteral("unsupported type %1 (use DXT1 or DXT5)").arg(res.type);
        return res;
    }
    const auto compress = [&](const std::vector<std::uint32_t>& buf, int w, int h) {
        return isDxt5 ? io::dxt::compressDXT5(buf, w, h)
                      : io::dxt::compressDXT1(buf, w, h);
    };

    // Compress level 0, then (optionally) the halved mip levels down to 1x1,
    // concatenated largest-first -- the standard DDS mip layout.
    std::vector<std::uint8_t> dxt = compress(rgba, res.storW, res.storH);
    res.mips = 1;
    if (mipmaps == Mipmaps::Generate) {
        std::vector<std::uint32_t> cur = rgba;
        int lw = res.storW, lh = res.storH;
        while (lw > 1 || lh > 1) {
            texdetail::HalvedRGBA halved = texdetail::halveRGBA(cur, lw, lh);
            cur = std::move(halved.px);
            lw = halved.w;
            lh = halved.h;
            const std::vector<std::uint8_t> level = compress(cur, lw, lh);
            dxt.insert(dxt.end(), level.begin(), level.end());
            ++res.mips;
        }
    }

    // The uncompressed payload: 8-byte header [uint32 0][uint32 dataSize] + blocks.
    const auto sz = static_cast<quint32>(dxt.size());
    const std::array<char, 8> header{0,
                                     0,
                                     0,
                                     0,
                                     static_cast<char>(sz & 0xffu),
                                     static_cast<char>((sz >> 8u) & 0xffu),
                                     static_cast<char>((sz >> 16u) & 0xffu),
                                     static_cast<char>((sz >> 24u) & 0xffu)};
    QByteArray payload(header.data(), static_cast<qsizetype>(header.size()));
    // uint8_t -> char, the sanctioned byte-type aliasing (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    payload.append(reinterpret_cast<const char*>(dxt.data()), static_cast<qsizetype>(dxt.size()));

    // zlib-compress to the game's .bin container (a standard 78 9C stream).
    uLongf clen = compressBound(static_cast<uLong>(payload.size()));
    QByteArray bin(static_cast<qsizetype>(clen), Qt::Uninitialized);
    // char <-> Bytef on the zlib boundary (реестр #14).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    if (compress2(reinterpret_cast<Bytef*>(bin.data()), &clen,
                  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                  reinterpret_cast<const Bytef*>(payload.constData()),
                  static_cast<uLong>(payload.size()), Z_BEST_COMPRESSION) != Z_OK) {
        res.error = QStringLiteral("zlib compression failed");
        return res;
    }
    bin.resize(static_cast<qsizetype>(clen));

    // Paths: <base>.(UITexture).bin next to the <base>.(UITexture).xdb.
    QString base = QFileInfo(outXdbPath).fileName();
    if (base.endsWith(QLatin1String(".xdb"), Qt::CaseInsensitive))
        base.chop(4); // strip only the extension -> "<name>.(UITexture)"
    const QString binName = base + QStringLiteral(".bin");
    const QString binPath = QFileInfo(outXdbPath).absolutePath() + QLatin1Char('/') + binName;

    QFile bf(binPath);
    if (!bf.open(QIODevice::WriteOnly) || bf.write(bin) != bin.size()) {
        res.error = QStringLiteral("cannot write %1").arg(binPath);
        return res;
    }

    // The descriptor -- the full field set real textures carry, so the game loads it.
    const QString srcName = QFileInfo(imagePath).fileName();
    const QString xml = uiTextureXml(UITextureDesc{.type = res.type,
                                                   .storW = res.storW,
                                                   .storH = res.storH,
                                                   .realW = res.realW,
                                                   .realH = res.realH,
                                                   .mips = res.mips,
                                                   .binarySize = bin.size(),
                                                   .binaryName = binName,
                                                   .sourceName = srcName});

    const QByteArray xmlBytes = xml.toUtf8();
    QFile xf(outXdbPath);
    if (!xf.open(QIODevice::WriteOnly) || xf.write(xmlBytes) != xmlBytes.size()) {
        res.error = QStringLiteral("cannot write %1").arg(outXdbPath);
        return res;
    }

    res.ok = true;
    res.xdbPath = outXdbPath;
    res.binPath = binPath;
    // Remember the source, so Tools ▸ Reimport Changed Textures can refresh
    // this texture when the image changes (forceType/mips reused as given).
    writeTextureSource(outXdbPath, imagePath, forceType, mipmaps);
    return res;
}

namespace texdetail {
namespace {

[[nodiscard]] bool writeUtf8(const QString& path, const QString& text, QString& err) {
    return ::aoui::io::writeText(path, text, err);
}

// "<name>.(UITexture).xdb" -> "<name>" (tolerates a bare "<name>.xdb").
QString chainStem(const QString& xdbPath) {
    QString stem = QFileInfo(xdbPath).fileName();
    if (stem.endsWith(QLatin1String(".xdb"), Qt::CaseInsensitive))
        stem.chop(4);
    if (stem.endsWith(QLatin1String(".(UITexture)"), Qt::CaseInsensitive))
        stem.chop(QStringLiteral(".(UITexture)").size());
    return stem;
}

} // namespace
} // namespace texdetail

TextureChainResult importImageAsTextureChain(const QString& imagePath, const QString& outXdbPath,
                                             TextureLayerKind layer, const QString& forceType,
                                             Mipmaps mipmaps) {
    TextureChainResult res;
    res.texture = importImageAsTexture(imagePath, outXdbPath, forceType, mipmaps);
    if (!res.texture.ok)
        return res;

    const QString dir = QFileInfo(outXdbPath).absolutePath();
    const QString stem = texdetail::chainStem(outXdbPath);
    const QString texName = QFileInfo(res.texture.xdbPath).fileName();

    // UISingleTexture: the item wrapper layers reference (game files carry the
    // explicit #xpointer suffix on the inner UITexture href).
    const QString singleName = stem + QStringLiteral(".(UISingleTexture).xdb");
    res.singleXdbPath = dir + QLatin1Char('/') + singleName;
    const QString singleXml = uiSingleTextureXml(texName, QFileInfo(imagePath).fileName());
    if (!texdetail::writeUtf8(res.singleXdbPath, singleXml, res.texture.error)) {
        res.texture.ok = false;
        return res;
    }

    if (layer == TextureLayerKind::None)
        return res;

    res.layerXdbPath = dir + QLatin1Char('/') + stem + textureLayerSuffix(layer);
    if (!texdetail::writeUtf8(res.layerXdbPath,
                              textureLayerXml(layer, singleName, res.texture.realW,
                                              res.texture.realH),
                              res.texture.error))
        res.texture.ok = false;
    return res;
}

QString textureLayerSuffix(TextureLayerKind layer) {
    return layer == TextureLayerKind::Tiled
               ? QStringLiteral(".(WidgetLayerTiledTexture).xdb")
               : QStringLiteral(".(WidgetLayerSimpleTexture).xdb");
}

QString textureLayerXml(TextureLayerKind layer, const QString& singleXdbName, int width,
                        int height) {
    if (layer != TextureLayerKind::Tiled) {
        return QStringLiteral(
                   "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<WidgetLayerSimpleTexture>\n"
                   "\t<Color>0xffffffff</Color>\n"
                   "\t<Grayed>false</Grayed>\n"
                   "\t<BlendEffect>BLEND_EFFECT_ALPHABLND</BlendEffect>\n"
                   "\t<flatPlacement>false</flatPlacement>\n"
                   "\t<lazyLoad>false</lazyLoad>\n"
                   "\t<Scaling>true</Scaling>\n"
                   "\t<textureItem href=\"%1\" />\n"
                   "</WidgetLayerSimpleTexture>\n")
            .arg(singleXdbName);
    }
    // Tiled: a neutral full-stretch Layout (the whole image is the middle
    // slice); the user dials in the nine-slice borders afterwards.
    return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                          "<WidgetLayerTiledTexture>\n"
                          "\t<Color>0xffffffff</Color>\n"
                          "\t<Grayed>false</Grayed>\n"
                          "\t<BlendEffect>BLEND_EFFECT_ALPHABLND</BlendEffect>\n"
                          "\t<flatPlacement>false</flatPlacement>\n"
                          "\t<lazyLoad>false</lazyLoad>\n"
                          "\t<textureItem href=\"%1\" />\n"
                          "\t<Layout>\n"
                          "\t\t<LeftX>0</LeftX>\n"
                          "\t\t<MiddleX>%2</MiddleX>\n"
                          "\t\t<RightX>0</RightX>\n"
                          "\t\t<TopY>0</TopY>\n"
                          "\t\t<MiddleY>%3</MiddleY>\n"
                          "\t\t<BottomY>0</BottomY>\n"
                          "\t</Layout>\n"
                          "</WidgetLayerTiledTexture>\n")
        .arg(singleXdbName)
        .arg(width)
        .arg(height);
}

} // namespace aoui::io
