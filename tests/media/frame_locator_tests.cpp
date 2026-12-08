#include "acgv/media/frame_locator.hpp"
#include "acgv/media/timeline.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace acgv;
namespace media = acgv::media;

std::uint64_t checks = 0;

void check(bool condition, std::string_view message) {
    ++checks;
    if (!condition) throw std::runtime_error(std::string{message});
}

template<class T>
T take(Result<T> result) {
    if (const auto* error = errorIf(result)) {
        throw std::runtime_error("Unexpected failure: " + error->message);
    }
    return std::get<T>(std::move(result));
}

template<class T>
void expectError(const Result<T>& result, ErrorCode code) {
    const auto* error = errorIf(result);
    check(error != nullptr, "Expected a typed lookup error.");
    check(error->code == code, "Unexpected lookup error category.");
    check(!error->message.empty(), "Lookup errors must carry a diagnostic.");
}

SourceId sourceId() { return take(SourceId::parse("locator-source")); }

std::unique_ptr<media::FrameIndexStore> newIndex(media::IndexBudget budget = {}) {
    // Deliberately unrelated provisional origin: raw-time lookup must not use it.
    media::MediaInfo info{sourceId(), TimelineRevision{9}, 0, "synthetic", {}, {}, Timestamp{9000, {1, 1000}}, {}};
    const auto origin = take(media::TimelineOrigin::fromMetadata(info));
    return take(media::FrameIndexStore::create(origin, 2, budget));
}

FrameKey key(FrameIndex index, std::optional<std::int64_t> original,
    std::optional<std::int64_t> best, Rational base = {1, 1000},
    TimestampQuality quality = TimestampQuality::Original) {
    return {sourceId(), 2, TimelineRevision{9}, index, original, best, base, quality};
}

void append(media::FrameIndexStore& index, std::int64_t ticks, Rational base = {1, 1000},
    std::optional<Timestamp> duration = {}) {
    static_cast<void>(take(index.append(key(index.count(), ticks, ticks, base), 7, duration)));
}

void finish(media::FrameIndexStore& index) { static_cast<void>(take(index.finish(index.count()))); }

void expectIndex(const media::FrameIndexStore& index, Timestamp request, FrameIndex expectedIndex) {
    const auto actual = take(media::frameAtOrAfter(index, request));
    const auto expected = take(index.frameKey(expectedIndex));
    check(actual.displayIndex == expectedIndex, "Exact ceil lookup chose the wrong display frame.");
    check(actual.sourceId == expected.sourceId && actual.streamIndex == expected.streamIndex
        && actual.timelineRevision == expected.timelineRevision, "Lookup changed the frame's timeline identity.");
    check(actual.originalPts == expected.originalPts && actual.bestEffortPts == expected.bestEffortPts
        && actual.timeBase == expected.timeBase && actual.timestampQuality == expected.timestampQuality,
        "Lookup changed the frame's raw timestamp evidence.");
}

void variableFrameStarts() {
    auto index = newIndex();
    for (const auto ticks : {1000, 1033, 1100, 1250}) append(*index, ticks);
    finish(*index);
    expectIndex(*index, {999, {1, 1000}}, 0); // Explicit ceil semantics before the first start.
    expectIndex(*index, {1000, {1, 1000}}, 0);
    expectIndex(*index, {1001, {1, 1000}}, 1);
    expectIndex(*index, {1033, {1, 1000}}, 1);
    expectIndex(*index, {1034, {1, 1000}}, 2);
    expectIndex(*index, {1101, {1, 1000}}, 3);
    expectIndex(*index, {1250, {1, 1000}}, 3);
    expectError(media::frameAtOrAfter(*index, {1251, {1, 1000}}), ErrorCode::TimestampUnreliable);
    check(index->origin().state() == media::OriginState::Provisional
        && index->origin().origin() == Timestamp{9000, {1, 1000}},
        "Raw-time lookup changed or silently applied the provisional origin.");
}

