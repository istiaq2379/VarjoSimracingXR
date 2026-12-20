// JsonValue: the small JSON reader and writer behind every config file (SR-14, IF-06).
// Owner: frontend-dev. Part of srxr_config (src/config).
//
// Portable C++17, no third-party library, never throws. Reads the whole document into
// a tree of values that remember their line and column, so a checker (JsonSchema,
// RigConfig) can name the field and where it is. Accepts what the plan's Configuration
// section allows on top of strict JSON: a UTF-8 byte order mark, and // and /* */
// comments. Refuses duplicate member names, text after the document, numbers too large
// for a double, more than 64 objects and arrays inside each other, and files over
// 1 MiB. Used by ConfigLoader for every config file and by srxr for launcher.json.
//
// write() turns a tree back into text (two-space indent, members in order, no
// comments). Numbers are written with the fewest digits that read back as the same
// double, in the classic locale, so a value saved and loaded again is identical.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace srxr::config::json {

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
    std::size_t line = 0;    // where the value starts, 1-based; 0 for a value built in code
    std::size_t column = 0;

    // The member with this name, or nullptr (Object only; names compare exactly).
    const Value* find(std::string_view name) const;

    // Builders for code that writes a document (RigConfig::toJson). Positions stay 0.
    static Value makeNull();
    static Value makeBool(bool b);
    static Value makeNumber(double n);  // written with a fraction or exponent (1.0, not 1)
    static Value makeInteger(long long n);
    static Value makeString(std::string s);
    static Value makeArray();
    static Value makeObject();
    // Object only: appends a member (names are not checked for duplicates here).
    Value& add(std::string name, Value value);
    // Array only: appends an item.
    Value& push(Value value);
};

struct ParseResult {
    bool ok = false;
    Value value;
    std::string error;  // "line L column C: what", empty when ok
};

inline constexpr std::size_t kMaxDocumentBytes = 1024 * 1024;

ParseResult parse(std::string_view text);

// The document as text, ending with a newline. Strings are escaped as JSON needs
// (quotes, backslashes, control characters); other UTF-8 is written as it is.
std::string write(const Value& value);

// The shortest text that reads back as exactly `number` (classic locale), e.g. 0.35,
// -0.5, 1e-07. From 0.0001 up to 1e15 it never uses an exponent (100, not 1e+02), so a
// file stays readable in Notepad. Not finite numbers give "null" (JSON has no inf or nan).
std::string formatNumber(double number);

}  // namespace srxr::config::json
