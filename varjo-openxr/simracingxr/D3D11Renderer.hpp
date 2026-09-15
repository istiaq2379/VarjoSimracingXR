#pragma once

#include <map>
#include <unordered_map>
#include "IRenderer.hpp"
#include "D3D11MarkerScene.hpp"
#include "D3D11RigScene.hpp"

//#define SHOW_WINDOW 1
#ifdef SHOW_WINDOW
#include "Window.h"
#endif

struct CubeMesh;

class D3D11Renderer : public IRenderer
{
public:
    D3D11Renderer(XrInstance instance, XrSystemId systemId, bool markersEnabled, bool noSrgb);

    int64_t getColorTextureFormat() override { return m_format; }
    int64_t getDepthMapTextureFormat() override { return DXGI_FORMAT_D24_UNORM_S8_UINT; }
    void insertColorSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) override;
    void insertDepthSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) override;
    void render(const std::vector<Cube>& cubes, XrSwapchain colorHandle, XrSwapchain depthHandle, uint32_t colorIndex, uint32_t depthIndex,
        const XrCompositionLayerProjectionView& view) override;
    void* getGraphicsBindings() override { return &m_graphicsBindings; }
    void copyForWindow(XrSwapchain handle, int index) override;
    bool showWindow() override;

    void addMarker(uint64_t markerId, const XrPosef& pose, const XrExtent2Df& markerSize) override;
    void removeMarker(uint64_t markerId) override;
    void updateMarkerPose(uint64_t markerId, const XrPosef& pose) override;

    void setRigConfig(const RigConfig& config) override;
    void updateRigState(const RigState& state) override { m_rigState = state; }

private:
    void initConstants();
    void initShaders();
    static void enumerateSwapchainImages(XrSwapchain handle, std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D11KHR>>& swapchainImagesMap);

    static ComPtr<ID3DBlob> compileShader(const char* src, const char* target);
    void clear(ID3D11RenderTargetView* colorRTV, ID3D11DepthStencilView* depthView) const;
    ComPtr<ID3D11DepthStencilView> getDepthMap(XrSwapchain colorSwapchain, XrSwapchain depthSwapchain, uint32_t colorIndex, uint32_t depthIndex);
    ComPtr<ID3D11RenderTargetView> getRenderTarget(ID3D11Texture2D* texture) const;
    ID3D11Device* GetD3DDevice() const { return m_device.Get(); }
    void createDepthStencilStates();
    void createRasterizerState();

    void renderCubes(const std::vector<Cube>& cubes, const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix,
        const DirectX::XMMATRIX& projectionMatrix);

    struct Constants {
        struct ConstantBufferStruct {
            DirectX::XMFLOAT4X4 world;
            DirectX::XMFLOAT4X4 view;
            DirectX::XMFLOAT4X4 projection;
            float alpha;
            float padding[3];
        } data;
        static_assert((sizeof(ConstantBufferStruct) % 16) == 0, "Constant Buffer size must be 16-byte aligned");
        ComPtr<ID3D11Buffer> constantBuffer;
    } m_constants;

    struct Shaders {
        ComPtr<ID3D11VertexShader> vertexShader;
        ComPtr<ID3D11InputLayout> inputLayout;
        ComPtr<ID3D11PixelShader> pixelShader;
    } m_shaders;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_dc;
    std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D11KHR>> m_colorSwapchainImagesMap;
    std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D11KHR>> m_depthSwapchainImagesMap;
    std::map<std::pair<XrSwapchain, uint32_t>, ComPtr<ID3D11DepthStencilView>> m_depthMap;
    XrGraphicsBindingD3D11KHR m_graphicsBindings{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    ComPtr<ID3D11DepthStencilState> m_depthStencilState;
    ComPtr<ID3D11RasterizerState> m_rasterizerState;
    D3D11MarkerScene m_markerRenderer;
    D3D11RigScene m_rigRenderer;
    RigState m_rigState;
    bool m_markersEnabled{false};
    std::unique_ptr<CubeMesh> m_cubeMesh;
#ifdef SHOW_WINDOW
    void createWindowSwapChain(IDXGIFactory2* dxgiFactory, HWND handle, UINT width, UINT height);

    ComPtr<IDXGISwapChain1> m_swapChain;
    ComPtr<ID3D11RenderTargetView> m_swapChainRenderTargetView;
    std::unique_ptr<Window> m_window;
#endif
    DXGI_FORMAT m_format;
};
