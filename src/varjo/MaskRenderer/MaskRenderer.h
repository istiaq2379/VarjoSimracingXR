#pragma once

// MaskRenderer: the interface FrameHook draws masks through (plan Module design,
// MaskRenderer; SR-01, UT-14, UT-15). Route "alpha_in_game_frame": write each mesh
// vertex's alpha (0 by default) inside the mask mesh into the game's own swapchain
// image with blend op MIN, leaving its colour as it is, optionally after writing alpha
// 1 everywhere in the eye's rectangle. M4: the mesh holds every mask and its soft-edge
// rings (LayerMasks.h), each shell with its own alpha.
//
// Plain C++ with no OpenXR, D3D or platform headers, so FrameHook stays portable and a
// unit test can hand FrameHook a fake renderer (UT-15: inject a renderer error). The
// D3D11 implementation is D3D11MaskRenderer.h (Windows); UT-14 drives it on WARP.
//
// Threading: not thread-safe. FrameHook calls one renderer under its mask lock, so two
// calls never overlap, but not always from the same thread: draw runs on the game's
// render thread (inside xrReleaseSwapchainImage), takeTiming on the xrEndFrame thread,
// the setup calls on whichever thread creates the session and swapchains. So only the
// calls made on the render thread (draw, updateMesh) may touch the device context, and
// the setup and teardown calls only the device; takeTiming must only read what draw gathered (the D3D11 immediate
// context is not thread-safe, and the game uses it on its render thread).
//
// Allocation: startSession and addSwapchain allocate (session start and swapchain
// creation, the warm-up). draw, updateMesh, takeTiming and the error path never
// allocate: errors go into a fixed-size MaskRendererError.

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>

namespace srxr
{
// A cause for the log, in a fixed buffer so the per-frame path never allocates.
struct MaskRendererError {
    char text[192] = {};

