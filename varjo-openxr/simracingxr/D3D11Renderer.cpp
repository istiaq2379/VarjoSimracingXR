
#include "D3D11Renderer.hpp"

#include "Cube.hpp"
#include "D3DShared.hpp"

namespace
{
void createBuf(ID3D11Device* device, const void* bufdata, int datasize, UINT bindFlags, ID3D11Buffer** buf)
{
    const CD3D11_BUFFER_DESC vDesc(datasize, bindFlags);
    D3D11_SUBRESOURCE_DATA subresourceData{};
    subresourceData.pSysMem = bufdata;
    subresourceData.SysMemPitch = 0;
    subresourceData.SysMemSlicePitch = 0;
    HCHECK(device->CreateBuffer(&vDesc, &subresourceData, buf));
}
}  // namespace

struct CubeMesh {
    ComPtr<ID3D11Buffer> vertexBuffer;
    UINT vertexStride;
    ComPtr<ID3D11Buffer> indexBuffer;
    int indexCount;

    static std::unique_ptr<CubeMesh> create(ID3D11Device* device)
    {
        std::unique_ptr<CubeMesh> cubeMesh(new CubeMesh);

        createBuf(device, cubeVertices, sizeof(cubeVertices), D3D11_BIND_VERTEX_BUFFER, &cubeMesh->vertexBuffer);
        cubeMesh->vertexStride = cubeVertexStride;
        cubeMesh->indexCount = cubeIndicesCount;
        createBuf(device, cubeIndices, sizeof(cubeIndices), D3D11_BIND_INDEX_BUFFER, &cubeMesh->indexBuffer);
        return cubeMesh;
    }

    void bind(ID3D11DeviceContext* context) const
    {
        const UINT offset = 0;
        ID3D11Buffer* bufs[]{vertexBuffer.Get()};
        context->IASetVertexBuffers(0, 1, bufs, &vertexStride, &offset);
        context->IASetIndexBuffer(indexBuffer.Get(), DXGI_FORMAT_R16_UINT, 0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }

    void unbind(ID3D11DeviceContext* context) const
    {
        context->IASetVertexBuffers(0, 0, nullptr, nullptr, nullptr);
        context->IASetIndexBuffer(nullptr, DXGI_FORMAT_R16_UINT, 0);
    }

    void draw(ID3D11DeviceContext* context) const { context->DrawIndexed(indexCount, 0, 0); }
};

D3D11Renderer::D3D11Renderer(XrInstance instance, XrSystemId systemId, bool markersEnabled, bool noSrgb)
    : m_markersEnabled(markersEnabled)
{
    m_format = noSrgb ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    PFN_xrGetD3D11GraphicsRequirementsKHR pfnGetD3D11GraphicsRequirementsKHR = nullptr;
    XRCHECK(xrGetInstanceProcAddr(instance, "xrGetD3D11GraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&pfnGetD3D11GraphicsRequirementsKHR)));

    ComPtr<IDXGIFactory2> factory = nullptr;
    const HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));

    XrGraphicsRequirementsD3D11KHR graphicsRequirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    XRCHECK(pfnGetD3D11GraphicsRequirementsKHR(instance, systemId, &graphicsRequirements));
    const ComPtr<IDXGIAdapter> adapter = getAdapter(factory.Get(), graphicsRequirements.adapterLuid);

#ifdef _DEBUG
    const UINT deviceFlags = D3D11_CREATE_DEVICE_DEBUG;
#else
    const UINT deviceFlags = 0;
#endif

    const auto type = adapter == nullptr ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_UNKNOWN;
    HCHECK(D3D11CreateDevice(adapter.Get(), type, nullptr, deviceFlags, nullptr, 0, D3D11_SDK_VERSION, &m_device, nullptr, &m_dc));

    m_cubeMesh = CubeMesh::create(m_device.Get());

    initShaders();
    initConstants();
    createRasterizerState();
    createDepthStencilStates();
    m_markerRenderer.init(m_device.Get(), m_dc.Get());
    m_rigRenderer.init(m_device.Get(), m_dc.Get(), RigConfig::makeDefault());

    m_graphicsBindings.device = GetD3DDevice();

#ifdef SHOW_WINDOW
    m_window = std::make_unique<Window>(2048, 1152);
    createWindowSwapChain(factory.Get(), m_window->getHandle(), m_window->getWidth(), m_window->getHeight());
#endif
}

void D3D11Renderer::insertColorSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) { enumerateSwapchainImages(handle, m_colorSwapchainImagesMap); }

