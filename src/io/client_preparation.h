#pragma once

#include <functional>

#include "io/client_interface.h"

namespace aoui::io {

// Capture the previous run's lease on its owning thread. The worker may
// validate immutable cache metadata but never materialize forms in that lease.
using PrepareClient =
    std::move_only_function<ClientInterface::Result(const std::filesystem::path&) const>;
[[nodiscard]] PrepareClient prepareClientForCurrentThread();

} // namespace aoui::io
