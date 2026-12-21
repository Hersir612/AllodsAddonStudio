#include <cmath>
#include <cstdint>
#include <limits>

#include <QtTest>

#include "base/narrow_number.h"

using namespace aoui;
using base::representsExactInteger;
using base::saturateToInteger;

// Narrowing a number that came from outside the editor (an addon, a plugin, an
// MCP client, a settings file). `static_cast<T>(d)` is undefined behaviour for
// everything these cases feed it; the point of the helper is that the answer is
// a defined, boring number instead.
namespace {

constexpr double kInt64Limit = 9223372036854775808.0;     // 2^63, INT64_MAX rounded up
constexpr double kExactIntegerLimit = 9007199254740992.0; // 2^53

class TestNarrowNumber : public QObject {
    Q_OBJECT

private slots:
    void saturatesInsteadOfWrapping() {
        QCOMPARE(saturateToInteger<std::int64_t>(1e300), std::numeric_limits<std::int64_t>::max());
        QCOMPARE(saturateToInteger<std::int64_t>(-1e300), std::numeric_limits<std::int64_t>::min());
        QCOMPARE(saturateToInteger<int>(3e9), std::numeric_limits<int>::max());
        QCOMPARE(saturateToInteger<int>(-3e9), std::numeric_limits<int>::min());
        // The two spellings an addon reaches for without meaning anything by them.
        QCOMPARE(saturateToInteger<std::int64_t>(std::numeric_limits<double>::infinity()),
                 std::numeric_limits<std::int64_t>::max());
        QCOMPARE(saturateToInteger<int>(-std::numeric_limits<double>::infinity()),
                 std::numeric_limits<int>::min());
    }

    void naNNamesNoMagnitudeAndAnswersZero() {
        QCOMPARE(saturateToInteger<std::int64_t>(std::nan("")), std::int64_t{0});
        QCOMPARE(saturateToInteger<int>(-std::nan("")), 0);
    }

    void ordinaryValuesTruncateTowardsZeroAsACastWould() {
        QCOMPARE(saturateToInteger<std::int64_t>(42.9), std::int64_t{42});
        QCOMPARE(saturateToInteger<std::int64_t>(-42.9), std::int64_t{-42});
        QCOMPARE(saturateToInteger<int>(0.0), 0);
        QCOMPARE(saturateToInteger<int>(-0.0), 0);
        QCOMPARE(saturateToInteger<int>(2147483646.5), 2147483646);
    }

    void theBoundariesThemselvesSurvive() {
        // A value that IS the limit is representable and must come back as
        // itself, not as the saturated neighbour of a rounding accident.
        QCOMPARE(saturateToInteger<int>(2147483647.0), std::numeric_limits<int>::max());
        QCOMPARE(saturateToInteger<int>(-2147483648.0), std::numeric_limits<int>::min());
        QCOMPARE(saturateToInteger<std::int64_t>(kInt64Limit),
                 std::numeric_limits<std::int64_t>::max());
        QCOMPARE(saturateToInteger<std::int64_t>(-kInt64Limit),
                 std::numeric_limits<std::int64_t>::min());
    }

    void anUnsignedTargetFloorsAtZero() {
        QCOMPARE(saturateToInteger<std::uint32_t>(-1.5), std::uint32_t{0});
        QCOMPARE(saturateToInteger<std::uint32_t>(1e300),
                 std::numeric_limits<std::uint32_t>::max());
    }

    void exactIntegerIsWholeFiniteAndBelowTwoToTheFiftyThree() {
        QVERIFY(representsExactInteger(1.0));
        QVERIFY(representsExactInteger(-1.0));
        QVERIFY(representsExactInteger(0.0));
        QVERIFY(representsExactInteger(kExactIntegerLimit));
        QVERIFY(!representsExactInteger(1.5));
        QVERIFY(!representsExactInteger(1e300));
        QVERIFY(!representsExactInteger(std::numeric_limits<double>::infinity()));
        QVERIFY(!representsExactInteger(std::nan("")));
        // Whole, but past the point where a double still tells integers apart.
        QVERIFY(!representsExactInteger(kExactIntegerLimit * 2.0));
    }

    void additionSaturatesTooBecauseTheValuesTravelTogether() {
        constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
        constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
        // What a saturated narrowing hands the next line: now + INT64_MAX.
        QCOMPARE(base::addSaturating<std::int64_t>(1000, kMax), kMax);
        QCOMPARE(base::addSaturating<std::int64_t>(-1000, kMin), kMin);
        QCOMPARE(base::addSaturating<std::int64_t>(kMax, kMax), kMax);
        QCOMPARE(base::addSaturating<std::int64_t>(kMin, kMin), kMin);
        // And it is a plain addition everywhere else.
        QCOMPARE(base::addSaturating<std::int64_t>(2, 3), std::int64_t{5});
        QCOMPARE(base::addSaturating<std::int64_t>(kMax, -1), kMax - 1);
        QCOMPARE(base::addSaturating<int>(-7, 7), 0);
    }

    void aFloatSaturatesOnlyWhereTheCastWouldBeUndefined() {
        // A finite double past float's range has no conversion: it lands on
        // the largest float of its sign rather than on whatever x86 rounds to.
        QCOMPARE(base::saturateToFloat(1e300), std::numeric_limits<float>::max());
        QCOMPARE(base::saturateToFloat(-1e300), std::numeric_limits<float>::lowest());
        // The infinities and NaN are floats already, and stay what they are:
        // refusing them is the caller's decision, not the narrowing's.
        QCOMPARE(base::saturateToFloat(std::numeric_limits<double>::infinity()),
                 std::numeric_limits<float>::infinity());
        QCOMPARE(base::saturateToFloat(-std::numeric_limits<double>::infinity()),
                 -std::numeric_limits<float>::infinity());
        QVERIFY(std::isnan(base::saturateToFloat(std::nan(""))));
        // Everything in range is the plain cast.
        QCOMPARE(base::saturateToFloat(1.5), 1.5F);
        QCOMPARE(base::saturateToFloat(-0.25), -0.25F);
        QCOMPARE(base::saturateToFloat(static_cast<double>(std::numeric_limits<float>::max())),
                 std::numeric_limits<float>::max());
    }

    void theAnswersAreAvailableAtCompileTime() {
        // Not decoration: a constant-evaluated call proves the helper contains
        // no UB at all -- a constant expression cannot, and GCC would reject it.
        static_assert(saturateToInteger<std::int64_t>(1e300) ==
                      std::numeric_limits<std::int64_t>::max());
        static_assert(saturateToInteger<int>(-1e300) == std::numeric_limits<int>::min());
        static_assert(saturateToInteger<int>(7.9) == 7);
        static_assert(base::saturateToFloat(1e300) == std::numeric_limits<float>::max());
        static_assert(base::saturateToFloat(0.5) == 0.5F);
        static_assert(representsExactInteger(8.0));
        static_assert(!representsExactInteger(8.5));
        static_assert(
            base::addSaturating<std::int64_t>(std::numeric_limits<std::int64_t>::max(), 1) ==
            std::numeric_limits<std::int64_t>::max());
        QVERIFY(true);
    }
};

} // namespace

QTEST_APPLESS_MAIN(TestNarrowNumber)
#include "test_narrow_number.moc"