    void set(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
        __attribute__((format(printf, 2, 3)))
#endif
        ;
};

struct MaskSessionDesc {
    void* nativeDevice = nullptr;  // D3D11: the game's ID3D11Device* (from XrGraphicsBindingD3D11KHR)
    // The mask mesh in mesh space (metres), uploaded at session start. Three floats per
    // vertex, three indices per triangle. The renderer keeps no pointer to these after
    // startSession. May be empty (0 vertices and 0 indices) only when the capacities
    // below are given; an empty mesh draws nothing.
    const float* positions = nullptr;
    uint32_t vertexCount = 0;
    const uint32_t* indices = nullptr;
    uint32_t indexCount = 0;
    // The alpha each vertex writes, one float in 0..1 per vertex (vertexCount of them),
    // interpolated across each triangle. nullptr: every vertex writes alpha 0 (the M3 hole).
    // The renderer blends alpha with MIN (src and dest factor ONE, colour not written), so
    // where shells or masks overlap the smallest alpha wins, in any draw order, and a mask
    // only ever lowers the alpha already in the image.
    const float* alphas = nullptr;
    // Write alpha 1 in the eye rectangle before cutting the mask, so the MIN above starts
    // from 1. Without it the mask still only lowers alpha: a game pixel whose alpha is
    // already below a mask's keeps its own, and outside the masks the game's alpha stands.
    bool forceAlphaOne = true;
    // Room for the meshes updateMesh may bring later: the GPU buffers are made this large
    // at session start. 0: exactly the initial mesh's counts (a later mesh can't be larger).
    uint32_t vertexCapacity = 0;
    uint32_t indexCapacity = 0;
    // Indices [0, coreIndexCount) are core shells, drawn with both faces (an eye inside a
    // mask still has it cut); the rest are soft rings, drawn with back faces culled, so
    // a ring covers exactly its silhouette from outside and an eye inside a ring isn't
    // tinted all over. 0: every index is a core shell (no rings; M3's call).
    uint32_t coreIndexCount = 0;
};

// A replacement mesh for updateMesh and beginMeshUpload, laid out as in MaskSessionDesc.
// alphas may not be nullptr when vertexCount > 0. 0 vertices and 0 indices: no mask to draw.
struct MaskMeshData {
    const float* positions = nullptr;
    uint32_t vertexCount = 0;
    const uint32_t* indices = nullptr;
    uint32_t indexCount = 0;
    const float* alphas = nullptr;
    uint32_t coreIndexCount = 0;  // as MaskSessionDesc::coreIndexCount
};

// Checks a mesh fully: vertices and indices both zero or both not, the index count a
// multiple of 3, every array present, every index below vertexCount, every alpha in
// 0..1 (NaN fails), coreIndexCount a multiple of 3 and at most indexCount. False with
// the cause. Loops over the whole mesh: run it where the mesh is built (MaskMeshStore::
// publish, on the writer thread) or at session start, not per frame.
inline bool checkMaskMesh(const MaskMeshData& mesh, MaskRendererError& error);

// How far a chunked upload (beginMeshUpload) got.
enum class MaskUploadStep {
    InProgress,  // bytes are left; call stepMeshUpload again on a later frame
    Ready,       // all in: finishMeshUpload switches the draws to the new mesh
    Failed,      // error says why; the mesh in use stays
};

// One swapchain the game created, as the game asked for it (XrSwapchainCreateInfo).
struct MaskSwapchainDesc {
    int64_t format = 0;  // the game's view format (D3D11: a DXGI_FORMAT value)
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t arraySize = 0;
    uint32_t sampleCount = 0;
    uint32_t mipCount = 0;
};

// One eye to draw into a swapchain image.
struct MaskEyeDraw {
    int32_t x = 0;  // the eye's rectangle in the image (XrSwapchainSubImage::imageRect), pixels
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t arraySlice = 0;  // XrSwapchainSubImage::imageArrayIndex
    // Clip space from mesh space, row-major for column vectors: clip = M * (x, y, z, 1).
    // D3D clip conventions (z in 0..1, +y up in clip space = the top of the image).
    float clipFromMesh[16] = {};
};

// GPU time of the mask draws since the last takeTiming (both eyes of one frame are
// one sample when they are drawn in one call), and of the mesh upload steps apart.
struct MaskTiming {
    uint32_t gpuSamples = 0;
    double gpuMeanMs = 0.0;
    double gpuMaxMs = 0.0;
    uint32_t uploadGpuSamples = 0;
    double uploadGpuMeanMs = 0.0;
    double uploadGpuMaxMs = 0.0;
};

class MaskRenderer
{
public:
    virtual ~MaskRenderer() = default;

    // Session start: create every GPU resource the draws need (shaders, states, mesh
    // buffers, timing queries). False, with the cause, when it can't; the renderer is
    // then unusable and FrameHook passes every frame through.
    virtual bool startSession(const MaskSessionDesc& desc, MaskRendererError& error) = 0;

    // A swapchain the game created: prepare to draw into its images (D3D11: one render
    // target view per image and array slice). textures are the native images in
    // xrEnumerateSwapchainImages order (D3D11: ID3D11Texture2D*). False, with the cause,
    // when this swapchain can't be masked (format without alpha, MSAA, no render target
    // binding); it is then not registered.
    virtual bool addSwapchain(uint64_t key, const MaskSwapchainDesc& desc, void* const* textures, uint32_t textureCount, MaskRendererError& error) = 0;

    // Replaces the mesh the following draws use (M4: rig.json changed while the game
    // runs). Called on the render thread, where draw runs, never during a draw, and only
    // after startSession succeeded. Counts must fit the capacities startSession was given;
    // the data is copied to the GPU before this returns (the caller may reuse its arrays).
    // Never allocates. An empty mesh is allowed: draws then cut nothing. False, with the
    // cause, when the mesh doesn't fit or is malformed (index count not a multiple of 3,
    // a missing array, an alpha outside 0..1); the previous mesh then stays in use.
    virtual bool updateMesh(const MaskMeshData& mesh, MaskRendererError& error) = 0;

