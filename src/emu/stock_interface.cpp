#include "emu/stock_interface.h"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QList>
#include <QStringView>

#include "emu/api_stubs.h" // ensureEmuResources

namespace aoui::emu {
namespace {

constexpr QLatin1StringView kAddonsResource{":/emu/stock_addons.txt"};
constexpr QLatin1StringView kFormsResource{":/emu/stock_forms.txt"};

// Both files are tab-separated with '#' comments, like every other generated
// list the emulator embeds.
[[nodiscard]] QList<QByteArray> rowsOf(QLatin1StringView resource) {
    QFile file(QString{resource});
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QList<QByteArray> rows;
    for (const QByteArray& line : file.readAll().split('\n')) {
        const QByteArray row = line.trimmed();
        if (!row.isEmpty() && !row.startsWith('#'))
            rows.push_back(row);
    }
    return rows;
}

} // namespace

const StockInterface& StockInterface::builtin() {
    static const StockInterface map = [] {
        ensureEmuResources();
        return fromRows(rowsOf(kAddonsResource), rowsOf(kFormsResource));
    }();
    return map;
}

StockInterface StockInterface::fromRows(const QList<QByteArray>& addonRows,
                                        const QList<QByteArray>& formRows) {
    StockInterface built;
    for (const QByteArray& row : addonRows) {
        const QList<QByteArray> cells = row.split('\t');
        constexpr qsizetype kCells = 5; // name, kind, priority, form, tree
        if (cells.size() < kCells)
            continue; // a row this build cannot read is not a row it invents
        stock::Addon addon{
            .name = QString::fromUtf8(cells.at(0)),
            .kind = cells.at(1) == "wrap" ? stock::Kind::Wrap : stock::Kind::State,
            .priority = cells.at(2).toInt(),
            .formName = QString::fromUtf8(cells.at(3)),
            .hasTree = cells.at(4) == "tree"};
        built.byName_.emplace(addon.name, static_cast<int>(built.addons_.size()));
        built.addons_.push_back(std::move(addon));
    }
    for (const QByteArray& row : formRows) {
        const QList<QByteArray> cells = row.split('\t');
        const QString path = QString::fromUtf8(cells.at(0));
        const qsizetype cut = path.lastIndexOf(QLatin1Char('/'));
        // Every path gets an entry, so a captured leaf is distinguishable
        // from a path nobody walked: one has an empty child list, the other
        // has no list at all.
        built.children_.try_emplace(path);
        if (cut > 0)
            built.children_[path.left(cut)].push_back(path);
        // The optional second cell: the widget's class, from a walk that
        // recorded apitype beside the name. Rows without one -- the whole
        // shipped map today -- read exactly as before.
        if (cells.size() > 1 && !cells.at(1).isEmpty())
            built.classes_.emplace(path, QString::fromUtf8(cells.at(1)));
    }
    return built;
}

const stock::Addon* StockInterface::addon(const QString& name) const {
    const auto at = byName_.find(name);
    return at == byName_.end() ? nullptr : &addons_.at(static_cast<std::size_t>(at->second));
}

bool StockInterface::knowsPath(const QString& path) const { return children_.contains(path); }

const std::vector<QString>& StockInterface::childrenOf(const QString& path) const {
    static const std::vector<QString> none;
    const auto at = children_.find(path);
    return at == children_.end() ? none : at->second;
}

bool StockInterface::hasChild(const QString& parentPath, const QString& childName) const {
    const auto at = children_.find(parentPath);
    if (at == children_.end())
        return false;
    const QString wanted = parentPath + QLatin1Char('/') + childName;
    return std::ranges::any_of(at->second,
                               [&wanted](const QString& path) { return path == wanted; });
}

QString StockInterface::classOf(const QString& path) const {
    const auto at = classes_.find(path);
    return at == classes_.end() ? QString() : at->second;
}

} // namespace aoui::emu
