#include "emu/journal_setup.h"

#include <cmath>
#include <expected>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

#include <QString>

#include "base/fs_util.h"
#include "emu/addon_runtime.h"
#include "emu/combat_script.h"
#include "emu/input_journal.h"
#include "emu/screen_geometry.h"
#include "emu/world_fixture.h"
#include "io/client_interface.h"

namespace aoui::emu {

std::expected<std::vector<QString>, QString>
applyJournalHeader(const InputJournal::Header& header, RunOptions& options, ReplayGiven given) {
    if (!header.scenarioJson.isEmpty()) {
        const auto scenario = CombatScript::fromJson(header.scenarioJson.toUtf8());
        if (!scenario)
            return std::unexpected(
                QStringLiteral("the journal's scenario does not read: %1").arg(scenario.error()));
    }
    std::vector<QString> remarks;
    // A recorded client-backed run may have used the map for individual forms.
    // Keep that fallback, but require the fingerprint recorded for the source.
    options.stockUi = header.stockUiFingerprint.isEmpty() ? io::StockUiSource::Map
                                                          : io::StockUiSource::Auto;
    options.expectedStockUi = header.stockUiFingerprint;
    options.luaMode = header.luaMode;
    options.spellInputPolicy = header.spellInputPolicy;

    // The world. An empty fixture in the header is not "unknown": the recorded
    // run stood in the shipped world, which is what a run without a fixture
    // file gets -- so that is the world the replay stands in too, whatever the
    // replaying side has configured.
    if (given.fixture == Given::ByCaller && options.fixtureJson != header.fixtureJson)
        return std::unexpected(
            QStringLiteral("the journal was recorded in a different world than the one named: "
                           "a replay in a different world is not a replay (leave the fixture "
                           "out -- the journal carries its own)"));
    if (header.fixtureJson.isEmpty()) {
        options.world = WorldFixture::builtin();
        options.fixtureJson.clear();
    } else {
        auto world = WorldFixture::fromJson(header.fixtureJson.toUtf8());
        if (!world)
            return std::unexpected(
                QStringLiteral("the journal's world does not read: %1").arg(world.error()));
        options.world = std::move(*world);
        options.fixtureJson = header.fixtureJson;
    }

    // The window the run began in. Resizes after the start are entries of their
    // own; this is only where they started from. Zero by zero is a journal
    // written before the header carried it.
    const bool screenRecorded = std::fpclassify(header.screenWidth) != FP_ZERO ||
                                std::fpclassify(header.screenHeight) != FP_ZERO;
    if (screenRecorded) {
        if (!ScreenGeometry::isWindowSize(header.screenWidth, header.screenHeight))
            return std::unexpected(QStringLiteral("the journal's screen %1x%2 is no window size")
                                       .arg(static_cast<double>(header.screenWidth))
                                       .arg(static_cast<double>(header.screenHeight)));
        options.screenWidth = header.screenWidth;
        options.screenHeight = header.screenHeight;
    }

    // The CoreScripts folder: a path on the machine that recorded. Empty means
    // the recorded run had none, and giving the replay some would change what
    // an addon that asks for them runs against.
    if (given.common == Given::ByCaller)
        return remarks;
    if (header.commonScriptsDir.isEmpty()) {
        options.commonScriptsDir.clear();
        return remarks;
    }
    const std::filesystem::path recorded = io::toPath(header.commonScriptsDir);
    std::error_code error;
    if (std::filesystem::is_directory(recorded, error)) {
        options.commonScriptsDir = recorded;
        return remarks;
    }
    remarks.push_back(
        QStringLiteral("the journal's CoreScripts folder %1 is not on this machine; the replay "
                       "uses %2")
            .arg(header.commonScriptsDir, options.commonScriptsDir.empty()
                                              ? QStringLiteral("none")
                                              : io::toQString(options.commonScriptsDir)));
    return remarks;
}

} // namespace aoui::emu
