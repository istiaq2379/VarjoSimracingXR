#include "D3D11MaskRenderer.h"

#if !defined(_WIN32)

namespace srxr
{
std::unique_ptr<MaskRenderer> makeD3D11MaskRenderer() { return nullptr; }
}  // namespace srxr

#else

#include "MaskFormats.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cstring>
#include <vector>

namespace srxr
{
namespace
{
using Microsoft::WRL::ComPtr;

// Compiled once at session start (vs_4_0 / ps_4_0: any D3D10-class device or newer).
// clipFromMesh is row-major for column vectors, the layout MaskMath.h builds.
constexpr char kShaderSource[] = R"hlsl(
cbuffer MaskConstants : register(b0)
{
    row_major float4x4 clipFromMesh;
};

float4 VsMesh(float3 position : POSITION) : SV_Position
{
    return mul(clipFromMesh, float4(position, 1.0));
}

// One triangle that covers the whole viewport: (-1, 1), (3, 1), (-1, -3).
float4 VsFull(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// Only alpha reaches the target (colour write mask alpha); colour stays the game's.
float4 PsAlphaZero() : SV_Target { return float4(0.0, 0.0, 0.0, 0.0); }
float4 PsAlphaOne() : SV_Target { return float4(0.0, 0.0, 0.0, 1.0); }
)hlsl";

// Queries in flight; a slot still busy skips that frame's sample. BOOTSTRAP: a fixed
// count until ConfigLoader (M4) brings diagnostics.json and its schema.
constexpr uint32_t kTimingSlots = 4;
constexpr size_t kSwapchainReserve = 16;

struct SwapchainEntry {
    uint64_t key = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t arraySize = 1;
    uint32_t imageCount = 0;
    std::vector<ComPtr<ID3D11RenderTargetView>> views;  // imageCount * arraySize, image-major
};

struct TimingSlot {
    ComPtr<ID3D11Query> disjoint;
    ComPtr<ID3D11Query> begin;
    ComPtr<ID3D11Query> end;
    bool pending = false;
};

class D3D11MaskRenderer final : public MaskRenderer
{
public:
    ~D3D11MaskRenderer() override { endSession(); }

    bool startSession(const MaskSessionDesc& desc, MaskRendererError& error) override;
    bool addSwapchain(uint64_t key, const MaskSwapchainDesc& desc, void* const* textures, uint32_t textureCount, MaskRendererError& error) override;
    void removeSwapchain(uint64_t key) override;
    bool draw(uint64_t key, uint32_t imageIndex, const MaskEyeDraw* eyes, uint32_t eyeCount, MaskRendererError& error) override;
    void takeTiming(MaskTiming& timing) override;
    void endSession() override;

private:
    bool compile(pD3DCompile compileFn, const char* entry, const char* target, ComPtr<ID3DBlob>& code, MaskRendererError& error);
    void collectTiming();

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11Device1> m_device1;
    ComPtr<ID3D11DeviceContext1> m_context;
    ComPtr<ID3DDeviceContextState> m_state;
    HMODULE m_compiler = nullptr;

    ComPtr<ID3D11VertexShader> m_vsMesh;
    ComPtr<ID3D11VertexShader> m_vsFull;
    ComPtr<ID3D11PixelShader> m_psZero;
    ComPtr<ID3D11PixelShader> m_psOne;
    ComPtr<ID3D11InputLayout> m_layout;
    ComPtr<ID3D11Buffer> m_vertices;
    ComPtr<ID3D11Buffer> m_indices;
    ComPtr<ID3D11Buffer> m_constants;
    ComPtr<ID3D11BlendState> m_blend;
    ComPtr<ID3D11RasterizerState> m_rasterizer;
    ComPtr<ID3D11DepthStencilState> m_depth;
    uint32_t m_indexCount = 0;
    bool m_forceAlphaOne = true;
    bool m_started = false;

    std::vector<SwapchainEntry> m_swapchains;

