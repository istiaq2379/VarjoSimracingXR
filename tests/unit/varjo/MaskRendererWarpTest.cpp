// UT-14 MaskRenderer (WARP): "Draw a box mask into a test image" -> "Alpha 0 inside,
// unchanged outside". Windows only: the D3D11 MaskRenderer (makeD3D11MaskRenderer,
// D3D11MaskRenderer.h) draws on a WARP software device, so no GPU or headset is needed.
//
// Written from MaskRenderer.h and D3D11MaskRenderer.h (9ce8187): the renderer writes
// alpha 0 inside the mask mesh into the game's image and leaves colour as it is; with
// forceAlphaOne it first writes alpha 1 in the eye's rectangle; it draws only inside the
// eye's rectangle and array slice; TYPELESS textures are drawn through the game's typed
// format (sRGB included); it leaves the game's D3D11 state as it found it; it refuses
// swapchains it can't mask and draws it can't make.
//
// The test image: every pixel a distinct colour and alpha 200, so "unchanged" is a byte
// compare against the original. The box: 0.5 m wide, high and deep, centred 1 m ahead
// of an eye at the origin with a 45 degree half fov (tangent 1). Its near face, 0.75 m
// ahead, is its silhouette: tangents +-1/3, so in NDC +-1/3, which is the middle third
// of the eye's rectangle in x and y. Pixels within 2 px of that edge aren't checked
// (rasterisation rules); everything else is.

#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include "D3D11MaskRenderer.h"
#include "MaskMath.h"
#include "MaskRenderer.h"

namespace
{
template <typename T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { reset(); }
    void reset()
    {
        if (p != nullptr) p->Release();
        p = nullptr;
    }
    T** put()
    {
        reset();
        return &p;
    }
    T* operator->() const { return p; }
    T* get() const { return p; }
};

constexpr float kHalfFovRad = 0.78539816339f;  // 45 degrees: tangent 1

// The box: 8 corners, 12 triangles (winding doesn't matter: the renderer doesn't cull).
const float kBoxPositions[] = {
    -0.25f, -0.25f, -0.75f, 0.25f, -0.25f, -0.75f, 0.25f, 0.25f, -0.75f, -0.25f, 0.25f, -0.75f,
    -0.25f, -0.25f, -1.25f, 0.25f, -0.25f, -1.25f, 0.25f, 0.25f, -1.25f, -0.25f, 0.25f, -1.25f,
};
const uint32_t kBoxIndices[] = {
    0, 1, 2, 0, 2, 3,  // near
    4, 6, 5, 4, 7, 6,  // far
    0, 4, 5, 0, 5, 1,  // bottom
    3, 2, 6, 3, 6, 7,  // top
    0, 3, 7, 0, 7, 4,  // left
    1, 5, 6, 1, 6, 2,  // right
};

srxr::MaskEyeDraw eyeDraw(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t slice = 0)
{
    srxr::MaskEyeDraw eye;
    eye.x = x;
    eye.y = y;
    eye.width = w;
    eye.height = h;
    eye.arraySlice = slice;
    const srxr::mask::Fov fov{-kHalfFovRad, kHalfFovRad, kHalfFovRad, -kHalfFovRad};
    const srxr::mask::Mat4 m = srxr::mask::clipFromMesh(fov, srxr::detection::Pose{}, srxr::detection::Pose{}, 0.05f, 100.0f);
    std::memcpy(eye.clipFromMesh, m.m, sizeof(eye.clipFromMesh));
    return eye;
}

// Where a pixel of an eye's rectangle sits relative to the box's silhouette.
enum class Where { Inside, Outside, Edge };
Where where(int px, int py, const srxr::MaskEyeDraw& eye)
{
    // Pixel centre to NDC in the eye's rectangle (+y up).
    const float nx = ((px - eye.x) + 0.5f) / eye.width * 2.0f - 1.0f;
    const float ny = 1.0f - ((py - eye.y) + 0.5f) / eye.height * 2.0f;
    const float edgeX = 2.0f * 2.0f / eye.width, edgeY = 2.0f * 2.0f / eye.height;  // 2 px in NDC
    const float ax = nx < 0 ? -nx : nx, ay = ny < 0 ? -ny : ny;
    const float third = 1.0f / 3.0f;
    if (ax < third - edgeX && ay < third - edgeY) return Where::Inside;
    if (ax > third + edgeX || ay > third + edgeY) return Where::Outside;
    return Where::Edge;
}

struct Pixel {
    uint8_t c[4];
};

