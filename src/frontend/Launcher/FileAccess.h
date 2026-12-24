// FileAccess: the launcher's small file helpers behind seams, so the code that uses them is
// tested without real files or Windows (SR-14, IF-08). Owner: frontend-dev.
//
// Portable C++17 with no ImGui or platform headers. Reading: a launcher.json lookup takes
// IsFileFn and ReadTextFn. Writing: a file the layer watches is replaced in one step, so
// the layer never reads half of it.
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace srxr::frontend {

// ---- Reading -----------------------------------------------------------------------

using IsFileFn = std::function<bool(const std::filesystem::path& file)>;
using ReadTextFn = std::function<std::optional<std::string>(const std::filesystem::path& file)>;  // nullopt: can't read

// The std::filesystem versions, for the launcher and the tests.
bool isFileStd(const std::filesystem::path& file);

// For a file whose absence means something: tells "there is none" from "can't tell" (no
// access, a folder with that name), which isFileStd doesn't.
enum class FileState { File, Missing, Unknown };
using FileStateFn = std::function<FileState(const std::filesystem::path& file)>;
FileState fileStateStd(const std::filesystem::path& file);

std::optional<std::string> readTextFileStd(const std::filesystem::path& file);
// Reads no more than the first maxBytes, for a file that should be small.
std::optional<std::string> readTextFileUpTo(const std::filesystem::path& file, std::size_t maxBytes);

// ---- Writing -----------------------------------------------------------------------

// Replaces `to` with `from` in one step, `to` existing or not. Windows uses
// MoveFileExW(MOVEFILE_REPLACE_EXISTING), retried on a sharing violation while the layer
// has the file open (WinUtil.h replaceFile); the default below,
// std::filesystem::rename, does the same on POSIX and is what the tests use.
using ReplaceFileFn = std::function<bool(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error)>;
bool replaceFileStd(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error);

// Writes `text` next to `file` as "<file>.tmp" and replaces `file` with it, creating
// the folder when it is missing. The temp file is removed when the replace fails. An
// empty `replace` uses replaceFileStd.
bool writeFileAtomic(const std::filesystem::path& file, const std::string& text, const ReplaceFileFn& replace, std::string& error);

}  // namespace srxr::frontend
