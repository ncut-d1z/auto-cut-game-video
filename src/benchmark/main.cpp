#include "acgv/benchmark/probe_decode.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <iostream>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> interrupted{false};
extern "C" void onSignal(int) { interrupted.store(true, std::memory_order_relaxed); }
int run(const std::vector<std::string>& arguments) {
    if (arguments.size() == 1 && (arguments.front() == "--help" || arguments.front() == "-h")) {
        std::cout << acgv::benchmark::probeDecodeUsage(); return 0;
    }
    auto parsed = acgv::benchmark::parseProbeDecodeArguments(arguments);
    if (const auto* error = acgv::errorIf(parsed)) {
        std::cerr << error->message << '\n' << acgv::benchmark::probeDecodeUsage(); return 2;
    }
    std::signal(SIGINT, onSignal); std::signal(SIGTERM, onSignal);
    std::stop_source cancellation;
    std::mutex mutex; std::condition_variable_any wake;
    std::jthread signalWatcher{[&](std::stop_token stop) {
        std::unique_lock lock{mutex};
        while (!stop.stop_requested()) {
            wake.wait_for(lock, stop, std::chrono::milliseconds{25}, [] { return false; });
            if (interrupted.load(std::memory_order_relaxed)) { cancellation.request_stop(); break; }
        }
    }};
    const auto& options = std::get<acgv::benchmark::ProbeDecodeOptions>(parsed);
    const auto result = acgv::benchmark::runProbeDecodeBenchmark(options, cancellation.get_token());
    signalWatcher.request_stop(); wake.notify_all();
    if (const auto* error = acgv::errorIf(result)) {
        std::cerr << error->message << "\nAny created output directory and partial evidence were retained.\n";
        return error->code == acgv::ErrorCode::Cancelled ? 130 : 1;
    }
    std::cout << "probe-decode completed; batch.json and every run/resource record are in the requested output directory.\n";
    return 0;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    try {
        std::vector<std::string> arguments;
        for (int index = 1; index < argc; ++index) {
            const auto length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[index], -1,
                                                    nullptr, 0, nullptr, nullptr);
            if (length <= 0) { std::cerr << "Invalid Unicode argument.\n"; return 2; }
            std::string argument(static_cast<std::size_t>(length), '\0');
            if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[index], -1,
                                   argument.data(), length, nullptr, nullptr) != length) {
                std::cerr << "Cannot convert Unicode argument.\n"; return 2;
            }
            argument.pop_back(); arguments.push_back(std::move(argument));
        }
        return run(arguments);
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
#else
int main(int argc, char* argv[]) {
    try {
        std::vector<std::string> arguments;
        for (int index = 1; index < argc; ++index) arguments.emplace_back(argv[index]);
        return run(arguments);
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
#endif