class MaskRendererWarp : public ::testing::Test
{
protected:
    void SetUp() override
    {
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL got{};
        const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, m_device.put(), &got,
            m_context.put());
        ASSERT_TRUE(SUCCEEDED(hr)) << "D3D11CreateDevice(WARP) failed: 0x" << std::hex << static_cast<unsigned long>(hr);
        m_renderer = srxr::makeD3D11MaskRenderer();
        ASSERT_TRUE(m_renderer != nullptr);
    }
    void TearDown() override
    {
        if (m_renderer) m_renderer->endSession();
    }

    bool start(bool forceAlphaOne, srxr::MaskRendererError& error)
    {
        srxr::MaskSessionDesc desc;
        desc.nativeDevice = m_device.get();
        desc.positions = kBoxPositions;
        desc.vertexCount = 8;
        desc.indices = kBoxIndices;
        desc.indexCount = 36;
        desc.forceAlphaOne = forceAlphaOne;
        return m_renderer->startSession(desc, error);
    }

    // A render target texture filled with the test image (all slices).
    void makeTexture(ComPtr<ID3D11Texture2D>& texture, DXGI_FORMAT format, UINT w, UINT h, UINT arraySize = 1, UINT samples = 1)
    {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = 1;
        d.ArraySize = arraySize;
        d.Format = format;
        d.SampleDesc.Count = samples;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | (samples == 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
        std::vector<D3D11_SUBRESOURCE_DATA> init(arraySize);
        m_original.assign(static_cast<size_t>(arraySize), std::vector<Pixel>(static_cast<size_t>(w) * h));
        for (UINT s = 0; s < arraySize; ++s) {
            for (UINT y = 0; y < h; ++y) {
                for (UINT x = 0; x < w; ++x) {
                    m_original[s][static_cast<size_t>(y) * w + x] = Pixel{{static_cast<uint8_t>(x * 7 + s * 50), static_cast<uint8_t>(y * 5 + 13),
                        static_cast<uint8_t>((x + y) * 3 + 101), 200}};
                }
            }
            init[s].pSysMem = m_original[s].data();
            init[s].SysMemPitch = w * 4;
        }
        const HRESULT hr = m_device->CreateTexture2D(&d, samples == 1 ? init.data() : nullptr, texture.put());
        ASSERT_TRUE(SUCCEEDED(hr)) << "CreateTexture2D failed: 0x" << std::hex << static_cast<unsigned long>(hr);
    }

    // The texture's pixels, slice by slice, through a staging copy.
    std::vector<std::vector<Pixel>> readBack(ID3D11Texture2D* texture)
    {
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        std::vector<std::vector<Pixel>> out;
        if (FAILED(m_device->CreateTexture2D(&d, nullptr, staging.put()))) return out;
        m_context->CopyResource(staging.get(), texture);
        for (UINT s = 0; s < d.ArraySize; ++s) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const UINT sub = D3D11CalcSubresource(0, s, 1);
            if (FAILED(m_context->Map(staging.get(), sub, D3D11_MAP_READ, 0, &mapped))) return {};
            std::vector<Pixel> pixels(static_cast<size_t>(d.Width) * d.Height);
            for (UINT y = 0; y < d.Height; ++y) {
                std::memcpy(&pixels[static_cast<size_t>(y) * d.Width], static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                    d.Width * 4);
            }
            m_context->Unmap(staging.get(), sub);
            out.push_back(std::move(pixels));
        }
        return out;
    }

    // Checks one slice against the original: colour never changes; alpha 0 inside the box
    // of each eye; outside the box but inside an eye's rectangle alpha 255 with
    // forceAlphaOne, else the original's; outside every eye's rectangle, unchanged.
    void checkSlice(const std::vector<Pixel>& got, uint32_t slice, UINT w, UINT h, const std::vector<srxr::MaskEyeDraw>& eyes, bool forceAlphaOne)
    {
        ASSERT_EQ(static_cast<size_t>(w) * h, got.size());
        int inside = 0, outside = 0, untouched = 0, failures = 0;
        for (UINT y = 0; y < h; ++y) {
            for (UINT x = 0; x < w; ++x) {
                const Pixel& o = m_original[slice][static_cast<size_t>(y) * w + x];
                const Pixel& g = got[static_cast<size_t>(y) * w + x];
                const bool colourSame = g.c[0] == o.c[0] && g.c[1] == o.c[1] && g.c[2] == o.c[2];
                const srxr::MaskEyeDraw* eye = nullptr;
                for (const srxr::MaskEyeDraw& e : eyes) {
                    if (e.arraySlice == slice && static_cast<int>(x) >= e.x && static_cast<int>(x) < e.x + e.width && static_cast<int>(y) >= e.y &&
                        static_cast<int>(y) < e.y + e.height) {
                        eye = &e;
                    }
                }
                int expectedAlpha = o.c[3];
                if (eye != nullptr) {
                    const Where at = where(static_cast<int>(x), static_cast<int>(y), *eye);
                    if (at == Where::Edge) {
                        if (!colourSame && failures++ < 5) ADD_FAILURE() << "colour changed at edge pixel " << x << ", " << y;
                        continue;
                    }
                    if (at == Where::Inside) {
                        expectedAlpha = 0;
                        ++inside;
                    } else {
                        expectedAlpha = forceAlphaOne ? 255 : o.c[3];
                        ++outside;
                    }
                } else {
                    ++untouched;
                }
                if ((!colourSame || g.c[3] != expectedAlpha) && failures++ < 5) {
                    ADD_FAILURE() << "slice " << slice << " pixel " << x << ", " << y << ": got rgba " << int(g.c[0]) << " " << int(g.c[1]) << " "
                                  << int(g.c[2]) << " " << int(g.c[3]) << ", expected rgb " << int(o.c[0]) << " " << int(o.c[1]) << " "
                                  << int(o.c[2]) << " alpha " << expectedAlpha;
                }
            }
        }
        EXPECT_EQ(0, failures) << "pixels checked: " << inside << " inside the box, " << outside << " outside it in an eye, " << untouched
                               << " outside every eye";
        if (!eyes.empty()) {
            bool eyeOnSlice = false;
            for (const srxr::MaskEyeDraw& e : eyes) eyeOnSlice = eyeOnSlice || e.arraySlice == slice;
            if (eyeOnSlice) {
                EXPECT_GT(inside, 0);
                EXPECT_GT(outside, 0);
            }
        }
    }

    srxr::MaskSwapchainDesc swapchainDesc(int64_t format, UINT w, UINT h, UINT arraySize = 1, UINT samples = 1)
    {
        srxr::MaskSwapchainDesc d;
        d.format = format;
        d.width = w;
        d.height = h;
        d.arraySize = arraySize;
        d.sampleCount = samples;
        d.mipCount = 1;
        return d;
    }

    // Starts the renderer, registers one texture as a one-image swapchain, draws the eyes and checks every slice.
    void drawAndCheck(DXGI_FORMAT textureFormat, int64_t swapchainFormat, bool forceAlphaOne, UINT w, UINT h, UINT arraySize,
        const std::vector<srxr::MaskEyeDraw>& eyes)
    {
        srxr::MaskRendererError error;
        ASSERT_TRUE(start(forceAlphaOne, error)) << error.text;
        ComPtr<ID3D11Texture2D> texture;
        ASSERT_NO_FATAL_FAILURE(makeTexture(texture, textureFormat, w, h, arraySize));
        void* textures[] = {texture.get()};
        ASSERT_TRUE(m_renderer->addSwapchain(1, swapchainDesc(swapchainFormat, w, h, arraySize), textures, 1, error)) << error.text;
        ASSERT_TRUE(m_renderer->draw(1, 0, eyes.data(), static_cast<uint32_t>(eyes.size()), error)) << error.text;
        const std::vector<std::vector<Pixel>> got = readBack(texture.get());
        ASSERT_EQ(arraySize, got.size());
        for (UINT s = 0; s < arraySize; ++s) {
            SCOPED_TRACE(testing::Message() << "slice " << s);
            checkSlice(got[s], s, w, h, eyes, forceAlphaOne);
        }
    }

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    std::unique_ptr<srxr::MaskRenderer> m_renderer;
    std::vector<std::vector<Pixel>> m_original;
};
}  // namespace

