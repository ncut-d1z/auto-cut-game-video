#pragma once

#include "acgv/media/probe.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace acgv::testmedia {

inline std::size_t checks = 0;

inline void check(bool condition, const std::string& message) {
    ++checks;
    if (!condition) {
        throw std::runtime_error{message};
    }
}

template<class T>
T take(Result<T> result, const char* operation) {
    if (const auto* error = errorIf(result)) {
        throw std::runtime_error{std::string{operation} + ": " + error->message};
    }
    return std::get<T>(std::move(result));
}

template<class T>
void expectError(const Result<T>& result, ErrorCode code, const char* operation) {
    const auto* error = errorIf(result);
    check(error != nullptr, std::string{operation} + " unexpectedly succeeded.");
    check(error->code == code, std::string{operation} + " returned a different error: " + error->message);
}

class TestDirectory {
public:
    TestDirectory() {
        const auto token = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto parent = std::filesystem::temp_directory_path();
        for (int attempt = 0; attempt < 100; ++attempt) {
            path_ = parent / ("acgv-media-tests-" + std::to_string(token) + "-" + std::to_string(attempt));
            if (std::filesystem::create_directory(path_)) {
                return;
            }
        }
        throw std::runtime_error{"Cannot create a unique media test directory."};
    }
    ~TestDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }
    TestDirectory(const TestDirectory&) = delete;
    TestDirectory& operator=(const TestDirectory&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

inline media::SourceSpec sourceFor(const std::filesystem::path& path) {
    return {path, take(SourceId::parse("synthetic-source"), "source ID"), TimelineRevision{7}};
}

inline std::vector<std::uint8_t> fileBytes(const std::filesystem::path& path) {
    std::ifstream input{path, std::ios::binary};
    check(input.is_open(), "Could not read synthetic source bytes.");
    std::vector<std::uint8_t> result;
    for (std::istreambuf_iterator<char> next{input}, end; next != end; ++next) {
        result.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(*next)));
    }
    check(!input.bad(), "Could not finish reading synthetic source bytes.");
    return result;
}

class TestRun {
public:
    template<class Callable>
    void group(const char* name, Callable&& test) {
        try {
            std::forward<Callable>(test)();
            ++passed_;
            std::cout << "[PASS] " << name << '\n';
        } catch (const std::exception& error) {
            ++failed_;
            std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
        }
    }

    int finish() const {
        std::cout << "Media test groups: " << passed_ << " passed, " << failed_
                  << " failed; " << checks << " checks.\n";
        return failed_ == 0 ? 0 : 1;
    }

private:
    std::size_t passed_{0};
    std::size_t failed_{0};
};

} // namespace acgv::testmedia
