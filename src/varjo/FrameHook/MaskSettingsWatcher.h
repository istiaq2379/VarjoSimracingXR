#pragma once

// MaskSettingsWatcher: live reload of the test box (M3; SR-01, SR-14, UT-15, UT-35).
// The launcher's sliders write box_size_m and box_rotation_deg (and box_center_m) to
// test-mask.cfg while iRacing runs; this picks them up without a game restart.
//
// What is live: the box's centre, size and rotation. Everything else in MaskSettings
// is read once at instance creation; a change to it in the file is logged once as
// needing a game restart and ignored.
//
// poll() is one check: stat the file; when its stamp (write time and size) differs from
// the last one read, read it, stat again (a file still being written is left for the
// next check), resolve it as at instance creation (defaults, the file, then the
// SRXR_MASK_* variables read once when the watcher was made, so a variable still wins
// for its key), and publish a changed box to LiveMaskBox. A bad file is logged once per
// change, naming the line and the field, and the last good box stays. An empty file is
// ignored (a writer that truncates before it writes). A file that goes away keeps the
// box in use.
//
// Logging is rate-limited: at most one "Mask box" line per logIntervalNs, and the last
// value once it has been steady for that long, so dragging a slider can't flood the log.
//
// Threading: start() runs poll() on its own thread every periodMs; stop() wakes and joins
// it. The thread touches only the file functions, LiveMaskBox and the log sink: never
// OpenXR, D3D or the layer's locks. poll() can also be called directly (tests, with
// FrameHookSettings::maskWatcherThread false): no thread, no sleeps, an injected clock.
// poll() and the thread's polls never overlap (an internal mutex, off the frame path).
// Allocation happens here (file text, log lines), never on the frame path.

#include "LiveMaskBox.h"
#include "MaskSettings.h"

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
// The box part of the settings, for LiveMaskBox: liveFromStart maps start to live.
MaskBoxValues maskBoxValues(const MaskSettings& live, const MaskSettings& start);

class MaskSettingsWatcher
{
public:
    using ClockNs = std::function<int64_t()>;
    using LogSink = std::function<void(const std::string&)>;

    // start: the settings in effect since instance creation (the mesh was built from its
    // box). Reads file.env once, here. box receives every change.
    MaskSettingsWatcher(MaskSettingsFile file, const MaskSettings& start, LiveMaskBox& box, int64_t logIntervalNs);
    ~MaskSettingsWatcher();  // stop()

    MaskSettingsWatcher(const MaskSettingsWatcher&) = delete;
    MaskSettingsWatcher& operator=(const MaskSettingsWatcher&) = delete;

    // One check at time nowNs (monotonic). Log lines are appended to logLines.
    void poll(int64_t nowNs, std::vector<std::string>& logLines);

    // Runs poll every periodMs on a thread, lines to sink. False, with the cause, when
    // the thread can't start (the box then stays as it is). periodMs must be > 0.
    bool start(uint32_t periodMs, ClockNs clock, LogSink sink, std::string& error);
    // Wakes and joins the thread. Safe when not started and twice.
    void stop() noexcept;

    uint64_t appliedChanges() const;  // boxes published by poll
    uint64_t checks() const;          // polls so far

private:
    void pollLocked(int64_t nowNs, std::vector<std::string>& logLines);
    void logBox(const char* prefix, std::vector<std::string>& logLines) const;

    const MaskSettingsFile m_file;
    const MaskEnvironment m_env;
    const MaskSettings m_start;
    LiveMaskBox& m_box;
    const int64_t m_logIntervalNs;

    mutable std::mutex m_pollMutex;  // poll state below; never taken on the frame path
    MaskSettings m_current;          // the box published last (live keys only matter)
    std::optional<MaskFileStamp> m_lastStamp;  // the stamp of the file text last read
    bool m_reportedMissing = false;
    bool m_reportedEmpty = false;
    std::string m_lastError;         // the last refusal logged (one line per distinct refusal)
    std::string m_lastRestartKeys;   // the restart-only keys last reported as changed
    bool m_loggedAny = false;
    int64_t m_lastLogNs = 0;
    bool m_pendingLog = false;       // a change applied but not yet logged (rate limit)
    uint64_t m_applied = 0;
    uint64_t m_checks = 0;

    std::mutex m_threadMutex;
    std::condition_variable m_wake;
    bool m_stopping = false;
    std::thread m_thread;
};
}  // namespace srxr
