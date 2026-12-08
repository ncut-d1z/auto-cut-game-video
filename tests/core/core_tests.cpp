#include "acgv/core/cancellation.hpp"
#include "acgv/core/checked.hpp"
#include "acgv/core/ids.hpp"
#include "acgv/core/model.hpp"
#include "acgv/core/resource.hpp"
#include "acgv/core/time.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace {

std::uint64_t assertions = 0;

void check(bool condition, std::string_view message) {
    ++assertions;
    if (!condition) {
        throw std::runtime_error(std::string{message});
    }
}

template<class T>
T value(acgv::Result<T> result) {
    if (const auto* error = acgv::errorIf(result)) {
        throw std::runtime_error("Unexpected error: " + error->message);
    }
    return std::get<T>(std::move(result));
}

template<class T>
void expectError(const acgv::Result<T>& result, acgv::ErrorCode code) {
    const auto* error = acgv::errorIf(result);
    check(error != nullptr, "Expected an error instead of success.");
    check(error->code == code, "Unexpected error code.");
    check(!error->message.empty(), "Errors must carry a diagnostic.");
}

void checkInt8Result(const acgv::Result<std::int8_t>& result, int expected) {
    if (expected < -128 || expected > 127) {
        check(acgv::errorIf(result) != nullptr, "int8 overflow accepted.");
    } else {
        const auto* actual = std::get_if<std::int8_t>(&result);
        check(actual != nullptr && *actual == expected, "int8 arithmetic mismatch.");
    }
}

void checkedIntegers() {
    using acgv::ErrorCode;
    constexpr auto low = std::numeric_limits<std::int64_t>::min();
    constexpr auto high = std::numeric_limits<std::int64_t>::max();
    check(value(acgv::checkedAdd(high, std::int64_t{0})) == high, "Maximum plus zero.");
    check(value(acgv::checkedSubtract(low, std::int64_t{0})) == low, "Minimum minus zero.");
    check(value(acgv::checkedMultiply(low, std::int64_t{1})) == low, "Minimum times one.");
    expectError(acgv::checkedAdd(high, std::int64_t{1}), ErrorCode::InvalidArgument);
    expectError(acgv::checkedAdd(low, std::int64_t{-1}), ErrorCode::InvalidArgument);
    expectError(acgv::checkedSubtract(low, std::int64_t{1}), ErrorCode::InvalidArgument);
    expectError(acgv::checkedSubtract(high, std::int64_t{-1}), ErrorCode::InvalidArgument);
    expectError(acgv::checkedMultiply(low, std::int64_t{-1}), ErrorCode::InvalidArgument);
    expectError(acgv::checkedMultiply(high, high), ErrorCode::InvalidArgument);
    check(value(acgv::checkedMultiply(low, std::int64_t{0})) == 0, "Minimum times zero.");
    constexpr auto unsignedHigh = std::numeric_limits<std::uint64_t>::max();
    expectError(acgv::checkedAdd(unsignedHigh, std::uint64_t{1}), ErrorCode::InvalidArgument);
    expectError(acgv::checkedSubtract(std::uint64_t{0}, std::uint64_t{1}), ErrorCode::InvalidArgument);
    expectError(acgv::checkedMultiply(unsignedHigh, std::uint64_t{2}), ErrorCode::InvalidArgument);
    check(value(acgv::checkedMultiply(unsignedHigh, std::uint64_t{1})) == unsignedHigh, "Unsigned maximum times one.");

    // Exhaustive int8 inputs use a wider independent native integer oracle.
    // Assertions stay active in Release; no assert/NDEBUG-dependent checks.
    for (int lhs = -128; lhs <= 127; ++lhs) {
        for (int rhs = -128; rhs <= 127; ++rhs) {
            const auto left = static_cast<std::int8_t>(lhs);
            const auto right = static_cast<std::int8_t>(rhs);
            checkInt8Result(acgv::checkedAdd(left, right), lhs + rhs);
            checkInt8Result(acgv::checkedSubtract(left, right), lhs - rhs);
            checkInt8Result(acgv::checkedMultiply(left, right), lhs * rhs);
        }
    }
}

