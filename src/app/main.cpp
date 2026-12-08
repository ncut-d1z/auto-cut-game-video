#include "acgv/core/time.hpp"

#include <compare>
#include <exception>
#include <iostream>
#include <string_view>
#include <variant>

namespace {

constexpr std::string_view buildScope() noexcept {
#ifdef ACGV_PORTABLE_DEV
    return "portable developer validation (not Windows 11 acceptance)";
#else
    return "native Windows engineering bootstrap (not the finished GUI)";
#endif
}

int selfCheck() {
    // Exercise the real core library: a frame timestamp in a 90 kHz clock
    // must compare equal to one second in a millisecond clock.
    const auto comparison = acgv::compareTimestamps({90'000, {1, 90'000}},
                                                   {1'000, {1, 1'000}});
    if (!std::holds_alternative<std::strong_ordering>(comparison) ||
        std::get<std::strong_ordering>(comparison) != std::strong_ordering::equal) {
        std::cerr << "Core timestamp comparison self-check failed.\n";
        return 1;
    }

    // Pre-roll can be negative: floor(-1/3 seconds) in milliseconds is -334.
    const auto converted = acgv::rescaleTimestamp({-1, {1, 3}}, {1, 1'000},
                                                 acgv::Rounding::Floor);
    if (!std::holds_alternative<acgv::Timestamp>(converted) ||
        std::get<acgv::Timestamp>(converted).ticks != -334) {
        std::cerr << "Core timestamp rescaling self-check failed.\n";
        return 1;
    }
    std::cout << "Core startup self-check passed. Scope: " << buildScope() << ".\n";
    return 0;
}

void printUsage() {
    std::cout << "Usage: acgv_bootstrap [--version | --self-check | --help]\n"
              << "Scope: " << buildScope() << ".\n"
              << "This diagnostic does not import, analyze, or export recordings.\n";
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        if (argc == 1 || (argc == 2 && std::string_view{argv[1]} == "--help")) {
            printUsage();
            return 0;
        }
        if (argc == 2 && std::string_view{argv[1]} == "--version") {
            std::cout << "acgv_bootstrap " << ACGV_PROJECT_VERSION << '\n'
                      << "Scope: " << buildScope() << ".\n";
            return 0;
        }
        if (argc == 2 && std::string_view{argv[1]} == "--self-check") {
            return selfCheck();
        }
        std::cerr << "Unsupported arguments. Use --help.\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "Bootstrap failed: " << error.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Bootstrap failed with an unknown exception.\n";
        return 1;
    }
}
