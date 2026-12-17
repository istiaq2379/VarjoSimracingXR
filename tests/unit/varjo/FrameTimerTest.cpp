// UT-25 (proposed): FrameTimer, the per-window timing of the game's xrWaitFrame and
// xrEndFrame calls. Written from the design in src/varjo/FrameHook/FrameTimer.h:
// a window closes when its display span reaches windowNs or a buffer is full; stats
// are mean, nearest-rank p99 and max in ms; missed frames are counted when two
// consecutive predicted display times are more than 1.5 periods apart, as
// round(delta / period) - 1, and carry across windows; negative durations count as 0;
// hookPerFrameMeanMs is the window's total hook time divided by its frames (0b4fdda);
// reset() clears everything; the add* calls never allocate.

#include <gtest/gtest.h>

#include <cstdint>

#include "FrameHookTestSupport.hpp"
#include "FrameTimer.h"

namespace
{
constexpr int64_t kMs = 1'000'000;
constexpr int64_t kUs = 1'000;
constexpr double kTolMs = 1e-9;

// One frame as the layer reports it: the downstream xrWaitFrame, the layer's own time
// in the wait hook and the end hook, then the downstream xrEndFrame.
struct Frame {
    int64_t waitNs = 1 * kMs;
    int64_t displayNs = 0;
    int64_t periodNs = 10 * kMs;
    int64_t waitHookNs = 10 * kUs;
    int64_t endHookNs = 30 * kUs;
    int64_t endNs = 2 * kMs;
};

bool runFrame(srxr::FrameTimer& timer, const Frame& frame, srxr::FrameTimingSummary& out)
{
    timer.addWaitFrame(frame.waitNs, frame.displayNs, frame.periodNs);
    timer.addHook(frame.waitHookNs);
    timer.addHook(frame.endHookNs);
    return timer.addEndFrame(frame.endNs, out);
}

Frame frameAt(int64_t displayNs)
{
    Frame f;
    f.displayNs = displayNs;
    return f;
}
}  // namespace

TEST(FrameTimer, UT25_WindowClosesWhenDisplaySpanReachesWindow)
{
    srxr::FrameTimer timer(1000 * kMs, 1000);
    srxr::FrameTimingSummary out;

    // 10 ms frames from display time 5 s: the span reaches 1000 ms exactly at the 101st frame.
    for (int k = 0; k <= 100; ++k) {
        const bool closed = runFrame(timer, frameAt(5000 * kMs + k * 10 * kMs), out);
        if (k < 100) {
            ASSERT_FALSE(closed) << "closed early at frame " << k;
        } else {
            ASSERT_TRUE(closed) << "didn't close when the span reached the window";
        }
    }
    EXPECT_EQ(101u, out.frames);
    EXPECT_NEAR(1000.0, out.displaySpanMs, kTolMs);
    EXPECT_EQ(101u, out.waitFrame.count);
    EXPECT_EQ(101u, out.endFrame.count);
    EXPECT_EQ(202u, out.hook.count);
    EXPECT_EQ(0u, out.missedFrames);
    EXPECT_EQ(0u, out.droppedSamples);

    // The next window starts at the next xrWaitFrame and closes the same way.
    srxr::FrameTimingSummary second;
    for (int k = 101; k <= 201; ++k) {
        const bool closed = runFrame(timer, frameAt(5000 * kMs + k * 10 * kMs), second);
        if (k < 201) {
            ASSERT_FALSE(closed) << "second window closed early at frame " << k;
        } else {
            ASSERT_TRUE(closed) << "second window didn't close";
        }
    }
    EXPECT_EQ(101u, second.frames);
    EXPECT_NEAR(1000.0, second.displaySpanMs, kTolMs);
    EXPECT_EQ(0u, second.missedFrames);
}

