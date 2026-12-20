// UT-35 (proposed; not yet in the plan), part 2: MaskMath and MaskFormats, the portable
// helpers of MaskRenderer (src/varjo/MaskRenderer/MaskMath.h, MaskFormats.h; M3). The
// proposed row is in the header of MaskSettingsTest.cpp.
//
// MaskMath: the clip matrix is checked against an independent projection written here
// from the OpenXR conventions (metres, +Y up, -Z forward, XrFovf angles, D3D clip space
// with z in 0..1): a point inside the eye's view lands inside the clip volume at the
// expected place, a point outside or behind lands outside, for the same pose and fov.
// MaskFormats: the render target format for typed, TYPELESS, sRGB and alpha-less
// swapchain textures, by DXGI_FORMAT number (stable values, from dxgiformat.h).
// Written from the headers, 9ce8187.

#include <gtest/gtest.h>

#include <cmath>

#include "MaskFormats.h"
#include "MaskMath.h"

namespace
{
using srxr::detection::Pose;
using srxr::detection::Quat;
using srxr::detection::Vec3;
using srxr::mask::Fov;
using srxr::mask::Mat4;

constexpr float kPi = 3.14159265358979323846f;

struct Clip {
    float x, y, z, w;
    float ndcX() const { return x / w; }
    float ndcY() const { return y / w; }
    float ndcZ() const { return z / w; }
    bool inside() const { return w > 0 && std::fabs(x) <= w && std::fabs(y) <= w && z >= 0 && z <= w; }
};

Clip apply(const Mat4& m, Vec3 p)
{
    const float v[4] = {p.x, p.y, p.z, 1.0f};
    float out[4] = {};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) out[r] += m.at(r, c) * v[c];
    }
    return {out[0], out[1], out[2], out[3]};
}

// Rotate v by unit quaternion q, written out (v + 2w(q x v) + 2 q x (q x v)), apart from RigMath.
Vec3 rotateByHand(Quat q, Vec3 v)
{
    const Vec3 u{q.x, q.y, q.z};
    const auto crossV = [](Vec3 a, Vec3 b) { return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
    const Vec3 t = crossV(u, v) * 2.0f;
    return v + t * q.w + crossV(u, t);
}

// Independent projection: eye-space point, then the tangent of its direction mapped
// linearly so the fov's left/right (down/up) edges land on -1 and +1.
void expectedNdc(const Fov& fov, const Pose& eye, Vec3 world, float& ndcX, float& ndcY, float& depth)
{
    const Quat inv{-eye.orientation.x, -eye.orientation.y, -eye.orientation.z, eye.orientation.w};
    const Vec3 e = rotateByHand(inv, world - eye.position);
    depth = -e.z;
    const float tx = e.x / depth, ty = e.y / depth;
    const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight), u = std::tan(fov.angleUp), d = std::tan(fov.angleDown);
    ndcX = 2.0f * (tx - l) / (r - l) - 1.0f;
    ndcY = 2.0f * (ty - d) / (u - d) - 1.0f;
}

Quat yawQuat(float rad) { return {0.0f, std::sin(rad / 2), 0.0f, std::cos(rad / 2)}; }

const Fov kAsymmetric{-0.9f, 0.7f, 0.8f, -0.6f};
}  // namespace

TEST(MaskMathClip, UT35_ProjectionEdgesAndDepthRange)
{
    const float nearM = 0.05f, farM = 100.0f;
    const Mat4 p = srxr::mask::projectionFromFov(kAsymmetric, nearM, farM);
    // Points on the four edges of the fov at 2 m land on the clip edges; +y is up.
    const float d = 2.0f;
    EXPECT_NEAR(-1.0f, apply(p, {d * std::tan(kAsymmetric.angleLeft), 0, -d}).ndcX(), 1e-5f);
    EXPECT_NEAR(1.0f, apply(p, {d * std::tan(kAsymmetric.angleRight), 0, -d}).ndcX(), 1e-5f);
    EXPECT_NEAR(1.0f, apply(p, {0, d * std::tan(kAsymmetric.angleUp), -d}).ndcY(), 1e-5f);
    EXPECT_NEAR(-1.0f, apply(p, {0, d * std::tan(kAsymmetric.angleDown), -d}).ndcY(), 1e-5f);
    // Near plane to depth 0, far plane to depth 1; w is the distance ahead.
    EXPECT_NEAR(0.0f, apply(p, {0, 0, -nearM}).ndcZ(), 1e-5f);
    EXPECT_NEAR(1.0f, apply(p, {0, 0, -farM}).ndcZ(), 1e-4f);
    EXPECT_NEAR(d, apply(p, {0, 0, -d}).w, 1e-6f);
    // Behind the eye: w < 0, never inside.
    EXPECT_LT(apply(p, {0, 0, 1.0f}).w, 0.0f);
    EXPECT_FALSE(apply(p, {0, 0, 1.0f}).inside());
}

