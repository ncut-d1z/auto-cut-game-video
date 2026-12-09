#include "acgv/profile/json_document.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using acgv::ErrorCode;
using acgv::profile::Json;
using acgv::profile::JsonLimits;
using acgv::profile::canonicalJsonDocument;
using acgv::profile::parseJsonDocument;

void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

template<class T>
T value(acgv::Result<T> result) {
    if (const auto* error = acgv::errorIf(result))
        throw std::runtime_error(error->message + " at " + error->fieldPath.value_or("<absent>"));
    return std::get<T>(std::move(result));
}

template<class T>
void error(const acgv::Result<T>& result, ErrorCode code,
    std::string_view path, std::string_view message) {
    const auto* actual = acgv::errorIf(result);
    require(actual != nullptr, message);
    require(actual->code == code, "Unexpected error code.");
    require(actual->fieldPath.has_value() && *actual->fieldPath == path, "Unexpected JSON Pointer diagnostic.");
}

void validValuesAndCanonicalOrder() {
    const auto document = value(parseJsonDocument(
        R"({"z":null,"extensions":{"z":[true,false,null,"游戏🎮",1.0],"a":{"b":2,"a":1}},"a":"\/\"\\\b\f\n\r\t\u0000"})"));
    require(document.at("z").is_null(), "JSON null must remain null.");
    const auto& extension = document.at("extensions").at("z");
    require(extension.at(0).is_boolean() && extension.at(1).is_boolean(), "Boolean types must remain boolean.");
    require(extension.at(2).is_null(), "Nested null must remain null.");
    require(extension.at(4).is_number_float(), "Floating type must remain floating.");
    const auto canonical = value(canonicalJsonDocument(document));
    require(canonical == R"({"a":"/\"\\\b\f\n\r\t\u0000","extensions":{"a":{"a":1,"b":2},"z":[true,false,null,"游戏🎮",1.0]},"z":null})",
        "Canonical object order, escaping, or array order changed.");
    require(value(parseJsonDocument(canonical)) == document, "Unknown extension DOM must survive round-trip.");
    require(value(canonicalJsonDocument(value(parseJsonDocument("  \r\n [3,2,1] \t")))) == "[3,2,1]",
        "JSON whitespace must not change values.");
    require(value(parseJsonDocument(R"("\ud83c\udfae")")) == Json("🎮"), "Surrogate pairs must decode to UTF-8.");
    require(value(parseJsonDocument(R"("\u0000")")).get<std::string>() == std::string(1, '\0'),
        "Escaped U+0000 must be retained as a string byte.");
}

void syntaxAndUtf8() {
    const std::vector<std::string> malformed{
        "", " ", "[", "{", "[1,]", "{\"a\":1,}", "{a:1}", "true false", "null trailing",
        "// comment\nnull", "/* comment */ null", "01", "+1", ".1", "1.", "NaN", "Infinity",
        "\"line\nfeed\"", R"("\ud800")", R"("\udc00")", R"("\ud800\u0041")",
        std::string("null\0false", 10), std::string("[1,\0 2]", 7),
        std::string("\"\xc0\xaf\"", 4), std::string("\"\xe0\x80\xaf\"", 5),
        std::string("\"\xed\xa0\x80\"", 5), std::string("\"\xf4\x90\x80\x80\"", 6),
        std::string("\"\xf0\x90\x80\"", 5), std::string("\"\x80\"", 3)
    };
    for (const auto& text : malformed) {
        const auto result = parseJsonDocument(text);
        const auto* actual = acgv::errorIf(result);
        require(actual && actual->code == ErrorCode::InvalidConfig && actual->fieldPath.has_value(),
            "Malformed JSON or invalid UTF-8 must fail with a diagnostic path.");
    }
    const auto validUnicode = value(parseJsonDocument("\"\xc2\x80\xe0\xa0\x80\xed\x9f\xbf\xf4\x8f\xbf\xbf\""));
    require(value(canonicalJsonDocument(validUnicode)) == "\"\xc2\x80\xe0\xa0\x80\xed\x9f\xbf\xf4\x8f\xbf\xbf\"",
        "Valid UTF-8 boundary code points must survive serialization.");
}

