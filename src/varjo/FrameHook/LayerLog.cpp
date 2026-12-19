#include "LayerLog.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace srxr
{
namespace
{
int64_t steadyNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

LayerLog::LayerLog(uint32_t queueLines)
    : m_queue(queueLines > 0 ? queueLines : 1)
{
}

LayerLog::~LayerLog() { stop(); }

bool LayerLog::start(const std::filesystem::path& file)
{
    stop();

    std::error_code ignored;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ignored);
    }
    m_file.open(file, std::ios::out | std::ios::trunc | std::ios::binary);
    if (!m_file.is_open()) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_head = 0;
        m_count = 0;
        m_stopping = false;
    }
    m_startNs = steadyNs();
    m_writer = std::thread(&LayerLog::writerLoop, this);
    m_running.store(true, std::memory_order_release);
    return true;
}

void LayerLog::stop()
{
    m_running.store(false, std::memory_order_release);
    if (m_writer.joinable()) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        m_wake.notify_one();
        m_writer.join();
    }
    if (m_file.is_open()) {
        m_file.close();
    }
}

void LayerLog::write(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    enqueue(false, format, args);
    va_end(args);
}

void LayerLog::writeOutsideFrame(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    enqueue(true, format, args);
    va_end(args);
}

void LayerLog::enqueue(bool waitForLock, const char* format, va_list args)
{
    if (!running()) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    Line line;
    line.timeNs = steadyNs();
    std::vsnprintf(line.text, sizeof(line.text), format, args);

    std::unique_lock<std::mutex> lock(m_mutex, std::defer_lock);
    if (waitForLock) {
        lock.lock();
    } else if (!lock.try_lock()) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    // m_stopping is checked under the lock: once stop() has begun, no line is queued
    // that the writer would never write.
    if (m_stopping || m_count == m_queue.size()) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    m_queue[(m_head + m_count) % m_queue.size()] = line;
    m_count++;
    lock.unlock();
    m_wake.notify_one();
}

void LayerLog::writerLoop()
{
    char out[kLineBytes + 32];
    std::unique_lock<std::mutex> lock(m_mutex);
    for (;;) {
        m_wake.wait(lock, [this] { return m_count > 0 || m_stopping; });
        if (m_count == 0 && m_stopping) {
            break;
        }

        const Line line = m_queue[m_head];
        m_head = (m_head + 1) % m_queue.size();
        m_count--;
        lock.unlock();

        const double seconds = static_cast<double>(line.timeNs - m_startNs) / 1.0e9;
        const int length = std::snprintf(out, sizeof(out), "[%10.3f] %s\n", seconds, line.text);
        if (length > 0) {
            const size_t bytes = (std::min)(static_cast<size_t>(length), sizeof(out) - 1);
            m_file.write(out, static_cast<std::streamsize>(bytes));
            m_file.flush();
        }

        lock.lock();
    }
}
}  // namespace srxr