TEST(MaskMathClip, UT35_ClipMatchesIndependentProjectionForPoseAndFov)
{
    // An eye 3.2 cm left, turned 20 degrees left and pitched down a little.
    Pose eye;
    eye.position = {-0.032f, 0.05f, 0.1f};
    eye.orientation = srxr::mask::fromYawPitchRollDeg(20.0f, -10.0f, 3.0f);
    Pose spaceFromMesh;  // identity: the mesh is in the eye pose's space
    const Mat4 m = srxr::mask::clipFromMesh(kAsymmetric, eye, spaceFromMesh, 0.05f, 100.0f);

    const Vec3 points[] = {{0.0f, -0.35f, -0.5f}, {-0.3f, -0.2f, -0.4f}, {0.2f, 0.1f, -1.5f}, {-0.5f, -0.4f, -0.7f}};
    for (const Vec3& p : points) {
        SCOPED_TRACE(testing::Message() << p.x << ", " << p.y << ", " << p.z);
        float ex, ey, depth;
        expectedNdc(kAsymmetric, eye, p, ex, ey, depth);
        const Clip c = apply(m, p);
        ASSERT_GT(depth, 0.0f);
        EXPECT_NEAR(depth, c.w, 1e-4f);
        EXPECT_NEAR(ex, c.ndcX(), 1e-4f);
        EXPECT_NEAR(ey, c.ndcY(), 1e-4f);
        EXPECT_EQ(std::fabs(ex) <= 1.0f && std::fabs(ey) <= 1.0f, c.inside());
    }
}

TEST(MaskMathClip, UT35_DefaultBoxInsideFrontViewAndOutsideWhenTurnedAway)
{
    // The default box (centre 0, -0.35, -0.5; size 0.6, 0.35, 0.4) seen by an eye at the
    // origin looking down -Z with a 65 degree half fov (its near bottom corners are at tan 1.75 below): every corner is inside the view.
    const Fov fov{-65 * kPi / 180, 65 * kPi / 180, 65 * kPi / 180, -65 * kPi / 180};
    const Pose eye;
    const Mat4 front = srxr::mask::clipFromMesh(fov, eye, Pose{}, 0.05f, 100.0f);
    Pose turned;
    turned.orientation = yawQuat(kPi);  // looking down +Z: the box is behind
    const Mat4 back = srxr::mask::clipFromMesh(fov, turned, Pose{}, 0.05f, 100.0f);
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1 ? 0.3f : -0.3f), -0.35f + (i & 2 ? 0.175f : -0.175f), -0.5f + (i & 4 ? 0.2f : -0.2f)};
        SCOPED_TRACE(i);
        EXPECT_TRUE(apply(front, corner).inside());
        EXPECT_FALSE(apply(back, corner).inside());
        EXPECT_LT(apply(back, corner).w, 0.0f);
    }
    // A point far to the side is outside the front view.
    EXPECT_FALSE(apply(front, {3.0f, 0.0f, -0.5f}).inside());
}

TEST(MaskMathClip, UT35_SpaceFromMeshMovesTheMeshLikeTheInverseEyeMove)
{
    Pose eye;
    eye.position = {0.03f, 0.0f, 0.0f};
    eye.orientation = yawQuat(0.3f);
    Pose meshPose;
    meshPose.position = {0.1f, -0.2f, -0.3f};
    meshPose.orientation = yawQuat(-0.4f);
    const Mat4 m = srxr::mask::clipFromMesh(kAsymmetric, eye, meshPose, 0.05f, 100.0f);
    const Mat4 identity = srxr::mask::clipFromMesh(kAsymmetric, eye, Pose{}, 0.05f, 100.0f);
    const Vec3 local{0.05f, 0.02f, -0.4f};
    const Vec3 placed = rotateByHand(meshPose.orientation, local) + meshPose.position;
    const Clip a = apply(m, local), b = apply(identity, placed);
    EXPECT_NEAR(b.x, a.x, 1e-5f);
    EXPECT_NEAR(b.y, a.y, 1e-5f);
    EXPECT_NEAR(b.z, a.z, 1e-5f);
    EXPECT_NEAR(b.w, a.w, 1e-5f);
}