void exactTimeComparison() {
    using acgv::ErrorCode;
    using acgv::Timestamp;
    check(value(acgv::makeTimeBase(1001, 30000)) == acgv::Rational{1001, 30000}, "NTSC base preserved.");
    check(value(acgv::makeTimeBase(90, 90000)) == acgv::Rational{1, 1000}, "Base normalized.");
    expectError(acgv::makeTimeBase(0, 1), ErrorCode::InvalidArgument);
    expectError(acgv::makeTimeBase(1, 0), ErrorCode::InvalidArgument);
    expectError(acgv::makeTimeBase(-1, -2), ErrorCode::InvalidArgument);
    check(value(acgv::compareTimestamps({90000, {1, 90000}}, {48000, {1, 48000}})) == 0, "Equal video/audio PTS.");
    check(value(acgv::compareTimestamps({-90000, {1, 90000}}, {0, {1, 48000}})) < 0, "Negative pre-roll preserved.");
    check(value(acgv::compareTimestamps({0, {1, 90000}}, {-1, {1, 48000}})) > 0, "Zero follows negative PTS.");
    check(value(acgv::compareTimestamps({-3, {1, 2}}, {-4, {1, 3}})) < 0, "Negative rational order.");
    check(value(acgv::compareTimestamps({17, {1, 1000}}, {16, {1, 1000}})) > 0, "VFR PTS order does not use FPS.");
    check(value(acgv::compareTimestamps({17, {1, 1000}}, {17, {1, 1000}})) == 0, "Duplicate timestamps remain equal.");

    constexpr auto high = std::numeric_limits<std::int64_t>::max();
    constexpr auto low = std::numeric_limits<std::int64_t>::min();
    constexpr auto factor = std::numeric_limits<std::int32_t>::max();
    check(value(acgv::compareTimestamps({high, {factor, factor - 1}}, {high - 1, {factor, factor - 1}})) > 0,
        "125-bit comparison must distinguish neighboring large ticks.");
    check(value(acgv::compareTimestamps({low, {factor, factor - 1}}, {low + 1, {factor, factor - 1}})) < 0,
        "125-bit negative comparison must preserve order.");
    check(value(acgv::compareTimestamps({low, {factor, factor}}, {low, {1, 1}})) == 0,
        "Int64 minimum equal through unreduced bases.");
    expectError(acgv::compareTimestamps(Timestamp{1, {0, 1}}, Timestamp{1, {1, 1}}), ErrorCode::InvalidArgument);
    expectError(acgv::compareTimestamps(Timestamp{1, {1, 1}}, Timestamp{1, {1, -1}}), ErrorCode::InvalidArgument);
}

void roundingAndRange() {
    using acgv::ErrorCode;
    using acgv::Rounding;
    constexpr std::array modes{Rounding::TowardZero, Rounding::Floor, Rounding::Ceil, Rounding::NearestAwayFromZero};
    constexpr std::array<std::int64_t, 4> positiveExpected{2, 2, 3, 3};
    constexpr std::array<std::int64_t, 4> negativeExpected{-2, -3, -2, -3};
    for (std::size_t i = 0; i < modes.size(); ++i) {
        check(value(acgv::rescaleTimestamp({5, {1, 2}}, {1, 1}, modes[i])).ticks == positiveExpected[i], "Positive half rounding.");
        check(value(acgv::rescaleTimestamp({-5, {1, 2}}, {1, 1}, modes[i])).ticks == negativeExpected[i], "Negative half rounding.");
    }
    check(value(acgv::rescaleTimestamp({1, {1, 3}}, {1, 1}, Rounding::NearestAwayFromZero)).ticks == 0, "Round below half.");
    check(value(acgv::rescaleTimestamp({2, {1, 3}}, {1, 1}, Rounding::NearestAwayFromZero)).ticks == 1, "Round above half.");
    check(value(acgv::rescaleTimestamp({-1, {1, 3}}, {1, 1}, Rounding::NearestAwayFromZero)).ticks == 0, "Negative below half.");
    check(value(acgv::rescaleTimestamp({-2, {1, 3}}, {1, 1}, Rounding::NearestAwayFromZero)).ticks == -1, "Negative above half.");
    check(value(acgv::rescaleTimestamp({3003, {1, 90000}}, {1, 30000}, Rounding::Exact)).ticks == 1001, "Exact video clock conversion.");
    expectError(acgv::rescaleTimestamp({5, {1, 2}}, {1, 1}, Rounding::Exact), ErrorCode::InvalidArgument);
    expectError(acgv::rescaleTimestamp({1, {1, 1}}, {0, 1}, Rounding::Floor), ErrorCode::InvalidArgument);
    expectError(acgv::rescaleTimestamp({1, {1, 0}}, {1, 1}, Rounding::Floor), ErrorCode::InvalidArgument);
    expectError(acgv::rescaleTimestamp({1, {1, 1}}, {1, 1}, static_cast<Rounding>(99)), ErrorCode::InvalidArgument);

    constexpr auto high = std::numeric_limits<std::int64_t>::max();
    constexpr auto low = std::numeric_limits<std::int64_t>::min();
    constexpr auto factor = std::numeric_limits<std::int32_t>::max();
    check(value(acgv::rescaleTimestamp({high, {factor, factor - 1}}, {factor, factor - 1}, Rounding::Exact)).ticks == high,
        "Large cancellable products must not be rejected as intermediate overflow.");
    check(value(acgv::rescaleTimestamp({low, {factor, factor - 1}}, {factor, factor - 1}, Rounding::Exact)).ticks == low,
        "Core treats int64 minimum as a tick value, not a missing-data sentinel.");
    expectError(acgv::rescaleTimestamp({high, {factor, 1}}, {factor, factor}, Rounding::TowardZero), ErrorCode::InvalidArgument);
    expectError(acgv::rescaleTimestamp({low, {factor, 1}}, {factor, factor}, Rounding::TowardZero), ErrorCode::InvalidArgument);
    expectError(acgv::rescaleTimestamp({high, {2, 1}}, {1, 1}, Rounding::Floor), ErrorCode::InvalidArgument);

    // These high-magnitude vectors were calculated independently with Python
    // Fraction arbitrary-precision arithmetic, not with the production limbs.
    // They exercise 125-bit products and nontrivial remainders near int64 limits.
    constexpr std::array<std::int64_t, 4> wideExpected{
        9223372036854775802LL, 9223372036854775802LL, 9223372036854775803LL, 9223372036854775803LL};
    constexpr std::array<std::int64_t, 4> smallExpected{4294967295LL, 4294967295LL, 4294967296LL, 4294967296LL};
    constexpr std::array<std::int64_t, 4> negativeSmallExpected{-4294967295LL, -4294967296LL, -4294967295LL, -4294967296LL};
    for (std::size_t i = 0; i < modes.size(); ++i) {
        check(value(acgv::rescaleTimestamp({high, {factor, factor - 1}}, {factor - 2, factor - 3}, modes[i])).ticks == wideExpected[i],
            "Wide rescale independent oracle mismatch.");
        check(value(acgv::rescaleTimestamp({high, {1, factor}}, {factor, factor - 1}, modes[i])).ticks == smallExpected[i],
            "Small quotient from wide numerator mismatch.");
        check(value(acgv::rescaleTimestamp({low, {1, factor}}, {factor, factor - 1}, modes[i])).ticks == negativeSmallExpected[i],
            "Negative small quotient from wide numerator mismatch.");
        expectError(acgv::rescaleTimestamp({low, {factor - 2, factor - 3}}, {factor, factor - 1}, modes[i]), ErrorCode::InvalidArgument);
    }
}

