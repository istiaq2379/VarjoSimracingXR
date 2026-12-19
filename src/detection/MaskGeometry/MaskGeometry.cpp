#include "MaskGeometry.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace srxr::detection
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kMaxVertices = static_cast<std::size_t>(std::numeric_limits<uint32_t>::max()) + 1u;

bool isPositiveFinite(float v) { return std::isfinite(v) && v > 0.0f; }

bool isValidPose(const Pose& pose)
{
    Quat unused;
    return isFinite(pose) && normalized(pose.orientation, unused);
}

// The pose with a unit quaternion, or false when that is impossible.
bool normalizedPose(const Pose& pose, Pose& out)
{
    if (!isFinite(pose.position)) {
        return false;
    }
    Quat q;
    if (!normalized(pose.orientation, q)) {
        return false;
    }
    out = {q, pose.position};
    return true;
}

// The world pose of a primitive: compose(rigPose, primitivePose), both normalised.
bool worldPose(const Pose& primitivePose, const Pose& rigPose, Pose& out)
{
    Pose prim;
    Pose rig;
    if (!normalizedPose(primitivePose, prim) || !normalizedPose(rigPose, rig)) {
        return false;
    }
    out = compose(rig, prim);
    Quat q;
    if (!normalized(out.orientation, q)) {  // keep it unit against rounding
        return false;
    }
    out.orientation = q;
    return true;
}

// The vertex base for the next primitive, or false when the new vertices would not
// fit 32-bit indices.
bool vertexBase(const Mesh& mesh, MeshSize size, uint32_t& base)
{
    if (size.vertices == 0 || mesh.positions.size() > kMaxVertices - size.vertices) {
        return false;
    }
    base = static_cast<uint32_t>(mesh.positions.size());
    return true;
}

void pushTriangle(Mesh& mesh, uint32_t a, uint32_t b, uint32_t c)
{
    mesh.indices.push_back(a);
    mesh.indices.push_back(b);
    mesh.indices.push_back(c);
}

// Quad a-b-c-d, counter-clockwise seen from outside, as two triangles.
void pushQuad(Mesh& mesh, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    pushTriangle(mesh, a, b, c);
    pushTriangle(mesh, a, c, d);
}

// Angle of segment i of n, in radians.
double segmentAngle(uint32_t i, uint32_t n) { return 2.0 * kPi * static_cast<double>(i) / static_cast<double>(n); }
}  // namespace

// --- Validity ------------------------------------------------------------------------

bool isValid(const Box& box)
{
    return isValidPose(box.pose) && isPositiveFinite(box.halfExtents.x) && isPositiveFinite(box.halfExtents.y) &&
           isPositiveFinite(box.halfExtents.z);
}

bool isValid(const Cylinder& cylinder)
{
    return isValidPose(cylinder.pose) && isPositiveFinite(cylinder.radius) && isPositiveFinite(cylinder.halfHeight);
}

bool isValid(const Torus& torus)
{
    return isValidPose(torus.pose) && isPositiveFinite(torus.majorRadius) && isPositiveFinite(torus.minorRadius) &&
           torus.minorRadius < torus.majorRadius;
}

// --- Inflation -----------------------------------------------------------------------

std::optional<Box> inflate(const Box& box, float marginM)
{
    if (!isValid(box) || !std::isfinite(marginM)) {
        return std::nullopt;
    }
    Box out = box;
    out.halfExtents = {box.halfExtents.x + marginM, box.halfExtents.y + marginM, box.halfExtents.z + marginM};
    return isValid(out) ? std::optional<Box>(out) : std::nullopt;
}

std::optional<Cylinder> inflate(const Cylinder& cylinder, float marginM)
{
    if (!isValid(cylinder) || !std::isfinite(marginM)) {
        return std::nullopt;
    }
    Cylinder out = cylinder;
    out.radius = cylinder.radius + marginM;
    out.halfHeight = cylinder.halfHeight + marginM;
    return isValid(out) ? std::optional<Cylinder>(out) : std::nullopt;
}

std::optional<Torus> inflate(const Torus& torus, float marginM)
{
    if (!isValid(torus) || !std::isfinite(marginM)) {
        return std::nullopt;
    }
    Torus out = torus;
    out.minorRadius = torus.minorRadius + marginM;
    return isValid(out) ? std::optional<Torus>(out) : std::nullopt;
}

// --- Sizes ---------------------------------------------------------------------------

MeshSize boxMeshSize() { return {8, 36}; }

