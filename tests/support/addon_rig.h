#pragma once

#include <memory>
#include <span>
#include <utility>

#include <QByteArray>
#include <QString>
#include <QStringList>

#include "emu/addon_runtime.h"
#include "emu/host_common.h"
#include "model/ui_addon.h"

// The shared rig of the emulator suites. Eleven test files used to carry a
// byte-identical private start() each (and seven a logOf, and three a
// saidByTheAddon) — changing AddonRuntime::create's shape once meant editing
// eleven files, which is how copies drift.
namespace aoui::testsupport {

// Loads `addon` with `options`, runs `source` as `chunk`, reports the run's
// error (empty on success) through `error`. The load result is discarded on
// purpose: the suites assert on the run's transcript and error, and a load
// problem surfaces there.
[[nodiscard]] inline std::unique_ptr<emu::AddonRuntime>
startAddon(model::UIAddon& addon, const emu::RunOptions& options, const QString& source,
           QString& error, const char* chunk = "test") {
    auto runtime = emu::AddonRuntime::create({});
    Q_ASSERT(runtime.has_value());
    static_cast<void>((*runtime)->loadAddon(addon, options));
    const QByteArray utf8 = source.toUtf8();
    const auto ran = (*runtime)->vm().run(std::span<const char>(utf8), chunk);
    error = ran ? QString() : ran.error().message;
    return std::move(*runtime);
}

// Every line of the run's transcript, in order.
[[nodiscard]] inline QStringList logOf(const emu::AddonRuntime& runtime) {
    QStringList out;
    for (const emu::LogLine& line : runtime.transcript())
        out << line.text;
    return out;
}

// Only what the addon itself said through common.Log* — the emulator's own
// remarks (gaps, stand-ins) filtered out.
[[nodiscard]] inline QStringList saidByTheAddon(const emu::AddonRuntime& runtime) {
    QStringList out;
    for (const emu::LogLine& line : runtime.transcript())
        if (line.kind == emu::LogLine::Kind::Message)
            out << line.text;
    return out;
}

} // namespace aoui::testsupport
