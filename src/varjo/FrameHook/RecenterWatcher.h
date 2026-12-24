#pragma once

// RecenterWatcher: the launcher's recenter request (SR-01, SR-04, SR-11, SR-14, UT-15).
// The launcher owns the hotkey; the layer reads no keyboard. On each press the launcher
// replaces %LOCALAPPDATA%\SimRacingXR\config\recenter.request in one step, and this turns
// the change into a request count (FrameHookLayer::recenterRequests). Today the layer only
// counts and logs the requests: it draws no mask yet, so nothing moves. M3 brings the mask,
// and the frame path then reads the count, without a lock, to move it.
//
// What is a request: any change of the file's stamp (write time or size) after the watcher
// was made, and the file appearing when none was there then. The content is never read.
// What isn't: a file that was already there when the watcher was made, no file, a file that
// goes away, and one that comes back with the stamp last seen (a check that failed for a
// moment, say). Changes between two checks count as one request.
//
// Threading: start() runs poll() on its own thread every periodMs; stop() wakes and joins
// it. The thread touches only the stamp function, the request count and the log sink: never
// OpenXR, D3D or the layer's locks. poll() can also be called directly (tests, with
// FrameHookSettings::recenterThread false): no thread, no sleeps. poll() and the
// thread's polls never overlap (an internal mutex, off the frame path).

#include "ConfigFile.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace srxr
{
// The request file, as a function, so recenter is tested without files (UT-15): a test
// hands FrameHookSettings::recenterFile its own.
struct RecenterFile {
    std::string pathForLog;                           // names the file in the log
    std::function<std::optional<FileStamp>()> stamp;  // nullopt: no file (or no config folder)
};

// %LOCALAPPDATA%\SimRacingXR\config\recenter.request (no file on other platforms or
// without LOCALAPPDATA).
RecenterFile systemRecenterFile();

class RecenterWatcher
{
public:
    using StampFunction = std::function<std::optional<FileStamp>()>;
    using LogSink = std::function<void(const std::string&)>;

    // The log line of request number `number`, written by whoever calls poll (the thread,
    // to its sink). The only place that says what a request does: M3 changes it there.
    static std::string requestLine(uint32_t number);

    // Calls stamp once, here, for the baseline. requests is incremented once per request
    // and must outlive the watcher; it can be read from any thread without a lock.
    RecenterWatcher(StampFunction stamp, std::atomic<uint32_t>& requests);
    ~RecenterWatcher();  // stop()

    RecenterWatcher(const RecenterWatcher&) = delete;
    RecenterWatcher& operator=(const RecenterWatcher&) = delete;

    // One check: true when it found a request and counted it. A changed stamp is read a
    // second time; if the two differ (the file is being replaced right now) nothing is
    // counted and the next check decides, so one press is never counted twice.
    bool poll();

    // Runs poll every periodMs on a thread, one line per request to sink. False, with the
    // cause, when the thread can't start. periodMs must be > 0.
    bool start(uint32_t periodMs, LogSink sink, std::string& error);
    // Wakes and joins the thread. Safe when not started and twice.
    void stop() noexcept;

private:
    const StampFunction m_stamp;
    std::atomic<uint32_t>& m_requests;

    std::mutex m_pollMutex;               // m_last; never taken on the frame path
    std::optional<FileStamp> m_last;  // the last stamp seen; nullopt: no file seen yet

    std::mutex m_threadMutex;
    std::condition_variable m_wake;
    bool m_stopping = false;
    std::thread m_thread;
};
}  // namespace srxr