TEST(FrameTimer, UT25_WindowClosesWhenFullWithoutDroppingSamples)
{
    srxr::FrameTimer timer(1000 * kMs, 4);
    srxr::FrameTimingSummary out;

    for (int window = 0; window < 2; ++window) {
        SCOPED_TRACE(window == 0 ? "first window" : "second window");
        for (int k = 0; k < 4; ++k) {
            const bool closed = runFrame(timer, frameAt((window * 4 + k) * 10 * kMs), out);
            ASSERT_EQ(k == 3, closed) << "frame " << k;
        }
        EXPECT_EQ(4u, out.frames);
        EXPECT_NEAR(30.0, out.displaySpanMs, kTolMs);
        EXPECT_EQ(4u, out.waitFrame.count);
        EXPECT_EQ(4u, out.endFrame.count);
        // Two hooked calls per frame: a window of full frames keeps every hook sample.
        EXPECT_EQ(8u, out.hook.count);
        EXPECT_EQ(0u, out.droppedSamples);
        EXPECT_NEAR(0.040, out.hookPerFrameMeanMs, kTolMs);  // 10 + 30 us a frame
    }
}

TEST(FrameTimer, UT25_SamplesBeyondABufferAreDroppedAndCounted)
{
    // Six xrWaitFrame results and one xrEndFrame in a window of 4: the wait buffer fills,
    // two samples are dropped, and the full window closes at the xrEndFrame.
    {
        srxr::FrameTimer timer(1000 * kMs, 4);
        srxr::FrameTimingSummary out;
        for (int i = 0; i < 6; ++i) timer.addWaitFrame(1 * kMs, 100 * kMs, 10 * kMs);
        EXPECT_TRUE(timer.addEndFrame(2 * kMs, out));
        EXPECT_EQ(1u, out.frames);
        EXPECT_EQ(4u, out.waitFrame.count);
        EXPECT_EQ(1u, out.endFrame.count);
        EXPECT_EQ(2u, out.droppedSamples);
    }
    // Twenty hook samples and one frame: whatever the hook buffer holds is kept, the rest counted.
    {
        srxr::FrameTimer timer(1000 * kMs, 4);
        srxr::FrameTimingSummary out;
        for (int i = 0; i < 20; ++i) timer.addHook(5 * kUs);
        timer.addWaitFrame(1 * kMs, 100 * kMs, 10 * kMs);
        EXPECT_TRUE(timer.addEndFrame(2 * kMs, out));
        EXPECT_GT(out.droppedSamples, 0u);
        EXPECT_EQ(20u, out.hook.count + out.droppedSamples);
    }
}

TEST(FrameTimer, UT25_StatsAreMeanNearestRankP99AndMax)
{
    // 150 frames close the window by filling it. Nearest rank: ceil(0.99 * 150) = 149.
    srxr::FrameTimer timer(1'000'000 * kMs, 150);
    srxr::FrameTimingSummary out;
    bool closed = false;
    for (int k = 0; k < 150; ++k) {
        Frame f = frameAt(k * 10 * kMs);
        f.waitNs = ((k * 7) % 150 + 1) * kMs;              // 1..150 ms, not in order
        f.endNs = (k == 40 ? 9 : k == 90 ? 7 : 1) * kMs;  // 148 x 1 ms, one 7 ms, one 9 ms
        closed = runFrame(timer, f, out);
        if (k < 149) {
            ASSERT_FALSE(closed) << "closed early at frame " << k;
        }
    }
    ASSERT_TRUE(closed);
    EXPECT_EQ(150u, out.frames);

    EXPECT_EQ(150u, out.waitFrame.count);
    EXPECT_NEAR(75.5, out.waitFrame.meanMs, kTolMs);
    EXPECT_NEAR(149.0, out.waitFrame.p99Ms, kTolMs);
    EXPECT_NEAR(150.0, out.waitFrame.maxMs, kTolMs);

    EXPECT_EQ(150u, out.endFrame.count);
    EXPECT_NEAR(164.0 / 150.0, out.endFrame.meanMs, kTolMs);
    EXPECT_NEAR(7.0, out.endFrame.p99Ms, kTolMs);
    EXPECT_NEAR(9.0, out.endFrame.maxMs, kTolMs);

    EXPECT_EQ(300u, out.hook.count);
    EXPECT_NEAR(0.020, out.hook.meanMs, kTolMs);
    EXPECT_NEAR(0.030, out.hook.p99Ms, kTolMs);
    EXPECT_NEAR(0.030, out.hook.maxMs, kTolMs);
    // Per frame: (150 x 10 us + 150 x 30 us) / 150 frames.
    EXPECT_NEAR(0.040, out.hookPerFrameMeanMs, kTolMs);
}