void duplicateKeysAndPaths() {
    error(parseJsonDocument(R"({"id":1,"id":2})"), ErrorCode::InvalidConfig, "/id", "Duplicate root key accepted.");
    error(parseJsonDocument(R"({"a":1,"\u0061":2})"), ErrorCode::InvalidConfig, "/a", "Escaped duplicate key accepted.");
    error(parseJsonDocument(R"({"templates":[{"id":"a","id":"b"}]})"), ErrorCode::InvalidConfig,
        "/templates/0/id", "Nested duplicate key accepted.");
    error(parseJsonDocument(R"({"a/b":{"~x":null,"~x":null}})"), ErrorCode::InvalidConfig,
        "/a~1b/~0x", "JSON Pointer must escape slash and tilde.");
    error(parseJsonDocument(R"({"":{"":0,"":1}})"), ErrorCode::InvalidConfig, "//", "Empty keys need exact pointer paths.");
    require(value(parseJsonDocument(R"({"first":{"id":1},"second":{"id":2}})"))
        .at("second").at("id") == 2, "Same key in different objects must be accepted.");
}

void numericBoundaries() {
    const auto document = value(parseJsonDocument(
        "[-9223372036854775808,18446744073709551615,9007199254740993,1,1.0,-0.0,0e9999,5e-324]"));
    require(document.at(0).is_number_integer() && document.at(0).get<std::int64_t>() == std::numeric_limits<std::int64_t>::min(),
        "Minimum signed integer lost precision.");
    require(document.at(1).is_number_unsigned() && document.at(1).get<std::uint64_t>() == std::numeric_limits<std::uint64_t>::max(),
        "Maximum unsigned integer lost precision.");
    require(document.at(2).get<std::uint64_t>() == UINT64_C(9007199254740993), "Integer above binary64 exact range lost precision.");
    require(document.at(3).is_number_integer() && document.at(4).is_number_float(), "Integer and float representations collapsed.");
    require(std::signbit(document.at(5).get<double>()), "Input negative floating zero should remain in the DOM.");
    const auto serialized = value(canonicalJsonDocument(document));
    require(serialized == "[-9223372036854775808,18446744073709551615,9007199254740993,1,1.0,0.0,0.0,5e-324]",
        "Canonical numeric output differs from pinned v1 semantics.");
    require(std::signbit(document.at(5).get<double>()), "Serialization must not mutate floating negative zero.");
    for (const auto* token : {"18446744073709551616", "-9223372036854775809", "1e309", "-1e309", "1e-9999", "-1e-9999"})
        error(parseJsonDocument(token), ErrorCode::InvalidConfig, "", "Unrepresentable number accepted.");
    error(parseJsonDocument(R"({"x":[0,18446744073709551616]})"), ErrorCode::InvalidConfig,
        "/x/1", "Integer overflow must identify its array element.");
    error(parseJsonDocument(R"({"x":1e309})"), ErrorCode::InvalidConfig, "/x", "Floating overflow must identify its field.");
}

void admissionBudgets() {
    JsonLimits limits;
    limits.maxInputBytes = 5;
    require(acgv::isSuccess(parseJsonDocument("[1,2]", limits)), "Exact input-byte limit rejected.");
    limits.maxInputBytes = 4;
    error(parseJsonDocument("[1,2]", limits), ErrorCode::ResourceExhausted, "", "Input-byte overflow accepted.");

    limits = {};
    limits.maxNodes = 3;
    require(acgv::isSuccess(parseJsonDocument("[1,2]", limits)), "Exact node limit rejected.");
    limits.maxNodes = 2;
    error(parseJsonDocument("[1,2]", limits), ErrorCode::ResourceExhausted, "/1", "Node overflow accepted.");
    error(canonicalJsonDocument(Json::array({1, 2}), limits), ErrorCode::ResourceExhausted, "/1",
        "Canonical node overflow accepted.");
    limits.maxNodes = 0;
    error(parseJsonDocument("null", limits), ErrorCode::ResourceExhausted, "", "Zero node budget accepted a value.");

    limits = {};
    limits.maxDepth = 2;
    require(acgv::isSuccess(parseJsonDocument("[{}]", limits)), "Exact depth limit rejected.");
    error(parseJsonDocument(R"([{"a":1}])", limits), ErrorCode::ResourceExhausted, "/0/a", "Depth overflow accepted.");
    error(canonicalJsonDocument(Json::array({Json{{"a", 1}}}), limits), ErrorCode::ResourceExhausted,
        "/0/a", "Canonical depth overflow accepted.");
    limits.maxDepth = 0;
    error(canonicalJsonDocument(Json(nullptr), limits), ErrorCode::ResourceExhausted, "", "Zero canonical depth accepted a value.");

    limits = {};
    limits.maxStringBytes = 1;
    require(acgv::isSuccess(parseJsonDocument(R"("\u0041")", limits)), "String budget must count decoded bytes.");
    error(parseJsonDocument(R"({"a":"bc"})", limits), ErrorCode::ResourceExhausted, "/a", "Individual string overflow accepted.");
    error(parseJsonDocument(R"({"ab":0})", limits), ErrorCode::ResourceExhausted, "/ab", "Object key string overflow accepted.");
    limits.maxStringBytes = 2;
    limits.maxTotalStringBytes = 3;
    require(acgv::isSuccess(parseJsonDocument(R"({"a":"bc"})", limits)), "Exact total string budget rejected.");
    require(acgv::isSuccess(canonicalJsonDocument(Json{{"a", "bc"}}, limits)), "Exact canonical string budget rejected.");
    limits.maxTotalStringBytes = 2;
    error(parseJsonDocument(R"({"a":"bc"})", limits), ErrorCode::ResourceExhausted, "/a", "Total string overflow accepted.");
    error(canonicalJsonDocument(Json{{"a", "bc"}}, limits), ErrorCode::ResourceExhausted, "/a", "Canonical total string overflow accepted.");
    limits.maxStringBytes = 0;
    limits.maxTotalStringBytes = 0;
    require(acgv::isSuccess(parseJsonDocument(R"("")", limits)), "Empty string should fit a zero string-byte budget.");

    limits = {};
    limits.maxInputBytes = 8;
    const auto zeroString = Json(std::string(1, '\0'));
    require(value(canonicalJsonDocument(zeroString, limits)) == R"("\u0000")", "Exact escaped output-byte budget rejected.");
    limits.maxInputBytes = 7;
    error(canonicalJsonDocument(zeroString, limits), ErrorCode::ResourceExhausted, "", "Escaped output exceeded its byte budget.");

    std::string deep(400, '['); deep += '0'; deep += std::string(400, ']');
    const auto bounded = parseJsonDocument(deep);
    require(acgv::errorIf(bounded) && acgv::errorIf(bounded)->code == ErrorCode::ResourceExhausted,
        "Hostile deep nesting must stop at the admission depth.");
}