    TimingSlot m_slots[kTimingSlots];
    uint32_t m_nextSlot = 0;
    bool m_timingAvailable = false;
    uint32_t m_gpuSamples = 0;
    double m_gpuSumMs = 0.0;
    double m_gpuMaxMs = 0.0;
};

bool D3D11MaskRenderer::compile(pD3DCompile compileFn, const char* entry, const char* target, ComPtr<ID3DBlob>& code, MaskRendererError& error)
{
    ComPtr<ID3DBlob> messages;
    const HRESULT hr = compileFn(kShaderSource, sizeof(kShaderSource) - 1, "SimRacingXR_Mask.hlsl", nullptr, nullptr, entry, target,
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.ReleaseAndGetAddressOf(), messages.GetAddressOf());
    if (FAILED(hr)) {
        error.set("D3DCompile %s (%s) failed, hr 0x%08lX: %.100s", entry, target, static_cast<unsigned long>(hr),
            messages ? static_cast<const char*>(messages->GetBufferPointer()) : "");
        return false;
    }
    return true;
}

bool D3D11MaskRenderer::startSession(const MaskSessionDesc& desc, MaskRendererError& error)
{
    endSession();
    auto fail = [this]() {
        endSession();
        return false;
    };

    if (desc.nativeDevice == nullptr) {
        error.set("no D3D11 device in the session's graphics binding");
        return false;
    }
    if (desc.positions == nullptr || desc.vertexCount == 0 || desc.indices == nullptr || desc.indexCount == 0 || desc.indexCount % 3 != 0) {
        error.set("empty or malformed mask mesh (%u vertices, %u indices)", desc.vertexCount, desc.indexCount);
        return false;
    }
    m_device = static_cast<ID3D11Device*>(desc.nativeDevice);  // ComPtr assignment adds a reference
    HRESULT hr = m_device.As(&m_device1);
    if (FAILED(hr)) {
        error.set("the game's device has no ID3D11Device1 (D3D11.1 needed), hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }
    m_device1->GetImmediateContext1(m_context.GetAddressOf());
    if (!m_context) {
        error.set("no ID3D11DeviceContext1 immediate context");
        return fail();
    }
    const D3D_FEATURE_LEVEL level = m_device->GetFeatureLevel();
    if (level < D3D_FEATURE_LEVEL_10_0) {
        error.set("feature level 0x%X is below 10_0", static_cast<unsigned>(level));
        return fail();
    }

    // The renderer's own context state, so the game's bindings are never touched.
    const UINT stateFlags = (m_device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) != 0 ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    hr = m_device1->CreateDeviceContextState(stateFlags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, m_state.GetAddressOf());
    if (FAILED(hr)) {
        error.set("CreateDeviceContextState failed, hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }

    // Shaders: d3dcompiler_47.dll ships with Windows 10 and 11.
    m_compiler = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (m_compiler == nullptr) {
        error.set("can't load d3dcompiler_47.dll from System32 (error %lu)", GetLastError());
        return fail();
    }
    const auto compileFn = reinterpret_cast<pD3DCompile>(GetProcAddress(m_compiler, "D3DCompile"));
    if (compileFn == nullptr) {
        error.set("d3dcompiler_47.dll has no D3DCompile");
        return fail();
    }
    ComPtr<ID3DBlob> vsMesh, vsFull, psZero, psOne;
    if (!compile(compileFn, "VsMesh", "vs_4_0", vsMesh, error) || !compile(compileFn, "VsFull", "vs_4_0", vsFull, error) ||
        !compile(compileFn, "PsAlphaZero", "ps_4_0", psZero, error) || !compile(compileFn, "PsAlphaOne", "ps_4_0", psOne, error)) {
        return fail();
    }
    if (FAILED(hr = m_device->CreateVertexShader(vsMesh->GetBufferPointer(), vsMesh->GetBufferSize(), nullptr, m_vsMesh.GetAddressOf())) ||
        FAILED(hr = m_device->CreateVertexShader(vsFull->GetBufferPointer(), vsFull->GetBufferSize(), nullptr, m_vsFull.GetAddressOf())) ||
        FAILED(hr = m_device->CreatePixelShader(psZero->GetBufferPointer(), psZero->GetBufferSize(), nullptr, m_psZero.GetAddressOf())) ||
        FAILED(hr = m_device->CreatePixelShader(psOne->GetBufferPointer(), psOne->GetBufferSize(), nullptr, m_psOne.GetAddressOf()))) {
        error.set("creating the mask shaders failed, hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    if (FAILED(hr = m_device->CreateInputLayout(&element, 1, vsMesh->GetBufferPointer(), vsMesh->GetBufferSize(), m_layout.GetAddressOf()))) {
        error.set("CreateInputLayout failed, hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }

    // The mesh, uploaded once (the box doesn't move; its anchor goes into the matrix).
    D3D11_BUFFER_DESC buffer = {};
    buffer.Usage = D3D11_USAGE_IMMUTABLE;
    buffer.ByteWidth = desc.vertexCount * 3 * sizeof(float);
    buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data = {desc.positions, 0, 0};
    if (FAILED(hr = m_device->CreateBuffer(&buffer, &data, m_vertices.GetAddressOf()))) {
        error.set("creating the mask vertex buffer failed, hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }
    buffer.ByteWidth = desc.indexCount * sizeof(uint32_t);
    buffer.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = desc.indices;
    if (FAILED(hr = m_device->CreateBuffer(&buffer, &data, m_indices.GetAddressOf()))) {
        error.set("creating the mask index buffer failed, hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }
    buffer = {};
    buffer.Usage = D3D11_USAGE_DEFAULT;
    buffer.ByteWidth = 16 * sizeof(float);
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(hr = m_device->CreateBuffer(&buffer, nullptr, m_constants.GetAddressOf()))) {
        error.set("creating the mask constant buffer failed, hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }

    D3D11_BLEND_DESC blend = {};
    blend.RenderTarget[0].BlendEnable = FALSE;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
    D3D11_RASTERIZER_DESC raster = {};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;  // the eye may be inside the box
    raster.DepthClipEnable = FALSE;     // no near or far plane cuts a hole into the mask
    raster.ScissorEnable = TRUE;        // never outside the eye's rectangle
    D3D11_DEPTH_STENCIL_DESC depth = {};
    depth.DepthEnable = FALSE;
    depth.StencilEnable = FALSE;
    if (FAILED(hr = m_device->CreateBlendState(&blend, m_blend.GetAddressOf())) ||
        FAILED(hr = m_device->CreateRasterizerState(&raster, m_rasterizer.GetAddressOf())) ||
        FAILED(hr = m_device->CreateDepthStencilState(&depth, m_depth.GetAddressOf()))) {
        error.set("creating the mask pipeline states failed, hr 0x%08lX", static_cast<unsigned long>(hr));
        return fail();
    }

    // GPU timing is optional: without queries the mask still draws.
    m_timingAvailable = true;
    for (TimingSlot& slot : m_slots) {
        D3D11_QUERY_DESC query = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        if (FAILED(m_device->CreateQuery(&query, slot.disjoint.GetAddressOf()))) {
            m_timingAvailable = false;
        }
        query.Query = D3D11_QUERY_TIMESTAMP;
        if (FAILED(m_device->CreateQuery(&query, slot.begin.GetAddressOf())) || FAILED(m_device->CreateQuery(&query, slot.end.GetAddressOf()))) {
            m_timingAvailable = false;
        }
    }

    m_indexCount = desc.indexCount;
    m_forceAlphaOne = desc.forceAlphaOne;
    m_swapchains.reserve(kSwapchainReserve);
    m_started = true;
    return true;
}

bool D3D11MaskRenderer::addSwapchain(uint64_t key, const MaskSwapchainDesc& desc, void* const* textures, uint32_t textureCount, MaskRendererError& error)
{
    if (!m_started) {
        error.set("renderer not started");
        return false;
    }
    if (textures == nullptr || textureCount == 0) {
        error.set("swapchain has no images");
        return false;
    }
    if (desc.sampleCount > 1) {
        error.set("multisampled swapchain (%u samples) is not supported", desc.sampleCount);
        return false;
    }
    removeSwapchain(key);

    SwapchainEntry entry;
    entry.key = key;
    entry.imageCount = textureCount;
    for (uint32_t i = 0; i < textureCount; ++i) {
        auto* texture = static_cast<ID3D11Texture2D*>(textures[i]);
        if (texture == nullptr) {
            error.set("swapchain image %u is null", i);
            return false;
        }
        D3D11_TEXTURE2D_DESC td = {};
        texture->GetDesc(&td);
        if ((td.BindFlags & D3D11_BIND_RENDER_TARGET) == 0) {
            error.set("swapchain image %u has no render target binding", i);
            return false;
        }
        if (td.SampleDesc.Count > 1) {
            error.set("swapchain image %u is multisampled", i);
            return false;
        }
        const int64_t format = mask::renderTargetFormatFor(desc.format, static_cast<int64_t>(td.Format));
        if (format == 0) {
            error.set("swapchain format %lld (texture format %d) has no alpha channel the mask can write", static_cast<long long>(desc.format),
                static_cast<int>(td.Format));
            return false;
        }
        if (i == 0) {
            entry.width = td.Width;
            entry.height = td.Height;
            entry.arraySize = td.ArraySize > 0 ? td.ArraySize : 1;
            entry.views.resize(static_cast<size_t>(textureCount) * entry.arraySize);
        } else if (td.Width != entry.width || td.Height != entry.height || td.ArraySize != entry.arraySize) {
            error.set("swapchain image %u differs in size from image 0", i);
            return false;
        }
        for (uint32_t slice = 0; slice < entry.arraySize; ++slice) {
            D3D11_RENDER_TARGET_VIEW_DESC rtv = {};
            rtv.Format = static_cast<DXGI_FORMAT>(format);
            if (td.ArraySize > 1) {
                rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                rtv.Texture2DArray.MipSlice = 0;
                rtv.Texture2DArray.FirstArraySlice = slice;
                rtv.Texture2DArray.ArraySize = 1;
            } else {
                rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                rtv.Texture2D.MipSlice = 0;
            }
            const HRESULT hr = m_device->CreateRenderTargetView(texture, &rtv, entry.views[static_cast<size_t>(i) * entry.arraySize + slice].GetAddressOf());
            if (FAILED(hr)) {
                error.set("CreateRenderTargetView for image %u slice %u (format %lld) failed, hr 0x%08lX", i, slice, static_cast<long long>(format),
                    static_cast<unsigned long>(hr));
                return false;
            }
        }
    }
    m_swapchains.push_back(std::move(entry));
    return true;
}

void D3D11MaskRenderer::removeSwapchain(uint64_t key)
{
    for (auto it = m_swapchains.begin(); it != m_swapchains.end(); ++it) {
        if (it->key == key) {
            m_swapchains.erase(it);
            return;
        }
    }
}

void D3D11MaskRenderer::collectTiming()
{
    for (TimingSlot& slot : m_slots) {
        if (!slot.pending) {
            continue;
        }
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint = {};
        UINT64 begin = 0;
        UINT64 end = 0;
        if (m_context->GetData(slot.disjoint.Get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            m_context->GetData(slot.begin.Get(), &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
            m_context->GetData(slot.end.Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) {
            continue;  // not ready yet
        }
        slot.pending = false;
        if (disjoint.Disjoint || disjoint.Frequency == 0 || end < begin) {
            continue;
        }
        const double ms = static_cast<double>(end - begin) * 1000.0 / static_cast<double>(disjoint.Frequency);
        ++m_gpuSamples;
        m_gpuSumMs += ms;
        m_gpuMaxMs = ms > m_gpuMaxMs ? ms : m_gpuMaxMs;
    }
}

bool D3D11MaskRenderer::draw(uint64_t key, uint32_t imageIndex, const MaskEyeDraw* eyes, uint32_t eyeCount, MaskRendererError& error)
{
    if (!m_started) {
        error.set("renderer not started");
        return false;
    }
    const HRESULT removed = m_device->GetDeviceRemovedReason();
    if (removed != S_OK) {
        error.set("the D3D11 device was removed, reason 0x%08lX", static_cast<unsigned long>(removed));
        return false;
    }
    const SwapchainEntry* entry = nullptr;
    for (const SwapchainEntry& candidate : m_swapchains) {
        if (candidate.key == key) {
            entry = &candidate;
            break;
        }
    }
    if (entry == nullptr) {
        error.set("swapchain not registered with the mask renderer");
        return false;
    }
    if (imageIndex >= entry->imageCount) {
        error.set("image index %u out of range (%u images)", imageIndex, entry->imageCount);
        return false;
    }
    if (eyes == nullptr || eyeCount == 0) {
        return true;
    }
    for (uint32_t e = 0; e < eyeCount; ++e) {
        const MaskEyeDraw& eye = eyes[e];
        if (eye.arraySlice >= entry->arraySize) {
            error.set("array slice %u out of range (%u slices)", eye.arraySlice, entry->arraySize);
            return false;
        }
        if (eye.x < 0 || eye.y < 0 || eye.width <= 0 || eye.height <= 0 || static_cast<uint32_t>(eye.x) + static_cast<uint32_t>(eye.width) > entry->width ||
            static_cast<uint32_t>(eye.y) + static_cast<uint32_t>(eye.height) > entry->height) {
            error.set("eye rectangle %d,%d %dx%d outside the %ux%u image", eye.x, eye.y, eye.width, eye.height, entry->width, entry->height);
            return false;
        }
    }

    collectTiming();
    TimingSlot* slot = nullptr;
    if (m_timingAvailable && !m_slots[m_nextSlot].pending) {
        slot = &m_slots[m_nextSlot];
        m_nextSlot = (m_nextSlot + 1) % kTimingSlots;
    }

    ComPtr<ID3DDeviceContextState> gameState;
    m_context->SwapDeviceContextState(m_state.Get(), gameState.GetAddressOf());
    if (slot != nullptr) {
        m_context->Begin(slot->disjoint.Get());
        m_context->End(slot->begin.Get());
    }

    const UINT stride = 3 * sizeof(float);
    const UINT offset = 0;
    ID3D11Buffer* vertexBuffer = m_vertices.Get();
    ID3D11Buffer* constants = m_constants.Get();
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->IASetIndexBuffer(m_indices.Get(), DXGI_FORMAT_R32_UINT, 0);
    m_context->VSSetConstantBuffers(0, 1, &constants);
    m_context->RSSetState(m_rasterizer.Get());
    const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    m_context->OMSetBlendState(m_blend.Get(), blendFactor, 0xFFFFFFFFu);
    m_context->OMSetDepthStencilState(m_depth.Get(), 0);

    for (uint32_t e = 0; e < eyeCount; ++e) {
        const MaskEyeDraw& eye = eyes[e];
        ID3D11RenderTargetView* target = entry->views[static_cast<size_t>(imageIndex) * entry->arraySize + eye.arraySlice].Get();
        m_context->OMSetRenderTargets(1, &target, nullptr);
        const D3D11_VIEWPORT viewport = {static_cast<float>(eye.x), static_cast<float>(eye.y), static_cast<float>(eye.width),
            static_cast<float>(eye.height), 0.0f, 1.0f};
        const D3D11_RECT scissor = {eye.x, eye.y, eye.x + eye.width, eye.y + eye.height};
        m_context->RSSetViewports(1, &viewport);
        m_context->RSSetScissorRects(1, &scissor);

        if (m_forceAlphaOne) {
            m_context->IASetInputLayout(nullptr);
            m_context->VSSetShader(m_vsFull.Get(), nullptr, 0);
            m_context->PSSetShader(m_psOne.Get(), nullptr, 0);
            m_context->Draw(3, 0);
        }
        m_context->UpdateSubresource(m_constants.Get(), 0, nullptr, eye.clipFromMesh, 0, 0);
        m_context->IASetInputLayout(m_layout.Get());
        m_context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
        m_context->VSSetShader(m_vsMesh.Get(), nullptr, 0);
        m_context->PSSetShader(m_psZero.Get(), nullptr, 0);
        m_context->DrawIndexed(m_indexCount, 0, 0);
    }

    // Unbind the game's image from the renderer's state before handing the game its state back.
    m_context->OMSetRenderTargets(0, nullptr, nullptr);
    if (slot != nullptr) {
        m_context->End(slot->end.Get());
        m_context->End(slot->disjoint.Get());
        slot->pending = true;
    }
    m_context->SwapDeviceContextState(gameState.Get(), nullptr);
    return true;
}

void D3D11MaskRenderer::takeTiming(MaskTiming& timing)
{
    // Accumulators only: GetData on the immediate context happens in draw(), on the
    // game's render thread. This runs on the xrEndFrame thread (MaskRenderer.h).
    timing.gpuSamples = m_gpuSamples;
    timing.gpuMeanMs = m_gpuSamples > 0 ? m_gpuSumMs / m_gpuSamples : 0.0;
    timing.gpuMaxMs = m_gpuMaxMs;
    m_gpuSamples = 0;
    m_gpuSumMs = 0.0;
    m_gpuMaxMs = 0.0;
}

void D3D11MaskRenderer::endSession()
{
    m_started = false;
    m_swapchains.clear();
    for (TimingSlot& slot : m_slots) {
        slot = TimingSlot{};
    }
    m_nextSlot = 0;
    m_timingAvailable = false;
    m_vsMesh.Reset();
    m_vsFull.Reset();
    m_psZero.Reset();
    m_psOne.Reset();
    m_layout.Reset();
    m_vertices.Reset();
    m_indices.Reset();
    m_constants.Reset();
    m_blend.Reset();
    m_rasterizer.Reset();
    m_depth.Reset();
    m_state.Reset();
    m_context.Reset();
    m_device1.Reset();
    m_device.Reset();
    if (m_compiler != nullptr) {
        FreeLibrary(m_compiler);
        m_compiler = nullptr;
    }
}
}  // namespace

std::unique_ptr<MaskRenderer> makeD3D11MaskRenderer() { return std::make_unique<D3D11MaskRenderer>(); }
}  // namespace srxr

#endif