TEST_F(MaskRendererWarp, UT14_BoxIsAlphaZeroInsideAndUnchangedOutside)
{
    drawAndCheck(DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, false, 96, 96, 1, {eyeDraw(0, 0, 96, 96)});
}

TEST_F(MaskRendererWarp, UT14_ForceAlphaOneWritesAlphaOneOutsideTheBoxOnly)
{
    drawAndCheck(DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, true, 96, 96, 1, {eyeDraw(0, 0, 96, 96)});
}

TEST_F(MaskRendererWarp, UT14_SrgbTextureKeepsColourAndCutsAlpha)
{
    drawAndCheck(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, true, 96, 96, 1, {eyeDraw(0, 0, 96, 96)});
}

TEST_F(MaskRendererWarp, UT14_TypelessTextureDrawnThroughTheGamesSrgbFormat)
{
    // As runtimes create them: a TYPELESS texture, the game's view format sRGB.
    drawAndCheck(DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, false, 96, 96, 1, {eyeDraw(0, 0, 96, 96)});
}

TEST_F(MaskRendererWarp, UT14_BgraTextures)
{
    drawAndCheck(DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, true, 64, 48, 1, {eyeDraw(0, 0, 64, 48)});
}

TEST_F(MaskRendererWarp, UT14_DrawsOnlyInsideTheEyesRectangle)
{
    // One double-width image, the left eye only: the right half stays exactly as it was.
    drawAndCheck(DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, true, 160, 80, 1, {eyeDraw(0, 0, 80, 80)});
}

TEST_F(MaskRendererWarp, UT14_TwoEyesSideBySideInOneDraw)
{
    drawAndCheck(DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, true, 160, 80, 1, {eyeDraw(0, 0, 80, 80), eyeDraw(80, 0, 80, 80)});
}

TEST_F(MaskRendererWarp, UT14_DrawsOnlyIntoTheEyesArraySlice)
{
    // An array swapchain, the eye in slice 1: slice 0 stays exactly as it was.
    drawAndCheck(DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, true, 64, 64, 2, {eyeDraw(0, 0, 64, 64, 1)});
}