void D3D11Renderer::insertDepthSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) { enumerateSwapchainImages(handle, m_depthSwapchainImagesMap); }

void D3D11Renderer::enumerateSwapchainImages(XrSwapchain handle, std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D11KHR>>& swapchainImagesMap)
{
    uint32_t imageCount;
    XRCHECK(xrEnumerateSwapchainImages(handle, 0, &imageCount, nullptr));

    std::vector<XrSwapchainImageD3D11KHR> swapchainImages(imageCount);
    for (uint32_t i = 0; i < imageCount; i++) {
        swapchainImages[i] = XrSwapchainImageD3D11KHR{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR};
    }
    XRCHECK(xrEnumerateSwapchainImages(handle, imageCount, &imageCount, reinterpret_cast<XrSwapchainImageBaseHeader*>(swapchainImages.data())));

    D3D11_TEXTURE2D_DESC desc{};
    swapchainImages[0].texture->GetDesc(&desc);

    swapchainImagesMap.insert(std::make_pair(handle, swapchainImages));
}

void D3D11Renderer::render(const std::vector<Cube>& cubes, XrSwapchain colorHandle, XrSwapchain depthHandle, uint32_t colorIndex, uint32_t depthIndex,
    const XrCompositionLayerProjectionView& view)
{
    ID3D11Texture2D* texture = m_colorSwapchainImagesMap[colorHandle][colorIndex].texture;
    const ComPtr<ID3D11RenderTargetView> renderTarget = getRenderTarget(texture);
    const ComPtr<ID3D11DepthStencilView> depthView = getDepthMap(colorHandle, depthHandle, colorIndex, depthIndex);

    clear(renderTarget.Get(), depthView.Get());

    ID3D11RenderTargetView* tgts[]{renderTarget.Get()};
    m_dc->OMSetRenderTargets(1, tgts, depthView.Get());
    m_dc->RSSetState(m_rasterizerState.Get());
    m_dc->OMSetDepthStencilState(m_depthStencilState.Get(), 0);

    {
        D3D11_VIEWPORT d3dviewport{};
        d3dviewport.TopLeftX = static_cast<float>(view.subImage.imageRect.offset.x);
        d3dviewport.TopLeftY = static_cast<float>(view.subImage.imageRect.offset.y);
        d3dviewport.Width = static_cast<float>(view.subImage.imageRect.extent.width);
        d3dviewport.Height = static_cast<float>(view.subImage.imageRect.extent.height);
        d3dviewport.MinDepth = 0;
        d3dviewport.MaxDepth = 1;
        m_dc->RSSetViewports(1, &d3dviewport);
    }

    const DirectX::XMMATRIX viewMatrix = DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, poseToXmMatrix(view.pose)));
    XMStoreFloat4x4(&m_constants.data.view, viewMatrix);
    Matrix4x4f projectionMatrix{};
    createProjectionFov(&projectionMatrix, view.fov, nearZ, farZ);
    const DirectX::XMMATRIX projection = DirectX::XMMatrixTranspose(LoadXrMatrix(projectionMatrix));

    renderCubes(cubes, view, viewMatrix, projection);
    if (m_markersEnabled) {
        m_markerRenderer.render(view, viewMatrix, projection);
    }
    m_rigRenderer.render(m_rigState, viewMatrix, projection);

    ID3D11RenderTargetView* nullTgts[] = {nullptr};
    m_dc->OMSetRenderTargets(1, nullTgts, nullptr);
}

