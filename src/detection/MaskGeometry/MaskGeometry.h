#pragma once

// MaskGeometry: closed triangle meshes for the mask volumes (plan: Module design,
// MaskGeometry, UT-08; SR-01, SR-02; IF-02 "mask volumes go in").
//
// The primitives match RigConfig's (box, cylinder, torus from rig.json). Until
// RigConfig exists (frontend-dev, src/config), callers fill them by hand: M3 draws one
// hard-coded box, M4 feeds the primitives from rig.json, M6 the wheel rim torus.
//
// Design rule: a mask grows by inflating its sizes and radii (inflate), never by
// pushing faces out along their normals. Every size stays a primitive parameter, so a
// grown torus is still a torus and a grown box still has sharp, closed corners.
//
// Meshes go into a caller-owned Mesh. Ask meshSize() for the counts, reserve once at
// warm-up, then clear and append every frame: append never allocates while the
// reserved capacity is enough (plan rule: no allocation on the per-frame path).
//
// Every mesh is closed and watertight with shared vertices (each edge is used by
// exactly two triangles, once in each direction), and every triangle is
// counter-clockwise seen from outside, so (b - a) x (c - a) points out of the volume.
//
// Nothing tunable lives here: the margin and the segment counts are arguments, and
// rig.json / pipeline.json will supply them.

#include "RigMath.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace srxr::detection
{
// --- Primitives (rig space, metres) ----------------------------------------------

// Box centred on its pose; halfExtents along the local X, Y and Z axes.
struct Box {
    Pose pose;
    Vec3 halfExtents;
};

// Cylinder centred on its pose, axis along local Y, from y = -halfHeight to +halfHeight.
struct Cylinder {
    Pose pose;
    float radius = 0.0f;
    float halfHeight = 0.0f;
};

// Ring torus centred on its pose, axis along local Y, tube centre circle in the local
// XZ plane. For the wheel rim: majorRadius is the rim radius to the middle of the
// grip, minorRadius the grip's half thickness.
struct Torus {
    Pose pose;
    float majorRadius = 0.0f;
    float minorRadius = 0.0f;
};

// A primitive is valid when its pose is finite with a non-zero quaternion, every size
// is finite and > 0, and (torus) minorRadius < majorRadius, so the tube does not
// cross the axis and the mesh does not intersect itself.
bool isValid(const Box& box);
bool isValid(const Cylinder& cylinder);
bool isValid(const Torus& torus);

// --- Inflation ---------------------------------------------------------------------

// The primitive grown by marginM metres on every side, pose unchanged:
//   Box:      every half extent + marginM          (each full size grows 2 * marginM)
//   Cylinder: radius + marginM, halfHeight + marginM (diameter and height grow 2 * marginM)
//   Torus:    minorRadius + marginM                (outer diameter grows 2 * marginM,
//                                                   inner diameter shrinks 2 * marginM)
// A negative margin shrinks. Rejected, not clamped: the result is std::nullopt when
// the input is invalid, marginM is not finite, or the result would not be valid
// (a size <= 0, or a torus whose minorRadius reaches its majorRadius). Clamping would
// need a floor size, which would be a tunable number in code.
std::optional<Box> inflate(const Box& box, float marginM);
std::optional<Cylinder> inflate(const Cylinder& cylinder, float marginM);
std::optional<Torus> inflate(const Torus& torus, float marginM);

// --- Meshes --------------------------------------------------------------------------

struct Mesh {
    std::vector<Vec3> positions;    // world (or rig) space, metres
    std::vector<uint32_t> indices;  // three per triangle

    // Empties the mesh and keeps its capacity (no deallocation).
    void clear()
    {
        positions.clear();
        indices.clear();
    }
};

struct MeshSize {
    std::size_t vertices = 0;
    std::size_t indices = 0;
};

inline MeshSize operator+(MeshSize a, MeshSize b) { return {a.vertices + b.vertices, a.indices + b.indices}; }

// Smallest segment count append accepts for cylinders and tori.
inline constexpr uint32_t kMinSegments = 3;

// Vertex and index counts of one primitive's mesh. Zero counts when a segment count
// is below kMinSegments or the mesh would need more than 2^32 vertices.
//   Box:      8 vertices, 36 indices.
//   Cylinder: 2 * radialSegments + 2 vertices, 12 * radialSegments indices.
//   Torus:    majorSegments * minorSegments vertices, 6 * majorSegments * minorSegments indices.
MeshSize boxMeshSize();
MeshSize cylinderMeshSize(uint32_t radialSegments);
MeshSize torusMeshSize(uint32_t majorSegments, uint32_t minorSegments);

// Reserves capacity for `size` more vertices and indices on top of what mesh holds.
void reserve(Mesh& mesh, MeshSize size);

// Appends the primitive's mesh after what mesh already holds (indices offset to the
// new vertices), transformed by compose(rigPose, primitive.pose): primitive space to
// rig space, then, when rigPose is given, rig space to world space. The orientation
// quaternions are normalised first.
//
// Vertices lie on the true surface: corners for a box; rings at angles 2*pi*i/N
// starting at local +X for a cylinder; for a torus the same around the axis and, for
// the tube, starting at the outer equator (local +X) and turning towards +Y. So with
// N a multiple of 4 an untransformed mesh's bounds match the primitive's exactly. The
// flat facets between vertices lie inside the curved surface by at most
// radius * (1 - cos(pi / N)) (see chordSag); pick N or the margin to cover it.
//
// Returns false and leaves mesh untouched when the primitive or rigPose is invalid, a
// segment count is below kMinSegments, or the total vertex count would pass 2^32.
// Allocates only when mesh lacks capacity.
bool appendBox(Mesh& mesh, const Box& box, const Pose& rigPose = identityPose());
bool appendCylinder(Mesh& mesh, const Cylinder& cylinder, uint32_t radialSegments,
                    const Pose& rigPose = identityPose());
bool appendTorus(Mesh& mesh, const Torus& torus, uint32_t majorSegments, uint32_t minorSegments,
                 const Pose& rigPose = identityPose());

// Largest gap between a circle of `radius` and the N-gon on it with vertices on the
// circle: radius * (1 - cos(pi / segments)). Zero for segments < kMinSegments.
float chordSag(float radius, uint32_t segments);

// --- Checks (tests, the bench; they allocate, keep them off the per-frame path) ---

// True when the mesh is non-empty, the index count is a multiple of 3, every index is
// in range, no triangle repeats a vertex, and every directed edge (a, b) appears
// exactly once with its reverse (b, a) also exactly once: closed, watertight,
// consistently wound, with shared vertices (a seam of duplicated vertices fails).
bool isClosed(const Mesh& mesh);

// Signed volume in cubic metres (divergence theorem). Positive for a closed mesh wound
// counter-clockwise seen from outside; negative when it is inside out.
double signedVolume(const Mesh& mesh);

struct Aabb {
    Vec3 min;
    Vec3 max;
    bool empty = true;  // true for a mesh with no vertices; min and max are then zero
};

// Axis-aligned bounds of all vertices.
Aabb bounds(const Mesh& mesh);
}  // namespace srxr::detection
