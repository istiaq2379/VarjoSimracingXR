// JsonSchema: checks a config file against its JSON Schema (SR-14, IF-06; UT-18).
// Owner: frontend-dev. Part of srxr_config (src/config).
//
// Portable C++17, no third-party library, never throws. Supports the subset of JSON
// Schema 2020-12 that the files in schemas/ use, and refuses any other keyword when
// the schema is loaded, so a typo in a schema ("minimun") fails loudly instead of
// checking nothing:
//
//   type (a name or a list of names; "integer" is a number with no fraction),
//   properties, required, additionalProperties (true, false or a schema),
//   items, minItems, maxItems, minLength, maxLength, pattern (ECMAScript, searched,
//   not anchored), enum, const, minimum, maximum, exclusiveMinimum, exclusiveMaximum,
//   allOf, if / then / else ("then" or "else" without "if" is refused), $ref to
//   "#/$defs/<name>", $defs, and the schemas true and false (false: the field is not
//   allowed there).
//   pattern is not run on a string that failed maxLength, and a string over 1024 bytes
//   fails a pattern without running it (std::regex recurses; this runs inside the game).
//   Ignored (documentation only): $schema, $id, $comment, title, description,
//   default, examples.
//
// An error names the field as a JSON pointer and where it is in the file:
//   /rigs/0/masks/1/size_m/2 (line 14 column 9): must be > 0
// The top level is written "(top level)". A missing field is named by its own pointer
// with the position of the object that lacks it.
#pragma once

#include "JsonValue.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::config::json {

struct SchemaError {
    std::string pointer;  // JSON pointer of the field, "" for the top level
    std::size_t line = 0;
    std::size_t column = 0;
    std::string message;  // e.g. "must be > 0"

    // "<pointer> (line L column C): <message>"
    std::string toString() const;
};

// A JSON pointer with one more step: appendPointer("/rigs", "0") == "/rigs/0".
// '~' and '/' in a name are escaped as ~0 and ~1.
std::string appendPointer(const std::string& pointer, std::string_view name);
std::string appendPointer(const std::string& pointer, std::size_t index);

// Formats an error the same way SchemaError::toString does, for checks written by hand
// after the schema (RigConfig's unique ids).
std::string describeField(const std::string& pointer, const Value& at, const std::string& message);

class Schema {
public:
    Schema();
    ~Schema();
    Schema(Schema&&) noexcept;
    Schema& operator=(Schema&&) noexcept;
    Schema(const Schema&) = delete;
    Schema& operator=(const Schema&) = delete;

    // Parses and compiles schema text. False, with what and where in error, when the
    // text isn't JSON, uses a keyword outside the subset, has a keyword of the wrong
    // type, a bad pattern, or a $ref to a definition that doesn't exist.
    bool load(std::string_view schemaText, std::string& error);
    bool loaded() const;

    // Checks a document. True when it passes. Otherwise false, with up to maxErrors
    // errors in document order (the first is the one to show). An unloaded schema
    // refuses everything.
    bool validate(const Value& document, std::vector<SchemaError>& errors, std::size_t maxErrors = 16) const;

private:
    struct Compiled;
    std::unique_ptr<Compiled> compiled_;
};

}  // namespace srxr::config::json