void D3D11Renderer::copyForWindow(XrSwapchain handle, int index)
{
#ifdef SHOW_WINDOW
    const float color[]{0.0f, 0.0f, 0.0f, 0.0f};
    m_dc->ClearRenderTargetView(m_swapChainRenderTargetView.Get(), color);
    ComPtr<ID3D11Texture2D> backTexture;
    m_swapChainRenderTargetView->GetResource(reinterpret_cast<ID3D11Resource**>(backTexture.GetAddressOf()));
    D3D11_TEXTURE2D_DESC backBufferDesc;
    backTexture->GetDesc(&backBufferDesc);

    ID3D11Texture2D* textureToCopy = m_colorSwapchainImagesMap[handle][index].texture;
    D3D11_TEXTURE2D_DESC desc;
    textureToCopy->GetDesc(&desc);

    D3D11_BOX srcBox{0, 0, 0, static_cast<UINT>((std::min)(backBufferDesc.Width, desc.Width)), static_cast<UINT>((std::min)(backBufferDesc.Height, desc.Height)), 1};
    m_dc->CopySubresourceRegion(backTexture.Get(), 0, 0, 0, 0, textureToCopy, 0, &srcBox);
#endif
}

bool D3D11Renderer::showWindow()
{
#ifdef SHOW_WINDOW
    return m_window->runEventLoop(m_swapChain.Get());
#endif
    return true;
}

void D3D11Renderer::addMarker(uint64_t markerId, const XrPosef& pose, const XrExtent2Df& markerSize) { m_markerRenderer.addMarker(markerId, pose, markerSize); }

void D3D11Renderer::removeMarker(uint64_t markerId) { m_markerRenderer.removeMarker(markerId); }

void D3D11Renderer::updateMarkerPose(uint64_t markerId, const XrPosef& pose) { m_markerRenderer.updateMarkerPose(markerId, pose); }

void D3D11Renderer::setRigConfig(const RigConfig& config) { m_rigRenderer.setConfig(config); }

void D3D11Renderer::initConstants()
{
    CD3D11_BUFFER_DESC cbDesc(sizeof m_constants.data, D3D11_BIND_CONSTANT_BUFFER);
    HCHECK(m_device->CreateBuffer(&cbDesc, nullptr, m_constants.constantBuffer.GetAddressOf()));
}