    // The same in steps, so a large mesh never costs one frame more than a byte budget
    // (SR-07). FrameHook calls these on the render thread at the first draw of a frame,
    // while it holds the MaskMeshStore lock, so the arrays stay valid and unchanged for
    // as long as it keeps stepping the same mesh; a newer mesh starts again with
    // beginMeshUpload (any upload in progress is dropped).
    //   beginMeshUpload: remembers the arrays and checks the counts against the
    //     capacities only; the contents must already have passed checkMaskMesh (the store
    //     checks them when the mesh is published). False with the cause: nothing changes.
    //   stepMeshUpload: copies up to byteBudget more bytes (0: all that is left) into
    //     storage the draws don't use, with its own GPU timing (MaskTiming upload*).
    //   finishMeshUpload: after Ready, the following draws use the new mesh.
    // None allocates or waits. The defaults here do it in one go through updateMesh at
    // finish (a renderer without double buffering; the unit tests' fake).
    virtual bool beginMeshUpload(const MaskMeshData& mesh, MaskRendererError& error)
    {
        (void)error;
        m_pendingMesh = mesh;
        return true;
    }
    virtual MaskUploadStep stepMeshUpload(uint32_t byteBudget, MaskRendererError& error)
    {
        (void)byteBudget;
        (void)error;
        return MaskUploadStep::Ready;
    }
    virtual bool finishMeshUpload(MaskRendererError& error) { return updateMesh(m_pendingMesh, error); }

    // The swapchain is about to be destroyed: drop what addSwapchain made. Unknown keys are ignored.
    virtual void removeSwapchain(uint64_t key) = 0;

    // Draws the mask for eyeCount eyes into image imageIndex of swapchain key, which the
    // game still holds (acquired and waited, not yet released). Leaves the game's
    // graphics state as it found it. False, with the cause, on any problem (unknown
    // swapchain, index or slice out of range, rectangle outside the image).
    virtual bool draw(uint64_t key, uint32_t imageIndex, const MaskEyeDraw* eyes, uint32_t eyeCount, MaskRendererError& error) = 0;

    // GPU timing gathered since the last call, then reset. Reads only what draw gathered:
    // no device or context call (it runs on another thread than draw). Never blocks.
    virtual void takeTiming(MaskTiming& timing) = 0;

    // Session end: release every GPU resource and the device reference. Safe to call twice.
    virtual void endSession() = 0;

private:
    MaskMeshData m_pendingMesh;  // the default beginMeshUpload's arrays
};

// Makes the renderer for the platform's graphics API (D3D11 on Windows), or nullptr
// where there is none. FrameHookSettings::makeMaskRenderer holds the one to use, so a
// test can put a fake in its place.
using MaskRendererFactory = std::function<std::unique_ptr<MaskRenderer>()>;

inline void MaskRendererError::set(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
}

inline bool checkMaskMesh(const MaskMeshData& mesh, MaskRendererError& error)
{
    if ((mesh.vertexCount == 0) != (mesh.indexCount == 0) || mesh.indexCount % 3 != 0 || mesh.coreIndexCount % 3 != 0 ||
        mesh.coreIndexCount > mesh.indexCount || (mesh.vertexCount > 0 && (mesh.positions == nullptr || mesh.alphas == nullptr)) ||
        (mesh.indexCount > 0 && mesh.indices == nullptr)) {
        error.set("malformed mask mesh (%u vertices, %u indices, %u core indices)", mesh.vertexCount, mesh.indexCount, mesh.coreIndexCount);
        return false;
    }
    for (uint32_t i = 0; i < mesh.vertexCount; ++i) {
        const float alpha = mesh.alphas[i];
        if (!(alpha >= 0.0f && alpha <= 1.0f)) {  // also false for NaN
            error.set("mask vertex %u has alpha %g, outside 0..1", i, static_cast<double>(alpha));
            return false;
        }
    }
    for (uint32_t i = 0; i < mesh.indexCount; ++i) {
        if (mesh.indices[i] >= mesh.vertexCount) {
            error.set("mask index %u is %u, not below the %u vertices", i, mesh.indices[i], mesh.vertexCount);
            return false;
        }
    }
    return true;
}
}  // namespace srxr
