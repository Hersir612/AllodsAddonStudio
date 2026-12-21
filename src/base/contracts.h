#pragma once

#include <cstdio>
#include <cstdlib>
#include <source_location>

// Contract checking (Core Guidelines I.6/I.8), ported from simulacrum's
// base/common/assert.hpp. On GCC 16+ the macros lower to C++26 contract_assert
// (P2900): CMake picks the evaluation semantic
// (-fcontract-evaluation-semantic=enforce for dev builds, =ignore for Release,
// where even the predicate evaluation is elided). AOUI_USE_CONTRACTS is
// defined by CMake next to -fcontracts; tooling that cannot parse contracts
// (clang-tidy) takes the classic fallback below automatically.
//
// These macros guard the EDITOR'S OWN invariants only. Anything read from a
// file (XDB, .bin, .pak, JSON) or arriving over the Lua boundary is untrusted
// input and must stay a value/expected/optional refusal — an addon must never
// be able to abort the editor by feeding it data.
#ifdef AOUI_USE_CONTRACTS

#define AOUI_CONTRACT_CHECK(kind, cond) contract_assert(cond)

#else

namespace aoui::detail {

[[noreturn]] inline void
contractFailed(const char* kind, const char* expr,
               std::source_location loc = std::source_location::current()) noexcept {
    // abort path; std::print may throw, fprintf can't
    // (см. docs/guideline-exceptions.md#2 — эта функция noexcept по смыслу).
    // NOLINTNEXTLINE(modernize-use-std-print)
    std::fprintf(stderr, "%s violation: (%s) at %s:%u in %s\n", kind, expr, loc.file_name(),
                 loc.line(), loc.function_name());
    std::abort();
}

} // namespace aoui::detail

#define AOUI_CONTRACT_CHECK(kind, cond)                                                           \
    ((cond) ? static_cast<void>(0) : aoui::detail::contractFailed(kind, #cond))

#endif // AOUI_USE_CONTRACTS

#define AOUI_EXPECTS(cond) AOUI_CONTRACT_CHECK("Precondition", cond)
#define AOUI_ENSURES(cond) AOUI_CONTRACT_CHECK("Postcondition", cond)
#define AOUI_ASSERT(cond) AOUI_CONTRACT_CHECK("Assertion", cond)

// Function contracts (P2900): the condition belongs to the DECLARATION, where
// the caller can read it, instead of to the first line of the body.
//
//     [[nodiscard]] const Cell& at(std::size_t i) const noexcept AOUI_PRE(i < size());
//
// Variadic because a condition may contain commas. Without AOUI_USE_CONTRACTS
// (clang-tidy's parse) they vanish; the bodies' AOUI_EXPECTS still check.
//
// Not everything can move: contracts are rejected on VIRTUAL functions, `post`
// has no old-value capture, and a check inside a loop over an input range is
// not a precondition of the function. Those stay AOUI_EXPECTS/AOUI_ENSURES.
#ifdef AOUI_USE_CONTRACTS
#define AOUI_PRE(...) pre(__VA_ARGS__)
#define AOUI_POST(...) post(__VA_ARGS__)
#else
#define AOUI_PRE(...)
#define AOUI_POST(...)
#endif

// For unreachable code paths: contract-checked in dev, loud abort otherwise.
#ifdef AOUI_USE_CONTRACTS
#define AOUI_UNREACHABLE()                                                                        \
    do {                                                                                          \
        contract_assert(false && "unreachable");                                                  \
        __builtin_unreachable();                                                                  \
    } while (0)
#else
#define AOUI_UNREACHABLE() aoui::detail::contractFailed("Unreachable", "reached")
#endif