void halfOpenIntervals() {
    const auto clip = value(acgv::makeFrameInterval(25, 175));
    check(clip.start() == 25 && clip.end() == 175 && clip.size() == 150, "CFR fixture interval values.");
    check(!clip.contains(24) && clip.contains(25) && clip.contains(174) && !clip.contains(175), "Half-open inclusion rule.");
    check(value(acgv::makeFrameInterval(0, 1)).contains(0), "Frame zero is valid.");
    expectError(acgv::makeFrameInterval(0, 0), acgv::ErrorCode::InvalidArgument);
    expectError(acgv::makeFrameInterval(1, 1), acgv::ErrorCode::InvalidArgument);
    expectError(acgv::makeFrameInterval(2, 1), acgv::ErrorCode::InvalidArgument);
    constexpr auto high = std::numeric_limits<acgv::FrameIndex>::max();
    const auto large = value(acgv::makeFrameInterval(0, high));
    check(large.size() == high && large.contains(high - 1) && !large.contains(high), "Unsigned half-open limit.");
}

void identityAndMissingValues() {
    static_assert(!std::is_constructible_v<acgv::SourceId, std::string>);
    static_assert(!std::is_convertible_v<acgv::SourceId, acgv::ProfileId>);
    static_assert(!std::is_constructible_v<acgv::ProfileId, acgv::SourceId>);
    const auto source = value(acgv::SourceId::parse("source-001"));
    check(source.value() == "source-001", "Stable source ID preserved.");
    expectError(acgv::SourceId::parse(""), acgv::ErrorCode::InvalidArgument);
    expectError(acgv::SourceId::parse("invalid\nname"), acgv::ErrorCode::InvalidArgument);
    expectError(acgv::SourceId::parse(std::string{"a\0b", 3}), acgv::ErrorCode::InvalidArgument);
    acgv::FrameKey key{source, 0, {1}, 0, 0, 2, {1, 1000}, acgv::TimestampQuality::Original};
    check(acgv::isSuccess(acgv::validateFrameKey(key)), "Frame index and original PTS zero are present.");
    check(value(acgv::resolveTimestamp(key)).ticks == 0, "Original PTS precedence is explicit.");
    key.timestampQuality = acgv::TimestampQuality::BestEffort;
    check(value(acgv::resolveTimestamp(key)).ticks == 2, "Best-effort source preserved.");
    auto other = key;
    check(acgv::sameTimeline(key, other), "Same source timeline.");
    other.timelineRevision.value = 2;
    check(!acgv::sameTimeline(key, other), "Changed media origin/revision invalidates identity.");
    other = key;
    other.streamIndex = 1;
    check(!acgv::sameTimeline(key, other), "Different streams are not the same timeline.");
    other = key;
    other.sourceId = value(acgv::SourceId::parse("source-002"));
    check(!acgv::sameTimeline(key, other), "Different sources cannot be mixed.");

    key.displayIndex.reset();
    key.originalPts.reset();
    key.bestEffortPts.reset();
    key.timestampQuality = acgv::TimestampQuality::Unavailable;
    check(acgv::isSuccess(acgv::validateFrameKey(key)), "Unknown PTS and index are legal metadata.");
    expectError(acgv::resolveTimestamp(key), acgv::ErrorCode::TimestampUnreliable);
    check(!key.displayIndex && !key.originalPts && !key.bestEffortPts, "Validation never fabricates missing values.");
    key.originalPts = -10;
    expectError(acgv::validateFrameKey(key), acgv::ErrorCode::InvalidArgument);
    key.timestampQuality = acgv::TimestampQuality::Unreliable;
    check(acgv::isSuccess(acgv::validateFrameKey(key)), "Unreliable raw PTS remains available for diagnostics.");
    expectError(acgv::resolveTimestamp(key), acgv::ErrorCode::TimestampUnreliable);
    key.timestampQuality = acgv::TimestampQuality::BestEffort;
    expectError(acgv::validateFrameKey(key), acgv::ErrorCode::InvalidArgument);
    key.timestampQuality = acgv::TimestampQuality::Original;
    key.streamIndex = -1;
    expectError(acgv::validateFrameKey(key), acgv::ErrorCode::InvalidArgument);
    key.streamIndex = 0;
    key.timeBase = {1, 0};
    expectError(acgv::validateFrameKey(key), acgv::ErrorCode::InvalidArgument);
}

