#pragma once

// LiveMaskBox: the test box's live values (centre, size, rotation), handed from the
// settings watcher thread to the frame path without a lock (M3; SR-01, SR-07, SR-14).
//
// A sequence lock over plain atomics. One writer at a time (the watcher thread, or
// instance setup before the watcher starts); any number of readers. publish never
// waits; tryRead never waits, never allocates, and returns false when a publish was in
// progress, so the frame path keeps the values it latched before and tries again next
// frame. Every field is a std::atomic<float> read and written with relaxed order and
// fenced by the sequence counter, so there is no data race in the C++ sense.
//
// liveFromStart is what the frame path multiplies in: the box mesh is uploaded once, at
// session start, from the box in the settings read at instance creation (the start
// box). liveFromStart maps a point of the start box to the same point of the live box,
// both in anchor space: boxModel(live) * inverseBoxModel(start) (MaskMath.h). It is
// exactly the identity while the live box is the start box, so an unchanged box draws
// with exactly the matrices it drew with before live reload existed.

#include <atomic>
#include <cstdint>
#include <cstring>

namespace srxr
{
struct MaskBoxValues {
    float centerM[3] = {0.0f, 0.0f, 0.0f};
    float sizeM[3] = {0.0f, 0.0f, 0.0f};
    float rotationDeg[3] = {0.0f, 0.0f, 0.0f};  // yaw, pitch, roll as in MaskSettings
    float liveFromStart[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // row-major, for column vectors (MaskMath.h Mat4)
};

class LiveMaskBox
{
public:
    static constexpr int kFloats = 3 + 3 + 3 + 16;
    static_assert(sizeof(MaskBoxValues) == kFloats * sizeof(float), "MaskBoxValues is packed floats");
    static_assert(std::atomic<float>::is_always_lock_free, "the frame path must never take a lock to read the box");
    static_assert(std::atomic<uint32_t>::is_always_lock_free, "the frame path must never take a lock to read the box");

    // One writer at a time (see above). Never waits.
    void publish(const MaskBoxValues& values) noexcept
    {
        float data[kFloats];
        std::memcpy(data, &values, sizeof(data));
        const uint32_t sequence = m_sequence.load(std::memory_order_relaxed);
        m_sequence.store(sequence + 1, std::memory_order_relaxed);  // odd: a write is in progress
        std::atomic_thread_fence(std::memory_order_release);
        for (int i = 0; i < kFloats; ++i) {
            m_data[i].store(data[i], std::memory_order_relaxed);
        }
        m_sequence.store(sequence + 2, std::memory_order_release);
    }

    // The values of the latest complete publish: false, out unchanged, when none was
    // made yet or one is in progress. Never waits, never allocates.
    bool tryRead(MaskBoxValues& out) const noexcept
    {
        const uint32_t before = m_sequence.load(std::memory_order_acquire);
        if (before == 0 || (before & 1u) != 0) {
            return false;
        }
        float data[kFloats];
        for (int i = 0; i < kFloats; ++i) {
            data[i] = m_data[i].load(std::memory_order_relaxed);
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (m_sequence.load(std::memory_order_relaxed) != before) {
            return false;
        }
        std::memcpy(&out, data, sizeof(data));
        return true;
    }

    // Complete publishes so far (the start box is the first).
    uint32_t publishes() const noexcept { return m_sequence.load(std::memory_order_acquire) / 2; }

private:
    std::atomic<uint32_t> m_sequence{0};
    std::atomic<float> m_data[kFloats] = {};
};
}  // namespace srxr
