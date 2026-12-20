// UT-08: MaskGeometry (SR-01, SR-02, IF-02).
// Plan row: "Inflate a box and a cylinder by 10 mm" -> "Closed mesh, sizes grow 20 mm,
// no gaps at edges".
//
// Written from the plan's module design (MaskGeometry: "Meshes for mask volumes",
// design rule "Grow masks by inflating sizes and radii, never by pushing faces out"),
// the rule "No allocation on the per-frame path after warm-up", and the API described
// in src/detection/MaskGeometry/MaskGeometry.h and src/detection/README.md. Not from
// MaskGeometry.cpp.
//
// - A 10 mm inflate grows every size of a box and a cylinder by 20 mm, and a torus's
//   tube by 20 mm (major radius unchanged), pose unchanged; seen in the parameters
//   and in the mesh bounds.
// - Every mesh is closed: checked here with an independent edge count (each directed
//   edge once, its reverse once), not only with isClosed.
// - Winding: positive signed volume close to the shape's volume, and every triangle's
//   normal points away from the solid.
// - No gaps: shared vertices (no two vertices at the same place), and the inflated
//   mesh holds the original with the full margin at faces, edges and corners.
// - A rotated primitive pose plus a rig pose places every vertex at
//   compose(rigPose, primitive.pose) of a point on the primitive's surface; a
//   non-unit quaternion is normalised.
// - Invalid input: inflate returns nullopt, append returns false and leaves the mesh
//   unchanged.
// - Several primitives in one mesh, indices offset per primitive.
// - Rebuilding (clear + append) into a reserved mesh performs no heap allocation.

#include <gtest/gtest.h>

#include "MaskGeometry.h"
#include "RigMath.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <new>
#include <utility>
#include <vector>

