#pragma once

#include <openxr/openxr.h>

#include <array>

// Minimal gesture recognition on top of XR_EXT_hand_tracking joint poses.
// Pinch is the primary verb: it is reliable, unambiguous, and does not conflict
// with resting your hands on a real steering wheel.

struct HandGesture {
    bool tracked = false;
    bool pinching = false;
    bool pinchStarted = false;   // rising edge this frame
    bool pinchReleased = false;  // falling edge this frame
    float pinchStrength = 0.0f;  // 0 = open, 1 = fully closed
    XrPosef pinchPose{{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    XrVector3f palmPosition{0.0f, 0.0f, 0.0f};
    // Fist: all four fingertips curled toward the palm. Used as a "cancel" verb.
    bool fist = false;
    bool fistStarted = false;
};

struct GestureState {
    std::array<HandGesture, 2> hands;  // index 0 = left, 1 = right

    const HandGesture& left() const { return hands[0]; }
    const HandGesture& right() const { return hands[1]; }
    bool bothPinching() const { return hands[0].pinching && hands[1].pinching; }
};

class GestureRecognizer
{
public:
    // jointLocations must contain XR_HAND_JOINT_COUNT_EXT entries, or isActive false.
    void update(size_t handIndex, const XrHandJointLocationEXT* jointLocations, bool isActive);

    const GestureState& state() const { return m_state; }

private:
    GestureState m_state;
    std::array<bool, 2> m_wasPinching{false, false};
    std::array<bool, 2> m_wasFist{false, false};
};