MeshSize cylinderMeshSize(uint32_t radialSegments)
{
    if (radialSegments < kMinSegments) {
        return {};
    }
    const std::size_t n = radialSegments;
    if (2 * n + 2 > kMaxVertices) {
        return {};
    }
    return {2 * n + 2, 12 * n};
}

MeshSize torusMeshSize(uint32_t majorSegments, uint32_t minorSegments)
{
    if (majorSegments < kMinSegments || minorSegments < kMinSegments) {
        return {};
    }
    const std::size_t m = majorSegments;
    const std::size_t k = minorSegments;
    if (m > kMaxVertices / k) {
        return {};
    }
    return {m * k, 6 * m * k};
}

void reserve(Mesh& mesh, MeshSize size)
{
    mesh.positions.reserve(mesh.positions.size() + size.vertices);
    mesh.indices.reserve(mesh.indices.size() + size.indices);
}

float chordSag(float radius, uint32_t segments)
{
    if (segments < kMinSegments) {
        return 0.0f;
    }
    return static_cast<float>(static_cast<double>(radius) * (1.0 - std::cos(kPi / static_cast<double>(segments))));
}

// --- Mesh building -------------------------------------------------------------------

bool appendBox(Mesh& mesh, const Box& box, const Pose& rigPose)
{
    Pose pose;
    uint32_t base = 0;
    if (!isValid(box) || !worldPose(box.pose, rigPose, pose) || !vertexBase(mesh, boxMeshSize(), base)) {
        return false;
    }
    // Corner i: bit 0 sets +X, bit 1 sets +Y, bit 2 sets +Z.
    const Vec3 h = box.halfExtents;
    for (uint32_t i = 0; i < 8; ++i) {
        const Vec3 local{(i & 1u) ? h.x : -h.x, (i & 2u) ? h.y : -h.y, (i & 4u) ? h.z : -h.z};
        mesh.positions.push_back(transformPoint(pose, local));
    }
    pushQuad(mesh, base + 1, base + 3, base + 7, base + 5);  // +X
    pushQuad(mesh, base + 0, base + 4, base + 6, base + 2);  // -X
    pushQuad(mesh, base + 2, base + 6, base + 7, base + 3);  // +Y
    pushQuad(mesh, base + 0, base + 1, base + 5, base + 4);  // -Y
    pushQuad(mesh, base + 4, base + 5, base + 7, base + 6);  // +Z
    pushQuad(mesh, base + 0, base + 2, base + 3, base + 1);  // -Z
    return true;
}

bool appendCylinder(Mesh& mesh, const Cylinder& cylinder, uint32_t radialSegments, const Pose& rigPose)
{
    Pose pose;
    uint32_t base = 0;
    const MeshSize size = cylinderMeshSize(radialSegments);
    if (!isValid(cylinder) || size.vertices == 0 || !worldPose(cylinder.pose, rigPose, pose) ||
        !vertexBase(mesh, size, base)) {
        return false;
    }
    const uint32_t n = radialSegments;
    const float r = cylinder.radius;
    const float h = cylinder.halfHeight;
    // Vertices: bottom ring [0, n), top ring [n, 2n), bottom centre 2n, top centre 2n + 1.
    for (uint32_t ring = 0; ring < 2; ++ring) {
        const float y = ring == 0 ? -h : h;
        for (uint32_t i = 0; i < n; ++i) {
            const double a = segmentAngle(i, n);
            const Vec3 local{r * static_cast<float>(std::cos(a)), y, r * static_cast<float>(std::sin(a))};
            mesh.positions.push_back(transformPoint(pose, local));
        }
    }
    mesh.positions.push_back(transformPoint(pose, Vec3{0.0f, -h, 0.0f}));
    mesh.positions.push_back(transformPoint(pose, Vec3{0.0f, h, 0.0f}));

    const uint32_t bottomCentre = base + 2 * n;
    const uint32_t topCentre = base + 2 * n + 1;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t j = (i + 1) % n;
        const uint32_t bi = base + i;
        const uint32_t bj = base + j;
        const uint32_t ti = base + n + i;
        const uint32_t tj = base + n + j;
        pushQuad(mesh, bi, ti, tj, bj);           // side
        pushTriangle(mesh, topCentre, tj, ti);    // top cap, faces +Y
        pushTriangle(mesh, bottomCentre, bi, bj); // bottom cap, faces -Y
    }
    return true;
}