void resultCancellationAndOwnership() {
    acgv::Result<std::unique_ptr<int>> owning = std::make_unique<int>(42);
    auto moved = std::move(owning);
    check(**std::get_if<std::unique_ptr<int>>(&moved) == 42, "Results accept move-only owned values.");
    const acgv::Status emptySuccess = acgv::success();
    check(acgv::isSuccess(emptySuccess) && acgv::errorIf(emptySuccess) == nullptr, "Void success is distinct from failure.");
    std::stop_source cancellation;
    check(acgv::isSuccess(acgv::checkCancellation(cancellation.get_token())), "Uncancelled operation may proceed.");
    check(cancellation.request_stop(), "First cancellation request recorded.");
    expectError(acgv::checkCancellation(cancellation.get_token()), acgv::ErrorCode::Cancelled);
    check(acgv::isSuccess(acgv::checkCancellation(std::stop_token{})), "Default token is non-cancellable.");

    int releases = 0;
    {
        acgv::ScopeExit first{[&releases]() noexcept { ++releases; }};
        auto second = std::move(first);
        (void)second;
    }
    check(releases == 1, "Moved cleanup runs exactly once.");
    {
        acgv::ScopeExit guard{[&releases]() noexcept { ++releases; }};
        guard.release();
    }
    check(releases == 1, "Committed cleanup can be released.");
    try {
        acgv::ScopeExit guard{[&releases]() noexcept { ++releases; }};
        throw std::runtime_error("Injected module-boundary failure.");
    } catch (const std::runtime_error&) {
    }
    check(releases == 2, "Failure unwinding releases resources.");
}

} // namespace

int main() {
    struct Test {
        const char* name;
        void (*run)();
    };
    const std::array tests{
        Test{"checked integer boundaries and exhaustive int8", checkedIntegers},
        Test{"exact rational timestamp comparison", exactTimeComparison},
        Test{"timestamp rounding and representable range", roundingAndRange},
        Test{"half-open frame intervals", halfOpenIntervals},
        Test{"stable identity and missing metadata", identityAndMissingValues},
        Test{"result cancellation and ownership", resultCancellationAndOwnership}};
    std::size_t failed = 0;
    for (const auto& test : tests) {
        try {
            test.run();
            std::cout << "PASS " << test.name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "FAIL " << test.name << ": " << error.what() << '\n';
        }
    }
    std::cout << tests.size() - failed << '/' << tests.size() << " test groups passed; "
              << assertions << " assertions; " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}
