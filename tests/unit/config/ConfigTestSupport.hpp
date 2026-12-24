#pragma once

// Helpers shared by the srxr_config unit tests (UT-01, UT-02, UT-03, UT-18): the
// shipped rig.json and schema as the tests' starting point, text edits on them, where a
// piece of text sits (line and column, for the errors that must name both), and a fake
// file reader for ConfigLoader.

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

#include "ConfigLoader.h"

#ifndef SRXR_CONFIG_TEST_REPO_ROOT
#error "SRXR_CONFIG_TEST_REPO_ROOT must be defined (tests/unit/config/Config.cmake)"
#endif

namespace srxr_config_test
{
inline std::filesystem::path repoRoot() { return std::filesystem::path(SRXR_CONFIG_TEST_REPO_ROOT); }

// A whole file, byte for byte; empty when it can't be read (the caller asserts).
inline std::string readRepoFileRaw(const std::filesystem::path& relative)
{
    std::ifstream in(repoRoot() / relative, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

// CRLF -> LF, so the tests' multi-line edits and positions don't depend on how git
// checked the file out (CRLF on Windows).
inline std::string toLf(std::string text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        out += text[i];
    }
    return out;
}

// LF -> CRLF (a file as Notepad or a Windows checkout writes it).
inline std::string toCrlf(const std::string& lf)
{
    std::string out;
    for (char c : lf) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

// The repository files as the tests' starting point, with LF line endings.
inline std::string readRepoFile(const std::filesystem::path& relative) { return toLf(readRepoFileRaw(relative)); }

inline std::string shippedRigJson() { return readRepoFile("config/rig.json"); }
inline std::string shippedRigSchema() { return readRepoFile("schemas/rig.schema.json"); }
// Byte for byte as checked out: what the build embeds.
inline std::string shippedRigJsonRaw() { return readRepoFileRaw("config/rig.json"); }
inline std::string shippedRigSchemaRaw() { return readRepoFileRaw("schemas/rig.schema.json"); }

// text with the first occurrence of from replaced by to. Fails the test when from isn't there.
inline std::string replaceOnce(std::string text, const std::string& from, const std::string& to)
{
    const std::size_t at = text.find(from);
    EXPECT_NE(std::string::npos, at) << "the test's edit doesn't apply: '" << from << "' not in the text";
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

// The 1-based line and column of the nth (0-based) occurrence of what in text; 0, 0 when
// it isn't there. Columns count bytes; the test texts are ASCII.
struct TextPosition {
    std::size_t line = 0;
    std::size_t column = 0;
};

inline TextPosition positionOf(const std::string& text, const std::string& what, int nth = 0)
{
    std::size_t at = text.find(what);
    for (int i = 0; i < nth && at != std::string::npos; ++i) at = text.find(what, at + 1);
    if (at == std::string::npos) return {};
    TextPosition p{1, 1};
    for (std::size_t i = 0; i < at; ++i) {
        if (text[i] == '\n') {
            ++p.line;
            p.column = 1;
        } else {
            ++p.column;
        }
    }
    return p;
}

// The position of the first character after the nth occurrence of prefix (a value after its key).
inline TextPosition positionAfter(const std::string& text, const std::string& prefix, int nth = 0)
{
    std::size_t at = text.find(prefix);
    for (int i = 0; i < nth && at != std::string::npos; ++i) at = text.find(prefix, at + 1);
    if (at == std::string::npos) return {};
    return positionOf(text.substr(0, at + prefix.size()) + "\x01", "\x01");
}

// "(line L column C)", the way JsonSchema.h and RigConfig.h write a position.
inline std::string positionText(const TextPosition& p)
{
    return "(line " + std::to_string(p.line) + " column " + std::to_string(p.column) + ")";
}

// A fake disk for ConfigLoader: files by path, a list of paths that fail to read, and
// every path asked for.
struct FakeDisk {
    std::map<std::filesystem::path, std::string> files;
    std::map<std::filesystem::path, std::string> failures;  // path -> reason
    std::vector<std::filesystem::path> asked;

    srxr::config::FileReader reader()
    {
        return [this](const std::filesystem::path& path) {
            asked.push_back(path);
            srxr::config::FileRead r;
            const auto failed = failures.find(path);
            if (failed != failures.end()) {
                r.status = srxr::config::FileRead::Status::Failed;
                r.error = failed->second;
                return r;
            }
            const auto found = files.find(path);
            if (found == files.end()) {
                r.status = srxr::config::FileRead::Status::Missing;
                return r;
            }
            r.status = srxr::config::FileRead::Status::Ok;
            r.text = found->second;
            return r;
        };
    }
};

// An absolute folder on this platform, for a loader that must read.
inline std::filesystem::path absoluteTestFolder()
{
#ifdef _WIN32
    return std::filesystem::path(L"C:\\Users\\ut\\AppData\\Local\\SimRacingXR\\config");
#else
    return std::filesystem::path("/Users/ut/AppData/Local/SimRacingXR/config");
#endif
}

// Every log line joined, for messages.
inline std::string joined(const std::vector<std::string>& lines)
{
    std::string all;
    for (const std::string& l : lines) all += l + "\n";
    return all;
}
}  // namespace srxr_config_test
