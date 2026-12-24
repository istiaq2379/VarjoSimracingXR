#include "MaskSettingsWatcher.h"

#include "MaskMath.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <utility>

namespace srxr
{
namespace
{
bool sameBox(const MaskSettings& a, const MaskSettings& b)
{
    for (int k = 0; k < 3; ++k) {
        if (a.boxCenterM[k] != b.boxCenterM[k] || a.boxSizeM[k] != b.boxSizeM[k] || a.boxRotationDeg[k] != b.boxRotationDeg[k]) {
            return false;
        }
    }
    return true;
}

bool blank(const std::string& text)
{
    return text.find_first_not_of(" \t\r\n") == std::string::npos;
}
}  // namespace

MaskBoxValues maskBoxValues(const MaskSettings& live, const MaskSettings& start)
{
    MaskBoxValues values;
    for (int k = 0; k < 3; ++k) {
        values.centerM[k] = live.boxCenterM[k];
        values.sizeM[k] = live.boxSizeM[k];
        values.rotationDeg[k] = live.boxRotationDeg[k];
    }
    if (sameBox(live, start)) {
        return values;  // liveFromStart stays exactly the identity
    }
    const auto box = [](const MaskSettings& s, mask::Vec3& center, mask::Quat& orientation, mask::Vec3& size) {
        center = {s.boxCenterM[0], s.boxCenterM[1], s.boxCenterM[2]};
        orientation = mask::fromYawPitchRollDeg(s.boxRotationDeg[0], s.boxRotationDeg[1], s.boxRotationDeg[2]);
        size = {s.boxSizeM[0], s.boxSizeM[1], s.boxSizeM[2]};
    };
    mask::Vec3 liveCenter, startCenter, liveSize, startSize;
    mask::Quat liveOrientation, startOrientation;
    box(live, liveCenter, liveOrientation, liveSize);
    box(start, startCenter, startOrientation, startSize);
    const mask::Mat4 liveFromStart =
        mask::multiply(mask::boxModel(liveCenter, liveOrientation, liveSize), mask::inverseBoxModel(startCenter, startOrientation, startSize));
    std::memcpy(values.liveFromStart, liveFromStart.m, sizeof(values.liveFromStart));
    return values;
}

MaskSettingsWatcher::MaskSettingsWatcher(MaskSettingsFile file, const MaskSettings& start, LiveMaskBox& box, int64_t logIntervalNs)
    : m_file(std::move(file))
    , m_env(snapshotMaskEnvironment(m_file.env))
    , m_start(start)
    , m_box(box)
    , m_logIntervalNs(logIntervalNs)
    , m_current(start)
{
}

MaskSettingsWatcher::~MaskSettingsWatcher() { stop(); }

void MaskSettingsWatcher::logBox(const char* prefix, std::vector<std::string>& logLines) const
{
    const MaskSettings& s = m_current;
    char text[256];
    std::snprintf(text, sizeof(text), "%s: size %.3f x %.3f x %.3f m, rotation yaw %.1f pitch %.1f roll %.1f deg, centre %.3f, %.3f, %.3f m", prefix,
        s.boxSizeM[0], s.boxSizeM[1], s.boxSizeM[2], s.boxRotationDeg[0], s.boxRotationDeg[1], s.boxRotationDeg[2], s.boxCenterM[0], s.boxCenterM[1],
        s.boxCenterM[2]);
    logLines.emplace_back(text);
}

void MaskSettingsWatcher::poll(int64_t nowNs, std::vector<std::string>& logLines)
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    ++m_checks;
    pollLocked(nowNs, logLines);
    // The rate limit's tail: a change held back is logged once the interval has passed,
    // so the value the slider settled on always reaches the log.
    if (m_pendingLog && (!m_loggedAny || nowNs - m_lastLogNs >= m_logIntervalNs)) {
        logBox("Mask box now (live)", logLines);
        m_loggedAny = true;
        m_lastLogNs = nowNs;
        m_pendingLog = false;
    }
}

