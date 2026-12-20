#pragma once

// Helpers shared by the FrameHook unit tests: a temporary folder per test, reading
// a log file back, and counting heap allocations on the calling thread.

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "MaskSettings.h"
#include "RigMasks.h"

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

// The calling thread's next operator new fails (throws std::bad_alloc, or returns
// nullptr for the nothrow forms), once. Stands in for an out-of-memory inside the layer.
void failNextAllocationOnThisThread();
// Disarms a failure that no allocation used; true if it was still armed.
bool cancelAllocationFailure();

// A fake test-mask.cfg for the live box (MaskSettingsWatcher.h, UT-15 and UT-35): the
// stamp and text a test sets, an environment map, and counts of what was asked. The
// functions fakeMaskSettingsFile hands out share it and lock its mutex, so a test can
// change it while a watcher thread polls.
struct FakeMaskFile {
    std::mutex mutex;
    std::optional<srxr::MaskFileStamp> stamp;     // nullopt: no file
    std::optional<std::string> text;              // what read returns (nullopt: can't be opened)
    std::vector<std::optional<srxr::MaskFileStamp>> statQueue;  // when not empty, the next stats return these first
    int failReads = 0;                            // the next this many reads return nullopt
    std::map<std::string, std::string> env;       // the SRXR_MASK_* variables
    int statCalls = 0;
    int readCalls = 0;
    int envCalls = 0;

    // The file now holds text, written at time modified (its stamp: modified, text size).
    void write(const std::string& newText, int64_t modified);
    void remove();  // the file is gone
    int reads();
    int stats();
};

srxr::MaskSettingsFile fakeMaskSettingsFile(const std::shared_ptr<FakeMaskFile>& file);

// A fake rig.json for the masks from rig.json (RigMasks.h, UT-15 and UT-35): the stamp and
// text a test sets, and counts of what was asked. fakeRigMaskSource hands out an
// available source on an absolute folder whose read and stat use this file; they lock its
// mutex, so a test can change it while a watcher thread polls.
struct FakeRigFile {
    std::mutex mutex;
    std::optional<srxr::MaskFileStamp> stamp;  // nullopt: no file (read says Missing)
    std::optional<std::string> text;           // nullopt with a stamp: read fails
    std::vector<std::optional<srxr::MaskFileStamp>> statQueue;  // when not empty, the next stats return these first
    int statCalls = 0;
    int readCalls = 0;
    std::filesystem::path lastReadPath;

    void write(const std::string& newText, int64_t modified);
    void remove();
    void failReads(int64_t modified);  // the file is there but can't be read
    int reads();
    int stats();
};

// The absolute config folder the fake source names.
std::filesystem::path fakeRigFolder();
srxr::RigMaskSource fakeRigMaskSource(const std::shared_ptr<FakeRigFile>& file);
}  // namespace srxr_test
