#pragma once

#include <map>
#include <unordered_map>
#include "IRenderer.hpp"

//#define SHOW_WINDOW 1
#ifdef SHOW_WINDOW
#include "Window.h"
#endif

constexpr int c_frameCount = 2;
constexpr int c_maxCubeCount = 10;
constexpr int c_maxMarkerCount = 10;

struct Mesh {
    ComPtr<ID3D12Resource> vertexBuffer;
    UINT vertexStride;
    UINT vertexCount;
    ComPtr<ID3D12Resource> indexBuffer;
    int indexCount;
    void bind(ID3D12GraphicsCommandList* commandList) const;
    void draw(ID3D12GraphicsCommandList* context) const;
};

template <typename T>
struct Constants {
    ComPtr<ID3D12Resource> constantBuffer;
    UINT lastUsedIndex{0};

    void updateConstants(int index, const T& dataToUpdate);
    D3D12_GPU_VIRTUAL_ADDRESS getGPUVirtualAddress(int index);
    static UINT getConstantsSizeForBuffer();
};

struct ConstantBufferStruct {
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4X4 view;
    DirectX::XMFLOAT4X4 projection;
    float alpha;
    float padding[3];
};
static_assert((sizeof(ConstantBufferStruct) % 16) == 0, "Constant Buffer size must be 16-byte aligned");

class D3D12Renderer : public IRenderer
{
public:
    D3D12Renderer(XrInstance instance, XrSystemId systemId, bool noSrgb);
    ~D3D12Renderer();

    void beginFrame() override;
    void endFrame() override;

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

private:
    struct PerFrameResources {
        ComPtr<ID3D12CommandAllocator> commandAllocator;
        uint64_t fenceValue{};
        Constants<ConstantBufferStruct> cubeConstants;
        Constants<ConstantBufferStruct> markerConstants;
    };

    struct Marker {
        uint64_t markerId;
        XrPosef pose;
        XrExtent2Df size;
    };

    static void enumerateSwapchainImages(XrSwapchain handle, std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D12KHR>>& swapchainImagesMap);

    void clear(D3D12_CPU_DESCRIPTOR_HANDLE colorRTV, D3D12_CPU_DESCRIPTOR_HANDLE depthView) const;
    D3D12_CPU_DESCRIPTOR_HANDLE getDSV(ID3D12Resource* texture);
    D3D12_CPU_DESCRIPTOR_HANDLE getRTV(ID3D12Resource* texture);
    void completeFrameRender();
    PerFrameResources& getCurrentFrameResource();

    void renderCubes(const std::vector<Cube>& cubes, const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix,
        const DirectX::XMMATRIX& projectionMatrix);
    void renderMarkers(const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix);

    ID3D12Resource* getColorResource(XrSwapchain handle, uint32_t index);
    ID3D12Resource* getDepthResource(XrSwapchain handle, uint32_t index);
    ID3D12Resource* getDepthResourceLocal(XrSwapchain handle, uint32_t index);

    std::vector<Marker> m_markers;

    ComPtr<ID3DBlob> m_vertexShader;
    ComPtr<ID3DBlob> m_pixelShader;

    std::array<PerFrameResources, c_frameCount> m_perFrameResources;
    ComPtr<ID3D12Device> m_device;
    ComPtr<ID3D12RootSignature> m_rootSignature;
    ComPtr<ID3D12CommandQueue> m_queue;
    ComPtr<ID3D12GraphicsCommandList> m_commandList;
    ComPtr<ID3D12PipelineState> m_pipelineState;
    ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    ComPtr<ID3D12DescriptorHeap> m_dsvHeap;

    ComPtr<ID3D12Fence> m_frameFence;
    HANDLE m_fenceEvent{};

    std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D12KHR>> m_colorSwapchainImagesMap;
    std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D12KHR>> m_depthSwapchainImagesMap;
    std::unordered_map<XrSwapchain, std::vector<ComPtr<ID3D12Resource>>> m_depthLocalMap;

    std::map<ID3D12Resource*, D3D12_CPU_DESCRIPTOR_HANDLE> m_textureToDSV;
    std::map<ID3D12Resource*, D3D12_CPU_DESCRIPTOR_HANDLE> m_textureToRTV;
    XrGraphicsBindingD3D12KHR m_graphicsBindings{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
    std::unique_ptr<Mesh> m_cubeMesh;
    std::unique_ptr<Mesh> m_markerMesh;

    int64_t m_frameNumber{0};

#ifdef SHOW_WINDOW
    ComPtr<IDXGISwapChain3> m_swapChain;
    std::unique_ptr<Window> m_window;
#endif
    DXGI_FORMAT m_format;
};
