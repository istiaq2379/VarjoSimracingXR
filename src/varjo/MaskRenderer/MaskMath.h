#pragma once

// MaskMath: the matrices FrameHook hands MaskRenderer (clip space from mesh space for
// one eye), from OpenXR's pose and field of view. Header only, plain C++17 on top of
// src/detection's RigMath.h (the same conventions as OpenXR: metres, right-handed,
// +Y up, -Z forward, quaternions x y z w), so it is unit-tested anywhere.
//
// Matrices are 4 x 4, row-major, for column vectors: p' = M * p, element (row r,
// column c) at m[4 * r + c]. The HLSL side declares the matrix row_major and computes
// mul(M, p), so the memory layout is the same on both sides.

#include "RigMath.h"

#include <cmath>

namespace srxr::mask
{
using detection::Pose;
using detection::Quat;
using detection::Vec3;

struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // identity

    float& at(int row, int column) { return m[4 * row + column]; }
    float at(int row, int column) const { return m[4 * row + column]; }
};

// The tangents of an eye's field of view (XrFovf holds the angles; left and down are negative).
struct Fov {
    float angleLeft = 0.0f;
    float angleRight = 0.0f;
    float angleUp = 0.0f;
    float angleDown = 0.0f;
};

inline Mat4 multiply(const Mat4& a, const Mat4& b)
{
    Mat4 out;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.at(r, k) * b.at(k, c);
            }
            out.at(r, c) = sum;
        }
    }
    return out;
}

// The pose as a matrix: parent space from local space (p_parent = R * p_local + t).
// The orientation must be a unit quaternion.
inline Mat4 fromPose(const Pose& pose)
{
    const Quat q = pose.orientation;
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat4 out;
    out.at(0, 0) = 1.0f - 2.0f * (yy + zz);
    out.at(0, 1) = 2.0f * (xy - wz);
    out.at(0, 2) = 2.0f * (xz + wy);
    out.at(1, 0) = 2.0f * (xy + wz);
    out.at(1, 1) = 1.0f - 2.0f * (xx + zz);
    out.at(1, 2) = 2.0f * (yz - wx);
    out.at(2, 0) = 2.0f * (xz - wy);
    out.at(2, 1) = 2.0f * (yz + wx);
    out.at(2, 2) = 1.0f - 2.0f * (xx + yy);
    out.at(0, 3) = pose.position.x;
    out.at(1, 3) = pose.position.y;
    out.at(2, 3) = pose.position.z;
    return out;
}

// The view matrix of an eye: eye space from the space its pose is given in.
inline Mat4 viewFromPose(const Pose& eyePose) { return fromPose(detection::inverse(eyePose)); }

// D3D projection for an OpenXR field of view: eye space (looking down -Z) to clip
// space with z in 0..1 (near plane 0, far plane 1) and +y up. The same matrix as the
// OpenXR SDK's XrMatrix4x4f_CreateProjectionFov for D3D. 0 < nearM < farM.
inline Mat4 projectionFromFov(const Fov& fov, float nearM, float farM)
{
    const float tanLeft = std::tan(fov.angleLeft);
    const float tanRight = std::tan(fov.angleRight);
    const float tanUp = std::tan(fov.angleUp);
    const float tanDown = std::tan(fov.angleDown);
    const float tanWidth = tanRight - tanLeft;
    const float tanHeight = tanUp - tanDown;
    Mat4 out;
    out.at(0, 0) = 2.0f / tanWidth;
    out.at(0, 1) = 0.0f;
    out.at(0, 2) = (tanRight + tanLeft) / tanWidth;
    out.at(0, 3) = 0.0f;
    out.at(1, 0) = 0.0f;
    out.at(1, 1) = 2.0f / tanHeight;
    out.at(1, 2) = (tanUp + tanDown) / tanHeight;
    out.at(1, 3) = 0.0f;
    out.at(2, 0) = 0.0f;
    out.at(2, 1) = 0.0f;
    out.at(2, 2) = -farM / (farM - nearM);
    out.at(2, 3) = -(farM * nearM) / (farM - nearM);
    out.at(3, 0) = 0.0f;
    out.at(3, 1) = 0.0f;
    out.at(3, 2) = -1.0f;
    out.at(3, 3) = 0.0f;
    return out;
}