// --- Allocation counter -------------------------------------------------------------
// Global operator new replaced for this test binary; it counts only while armed.
namespace
{
std::atomic<bool> g_countAllocations{false};
std::atomic<long> g_allocationCount{0};

void* countedAlloc(std::size_t size)
{
    if (g_countAllocations.load(std::memory_order_relaxed)) {
        g_allocationCount.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::malloc(size == 0 ? 1 : size);
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;
}
}  // namespace

void* operator new(std::size_t size) { return countedAlloc(size); }
void* operator new[](std::size_t size) { return countedAlloc(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace srxr::detection;

namespace
{
constexpr float kMargin = 0.010f;  // 10 mm, the plan's row
constexpr float kTol = 1e-5f;      // 10 micrometres
constexpr double kPi = 3.14159265358979323846;

const float kNaN = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

Box makeBox(Vec3 half = {0.10f, 0.05f, 0.20f}) { return Box{identityPose(), half}; }
Cylinder makeCylinder(float r = 0.04f, float hh = 0.15f) { return Cylinder{identityPose(), r, hh}; }
Torus makeTorus(float R = 0.17f, float r = 0.015f) { return Torus{identityPose(), R, r}; }

// Independent closedness check: indices in range, no degenerate triangle, every
// directed edge exactly once, and its reverse exactly once.
::testing::AssertionResult independentlyClosed(const Mesh& mesh)
{
    if (mesh.positions.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return ::testing::AssertionFailure() << "empty mesh or index count not a multiple of 3";
    }
    std::map<std::pair<uint32_t, uint32_t>, int> edges;
    for (std::size_t t = 0; t < mesh.indices.size(); t += 3) {
        const uint32_t v[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        for (uint32_t i : v) {
            if (i >= mesh.positions.size()) {
                return ::testing::AssertionFailure() << "index " << i << " out of range";
            }
        }
        if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2]) {
            return ::testing::AssertionFailure() << "degenerate triangle at " << t / 3;
        }
        for (int e = 0; e < 3; ++e) {
            ++edges[{v[e], v[(e + 1) % 3]}];
        }
    }
    for (const auto& [edge, count] : edges) {
        if (count != 1) {
            return ::testing::AssertionFailure()
                   << "directed edge " << edge.first << "->" << edge.second << " used " << count << " times";
        }
        auto rev = edges.find({edge.second, edge.first});
        if (rev == edges.end() || rev->second != 1) {
            return ::testing::AssertionFailure()
                   << "edge " << edge.first << "->" << edge.second << " has no single reverse (gap or flip)";
        }
    }
    return ::testing::AssertionSuccess();
}

// No two vertices at the same place: a seam of duplicated vertices would be a gap.
::testing::AssertionResult verticesDistinct(const Mesh& mesh, float minDist = 1e-6f)
{
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        for (std::size_t j = i + 1; j < mesh.positions.size(); ++j) {
            if (length(mesh.positions[i] - mesh.positions[j]) < minDist) {
                return ::testing::AssertionFailure() << "vertices " << i << " and " << j << " coincide";
            }
        }
    }
    return ::testing::AssertionSuccess();
}

Vec3 triNormal(const Mesh& m, std::size_t t, Vec3* centroid = nullptr)
{
    const Vec3 a = m.positions[m.indices[t]];
    const Vec3 b = m.positions[m.indices[t + 1]];
    const Vec3 c = m.positions[m.indices[t + 2]];
    if (centroid != nullptr) {
        *centroid = (a + b + c) * (1.0f / 3.0f);
    }
    return cross(b - a, c - a);
}

// Every triangle of a convex mesh faces away from `centre`.
::testing::AssertionResult facesOutFromCentre(const Mesh& mesh, Vec3 centre)
{
    for (std::size_t t = 0; t < mesh.indices.size(); t += 3) {
        Vec3 c;
        const Vec3 n = triNormal(mesh, t, &c);
        if (!(dot(n, c - centre) > 0.0f)) {
            return ::testing::AssertionFailure() << "triangle " << t / 3 << " faces inwards";
        }
    }
    return ::testing::AssertionSuccess();
}

// Minimum over points of the inside distance to every triangle plane of a convex,
// outward-wound mesh (positive = inside).
float minInsideDistance(const Mesh& convexMesh, const std::vector<Vec3>& points)
{
    float best = std::numeric_limits<float>::max();
    for (std::size_t t = 0; t < convexMesh.indices.size(); t += 3) {
        Vec3 n = triNormal(convexMesh, t);
        n = n * (1.0f / length(n));
        const Vec3 a = convexMesh.positions[convexMesh.indices[t]];
        for (const Vec3& p : points) {
            best = std::min(best, -dot(n, p - a));
        }
    }
    return best;
}

void expectVecNear(Vec3 a, Vec3 b, float tol = kTol)
{
    EXPECT_NEAR(a.x, b.x, tol);
    EXPECT_NEAR(a.y, b.y, tol);
    EXPECT_NEAR(a.z, b.z, tol);
}

void expectPoseEq(const Pose& a, const Pose& b)
{
    EXPECT_EQ(a.position.x, b.position.x);
    EXPECT_EQ(a.position.y, b.position.y);
    EXPECT_EQ(a.position.z, b.position.z);
    EXPECT_EQ(a.orientation.x, b.orientation.x);
    EXPECT_EQ(a.orientation.y, b.orientation.y);
    EXPECT_EQ(a.orientation.z, b.orientation.z);
    EXPECT_EQ(a.orientation.w, b.orientation.w);
}

Vec3 size(const Aabb& b) { return b.max - b.min; }

Pose rotatedPrimitivePose()
{
    return Pose{fromAxisAngle({0.3f, 1.0f, -0.4f}, 0.7f), {0.05f, -0.02f, 0.30f}};
}
Pose rigPose()
{
    return Pose{fromAxisAngle({1.0f, 0.2f, 0.1f}, -0.45f), {0.40f, 0.90f, -0.60f}};
}
}  // namespace

// --- Inflation: sizes grow 20 mm --------------------------------------------------

TEST(MaskGeometryInflate, UT08_Box10mmGrowsEverySize20mmPoseUnchanged)
{
    Box box = makeBox();
    box.pose = rotatedPrimitivePose();
    const auto grown = inflate(box, kMargin);
    ASSERT_TRUE(grown.has_value());
    EXPECT_NEAR(2.0f * grown->halfExtents.x, 2.0f * box.halfExtents.x + 0.020f, 1e-6f);
    EXPECT_NEAR(2.0f * grown->halfExtents.y, 2.0f * box.halfExtents.y + 0.020f, 1e-6f);
    EXPECT_NEAR(2.0f * grown->halfExtents.z, 2.0f * box.halfExtents.z + 0.020f, 1e-6f);
    expectPoseEq(grown->pose, box.pose);
}

TEST(MaskGeometryInflate, UT08_Cylinder10mmGrowsDiameterAndHeight20mmPoseUnchanged)
{
    Cylinder cyl = makeCylinder();
    cyl.pose = rotatedPrimitivePose();
    const auto grown = inflate(cyl, kMargin);
    ASSERT_TRUE(grown.has_value());
    EXPECT_NEAR(2.0f * grown->radius, 2.0f * cyl.radius + 0.020f, 1e-6f);
    EXPECT_NEAR(2.0f * grown->halfHeight, 2.0f * cyl.halfHeight + 0.020f, 1e-6f);
    expectPoseEq(grown->pose, cyl.pose);
}

TEST(MaskGeometryInflate, UT08_Torus10mmGrowsTubeOnlyMajorRadiusUnchanged)
{
    Torus torus = makeTorus();
    torus.pose = rotatedPrimitivePose();
    const auto grown = inflate(torus, kMargin);
    ASSERT_TRUE(grown.has_value());
    EXPECT_EQ(grown->majorRadius, torus.majorRadius);
    EXPECT_NEAR(grown->minorRadius, torus.minorRadius + kMargin, 1e-6f);
    // Outer diameter +20 mm, inner diameter -20 mm, tube thickness +20 mm.
    EXPECT_NEAR(2.0f * (grown->majorRadius + grown->minorRadius),
                2.0f * (torus.majorRadius + torus.minorRadius) + 0.020f, 1e-6f);
    EXPECT_NEAR(2.0f * (grown->majorRadius - grown->minorRadius),
                2.0f * (torus.majorRadius - torus.minorRadius) - 0.020f, 1e-6f);
    expectPoseEq(grown->pose, torus.pose);
}

TEST(MaskGeometryInflate, UT08_InflatedBoxMeshBoundsGrow20mm)
{
    const Box box = makeBox();
    const auto grown = inflate(box, kMargin);
    ASSERT_TRUE(grown.has_value());
    Mesh before, after;
    ASSERT_TRUE(appendBox(before, box));
    ASSERT_TRUE(appendBox(after, *grown));
    const Vec3 s0 = size(bounds(before));
    const Vec3 s1 = size(bounds(after));
    expectVecNear(s0, box.halfExtents * 2.0f);
    expectVecNear(s1 - s0, {0.020f, 0.020f, 0.020f});
}

TEST(MaskGeometryInflate, UT08_InflatedCylinderMeshBoundsGrow20mm)
{
    const Cylinder cyl = makeCylinder();
    const auto grown = inflate(cyl, kMargin);
    ASSERT_TRUE(grown.has_value());
    Mesh before, after;
    ASSERT_TRUE(appendCylinder(before, cyl, 32));  // multiple of 4: bounds are exact
    ASSERT_TRUE(appendCylinder(after, *grown, 32));
    const Vec3 s0 = size(bounds(before));
    const Vec3 s1 = size(bounds(after));
    expectVecNear(s0, {2.0f * cyl.radius, 2.0f * cyl.halfHeight, 2.0f * cyl.radius});
    expectVecNear(s1 - s0, {0.020f, 0.020f, 0.020f});
}

TEST(MaskGeometryInflate, UT08_InflatedTorusMeshOuterGrowsInnerShrinks20mm)
{
    const Torus torus = makeTorus();
    const auto grown = inflate(torus, kMargin);
    ASSERT_TRUE(grown.has_value());
    Mesh before, after;
    ASSERT_TRUE(appendTorus(before, torus, 48, 16));
    ASSERT_TRUE(appendTorus(after, *grown, 48, 16));
    const Vec3 s0 = size(bounds(before));
    const Vec3 s1 = size(bounds(after));
    expectVecNear(s0, {2.0f * (torus.majorRadius + torus.minorRadius), 2.0f * torus.minorRadius,
                       2.0f * (torus.majorRadius + torus.minorRadius)});
    expectVecNear(s1 - s0, {0.020f, 0.020f, 0.020f});
    auto innerRadius = [](const Mesh& m) {
        float r = std::numeric_limits<float>::max();
        for (const Vec3& p : m.positions) {
            r = std::min(r, std::sqrt(p.x * p.x + p.z * p.z));
        }
        return r;
    };
    EXPECT_NEAR(2.0f * innerRadius(after), 2.0f * innerRadius(before) - 0.020f, kTol);
    EXPECT_NEAR(innerRadius(before), torus.majorRadius - torus.minorRadius, kTol);
}

TEST(MaskGeometryInflate, UT08_NegativeMarginShrinks)
{
    const auto box = inflate(makeBox(), -kMargin);
    ASSERT_TRUE(box.has_value());
    EXPECT_NEAR(box->halfExtents.y, 0.05f - kMargin, 1e-6f);
    const auto cyl = inflate(makeCylinder(), -kMargin);
    ASSERT_TRUE(cyl.has_value());
    EXPECT_NEAR(cyl->radius, 0.04f - kMargin, 1e-6f);
    EXPECT_NEAR(cyl->halfHeight, 0.15f - kMargin, 1e-6f);
    const auto torus = inflate(makeTorus(), -0.005f);
    ASSERT_TRUE(torus.has_value());
    EXPECT_NEAR(torus->minorRadius, 0.010f, 1e-6f);
    EXPECT_EQ(torus->majorRadius, 0.17f);
}

TEST(MaskGeometryInflate, UT08_ZeroMarginIsIdentity)
{
    const Box b = makeBox();
    const auto g = inflate(b, 0.0f);
    ASSERT_TRUE(g.has_value());
    EXPECT_EQ(g->halfExtents.x, b.halfExtents.x);
    EXPECT_EQ(g->halfExtents.y, b.halfExtents.y);
    EXPECT_EQ(g->halfExtents.z, b.halfExtents.z);
}

// --- Rejection of invalid input ------------------------------------------------------

TEST(MaskGeometryInflate, UT08_RejectsNonFiniteMargin)
{
    for (float m : {kNaN, kInf, -kInf}) {
        EXPECT_FALSE(inflate(makeBox(), m).has_value()) << m;
        EXPECT_FALSE(inflate(makeCylinder(), m).has_value()) << m;
        EXPECT_FALSE(inflate(makeTorus(), m).has_value()) << m;
    }
}

TEST(MaskGeometryInflate, UT08_RejectsShrinkToZeroOrBelowInsteadOfClamping)
{
    EXPECT_FALSE(inflate(makeBox({0.10f, 0.05f, 0.20f}), -0.05f).has_value());  // y reaches 0
    EXPECT_FALSE(inflate(makeBox({0.10f, 0.05f, 0.20f}), -0.06f).has_value());
    EXPECT_FALSE(inflate(makeCylinder(0.04f, 0.15f), -0.04f).has_value());  // radius reaches 0
    EXPECT_FALSE(inflate(makeCylinder(0.20f, 0.03f), -0.03f).has_value());  // height reaches 0
    EXPECT_FALSE(inflate(makeTorus(0.17f, 0.015f), -0.015f).has_value());   // tube reaches 0
}

TEST(MaskGeometryInflate, UT08_RejectsTorusTubeReachingItsAxis)
{
    EXPECT_FALSE(inflate(makeTorus(0.17f, 0.015f), 0.155f).has_value());  // minor == major
    EXPECT_FALSE(inflate(makeTorus(0.17f, 0.015f), 0.20f).has_value());   // minor > major
    EXPECT_TRUE(inflate(makeTorus(0.17f, 0.015f), 0.15f).has_value());    // just below
}

TEST(MaskGeometryInflate, UT08_RejectsInvalidPrimitives)
{
    Box zeroBox = makeBox({0.1f, 0.0f, 0.1f});
    Box negBox = makeBox({0.1f, -0.1f, 0.1f});
    Box nanBox = makeBox({0.1f, kNaN, 0.1f});
    Box zeroQuat = makeBox();
    zeroQuat.pose.orientation = {0.0f, 0.0f, 0.0f, 0.0f};
    Box nanPos = makeBox();
    nanPos.pose.position.x = kNaN;
    Box infQuat = makeBox();
    infQuat.pose.orientation.w = kInf;
    for (const Box& b : {zeroBox, negBox, nanBox, zeroQuat, nanPos, infQuat}) {
        EXPECT_FALSE(isValid(b));
        EXPECT_FALSE(inflate(b, kMargin).has_value());
    }
    // A large margin must not rescue an invalid box.
    EXPECT_FALSE(inflate(zeroBox, 1.0f).has_value());
    EXPECT_FALSE(inflate(negBox, 1.0f).has_value());

    Cylinder c0 = makeCylinder(0.0f, 0.1f);
    Cylinder c1 = makeCylinder(0.1f, -0.1f);
    Cylinder c2 = makeCylinder(kInf, 0.1f);
    Cylinder c3 = makeCylinder();
    c3.pose.orientation = {0.0f, 0.0f, 0.0f, 0.0f};
    for (const Cylinder& c : {c0, c1, c2, c3}) {
        EXPECT_FALSE(isValid(c));
        EXPECT_FALSE(inflate(c, kMargin).has_value());
    }

    Torus t0 = makeTorus(0.1f, 0.1f);   // minor == major
    Torus t1 = makeTorus(0.1f, 0.2f);   // minor > major
    Torus t2 = makeTorus(0.1f, 0.0f);
    Torus t3 = makeTorus(-0.1f, 0.01f);
    Torus t4 = makeTorus(kNaN, 0.01f);
    for (const Torus& t : {t0, t1, t2, t3, t4}) {
        EXPECT_FALSE(isValid(t));
        EXPECT_FALSE(inflate(t, kMargin).has_value());
    }
    // A shrink must not turn an invalid torus valid.
    EXPECT_FALSE(inflate(t1, -0.15f).has_value());

    EXPECT_TRUE(isValid(makeBox()));
    EXPECT_TRUE(isValid(makeCylinder()));
    EXPECT_TRUE(isValid(makeTorus()));
}

TEST(MaskGeometryMesh, UT08_AppendRejectsInvalidInputAndLeavesMeshUnchanged)
{
    Mesh mesh;
    ASSERT_TRUE(appendBox(mesh, makeBox()));
    const std::vector<Vec3> pos0 = mesh.positions;
    const std::vector<uint32_t> idx0 = mesh.indices;
    auto unchanged = [&] {
        ASSERT_EQ(mesh.positions.size(), pos0.size());
        ASSERT_EQ(mesh.indices, idx0);
        for (std::size_t i = 0; i < pos0.size(); ++i) {
            EXPECT_EQ(mesh.positions[i].x, pos0[i].x);
            EXPECT_EQ(mesh.positions[i].y, pos0[i].y);
            EXPECT_EQ(mesh.positions[i].z, pos0[i].z);
        }
    };

    Pose badRig = identityPose();
    badRig.position.y = kNaN;
    Pose zeroRig = identityPose();
    zeroRig.orientation = {0.0f, 0.0f, 0.0f, 0.0f};

    EXPECT_FALSE(appendBox(mesh, makeBox({0.1f, 0.0f, 0.1f})));
    unchanged();
    EXPECT_FALSE(appendBox(mesh, makeBox(), badRig));
    unchanged();
    EXPECT_FALSE(appendBox(mesh, makeBox(), zeroRig));
    unchanged();
    EXPECT_FALSE(appendCylinder(mesh, makeCylinder(), 2));
    unchanged();
    EXPECT_FALSE(appendCylinder(mesh, makeCylinder(), 0));
    unchanged();
    EXPECT_FALSE(appendCylinder(mesh, makeCylinder(-0.1f, 0.1f), 16));
    unchanged();
    EXPECT_FALSE(appendCylinder(mesh, makeCylinder(), 16, badRig));
    unchanged();
    EXPECT_FALSE(appendTorus(mesh, makeTorus(), 2, 16));
    unchanged();
    EXPECT_FALSE(appendTorus(mesh, makeTorus(), 16, 2));
    unchanged();
    EXPECT_FALSE(appendTorus(mesh, makeTorus(0.1f, 0.1f), 16, 8));
    unchanged();
    EXPECT_FALSE(appendTorus(mesh, makeTorus(), 16, 8, zeroRig));
    unchanged();
    // Over 2^32 vertices in total.
    EXPECT_FALSE(appendTorus(mesh, makeTorus(), 70000, 70000));
    unchanged();
}

// --- Mesh sizes ----------------------------------------------------------------------

TEST(MaskGeometryMesh, UT08_MeshSizesMatchDesign)
{
    EXPECT_EQ(boxMeshSize().vertices, 8u);
    EXPECT_EQ(boxMeshSize().indices, 36u);
    for (uint32_t n : {3u, 4u, 17u, 32u}) {
        EXPECT_EQ(cylinderMeshSize(n).vertices, 2u * n + 2u);
        EXPECT_EQ(cylinderMeshSize(n).indices, 12u * n);
    }
    EXPECT_EQ(torusMeshSize(24, 12).vertices, 24u * 12u);
    EXPECT_EQ(torusMeshSize(24, 12).indices, 6u * 24u * 12u);
    EXPECT_EQ(kMinSegments, 3u);
    EXPECT_EQ(cylinderMeshSize(2).vertices, 0u);
    EXPECT_EQ(cylinderMeshSize(2).indices, 0u);
    EXPECT_EQ(torusMeshSize(2, 12).vertices, 0u);
    EXPECT_EQ(torusMeshSize(12, 2).indices, 0u);
    EXPECT_EQ(torusMeshSize(70000, 70000).vertices, 0u);

    Mesh m;
    ASSERT_TRUE(appendBox(m, makeBox()));
    EXPECT_EQ(m.positions.size(), 8u);
    EXPECT_EQ(m.indices.size(), 36u);
    m.clear();
    ASSERT_TRUE(appendCylinder(m, makeCylinder(), 20));
    EXPECT_EQ(m.positions.size(), cylinderMeshSize(20).vertices);
    EXPECT_EQ(m.indices.size(), cylinderMeshSize(20).indices);
    m.clear();
    ASSERT_TRUE(appendTorus(m, makeTorus(), 20, 9));
    EXPECT_EQ(m.positions.size(), torusMeshSize(20, 9).vertices);
    EXPECT_EQ(m.indices.size(), torusMeshSize(20, 9).indices);
}

// --- Closed, wound outwards, no gaps ------------------------------------------------

TEST(MaskGeometryMesh, UT08_InflatedBoxMeshClosedOutwardNoGaps)
{
    const auto grown = inflate(makeBox(), kMargin);
    ASSERT_TRUE(grown.has_value());
    Mesh m;
    ASSERT_TRUE(appendBox(m, *grown));
    EXPECT_TRUE(independentlyClosed(m));
    EXPECT_TRUE(isClosed(m));
    EXPECT_TRUE(verticesDistinct(m));
    EXPECT_TRUE(facesOutFromCentre(m, {0, 0, 0}));
    const double expected = 8.0 * grown->halfExtents.x * grown->halfExtents.y * grown->halfExtents.z;
    EXPECT_NEAR(signedVolume(m), expected, expected * 1e-5);
}

TEST(MaskGeometryMesh, UT08_InflatedCylinderMeshClosedOutwardNoGaps)
{
    const auto grown = inflate(makeCylinder(), kMargin);
    ASSERT_TRUE(grown.has_value());
    for (uint32_t n : {3u, 7u, 16u, 32u}) {
        SCOPED_TRACE(n);
        Mesh m;
        ASSERT_TRUE(appendCylinder(m, *grown, n));
        EXPECT_TRUE(independentlyClosed(m));
        EXPECT_TRUE(isClosed(m));
        EXPECT_TRUE(verticesDistinct(m));
        EXPECT_TRUE(facesOutFromCentre(m, {0, 0, 0}));
        // Prism on the inscribed n-gon: area n/2 r^2 sin(2 pi / n), height 2 hh.
        const double r = grown->radius;
        const double expected = 0.5 * n * r * r * std::sin(2.0 * kPi / n) * 2.0 * grown->halfHeight;
        EXPECT_NEAR(signedVolume(m), expected, expected * 1e-4);
    }
}

TEST(MaskGeometryMesh, UT08_InflatedTorusMeshClosedOutwardNoGaps)
{
    const auto grown = inflate(makeTorus(), kMargin);
    ASSERT_TRUE(grown.has_value());
    for (auto [mj, mn] : {std::pair<uint32_t, uint32_t>{3u, 3u}, {12u, 5u}, {48u, 16u}}) {
        SCOPED_TRACE(::testing::Message() << mj << "x" << mn);
        Mesh m;
        ASSERT_TRUE(appendTorus(m, *grown, mj, mn));
        EXPECT_TRUE(independentlyClosed(m));
        EXPECT_TRUE(isClosed(m));
        EXPECT_TRUE(verticesDistinct(m));
        // Each triangle faces away from the tube centre of its own vertices (the mean of
        // each vertex's point on the centre circle; valid at any segment count, where
        // the nearest point of the true circle is not, for a coarse mesh).
        auto spine = [&](Vec3 p) {
            const float rho = std::sqrt(p.x * p.x + p.z * p.z);
            return Vec3{p.x / rho * grown->majorRadius, 0.0f, p.z / rho * grown->majorRadius};
        };
        for (std::size_t t = 0; t < m.indices.size(); t += 3) {
            Vec3 c;
            const Vec3 n = triNormal(m, t, &c);
            const Vec3 s = (spine(m.positions[m.indices[t]]) + spine(m.positions[m.indices[t + 1]]) +
                            spine(m.positions[m.indices[t + 2]])) *
                           (1.0f / 3.0f);
            ASSERT_GT(dot(n, c - s), 0.0f) << "triangle " << t / 3 << " faces inwards";
        }
        EXPECT_GT(signedVolume(m), 0.0);
    }
    // Fine mesh: volume close to (below) 2 pi^2 R r^2.
    Mesh fine;
    ASSERT_TRUE(appendTorus(fine, *grown, 128, 64));
    const double R = grown->majorRadius, r = grown->minorRadius;
    const double exact = 2.0 * kPi * kPi * R * r * r;
    EXPECT_LT(signedVolume(fine), exact * 1.0001);
    EXPECT_GT(signedVolume(fine), exact * 0.99);
}

TEST(MaskGeometryMesh, UT08_InflatedMeshHoldsOriginalWithFullMarginAtEdgesAndCorners)
{
    // Box: every original corner lies a full 10 mm inside every inflated face, so the
    // corners and edges of the grown mask stay closed and sharp.
    const Box box = makeBox();
    Mesh orig, grown;
    ASSERT_TRUE(appendBox(orig, box));
    ASSERT_TRUE(appendBox(grown, *inflate(box, kMargin)));
    EXPECT_NEAR(minInsideDistance(grown, orig.positions), kMargin, kTol);

    // Cylinder, same segment count: rim vertices are kMargin * cos(pi / n) inside the
    // grown facets, cap vertices a full kMargin inside the grown caps.
    const uint32_t n = 16;
    const Cylinder cyl = makeCylinder();
    Mesh corig, cgrown;
    ASSERT_TRUE(appendCylinder(corig, cyl, n));
    ASSERT_TRUE(appendCylinder(cgrown, *inflate(cyl, kMargin), n));
    EXPECT_NEAR(minInsideDistance(cgrown, corig.positions),
                kMargin * static_cast<float>(std::cos(kPi / n)), kTol);
}

TEST(MaskGeometryMesh, UT08_IsClosedDetectsHoleFlipAndSeam)
{
    Mesh good;
    ASSERT_TRUE(appendBox(good, makeBox()));
    ASSERT_TRUE(isClosed(good));

    Mesh hole = good;  // one triangle removed
    hole.indices.resize(hole.indices.size() - 3);
    EXPECT_FALSE(isClosed(hole));
    EXPECT_FALSE(independentlyClosed(hole));

    Mesh flip = good;  // one triangle wound the wrong way
    std::swap(flip.indices[1], flip.indices[2]);
    EXPECT_FALSE(isClosed(flip));

    Mesh seam = good;  // a duplicated vertex used by one triangle: a crack
    seam.positions.push_back(seam.positions[seam.indices[0]]);
    seam.indices[0] = static_cast<uint32_t>(seam.positions.size() - 1);
    EXPECT_FALSE(isClosed(seam));

    Mesh outOfRange = good;
    outOfRange.indices[0] = 1000;
    EXPECT_FALSE(isClosed(outOfRange));

    Mesh degenerate = good;
    degenerate.indices[1] = degenerate.indices[0];
    EXPECT_FALSE(isClosed(degenerate));

    EXPECT_FALSE(isClosed(Mesh{}));

    Mesh insideOut = good;
    for (std::size_t t = 0; t < insideOut.indices.size(); t += 3) {
        std::swap(insideOut.indices[t + 1], insideOut.indices[t + 2]);
    }
    EXPECT_LT(signedVolume(insideOut), 0.0);
    EXPECT_NEAR(signedVolume(insideOut), -signedVolume(good), 1e-9);
}

// --- Poses -------------------------------------------------------------------------

TEST(MaskGeometryMesh, UT08_RotatedPoseAndRigPosePlaceEveryVertexOnTheSurface)
{
    const Pose rig = rigPose();
    Box box = makeBox();
    box.pose = rotatedPrimitivePose();
    const Box grown = *inflate(box, kMargin);
    Mesh m;
    ASSERT_TRUE(appendBox(m, grown, rig));
    ASSERT_TRUE(independentlyClosed(m));
    const Pose toLocal = inverse(compose(rig, grown.pose));
    for (const Vec3& p : m.positions) {
        const Vec3 l = transformPoint(toLocal, p);
        EXPECT_NEAR(std::fabs(l.x), grown.halfExtents.x, kTol);
        EXPECT_NEAR(std::fabs(l.y), grown.halfExtents.y, kTol);
        EXPECT_NEAR(std::fabs(l.z), grown.halfExtents.z, kTol);
    }
    const double expected = 8.0 * grown.halfExtents.x * grown.halfExtents.y * grown.halfExtents.z;
    EXPECT_NEAR(signedVolume(m), expected, expected * 1e-4);  // rigid motion keeps volume and winding

    Cylinder cyl = makeCylinder();
    cyl.pose = rotatedPrimitivePose();
    const Cylinder cgrown = *inflate(cyl, kMargin);
    Mesh cm;
    ASSERT_TRUE(appendCylinder(cm, cgrown, 24, rig));
    ASSERT_TRUE(independentlyClosed(cm));
    EXPECT_GT(signedVolume(cm), 0.0);
    const Pose ctoLocal = inverse(compose(rig, cgrown.pose));
    for (const Vec3& p : cm.positions) {
        const Vec3 l = transformPoint(ctoLocal, p);
        const float rho = std::sqrt(l.x * l.x + l.z * l.z);
        const bool rim = std::fabs(rho - cgrown.radius) < kTol;
        const bool capCentre = rho < kTol;
        EXPECT_TRUE(rim || capCentre) << "rho " << rho;
        EXPECT_NEAR(std::fabs(l.y), cgrown.halfHeight, kTol);
    }

    Torus torus = makeTorus();
    torus.pose = rotatedPrimitivePose();
    const Torus tgrown = *inflate(torus, kMargin);
    Mesh tm;
    ASSERT_TRUE(appendTorus(tm, tgrown, 24, 8, rig));
    ASSERT_TRUE(independentlyClosed(tm));
    EXPECT_GT(signedVolume(tm), 0.0);
    const Pose ttoLocal = inverse(compose(rig, tgrown.pose));
    for (const Vec3& p : tm.positions) {
        const Vec3 l = transformPoint(ttoLocal, p);
        const float rho = std::sqrt(l.x * l.x + l.z * l.z);
        EXPECT_NEAR(std::hypot(rho - tgrown.majorRadius, l.y), tgrown.minorRadius, kTol);
    }
}

TEST(MaskGeometryMesh, UT08_NonUnitQuaternionsAreNormalised)
{
    Box unit = makeBox();
    unit.pose = rotatedPrimitivePose();
    Box scaled = unit;
    scaled.pose.orientation = {unit.pose.orientation.x * 3.0f, unit.pose.orientation.y * 3.0f,
                               unit.pose.orientation.z * 3.0f, unit.pose.orientation.w * 3.0f};
    Pose rig = rigPose();
    Pose rigScaled = rig;
    rigScaled.orientation = {rig.orientation.x * 0.5f, rig.orientation.y * 0.5f, rig.orientation.z * 0.5f,
                             rig.orientation.w * 0.5f};
    Mesh a, b;
    ASSERT_TRUE(appendBox(a, unit, rig));
    ASSERT_TRUE(appendBox(b, scaled, rigScaled));
    ASSERT_EQ(a.positions.size(), b.positions.size());
    for (std::size_t i = 0; i < a.positions.size(); ++i) {
        expectVecNear(a.positions[i], b.positions[i]);
    }
}

// --- Several primitives in one mesh ------------------------------------------------

TEST(MaskGeometryMesh, UT08_SeveralPrimitivesInOneMeshOffsetIndices)
{
    const Pose rig = rigPose();
    Box box = makeBox();
    box.pose.position = {0.5f, 0.0f, 0.0f};
    Cylinder cyl = makeCylinder();
    cyl.pose.position = {-0.5f, 0.0f, 0.0f};
    Torus torus = makeTorus();
    torus.pose = rotatedPrimitivePose();

    Mesh mb, mc, mt, all;
    ASSERT_TRUE(appendBox(mb, box, rig));
    ASSERT_TRUE(appendCylinder(mc, cyl, 16, rig));
    ASSERT_TRUE(appendTorus(mt, torus, 24, 8, rig));
    ASSERT_TRUE(appendBox(all, box, rig));
    ASSERT_TRUE(appendCylinder(all, cyl, 16, rig));
    ASSERT_TRUE(appendTorus(all, torus, 24, 8, rig));

    const MeshSize total = boxMeshSize() + cylinderMeshSize(16) + torusMeshSize(24, 8);
    EXPECT_EQ(all.positions.size(), total.vertices);
    EXPECT_EQ(all.indices.size(), total.indices);
    EXPECT_TRUE(independentlyClosed(all));
    EXPECT_TRUE(isClosed(all));
    EXPECT_NEAR(signedVolume(all), signedVolume(mb) + signedVolume(mc) + signedVolume(mt), 1e-7);

    // The cylinder's indices are offset by the box's 8 vertices, the torus's by both.
    const uint32_t offC = 8, offT = static_cast<uint32_t>(8 + mc.positions.size());
    for (std::size_t i = 0; i < mc.indices.size(); ++i) {
        EXPECT_EQ(all.indices[36 + i], mc.indices[i] + offC);
    }
    for (std::size_t i = 0; i < mt.indices.size(); ++i) {
        EXPECT_EQ(all.indices[36 + mc.indices.size() + i], mt.indices[i] + offT);
    }
}

// --- Per-frame path: no allocation after warm-up ------------------------------------

TEST(MaskGeometryMesh, UT08_RebuildIntoReservedMeshDoesNotAllocate)
{
    const Box box = *inflate(makeBox(), kMargin);
    const Cylinder cyl = *inflate(makeCylinder(), kMargin);
    const Torus torus = *inflate(makeTorus(), kMargin);

    // Warm-up.
    Mesh mesh;
    reserve(mesh, boxMeshSize() + cylinderMeshSize(32) + torusMeshSize(48, 16));
    const Vec3* posData = mesh.positions.data();
    const uint32_t* idxData = mesh.indices.data();
    const std::size_t posCap = mesh.positions.capacity();
    const std::size_t idxCap = mesh.indices.capacity();
    ASSERT_GE(posCap, boxMeshSize().vertices + cylinderMeshSize(32).vertices + torusMeshSize(48, 16).vertices);

    // Frames.
    bool ok = true;
    g_allocationCount = 0;
    g_countAllocations = true;
    for (int frame = 0; frame < 5; ++frame) {
        Pose rig = rigPose();
        rig.position.x += 0.001f * static_cast<float>(frame);
        mesh.clear();
        ok = appendBox(mesh, box, rig) && ok;
        ok = appendCylinder(mesh, cyl, 32, rig) && ok;
        ok = appendTorus(mesh, torus, 48, 16, rig) && ok;
    }
    g_countAllocations = false;

    EXPECT_TRUE(ok);
    EXPECT_EQ(g_allocationCount.load(), 0) << "heap allocations on the per-frame path";
    EXPECT_EQ(mesh.positions.data(), posData);
    EXPECT_EQ(mesh.indices.data(), idxData);
    EXPECT_EQ(mesh.positions.capacity(), posCap);
    EXPECT_EQ(mesh.indices.capacity(), idxCap);
    EXPECT_TRUE(independentlyClosed(mesh));
}

TEST(MaskGeometryMesh, UT08_ReserveAddsOnTopOfExistingContent)
{
    Mesh mesh;
    ASSERT_TRUE(appendBox(mesh, makeBox()));
    reserve(mesh, cylinderMeshSize(16));
    EXPECT_GE(mesh.positions.capacity(), 8u + cylinderMeshSize(16).vertices);
    EXPECT_GE(mesh.indices.capacity(), 36u + cylinderMeshSize(16).indices);
    g_allocationCount = 0;
    g_countAllocations = true;
    const bool ok = appendCylinder(mesh, makeCylinder(), 16);
    g_countAllocations = false;
    EXPECT_TRUE(ok);
    EXPECT_EQ(g_allocationCount.load(), 0);
}

// --- Chord sag -----------------------------------------------------------------------

TEST(MaskGeometryMesh, UT08_ChordSagMatchesFacetGap)
{
    EXPECT_NEAR(chordSag(0.04f, 16), 0.04f * (1.0f - std::cos(static_cast<float>(kPi) / 16.0f)), 1e-7f);
    EXPECT_EQ(chordSag(0.04f, 2), 0.0f);
    // The facet midpoint of a cylinder mesh lies chordSag inside the true radius.
    Mesh m;
    const Cylinder cyl = makeCylinder();
    ASSERT_TRUE(appendCylinder(m, cyl, 12));
    float minRho = std::numeric_limits<float>::max();
    for (std::size_t t = 0; t < m.indices.size(); t += 3) {
        const Vec3 a = m.positions[m.indices[t]];
        const Vec3 b = m.positions[m.indices[t + 1]];
        const Vec3 c = m.positions[m.indices[t + 2]];
        for (auto [p, q] : {std::pair<Vec3, Vec3>{a, b}, {b, c}, {c, a}}) {
            const float rp = std::hypot(p.x, p.z), rq = std::hypot(q.x, q.z);
            if (std::fabs(rp - cyl.radius) < kTol && std::fabs(rq - cyl.radius) < kTol) {
                const Vec3 mid = (p + q) * 0.5f;
                minRho = std::min(minRho, std::hypot(mid.x, mid.z));
            }
        }
    }
    EXPECT_NEAR(cyl.radius - minRho, chordSag(cyl.radius, 12), kTol);
}