TEST_F(MaskRendererWarp, UT14_LeavesTheGamesStateAsItFoundIt)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(start(true, error)) << error.text;
    ComPtr<ID3D11Texture2D> texture, gameTarget;
    ASSERT_NO_FATAL_FAILURE(makeTexture(gameTarget, DXGI_FORMAT_R8G8B8A8_UNORM, 32, 32));
    ASSERT_NO_FATAL_FAILURE(makeTexture(texture, DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64));
    void* textures[] = {texture.get()};
    ASSERT_TRUE(m_renderer->addSwapchain(1, swapchainDesc(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64), textures, 1, error)) << error.text;

    // The game's state: its own render target, viewport, scissor and blend state.
    ComPtr<ID3D11RenderTargetView> gameRtv;
    ASSERT_TRUE(SUCCEEDED(m_device->CreateRenderTargetView(gameTarget.get(), nullptr, gameRtv.put())));
    ID3D11RenderTargetView* rtvs[] = {gameRtv.get()};
    m_context->OMSetRenderTargets(1, rtvs, nullptr);
    const D3D11_VIEWPORT viewport{1.0f, 2.0f, 30.0f, 20.0f, 0.0f, 1.0f};
    m_context->RSSetViewports(1, &viewport);
    const D3D11_RECT scissor{3, 4, 17, 19};
    m_context->RSSetScissorRects(1, &scissor);
    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D11BlendState> gameBlend;
    ASSERT_TRUE(SUCCEEDED(m_device->CreateBlendState(&blendDesc, gameBlend.put())));
    const float blendFactor[4] = {0.1f, 0.2f, 0.3f, 0.4f};
    m_context->OMSetBlendState(gameBlend.get(), blendFactor, 0x00FF00FFu);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);

    const srxr::MaskEyeDraw eye = eyeDraw(0, 0, 64, 64);
    ASSERT_TRUE(m_renderer->draw(1, 0, &eye, 1, error)) << error.text;

    ComPtr<ID3D11RenderTargetView> boundRtv;
    ComPtr<ID3D11DepthStencilView> boundDsv;
    m_context->OMGetRenderTargets(1, boundRtv.put(), boundDsv.put());
    EXPECT_EQ(gameRtv.get(), boundRtv.get());
    EXPECT_EQ(nullptr, boundDsv.get());
    UINT viewportCount = 1;
    D3D11_VIEWPORT boundViewport{};
    m_context->RSGetViewports(&viewportCount, &boundViewport);
    ASSERT_EQ(1u, viewportCount);
    EXPECT_EQ(0, std::memcmp(&viewport, &boundViewport, sizeof(viewport)));
    UINT scissorCount = 1;
    D3D11_RECT boundScissor{};
    m_context->RSGetScissorRects(&scissorCount, &boundScissor);
    ASSERT_EQ(1u, scissorCount);
    EXPECT_EQ(0, std::memcmp(&scissor, &boundScissor, sizeof(scissor)));
    ComPtr<ID3D11BlendState> boundBlend;
    float boundFactor[4] = {};
    UINT boundMask = 0;
    m_context->OMGetBlendState(boundBlend.put(), boundFactor, &boundMask);
    EXPECT_EQ(gameBlend.get(), boundBlend.get());
    EXPECT_EQ(0, std::memcmp(blendFactor, boundFactor, sizeof(blendFactor)));
    EXPECT_EQ(0x00FF00FFu, boundMask);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    m_context->IAGetPrimitiveTopology(&topology);
    EXPECT_EQ(D3D11_PRIMITIVE_TOPOLOGY_LINELIST, topology);
    m_context->OMSetRenderTargets(0, nullptr, nullptr);

    // And the mask was drawn.
    const std::vector<std::vector<Pixel>> got = readBack(texture.get());
    ASSERT_EQ(1u, got.size());
    checkSlice(got[0], 0, 64, 64, {eye}, true);
}

TEST_F(MaskRendererWarp, UT14_RefusesSwapchainsItCantMask)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(start(true, error)) << error.text;
    {
        // No alpha channel.
        ComPtr<ID3D11Texture2D> texture;
        ASSERT_NO_FATAL_FAILURE(makeTexture(texture, DXGI_FORMAT_R11G11B10_FLOAT, 16, 16));
        void* textures[] = {texture.get()};
        error = srxr::MaskRendererError{};
        EXPECT_FALSE(m_renderer->addSwapchain(1, swapchainDesc(DXGI_FORMAT_R11G11B10_FLOAT, 16, 16), textures, 1, error));
        EXPECT_NE('\0', error.text[0]);
    }
    {
        // MSAA.
        ComPtr<ID3D11Texture2D> texture;
        ASSERT_NO_FATAL_FAILURE(makeTexture(texture, DXGI_FORMAT_R8G8B8A8_UNORM, 16, 16, 1, 4));
        void* textures[] = {texture.get()};
        error = srxr::MaskRendererError{};
        EXPECT_FALSE(m_renderer->addSwapchain(2, swapchainDesc(DXGI_FORMAT_R8G8B8A8_UNORM, 16, 16, 1, 4), textures, 1, error));
        EXPECT_NE('\0', error.text[0]);
    }
    // A refused swapchain isn't registered: drawing into it fails.
    const srxr::MaskEyeDraw eye = eyeDraw(0, 0, 16, 16);
    EXPECT_FALSE(m_renderer->draw(1, 0, &eye, 1, error));
    EXPECT_FALSE(m_renderer->draw(2, 0, &eye, 1, error));
}

