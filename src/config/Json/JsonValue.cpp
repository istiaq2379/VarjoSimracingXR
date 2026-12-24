// JsonValue: the small JSON reader and writer behind every config file (SR-14, IF-06).
#include "JsonValue.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <locale>
#include <sstream>

namespace srxr::config::json {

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
    // Line and column of byte `at`. Positions are asked for in increasing order while
    // reading, so the count carries on from the last one instead of starting over
    // (a 1 MiB file stays linear); an earlier position starts from the top.
    void position(std::size_t at, std::size_t& line, std::size_t& column)
    {
        if (at < posAt_) {
            posAt_ = 0;
            posLine_ = 1;
            posColumn_ = 1;
        }
        for (; posAt_ < at && posAt_ < s_.size(); ++posAt_) {
            if (s_[posAt_] == '\n') {
                ++posLine_;
                posColumn_ = 1;
            } else {
                ++posColumn_;
            }
        }
        line = posLine_;
        column = posColumn_;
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
        if (in.fail() || !std::isfinite(out.number)) {
            pos_ = start;
            return fail("number out of the range of a double");
        }
        return true;
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    std::string error_;
    std::size_t posAt_ = 0;  // position(): where the last count stopped
    std::size_t posLine_ = 1;
    std::size_t posColumn_ = 1;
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

Value Value::makeNull() { return Value{}; }

Value Value::makeBool(bool b)
{
    Value v;
    v.type = Type::Bool;
    v.boolean = b;
    return v;
}

Value Value::makeNumber(double n)
{
    Value v;
    v.type = Type::Number;
    v.number = n;
    v.integer = false;
    return v;
}

Value Value::makeInteger(long long n)
{
    Value v;
    v.type = Type::Number;
    v.number = static_cast<double>(n);
    v.integer = true;
    v.text = std::to_string(n);
    return v;
}

Value Value::makeString(std::string s)
{
    Value v;
    v.type = Type::String;
    v.text = std::move(s);
    return v;
}

Value Value::makeArray()
{
    Value v;
    v.type = Type::Array;
    return v;
}

Value Value::makeObject()
{
    Value v;
    v.type = Type::Object;
    return v;
}

Value& Value::add(std::string name, Value value)
{
    members.emplace_back(std::move(name), std::move(value));
    return members.back().second;
}

Value& Value::push(Value value)
{
    items.push_back(std::move(value));
    return items.back();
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

namespace {

double readBack(const std::string& text)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    double back = 0.0;
    in >> back;
    return back;
}

void writeString(std::string& out, const std::string& text)
{
    out += '"';
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char escaped[8];
                std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += escaped;
            } else {
                out += c;
            }
        }
    }
    out += '"';
}

// Arrays of numbers only (a position, a size) go on one line: [0, -0.35, -0.5].
bool isFlatNumberArray(const Value& value)
{
    if (value.items.empty()) {
        return true;
    }
    for (const Value& item : value.items) {
        if (item.type != Type::Number) {
            return false;
        }
    }
    return true;
}

void writeValue(std::string& out, const Value& value, int indent)
{
    const std::string pad(static_cast<std::size_t>(indent) * 2, ' ');
    const std::string innerPad(static_cast<std::size_t>(indent + 1) * 2, ' ');
    switch (value.type) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += value.boolean ? "true" : "false"; break;
    case Type::Number: {
        if (value.integer && !value.text.empty()) {
            out += value.text;
            break;
        }
        std::string text = formatNumber(value.number);
        if (!value.integer && text.find_first_of(".en") == std::string::npos) {
            text += ".0";  // a fraction stays a fraction when read back: 1.0, not 1
        }
        out += text;
        break;
    }
    case Type::String: writeString(out, value.text); break;
    case Type::Array:
        if (isFlatNumberArray(value)) {
            out += '[';
            for (std::size_t k = 0; k < value.items.size(); ++k) {
                if (k > 0) {
                    out += ", ";
                }
                writeValue(out, value.items[k], indent + 1);
            }
            out += ']';
            break;
        }
        out += "[\n";
        for (std::size_t k = 0; k < value.items.size(); ++k) {
            out += innerPad;
            writeValue(out, value.items[k], indent + 1);
            out += k + 1 < value.items.size() ? ",\n" : "\n";
        }
        out += pad + "]";
        break;
    case Type::Object:
        if (value.members.empty()) {
            out += "{}";
            break;
        }
        out += "{\n";
        for (std::size_t k = 0; k < value.members.size(); ++k) {
            out += innerPad;
            writeString(out, value.members[k].first);
            out += ": ";
            writeValue(out, value.members[k].second, indent + 1);
            out += k + 1 < value.members.size() ? ",\n" : "\n";
        }
        out += pad + "}";
        break;
    }
}

}  // namespace

std::string formatNumber(double number)
{
    if (!std::isfinite(number)) {
        return "null";
    }
    if (number == 0.0) {
        return std::signbit(number) ? "-0.0" : "0";
    }
    std::string text;
    for (int precision = 1; precision <= 17; ++precision) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out.precision(precision);
        out << number;
        text = out.str();
        if (readBack(text) == number) {
            break;
        }
    }
    // The shortest form above may use an exponent for whole numbers (1e+02 for 100). In
    // the range people type, write plain decimals instead, still the shortest that read
    // back the same: 100, 360, -400, 0.0001. Very small or large numbers keep the exponent.
    const double magnitude = std::fabs(number);
    if (text.find_first_of("eE") != std::string::npos && magnitude >= 1.0e-4 && magnitude < 1.0e15) {
        for (int decimals = 0; decimals <= 20; ++decimals) {
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out << std::fixed;
            out.precision(decimals);
            out << number;
            if (readBack(out.str()) == number) {
                return out.str();
            }
        }
    }
    return text;
}

std::string write(const Value& value)
{
    std::string out;
    writeValue(out, value, 0);
    out += '\n';
    return out;
}

}  // namespace srxr::config::json
