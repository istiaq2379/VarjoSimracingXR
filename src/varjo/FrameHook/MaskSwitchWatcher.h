#pragma once

// MaskSwitchWatcher: the person's mask switches, from the launcher to the layer (SR-01,
// SR-11, SR-14). The launcher replaces %LOCALAPPDATA%\SimRacingXR\config\mask-switches.cfg
// in one step (the format is in MaskSwitches.h); this reads it and publishes the switches
// as one packed word (FrameHookLayer::maskSwitches). Today the layer only logs them: it
// draws no mask yet. M3 and M4 bring the masks; src/varjo/README.md says what they do
// with the switches.
//
// The state matters from the start, unlike a recenter request, so the first poll always
// reads the file. After that:
//   - a changed stamp (write time or size): the file is read and its switches published;
//   - a file being replaced right now, or one that can't be read: the last state stays and
//     the next check tries again;
//   - a file over kMaskSwitchesMaxBytes: refused with a warning, the last state stays;
//   - no file at kChecksUntilGone checks in a row: every mask is on. One check isn't
//     enough, since a file can be missing for a moment while it is being replaced.
//
// Threading: as RecenterWatcher. start() runs poll() on its own thread every periodMs;
// stop() wakes and joins it. The thread touches only the file functions, the packed word
// and the log sink: never OpenXR, D3D or the layer's locks. poll() can also be called
// directly (tests, with FrameHookSettings::maskSwitchThread false). Never call poll() on
// the frame path: it reads a file and takes a lock.

#include "ConfigFile.h"
#include "MaskSwitches.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace srxr
{
struct MaskSwitchesRead {
    enum class Status { Ok, Missing, Unreadable };
    Status status = Status::Missing;
    std::string text;  // Ok only: at most kMaskSwitchesMaxBytes + 1 bytes, enough to see it is too large
};

// The switches file, as functions, so the watcher is tested without files: a test hands
// FrameHookSettings::maskSwitchesFile its own.
struct MaskSwitchesFile {
    std::string pathForLog;                           // names the file in the log
    std::function<std::optional<FileStamp>()> stamp;  // nullopt: no file, or it can't be read now
    std::function<MaskSwitchesRead()> read;           // tells those two apart
};

// %LOCALAPPDATA%\SimRacingXR\config\mask-switches.cfg (always missing on other platforms
// or without LOCALAPPDATA). A replace can fail while it is
// being read, for a moment and only after a change; the launcher tries again.
MaskSwitchesFile systemMaskSwitchesFile();

class MaskSwitchWatcher
{
public:
    using LogSink = std::function<void(const std::string&)>;

    static constexpr uint32_t kChecksUntilGone = 2;

    // Reads nothing yet. file needs both functions. packed gets packMaskSwitches of each
    // new state and must outlive the watcher; it can be read from any thread without a lock.
    MaskSwitchWatcher(MaskSwitchesFile file, std::atomic<uint32_t>& packed);
    ~MaskSwitchWatcher();  // stop()

    MaskSwitchWatcher(const MaskSwitchWatcher&) = delete;
    MaskSwitchWatcher& operator=(const MaskSwitchWatcher&) = delete;

    // One check. Returns the lines for the log: always the state on the first call; after
    // that the state only when it changed; and the parser's warnings for each file read.
    std::vector<std::string> poll();

    // Runs poll every periodMs on a thread, its lines to sink. False, with the cause, when
    // the thread can't start. periodMs must be > 0.
    bool start(uint32_t periodMs, LogSink sink, std::string& error);
    // Wakes and joins the thread. Safe when not started and twice.
    void stop() noexcept;

private:
    const MaskSwitchesFile m_file;
    std::atomic<uint32_t>& m_packed;

    std::mutex m_pollMutex;           // the next four; never taken on the frame path
    bool m_firstPoll = true;
    MaskSwitches m_state;             // the last state published
    std::optional<FileStamp> m_last;  // the stamp of the file last read; nullopt: none
    uint32_t m_missingChecks = 0;     // checks in a row that found no file

    std::mutex m_threadMutex;
    std::condition_variable m_wake;
    bool m_stopping = false;
    std::thread m_thread;
};
}  // namespace srxr