TEST_F(MaskRendererWarp, UT14_RefusesDrawsItCantMakeAndLeavesTheImageAlone)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(start(true, error)) << error.text;
    ComPtr<ID3D11Texture2D> texture;
    ASSERT_NO_FATAL_FAILURE(makeTexture(texture, DXGI_FORMAT_R8G8B8A8_UNORM, 32, 32));
    void* textures[] = {texture.get()};
    ASSERT_TRUE(m_renderer->addSwapchain(7, swapchainDesc(DXGI_FORMAT_R8G8B8A8_UNORM, 32, 32), textures, 1, error)) << error.text;

    const srxr::MaskEyeDraw good = eyeDraw(0, 0, 32, 32);
    struct Case {
        const char* what;
        uint64_t key;
        uint32_t image;
        srxr::MaskEyeDraw eye;
    };
    const Case cases[] = {
        {"unknown swapchain", 8, 0, good},
        {"image index out of range", 7, 1, good},
        {"array slice out of range", 7, 0, eyeDraw(0, 0, 32, 32, 1)},
        {"rectangle past the right edge", 7, 0, eyeDraw(8, 0, 32, 32)},
        {"rectangle past the bottom edge", 7, 0, eyeDraw(0, 8, 32, 32)},
        {"negative offset", 7, 0, eyeDraw(-1, 0, 16, 16)},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        error = srxr::MaskRendererError{};
        EXPECT_FALSE(m_renderer->draw(c.key, c.image, &c.eye, 1, error));
        EXPECT_NE('\0', error.text[0]);
    }
    const std::vector<std::vector<Pixel>> got = readBack(texture.get());
    ASSERT_EQ(1u, got.size());
    checkSlice(got[0], 0, 32, 32, {}, false);  // nothing drawn

    // After removeSwapchain the key is unknown.
    m_renderer->removeSwapchain(7);
    EXPECT_FALSE(m_renderer->draw(7, 0, &good, 1, error));
    m_renderer->removeSwapchain(12345);  // unknown keys are ignored
}

TEST_F(MaskRendererWarp, UT14_StartRefusesNoDeviceAndEndSessionIsSafeTwice)
{
    srxr::MaskSessionDesc desc;
    desc.positions = kBoxPositions;
    desc.vertexCount = 8;
    desc.indices = kBoxIndices;
    desc.indexCount = 36;
    srxr::MaskRendererError error;
    EXPECT_FALSE(m_renderer->startSession(desc, error));
    EXPECT_NE('\0', error.text[0]);
    m_renderer->endSession();
    m_renderer->endSession();

    // A fresh renderer starts, times its draws without blocking, and ends twice safely.
    m_renderer = srxr::makeD3D11MaskRenderer();
    ASSERT_TRUE(start(true, error)) << error.text;
    srxr::MaskTiming timing;
    m_renderer->takeTiming(timing);
    EXPECT_EQ(0u, timing.gpuSamples);
    m_renderer->endSession();
    m_renderer->endSession();
}

// --- UT-14, M4: per-vertex alpha, MIN blending, capacities and updateMesh (0574eb9) ----------------
// From MaskRenderer.h (MaskSessionDesc alphas, vertexCapacity, indexCapacity; MaskMeshData;
// updateMesh) and src/varjo/README.md (M4, Renderer): each vertex writes its own alpha
// (nullptr: 0), blended with MIN so the smallest alpha at a pixel wins in any draw order
// and a mask only ever lowers the image's alpha; with capacities the initial mesh may be
// empty and draws nothing; updateMesh replaces the mesh for the following draws (larger
// within the capacities, smaller, empty) and refuses a mesh that doesn't fit or is
// malformed (missing array, index count not a multiple of 3, alpha outside 0..1),
// keeping the previous one; startSession refuses alphas outside 0..1 and an empty mesh
// without capacities; updateMesh before startSession is refused.
//
// Meshes are boxes centred 1 m ahead of the eye on its axis, half size h: the near face is
// the silhouette, at NDC +-h / (1 - h). Nested boxes give nested squares.

