#pragma once

// LayerLog: the layer's minimal text log, until diagnostics-dev's Logger replaces
// it through IF-09. Lines are queued by the caller and written to the file by a
// background thread, so the game thread never waits on disk.
//
// write() is for the per-frame path: it never blocks and never allocates. It
// formats into a fixed-size line, then takes the queue lock only with try_lock.
// If the lock is busy or the queue is full, the line is dropped and counted.
// writeOutsideFrame() is for setup and teardown lines: it waits for the lock, so
// a line is only dropped when the queue is full or the log is stopped.

#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace srxr
{
class LayerLog
{
public:
    static constexpr size_t kLineBytes = 320;  // longer lines are cut, never split; the summary line needs up to about 280

    // Allocates the queue. queueLines of 0 is treated as 1.
    explicit LayerLog(uint32_t queueLines);
    ~LayerLog();

    LayerLog(const LayerLog&) = delete;
    LayerLog& operator=(const LayerLog&) = delete;

    // Creates the folder, truncates the file and starts the writer thread.
    // Returns false, and stays stopped, if the file can't be opened. Call it
    // outside DllMain: it starts a thread.
    bool start(const std::filesystem::path& file);

    // Writes every queued line, stops the writer thread and closes the file.
    // Safe to call when stopped or twice.
    void stop();

    // printf-style. Never blocks; drops the line when stopped, busy or full.
    void write(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
        __attribute__((format(printf, 2, 3)))
#endif
        ;

    // printf-style, for lines outside the frame path. Waits for the queue lock;
    // drops the line only when stopped or full.
    void writeOutsideFrame(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
        __attribute__((format(printf, 2, 3)))
#endif
        ;

    bool running() const { return m_running.load(std::memory_order_acquire); }
    uint64_t droppedLines() const { return m_dropped.load(std::memory_order_relaxed); }

private:
    struct Line {
        int64_t timeNs = 0;  // steady clock when queued
        char text[kLineBytes] = {};
    };

    void enqueue(bool waitForLock, const char* format, va_list args);
    void writerLoop();

    std::vector<Line> m_queue;  // ring buffer, sized in the constructor
    size_t m_head = 0;          // oldest queued line
    size_t m_count = 0;         // queued lines
    bool m_stopping = false;
    std::mutex m_mutex;
    std::condition_variable m_wake;

    std::thread m_writer;
    std::ofstream m_file;
    int64_t m_startNs = 0;
    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_dropped{0};
};
}  // namespace srxr
