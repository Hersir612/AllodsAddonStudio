// Pins that the UBSan lane SEES a double narrowed out of an integer's range.
// GCC keeps float-cast-overflow out of -fsanitize=undefined, and a lane built
// without it passed every suite with the raw casts the Lua boundary once had
// (math.huge from an addon became INT64_MIN, and a DelayedCall "for ever" ran
// at once). cmake/AouiOptions.cmake widens `undefined` by that check; this
// canary is what fails when the widening is lost. Registered only in a
// sanitizer build (the plain build has nothing to report).
//
// Not a QtTest: the assertion is the runtime's own report, read by ctest.

#include <cstdint>
#include <cstdio>

int main() {
    // volatile, so the compiler cannot fold the cast away at compile time and
    // the check has a run-time conversion to watch.
    volatile double huge = 1e300;
    // The very cast the saturating readers in emu/host_common.h replace:
    // undefined for a value no int64_t can hold.
    const auto narrowed = static_cast<std::int64_t>(huge);
    // fprintf and not std::println: main() must not let an exception escape
    // (см. docs/guideline-exceptions.md#2).
    // NOLINTNEXTLINE(modernize-use-std-print)
    std::fprintf(stderr, "narrowed to %lld\n", static_cast<long long>(narrowed));
    return 0;
}
