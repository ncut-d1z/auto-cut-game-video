#include "acgv/core/time.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

namespace {

using acgv::Rational;
using acgv::Rounding;
using acgv::Timestamp;

constexpr std::int64_t low = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t high = std::numeric_limits<std::int64_t>::max();
constexpr std::int32_t factor = std::numeric_limits<std::int32_t>::max();
constexpr std::array modes{Rounding::TowardZero, Rounding::Floor, Rounding::Ceil,
    Rounding::NearestAwayFromZero, Rounding::Exact};
std::uint64_t checks = 0;

void check(bool condition, std::string_view message) {
    ++checks;
    if (!condition) throw std::runtime_error(std::string{message});
}

void expectTicks(const acgv::Result<Timestamp>& result, std::int64_t expected, Rational destination) {
    const auto* actual = std::get_if<Timestamp>(&result);
    if (actual == nullptr) {
        throw std::runtime_error("Unexpected arithmetic error: " + std::get<acgv::Error>(result).message);
    }
    check(actual->ticks == expected, "Difference ticks disagree with the fixed exact reference.");
    check(actual->timeBase == destination, "Difference must preserve the supplied destination time base.");
}

void expectInvalid(const acgv::Result<Timestamp>& result) {
    const auto* error = acgv::errorIf(result);
    check(error != nullptr, "Invalid or unrepresentable difference unexpectedly succeeded.");
    check(error->code == acgv::ErrorCode::InvalidArgument, "Unexpected difference error category.");
    check(!error->message.empty(), "Difference failure must carry a diagnostic.");
}

void checkModes(Timestamp lhs, Timestamp rhs, Rational destination,
    const std::array<std::optional<std::int64_t>, 5>& expected) {
    for (std::size_t index = 0; index < modes.size(); ++index) {
        const auto result = acgv::subtractTimestamps(lhs, rhs, destination, modes[index]);
        if (expected[index]) expectTicks(result, *expected[index], destination);
        else expectInvalid(result);
    }
}

void checkExact(Timestamp lhs, Timestamp rhs, Rational destination, std::int64_t expected) {
    checkModes(lhs, rhs, destination, {expected, expected, expected, expected, expected});
}

void crossClockDifferences() {
    checkExact({90000, {1, 90000}}, {24000, {1, 48000}}, {1, 1000}, 500);
    checkExact({-9000, {1, 90000}}, {24000, {1, 48000}}, {1, 1000}, -600);
    checkExact({3003, {1, 90000}}, {1000, {1, 30000}}, {1, 90000}, 3);
    checkExact({17, {1, 1000}}, {16, {1, 1000}}, {1, 1000}, 1);
    checkExact({5, {1, 3}}, {2, {1, 3}}, {1, 1}, 1);
    checkExact({-5, {1, 3}}, {-2, {1, 3}}, {1, 1}, -1);
    checkExact({10, {2, 6}}, {7, {3, 9}}, {2, 2000}, 1000);
    checkExact({0, {factor, factor - 1}}, {0, {factor - 2, factor - 3}}, {factor, factor}, 0);
}

void roundTheCompleteDifference() {
    checkModes({5, {1, 3}}, {1, {1, 6}}, {1, 1}, {1, 1, 2, 2, std::nullopt});
    checkModes({1, {1, 6}}, {5, {1, 3}}, {1, 1}, {-1, -2, -1, -2, std::nullopt});
    checkModes({1, {1, 2}}, {1, {1, 6}}, {1, 1}, {0, 0, 1, 0, std::nullopt});
    checkModes({1, {1, 6}}, {1, {1, 2}}, {1, 1}, {0, -1, 0, 0, std::nullopt});
    checkModes({1, {1, 1}}, {1, {1, 3}}, {1, 1}, {0, 0, 1, 1, std::nullopt});
    checkModes({1, {1, 3}}, {1, {1, 1}}, {1, 1}, {0, -1, 0, -1, std::nullopt});

    // Rounding operands separately gives a different answer in these cases.
    checkModes({6, {1, 5}}, {4, {1, 5}}, {1, 1}, {0, 0, 1, 0, std::nullopt});
    checkModes({4, {1, 5}}, {1, {1, 5}}, {1, 1}, {0, 0, 1, 1, std::nullopt});
    checkModes({3, {1, 5}}, {2, {1, 5}}, {1, 1}, {0, 0, 1, 0, std::nullopt});
    checkModes({-3, {1, 5}}, {-2, {1, 5}}, {1, 1}, {0, -1, 0, 0, std::nullopt});
}

void cancellationAtExtremes() {
    checkExact({high, {factor, 1}}, {high - 1, {factor, 1}}, {1, 1}, factor);
    checkExact({low, {factor, 1}}, {low + 1, {factor, 1}}, {1, 1}, -static_cast<std::int64_t>(factor));
    checkExact({high, {factor, factor}}, {high, {1, 1}}, {1, factor}, 0);
    checkExact({low, {factor, factor}}, {low, {1, 1}}, {1, factor}, 0);
    checkExact({high, {factor, factor - 1}}, {high, {factor, factor - 1}}, {1, factor}, 0);
    checkExact({low, {factor, factor - 1}}, {low, {factor, factor - 1}}, {1, factor}, 0);
    checkExact({high, {factor, factor - 1}}, {high - 1, {factor, factor - 1}}, {factor, factor - 1}, 1);
    checkExact({low, {factor, factor - 1}}, {low + 1, {factor, factor - 1}}, {factor, factor - 1}, -1);
    checkExact({low, {1, 1}}, {-1, {1, 1}}, {1, 1}, low + 1);
    checkExact({low, {1, 1}}, {0, {1, 1}}, {1, 1}, low);
    checkExact({high, {1, 1}}, {0, {1, 1}}, {1, 1}, high);
    checkExact({0, {1, 1}}, {high, {1, 1}}, {1, 1}, -high);
}

void wideRationalGoldens() {
    // Fixed references computed independently with Python fractions.Fraction.
    // The unreduced integer numerator can exceed 128 bits and its denominator
    // can exceed 64 bits, even when cancellation leaves a small answer.
    checkModes({high, {factor, factor - 1}}, {high - 2, {factor - 2, factor - 3}},
        {factor - 4, factor - 5}, {-2, -3, -2, -2, std::nullopt});
    checkModes({low, {factor, factor - 1}}, {low + 2, {factor - 2, factor - 3}},
        {factor - 4, factor - 5}, {2, 2, 3, 2, std::nullopt});
    checkModes({high, {factor, factor}}, {high - 1, {factor - 2, factor - 2}},
        {factor - 4, factor - 5}, {0, 0, 1, 1, std::nullopt});
    checkModes({high, {factor - 1, factor}}, {high - 1, {factor - 3, factor - 2}},
        {factor - 4, factor - 5}, {5, 5, 6, 5, std::nullopt});
    checkModes({high, {factor, factor - 1}}, {high, {factor - 2, factor - 3}},
        {factor - 4, factor - 5}, {-4, -5, -4, -4, std::nullopt});
    checkModes({low, {1, 1}}, {high, {1, 1}}, {factor, 1},
        {-8589934596LL, -8589934597LL, -8589934596LL, -8589934596LL, std::nullopt});
    checkModes({high, {1, 1}}, {low, {1, 1}}, {factor, 1},
        {8589934596LL, 8589934596LL, 8589934597LL, 8589934596LL, std::nullopt});
}

void roundedRangeBoundaries() {
    checkModes({high, {1, 1}}, {-1, {1, 3}}, {1, 1}, {high, high, std::nullopt, high, std::nullopt});
    checkModes({high, {1, 1}}, {-1, {1, 2}}, {1, 1}, {high, high, std::nullopt, std::nullopt, std::nullopt});
    checkModes({low, {1, 1}}, {1, {1, 3}}, {1, 1}, {low, std::nullopt, low, low, std::nullopt});
    checkModes({low, {1, 1}}, {1, {1, 2}}, {1, 1}, {low, std::nullopt, low, std::nullopt, std::nullopt});
    checkModes({high, {1, 1}}, {1, {1, 3}}, {1, 1}, {high - 1, high - 1, high, high, std::nullopt});
    checkModes({low, {1, 1}}, {-1, {1, 3}}, {1, 1}, {low + 1, low, low + 1, low, std::nullopt});

    for (const auto mode : modes) {
        expectInvalid(acgv::subtractTimestamps({0, {1, 1}}, {low, {1, 1}}, {1, 1}, mode));
        expectInvalid(acgv::subtractTimestamps({high, {1, 1}}, {-1, {1, 1}}, {1, 1}, mode));
        expectInvalid(acgv::subtractTimestamps({low, {1, 1}}, {1, {1, 1}}, {1, 1}, mode));
        expectInvalid(acgv::subtractTimestamps({high, {factor, 1}}, {low, {factor, 1}}, {1, factor}, mode));
        expectInvalid(acgv::subtractTimestamps({low, {factor, factor}}, {high, {factor, factor}}, {factor, factor}, mode));
    }
}

void invalidArguments() {
    constexpr std::array invalidBases{Rational{0, 1}, Rational{1, 0}, Rational{-1, 1},
        Rational{1, -1}, Rational{0, 0}, Rational{std::numeric_limits<std::int32_t>::min(), 1},
        Rational{1, std::numeric_limits<std::int32_t>::min()}};
    for (const auto base : invalidBases) {
        for (const auto mode : modes) {
            expectInvalid(acgv::subtractTimestamps({0, base}, {0, {1, 1}}, {1, 1}, mode));
            expectInvalid(acgv::subtractTimestamps({0, {1, 1}}, {0, base}, {1, 1}, mode));
            expectInvalid(acgv::subtractTimestamps({0, {1, 1}}, {0, {1, 1}}, base, mode));
        }
    }
    for (const auto mode : {static_cast<Rounding>(-1), static_cast<Rounding>(5), static_cast<Rounding>(99)}) {
        expectInvalid(acgv::subtractTimestamps({high, {factor, 1}}, {high, {factor, 1}}, {1, 1}, mode));
    }
}

} // namespace

int main() {
    struct Test { std::string_view name; void (*run)(); };
    constexpr std::array tests{Test{"exact cross-clock differences", crossClockDifferences},
        Test{"round the complete difference once", roundTheCompleteDifference},
        Test{"extreme cancellation without false overflow", cancellationAtExtremes},
        Test{"wide rational golden references", wideRationalGoldens},
        Test{"rounded int64 boundaries", roundedRangeBoundaries},
        Test{"invalid time bases and rounding", invalidArguments}};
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
    std::cout << tests.size() - failed << '/' << tests.size() << " groups, " << checks << " checks\n";
    return failed == 0 ? 0 : 1;
}
