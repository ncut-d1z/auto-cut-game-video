#include "acgv/profile/json_document.hpp"

#include <cmath>
#include <cstdint>
#include <new>
#include <optional>
#include <utility>
#include <vector>

namespace acgv::profile {
namespace {

Error failure(ErrorCode code, std::string message, std::string path = {}) {
    auto error = makeError(code, std::move(message));
    error.fieldPath = std::move(path);
    return error;
}

bool validUtf8(std::string_view text) {
    for (std::size_t index = 0; index < text.size();) {
        const auto first = static_cast<unsigned char>(text[index]);
        if (first < 0x80U) { ++index; continue; }
        const std::size_t length = first >= 0xc2U && first <= 0xdfU ? 2U
            : first >= 0xe0U && first <= 0xefU ? 3U
            : first >= 0xf0U && first <= 0xf4U ? 4U : 0U;
        if (length == 0 || length > text.size() - index) return false;
        for (std::size_t offset = 1; offset < length; ++offset) {
            const auto part = static_cast<unsigned char>(text[index + offset]);
            if (part < 0x80U || part > 0xbfU) return false;
        }
        const auto second = static_cast<unsigned char>(text[index + 1]);
        if ((first == 0xe0U && second < 0xa0U) || (first == 0xedU && second >= 0xa0U)
            || (first == 0xf0U && second < 0x90U) || (first == 0xf4U && second >= 0x90U)) return false;
        index += length;
    }
    return true;
}

std::string pointerPart(std::string_view value) {
    std::string escaped;
    for (const char character : value) {
        if (character == '~') escaped += "~0";
        else if (character == '/') escaped += "~1";
        else escaped.push_back(character);
    }
    return escaped;
}

struct Budget {
    JsonLimits limits;
    std::size_t nodes{};
    std::size_t strings{};
    std::optional<Error> error{};

