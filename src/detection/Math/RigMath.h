#pragma once

// RigMath: the small math types the detection modules share (MaskGeometry today;
// RigKinematics, Anchoring and HandMask later). Header only, plain C++17, no OpenXR,
// Varjo or third-party headers, so it builds and is unit-tested anywhere.
//
// Conventions (the same as OpenXR, so IF-02 poses cross without conversion):
//   - Units are metres and radians.
//   - Right-handed axes: +X right, +Y up, -Z forward.
//   - Quat is stored x, y, z, w (the XrQuaternionf order) and must be unit length
//     where a rotation is meant.
//   - Pose is orientation then position (the XrPosef order). A pose maps a point
//     from its local space into its parent space: p_parent = R * p_local + t.
//   - compose(a, b) is "b, then a": compose(rigPose, primitivePose) takes a point from
//     primitive space to world space through rig space.
//
// Floats on purpose: mesh positions go straight into a vertex buffer, and float keeps
// sub-micrometre resolution over a rig-sized volume. The fitting modules that need
// double (WheelCalibration, with Eigen) convert at their boundary.

#include <cmath>

namespace srxr::detection
{
struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline constexpr Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
inline constexpr Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline constexpr Vec3 operator*(float s, Vec3 a) { return a * s; }
inline constexpr float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline constexpr Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline bool isFinite(Vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;  // default is the identity rotation
};

inline constexpr Quat identityQuat() { return {}; }
inline bool isFinite(Quat q)
{
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}
inline float norm(Quat q) { return std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); }

// Unit quaternion, or false when q has zero or non-finite length (out left unchanged).
inline bool normalized(Quat q, Quat& out)
{
    const float n = norm(q);
    if (!(n > 0.0f) || !std::isfinite(n)) {
        return false;
    }
    out = {q.x / n, q.y / n, q.z / n, q.w / n};
    return true;
}

inline constexpr Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

// Hamilton product: rotating by (a * b) is rotating by b, then by a.
inline constexpr Quat operator*(Quat a, Quat b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// Rotation of angleRad about axis (right-hand rule). The axis need not be unit length;
// a zero axis gives the identity.
inline Quat fromAxisAngle(Vec3 axis, float angleRad)
{
    const float n = length(axis);
    if (!(n > 0.0f)) {
        return identityQuat();
    }
    const float s = std::sin(0.5f * angleRad) / n;
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(0.5f * angleRad)};
}

// v rotated by the unit quaternion q.
inline constexpr Vec3 rotate(Quat q, Vec3 v)
{
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

struct Pose {
    Quat orientation;  // unit quaternion
    Vec3 position;     // metres
};

inline constexpr Pose identityPose() { return {}; }

// p mapped from the pose's local space into its parent space.
inline constexpr Vec3 transformPoint(const Pose& pose, Vec3 p)
{
    return rotate(pose.orientation, p) + pose.position;
}

// "b, then a": transformPoint(compose(a, b), p) == transformPoint(a, transformPoint(b, p)).
inline constexpr Pose compose(const Pose& a, const Pose& b)
{
    return {a.orientation * b.orientation, transformPoint(a, b.position)};
}

inline constexpr Pose inverse(const Pose& pose)
{
    const Quat qi = conjugate(pose.orientation);
    return {qi, -rotate(qi, pose.position)};
}

inline bool isFinite(const Pose& pose) { return isFinite(pose.orientation) && isFinite(pose.position); }
}  // namespace srxr::detection
