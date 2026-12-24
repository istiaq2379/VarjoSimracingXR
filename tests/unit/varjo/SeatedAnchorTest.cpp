// UT-11 (Anchoring): the bench's seated anchor, varjo-openxr/simracingxr/SeatedAnchor.
// UT-10 (Calibration keys): the mirror window's key queue, varjo-openxr/simracingxr/KeyQueue.
#include "KeyQueue.hpp"
#include "SeatedAnchor.hpp"

#include <gtest/gtest.h>

#include <cmath>

namespace
{
constexpr float kTol = 1e-4f;
constexpr float kDeg = 3.14159265f / 180.0f;

XrQuaternionf quatAxisAngle(float x, float y, float z, float angleRadians)
{
    const float s = std::sin(0.5f * angleRadians);
    return {x * s, y * s, z * s, std::cos(0.5f * angleRadians)};
}

XrQuaternionf mul(const XrQuaternionf& a, const XrQuaternionf& b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

XrPosef pose(const XrQuaternionf& q, float x, float y, float z) { return XrPosef{q, {x, y, z}}; }

const XrQuaternionf kIdentityQ{0.0f, 0.0f, 0.0f, 1.0f};

void expectPoseNear(const XrPosef& a, const XrPosef& b)
{
    EXPECT_NEAR(a.position.x, b.position.x, kTol);
    EXPECT_NEAR(a.position.y, b.position.y, kTol);
    EXPECT_NEAR(a.position.z, b.position.z, kTol);
    // q and -q are the same rotation.
    const float sign = (a.orientation.w * b.orientation.w + a.orientation.x * b.orientation.x + a.orientation.y * b.orientation.y +
                           a.orientation.z * b.orientation.z) < 0.0f
                           ? -1.0f
                           : 1.0f;
    EXPECT_NEAR(a.orientation.x, sign * b.orientation.x, kTol);
    EXPECT_NEAR(a.orientation.y, sign * b.orientation.y, kTol);
    EXPECT_NEAR(a.orientation.z, sign * b.orientation.z, kTol);
    EXPECT_NEAR(a.orientation.w, sign * b.orientation.w, kTol);
}

void drainKeys()
{
    char c;
    while (popKeyChar(c)) {
    }
}
}  // namespace

TEST(SeatedAnchor, UT11_IdentityHeadGivesIdentityOrientation)
{
    const XrPosef anchor = seatedAnchorFromHeadPose(pose(kIdentityQ, 0.1f, 1.2f, -0.3f));
    expectPoseNear(anchor, pose(kIdentityQ, 0.1f, 1.2f, -0.3f));
}

TEST(SeatedAnchor, UT11_YawIsKept)
{
    const XrPosef head = pose(quatAxisAngle(0, 1, 0, 30.0f * kDeg), 0.0f, 1.0f, 0.0f);
    const XrPosef anchor = seatedAnchorFromHeadPose(head);
    EXPECT_NEAR(yawDegrees(anchor.orientation), 30.0f, 0.01f);
    expectPoseNear(anchor, head);
}

TEST(SeatedAnchor, UT11_PitchAndRollAreDropped)
{
    const XrQuaternionf q =
        mul(mul(quatAxisAngle(0, 1, 0, 40.0f * kDeg), quatAxisAngle(1, 0, 0, -35.0f * kDeg)), quatAxisAngle(0, 0, 1, 10.0f * kDeg));
    const XrPosef anchor = seatedAnchorFromHeadPose(pose(q, 0.2f, 1.1f, -0.4f));
    EXPECT_NEAR(yawDegrees(anchor.orientation), 40.0f, 0.01f);
    EXPECT_NEAR(anchor.orientation.x, 0.0f, kTol);
    EXPECT_NEAR(anchor.orientation.z, 0.0f, kTol);
    EXPECT_NEAR(anchor.position.x, 0.2f, kTol);
    EXPECT_NEAR(anchor.position.y, 1.1f, kTol);
    EXPECT_NEAR(anchor.position.z, -0.4f, kTol);
}

TEST(SeatedAnchor, UT11_LookingStraightDownGivesYawZero)
{
    const XrPosef anchor = seatedAnchorFromHeadPose(pose(quatAxisAngle(1, 0, 0, -90.0f * kDeg), 0.0f, 1.0f, 0.0f));
    EXPECT_FALSE(std::isnan(anchor.orientation.w));
    EXPECT_NEAR(yawDegrees(anchor.orientation), 0.0f, 0.01f);
}

TEST(SeatedAnchor, UT11_ComposeWithIdentityIsUnchanged)
{
    const XrPosef p = pose(quatAxisAngle(0, 1, 0, 25.0f * kDeg), 0.3f, 1.1f, -0.2f);
    const XrPosef identity = pose(kIdentityQ, 0, 0, 0);
    expectPoseNear(composePose(p, identity), p);
    expectPoseNear(composePose(identity, p), p);
}

TEST(SeatedAnchor, UT11_ComposeRotatesThenTranslates)
{
    // Yaw 90 deg about +Y turns -Z into -X; the parent sits at +X 1 m.
    const XrPosef parent = pose(quatAxisAngle(0, 1, 0, 90.0f * kDeg), 1.0f, 0.0f, 0.0f);
    const XrPosef out = composePose(parent, pose(kIdentityQ, 0.0f, 0.0f, -1.0f));
    EXPECT_NEAR(out.position.x, 0.0f, kTol);
    EXPECT_NEAR(out.position.y, 0.0f, kTol);
    EXPECT_NEAR(out.position.z, 0.0f, kTol);
}

TEST(SeatedAnchor, UT11_InverseUndoesPose)
{
    const XrQuaternionf q = mul(quatAxisAngle(0, 1, 0, 25.0f * kDeg), quatAxisAngle(1, 0, 0, 10.0f * kDeg));
    const XrPosef p = pose(q, 0.3f, 1.1f, -0.2f);
    expectPoseNear(composePose(invertPose(p), p), pose(kIdentityQ, 0, 0, 0));
    expectPoseNear(composePose(p, invertPose(p)), pose(kIdentityQ, 0, 0, 0));
}

TEST(SeatedAnchor, UT11_RigStaysPutWhenOnlyTheHeadMoves)
{
    XrPosef head = pose(quatAxisAngle(0, 1, 0, 15.0f * kDeg), 0.0f, 1.2f, 0.0f);
    const XrPosef anchor = seatedAnchorFromHeadPose(head);
    const XrPosef hub = composePose(anchor, pose(kIdentityQ, 0.0f, -0.15f, -0.55f));

    head = pose(quatAxisAngle(0, 1, 0, -40.0f * kDeg), 0.1f, 1.0f, 0.2f);  // lean and turn, no recentre
    expectPoseNear(composePose(anchor, pose(kIdentityQ, 0.0f, -0.15f, -0.55f)), hub);
}

TEST(SeatedAnchor, UT11_HubSitsBelowAndInFrontOfTheHead)
{
    // The default wheel hub (0, -0.15, -0.55) lands 15 cm below the head and 55 cm along its gaze.
    const XrPosef anchor = seatedAnchorFromHeadPose(pose(quatAxisAngle(0, 1, 0, 90.0f * kDeg), 0.0f, 1.2f, 0.0f));
    const XrPosef hub = composePose(anchor, pose(kIdentityQ, 0.0f, -0.15f, -0.55f));
    EXPECT_NEAR(hub.position.x, -0.55f, kTol);
    EXPECT_NEAR(hub.position.y, 1.05f, kTol);
    EXPECT_NEAR(hub.position.z, 0.0f, kTol);
}

TEST(KeyQueue, UT10_KeysComeOutInOrder)
{
    drainKeys();
    pushKeyChar('t');
    pushKeyChar('\t');
    pushKeyChar('+');
    char c = 0;
    ASSERT_TRUE(popKeyChar(c));
    EXPECT_EQ(c, 't');
    ASSERT_TRUE(popKeyChar(c));
    EXPECT_EQ(c, '\t');
    ASSERT_TRUE(popKeyChar(c));
    EXPECT_EQ(c, '+');
    EXPECT_FALSE(popKeyChar(c));
}

TEST(KeyQueue, UT10_FullQueueDropsExtraKeys)
{
    drainKeys();
    for (int i = 0; i < 70; ++i) {
        pushKeyChar(static_cast<char>('A' + (i % 26)));
    }
    int count = 0;
    char c = 0;
    while (popKeyChar(c)) {
        EXPECT_EQ(c, static_cast<char>('A' + (count % 26)));
        ++count;
    }
    EXPECT_EQ(count, 64);
}