namespace
{
struct BoxLayer {
    float half;   // the box's half size, metres
    float alpha;  // the alpha its vertices write
};

float ndcHalf(float half) { return half / (1.0f - half); }

// Appends a box centred at (0, 0, -1) with half size h, and its alpha per vertex.
void appendCentredBox(float h, float alpha, std::vector<float>& positions, std::vector<uint32_t>& indices, std::vector<float>& alphas)
{
    const uint32_t base = static_cast<uint32_t>(positions.size() / 3);
    for (int i = 0; i < 8; ++i) {
        positions.push_back(kBoxPositions[3 * i] / 0.25f * h);
        positions.push_back(kBoxPositions[3 * i + 1] / 0.25f * h);
        positions.push_back(-1.0f + (kBoxPositions[3 * i + 2] + 1.0f) / 0.25f * h);
        alphas.push_back(alpha);
    }
    for (uint32_t i : kBoxIndices) indices.push_back(base + i);
}

struct MeshArrays {
    std::vector<float> positions;
    std::vector<uint32_t> indices;
    std::vector<float> alphas;

    srxr::MaskMeshData data() const
    {
        srxr::MaskMeshData d;
        d.positions = positions.empty() ? nullptr : positions.data();
        d.vertexCount = static_cast<uint32_t>(positions.size() / 3);
        d.indices = indices.empty() ? nullptr : indices.data();
        d.indexCount = static_cast<uint32_t>(indices.size());
        d.alphas = alphas.empty() ? nullptr : alphas.data();
        return d;
    }
};

MeshArrays meshOf(const std::vector<BoxLayer>& boxes)
{
    MeshArrays m;
    for (const BoxLayer& b : boxes) appendCentredBox(b.half, b.alpha, m.positions, m.indices, m.alphas);
    return m;
}

class MaskRendererWarpMesh : public MaskRendererWarp
{
protected:
    bool startWith(const MeshArrays& mesh, bool forceAlphaOne, uint32_t vertexCapacity, uint32_t indexCapacity, srxr::MaskRendererError& error)
    {
        srxr::MaskSessionDesc desc;
        desc.nativeDevice = m_device.get();
        const srxr::MaskMeshData d = mesh.data();
        desc.positions = d.positions;
        desc.vertexCount = d.vertexCount;
        desc.indices = d.indices;
        desc.indexCount = d.indexCount;
        desc.alphas = d.alphas;
        desc.forceAlphaOne = forceAlphaOne;
        desc.vertexCapacity = vertexCapacity;
        desc.indexCapacity = indexCapacity;
        return m_renderer->startSession(desc, error);
    }

    // A fresh kSize x kSize test image as swapchain key, drawn with one eye over all of it, read back.
    std::vector<Pixel> drawFresh(uint64_t key)
    {
        ComPtr<ID3D11Texture2D> texture;
        makeTexture(texture, DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize);
        if (texture.get() == nullptr) return {};
        void* textures[] = {texture.get()};
        srxr::MaskRendererError error;
        EXPECT_TRUE(m_renderer->addSwapchain(key, swapchainDesc(DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize), textures, 1, error)) << error.text;
        const srxr::MaskEyeDraw eye = eyeDraw(0, 0, kSize, kSize);
        EXPECT_TRUE(m_renderer->draw(key, 0, &eye, 1, error)) << error.text;
        const std::vector<std::vector<Pixel>> got = readBack(texture.get());
        m_renderer->removeSwapchain(key);
        return got.empty() ? std::vector<Pixel>{} : got[0];
    }

    // Colour never changes. A pixel well inside one or more boxes has the smallest of their
    // alphas (as bytes, +-1), or the original alpha when that is smaller and forceAlphaOne is
    // off; well outside every box 255 (forceAlphaOne) or the original. Pixels within 2 px
    // of a box's edge are only checked for colour.
    void checkBoxes(const std::vector<Pixel>& got, const std::vector<BoxLayer>& boxes, bool forceAlphaOne)
    {
        ASSERT_EQ(static_cast<size_t>(kSize) * kSize, got.size());
        int failures = 0, checked = 0;
        const float edge = 2.0f * 2.0f / kSize;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                const Pixel& o = m_original[0][static_cast<size_t>(y) * kSize + x];
                const Pixel& g = got[static_cast<size_t>(y) * kSize + x];
                const bool colourSame = g.c[0] == o.c[0] && g.c[1] == o.c[1] && g.c[2] == o.c[2];
                if (!colourSame && failures++ < 5) ADD_FAILURE() << "colour changed at " << x << ", " << y;
                const float nx = (x + 0.5f) / kSize * 2.0f - 1.0f;
                const float ny = 1.0f - (y + 0.5f) / kSize * 2.0f;
                const float a = std::max(nx < 0 ? -nx : nx, ny < 0 ? -ny : ny);
                bool nearEdge = false;
                int expected = forceAlphaOne ? 255 : o.c[3];
                for (const BoxLayer& b : boxes) {
                    const float t = ndcHalf(b.half);
                    if (a > t - edge && a < t + edge) nearEdge = true;
                    if (a < t) expected = std::min(expected, static_cast<int>(b.alpha * 255.0f + 0.5f));
                }
                if (nearEdge) continue;
                ++checked;
                const int diff = static_cast<int>(g.c[3]) - expected;
                if ((diff > 1 || diff < -1) && failures++ < 5) {
                    ADD_FAILURE() << "pixel " << x << ", " << y << ": alpha " << int(g.c[3]) << ", expected " << expected;
                }
            }
        }
        EXPECT_EQ(0, failures) << checked << " pixels' alpha checked";
        EXPECT_GT(checked, kSize * kSize / 2);
    }

    static constexpr int kSize = 96;
};
}  // namespace

