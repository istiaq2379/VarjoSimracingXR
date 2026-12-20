// JsonValue: a small JSON reader for the front end's config files (SR-14, IF-06).
#include "JsonValue.h"

#include <cstdint>
#include <locale>
#include <sstream>

namespace srxr::frontend::json {

namespace {

constexpr int kMaxDepth = 64;  // objects and arrays inside each other

class Reader {
public:
    explicit Reader(std::string_view text) : s_(text) {}

    const std::string& error() const { return error_; }
    bool failed() const { return !error_.empty(); }

    bool fail(const std::string& what)
    {
        if (error_.empty()) {
            std::size_t line = 1, column = 1;
            position(pos_, line, column);
            error_ = "line " + std::to_string(line) + " column " + std::to_string(column) + ": " + what;
        }
        return false;
    }

    void skipBom()
    {
        if (s_.substr(0, 3) == "\xEF\xBB\xBF") {
            pos_ = 3;
        }
    }

    // Whitespace and comments. Returns false (and fails) on an unterminated /* comment.
    bool skipBlank()
    {
        for (;;) {
            while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
                ++pos_;
            }
            if (s_.substr(pos_, 2) == "//") {
                while (pos_ < s_.size() && s_[pos_] != '\n') {
                    ++pos_;
                }
                continue;
            }
            if (s_.substr(pos_, 2) == "/*") {
                const std::size_t end = s_.find("*/", pos_ + 2);
                if (end == std::string_view::npos) {
                    return fail("unterminated /* comment");
                }
                pos_ = end + 2;
                continue;
            }
            return true;
        }
    }

    char peek()
    {
        if (!skipBlank()) {
            return '\0';
        }
        return pos_ < s_.size() ? s_[pos_] : '\0';
    }

    bool atEnd()
    {
        return skipBlank() && pos_ >= s_.size();
    }

