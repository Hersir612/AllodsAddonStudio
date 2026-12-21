#pragma once

// The command palette's scope over the client's .pak archives ("p icon").
//
// A filter of its own rather than a provider, because the base LocatorFilter
// asks its provider for EVERY candidate and matches them itself (locator.h):
// the index holds a third of a million entries, and handing that list over on
// every keystroke would be the palette reading the whole client to answer four
// letters. PakIndex::search already ranks -- a hit in the file name above a hit
// in a folder -- so this scope matches where the data is.
//
// Header-only and free of the window, so the suite can drive it over an index
// built from a couple of synthetic archives.

#include <cstddef>
#include <functional>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QCoreApplication>
#include <QString>

#include "app/locator.h"
#include "io/pak_index.h"

namespace aoui::app {

class PakLocatorFilter final : public LocatorFilter {
    // Not a QObject (nothing here has signals), but it does speak to a person:
    // the same idiom the undo commands use.
    Q_DECLARE_TR_FUNCTIONS(aoui::app::PakLocatorFilter)

public:
    // `index` answers with the shared index ONLY if it is already built --
    // never with one it had to build (see existingPakIndex). `reveal` opens the
    // browser on a virtual path; `offer` is what "build it, then" does.
    using Index = std::function<std::shared_ptr<const io::PakIndex>()>;
    using Reveal = std::function<void(const QString& virtualPath)>;
    using Offer = std::function<void()>;

    PakLocatorFilter(QString name, Index index, Reveal reveal, Offer offer)
        : LocatorFilter(QStringLiteral("p"), std::move(name), DefaultScope::OptIn, {}),
          m_index(std::move(index)), m_reveal(std::move(reveal)), m_offer(std::move(offer)) {}

    // Below this a search over 365 000 names is all noise and no answer.
    static constexpr qsizetype kShortestNeedle = 2;

    [[nodiscard]] QList<LocatorEntry> match(const QString& needle) const override {
        if (needle.size() < kShortestNeedle)
            return {};
        const std::shared_ptr<const io::PakIndex> index = m_index ? m_index() : nullptr;
        if (!index) {
            // Not silence: "there are no paks" and "the index is not built yet"
            // are different answers, and only one of them is the person's to
            // act on.
            const LocatorEntry offer{
                .display = tr("Open Game Paks to search the client's archives"),
                .extra = tr("the index is not built yet"),
                .accept = m_offer,
                .rank = LocatorEntry::Rank::Prefix};
            return {offer};
        }

        const QByteArray utf8 = needle.toUtf8();
        const std::vector<io::PakIndex::Hit> hits = index->search(
            std::string_view{utf8.constData(), static_cast<std::size_t>(utf8.size())},
            static_cast<std::size_t>(kMaxResults));
        QList<LocatorEntry> out;
        out.reserve(static_cast<qsizetype>(hits.size()));
        for (const io::PakIndex::Hit& hit : hits) {
            if (hit.entry == nullptr)
                continue;
            const std::string_view path = index->nameOf(*hit.entry);
            const QString virtualPath =
                QString::fromUtf8(path.data(), static_cast<qsizetype>(path.size()));
            const qsizetype slash = virtualPath.lastIndexOf(u'/');
            const QString file = slash < 0 ? virtualPath : virtualPath.mid(slash + 1);
            const QString folder = slash < 0 ? QString() : virtualPath.left(slash);
            LocatorEntry entry{
                .display = file,
                .extra = folder,
                .accept = [reveal = m_reveal, virtualPath] { if (reveal) reveal(virtualPath); },
                // A hit in the file name is what somebody typing a file name
                // meant; one that only matches a folder ranks below every one
                // of those, which is the order search() already returns.
                .rank = hit.inNamePart ? LocatorEntry::Rank::Contains : LocatorEntry::Rank::Fuzzy};
            if (const qsizetype at = file.indexOf(needle, 0, Qt::CaseInsensitive); at >= 0) {
                entry.highlights = {{.start = static_cast<int>(at),
                                     .length = static_cast<int>(needle.size())}};
            }
            out.push_back(std::move(entry));
        }
        return out;
    }

private:
    Index m_index;
    Reveal m_reveal;
    Offer m_offer;
};

} // namespace aoui::app