TEST_F(MaskRendererWarpMesh, UT14_EmptyInitialMeshWithCapacitiesDrawsNothingThenUpdateCutsTheBox)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(startWith(MeshArrays(), true, 64, 256, error)) << error.text;
    checkBoxes(drawFresh(1), {}, true);  // alpha 1 in the eye, no hole

    const MeshArrays box = meshOf({{0.25f, 0.0f}});
    ASSERT_TRUE(m_renderer->updateMesh(box.data(), error)) << error.text;
    checkBoxes(drawFresh(2), {{0.25f, 0.0f}}, true);
}

TEST_F(MaskRendererWarpMesh, UT14_UpdateMeshToLargerSmallerAndEmpty)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(startWith(meshOf({{0.25f, 0.0f}}), true, 64, 256, error)) << error.text;
    checkBoxes(drawFresh(1), {{0.25f, 0.0f}}, true);
    {
        SCOPED_TRACE("larger: two nested boxes, 16 vertices");
        const MeshArrays larger = meshOf({{0.4f, 0.0f}, {0.15f, 0.0f}});
        ASSERT_TRUE(m_renderer->updateMesh(larger.data(), error)) << error.text;
        checkBoxes(drawFresh(2), {{0.4f, 0.0f}, {0.15f, 0.0f}}, true);
    }
    {
        SCOPED_TRACE("smaller: one small box");
        const MeshArrays smaller = meshOf({{0.15f, 0.0f}});
        ASSERT_TRUE(m_renderer->updateMesh(smaller.data(), error)) << error.text;
        checkBoxes(drawFresh(3), {{0.15f, 0.0f}}, true);
    }
    {
        SCOPED_TRACE("empty: nothing cut");
        ASSERT_TRUE(m_renderer->updateMesh(srxr::MaskMeshData{}, error)) << error.text;
        checkBoxes(drawFresh(4), {}, true);
    }
    {
        SCOPED_TRACE("up to the capacity: 7 boxes, 56 vertices, 252 indices");
        std::vector<BoxLayer> seven;
        for (int i = 0; i < 7; ++i) seven.push_back({0.1f + 0.04f * static_cast<float>(i), 0.0f});
        const MeshArrays fits = meshOf(seven);
        ASSERT_TRUE(m_renderer->updateMesh(fits.data(), error)) << error.text;
        checkBoxes(drawFresh(5), seven, true);
    }
}

TEST_F(MaskRendererWarpMesh, UT14_RealWorldHalfWritesAlphaHalfInside)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(startWith(meshOf({{0.25f, 0.5f}}), true, 0, 0, error)) << error.text;
    checkBoxes(drawFresh(1), {{0.25f, 0.5f}}, true);
}

TEST_F(MaskRendererWarpMesh, UT14_OverlappingMasksTakeTheMinimumInAnyOrder)
{
    srxr::MaskRendererError error;
    // A soft ring (alpha 0.5) around a core (alpha 0): the core drawn last, then first.
    ASSERT_TRUE(startWith(meshOf({{0.4f, 0.5f}, {0.2f, 0.0f}}), true, 64, 256, error)) << error.text;
    checkBoxes(drawFresh(1), {{0.4f, 0.5f}, {0.2f, 0.0f}}, true);
    const MeshArrays reversed = meshOf({{0.2f, 0.0f}, {0.4f, 0.5f}});
    ASSERT_TRUE(m_renderer->updateMesh(reversed.data(), error)) << error.text;
    checkBoxes(drawFresh(2), {{0.2f, 0.0f}, {0.4f, 0.5f}}, true);
    // Three levels.
    const MeshArrays three = meshOf({{0.45f, 0.75f}, {0.3f, 0.25f}, {0.15f, 0.0f}});
    ASSERT_TRUE(m_renderer->updateMesh(three.data(), error)) << error.text;
    checkBoxes(drawFresh(3), {{0.45f, 0.75f}, {0.3f, 0.25f}, {0.15f, 0.0f}}, true);
}

TEST_F(MaskRendererWarpMesh, UT14_WithoutForceAlphaOneAMaskOnlyLowersTheGamesAlpha)
{
    // The game's alpha is 200 (0.78): a mask writing 0.9 leaves it, one writing 0.25 lowers it.
    srxr::MaskRendererError error;
    ASSERT_TRUE(startWith(meshOf({{0.4f, 0.9f}, {0.2f, 0.25f}}), false, 0, 0, error)) << error.text;
    checkBoxes(drawFresh(1), {{0.4f, 0.9f}, {0.2f, 0.25f}}, false);
}