    // depth: how many objects and arrays enclose this value. An object or array is
    // refused when it would be the 65th level, whether it is empty or not.
    bool readValue(Value& out, int depth)
    {
        const char c = peek();
        if (failed()) {
            return false;
        }
        if ((c == '{' || c == '[') && depth >= kMaxDepth) {
            return fail("nested deeper than 64 objects and arrays");
        }
        position(pos_, out.line, out.column);
        if (c == '{') {
            return readObject(out, depth);
        }
        if (c == '[') {
            return readArray(out, depth);
        }
        if (c == '"') {
            out.type = Type::String;
            return readString(out.text);
        }
        if (c == 't' || c == 'f') {
            out.type = Type::Bool;
            out.boolean = c == 't';
            return literal(c == 't' ? "true" : "false");
        }
        if (c == 'n') {
            out.type = Type::Null;
            return literal("null");
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return readNumber(out);
        }
        return fail(c == '\0' ? "unexpected end of the file" : "expected a value");
    }

private:
    void position(std::size_t at, std::size_t& line, std::size_t& column) const
    {
        line = 1;
        column = 1;
        for (std::size_t k = 0; k < at && k < s_.size(); ++k) {
            if (s_[k] == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
        }
    }

    bool readObject(Value& out, int depth)
    {
        out.type = Type::Object;
        ++pos_;  // '{'
        if (peek() == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            if (peek() != '"') {
                return fail("expected a member name in quotes");
            }
            std::string key;
            const std::size_t keyAt = pos_;
            if (!readString(key)) {
                return false;
            }
            for (const auto& member : out.members) {
                if (member.first == key) {
                    pos_ = keyAt;
                    return fail("\"" + key + "\" appears twice");
                }
            }
            if (peek() != ':') {
                return fail("expected ':'");
            }
            ++pos_;
            Value value;
            if (!readValue(value, depth + 1)) {
                return false;
            }
            out.members.emplace_back(std::move(key), std::move(value));
            const char c = peek();
            if (c == ',') {
                ++pos_;
                continue;
            }
            if (c == '}') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    bool readArray(Value& out, int depth)
    {
        out.type = Type::Array;
        ++pos_;  // '['
        if (peek() == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            Value item;
            if (!readValue(item, depth + 1)) {
                return false;
            }
            out.items.push_back(std::move(item));
            const char c = peek();
            if (c == ',') {
                ++pos_;
                continue;
            }
            if (c == ']') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool readString(std::string& out)
    {
        out.clear();
        ++pos_;  // opening quote
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                --pos_;
                return fail("control character in a string");
            }
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size()) {
                break;
            }
            const char e = s_[pos_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!readHex4(cp)) {
                    return false;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    std::uint32_t low = 0;
                    if (s_.substr(pos_, 2) != "\\u") {
                        return fail("unpaired surrogate in a \\u escape");
                    }
                    pos_ += 2;
                    if (!readHex4(low)) {
                        return false;
                    }
                    if (low < 0xDC00 || low > 0xDFFF) {
                        return fail("unpaired surrogate in a \\u escape");
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return fail("unpaired surrogate in a \\u escape");
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                --pos_;
                return fail("unknown escape in a string (a Windows path needs \\\\ for each \\)");
            }
        }
        return fail("unterminated string");
    }

    bool readHex4(std::uint32_t& value)
    {
        value = 0;
        for (int k = 0; k < 4; ++k) {
            if (pos_ >= s_.size()) {
                return fail("short \\u escape");
            }
            const char h = s_[pos_++];
            value <<= 4;
            if (h >= '0' && h <= '9') {
                value |= static_cast<std::uint32_t>(h - '0');
            } else if (h >= 'a' && h <= 'f') {
                value |= static_cast<std::uint32_t>(h - 'a' + 10);
            } else if (h >= 'A' && h <= 'F') {
                value |= static_cast<std::uint32_t>(h - 'A' + 10);
            } else {
                --pos_;
                return fail("bad hex digit in a \\u escape");
            }
        }
        return true;
    }

    static void appendUtf8(std::string& out, std::uint32_t cp)
    {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool literal(std::string_view word)
    {
        if (s_.substr(pos_, word.size()) != word) {
            return fail("expected a value");
        }
        pos_ += word.size();
        return true;
    }

    bool digits()
    {
        const std::size_t start = pos_;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
            ++pos_;
        }
        return pos_ > start || fail("expected a digit");
    }

    bool readNumber(Value& out)
    {
        out.type = Type::Number;
        out.integer = true;
        const std::size_t start = pos_;
        if (s_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ < s_.size() && s_[pos_] == '0') {
            ++pos_;
        } else if (!digits()) {
            return false;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            out.integer = false;
            ++pos_;
            if (!digits()) {
                return false;
            }
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            out.integer = false;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) {
                ++pos_;
            }
            if (!digits()) {
                return false;
            }
        }
        out.text = std::string(s_.substr(start, pos_ - start));
        // The classic locale, whatever the process's: '.' is always the decimal point.
        std::istringstream in(out.text);
        in.imbue(std::locale::classic());
        in >> out.number;
        return true;
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    std::string error_;
};

}  // namespace

const char* toString(Type type)
{
    switch (type) {
    case Type::Null: return "null";
    case Type::Bool: return "boolean";
    case Type::Number: return "number";
    case Type::String: return "string";
    case Type::Array: return "array";
    case Type::Object: return "object";
    }
    return "?";
}

const Value* Value::find(std::string_view name) const
{
    for (const auto& member : members) {
        if (member.first == name) {
            return &member.second;
        }
    }
    return nullptr;
}

ParseResult parse(std::string_view text)
{
    ParseResult result;
    if (text.size() > kMaxDocumentBytes) {
        result.error = "the file is larger than 1 MiB";
        return result;
    }
    Reader reader(text);
    reader.skipBom();
    if (reader.readValue(result.value, 0) && !reader.atEnd()) {
        reader.fail("text after the end of the document");
    }
    if (reader.failed()) {
        result.value = Value{};
        result.error = reader.error();
        return result;
    }
    result.ok = true;
    return result;
}

}  // namespace srxr::frontend::json
