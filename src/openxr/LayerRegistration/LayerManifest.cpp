// Reads the layer manifest (IF-10). A small JSON reader: it checks the whole document
// and keeps only the fields the registration needs. Never throws.
#include "LayerRegistration.h"
#include "PathText.h"

#include <cstddef>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>

namespace srxr::openxr {
namespace {

using detail::pathToUtf8;
using detail::utf8ToPath;

constexpr std::size_t kMaxManifestBytes = 64 * 1024;  // ours is under 1 KiB
constexpr int kMaxDepth = 32;

class JsonReader {
public:
    explicit JsonReader(std::string_view text) : s_(text) {}

    bool failed() const { return !error_.empty(); }
    const std::string& error() const { return error_; }

    bool fail(const std::string& what)
    {
        if (error_.empty()) {
            std::size_t line = 1, column = 1;
            for (std::size_t k = 0; k < pos_ && k < s_.size(); ++k) {
                if (s_[k] == '\n') { ++line; column = 1; } else { ++column; }
            }
            error_ = "manifest JSON, line " + std::to_string(line) + " column " + std::to_string(column) + ": " + what;
        }
        return false;
    }

    void skipBom()
    {
        if (s_.substr(0, 3) == "\xEF\xBB\xBF") pos_ = 3;
    }

    void skipWhitespace()
    {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
    }

    bool atEnd()
    {
        skipWhitespace();
        return pos_ >= s_.size();
    }

    char peek()
    {
        skipWhitespace();
        return pos_ < s_.size() ? s_[pos_] : '\0';
    }

    bool expect(char c)
    {
        if (peek() != c) return fail(std::string("expected '") + c + "'");
        ++pos_;
        return true;
    }

    // Calls onMember(key) at each member's value; onMember must consume the value.
    template <typename OnMember>
    bool readObject(int depth, OnMember&& onMember)
    {
        if (depth > kMaxDepth) return fail("nested too deeply");
        if (!expect('{')) return false;
        if (peek() == '}') { ++pos_; return true; }
        for (;;) {
            std::string key;
            if (peek() != '"') return fail("expected a member name in quotes");
            if (!readString(key)) return false;
            if (!expect(':')) return false;
            if (!onMember(key)) return false;
            const char c = peek();
            if (c == ',') { ++pos_; continue; }
            if (c == '}') { ++pos_; return true; }
            return fail("expected ',' or '}'");
        }
    }

    bool readString(std::string& out)
    {
        out.clear();
        if (!expect('"')) return false;
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) { --pos_; return fail("control character in a string"); }
            if (c != '\\') { out += c; continue; }
            if (pos_ >= s_.size()) break;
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
                if (!readHex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    std::uint32_t low = 0;
                    if (s_.substr(pos_, 2) != "\\u") return fail("unpaired surrogate in a \\u escape");
                    pos_ += 2;
                    if (!readHex4(low)) return false;
                    if (low < 0xDC00 || low > 0xDFFF) return fail("unpaired surrogate in a \\u escape");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return fail("unpaired surrogate in a \\u escape");
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                --pos_;
                return fail("unknown escape in a string");
            }
        }
        return fail("unterminated string");
    }

