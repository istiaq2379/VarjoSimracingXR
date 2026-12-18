#include "FrameTimer.h"

#include <algorithm>
#include <cmath>

namespace srxr
{
namespace
{
constexpr double kNsPerMs = 1.0e6;

int64_t nonNegative(int64_t value) { return value < 0 ? 0 : value; }

void push(std::vector<int64_t>& samples, size_t limit, int64_t value, uint32_t& dropped)
{
    if (samples.size() < limit) {
        samples.push_back(value);  // limit <= reserved capacity: no allocation
    } else {
        dropped++;
    }
}
}  // namespace

FrameTimer::FrameTimer(int64_t windowNs, uint32_t capacityFrames)
    : m_windowNs(windowNs > 0 ? windowNs : 1)
    , m_capacityFrames(capacityFrames > 0 ? capacityFrames : 1)
{
    m_wait.reserve(m_capacityFrames);
    m_end.reserve(m_capacityFrames);
    m_hook.reserve(2u * m_capacityFrames);  // one wait and one end hook per frame
    m_hookPerFrame.reserve(m_capacityFrames);
    m_scratch.reserve(2u * m_capacityFrames);
}

void FrameTimer::addWaitFrame(int64_t durationNs, int64_t predictedDisplayTimeNs, int64_t predictedDisplayPeriodNs)
{
    push(m_wait, m_capacityFrames, nonNegative(durationNs), m_dropped);

    if (m_haveLastDisplay && predictedDisplayPeriodNs > 0) {
        const int64_t delta = predictedDisplayTimeNs - m_lastDisplayNs;
        // More than half a period past the next expected display time means whole periods were skipped.
        if (2 * delta > 3 * predictedDisplayPeriodNs) {
            const double periods = std::round(static_cast<double>(delta) / static_cast<double>(predictedDisplayPeriodNs));
            m_missed += static_cast<uint32_t>(periods) - 1u;
        }
    }
    m_lastDisplayNs = predictedDisplayTimeNs;
    m_haveLastDisplay = true;

    if (!m_haveWindowStart) {
        m_windowStartDisplayNs = predictedDisplayTimeNs;
        m_haveWindowStart = true;
    }
}

void FrameTimer::addHook(int64_t durationNs, HookCall call)
{
    const int64_t value = nonNegative(durationNs);
    push(m_hook, 2u * static_cast<size_t>(m_capacityFrames), value, m_dropped);
    if (call == HookCall::WaitFrame) {
        // A new frame starts. A wait whose end never reached the timer is dropped
        // here, so it can't inflate the next frame.
        m_frameHookNs = value;
    } else {
        push(m_hookPerFrame, m_capacityFrames, m_frameHookNs + value, m_dropped);
        m_frameHookNs = 0;
    }
}

bool FrameTimer::addEndFrame(int64_t durationNs, FrameTimingSummary& out)
{
    push(m_end, m_capacityFrames, nonNegative(durationNs), m_dropped);

    const bool spanReached = m_haveWindowStart && (m_lastDisplayNs - m_windowStartDisplayNs) >= m_windowNs;
    const bool anyFull = m_end.size() >= m_capacityFrames || m_wait.size() >= m_capacityFrames ||
                         m_hook.size() >= 2u * static_cast<size_t>(m_capacityFrames) || m_hookPerFrame.size() >= m_capacityFrames;
    if (!spanReached && !anyFull) {
        return false;
    }
    closeWindow(out);
    return true;
}

void FrameTimer::reset()
{
    m_wait.clear();
    m_end.clear();
    m_hook.clear();
    m_hookPerFrame.clear();
    m_frameHookNs = 0;
    m_haveWindowStart = false;
    m_haveLastDisplay = false;
    m_windowStartDisplayNs = 0;
    m_lastDisplayNs = 0;
    m_missed = 0;
    m_dropped = 0;
}

DurationStats FrameTimer::stats(const std::vector<int64_t>& samples)
{
    DurationStats result;
    if (samples.empty()) {
        return result;
    }
    result.count = static_cast<uint32_t>(samples.size());

    int64_t sum = 0;
    int64_t maximum = 0;
    for (const int64_t value : samples) {
        sum += value;
        maximum = (std::max)(maximum, value);
    }

    // Nearest rank: 1-based rank ceil(0.99 * n), so index rank - 1.
    m_scratch.assign(samples.begin(), samples.end());  // fits the reserved capacity: no allocation
    const size_t rank = static_cast<size_t>(std::ceil(0.99 * static_cast<double>(samples.size())));
    const size_t index = rank > 0 ? rank - 1 : 0;
    std::nth_element(m_scratch.begin(), m_scratch.begin() + static_cast<std::ptrdiff_t>(index), m_scratch.end());

    result.meanMs = static_cast<double>(sum) / static_cast<double>(samples.size()) / kNsPerMs;
    result.p99Ms = static_cast<double>(m_scratch[index]) / kNsPerMs;
    result.maxMs = static_cast<double>(maximum) / kNsPerMs;
    return result;
}

void FrameTimer::closeWindow(FrameTimingSummary& out)
{
    out = FrameTimingSummary{};
    out.frames = static_cast<uint32_t>(m_end.size());
    out.displaySpanMs = m_haveWindowStart ? static_cast<double>(m_lastDisplayNs - m_windowStartDisplayNs) / kNsPerMs : 0.0;
    out.waitFrame = stats(m_wait);
    out.endFrame = stats(m_end);
    out.hook = stats(m_hook);
    out.hookPerFrame = stats(m_hookPerFrame);
    out.missedFrames = m_missed;
    out.droppedSamples = m_dropped;

    // Start the next window. The last display time is kept so missed frames are
    // still counted across the window boundary, and so is the own time of the frame
    // in progress, whose end call adds its sample to the next window.
    m_wait.clear();
    m_end.clear();
    m_hook.clear();
    m_hookPerFrame.clear();
    m_haveWindowStart = false;
    m_missed = 0;
    m_dropped = 0;
}
}  // namespace srxr