    bool reject(ErrorCode code, std::string message, std::string path) {
        if (!error) error = failure(code, std::move(message), std::move(path));
        return false;
    }
    bool node(std::size_t depth, const std::string& path) {
        if (depth > limits.maxDepth)
            return reject(ErrorCode::ResourceExhausted, "JSON nesting depth exceeds its budget.", path);
        if (nodes >= limits.maxNodes)
            return reject(ErrorCode::ResourceExhausted, "JSON value count exceeds its budget.", path);
        ++nodes;
        return true;
    }
    bool string(std::string_view value, const std::string& path) {
        if (!validUtf8(value)) return reject(ErrorCode::InvalidConfig, "JSON string contains invalid UTF-8.", path);
        if (value.size() > limits.maxStringBytes || value.size() > limits.maxTotalStringBytes - strings)
            return reject(ErrorCode::ResourceExhausted, "Decoded JSON string bytes exceed their budget.", path);
        strings += value.size();
        return true;
    }
};

class StrictSax final : public nlohmann::json_sax<Json> {
public:
    explicit StrictSax(JsonLimits limits) : budget_{limits, 0, 0, {}} {}
    bool null() override { return scalar(Json(nullptr)); }
    bool boolean(bool value) override { return scalar(Json(value)); }
    bool number_integer(number_integer_t value) override { return scalar(Json(value)); }
    bool number_unsigned(number_unsigned_t value) override { return scalar(Json(value)); }
    bool number_float(number_float_t value, const string_t& token) override {
        const auto path = nextPath();
        if (token.find_first_of(".eE") == std::string::npos)
            return budget_.reject(ErrorCode::InvalidConfig,
                "JSON integer token exceeds the exact signed/unsigned 64-bit range.", path);
        if (!std::isfinite(value))
            return budget_.reject(ErrorCode::InvalidConfig, "JSON floating value must be finite.", path);
        if (value == 0.0) {
            for (const char character : token) {
                if (character == 'e' || character == 'E') break;
                if (character >= '1' && character <= '9')
                    return budget_.reject(ErrorCode::InvalidConfig,
                        "Nonzero JSON floating token underflows binary64 to zero.", path);
            }
        }
        return scalar(Json(value));
    }
    bool string(string_t& value) override {
        if (!budget_.string(value, nextPath())) return false;
        return scalar(Json(std::move(value)));
    }
    bool binary(binary_t&) override {
        return budget_.reject(ErrorCode::InvalidConfig, "Binary values are not accepted in JSON text.", nextPath());
    }
    bool start_object(std::size_t) override { return start(Json::object()); }
    bool key(string_t& value) override {
        if (frames_.empty() || !frames_.back().value.is_object() || frames_.back().key)
            return budget_.reject(ErrorCode::InvalidConfig, "Invalid JSON object state.", currentPath());
        const auto path = currentPath() + "/" + pointerPart(value);
        if (!budget_.string(value, path)) return false;
        if (frames_.back().value.contains(value))
            return budget_.reject(ErrorCode::InvalidConfig, "Duplicate decoded JSON object key.", path);
        frames_.back().key = std::move(value);
        return true;
    }
    bool end_object() override { return end(true); }
    bool start_array(std::size_t) override { return start(Json::array()); }
    bool end_array() override { return end(false); }
    bool parse_error(std::size_t position, const std::string&, const Json::exception& exception) override {
        if (!budget_.error) {
            budget_.error = failure(ErrorCode::InvalidConfig,
                "Invalid JSON syntax or numeric representation at byte " + std::to_string(position) + ".", nextPath());
            budget_.error->library = "nlohmann-json";
            budget_.error->libraryCode = exception.id;
        }
        return false;
    }
    [[nodiscard]] Result<Json> finish(bool parsed) {
        if (budget_.error) return *budget_.error;
        if (!parsed || !present_ || !frames_.empty())
            return failure(ErrorCode::InvalidConfig, "JSON document is incomplete.");
        return std::move(root_);
    }
private:
    struct Frame {
        Json value;
        std::optional<std::string> key;
        std::string component;
    };
    std::string currentPath() const {
        std::string path;
        for (std::size_t index = 1; index < frames_.size(); ++index)
            path += "/" + pointerPart(frames_[index].component);
        return path;
    }
    std::string nextComponent() const {
        if (frames_.empty()) return {};
        const auto& parent = frames_.back();
        return parent.value.is_object() ? parent.key.value_or("") : std::to_string(parent.value.size());
    }
    std::string nextPath() const {
        return frames_.empty() ? std::string{} : currentPath() + "/" + pointerPart(nextComponent());
    }
    bool attach(Json value) {
        if (frames_.empty()) {
            if (present_) return budget_.reject(ErrorCode::InvalidConfig, "Multiple JSON root values.", {});
            root_ = std::move(value); present_ = true;
        } else if (frames_.back().value.is_array()) {
            frames_.back().value.push_back(std::move(value));
        } else {
            auto& parent = frames_.back();
            if (!parent.key) return budget_.reject(ErrorCode::InvalidConfig, "Missing JSON object key.", currentPath());
            parent.value.emplace(std::move(*parent.key), std::move(value)); parent.key.reset();
        }
        return true;
    }
    bool scalar(Json value) {
        return budget_.node(frames_.size() + 1, nextPath()) && attach(std::move(value));
    }
    bool start(Json value) {
        if (!budget_.node(frames_.size() + 1, nextPath())) return false;
        auto component = nextComponent();
        frames_.push_back(Frame{std::move(value), {}, std::move(component)});
        return true;
    }
    bool end(bool object) {
        if (frames_.empty() || frames_.back().value.is_object() != object || frames_.back().key)
            return budget_.reject(ErrorCode::InvalidConfig, "Invalid JSON container terminator.", currentPath());
        auto value = std::move(frames_.back().value); frames_.pop_back();
        return attach(std::move(value));
    }
    Budget budget_;
    std::vector<Frame> frames_;
    Json root_;
    bool present_{false};
};

class CanonicalWriter {
public:
    explicit CanonicalWriter(JsonLimits limits) : budget_{limits, 0, 0, {}} {}
    Result<std::string> write(const Json& root) {
        frames_.push_back(Frame{&root, {}, false, true, 0, {}});
        while (!frames_.empty() && !budget_.error) {
            auto& frame = frames_.back(); const auto& value = *frame.value;
            if (!frame.entered) {
                if (!budget_.node(frames_.size(), currentPath())) break;
                if (value.is_string()) {
                    const auto& text = value.get_ref<const Json::string_t&>();
                    if (!budget_.string(text, currentPath()) || !quoted(text)) break;
                    frames_.pop_back(); continue;
                }
                if (value.is_number_float()) {
                    const auto number = value.get<Json::number_float_t>();
                    if (!std::isfinite(number)) {
                        budget_.reject(ErrorCode::InvalidConfig, "JSON floating value must be finite.", currentPath()); break;
                    }
                    if (!append(Json(number == 0.0 ? 0.0 : number).dump())) break;
                    frames_.pop_back(); continue;
                }
                if (value.is_null() || value.is_boolean() || value.is_number_integer() || value.is_number_unsigned()) {
                    if (!append(value.dump())) break;
                    frames_.pop_back(); continue;
                }
                if (!value.is_object() && !value.is_array()) {
                    budget_.reject(ErrorCode::InvalidConfig, "Value is not an ordinary JSON type.", currentPath()); break;
                }
                if (!append(value.is_object() ? "{" : "[")) break;
                frame.iterator = value.cbegin(); frame.entered = true;
            }
            if (frame.iterator == value.cend()) {
                if (!append(value.is_object() ? "}" : "]")) break;
                frames_.pop_back(); continue;
            }
            const auto child = frame.iterator++;
            if (!frame.first && !append(",")) break;
            frame.first = false;
            std::string component;
            if (value.is_object()) {
                component = child.key();
                // Validate before incorporating a potentially invalid key in a diagnostic pointer.
                if (!budget_.string(component, currentPath()) || !quoted(component) || !append(":")) break;
            } else component = std::to_string(frame.index++);
            frames_.push_back(Frame{&child.value(), {}, false, true, 0, std::move(component)});
        }
        if (budget_.error) return *budget_.error;
        return std::move(output_);
    }
private:
    struct Frame {
        const Json* value;
        Json::const_iterator iterator;
        bool entered;
        bool first;
        std::size_t index;
        std::string component;
    };
    std::string currentPath() const {
        std::string path;
        for (std::size_t index = 1; index < frames_.size(); ++index)
            path += "/" + pointerPart(frames_[index].component);
        return path;
    }
    bool append(std::string_view text) {
        if (text.size() > budget_.limits.maxInputBytes - output_.size())
            return budget_.reject(ErrorCode::ResourceExhausted, "Canonical JSON output exceeds its byte budget.", currentPath());
        output_.append(text); return true;
    }
    bool quoted(std::string_view text) {
        constexpr char hex[] = "0123456789abcdef";
        if (!append("\"")) return false;
        for (const char character : text) {
            const auto byte = static_cast<unsigned char>(character);
            if (character == '"') { if (!append("\\\"")) return false; }
            else if (character == '\\') { if (!append("\\\\")) return false; }
            else if (character == '\b') { if (!append("\\b")) return false; }
            else if (character == '\f') { if (!append("\\f")) return false; }
            else if (character == '\n') { if (!append("\\n")) return false; }
            else if (character == '\r') { if (!append("\\r")) return false; }
            else if (character == '\t') { if (!append("\\t")) return false; }
            else if (byte < 0x20U) {
                const char escape[]{'\\', 'u', '0', '0', hex[byte >> 4U], hex[byte & 15U]};
                if (!append(std::string_view{escape, sizeof(escape)})) return false;
            } else if (!append(std::string_view{&character, 1})) return false;
        }
        return append("\"");
    }
    Budget budget_;
    std::vector<Frame> frames_;
    std::string output_;
};

} // namespace

Result<Json> parseJsonDocument(std::string_view input, JsonLimits limits) {
    try {
        if (input.size() > limits.maxInputBytes)
            return failure(ErrorCode::ResourceExhausted, "JSON input exceeds its byte budget.");
        if (input.find('\0') != std::string_view::npos)
            return failure(ErrorCode::InvalidConfig, "Unescaped NUL byte is not permitted in JSON text.");
        if (!validUtf8(input)) return failure(ErrorCode::InvalidConfig, "JSON text contains invalid UTF-8.");
        StrictSax sax{limits};
        const bool parsed = Json::sax_parse(input.begin(), input.end(), &sax, Json::input_format_t::json,
                                             true, false);
        return sax.finish(parsed);
    } catch (const std::bad_alloc&) {
        return failure(ErrorCode::ResourceExhausted, "Unable to allocate the bounded JSON document.");
    } catch (const Json::exception& error) {
        auto result = failure(ErrorCode::InvalidConfig, "JSON library rejected the document.");
        result.library = "nlohmann-json"; result.libraryCode = error.id; return result;
    }
}

Result<std::string> canonicalJsonDocument(const Json& value, JsonLimits limits) {
    try {
        return CanonicalWriter{limits}.write(value);
    } catch (const std::bad_alloc&) {
        return failure(ErrorCode::ResourceExhausted, "Unable to allocate canonical JSON output.");
    } catch (const Json::exception& error) {
        auto result = failure(ErrorCode::InvalidConfig, "JSON library rejected canonical serialization.");
        result.library = "nlohmann-json"; result.libraryCode = error.id; return result;
    }
}

} // namespace acgv::profile
