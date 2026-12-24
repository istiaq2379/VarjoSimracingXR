#pragma once

// ConfigFile: where the launcher's files for the layer are, and how the layer sees that one
// changed (SR-14). Plain C++17 with no OpenXR or platform headers. File system calls only:
// never use it on the frame path.

#include <cstdint>
#include <filesystem>
#include <optional>

namespace srxr
{
// A file's identity for change detection: a change to either value means it was written.
struct FileStamp {
    int64_t modified = 0;  // last write time, in the file system's own ticks
    uint64_t size = 0;
    bool operator==(const FileStamp& other) const { return modified == other.modified && size == other.size; }
    bool operator!=(const FileStamp& other) const { return !(*this == other); }
};

// The stamp of a file: nullopt when it doesn't exist, can't be read now, or the path is empty.
std::optional<FileStamp> stampFile(const std::filesystem::path& file);

// %LOCALAPPDATA%\SimRacingXR\config\<name>, or an empty path on other platforms or
// without LOCALAPPDATA.
std::filesystem::path systemConfigFile(const char* name);
}  // namespace srxr