TEST(FrameTimer, UT25_HookPerFrameMeanIsWindowHookTimeOverFrames)
{
    // Three frames, with 1, 2 and 3 hooked calls of 1 ms: 6 ms over 3 frames is 2 ms a
    // frame, while the mean per call is 1 ms.
    srxr::FrameTimer timer(1000 * kMs, 3);
    srxr::FrameTimingSummary out;
    bool closed = false;
    for (int k = 0; k < 3; ++k) {
        timer.addWaitFrame(1 * kMs, k * 10 * kMs, 10 * kMs);
        for (int h = 0; h <= k; ++h) timer.addHook(1 * kMs);
        closed = timer.addEndFrame(1 * kMs, out);
    }
    ASSERT_TRUE(closed);
    EXPECT_EQ(3u, out.frames);
    EXPECT_EQ(6u, out.hook.count);
    EXPECT_NEAR(1.0, out.hook.meanMs, kTolMs);
    EXPECT_NEAR(2.0, out.hookPerFrameMeanMs, kTolMs);

    // The next window starts its total again.
    for (int k = 3; k < 6; ++k) {
        timer.addWaitFrame(1 * kMs, k * 10 * kMs, 10 * kMs);
        timer.addHook(3 * kMs);
        closed = timer.addEndFrame(1 * kMs, out);
    }
    ASSERT_TRUE(closed);
    EXPECT_NEAR(3.0, out.hookPerFrameMeanMs, kTolMs);
}

TEST(FrameTimer, UT25_StatsWithNoSamplesAreZero)
{
    srxr::FrameTimer timer(1000 * kMs, 2);
    srxr::FrameTimingSummary out;
    bool closed = false;
    for (int k = 0; k < 2; ++k) {
        timer.addWaitFrame(1 * kMs, k * 10 * kMs, 10 * kMs);  // no addHook in this window
        closed = timer.addEndFrame(1 * kMs, out);
    }
    ASSERT_TRUE(closed);
    EXPECT_EQ(0u, out.hook.count);
    EXPECT_EQ(0.0, out.hook.meanMs);
    EXPECT_EQ(0.0, out.hook.p99Ms);
    EXPECT_EQ(0.0, out.hook.maxMs);
    EXPECT_EQ(0.0, out.hookPerFrameMeanMs);
}

TEST(FrameTimer, UT25_NegativeDurationsCountAsZero)
{
    srxr::FrameTimer timer(1000 * kMs, 2);
    srxr::FrameTimingSummary out;

    timer.addWaitFrame(-5 * kMs, 0, 10 * kMs);
    timer.addHook(-1 * kMs);
    EXPECT_FALSE(timer.addEndFrame(-2 * kMs, out));
    timer.addWaitFrame(3 * kMs, 10 * kMs, 10 * kMs);
    timer.addHook(4 * kMs);
    ASSERT_TRUE(timer.addEndFrame(-1 * kMs, out));

    EXPECT_EQ(2u, out.waitFrame.count);
    EXPECT_NEAR(1.5, out.waitFrame.meanMs, kTolMs);
    EXPECT_NEAR(3.0, out.waitFrame.p99Ms, kTolMs);
    EXPECT_NEAR(3.0, out.waitFrame.maxMs, kTolMs);

    EXPECT_EQ(2u, out.endFrame.count);
    EXPECT_EQ(0.0, out.endFrame.meanMs);
    EXPECT_EQ(0.0, out.endFrame.p99Ms);
    EXPECT_EQ(0.0, out.endFrame.maxMs);

    EXPECT_EQ(2u, out.hook.count);
    EXPECT_NEAR(2.0, out.hook.meanMs, kTolMs);
    EXPECT_NEAR(4.0, out.hook.maxMs, kTolMs);
    EXPECT_NEAR(2.0, out.hookPerFrameMeanMs, kTolMs);  // (0 + 4 ms) / 2 frames
}

TEST(FrameTimer, UT25_CountsMissedFramesBetweenDisplayTimes)
{
    // Display times in ms with a 10 ms period. Gaps: 20 -> 1 missed, 30 -> 2,
    // 15 (exactly 1.5 periods, not more) -> 0, 16 -> round(1.6) - 1 = 1. Total 4.
    // The window is 111 ms, so the last frame closes it.
    const int64_t displayMs[] = {0, 10, 20, 40, 50, 80, 95, 111};
    srxr::FrameTimer timer(111 * kMs, 100);
    srxr::FrameTimingSummary out;
    bool closed = false;
    for (int64_t ms : displayMs) closed = runFrame(timer, frameAt(ms * kMs), out);
    ASSERT_TRUE(closed);
    EXPECT_EQ(8u, out.frames);
    EXPECT_EQ(4u, out.missedFrames);
}