bool appendTorus(Mesh& mesh, const Torus& torus, uint32_t majorSegments, uint32_t minorSegments, const Pose& rigPose)
{
    Pose pose;
    uint32_t base = 0;
    const MeshSize size = torusMeshSize(majorSegments, minorSegments);
    if (!isValid(torus) || size.vertices == 0 || !worldPose(torus.pose, rigPose, pose) ||
        !vertexBase(mesh, size, base)) {
        return false;
    }
    const uint32_t m = majorSegments;
    const uint32_t k = minorSegments;
    const float majorR = torus.majorRadius;
    const float minorR = torus.minorRadius;
    // Vertex (i, j) = base + i * k + j: i around the axis, j around the tube.
    for (uint32_t i = 0; i < m; ++i) {
        const double phi = segmentAngle(i, m);
        const float cp = static_cast<float>(std::cos(phi));
        const float sp = static_cast<float>(std::sin(phi));
        for (uint32_t j = 0; j < k; ++j) {
            const double psi = segmentAngle(j, k);
            const float ring = majorR + minorR * static_cast<float>(std::cos(psi));
            const Vec3 local{ring * cp, minorR * static_cast<float>(std::sin(psi)), ring * sp};
            mesh.positions.push_back(transformPoint(pose, local));
        }
    }
    for (uint32_t i = 0; i < m; ++i) {
        const uint32_t i2 = (i + 1) % m;
        for (uint32_t j = 0; j < k; ++j) {
            const uint32_t j2 = (j + 1) % k;
            pushQuad(mesh, base + i * k + j, base + i * k + j2, base + i2 * k + j2, base + i2 * k + j);
        }
    }
    return true;
}

// --- Checks --------------------------------------------------------------------------

bool isClosed(const Mesh& mesh)
{
    const std::size_t count = mesh.indices.size();
    if (count == 0 || count % 3 != 0) {
        return false;
    }
    const std::size_t vertexCount = mesh.positions.size();
    std::vector<std::pair<uint32_t, uint32_t>> edges;
    edges.reserve(count);
    for (std::size_t t = 0; t < count; t += 3) {
        const uint32_t v[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        for (uint32_t idx : v) {
            if (idx >= vertexCount) {
                return false;
            }
        }
        if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) {
            return false;
        }
        edges.emplace_back(v[0], v[1]);
        edges.emplace_back(v[1], v[2]);
        edges.emplace_back(v[2], v[0]);
    }
    std::sort(edges.begin(), edges.end());
    if (std::adjacent_find(edges.begin(), edges.end()) != edges.end()) {
        return false;  // a directed edge used twice: inconsistent winding or a non-manifold edge
    }
    // Each directed edge is now unique; it needs its reverse once.
    for (const auto& e : edges) {
        if (!std::binary_search(edges.begin(), edges.end(), std::make_pair(e.second, e.first))) {
            return false;  // an open edge: a hole or a seam of duplicated vertices
        }
    }
    return true;
}

double signedVolume(const Mesh& mesh)
{
    double sum = 0.0;
    const std::size_t count = mesh.indices.size() - mesh.indices.size() % 3;
    for (std::size_t t = 0; t < count; t += 3) {
        const uint32_t ia = mesh.indices[t];
        const uint32_t ib = mesh.indices[t + 1];
        const uint32_t ic = mesh.indices[t + 2];
        if (ia >= mesh.positions.size() || ib >= mesh.positions.size() || ic >= mesh.positions.size()) {
            continue;
        }
        const Vec3 a = mesh.positions[ia];
        const Vec3 b = mesh.positions[ib];
        const Vec3 c = mesh.positions[ic];
        // a . (b x c) in double, so large meshes do not lose the small terms.
        const double bxcx = static_cast<double>(b.y) * c.z - static_cast<double>(b.z) * c.y;
        const double bxcy = static_cast<double>(b.z) * c.x - static_cast<double>(b.x) * c.z;
        const double bxcz = static_cast<double>(b.x) * c.y - static_cast<double>(b.y) * c.x;
        sum += a.x * bxcx + a.y * bxcy + a.z * bxcz;
    }
    return sum / 6.0;
}

Aabb bounds(const Mesh& mesh)
{
    Aabb box;
    if (mesh.positions.empty()) {
        return box;
    }
    box.empty = false;
    box.min = box.max = mesh.positions.front();
    for (const Vec3& p : mesh.positions) {
        box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y), std::min(box.min.z, p.z)};
        box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y), std::max(box.max.z, p.z)};
    }
    return box;
}
}  // namespace srxr::detection
