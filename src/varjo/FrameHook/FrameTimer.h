#pragma once

// FrameTimer: per-frame timing of the game's xrWaitFrame and xrEndFrame calls,
// summarised once per window. Plain C++ with no OpenXR or platform dependency,
// so it is unit-tested on its own.
//
// All memory is allocated in the constructor. The add* calls never allocate,
// so they are safe on the per-frame path. The class is not thread-safe: the
// caller serialises access (FrameHookLayer uses a try_lock).

#include <cstdint>
#include <vector>

namespace srxr
{
// Statistics of one kind of duration over one window, in milliseconds.
// p99Ms is the 99th percentile by nearest rank: the value at 1-based rank
// ceil(0.99 * count) after sorting. All fields are 0 when count is 0.
struct DurationStats {
    uint32_t count = 0;
    double meanMs = 0.0;
    double p99Ms = 0.0;
    double maxMs = 0.0;
};

// One window of frame timing.
struct FrameTimingSummary {
    uint32_t frames = 0;          // xrEndFrame calls in the window
    double displaySpanMs = 0.0;   // last minus first predicted display time of the window's xrWaitFrame calls
    DurationStats waitFrame;      // time spent in the downstream xrWaitFrame
    DurationStats endFrame;       // time spent in the downstream xrEndFrame
    DurationStats hook;           // the layer's own time per hooked call (wait and end separately), downstream excluded
    DurationStats hookPerFrame;   // the layer's own time per frame (its wait and end calls together): SR-07's statistic
    uint32_t missedFrames = 0;    // display periods skipped between consecutive xrWaitFrame results
    uint32_t droppedSamples = 0;  // samples not stored because a window buffer was full
};

// Which hooked call an own-time sample comes from.
enum class HookCall { WaitFrame, EndFrame };

class FrameTimer
{
public:
    // windowNs: predicted display time one window covers before it is summarised.
    // capacityFrames: frames stored per window. A window also closes when it is full,
    // so the summary stays correct whatever the refresh rate.
    FrameTimer(int64_t windowNs, uint32_t capacityFrames);

    // A completed downstream xrWaitFrame: how long it took, and the predicted display
    // time and period it returned. Negative durations count as 0.
    void addWaitFrame(int64_t durationNs, int64_t predictedDisplayTimeNs, int64_t predictedDisplayPeriodNs);

    // The layer's own time in one hooked call, downstream time excluded. Each call is
    // one per-call sample. An EndFrame call also makes one per-frame sample: its own
    // time plus that of the latest WaitFrame call since the previous EndFrame, if any.
    void addHook(int64_t durationNs, HookCall call);

    // A completed downstream xrEndFrame. Returns true and fills out when this frame
    // closes the window: the window's display span reached windowNs, or it is full.
    bool addEndFrame(int64_t durationNs, FrameTimingSummary& out);

    // Drops the current window and the missed-frame history.
    void reset();

private:
    DurationStats stats(const std::vector<int64_t>& samples);
    void closeWindow(FrameTimingSummary& out);

    int64_t m_windowNs;
    uint32_t m_capacityFrames;

    std::vector<int64_t> m_wait;
    std::vector<int64_t> m_end;
    std::vector<int64_t> m_hook;
    std::vector<int64_t> m_hookPerFrame;
    std::vector<int64_t> m_scratch;
    int64_t m_frameHookNs = 0;  // own time of the latest WaitFrame call since the last EndFrame

    bool m_haveWindowStart = false;
    int64_t m_windowStartDisplayNs = 0;
    int64_t m_lastDisplayNs = 0;
    bool m_haveLastDisplay = false;
    uint32_t m_missed = 0;
    uint32_t m_dropped = 0;
};
}  // namespace srxr