void invalidDomAndPointerDiagnostics() {
    for (const double number : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
             -std::numeric_limits<double>::infinity()})
        error(canonicalJsonDocument(Json{{"number", number}}), ErrorCode::InvalidConfig, "/number", "Nonfinite DOM number accepted.");
    error(canonicalJsonDocument(Json{{"text", std::string("\xed\xa0\x80", 3)}}), ErrorCode::InvalidConfig,
        "/text", "Invalid UTF-8 DOM value accepted.");
    error(canonicalJsonDocument(Json{{std::string("\x80", 1), 1}}), ErrorCode::InvalidConfig,
        "", "Invalid UTF-8 DOM key accepted.");
    error(canonicalJsonDocument(Json::binary({0, 1, 2})), ErrorCode::InvalidConfig, "", "Binary DOM accepted as ordinary JSON.");
    error(canonicalJsonDocument(Json(Json::value_t::discarded)), ErrorCode::InvalidConfig, "", "Discarded DOM accepted as ordinary JSON.");
    error(canonicalJsonDocument(Json{{"a/b", Json{{"~x", std::numeric_limits<double>::infinity()}}}}),
        ErrorCode::InvalidConfig, "/a~1b/~0x", "Canonical JSON Pointer escaped incorrectly.");
}

void mixedTreeRoundTrips() {
    for (std::uint64_t index = 0; index < 256; ++index) {
        const Json original{
            {"extensions", {{"integer", UINT64_C(9007199254740993) + index},
                {"float", static_cast<double>(index) / 8.0}, {"flag", index % 2 == 0},
                {"text", std::string(static_cast<std::size_t>(index % 9), '\0') + "扩展/~"}}},
            {"items", Json::array({nullptr, index, Json::object(), Json::array()})}
        };
        const auto canonical = value(canonicalJsonDocument(original));
        const auto reparsed = value(parseJsonDocument(canonical));
        require(reparsed == original, "Mixed extension tree did not round-trip.");
        require(reparsed.at("extensions").at("float").is_number_float(), "Round-trip lost floating type.");
        require(value(canonicalJsonDocument(reparsed)) == canonical, "Canonical output is not idempotent.");
    }
}
} // namespace

int main() {
    try {
        validValuesAndCanonicalOrder();
        syntaxAndUtf8();
        duplicateKeysAndPaths();
        numericBoundaries();
        admissionBudgets();
        invalidDomAndPointerDiagnostics();
        mixedTreeRoundTrips();
        std::cout << "JSON document: 7 test groups passed (including 256 mixed-tree round-trips).\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "JSON document test failed: " << exception.what() << '\n';
        return 1;
    }
}