void negativeStartsAndZero() {
    auto index = newIndex();
    for (const auto ticks : {-100, -40, 0, 25}) append(*index, ticks);
    finish(*index);
    expectIndex(*index, {-1000, {1, 1000}}, 0);
    expectIndex(*index, {-100, {1, 1000}}, 0);
    expectIndex(*index, {-90, {1, 1000}}, 1);
    expectIndex(*index, {-1, {1, 1000}}, 2);
    expectIndex(*index, {0, {17, 1000}}, 2);
    expectIndex(*index, {1, {1, 1000}}, 3);
}

void crossTimeBaseWithoutRounding() {
    auto index = newIndex();
    append(*index, 0, {1, 1000});
    append(*index, 1, {1, 3});
    append(*index, 1, {1, 2});
    append(*index, 2, {1, 3});
    append(*index, 1, {1, 1});
    finish(*index);
    expectIndex(*index, {333, {1, 1000}}, 1);
    expectIndex(*index, {334, {1, 1000}}, 2);
    expectIndex(*index, {1, {2, 6}}, 1);
    expectIndex(*index, {1000, {1, 3000}}, 1);
    expectIndex(*index, {4999, {1, 10000}}, 2);
    expectIndex(*index, {1, {1, 2}}, 2);
    expectIndex(*index, {5001, {1, 10000}}, 3);
    expectIndex(*index, {667, {1, 1000}}, 4);
}

void extremeRationalRequests() {
    constexpr auto low = std::numeric_limits<std::int64_t>::min();
    constexpr auto high = std::numeric_limits<std::int64_t>::max();
    constexpr auto factor = std::numeric_limits<std::int32_t>::max();
    auto index = newIndex();
    append(*index, low, {1, 1});
    append(*index, -1, {1, 1});
    append(*index, 0, {1, 1});
    append(*index, high, {1, 1});
    finish(*index);
    expectIndex(*index, {low, {1, 1}}, 0);
    expectIndex(*index, {low + 1, {1, 1}}, 1);
    expectIndex(*index, {0, {factor, factor}}, 2);
    expectIndex(*index, {high, {1, 1}}, 3);
    expectError(media::frameAtOrAfter(*index, {high, {factor, 1}}), ErrorCode::TimestampUnreliable);

    // Fixed rational comparisons remain distinct even at int64 extremes.
    // The two positive starts differ by slightly more than four seconds;
    // decrementing the second source tick places the request between them.
    auto positive = newIndex();
    append(*positive, high, {factor, factor - 1});
    append(*positive, high, {factor - 2, factor - 3});
    finish(*positive);
    expectIndex(*positive, {high, {factor, factor - 1}}, 0);
    expectIndex(*positive, {high - 1, {factor - 2, factor - 3}}, 1);
    auto negative = newIndex();
    append(*negative, low, {factor - 2, factor - 3});
    append(*negative, low, {factor, factor - 1});
    finish(*negative);
    expectIndex(*negative, {low, {factor - 2, factor - 3}}, 0);
    expectIndex(*negative, {low + 1, {factor - 2, factor - 3}}, 1);
}

void completionAndEmptyGates() {
    for (const auto state : {media::IndexCompletion::Building, media::IndexCompletion::Cancelled,
                            media::IndexCompletion::Failed}) {
        auto index = newIndex();
        append(*index, 1000);
        if (state != media::IndexCompletion::Building) static_cast<void>(take(index->markIncomplete(state)));
        expectError(media::frameAtOrAfter(*index, {1000, {1, 1000}}), ErrorCode::TimestampUnreliable);
        check(index->completion() == state && index->count() == 1, "Rejected lookup changed index completion.");
    }
    auto empty = newIndex();
    expectError(media::frameAtOrAfter(*empty, {0, {1, 1000}}), ErrorCode::TimestampUnreliable);
    finish(*empty);
    expectError(media::frameAtOrAfter(*empty, {0, {1, 1000}}), ErrorCode::InvalidArgument);
}

