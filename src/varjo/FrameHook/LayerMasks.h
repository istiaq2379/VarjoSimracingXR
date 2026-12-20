#pragma once

// LayerMasks: the masks the layer cuts in one session, and the one combined mesh it
// draws them with (M4 "Masks from a rig profile"; SR-01, SR-07, SR-14; IF-02 "mask
// volumes in"; UT-14, UT-15). Plain C++17 with no OpenXR or platform headers, so it is
// unit-tested anywhere.
//
// A mask is a MaskGeometry primitive (box, cylinder or torus, pose included) plus how
// it is drawn: a margin, a soft edge and how much of the real world shows through it.
// FrameHook turns the session's list into one mesh with one alpha per vertex at session
// start (buildMaskMesh), hands both to the MaskRenderer once, and never touches them on
// the frame path.
//
// Alpha. The renderer writes alpha with blend op MIN (MaskRenderer.h), so the smallest
// alpha drawn at a pixel wins: overlapping shells and overlapping masks combine without
// any draw order, and a mask can only ever lower the game's alpha.
//   core shell:  the primitive inflated by marginM, alpha a0 = 1 - realWorld
//   soft ring i (i = 1 .. softSteps): the primitive inflated by marginM + softM * i / softSteps,
//                alpha a0 + (1 - a0) * i / (softSteps + 1)
// So alpha steps from a0 at the mask's surface towards 1 over softM metres outward,
// and the game's own alpha (1 after the force-alpha-one pass) stands beyond the last
// ring. Rings are shells of the same primitive grown by MaskGeometry::inflate (sizes
// and radii, never faces pushed out: plan, Module design, MaskGeometry).
//
// Refusals. A mask whose values are bad, or whose core or any ring MaskGeometry refuses
// to inflate, is refused on its own with a line saying why; the other masks are still
// drawn. A mask that would take the mesh past the vertex or index cap is refused the
// same way (masks are taken in list order). FrameHook passes every frame through when
// no mask is left.

#include "MaskGeometry.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace srxr
{
struct MaskSettings;

// The primitive, with its pose, in the mask anchor's space (MaskSettings box_anchor;
// rig space once rig.json drives the list).
using MaskPrimitive = std::variant<detection::Box, detection::Cylinder, detection::Torus>;

struct LayerMask {
    std::string name;               // for the log ("test_box", a rig.json mask's id)
    MaskPrimitive primitive;
    float marginM = 0.0f;           // grows (or, < 0, shrinks) the core shell on every side, metres
    float softM = 0.0f;             // width of the soft edge outside the core, metres, >= 0
    uint32_t softSteps = 0;         // rings across the soft edge; >= 1 when softM > 0, ignored when softM is 0
    float realWorld = 1.0f;         // 0..1: how much of the real world shows inside (1: only the real world)
    uint32_t radialSegments = 0;    // cylinder: segments around the axis (>= kMinSegments)
    uint32_t majorSegments = 0;     // torus: segments around the axis (>= kMinSegments)
    uint32_t minorSegments = 0;     // torus: segments around the tube (>= kMinSegments)
};

// The most the combined mask mesh may hold. A fixed safety cap, not a tuning value: it
// bounds the GPU buffers and the draw (mask GPU budget 0.5 ms, SR-07) whatever the list
// asks for. 65536 vertices hold, for example, twelve 32 x 16 tori with four soft rings
// each (12 * 5 * 512 = 30720) twice over; the index cap is six per vertex, a torus's ratio.
inline constexpr std::size_t kMaxMaskVertices = 65536;
inline constexpr std::size_t kMaxMaskIndices = 6 * kMaxMaskVertices;

struct MaskMeshLimits {
    std::size_t maxVertices = kMaxMaskVertices;
    std::size_t maxIndices = kMaxMaskIndices;
};

struct MaskMeshReport {
    uint32_t drawn = 0;    // masks in the mesh
    uint32_t refused = 0;  // masks left out
    uint32_t shells = 0;   // core shells plus soft rings in the mesh
    std::vector<std::string> lines;  // one per mask: drawn (shape, sizes, rings, alpha, counts) or refused (why)
};

// Rebuilds mesh and alphas (one alpha per mesh vertex) from masks, within limits.
// Allocates (session start only). Returns true when at least one mask was drawn.
bool buildMaskMesh(const std::vector<LayerMask>& masks, const MaskMeshLimits& limits, detection::Mesh& mesh, std::vector<float>& alphas,
    MaskMeshReport& report);

// The shape's name for the log: "box", "cylinder" or "torus".
const char* shapeName(const MaskPrimitive& primitive);

// The M3 test box from the mask settings (box_center_m, box_size_m, box_rotation_deg),
// as the session's only mask: margin 0, no soft edge, realWorld 1, so the layer cuts
// exactly the M3 hole. BOOTSTRAP until rig.json (src/config) supplies the list.
std::vector<LayerMask> layerMasksFromSettings(const MaskSettings& settings);
}  // namespace srxr