    // Checks and discards any JSON value.
    bool skipValue(int depth)
    {
        if (depth > kMaxDepth) return fail("nested too deeply");
        const char c = peek();
        if (c == '{') return readObject(depth, [&](const std::string&) { return skipValue(depth + 1); });
        if (c == '[') {
            ++pos_;
            if (peek() == ']') { ++pos_; return true; }
            for (;;) {
                if (!skipValue(depth + 1)) return false;
                const char d = peek();
                if (d == ',') { ++pos_; continue; }
                if (d == ']') { ++pos_; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') { std::string ignored; return readString(ignored); }
        if (c == 't') return literal("true");
        if (c == 'f') return literal("false");
        if (c == 'n') return literal("null");
        if (c == '-' || (c >= '0' && c <= '9')) return number();
        return fail(c == '\0' ? "unexpected end of the file" : "expected a value");
    }

private:
    bool readHex4(std::uint32_t& value)
    {
        value = 0;
        for (int k = 0; k < 4; ++k) {
            if (pos_ >= s_.size()) return fail("short \\u escape");
            const char h = s_[pos_++];
            value <<= 4;
            if (h >= '0' && h <= '9') value |= static_cast<std::uint32_t>(h - '0');
            else if (h >= 'a' && h <= 'f') value |= static_cast<std::uint32_t>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') value |= static_cast<std::uint32_t>(h - 'A' + 10);
            else { --pos_; return fail("bad hex digit in a \\u escape"); }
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
        if (s_.substr(pos_, word.size()) != word) return fail("expected a value");
        pos_ += word.size();
        return true;
    }

    bool digits()
    {
        const std::size_t start = pos_;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        return pos_ > start || fail("expected a digit");
    }

    bool number()
    {
        if (s_[pos_] == '-') ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '0') {
            ++pos_;
        } else if (!digits()) {
            return false;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') { ++pos_; if (!digits()) return false; }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (!digits()) return false;
        }
        return true;
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    std::string error_;
};

// A string member read at most once.
struct Field {
    const char* key;
    std::string* target;
    bool seen = false;
};

LayerManifestInfo refuse(LayerManifestInfo info, std::string why)
{
    info.valid = false;
    info.error = std::move(why);
    return info;
}

}  // namespace

LayerManifestInfo parseLayerManifest(std::string_view text)
{
    LayerManifestInfo info;
    if (text.size() > kMaxManifestBytes) return refuse(info, "the manifest is larger than 64 KiB");

    Field top[] = {{"file_format_version", &info.fileFormatVersion}};
    Field layer[] = {
        {"name", &info.name},
        {"library_path", &info.libraryPath},
        {"api_version", &info.apiVersion},
        {"implementation_version", &info.implementationVersion},
        {"description", &info.description},
        {"enable_environment", &info.enableEnvironment},
        {"disable_environment", &info.disableEnvironment},
    };
    bool sawLayer = false;

    JsonReader json(text);
    json.skipBom();

    auto readFields = [&json](const std::string& key, Field* begin, Field* end) -> std::optional<bool> {
        for (Field* f = begin; f != end; ++f) {
            if (key != f->key) continue;
            if (f->seen) return json.fail(std::string("\"") + f->key + "\" appears twice");
            f->seen = true;
            if (json.peek() != '"') return json.fail(std::string("\"") + f->key + "\" must be a string");
            return json.readString(*f->target);
        }
        return std::nullopt;  // not one of ours
    };

    if (json.peek() != '{') {
        json.fail("the manifest must be a JSON object");
    } else {
        json.readObject(0, [&](const std::string& key) -> bool {
            if (auto done = readFields(key, std::begin(top), std::end(top))) return *done;
            if (key == "api_layer") {
                if (sawLayer) return json.fail("\"api_layer\" appears twice");
                sawLayer = true;
                if (json.peek() != '{') return json.fail("\"api_layer\" must be an object");
                return json.readObject(1, [&](const std::string& member) -> bool {
                    if (auto done = readFields(member, std::begin(layer), std::end(layer))) return *done;
                    return json.skipValue(2);
                });
            }
            if (key == "api_layers") return json.fail("\"api_layers\" (several layers in one manifest) is not supported here");
            return json.skipValue(1);
        });
        if (!json.failed() && !json.atEnd()) json.fail("text after the end of the manifest");
    }
    if (json.failed()) return refuse(info, json.error());

    // Required fields: the loader ignores an implicit layer manifest without any of them.
    if (info.fileFormatVersion.empty()) return refuse(info, "the manifest has no \"file_format_version\"");
    if (!sawLayer) return refuse(info, "the manifest has no \"api_layer\" object");
    if (info.name.empty()) return refuse(info, "\"api_layer\" has no \"name\"");
    if (info.libraryPath.empty()) return refuse(info, "\"api_layer\" has no \"library_path\"");
    if (info.apiVersion.empty()) return refuse(info, "\"api_layer\" has no \"api_version\"");
    if (info.implementationVersion.empty()) return refuse(info, "\"api_layer\" has no \"implementation_version\"");
    if (info.disableEnvironment.empty())
        return refuse(info, "\"api_layer\" has no \"disable_environment\"; the loader ignores an implicit layer without it");

    info.valid = true;
    info.error.clear();
    return info;
}

LayerManifestInfo readLayerManifest(const std::filesystem::path& manifestJson)
{
    LayerManifestInfo info;
    const std::string shown = pathToUtf8(manifestJson);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(manifestJson, ec)) return refuse(info, "no manifest file at " + shown);
    const auto size = std::filesystem::file_size(manifestJson, ec);
    if (ec) return refuse(info, "can't read " + shown + ": " + ec.message());
    if (size > kMaxManifestBytes) return refuse(info, shown + " is larger than 64 KiB; not a layer manifest");

    std::ifstream in(manifestJson, std::ios::binary);
    if (!in) return refuse(info, "can't open " + shown);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) return refuse(info, "can't read " + shown);

    info = parseLayerManifest(text);
    if (!info.valid) info.error = shown + ": " + info.error;
    return info;
}

std::filesystem::path layerLibraryFile(const std::filesystem::path& manifestJson, const LayerManifestInfo& info,
                                       std::string& error)
{
    if (!info.valid) {
        error = info.error.empty() ? "the manifest is not valid" : info.error;
        return {};
    }
    std::string written = info.libraryPath;
    if (written.find('/') == std::string::npos && written.find('\\') == std::string::npos) {
        error = "library_path \"" + written +
                "\" is a bare file name, which the loader looks up on the system search path; "
                "it must name the DLL relative to the manifest";
        return {};
    }
#ifndef _WIN32
    // The manifest is a Windows file; let tests on other systems read its separators.
    for (char& c : written) {
        if (c == '\\') c = '/';
    }
#endif
    const std::filesystem::path library = utf8ToPath(written);
    if (library.is_absolute()) return library.lexically_normal();
    return (registrationPath(manifestJson).parent_path() / library).lexically_normal();
}

}  // namespace srxr::openxr