TEST_F(MaskRendererWarpMesh, UT14_RefusedUpdatesKeepThePreviousMesh)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(startWith(meshOf({{0.25f, 0.0f}}), true, 16, 72, error)) << error.text;
    const MeshArrays threeBoxes = meshOf({{0.1f, 0.0f}, {0.2f, 0.0f}, {0.3f, 0.0f}});  // 24 vertices > 16
    const MeshArrays twoBoxes = meshOf({{0.1f, 0.0f}, {0.2f, 0.0f}});                // 16 vertices and 72 indices fit
    const MeshArrays good = meshOf({{0.15f, 0.0f}});
    struct Case {
        const char* what;
        srxr::MaskMeshData mesh;
    };
    std::vector<Case> cases;
    cases.push_back({"vertices over capacity", threeBoxes.data()});
    std::vector<uint32_t> moreIndices = twoBoxes.indices;
    moreIndices.insert(moreIndices.end(), {0, 1, 2});  // 75 > 72
    srxr::MaskMeshData tooManyIndices = twoBoxes.data();
    tooManyIndices.indices = moreIndices.data();
    tooManyIndices.indexCount = static_cast<uint32_t>(moreIndices.size());
    cases.push_back({"indices over capacity", tooManyIndices});
    srxr::MaskMeshData noAlphas = good.data();
    noAlphas.alphas = nullptr;
    cases.push_back({"missing alphas", noAlphas});
    srxr::MaskMeshData noPositions = good.data();
    noPositions.positions = nullptr;
    cases.push_back({"missing positions", noPositions});
    srxr::MaskMeshData noIndices = good.data();
    noIndices.indices = nullptr;
    cases.push_back({"missing indices", noIndices});
    srxr::MaskMeshData notTriangles = good.data();
    notTriangles.indexCount = 35;
    cases.push_back({"index count not a multiple of 3", notTriangles});
    MeshArrays above = good;
    above.alphas[3] = 1.5f;
    cases.push_back({"alpha above 1", above.data()});
    MeshArrays below = good;
    below.alphas[0] = -0.1f;
    cases.push_back({"alpha below 0", below.data()});
    MeshArrays notANumber = good;
    notANumber.alphas[7] = std::numeric_limits<float>::quiet_NaN();
    cases.push_back({"alpha NaN", notANumber.data()});
    uint64_t key = 1;
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        error = srxr::MaskRendererError{};
        EXPECT_FALSE(m_renderer->updateMesh(c.mesh, error));
        EXPECT_NE('\0', error.text[0]);
        checkBoxes(drawFresh(key++), {{0.25f, 0.0f}}, true);  // the start mesh still draws
    }
    // A good one still goes in after all that.
    ASSERT_TRUE(m_renderer->updateMesh(good.data(), error)) << error.text;
    checkBoxes(drawFresh(key++), {{0.15f, 0.0f}}, true);
}

TEST_F(MaskRendererWarpMesh, UT14_NoCapacityMeansExactlyTheInitialMesh)
{
    srxr::MaskRendererError error;
    ASSERT_TRUE(startWith(meshOf({{0.25f, 0.0f}}), true, 0, 0, error)) << error.text;
    const MeshArrays two = meshOf({{0.1f, 0.0f}, {0.2f, 0.0f}});
    EXPECT_FALSE(m_renderer->updateMesh(two.data(), error));
    EXPECT_NE('\0', error.text[0]);
    const MeshArrays same = meshOf({{0.15f, 0.0f}});
    EXPECT_TRUE(m_renderer->updateMesh(same.data(), error)) << error.text;
    checkBoxes(drawFresh(1), {{0.15f, 0.0f}}, true);
}

TEST_F(MaskRendererWarpMesh, UT14_StartRefusesBadAlphasAndUpdateBeforeStart)
{
    srxr::MaskRendererError error;
    const MeshArrays good = meshOf({{0.25f, 0.0f}});
    EXPECT_FALSE(m_renderer->updateMesh(good.data(), error)) << "updateMesh before startSession";
    EXPECT_NE('\0', error.text[0]);

    MeshArrays bad = meshOf({{0.25f, 0.0f}});
    bad.alphas[2] = 2.0f;
    error = srxr::MaskRendererError{};
    EXPECT_FALSE(startWith(bad, true, 0, 0, error));
    EXPECT_NE('\0', error.text[0]);
    m_renderer->endSession();

    // Empty without capacities is refused (MaskSessionDesc: empty only when capacities are given).
    m_renderer = srxr::makeD3D11MaskRenderer();
    error = srxr::MaskRendererError{};
    EXPECT_FALSE(startWith(MeshArrays(), true, 0, 0, error));
    EXPECT_NE('\0', error.text[0]);
    m_renderer->endSession();

    // alphas nullptr: every vertex writes 0 (the M3 hole).
    m_renderer = srxr::makeD3D11MaskRenderer();
    MeshArrays noAlphas = meshOf({{0.25f, 0.0f}});
    noAlphas.alphas.clear();
    ASSERT_TRUE(startWith(noAlphas, true, 0, 0, error)) << error.text;
    checkBoxes(drawFresh(1), {{0.25f, 0.0f}}, true);
}
