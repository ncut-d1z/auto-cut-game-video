#pragma once

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <initializer_list>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace acgv::benchmark::json {

struct Value { std::string text{"null"}; };
inline Value null() { return {}; }
inline Value boolean(bool value) { return {value ? "true" : "false"}; }

// JSON is valid UTF-8. Invalid byte sequences in diagnostic strings are replaced
// one byte at a time by U+FFFD; input content identity is recorded independently
// by SHA-256. No locale-dependent conversion is applied to valid Unicode.
inline Value string(std::string_view input) {
    constexpr char hex[] = "0123456789abcdef";
    std::string output{"\""};
    for (std::size_t index = 0; index < input.size();) {
        const auto byte = static_cast<unsigned char>(input[index]);
        if (byte == '"' || byte == '\\') {
            output.push_back('\\'); output.push_back(static_cast<char>(byte)); ++index;
        } else if (byte < 0x20U) {
            output += "\\u00";
            output.push_back(hex[byte >> 4U]); output.push_back(hex[byte & 15U]); ++index;
        } else if (byte < 0x80U) {
            output.push_back(static_cast<char>(byte)); ++index;
        } else {
            std::size_t length = byte >= 0xc2U && byte <= 0xdfU ? 2U
                : byte >= 0xe0U && byte <= 0xefU ? 3U
                : byte >= 0xf0U && byte <= 0xf4U ? 4U : 0U;
            bool valid = length != 0 && length <= input.size() - index;
            for (std::size_t part = 1; valid && part < length; ++part) {
                const auto next = static_cast<unsigned char>(input[index + part]);
                valid = next >= 0x80U && next <= 0xbfU;
            }
            if (valid) {
                const auto second = static_cast<unsigned char>(input[index + 1]);
                valid = !(byte == 0xe0U && second < 0xa0U)
                    && !(byte == 0xedU && second >= 0xa0U)
                    && !(byte == 0xf0U && second < 0x90U)
                    && !(byte == 0xf4U && second >= 0x90U);
            }
            if (valid) { output.append(input.substr(index, length)); index += length; }
            else { output += "\\ufffd"; ++index; }
        }
    }
    output.push_back('"'); return {std::move(output)};
}
inline Value integer(std::int32_t value) { return {std::to_string(value)}; }
inline Value integer(std::uint32_t value) { return {std::to_string(value)}; }
template<class Integer> inline Value exact(Integer value) { return string(std::to_string(value)); }
template<class Integer> inline Value optionalExact(const std::optional<Integer>& value) {
    return value ? exact(*value) : null();
}
inline Value real(double value) {
    if (!std::isfinite(value)) return null();
    std::ostringstream stream;
    stream.imbue(std::locale::classic()); stream << std::setprecision(17) << value;
    return {stream.str()};
}
inline Value optionalReal(const std::optional<double>& value) {
    return value ? real(*value) : null();
}
inline Value array(const std::vector<Value>& values) {
    std::string output{"["}; bool first = true;
    for (const auto& value : values) {
        if (!first) output.push_back(',');
        first = false;
        output += value.text;
    }
    output.push_back(']'); return {std::move(output)};
}
inline Value object(std::initializer_list<std::pair<std::string_view, Value>> values) {
    std::string output{"{"}; bool first = true;
    for (const auto& [key, value] : values) {
        if (!first) output.push_back(',');
        first = false;
        output += string(key).text; output.push_back(':'); output += value.text;
    }
    output.push_back('}'); return {std::move(output)};
}

} // namespace acgv::benchmark::json
