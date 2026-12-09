#include "fixture.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct ArgumentError : std::runtime_error { using std::runtime_error::runtime_error; };

struct Options {
    std::filesystem::path outputDirectory;
    std::uint32_t frames{12};
};

struct Geometry {
    std::string_view fixtureId;
    std::int32_t width;
    std::int32_t height;
};

constexpr std::array geometries{
    Geometry{"R02", 1280, 720}, Geometry{"R05", 1920, 1080},
    Geometry{"R07", 2560, 1440}, Geometry{"R10", 3840, 2160},
    Geometry{"R14", 1001, 777}};

std::string utf8Path(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

std::string asciiArgument(const std::filesystem::path& argument) {
    std::string result;
    for (const auto value : argument.native()) {
        const auto code = static_cast<std::uint32_t>(value);
        if (code > 0x7fU) throw ArgumentError{"An option name or numeric value contains a non-ASCII character."};
        result.push_back(static_cast<char>(code));
    }
    return result;
}

std::string jsonString(std::string_view value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result{"\""};
    for (const char character : value) {
        const auto byte = static_cast<unsigned char>(character);
        if (character == '"' || character == '\\') {
            result.push_back('\\');
            result.push_back(character);
        } else if (byte < 0x20U) {
            result += "\\u00";
            result.push_back(digits[byte >> 4U]);
            result.push_back(digits[byte & 0x0fU]);
        } else {
            result.push_back(character);
        }
    }
    result.push_back('"');
    return result;
}

std::uint32_t parseFrames(const std::filesystem::path& argument) {
    const auto value = asciiArgument(argument);
    if (value.empty()) throw ArgumentError{"--frames requires a decimal integer in [1,16]."};
    std::uint32_t count = 0;
    for (const char character : value) {
        if (character < '0' || character > '9') throw ArgumentError{"--frames requires a decimal integer in [1,16]."};
        const auto digit = static_cast<std::uint32_t>(character - '0');
        if (count > (16U - digit) / 10U) throw ArgumentError{"--frames exceeds the authoring limit of 16."};
        count = count * 10U + digit;
    }
    if (count == 0) throw ArgumentError{"--frames must be at least one."};
    return count;
}

Options parseOptions(const std::vector<std::filesystem::path>& arguments) {
    Options result;
    bool haveOutput = false;
    bool haveFrames = false;
    for (std::size_t i = 1; i < arguments.size(); ++i) {
        const auto option = asciiArgument(arguments[i]);
        if (option != "--output-dir" && option != "--frames") throw ArgumentError{"Unsupported option; use --help."};
        if (i + 1U == arguments.size()) throw ArgumentError{"An option is missing its value."};
        const auto& value = arguments[++i];
        if (option == "--output-dir") {
            if (haveOutput || value.empty()) throw ArgumentError{"--output-dir must appear once with a nonempty new directory."};
            result.outputDirectory = value;
            haveOutput = true;
        } else {
            if (haveFrames) throw ArgumentError{"--frames must not be repeated."};
            result.frames = parseFrames(value);
            haveFrames = true;
        }
    }
    if (!haveOutput) throw ArgumentError{"--output-dir NEWDIR is required."};
    return result;
}

void printUsage() {
    std::cout << "Usage: acgv_bench_fixture --output-dir NEWDIR [--frames N]\n"
              << "       acgv_bench_fixture --help\n"
              << "N is a decimal integer in [1,16], default 12 per fixture.\n"
              << "Creates R02/R05/R07/R10/R14 FFV1 BGR fixtures and manifest.json.\n"
              << "NEWDIR must not exist, and its parent directory must exist.\n"
              << "Synthetic authoring only; not a performance or Windows 11 acceptance result.\n";
}

int generate(const Options& options) {
    // create_directory is the ownership boundary: an existing target, including
    // a symlink to one, is refused before writing any file inside it.
    if (!std::filesystem::create_directory(options.outputDirectory)) {
        throw std::runtime_error{"Refusing to reuse an existing output directory."};
    }
    try {
        std::ostringstream manifest;
        manifest << "{\n  \"schemaVersion\": 1,\n  \"generator\": \"acgv_bench_fixture\",\n"
                 << "  \"scope\": \"synthetic authoring truth; no benchmark or platform acceptance claim\",\n"
                 << "  \"framesPerFixture\": " << options.frames << ",\n"
                 << "  \"pixelTruth\": \"(frameIndex*29+x*3+y*5+channel*41)%256; B,G,R channels 0,1,2\",\n"
                 << "  \"fixtures\": [\n";
        for (std::size_t i = 0; i < geometries.size(); ++i) {
            const auto& geometry = geometries[i];
            const auto name = std::string{geometry.fixtureId} + "-" + std::to_string(geometry.width) + "x"
                + std::to_string(geometry.height) + "-ffv1.mkv";
            acgv::testmedia::FixtureSpec specification;
            specification.codec = acgv::testmedia::FixtureCodec::Ffv1Bgr;
            specification.width = geometry.width;
            specification.height = geometry.height;
            specification.ptsMs.clear();
            specification.ptsMs.reserve(options.frames);
            for (std::uint32_t frame = 0; frame < options.frames; ++frame) {
                specification.ptsMs.push_back(static_cast<std::int64_t>(frame) * 40);
            }
            specification.lastDurationMs = 40;
            std::cerr << "Authoring " << geometry.fixtureId << ' ' << geometry.width << 'x' << geometry.height
                      << ", " << options.frames << " frames.\n";
            const auto authored = acgv::testmedia::writeFixture(options.outputDirectory / name, specification, {4096, 16});
            if (authored.writtenPackets != options.frames || authored.expectedPts != specification.ptsMs
                || authored.timeBaseNum != 1 || authored.timeBaseDen != 1000 || authored.observedPacketReordering) {
                throw std::runtime_error{"Fixture muxer changed the registered frame-count/time-base authoring contract."};
            }
            const auto expectedBytes = static_cast<std::uint64_t>(geometry.width)
                * static_cast<std::uint64_t>(geometry.height) * 3U * options.frames;
            if (i != 0) manifest << ",\n";
            manifest << "    {\"fixtureId\": " << jsonString(geometry.fixtureId) << ", \"path\": " << jsonString(name)
                     << ", \"width\": " << geometry.width << ", \"height\": " << geometry.height
                     << ", \"frameCount\": " << options.frames << ", \"codec\": \"ffv1\", \"pixelFormat\": \"bgr0\", "
                     << "\"timeBase\": {\"num\": 1, \"den\": 1000}, \"pts\": [";
            for (std::size_t frame = 0; frame < specification.ptsMs.size(); ++frame) {
                if (frame != 0) manifest << ',';
                manifest << specification.ptsMs[frame];
            }
            manifest << "], \"lastDurationTicks\": 40, \"expectedBgrBytes\": " << expectedBytes << '}';
        }
        manifest << "\n  ],\n  \"complete\": true\n}\n";
        const auto content = manifest.str();
        const auto manifestPath = options.outputDirectory / "manifest.json";
        if (std::filesystem::exists(manifestPath)) throw std::runtime_error{"Refusing to overwrite an existing manifest."};
        std::ofstream output{manifestPath, std::ios::binary};
        if (!output) throw std::runtime_error{"Cannot create the fixture manifest."};
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        output.close();
        if (!output) throw std::runtime_error{"Cannot finish the fixture manifest."};
        // A complete manifest is emitted only after all five files and the
        // manifest have been closed successfully. Failures retain partial files.
        std::cout << content;
        if (!std::cout) throw std::runtime_error{"Cannot report the completed fixture manifest to stdout."};
        return 0;
    } catch (...) {
        std::cerr << "Generation did not complete successfully; output retained in "
                  << utf8Path(options.outputDirectory) << ".\n";
        throw;
    }
}

int run(const std::vector<std::filesystem::path>& arguments) {
    try {
        if (arguments.size() == 2 && asciiArgument(arguments[1]) == "--help") {
            printUsage();
            return 0;
        }
        return generate(parseOptions(arguments));
    } catch (const ArgumentError& error) {
        std::cerr << "Invalid fixture arguments: " << error.what() << '\n';
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "Fixture generation failed: " << error.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Fixture generation failed with an unknown exception.\n";
        return 1;
    }
}

template<class Character> int entryPoint(int argc, Character* argv[]) {
    try {
        std::vector<std::filesystem::path> arguments;
        arguments.reserve(static_cast<std::size_t>(argc));
        for (int i = 0; i < argc; ++i) arguments.emplace_back(argv[i]);
        return run(arguments);
    } catch (const std::exception& error) {
        std::cerr << "Cannot read fixture arguments: " << error.what() << '\n';
        return 2;
    } catch (...) {
        std::cerr << "Cannot read fixture arguments.\n";
        return 2;
    }
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) { return entryPoint(argc, argv); }
#else
int main(int argc, char* argv[]) { return entryPoint(argc, argv); }
#endif
