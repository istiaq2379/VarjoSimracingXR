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
#include <mutex>
#include <string>
#include <variant>
#include <vector>

namespace srxr
{
struct MaskSettings;

// The primitive, with its pose, in the mask anchor's space (MaskSettings box_anchor;
// for rig.json's masks that is rig space, the game's reference space until Anchoring).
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

// The latest combined mesh, handed from the thread that builds it to the render thread
// (M4: rig.json changes while the game runs). Writers: instance setup, then the rig.json
// watcher thread (RigMaskWatcher.h). Readers: session start (read, may wait) and the
// release hook on the render thread (tryTakeNewer: never waits, never allocates).
//
// One copy behind a mutex. The writer builds the next mesh in its own storage, off the
// frame path, and only copies it in here; reserve sizes this copy once, so a publish
// within the reserved size never allocates either. The render thread uses the copy in
// place (the renderer uploads it to its GPU buffers under the lock) and skips a frame's
// check when the writer holds the lock; it tries again on the next frame.
struct MaskMeshCounts {
    uint32_t masks = 0;    // masks drawn
    uint32_t refused = 0;  // masks left out
    uint32_t shells = 0;   // core shells and soft rings
};

struct MaskMeshView {
    const float* positions = nullptr;  // three per vertex
    const float* alphas = nullptr;     // one per vertex
    const uint32_t* indices = nullptr;
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
    MaskMeshCounts counts;
};

class MaskMeshStore
{
public:
    // Room for this many vertices and indices (setup only; allocates).
    void reserve(std::size_t vertices, std::size_t indices);

    // Copies mesh and alphas in as the newest mesh (generation + 1). False, nothing
    // changed, when alphas doesn't have one value per vertex or the counts don't fit 32 bits.
    bool publish(const detection::Mesh& mesh, const std::vector<float>& alphas, const MaskMeshCounts& counts);

    // Render thread. When the lock is free and a mesh newer than seenGeneration is in,
    // calls use(view) under the lock, sets seenGeneration and returns true. Otherwise
    // returns false at once. Never waits or allocates (use must not either).
    template <class Use>
    bool tryTakeNewer(uint64_t& seenGeneration, Use&& use)
    {
        std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
        if (!lock.owns_lock() || m_generation == seenGeneration) {
            return false;
        }
        use(viewLocked());
        seenGeneration = m_generation;
        return true;
    }

    // Setup (may wait): calls use(view) under the lock with the newest mesh and returns
    // its generation; 0, and use not called, when nothing was published yet.
    template <class Use>
    uint64_t read(Use&& use)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_generation == 0) {
            return 0;
        }
        use(viewLocked());
        return m_generation;
    }

    uint64_t generation() const;

private:
    MaskMeshView viewLocked() const;

    mutable std::mutex m_mutex;
    detection::Mesh m_mesh;
    std::vector<float> m_alphas;
    MaskMeshCounts m_counts;
    uint64_t m_generation = 0;
};

// The shape's name for the log: "box", "cylinder" or "torus".
const char* shapeName(const MaskPrimitive& primitive);

// The M3 test box from the mask settings (box_center_m, box_size_m, box_rotation_deg),
// as the session's only mask: margin 0, no soft edge, realWorld 1, so the layer cuts
// exactly the M3 hole. Used when there is no config folder for rig.json (RigMasks.h).
std::vector<LayerMask> layerMasksFromSettings(const MaskSettings& settings);
}  // namespace srxr
