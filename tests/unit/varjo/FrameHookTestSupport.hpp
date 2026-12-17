#pragma once

// Helpers shared by the FrameHook unit tests: a temporary folder per test, reading
// a log file back, and counting heap allocations on the calling thread.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace srxr_test
{
// A fresh folder under the system temp folder, removed with everything in it when
// the object goes. Never the working directory.
class TempDir
{
public:
    TempDir();
    ~TempDir();
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const { return m_path; }

private:
    std::filesystem::path m_path;
};

void writeTextFile(const std::filesystem::path& file, const std::string& text);

// Every line of the file, without line endings. Empty when the file doesn't exist.
std::vector<std::string> readLines(const std::filesystem::path& file);

// The lines that contain marker, in file order.
std::vector<std::string> linesContaining(const std::vector<std::string>& lines, const std::string& marker);

// Counts calls to the global operator new made by the calling thread between start
// and stop. Other threads (such as a log writer) aren't counted. Over-aligned new
// isn't replaced, so it isn't counted; nothing under test uses it.
void startCountingAllocations();
uint64_t stopCountingAllocations();
}  // namespace srxr_test
