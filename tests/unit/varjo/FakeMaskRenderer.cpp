#include "FakeMaskRenderer.hpp"

#include "FakeNextLayer.hpp"

namespace srxr_test
{
namespace
{
FakeRenderer g_renderer;

class FakeMaskRendererImpl final : public srxr::MaskRenderer
{
public:
    FakeMaskRendererImpl() { ++g_renderer.made; }
    ~FakeMaskRendererImpl() override { ++g_renderer.destroyed; }

    bool startSession(const srxr::MaskSessionDesc& desc, srxr::MaskRendererError& error) override
    {
        FakeRenderer& r = g_renderer;
        ++r.startCalls;
        r.startDesc = desc;
        // The renderer may keep no pointer to the mesh after startSession: copy it.
        r.meshVertexCount = desc.vertexCount;
        r.meshIndexCount = desc.indexCount;
        for (uint32_t i = 0; desc.positions != nullptr && i < 3 * desc.vertexCount && i < 3 * kMaxRecordedMeshVertices; ++i) {
            r.meshPositions[i] = desc.positions[i];
        }
        for (uint32_t i = 0; desc.indices != nullptr && i < desc.indexCount && i < kMaxRecordedMeshIndices; ++i) r.meshIndices[i] = desc.indices[i];
        for (uint32_t i = 0; desc.alphas != nullptr && i < desc.vertexCount && i < kMaxRecordedMeshVertices; ++i) r.meshAlphas[i] = desc.alphas[i];
        r.startDesc.positions = r.meshPositions;
        if (desc.alphas != nullptr) r.startDesc.alphas = r.meshAlphas;
        r.startDesc.indices = r.meshIndices;
        if (!r.startResult) {
            error.set("%s (startSession)", r.errorText);
            return false;
        }
        return true;
    }

    bool updateMesh(const srxr::MaskMeshData& mesh, srxr::MaskRendererError& error) override
    {
        FakeRenderer& r = g_renderer;
        ++r.updateMeshCalls;
        r.drawCallsAtLastUpdate = r.drawCalls;
        r.lastUpdate = mesh;
        for (uint32_t i = 0; mesh.positions != nullptr && i < 3 * mesh.vertexCount && i < 3 * kMaxRecordedMeshVertices; ++i) {
            r.lastUpdatePositions[i] = mesh.positions[i];
        }
        for (uint32_t i = 0; mesh.alphas != nullptr && i < mesh.vertexCount && i < kMaxRecordedMeshVertices; ++i) r.lastUpdateAlphas[i] = mesh.alphas[i];
        r.lastUpdate.positions = nullptr;
        r.lastUpdate.indices = nullptr;
        r.lastUpdate.alphas = nullptr;
        if (!r.updateMeshResult) {
            error.set("%s (updateMesh)", r.errorText);
            return false;
        }
        return true;
    }

    bool addSwapchain(uint64_t key, const srxr::MaskSwapchainDesc& desc, void* const* textures, uint32_t textureCount,
        srxr::MaskRendererError& error) override
    {
        FakeRenderer& r = g_renderer;
        ++r.addSwapchainCalls;
        if (r.swapchainCount < kMaxFakeRendererSwapchains) {
            FakeRendererSwapchain& s = r.swapchains[r.swapchainCount++];
            s.key = key;
            s.desc = desc;
            s.textureCount = textureCount;
            for (uint32_t i = 0; textures != nullptr && i < textureCount && i < kMaxFakeRendererTextures; ++i) s.textures[i] = textures[i];
        }
        if (!r.addSwapchainResult) {
            error.set("%s (addSwapchain)", r.errorText);
            return false;
        }
        return true;
    }

    void removeSwapchain(uint64_t key) override
    {
        FakeRenderer& r = g_renderer;
        ++r.removeSwapchainCalls;
        for (uint32_t i = 0; i < r.swapchainCount; ++i) {
            if (r.swapchains[i].key == key) r.swapchains[i].removed = true;
        }
    }

    bool draw(uint64_t key, uint32_t imageIndex, const srxr::MaskEyeDraw* eyes, uint32_t eyeCount, srxr::MaskRendererError& error) override
    {
        FakeRenderer& r = g_renderer;
        ++r.drawCalls;
        if (r.drawCalls <= static_cast<int>(kMaxRecordedDraws)) {
            FakeRendererDraw& d = r.draws[r.drawCalls - 1];
            d.key = key;
            d.imageIndex = imageIndex;
            d.eyeCount = eyeCount;
            for (uint32_t e = 0; eyes != nullptr && e < eyeCount && e < 2; ++e) d.eyes[e] = eyes[e];
            d.releaseCallsBefore = fakeNext().releaseCalls;
        }
        const bool fail = !r.drawResult || (r.failDrawNumber > 0 && r.drawCalls >= r.failDrawNumber);
        if (fail) {
            ++r.failedDraws;
            error.set("%s (draw)", r.errorText);
            return false;
        }
        return true;
    }

    void takeTiming(srxr::MaskTiming& timing) override
    {
        ++g_renderer.takeTimingCalls;
        timing = srxr::MaskTiming{};
    }

    void endSession() override { ++g_renderer.endSessionCalls; }
};
}  // namespace

FakeRenderer& fakeRenderer() { return g_renderer; }

void resetFakeRenderer() { g_renderer = FakeRenderer{}; }

srxr::MaskRendererFactory fakeMaskRendererFactory()
{
    return []() -> std::unique_ptr<srxr::MaskRenderer> {
        if (g_renderer.factoryReturnsNull) return nullptr;
        return std::make_unique<FakeMaskRendererImpl>();
    };
}
}  // namespace srxr_test