TEST(MaskMathClip, UT35_PoseMatrixAndYawPitchRoll)
{
    // fromPose: p' = R p + t, row-major for column vectors.
    Pose pose;
    pose.position = {1.0f, 2.0f, 3.0f};
    pose.orientation = yawQuat(kPi / 2);
    const Mat4 m = srxr::mask::fromPose(pose);
    const Clip p = apply(m, {0.0f, 0.0f, -1.0f});
    // Yaw +90 degrees about +Y turns -Z (forward) to -X.
    EXPECT_NEAR(0.0f, p.x, 1e-5f);
    EXPECT_NEAR(2.0f, p.y, 1e-5f);
    EXPECT_NEAR(3.0f, p.z, 1e-5f);
    EXPECT_FLOAT_EQ(1.0f, p.w);
    EXPECT_FLOAT_EQ(1.0f, m.at(0, 3));
    EXPECT_FLOAT_EQ(2.0f, m.at(1, 3));
    EXPECT_FLOAT_EQ(3.0f, m.at(2, 3));

    const Vec3 f = rotateByHand(srxr::mask::fromYawPitchRollDeg(90, 0, 0), {0, 0, -1});
    EXPECT_NEAR(-1.0f, f.x, 1e-5f);
    EXPECT_NEAR(0.0f, f.z, 1e-5f);
    const Vec3 up = rotateByHand(srxr::mask::fromYawPitchRollDeg(0, 90, 0), {0, 0, -1});  // pitch up
    EXPECT_NEAR(1.0f, up.y, 1e-5f);
    const Vec3 roll = rotateByHand(srxr::mask::fromYawPitchRollDeg(0, 0, 90), {1, 0, 0});  // roll about +Z
    EXPECT_NEAR(1.0f, roll.y, 1e-5f);
    // Applied as yaw * pitch * roll: pitch first, then yaw, for a vector.
    const Vec3 both = rotateByHand(srxr::mask::fromYawPitchRollDeg(90, 90, 0), {0, 0, -1});
    EXPECT_NEAR(1.0f, both.y, 1e-5f);

    // viewFromPose is the inverse of fromPose.
    const Mat4 round = srxr::mask::multiply(srxr::mask::viewFromPose(pose), m);
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) EXPECT_NEAR(r == c ? 1.0f : 0.0f, round.at(r, c), 1e-5f);
    }
}

TEST(MaskMathClip, UT35_LevelHeadPoseAndPoseDifference)
{
    Pose left, right;
    left.position = {-0.032f, 1.2f, 0.4f};
    right.position = {0.032f, 1.2f, 0.4f};
    // Both eyes turned 30 degrees left and pitched 20 degrees down: the head pose keeps only the yaw.
    const Quat q = srxr::mask::fromYawPitchRollDeg(30, -20, 0);
    left.orientation = q;
    right.orientation = q;
    const Pose head = srxr::mask::levelHeadPose(left, right);
    EXPECT_NEAR(0.0f, head.position.x, 1e-6f);
    EXPECT_NEAR(1.2f, head.position.y, 1e-6f);
    EXPECT_NEAR(0.4f, head.position.z, 1e-6f);
    const Vec3 forward = rotateByHand(head.orientation, {0, 0, -1});
    EXPECT_NEAR(0.0f, forward.y, 1e-5f);
    EXPECT_NEAR(-std::sin(30 * kPi / 180), forward.x, 1e-5f);
    EXPECT_NEAR(-std::cos(30 * kPi / 180), forward.z, 1e-5f);

    float positionM = 0, angleRad = 0;
    Pose a, b;
    b.position = {0.001f, 0.0f, 0.0f};
    b.orientation = yawQuat(0.1f * kPi / 180);
    srxr::mask::poseDifference(a, b, positionM, angleRad);
    EXPECT_NEAR(0.001f, positionM, 1e-6f);
    EXPECT_NEAR(0.1f * kPi / 180, angleRad, 2e-4f);
    srxr::mask::poseDifference(a, a, positionM, angleRad);
    EXPECT_NEAR(0.0f, positionM, 1e-7f);
    EXPECT_NEAR(0.0f, angleRad, 1e-3f);
}

// --- MaskFormats -------------------------------------------------------------------

