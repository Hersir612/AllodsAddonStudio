#pragma once

#include <limits>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include <QString>

// What the avatar has learned: its talent tables and which cells of them are
// taken.
//
// A talent table is a GRID, and every addon that touches one walks it by
// coordinates -- `for layer = 0, size.layersCount - 1 do for line = 0,
// size.linesCount - 1` -- so the shape here is the grid and its dimensions,
// not a list of talents. Two of the readers are indexed BLINDLY by the
// published build manager (`GetFieldTalentInfo(field, 4, 3).ranks[1].name`),
// which is why a cell inside the declared range always exists: a hole in the
// middle of a documented range is not something the client has.
namespace aoui::emu {

struct WorldFixture;

// One rank of one talent. The client carries a spell or an ability behind each
// rank; a fixture carries what a player reads, because that is what an addon
// puts on a widget.
struct FixtureTalentRank {
    QString name;
    QString description;
    QString imageRef{};
};

// One cell of a talent grid. Cells a fixture does not mention still exist --
// see the file comment -- and are filled in from their coordinates, so the only
// reason to write one down is to say something different about it.
struct FixtureTalentCell {
    bool empty = false;   // "isEmpty" -- a gap in the tree's drawing, still a cell
    int currentRank = 0;
    bool locked = false;
    int requiredSpentTP = 0;
    std::vector<FixtureTalentRank> ranks;

    [[nodiscard]] bool canUpdate() const {
        return !empty && !locked && currentRank < std::numeric_limits<int>::max() &&
               std::cmp_less(currentRank, ranks.size());
    }
};

// The base table: layers x lines, indexed from 0.
struct FixtureBaseTalents {
    int layers = 4;
    int lines = 6;
    std::map<std::pair<int, int>, FixtureTalentCell> cells;
};

// The talent fields: `fields` grids of rows x columns.
//
// Three fields is not an arbitrary default: a published addon reads
// `TalentsPanel0`..`TalentsPanel2` out of its own XDB, one per field, and a
// fourth would send it to GetChildChecked for a panel that does not exist.
// Five rows and four columns are likewise the smallest grid that satisfies the
// same addon's unconditional read of cell (4, 3).
struct FixtureFieldTalents {
    int fields = 3;
    int rows = 5;
    int columns = 4;
    std::map<std::tuple<int, int, int>, FixtureTalentCell> cells;
};

// The whole of it, as a fixture states it.
struct FixtureTalents {
    FixtureBaseTalents base;
    FixtureFieldTalents fields;
    int spentPoints = 0;
};

// The talents a run has, and what it has done to them.
//
// Learning is a two-step operation in the client: an addon marks cells
// (StoreBaseTalent / StoreFieldTalent) and then commits them
// (ApplyStoredTalents), and until it commits nothing has changed -- which is
// exactly the sequence a build manager performs, and the reason the marks are
// held as COORDINATES rather than as pointers into the fixture.
class TalentWorld {
public:
    void load(const WorldFixture& fixture);

    [[nodiscard]] const FixtureBaseTalents& base() const { return talents_.base; }
    [[nodiscard]] const FixtureFieldTalents& fields() const { return talents_.fields; }
    [[nodiscard]] int spentPoints() const;
    [[nodiscard]] int freeTalentPoints() const { return talentBudget_ - progress().usedTalents; }
    [[nodiscard]] int freeRubyPoints() const { return rubyBudget_ - progress().usedRubies; }
    [[nodiscard]] int viewedBuild() const { return viewedBuild_; }

    // The cell at those coordinates, filled in from the fixture where it says
    // something and from the coordinates where it does not. Nothing when the
    // coordinates are outside the declared grid.
    [[nodiscard]] std::optional<FixtureTalentCell> baseCell(int layer, int line) const;
    [[nodiscard]] std::optional<FixtureTalentCell> fieldCell(int field, int row,
                                                             int column) const;

    // Marks a cell for the next apply. False when the coordinates name nothing.
    [[nodiscard]] bool storeBase(int layer, int line);
    [[nodiscard]] bool storeField(int field, int row, int column);
    void clearStored();
    [[nodiscard]] bool storedBase(int layer, int line) const {
        return storedBase_.contains({layer, line});
    }
    [[nodiscard]] bool storedField(int field, int row, int column) const {
        return storedField_.contains({field, row, column});
    }
    // A marked cell has reserved a point but has not spent it yet. The writers
    // bound both sets by the corresponding non-negative int budget.
    [[nodiscard]] int unmarkedTalentPoints() const {
        return freeTalentPoints() - static_cast<int>(storedBase_.size());
    }
    [[nodiscard]] int unmarkedRubyPoints() const {
        return freeRubyPoints() - static_cast<int>(storedField_.size());
    }
    // How many marks are waiting. The apply is announced only when there is
    // something to announce.
    [[nodiscard]] std::size_t storedCount() const {
        return storedBase_.size() + storedField_.size();
    }
    // Commits the marks against their respective pools; true if a rank changed.
    [[nodiscard]] bool applyStored();

    // "Which build the interface is looking at", which is not the same as the
    // one being played (avatar.GetActiveBuild). An invalid index leaves it alone.
    void setViewedBuild(int index);

private:
    // Each specialization starts with the fixture's grid and balances. Only
    // purchases differ, so selecting a build never copies a whole talent tree.
    struct BuildProgress {
        std::map<std::pair<int, int>, int> baseRanks{};
        std::map<std::tuple<int, int, int>, int> fieldRanks{};
        int usedTalents = 0;
        int usedRubies = 0;
    };
    [[nodiscard]] const BuildProgress& progress() const;
    std::map<int, BuildProgress> builds_{};
    int buildCount_ = 0;
    int talentBudget_ = 0;
    int rubyBudget_ = 0;
    FixtureTalents talents_;
    std::set<std::pair<int, int>> storedBase_;
    std::set<std::tuple<int, int, int>> storedField_;
    int viewedBuild_ = -1;
};

} // namespace aoui::emu