// Clip space from mesh space for one eye: projection * view * (space from mesh), where
// spaceFromMesh places the mesh in the space the eye pose is given in (the box anchor).
inline Mat4 clipFromMesh(const Fov& fov, const Pose& eyePose, const Pose& spaceFromMesh, float nearM, float farM)
{
    return multiply(projectionFromFov(fov, nearM, farM), multiply(viewFromPose(eyePose), fromPose(spaceFromMesh)));
}

// Clip space from mesh space for one eye, with spaceFromMesh as a matrix (it may scale):
// projection * view * spaceFromMesh. With an identity scale this is clipFromMesh above.
inline Mat4 clipFromMeshMatrix(const Fov& fov, const Pose& eyePose, const Mat4& spaceFromMesh, float nearM, float farM)
{
    return multiply(projectionFromFov(fov, nearM, farM), multiply(viewFromPose(eyePose), spaceFromMesh));
}

// A box's model matrix: anchor space from the space of a unit box at the origin (sides
// of 1 m, centred), so p = T(center) * R(orientation) * S(size) * p_unit. orientation
// must be a unit quaternion, sizes > 0.
inline Mat4 boxModel(const Vec3& center, const Quat& orientation, const Vec3& size)
{
    Pose pose;
    pose.orientation = orientation;
    pose.position = center;
    Mat4 out = fromPose(pose);
    for (int r = 0; r < 3; ++r) {
        out.at(r, 0) *= size.x;
        out.at(r, 1) *= size.y;
        out.at(r, 2) *= size.z;
    }
    return out;
}

// The inverse of boxModel: S(1 / size) * R^T * T(-center). Sizes must be > 0.
inline Mat4 inverseBoxModel(const Vec3& center, const Quat& orientation, const Vec3& size)
{
    Pose pose;
    pose.orientation = orientation;
    pose.position = center;
    Mat4 out = fromPose(detection::inverse(pose));
    const float inverseSize[3] = {1.0f / size.x, 1.0f / size.y, 1.0f / size.z};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            out.at(r, c) *= inverseSize[r];
        }
    }
    return out;
}

// Yaw, pitch, roll in degrees (about +Y, +X, +Z), applied as yaw * pitch * roll.
inline Quat fromYawPitchRollDeg(float yawDeg, float pitchDeg, float rollDeg)
{
    constexpr float kRadPerDeg = 3.14159265358979323846f / 180.0f;
    const Quat yaw = detection::fromAxisAngle({0.0f, 1.0f, 0.0f}, yawDeg * kRadPerDeg);
    const Quat pitch = detection::fromAxisAngle({1.0f, 0.0f, 0.0f}, pitchDeg * kRadPerDeg);
    const Quat roll = detection::fromAxisAngle({0.0f, 0.0f, 1.0f}, rollDeg * kRadPerDeg);
    return yaw * (pitch * roll);
}

// The head pose of a stereo pair, yaw only: position midway between the eyes, rotation
// about +Y only, facing where eye 0 faces. For BoxAnchor::FirstHeadPose. Falls back to
// no rotation when eye 0 looks straight up or down.
inline Pose levelHeadPose(const Pose& eye0, const Pose& eye1)
{
    Pose head;
    head.position = (eye0.position + eye1.position) * 0.5f;
    Quat q;
    if (!detection::normalized(eye0.orientation, q)) {
        return head;
    }
    const Vec3 forward = detection::rotate(q, {0.0f, 0.0f, -1.0f});
    if (std::fabs(forward.x) + std::fabs(forward.z) < 1.0e-6f) {
        return head;
    }
    const float yaw = std::atan2(-forward.x, -forward.z);
    head.orientation = detection::fromAxisAngle({0.0f, 1.0f, 0.0f}, yaw);
    return head;
}

// How far apart two poses are: position in metres and rotation in radians. For the
// check that the views the mask was drawn with are the views the game submitted.
inline void poseDifference(const Pose& a, const Pose& b, float& positionM, float& angleRad)
{
    positionM = detection::length(a.position - b.position);
    Quat qa, qb;
    if (!detection::normalized(a.orientation, qa) || !detection::normalized(b.orientation, qb)) {
        angleRad = 3.14159265f;
        return;
    }
    float d = std::fabs(qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w);
    d = d > 1.0f ? 1.0f : d;
    angleRad = 2.0f * std::acos(d);
}
}  // namespace srxr::mask