TEST(FrameTimer, UT25_MissedFramesCarryAcrossWindows)
{
    srxr::FrameTimer timer(100 * kMs, 100);
    srxr::FrameTimingSummary first;
    srxr::FrameTimingSummary second;

    // Window 1: 0..100 ms, no gap.
    bool closed = false;
    for (int64_t ms = 0; ms <= 100; ms += 10) closed = runFrame(timer, frameAt(ms * kMs), first);
    ASSERT_TRUE(closed);
    EXPECT_EQ(0u, first.missedFrames);

    // Window 2 starts 30 ms after window 1's last frame: 2 missed, counted in window 2.
    closed = false;
    for (int64_t ms = 130; ms <= 230; ms += 10) closed = runFrame(timer, frameAt(ms * kMs), second);
    ASSERT_TRUE(closed);
    EXPECT_EQ(11u, second.frames);
    EXPECT_EQ(2u, second.missedFrames);

    // Window 3 has no gap: its count starts again from 0.
    srxr::FrameTimingSummary third;
    closed = false;
    for (int64_t ms = 240; ms <= 340; ms += 10) closed = runFrame(timer, frameAt(ms * kMs), third);
    ASSERT_TRUE(closed);
    EXPECT_EQ(0u, third.missedFrames);
}

TEST(FrameTimer, UT25_ResetClearsWindowAndMissedHistory)
{
    {
        srxr::FrameTimer timer(100 * kMs, 100);
        srxr::FrameTimingSummary out;
        // Two missed frames (a 30 ms gap) in the window that reset() drops.
        for (int64_t ms : {0, 10, 40}) EXPECT_FALSE(runFrame(timer, frameAt(ms * kMs), out));
        timer.reset();
        // A 460 ms gap since the frame before the reset: no missed frames, and the
        // window holds only the frames after the reset.
        bool closed = false;
        for (int64_t ms = 500; ms <= 600; ms += 10) closed = runFrame(timer, frameAt(ms * kMs), out);
        ASSERT_TRUE(closed);
        EXPECT_EQ(11u, out.frames);
        EXPECT_EQ(11u, out.waitFrame.count);
        EXPECT_NEAR(100.0, out.displaySpanMs, kTolMs);
        EXPECT_EQ(0u, out.missedFrames);
    }
    {
        // Dropped samples are part of the window and go with it.
        srxr::FrameTimer timer(1000 * kMs, 4);
        srxr::FrameTimingSummary out;
        for (int i = 0; i < 20; ++i) timer.addHook(5 * kUs);
        timer.reset();
        bool closed = false;
        for (int k = 0; k < 4; ++k) {
            timer.addWaitFrame(1 * kMs, k * 10 * kMs, 10 * kMs);
            timer.addHook(5 * kUs);
            closed = timer.addEndFrame(1 * kMs, out);
        }
        ASSERT_TRUE(closed);
        EXPECT_EQ(4u, out.hook.count);
        EXPECT_EQ(0u, out.droppedSamples);
    }
}

TEST(FrameTimer, UT25_AddCallsDontAllocate)
{
    srxr::FrameTimer timer(100 * kMs, 64);
    srxr::FrameTimingSummary out;
    int windows = 0;

    srxr_test::startCountingAllocations();
    for (int k = 0; k < 40; ++k) {
        // A 30 ms gap at frame 20, so the missed-frame path runs too.
        if (runFrame(timer, frameAt(k * 10 * kMs + (k >= 20 ? 20 * kMs : 0)), out)) ++windows;
    }
    for (int i = 0; i < 200; ++i) timer.addHook(1 * kUs);  // past the buffer: dropped, still no allocation
    timer.addWaitFrame(1 * kMs, 1000 * kMs, 10 * kMs);
    if (timer.addEndFrame(1 * kMs, out)) ++windows;
    const uint64_t allocations = srxr_test::stopCountingAllocations();

    EXPECT_GE(windows, 3);  // the count covered closing windows too
    EXPECT_EQ(0u, allocations);
}
