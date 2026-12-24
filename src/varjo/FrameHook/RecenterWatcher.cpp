#include "RecenterWatcher.h"

#include <chrono>
#include <exception>
#include <filesystem>
#include <utility>

namespace srxr
{
RecenterFile systemRecenterFile()
{
    const std::filesystem::path file = systemConfigFile("recenter.request");
    RecenterFile out;
    out.pathForLog = file.u8string();  // C++17: a std::string of UTF-8 bytes (the log is UTF-8)
    out.stamp = [file]() { return stampFile(file); };
    return out;
}

std::string RecenterWatcher::requestLine(uint32_t number)
{
    return "Recenter request " + std::to_string(number) + " received; this layer has no mask to move yet";
}

RecenterWatcher::RecenterWatcher(StampFunction stamp, std::atomic<uint32_t>& requests)
    : m_stamp(std::move(stamp))
    , m_requests(requests)
    , m_last(m_stamp ? m_stamp() : std::nullopt)
{
}

RecenterWatcher::~RecenterWatcher() { stop(); }

bool RecenterWatcher::poll()
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    const std::optional<FileStamp> stamp = m_stamp ? m_stamp() : std::nullopt;
    if (!stamp.has_value()) {
        return false;  // no file, or a check that failed: m_last stays, so only a new stamp is a request
    }
    if (m_last.has_value() && *m_last == *stamp) {
        return false;
    }
    const std::optional<FileStamp> again = m_stamp();
    if (!again.has_value() || *again != *stamp) {
        return false;  // being replaced right now: m_last stays, so the next check sees the change
    }
    m_last = stamp;
    m_requests.fetch_add(1, std::memory_order_release);
    return true;
}

bool RecenterWatcher::start(uint32_t periodMs, LogSink sink, std::string& error)
{
    stop();
    if (periodMs == 0) {
        error = "no period";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_threadMutex);
        m_stopping = false;
    }
    try {
        m_thread = std::thread([this, periodMs, sink = std::move(sink)]() {
            std::unique_lock<std::mutex> lock(m_threadMutex);
            while (!m_stopping) {
                if (m_wake.wait_for(lock, std::chrono::milliseconds(periodMs), [this]() { return m_stopping; })) {
                    break;
                }
                lock.unlock();
                try {
                    if (poll() && sink) {
                        sink(requestLine(m_requests.load(std::memory_order_relaxed)));
                    }
                } catch (...) {
                    // A failed check (out of memory, say) counts nothing; the next one tries again.
                }
                lock.lock();
            }
        });
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    return true;
}

void RecenterWatcher::stop() noexcept
{
    try {
        {
            std::lock_guard<std::mutex> lock(m_threadMutex);
            m_stopping = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    } catch (...) {
        // join can only fail on a thread that isn't joinable or is this one; neither happens here.
    }
}
}  // namespace srxr