namespace
{
// DXGI_FORMAT values (dxgiformat.h).
constexpr int64_t R32G32B32A32_TYPELESS = 1, R32G32B32A32_FLOAT = 2;
constexpr int64_t R16G16B16A16_TYPELESS = 9, R16G16B16A16_FLOAT = 10;
constexpr int64_t R11G11B10_FLOAT = 26;
constexpr int64_t R8G8B8A8_TYPELESS = 27, R8G8B8A8_UNORM = 28, R8G8B8A8_UNORM_SRGB = 29;
constexpr int64_t D32_FLOAT = 40, D24_UNORM_S8_UINT = 45;
constexpr int64_t B8G8R8A8_UNORM = 87, B8G8R8X8_UNORM = 88, B8G8R8A8_TYPELESS = 90, B8G8R8A8_UNORM_SRGB = 91, B8G8R8X8_TYPELESS = 92;
}  // namespace

TEST(MaskFormatsRtv, UT35_TypedFormatsWithAlphaAreUsedAsTheyAre)
{
    for (const int64_t f : {R8G8B8A8_UNORM, R8G8B8A8_UNORM_SRGB, B8G8R8A8_UNORM, B8G8R8A8_UNORM_SRGB, R16G16B16A16_FLOAT, R32G32B32A32_FLOAT}) {
        SCOPED_TRACE(f);
        EXPECT_TRUE(srxr::mask::isSupportedTypedFormat(f));
        EXPECT_EQ(f, srxr::mask::renderTargetFormatFor(f, f));
    }
}

TEST(MaskFormatsRtv, UT35_TypelessTexturesGetTheGamesTypedFormat)
{
    // The game's (swapchain's) format when it is of the texture's family, sRGB included.
    EXPECT_EQ(R8G8B8A8_UNORM_SRGB, srxr::mask::renderTargetFormatFor(R8G8B8A8_UNORM_SRGB, R8G8B8A8_TYPELESS));
    EXPECT_EQ(R8G8B8A8_UNORM, srxr::mask::renderTargetFormatFor(R8G8B8A8_UNORM, R8G8B8A8_TYPELESS));
    EXPECT_EQ(B8G8R8A8_UNORM_SRGB, srxr::mask::renderTargetFormatFor(B8G8R8A8_UNORM_SRGB, B8G8R8A8_TYPELESS));
    EXPECT_EQ(B8G8R8A8_UNORM, srxr::mask::renderTargetFormatFor(B8G8R8A8_UNORM, B8G8R8A8_TYPELESS));
    EXPECT_EQ(R16G16B16A16_FLOAT, srxr::mask::renderTargetFormatFor(R16G16B16A16_FLOAT, R16G16B16A16_TYPELESS));
    // Otherwise the family's UNORM, or FLOAT for the float families.
    EXPECT_EQ(R8G8B8A8_UNORM, srxr::mask::renderTargetFormatFor(B8G8R8A8_UNORM_SRGB, R8G8B8A8_TYPELESS));
    EXPECT_EQ(R8G8B8A8_UNORM, srxr::mask::renderTargetFormatFor(0, R8G8B8A8_TYPELESS));
    EXPECT_EQ(B8G8R8A8_UNORM, srxr::mask::renderTargetFormatFor(R8G8B8A8_UNORM_SRGB, B8G8R8A8_TYPELESS));
    EXPECT_EQ(R16G16B16A16_FLOAT, srxr::mask::renderTargetFormatFor(R8G8B8A8_UNORM, R16G16B16A16_TYPELESS));
    EXPECT_EQ(R32G32B32A32_FLOAT, srxr::mask::renderTargetFormatFor(0, R32G32B32A32_TYPELESS));
    // TYPELESS itself is not a typed format to draw through.
    EXPECT_FALSE(srxr::mask::isSupportedTypedFormat(R8G8B8A8_TYPELESS));
    EXPECT_FALSE(srxr::mask::isSupportedTypedFormat(B8G8R8A8_TYPELESS));
}

TEST(MaskFormatsRtv, UT35_FormatsWithoutAlphaCantBeMasked)
{
    for (const int64_t f : {R11G11B10_FLOAT, B8G8R8X8_UNORM, D32_FLOAT, D24_UNORM_S8_UINT}) {
        SCOPED_TRACE(f);
        EXPECT_FALSE(srxr::mask::isSupportedTypedFormat(f));
        EXPECT_EQ(0, srxr::mask::renderTargetFormatFor(f, f));
    }
    EXPECT_EQ(0, srxr::mask::renderTargetFormatFor(B8G8R8X8_UNORM, B8G8R8X8_TYPELESS));
    EXPECT_EQ(0, srxr::mask::renderTargetFormatFor(0, 0));
    EXPECT_FALSE(srxr::mask::isSupportedTypedFormat(0));
}