void MaskSettingsWatcher::pollLocked(int64_t nowNs, std::vector<std::string>& logLines)
{
    const std::optional<MaskFileStamp> stamp = m_file.stat ? m_file.stat() : std::nullopt;
    if (!stamp.has_value()) {
        if (m_lastStamp.has_value() && !m_reportedMissing) {
            logLines.push_back("Mask settings: " + m_file.pathForLog + " is gone; the box in use stays until it is back");
            m_reportedMissing = true;
        }
        m_lastStamp.reset();  // re-read whatever comes back, even with the old stamp
        return;
    }
    m_reportedMissing = false;
    if (m_lastStamp.has_value() && *m_lastStamp == *stamp) {
        return;  // unchanged since the last read
    }
    const std::optional<std::string> text = m_file.read ? m_file.read() : std::nullopt;
    const std::optional<MaskFileStamp> after = m_file.stat ? m_file.stat() : std::nullopt;
    if (!text.has_value() || !after.has_value() || *after != *stamp) {
        return;  // can't be opened now, or still being written: the next check tries again
    }
    m_lastStamp = stamp;
    if (blank(*text)) {
        if (!m_reportedEmpty) {
            logLines.push_back("Mask settings: " + m_file.pathForLog + " is empty; ignored, the box in use stays");
            m_reportedEmpty = true;
        }
        return;
    }
    m_reportedEmpty = false;

    MaskSettings next;
    std::string error;
    if (!resolveMaskSettings(*text, m_env, next, error)) {
        if (error != m_lastError) {
            char box[160];
            std::snprintf(box, sizeof(box), "size %.3f x %.3f x %.3f m, rotation %.1f, %.1f, %.1f deg", m_current.boxSizeM[0], m_current.boxSizeM[1],
                m_current.boxSizeM[2], m_current.boxRotationDeg[0], m_current.boxRotationDeg[1], m_current.boxRotationDeg[2]);
            logLines.push_back("Mask settings: refused " + m_file.pathForLog + " (" + error + "); the box in use stays (" + box + ")");
            m_lastError = error;
        }
        return;
    }
    m_lastError.clear();

    const std::string restartKeys = restartKeysChanged(m_start, next);
    if (restartKeys != m_lastRestartKeys) {
        if (!restartKeys.empty()) {
            logLines.push_back("Mask settings: " + restartKeys + " changed in " + m_file.pathForLog +
                               "; only the box's centre, size and rotation are live, the rest needs a game restart and is ignored until then");
        }
        m_lastRestartKeys = restartKeys;
    }

    if (sameBox(next, m_current)) {
        return;
    }
    m_current = next;
    m_box.publish(maskBoxValues(m_current, m_start));
    ++m_applied;
    if (!m_loggedAny || nowNs - m_lastLogNs >= m_logIntervalNs) {
        logBox("Mask box now (live)", logLines);
        m_loggedAny = true;
        m_lastLogNs = nowNs;
        m_pendingLog = false;
    } else {
        m_pendingLog = true;
    }
}

bool MaskSettingsWatcher::start(uint32_t periodMs, ClockNs clock, LogSink sink, std::string& error)
{
    stop();
    if (periodMs == 0 || !clock) {
        error = "no period or no clock";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_threadMutex);
        m_stopping = false;
    }
    try {
        m_thread = std::thread([this, periodMs, clock = std::move(clock), sink = std::move(sink)]() {
            std::vector<std::string> lines;
            std::unique_lock<std::mutex> lock(m_threadMutex);
            while (!m_stopping) {
                if (m_wake.wait_for(lock, std::chrono::milliseconds(periodMs), [this]() { return m_stopping; })) {
                    break;
                }
                lock.unlock();
                try {
                    lines.clear();
                    poll(clock(), lines);
                    for (const std::string& line : lines) {
                        if (sink) {
                            sink(line);
                        }
                    }
                } catch (...) {
                    // A failed check (out of memory, say) leaves the box as it is; the next one tries again.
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

void MaskSettingsWatcher::stop() noexcept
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

uint64_t MaskSettingsWatcher::appliedChanges() const
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    return m_applied;
}

uint64_t MaskSettingsWatcher::checks() const
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    return m_checks;
}
}  // namespace srxr
