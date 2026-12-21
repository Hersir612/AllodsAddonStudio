// Pins that the C++26 contract lane is ARMED: a violated AOUI_PRE must
// terminate the process with a violation report, whatever the global build's
// evaluation semantic is (this TU is compiled with =enforce explicitly; see
// the contract_fires target in CMakeLists). Without this canary a toolchain
// change could silently turn every contract in the tree into a comment.
//
// Not a QtTest: the assertion is the ABORT itself, and ctest's
// PASS_REGULAR_EXPRESSION reads the violation report instead of the exit code.

#include <cstdio>

#include "base/contracts.h"

namespace {

// The contract under test. `count` is this program's own arithmetic — exactly
// the class of invariant contracts are for.
int takeSlot(int count) AOUI_PRE(count > 0) { return count - 1; }

} // namespace

int main() {
    std::puts("about to violate a precondition");
    const int left = takeSlot(0); // fires: 0 > 0 is false
    // Reaching here means the lane is DISARMED — say so loudly and "pass" the
    // regex check never (the words below do not match it).
    // fprintf and not std::println: main() must not let an exception escape
    // (bugprone-exception-escape), and std::print can throw where the C call
    // cannot — the same reason as the contract handler itself
    // (см. docs/guideline-exceptions.md#2).
    // NOLINTNEXTLINE(modernize-use-std-print)
    std::printf("contract did not fire, takeSlot answered %d\n", left);
    return 0;
}
