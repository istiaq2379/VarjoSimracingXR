#include "MaskSwitchWatcher.h"

#include <chrono>
#include <exception>
#include <filesystem>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace srxr
{
namespace
{
MaskSwitchesRead readSwitchesFile(const std::filesystem::path& file)
{
    MaskSwitchesRead out;
#if defined(_WIN32)
    if (file.empty()) {
        return out;
    }
    std::string text(kMaskSwitchesMaxBytes + 1, '\0');  // before the handle, so a throw can't leak it
    // Full sharing, so other programs can use the file meanwhile. Windows can still refuse
    // to replace it while it is open here; the launcher tries again (WinUtil's replaceFile).
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        out.status = code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ? MaskSwitchesRead::Status::Missing : MaskSwitchesRead::Status::Unreadable;
        return out;
    }
    std::size_t filled = 0;
    bool ok = true;
    while (filled < text.size()) {
        DWORD got = 0;
        ok = ReadFile(handle, &text[filled], static_cast<DWORD>(text.size() - filled), &got, nullptr) != 0;
        if (!ok || got == 0) {
            break;
        }
        filled += got;
    }
    CloseHandle(handle);
    if (!ok) {
        out.status = MaskSwitchesRead::Status::Unreadable;
        return out;
    }
    text.resize(filled);
    out.text = std::move(text);
    out.status = MaskSwitchesRead::Status::Ok;
#else
    (void)file;  // systemConfigFile has no folder here
#endif
    return out;
}
}  // namespace

MaskSwitchesFile systemMaskSwitchesFile()
{
    const std::filesystem::path file = systemConfigFile("mask-switches.cfg");
    MaskSwitchesFile out;
    out.pathForLog = file.u8string();  // C++17: a std::string of UTF-8 bytes (the log is UTF-8)
    out.stamp = [file]() { return stampFile(file); };
    out.read = [file]() { return readSwitchesFile(file); };
    return out;
}

MaskSwitchWatcher::MaskSwitchWatcher(MaskSwitchesFile file, std::atomic<uint32_t>& packed)
    : m_file(std::move(file))
    , m_packed(packed)
{
}

MaskSwitchWatcher::~MaskSwitchWatcher() { stop(); }

std::vector<std::string> MaskSwitchWatcher::poll()
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    const bool first = m_firstPoll;
    m_firstPoll = false;

    // Publishes the state, then says so: on the first poll always, later only on a change.
    const auto publish = [&](const MaskSwitches& state, const std::string& where) {
        const bool changed = state != m_state;
        m_state = state;
        m_packed.store(packMaskSwitches(state), std::memory_order_release);
        std::vector<std::string> lines;
        if (first || changed) {
            lines.push_back("Mask switches: " + describeMaskSwitches(state) + " (" + where + ")");
        }
        return lines;
    };
    const std::string path = m_file.pathForLog.empty() ? "the config folder, which is unknown" : m_file.pathForLog;
    const auto tryLater = [&]() {
        return first ? publish(m_state, "can't read " + path + " now; trying again") : std::vector<std::string>();
    };

    const std::optional<FileStamp> stamp = m_file.stamp();
    if (!stamp.has_value()) {
        if (m_file.read().status != MaskSwitchesRead::Status::Missing) {
            m_missingChecks = 0;
            return tryLater();
        }
        if (first) {
            return publish(MaskSwitches{}, "no file at " + path);
        }
        if (m_missingChecks < kChecksUntilGone) {
            m_missingChecks++;
        }
        if (m_missingChecks < kChecksUntilGone) {
            return {};
        }
        m_last.reset();  // a file that comes back is read again, whatever its stamp
        return publish(MaskSwitches{}, "no file at " + path + " any more");
    }
    m_missingChecks = 0;
    if (m_last.has_value() && *m_last == *stamp) {
        return {};
    }

    const MaskSwitchesRead read = m_file.read();
    const std::optional<FileStamp> again = m_file.stamp();
    if (read.status != MaskSwitchesRead::Status::Ok || !again.has_value() || *again != *stamp) {
        return tryLater();  // being replaced, or in use: m_last stays, so the next check reads it
    }
    MaskSwitchesParse parsed = parseMaskSwitches(read.text);
    std::vector<std::string> lines =
        parsed.switches.has_value() ? publish(*parsed.switches, "from " + path) : publish(m_state, "not from " + path + ", which is refused");
    for (std::string& warning : parsed.warnings) {
        lines.push_back(std::move(warning));
    }
    m_last = stamp;
    return lines;
}

bool MaskSwitchWatcher::start(uint32_t periodMs, LogSink sink, std::string& error)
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
                    for (const std::string& line : poll()) {
                        if (sink) {
                            sink(line);
                        }
                    }
                } catch (...) {
                    // A failed check (out of memory, say) must not end the game; the next one tries again.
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

void MaskSwitchWatcher::stop() noexcept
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