void rejectAnySequenceAnomaly() {
    const std::array anomalous{key(1, 1000, 1000),
        key(1, {}, {}, {1, 1000}, TimestampQuality::Unavailable), key(1, 900, 900),
        key(1, 1100, 1100, {1, 1000}, TimestampQuality::Unreliable), key(1, 1100, 1101),
        key(1, 1, 1, {1, 1})};
    for (const auto& candidate : anomalous) {
        auto index = newIndex();
        append(*index, 1000);
        static_cast<void>(take(index->append(candidate, 7)));
        finish(*index);
        // Even a request matching the earlier reliable frame cannot hide a
        // later missing, duplicate, reversed, or otherwise unreliable start.
        expectError(media::frameAtOrAfter(*index, {1000, {1, 1000}}), ErrorCode::TimestampUnreliable);
    }
    auto bestEffort = newIndex();
    static_cast<void>(take(bestEffort->append(key(0, {}, 1000, {1, 1000}, TimestampQuality::BestEffort), 7)));
    finish(*bestEffort);
    expectIndex(*bestEffort, {1, {1, 1}}, 0);
}

void tailHintsAndInvalidTimeBases() {
    auto index = newIndex();
    append(*index, 1000, {1, 1000}, Timestamp{999999, {1, 1}});
    finish(*index);
    expectIndex(*index, {1000, {1, 1000}}, 0);
    expectError(media::frameAtOrAfter(*index, {1001, {1, 1000}}), ErrorCode::TimestampUnreliable);
    check(!take(index->record(0)).endExclusive, "Lookup used a duration hint to invent a final boundary.");
    constexpr std::array invalid{Rational{0, 1}, Rational{1, 0}, Rational{-1, 1}, Rational{1, -1},
        Rational{0, 0}, Rational{std::numeric_limits<std::int32_t>::min(), 1},
        Rational{1, std::numeric_limits<std::int32_t>::min()}};
    for (const auto base : invalid) expectError(media::frameAtOrAfter(*index, {0, base}), ErrorCode::InvalidArgument);
}

void pageCrossingsPreserveIndex() {
    const auto pageBytes = media::FrameIndexStore::pageAllocationBytes();
    auto index = newIndex({pageBytes * 2, 257});
    for (std::int64_t ticks = 0; ticks <= 256; ++ticks) append(*index, ticks);
    finish(*index);
    for (const FrameIndex target : {256U, 0U, 255U, 1U, 128U, 256U}) {
        expectIndex(*index, {static_cast<std::int64_t>(target), {1, 1000}}, target);
    }
    check(index->count() == 257 && index->allocatedBytes() == pageBytes * 2
        && index->completion() == media::IndexCompletion::Complete && !index->hasTimestampIssues(),
        "Repeated forward/backward lookups changed the accepted index or its page budget.");
    check(take(index->record(255)).endExclusive == Timestamp{256, {1, 1000}}
        && !take(index->record(256)).endExclusive, "Lookup changed an interior or final frame boundary.");
}

} // namespace

int main() {
    struct Test { std::string_view name; void (*run)(); };
    constexpr std::array tests{Test{"synthetic VFR ceil lookup", variableFrameStarts},
        Test{"negative raw timestamps and true zero", negativeStartsAndZero},
        Test{"cross-time-base lookup never rounds first", crossTimeBaseWithoutRounding},
        Test{"int64 extrema and wide rational comparisons", extremeRationalRequests},
        Test{"incomplete and empty index gates", completionAndEmptyGates},
        Test{"any sequence anomaly rejects time lookup", rejectAnySequenceAnomaly},
        Test{"unknown tail and invalid request time bases", tailHintsAndInvalidTimeBases},
        Test{"page crossings preserve accepted index state", pageCrossingsPreserveIndex}};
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
