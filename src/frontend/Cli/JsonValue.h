// JsonValue: a small JSON reader for the front end's config files (SR-14, IF-06).
// Owner: frontend-dev.
//
// Portable C++17, no third-party library, never throws. Reads the whole document into
// a tree of values that remember their line and column, so a checker can name the
// field and where it is. Accepts what the plan's Configuration section allows on top
// of strict JSON: a UTF-8 byte order mark, and // and /* */ comments. Refuses
// duplicate member names, text after the document, more than 64 objects and arrays
// inside each other, and files
// over 1 MiB. Today used by srxr (launcher.json); ConfigLoader is meant to take it
// over when it lands in src/config.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace srxr::frontend::json {

enum class Type { Null, Bool, Number, String, Array, Object };
const char* toString(Type type);  // "null", "boolean", "number", "string", "array", "object"

struct Value {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    bool integer = false;  // a Number written without fraction or exponent
    std::string text;      // String: the decoded UTF-8; Number: as written
    std::vector<Value> items;                            // Array
    std::vector<std::pair<std::string, Value>> members;  // Object, in file order
    std::size_t line = 0;    // where the value starts, 1-based
    std::size_t column = 0;

    // The member with this name, or nullptr (Object only; names compare exactly).
    const Value* find(std::string_view name) const;
};

struct ParseResult {
    bool ok = false;
    Value value;
    std::string error;  // "line L column C: what", empty when ok
};

inline constexpr std::size_t kMaxDocumentBytes = 1024 * 1024;

ParseResult parse(std::string_view text);

}  // namespace srxr::frontend::json
