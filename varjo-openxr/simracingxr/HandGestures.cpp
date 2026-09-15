#include "HandGestures.hpp"

#include <cmath>

namespace
{
// Hysteresis so a hand hovering near the threshold does not chatter between states.
constexpr float c_pinchOnMeters = 0.020f;
constexpr float c_pinchOffMeters = 0.032f;
constexpr float c_fistOnMeters = 0.055f;
constexpr float c_fistOffMeters = 0.075f;

float distance(const XrVector3f& a, const XrVector3f& b)
{
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

bool jointValid(const XrHandJointLocationEXT& joint)
{
    return (joint.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
}
}  // namespace

void GestureRecognizer::update(size_t handIndex, const XrHandJointLocationEXT* jointLocations, bool isActive)
{
    if (handIndex >= m_state.hands.size()) return;

    HandGesture& hand = m_state.hands[handIndex];
    hand.pinchStarted = false;
    hand.pinchReleased = false;
    hand.fistStarted = false;

    if (!isActive || jointLocations == nullptr) {
        if (m_wasPinching[handIndex]) hand.pinchReleased = true;
        hand = HandGesture{};
        hand.pinchReleased = m_wasPinching[handIndex];
        m_wasPinching[handIndex] = false;
        m_wasFist[handIndex] = false;
        return;
    }

    const XrHandJointLocationEXT& thumb = jointLocations[XR_HAND_JOINT_THUMB_TIP_EXT];
    const XrHandJointLocationEXT& index = jointLocations[XR_HAND_JOINT_INDEX_TIP_EXT];
    const XrHandJointLocationEXT& palm = jointLocations[XR_HAND_JOINT_PALM_EXT];

    hand.tracked = jointValid(thumb) && jointValid(index) && jointValid(palm);
    if (!hand.tracked) {
        hand.pinchReleased = m_wasPinching[handIndex];
        hand.pinching = false;
        m_wasPinching[handIndex] = false;
        return;
    }

    hand.palmPosition = palm.pose.position;

    const float pinchDistance = distance(thumb.pose.position, index.pose.position);
    const float threshold = m_wasPinching[handIndex] ? c_pinchOffMeters : c_pinchOnMeters;
    hand.pinching = pinchDistance < threshold;
    hand.pinchStrength = 1.0f - (std::min)(1.0f, (std::max)(0.0f, (pinchDistance - c_pinchOnMeters) / (c_pinchOffMeters - c_pinchOnMeters)));

    hand.pinchPose.position = {(thumb.pose.position.x + index.pose.position.x) * 0.5f, (thumb.pose.position.y + index.pose.position.y) * 0.5f,
        (thumb.pose.position.z + index.pose.position.z) * 0.5f};
    hand.pinchPose.orientation = palm.pose.orientation;

    hand.pinchStarted = hand.pinching && !m_wasPinching[handIndex];
    hand.pinchReleased = !hand.pinching && m_wasPinching[handIndex];
    m_wasPinching[handIndex] = hand.pinching;

    const XrHandJointLocationEXT* tips[4]{&jointLocations[XR_HAND_JOINT_INDEX_TIP_EXT], &jointLocations[XR_HAND_JOINT_MIDDLE_TIP_EXT],
        &jointLocations[XR_HAND_JOINT_RING_TIP_EXT], &jointLocations[XR_HAND_JOINT_LITTLE_TIP_EXT]};
    const float fistThreshold = m_wasFist[handIndex] ? c_fistOffMeters : c_fistOnMeters;
    bool allCurled = true;
    for (const XrHandJointLocationEXT* tip : tips) {
        if (!jointValid(*tip) || distance(tip->pose.position, palm.pose.position) > fistThreshold) {
            allCurled = false;
            break;
        }
    }
    hand.fist = allCurled;
    hand.fistStarted = allCurled && !m_wasFist[handIndex];
    m_wasFist[handIndex] = allCurled;
}
