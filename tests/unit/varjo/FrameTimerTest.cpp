// UT-25 (proposed): FrameTimer, the per-window timing of the game's xrWaitFrame and
// xrEndFrame calls. Written from the design in src/varjo/FrameHook/FrameTimer.h:
// a window closes when its display span reaches windowNs or a buffer is full; stats
// are mean, nearest-rank p99 and max in ms; missed frames are counted when two
// consecutive predicted display times are more than 1.5 periods apart, as
// round(delta / period) - 1, and carry across windows; negative durations count as 0;
// reset() clears everything; the add* calls never allocate.
// Own time (20f5036): every hooked call is one per-call sample (hook). An EndFrame call
// also makes one per-frame sample (hookPerFrame): its own time plus that of the latest
// WaitFrame call since the previous EndFrame, if any. As in FrameHookLayer, the end
// call's own time is added after its addEndFrame, so the frame that closes a window
// counts its per-frame sample in the next window. A full per-frame buffer also closes
// the window.

#include <gtest/gtest.h>

#include <cstdint>

#include "FrameHookTestSupport.hpp"
#include "FrameTimer.h"

namespace
{
constexpr int64_t kMs = 1'000'000;
constexpr int64_t kUs = 1'000;
constexpr double kTolMs = 1e-9;

// One frame as FrameHookLayer reports it: the downstream xrWaitFrame with the wait
// call's own time, then the downstream xrEndFrame, then the end call's own time.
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
    timer.addHook(frame.waitHookNs, srxr::HookCall::WaitFrame);
    const bool closed = timer.addEndFrame(frame.endNs, out);
    timer.addHook(frame.endHookNs, srxr::HookCall::EndFrame);
    return closed;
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
    // The closing frame's end call comes after its addEndFrame: its own time, per call and
    // per frame, belongs to the next window.
    EXPECT_EQ(201u, out.hook.count);
    EXPECT_EQ(100u, out.hookPerFrame.count);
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
    // The first window's closing frame came in, this one's closing frame goes out.
    EXPECT_EQ(202u, second.hook.count);
    EXPECT_EQ(101u, second.hookPerFrame.count);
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
        // Two hooked calls per frame; the closing frame's end call counts in the next
        // window. A window of full frames keeps every sample.
        EXPECT_EQ(window == 0 ? 7u : 8u, out.hook.count);
        EXPECT_EQ(window == 0 ? 3u : 4u, out.hookPerFrame.count);
        EXPECT_EQ(0u, out.droppedSamples);
        EXPECT_NEAR(0.040, out.hookPerFrame.meanMs, kTolMs);  // 10 + 30 us a frame
        EXPECT_NEAR(0.040, out.hookPerFrame.maxMs, kTolMs);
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
    // Twenty wait-call own-time samples and one frame: whatever the per-call buffer holds
    // is kept, the rest counted.
    {
        srxr::FrameTimer timer(1000 * kMs, 4);
        srxr::FrameTimingSummary out;
        for (int i = 0; i < 20; ++i) timer.addHook(5 * kUs, srxr::HookCall::WaitFrame);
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

    // Per call: 150 waits of 10 us and 149 ends of 30 us (the closing end counts in the
    // next window). Nearest rank ceil(0.99 * 299) = 297 lands in the 30 us values.
    EXPECT_EQ(299u, out.hook.count);
    EXPECT_NEAR((150 * 0.010 + 149 * 0.030) / 299.0, out.hook.meanMs, kTolMs);
    EXPECT_NEAR(0.030, out.hook.p99Ms, kTolMs);
    EXPECT_NEAR(0.030, out.hook.maxMs, kTolMs);
    // Per frame: 149 frames of 10 + 30 us.
    EXPECT_EQ(149u, out.hookPerFrame.count);
    EXPECT_NEAR(0.040, out.hookPerFrame.meanMs, kTolMs);
    EXPECT_NEAR(0.040, out.hookPerFrame.p99Ms, kTolMs);
    EXPECT_NEAR(0.040, out.hookPerFrame.maxMs, kTolMs);
}

TEST(FrameTimer, UT25_PerFrameOwnTimeIsEndPlusItsWaitWithNearestRankP99)
{
    // 150 frames with display times 10 ms apart; the window of 1490 ms closes at the
    // last one, whose per-frame sample goes to the next window. Frame k: wait call 1 us,
    // end call k us, so the per-frame samples are 1..149 us.
    srxr::FrameTimer timer(1490 * kMs, 1000);
    srxr::FrameTimingSummary out;
    bool closed = false;
    for (int k = 0; k < 150; ++k) {
        Frame f = frameAt(k * 10 * kMs);
        f.waitHookNs = 1 * kUs;
        f.endHookNs = k * kUs;
        closed = runFrame(timer, f, out);
        if (k < 149) {
            ASSERT_FALSE(closed) << "closed early at frame " << k;
        }
    }
    ASSERT_TRUE(closed);
    EXPECT_EQ(150u, out.frames);
    // Per frame: 149 samples of 1..149 us. Nearest rank ceil(0.99 * 149) = 148.
    EXPECT_EQ(149u, out.hookPerFrame.count);
    EXPECT_NEAR(0.075, out.hookPerFrame.meanMs, kTolMs);
    EXPECT_NEAR(0.148, out.hookPerFrame.p99Ms, kTolMs);
    EXPECT_NEAR(0.149, out.hookPerFrame.maxMs, kTolMs);
    // Per call, apart: 150 waits of 1 us and 149 ends of 0..148 us.
    EXPECT_EQ(299u, out.hook.count);
    EXPECT_NEAR(0.148, out.hook.maxMs, kTolMs);
}

TEST(FrameTimer, UT25_ClosingFramesOwnTimeCountsInTheNextWindow)
{
    // 100 ms windows of frames 10 ms apart. Window 1's closing frame (at 100 ms) has a
    // 700 us wait call and a 900 us end call; every other frame 10 + 30 us. The closing
    // end call comes after the window closed, so that frame's 1.6 ms (its wait from
    // before the close plus its end) is in window 2.
    srxr::FrameTimer timer(100 * kMs, 100);
    srxr::FrameTimingSummary first;
    bool closed = false;
    for (int64_t ms = 0; ms <= 100; ms += 10) {
        Frame f = frameAt(ms * kMs);
        if (ms == 100) {
            f.waitHookNs = 700 * kUs;
            f.endHookNs = 900 * kUs;
        }
        closed = runFrame(timer, f, first);
        if (ms < 100) {
            ASSERT_FALSE(closed) << "closed early at " << ms << " ms";
        }
    }
    ASSERT_TRUE(closed);
    EXPECT_EQ(11u, first.frames);
    EXPECT_EQ(10u, first.hookPerFrame.count);
    EXPECT_NEAR(0.040, first.hookPerFrame.maxMs, kTolMs);
    EXPECT_NEAR(0.700, first.hook.maxMs, kTolMs);  // the closing wait call was before the close

    srxr::FrameTimingSummary second;
    closed = false;
    for (int64_t ms = 110; ms <= 210; ms += 10) closed = runFrame(timer, frameAt(ms * kMs), second);
    ASSERT_TRUE(closed);
    EXPECT_EQ(11u, second.frames);
    EXPECT_EQ(11u, second.hookPerFrame.count);
    EXPECT_NEAR(1.600, second.hookPerFrame.maxMs, kTolMs);
    EXPECT_NEAR((1.600 + 10 * 0.040) / 11.0, second.hookPerFrame.meanMs, kTolMs);
    EXPECT_EQ(22u, second.hook.count);  // 900 us end call + 11 waits + 10 ends
    EXPECT_NEAR(0.900, second.hook.maxMs, kTolMs);
}

TEST(FrameTimer, UT25_UnpairedWaitIsReplacedByTheNextWait)
{
    // A wait call of 5 ms whose end call never reached the timer, then a frame with a
    // 1 ms wait call and a 2 ms end call: that frame is 3 ms, not 8 (or 6).
    srxr::FrameTimer timer(20 * kMs, 10);
    srxr::FrameTimingSummary out;
    timer.addWaitFrame(1 * kMs, 0, 10 * kMs);
    timer.addHook(5 * kMs, srxr::HookCall::WaitFrame);
    timer.addWaitFrame(1 * kMs, 10 * kMs, 10 * kMs);
    timer.addHook(1 * kMs, srxr::HookCall::WaitFrame);
    EXPECT_FALSE(timer.addEndFrame(1 * kMs, out));
    timer.addHook(2 * kMs, srxr::HookCall::EndFrame);
    timer.addWaitFrame(1 * kMs, 20 * kMs, 10 * kMs);
    timer.addHook(1 * kMs, srxr::HookCall::WaitFrame);
    ASSERT_TRUE(timer.addEndFrame(1 * kMs, out));  // span 20 ms

    EXPECT_EQ(1u, out.hookPerFrame.count);
    EXPECT_NEAR(3.0, out.hookPerFrame.meanMs, kTolMs);
    EXPECT_NEAR(3.0, out.hookPerFrame.maxMs, kTolMs);
    EXPECT_EQ(4u, out.hook.count);  // every call is still a per-call sample
    EXPECT_NEAR(5.0, out.hook.maxMs, kTolMs);
}

TEST(FrameTimer, UT25_EndWithoutWaitCountsOnlyItsOwnTime)
{
    // Frame 1 has no wait call (2 ms end), frame 2 a 1 ms wait and a 2 ms end, frame 3
    // no wait again (4 ms end): its sample is 4 ms, since frame 2's wait was used up.
    srxr::FrameTimer timer(20 * kMs, 10);
    srxr::FrameTimingSummary out;
    EXPECT_FALSE(timer.addEndFrame(1 * kMs, out));
    timer.addHook(2 * kMs, srxr::HookCall::EndFrame);
    timer.addWaitFrame(1 * kMs, 0, 10 * kMs);
    timer.addHook(1 * kMs, srxr::HookCall::WaitFrame);
    EXPECT_FALSE(timer.addEndFrame(1 * kMs, out));
    timer.addHook(2 * kMs, srxr::HookCall::EndFrame);
    EXPECT_FALSE(timer.addEndFrame(1 * kMs, out));
    timer.addHook(4 * kMs, srxr::HookCall::EndFrame);
    timer.addWaitFrame(1 * kMs, 20 * kMs, 10 * kMs);
    timer.addHook(1 * kMs, srxr::HookCall::WaitFrame);
    ASSERT_TRUE(timer.addEndFrame(1 * kMs, out));  // span 20 ms

    EXPECT_EQ(4u, out.frames);
    EXPECT_EQ(3u, out.hookPerFrame.count);  // 2, 3 and 4 ms
    EXPECT_NEAR(3.0, out.hookPerFrame.meanMs, kTolMs);
    EXPECT_NEAR(4.0, out.hookPerFrame.p99Ms, kTolMs);
    EXPECT_NEAR(4.0, out.hookPerFrame.maxMs, kTolMs);
}

TEST(FrameTimer, UT25_FullPerFrameBufferClosesTheWindow)
{
    // Capacity 4: five end calls' own time before one xrEndFrame. The per-frame buffer
    // keeps four and counts the fifth as dropped; the full buffer closes the window at
    // the xrEndFrame, though the end and wait buffers aren't full.
    srxr::FrameTimer timer(1000 * kMs, 4);
    srxr::FrameTimingSummary out;
    for (int i = 0; i < 5; ++i) timer.addHook(1 * kMs, srxr::HookCall::EndFrame);
    ASSERT_TRUE(timer.addEndFrame(1 * kMs, out));
    EXPECT_EQ(1u, out.frames);
    EXPECT_EQ(4u, out.hookPerFrame.count);
    EXPECT_EQ(5u, out.hook.count);  // the per-call buffer holds 8
    EXPECT_EQ(1u, out.droppedSamples);

    // Four alone fill it too, with nothing dropped.
    srxr::FrameTimer exact(1000 * kMs, 4);
    for (int i = 0; i < 4; ++i) exact.addHook(1 * kMs, srxr::HookCall::EndFrame);
    ASSERT_TRUE(exact.addEndFrame(1 * kMs, out));
    EXPECT_EQ(4u, out.hookPerFrame.count);
    EXPECT_EQ(0u, out.droppedSamples);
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
    EXPECT_EQ(0u, out.hookPerFrame.count);
    EXPECT_EQ(0.0, out.hookPerFrame.meanMs);
    EXPECT_EQ(0.0, out.hookPerFrame.p99Ms);
    EXPECT_EQ(0.0, out.hookPerFrame.maxMs);
}

TEST(FrameTimer, UT25_NegativeDurationsCountAsZero)
{
    srxr::FrameTimer timer(1000 * kMs, 2);
    srxr::FrameTimingSummary out;

    timer.addWaitFrame(-5 * kMs, 0, 10 * kMs);
    timer.addHook(4 * kMs, srxr::HookCall::WaitFrame);
    EXPECT_FALSE(timer.addEndFrame(-2 * kMs, out));
    timer.addHook(-3 * kMs, srxr::HookCall::EndFrame);  // the frame is 4 + 0 ms, not 1
    timer.addWaitFrame(3 * kMs, 10 * kMs, 10 * kMs);
    timer.addHook(-1 * kMs, srxr::HookCall::WaitFrame);
    ASSERT_TRUE(timer.addEndFrame(-1 * kMs, out));

    EXPECT_EQ(2u, out.waitFrame.count);
    EXPECT_NEAR(1.5, out.waitFrame.meanMs, kTolMs);
    EXPECT_NEAR(3.0, out.waitFrame.p99Ms, kTolMs);
    EXPECT_NEAR(3.0, out.waitFrame.maxMs, kTolMs);

    EXPECT_EQ(2u, out.endFrame.count);
    EXPECT_EQ(0.0, out.endFrame.meanMs);
    EXPECT_EQ(0.0, out.endFrame.p99Ms);
    EXPECT_EQ(0.0, out.endFrame.maxMs);

    EXPECT_EQ(3u, out.hook.count);  // 4, 0 and 0 ms
    EXPECT_NEAR(4.0 / 3.0, out.hook.meanMs, kTolMs);
    EXPECT_NEAR(4.0, out.hook.maxMs, kTolMs);
    EXPECT_EQ(1u, out.hookPerFrame.count);
    EXPECT_NEAR(4.0, out.hookPerFrame.meanMs, kTolMs);
    EXPECT_NEAR(4.0, out.hookPerFrame.maxMs, kTolMs);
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
        // Dropped samples are part of the window and go with it, per call and per frame.
        srxr::FrameTimer timer(1000 * kMs, 4);
        srxr::FrameTimingSummary out;
        for (int i = 0; i < 20; ++i) timer.addHook(5 * kUs, srxr::HookCall::WaitFrame);
        for (int i = 0; i < 20; ++i) timer.addHook(5 * kUs, srxr::HookCall::EndFrame);
        timer.reset();
        bool closed = false;
        for (int k = 0; k < 4; ++k) {
            timer.addWaitFrame(1 * kMs, k * 10 * kMs, 10 * kMs);
            timer.addHook(5 * kUs, srxr::HookCall::WaitFrame);
            closed = timer.addEndFrame(1 * kMs, out);
        }
        ASSERT_TRUE(closed);
        EXPECT_EQ(4u, out.hook.count);
        EXPECT_EQ(0u, out.hookPerFrame.count);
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
    for (int i = 0; i < 200; ++i) {  // past the buffers: dropped, still no allocation
        timer.addHook(1 * kUs, i % 2 == 0 ? srxr::HookCall::WaitFrame : srxr::HookCall::EndFrame);
    }
    timer.addWaitFrame(1 * kMs, 1000 * kMs, 10 * kMs);
    if (timer.addEndFrame(1 * kMs, out)) ++windows;
    const uint64_t allocations = srxr_test::stopCountingAllocations();

    EXPECT_GE(windows, 3);  // the count covered closing windows too
    EXPECT_EQ(0u, allocations);
}