void D3D11Renderer::initShaders()
{
    const ComPtr<ID3DBlob> compiledVertexShader = compileShader(
        "cbuffer ConstantBuffer : register(b0) {"
        "  matrix world;"
        "  matrix view;"
        "  matrix projection;"
        "  float alpha;"
        "  float3 padding;"
        "};"
        "struct VsInput {"
        "  float3 pos : POSITION;"
        "  float4 color : COLOR;"
        "};"
        "struct VsOutput {"
        "  float4 position : SV_POSITION;"
        "  float4 color : COLOR;"
        "};"
        "VsOutput main(VsInput input) {"
        "  VsOutput output;"
        "  float4 pos = float4(input.pos, 1.0f);"
        "  pos = mul(pos, world);"
        "  pos = mul(pos, view);"
        "  pos = mul(pos, projection);"
        "  output.position = pos;"
        "  output.color = float4(input.color.rgb * alpha, alpha);"
        "  return output;"
        "}",
        "vs_4_0");

    const ComPtr<ID3DBlob> compiledPixelShader = compileShader(
        "struct PsInput {"
        "  float4 position : SV_POSITION;"
        "  float4 color : COLOR;"
        "};"
        "float4 main(PsInput input) : SV_TARGET {"
        "  return input.color;"
        "}",
        "ps_4_0");

    HCHECK(m_device->CreateVertexShader(
        compiledVertexShader->GetBufferPointer(), compiledVertexShader->GetBufferSize(), nullptr, m_shaders.vertexShader.GetAddressOf()));
    HCHECK(m_device->CreatePixelShader(compiledPixelShader->GetBufferPointer(), compiledPixelShader->GetBufferSize(), nullptr, &m_shaders.pixelShader));

    D3D11_INPUT_ELEMENT_DESC iaDesc[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    HCHECK(m_device->CreateInputLayout(
        iaDesc, _countof(iaDesc), compiledVertexShader->GetBufferPointer(), compiledVertexShader->GetBufferSize(), &m_shaders.inputLayout));
}

ComPtr<ID3DBlob> D3D11Renderer::compileShader(const char* src, const char* target)
{
    ComPtr<ID3DBlob> compiledShader = nullptr;
    ComPtr<ID3DBlob> compilerMsgs = nullptr;
    const HRESULT hr =
        D3DCompile(src, strlen(src) + 1, "context_vs", nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &compiledShader, &compilerMsgs);
    if (compilerMsgs != nullptr)
        printf("compiler errors: '%.*s'\n", static_cast<int>(compilerMsgs->GetBufferSize()), reinterpret_cast<char*>(compilerMsgs->GetBufferPointer()));
    HCHECK(hr);
    return compiledShader;
}

void D3D11Renderer::clear(ID3D11RenderTargetView* colorRTV, ID3D11DepthStencilView* depthView) const
{
    const float color[]{m_rigState.virtualEnvironment ? m_rigState.environmentColor.x : 0.0f,
        m_rigState.virtualEnvironment ? m_rigState.environmentColor.y : 0.0f,
        m_rigState.virtualEnvironment ? m_rigState.environmentColor.z : 0.0f,
        m_rigState.virtualEnvironment ? 1.0f : 0.0f};
    m_dc->ClearRenderTargetView(colorRTV, color);
    if (depthView) m_dc->ClearDepthStencilView(depthView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
}

ComPtr<ID3D11DepthStencilView> D3D11Renderer::getDepthMap(XrSwapchain colorSwapchain, XrSwapchain depthSwapchain, uint32_t colorIndex, uint32_t depthIndex)
{
    const XrSwapchain swapchainKey = depthSwapchain == XR_NULL_HANDLE ? colorSwapchain : depthSwapchain;
    const uint32_t swapchainIndex = depthSwapchain == XR_NULL_HANDLE ? colorIndex : depthIndex;
    const std::pair<XrSwapchain, uint32_t> key = std::make_pair(swapchainKey, swapchainIndex);
    const auto iter = m_depthMap.find(key);
    if (iter != m_depthMap.end()) {
        return iter->second;
    }

    ComPtr<ID3D11Texture2D> depthTexture{};

    if (depthSwapchain != XR_NULL_HANDLE) {
        depthTexture = m_depthSwapchainImagesMap[depthSwapchain][depthIndex].texture;
    } else {
        D3D11_TEXTURE2D_DESC desc{};
        m_colorSwapchainImagesMap[colorSwapchain][colorIndex].texture->GetDesc(&desc);
        CD3D11_TEXTURE2D_DESC depthStencilDesc(
            DXGI_FORMAT_D24_UNORM_S8_UINT, static_cast<UINT>(desc.Width), static_cast<UINT>(desc.Height), 1, 1, D3D11_BIND_DEPTH_STENCIL);

        m_device->CreateTexture2D(&depthStencilDesc, nullptr, &depthTexture);
    }

    D3D11_TEXTURE2D_DESC desc{};
    depthTexture->GetDesc(&desc);
    CD3D11_DEPTH_STENCIL_VIEW_DESC depthStencilViewDesc(D3D11_DSV_DIMENSION_TEXTURE2D, DXGI_FORMAT_D24_UNORM_S8_UINT);
    ComPtr<ID3D11DepthStencilView> depthStencilView{};
    m_device->CreateDepthStencilView(depthTexture.Get(), &depthStencilViewDesc, &depthStencilView);
    m_depthMap.insert(std::make_pair(key, depthStencilView));
    return depthStencilView;
}

ComPtr<ID3D11RenderTargetView> D3D11Renderer::getRenderTarget(ID3D11Texture2D* texture) const
{
    ComPtr<ID3D11RenderTargetView> renderTarget;
    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = m_format;
    rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    rtvDesc.Texture2D.MipSlice = 0;
    HCHECK(m_device->CreateRenderTargetView(texture, &rtvDesc, renderTarget.GetAddressOf()));
    return renderTarget;
}

void D3D11Renderer::createDepthStencilStates()
{
    D3D11_DEPTH_STENCIL_DESC depthStencilDesc{};
    depthStencilDesc.StencilEnable = false;

    depthStencilDesc.DepthEnable = true;
    depthStencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthStencilDesc.DepthFunc = D3D11_COMPARISON_LESS;

    HCHECK(m_device->CreateDepthStencilState(&depthStencilDesc, &m_depthStencilState));
}

void D3D11Renderer::createRasterizerState()
{
    D3D11_RASTERIZER_DESC rasterizerDesc{};
    rasterizerDesc.FillMode = D3D11_FILL_SOLID;
    rasterizerDesc.CullMode = D3D11_CULL_BACK;
    rasterizerDesc.FrontCounterClockwise = false;
    rasterizerDesc.DepthBias = 0;
    rasterizerDesc.DepthBiasClamp = 0;
    rasterizerDesc.SlopeScaledDepthBias = 1.0f;
    rasterizerDesc.DepthClipEnable = true;
    rasterizerDesc.ScissorEnable = false;
    rasterizerDesc.MultisampleEnable = false;
    rasterizerDesc.AntialiasedLineEnable = false;

    HCHECK(m_device->CreateRasterizerState(&rasterizerDesc, &m_rasterizerState));
}

void D3D11Renderer::renderCubes(const std::vector<Cube>& cubes, const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix,
    const DirectX::XMMATRIX& projectionMatrix)
{
    m_cubeMesh->bind(m_dc.Get());

    m_dc->IASetInputLayout(m_shaders.inputLayout.Get());
    m_dc->VSSetShader(m_shaders.vertexShader.Get(), nullptr, 0);
    m_dc->PSSetShader(m_shaders.pixelShader.Get(), nullptr, 0);
    m_dc->VSSetConstantBuffers(0, 1, m_constants.constantBuffer.GetAddressOf());

    for (const Cube& cube : cubes) {
        if (cube.isPoseNdc) {
            XMStoreFloat4x4(&m_constants.data.view, DirectX::XMMatrixIdentity());
            XMStoreFloat4x4(&m_constants.data.projection, DirectX::XMMatrixIdentity());
        } else {
            XMStoreFloat4x4(&m_constants.data.view, viewMatrix);
            XMStoreFloat4x4(&m_constants.data.projection, projectionMatrix);
        }
        XMStoreFloat4x4(&m_constants.data.world, DirectX::XMMatrixTranspose(ToXmMatrix(cube.pose, cube.scale)));
        m_constants.data.alpha = cube.alpha;
        m_dc->UpdateSubresource(m_constants.constantBuffer.Get(), 0, nullptr, &m_constants.data, 0, 0);

        m_cubeMesh->draw(m_dc.Get());
    }

    m_cubeMesh->unbind(m_dc.Get());
}

#ifdef SHOW_WINDOW
void D3D11Renderer::createWindowSwapChain(IDXGIFactory2* dxgiFactory, HWND handle, UINT width, UINT height)
{
    DXGI_SWAP_CHAIN_DESC1 swapChainDesc;
    swapChainDesc.BufferCount = 2;
    swapChainDesc.Width = width;
    swapChainDesc.Height = height;
    swapChainDesc.Format = m_format;
    swapChainDesc.Stereo = false;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.SampleDesc.Quality = 0;
    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDesc.Scaling = DXGI_SCALING_NONE;
    swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapChainDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    swapChainDesc.Flags = 0;

    dxgiFactory->CreateSwapChainForHwnd(m_device.Get(), handle, &swapChainDesc, nullptr, nullptr, m_swapChain.GetAddressOf());

    ID3D11Texture2D* backBuffer;
    HCHECK(m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer)));
    HCHECK(m_device->CreateRenderTargetView(backBuffer, nullptr, m_swapChainRenderTargetView.GetAddressOf()));
    backBuffer->Release();
}
#endif