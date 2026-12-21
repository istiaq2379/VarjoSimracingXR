#include "SeatedAnchor.hpp"

#include <cmath>

namespace
{
XrQuaternionf multiply(const XrQuaternionf& a, const XrQuaternionf& b)
{
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

XrVector3f rotate(const XrQuaternionf& q, const XrVector3f& v)
{
    // v' = v + 2w (u x v) + 2 u x (u x v), with u the vector part of q.
    const XrVector3f u{q.x, q.y, q.z};
    const XrVector3f t{2.0f * (u.y * v.z - u.z * v.y), 2.0f * (u.z * v.x - u.x * v.z), 2.0f * (u.x * v.y - u.y * v.x)};
    return {
        v.x + q.w * t.x + (u.y * t.z - u.z * t.y),
        v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
        v.z + q.w * t.z + (u.x * t.y - u.y * t.x),
    };
}

float yawRadians(const XrQuaternionf& q)
{
    const XrVector3f forward = rotate(q, {0.0f, 0.0f, -1.0f});
    if (std::fabs(forward.x) < 1e-6f && std::fabs(forward.z) < 1e-6f) {
        return 0.0f;
    }
    // A yaw of t about +Y turns -Z into (-sin t, 0, -cos t).
    return std::atan2(-forward.x, -forward.z);
}
}  // namespace

XrPosef seatedAnchorFromHeadPose(const XrPosef& head)
{
    const float half = 0.5f * yawRadians(head.orientation);
    XrPosef anchor{};
    anchor.orientation = {0.0f, std::sin(half), 0.0f, std::cos(half)};
    anchor.position = head.position;
    return anchor;
}

float yawDegrees(const XrQuaternionf& orientation) { return yawRadians(orientation) * 57.29577951f; }

XrPosef composePose(const XrPosef& parent, const XrPosef& child)
{
    XrPosef out{};
    out.orientation = multiply(parent.orientation, child.orientation);
    const XrVector3f p = rotate(parent.orientation, child.position);
    out.position = {parent.position.x + p.x, parent.position.y + p.y, parent.position.z + p.z};
    return out;
}

XrPosef invertPose(const XrPosef& pose)
{
    XrPosef out{};
    out.orientation = {-pose.orientation.x, -pose.orientation.y, -pose.orientation.z, pose.orientation.w};
    const XrVector3f p = rotate(out.orientation, pose.position);
    out.position = {-p.x, -p.y, -p.z};
    return out;
}
