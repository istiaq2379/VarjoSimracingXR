
#include "D3D12Renderer.hpp"
#include "D3DShared.hpp"

#include "Cube.hpp"
#include "Marker.hpp"

namespace
{
ComPtr<IDXGIFactory2> getFactory()
{
    ComPtr<IDXGIFactory2> factory = nullptr;

    UINT dxgiFactoryFlags = 0;
#if _DEBUG
    ComPtr<ID3D12Debug> debugController;
    D3D12GetDebugInterface(IID_PPV_ARGS(&debugController));
    debugController->EnableDebugLayer();
    dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
#endif
    const HRESULT hr = CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) {
        return factory;
    }
    return nullptr;
}

ComPtr<IDXGISwapChain3> createSwapChain(IDXGIFactory2* factory, ID3D12CommandQueue* commandQueue, HWND handle, UINT width, UINT height, DXGI_FORMAT format)
{
    DXGI_SWAP_CHAIN_DESC1 swapChainDesc;
    swapChainDesc.BufferCount = 2;
    swapChainDesc.Width = width;
    swapChainDesc.Height = height;
    swapChainDesc.Format = format;
    swapChainDesc.Stereo = false;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.SampleDesc.Quality = 0;
    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDesc.Scaling = DXGI_SCALING_NONE;
    swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapChainDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    swapChainDesc.Flags = 0;

    ComPtr<IDXGISwapChain1> swapchain;
    HCHECK(factory->CreateSwapChainForHwnd(commandQueue, handle, &swapChainDesc, nullptr, nullptr, &swapchain));

    ComPtr<IDXGISwapChain3> toReturnSwapChain;
    swapchain.As(&toReturnSwapChain);
    return toReturnSwapChain;
}

ComPtr<ID3D12Resource> createBufferResource(ID3D12Device* device, int bufferSize)
{
    D3D12_RESOURCE_DESC bufferDesc;
    bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufferDesc.Alignment = 0;
    bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    bufferDesc.Width = bufferSize;
    bufferDesc.Height = 1;
    bufferDesc.DepthOrArraySize = 1;
    bufferDesc.MipLevels = 1;
    bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
    bufferDesc.SampleDesc.Count = 1;
    bufferDesc.SampleDesc.Quality = 0;
    bufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

    D3D12_HEAP_PROPERTIES heapProperties;
    heapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
    heapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heapProperties.CreationNodeMask = 1;
    heapProperties.VisibleNodeMask = 1;

    ComPtr<ID3D12Resource> bufferResource;
    device->CreateCommittedResource(
        &heapProperties, D3D12_HEAP_FLAGS::D3D12_HEAP_FLAG_NONE, &bufferDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&bufferResource));

    return bufferResource;
}

ComPtr<ID3D12Resource> createBufferResource(ID3D12Device* device, const void* bufdata, int datasize)
{
    ComPtr<ID3D12Resource> bufferResource = createBufferResource(device, datasize);
    void* dataBegin;
    D3D12_RANGE readRange{0, 0};
    bufferResource->Map(0, &readRange, &dataBegin);
    memcpy(dataBegin, bufdata, datasize);
    bufferResource->Unmap(0, nullptr);

    return bufferResource;
}

ComPtr<ID3D12DescriptorHeap> createDescriptorHeap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT size)
{
    ComPtr<ID3D12DescriptorHeap> descriptorHeap;
    D3D12_DESCRIPTOR_HEAP_DESC dscDescriptorHeapDesc{};
    dscDescriptorHeapDesc.NumDescriptors = size;
    dscDescriptorHeapDesc.Type = type;
    dscDescriptorHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    device->CreateDescriptorHeap(&dscDescriptorHeapDesc, IID_PPV_ARGS(&descriptorHeap));
    return descriptorHeap;
}

ComPtr<ID3D12RootSignature> createRootSignature(ID3D12Device* device)
{
    D3D12_FEATURE_DATA_ROOT_SIGNATURE featureData{};
    featureData.HighestVersion = D3D_ROOT_SIGNATURE_VERSION_1_1;
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_ROOT_SIGNATURE, &featureData, sizeof(featureData)))) {
        featureData.HighestVersion = D3D_ROOT_SIGNATURE_VERSION_1_0;
    }

    // Allow input layout and deny unnecessary access to certain pipeline stages.
    const D3D12_ROOT_SIGNATURE_FLAGS rootSignatureFlags =
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
        D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS |
        D3D12_ROOT_SIGNATURE_FLAG_DENY_PIXEL_SHADER_ROOT_ACCESS;

    D3D12_ROOT_PARAMETER1 rootParameters;
    rootParameters.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    rootParameters.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rootParameters.Descriptor.RegisterSpace = 0;
    rootParameters.Descriptor.ShaderRegister = 0;
    rootParameters.Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_VOLATILE;

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC rootSignatureDescription;
    rootSignatureDescription.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    rootSignatureDescription.Desc_1_1.Flags = rootSignatureFlags;
    rootSignatureDescription.Desc_1_1.pParameters = &rootParameters;
    rootSignatureDescription.Desc_1_1.NumParameters = 1;
    rootSignatureDescription.Desc_1_1.pStaticSamplers = nullptr;
    rootSignatureDescription.Desc_1_1.NumStaticSamplers = 0;

    ComPtr<ID3DBlob> rootSignatureBlob;
    ComPtr<ID3DBlob> errorBlob;
    const HRESULT hr = D3D12SerializeVersionedRootSignature(&rootSignatureDescription, &rootSignatureBlob, &errorBlob);
    if (FAILED(hr)) {
        printf("D3DX12SerializeVersionedRootSignature failed: %x\nError:%s", hr, static_cast<const char*>(errorBlob->GetBufferPointer()));
    }

    ComPtr<ID3D12RootSignature> rootSignature;
    HCHECK(device->CreateRootSignature(0, rootSignatureBlob->GetBufferPointer(), rootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&rootSignature)));
    return rootSignature;
}

ComPtr<ID3D12PipelineState> createPipelineState(
    ID3D12Device* device, ID3D12RootSignature* rootSignature, ID3DBlob* vertexShader, ID3DBlob* pixelShader, DXGI_FORMAT colorFormat)
{
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipelineStateDesc{};
    std::vector<D3D12_INPUT_ELEMENT_DESC> iaDesc{
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    pipelineStateDesc.InputLayout.NumElements = static_cast<UINT>(iaDesc.size());
    pipelineStateDesc.InputLayout.pInputElementDescs = iaDesc.data();
    pipelineStateDesc.pRootSignature = rootSignature;
    pipelineStateDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;

    pipelineStateDesc.VS = D3D12_SHADER_BYTECODE{vertexShader->GetBufferPointer(), vertexShader->GetBufferSize()};
    pipelineStateDesc.PS = D3D12_SHADER_BYTECODE{pixelShader->GetBufferPointer(), pixelShader->GetBufferSize()};

    pipelineStateDesc.DepthStencilState.StencilEnable = false;
    pipelineStateDesc.DepthStencilState.DepthEnable = true;
    pipelineStateDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pipelineStateDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    pipelineStateDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipelineStateDesc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pipelineStateDesc.RasterizerState.FrontCounterClockwise = false;
    pipelineStateDesc.RasterizerState.DepthBias = 0;
    pipelineStateDesc.RasterizerState.DepthBiasClamp = 0;
    pipelineStateDesc.RasterizerState.SlopeScaledDepthBias = 1.0f;
    pipelineStateDesc.RasterizerState.DepthClipEnable = true;
    pipelineStateDesc.RasterizerState.MultisampleEnable = false;
    pipelineStateDesc.RasterizerState.AntialiasedLineEnable = false;

    pipelineStateDesc.BlendState.AlphaToCoverageEnable = FALSE;
    pipelineStateDesc.BlendState.IndependentBlendEnable = FALSE;
    for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        pipelineStateDesc.BlendState.RenderTarget[i] = {
            FALSE,
            FALSE,
            D3D12_BLEND_ONE,
            D3D12_BLEND_ZERO,
            D3D12_BLEND_OP_ADD,
            D3D12_BLEND_ONE,
            D3D12_BLEND_ZERO,
            D3D12_BLEND_OP_ADD,
            D3D12_LOGIC_OP_NOOP,
            D3D12_COLOR_WRITE_ENABLE_ALL,
        };
    };
    pipelineStateDesc.NumRenderTargets = 1;
    pipelineStateDesc.RTVFormats[0] = colorFormat;
    pipelineStateDesc.SampleMask = UINT_MAX;
    pipelineStateDesc.SampleDesc.Count = 1;
    pipelineStateDesc.SampleDesc.Quality = 0;
    pipelineStateDesc.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;

    ComPtr<ID3D12PipelineState> pipelineState;
    HCHECK(device->CreateGraphicsPipelineState(&pipelineStateDesc, IID_PPV_ARGS(&pipelineState)));
    return pipelineState;
}

ComPtr<ID3D12CommandQueue> createCommandQueue(ID3D12Device* device)
{
    D3D12_COMMAND_QUEUE_DESC commandQueueDesc{};
    commandQueueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    commandQueueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> commandQueue;
    device->CreateCommandQueue(&commandQueueDesc, IID_PPV_ARGS(&commandQueue));
    return commandQueue;
}

ComPtr<ID3D12GraphicsCommandList> createCommandList(ID3D12Device* device, ID3D12CommandAllocator* commandAllocator, ID3D12PipelineState* pipelineState)
{
    ComPtr<ID3D12GraphicsCommandList> commandList;
    device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, commandAllocator, pipelineState, IID_PPV_ARGS(&commandList));
    commandList->Close();
    return commandList;
}

void transitionResource(ID3D12GraphicsCommandList* commandList, ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.StateBefore = from;
    barrier.Transition.StateAfter = to;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    commandList->ResourceBarrier(1, &barrier);
}

std::unique_ptr<Mesh> createCubeMesh(ID3D12Device* device)
{
    std::unique_ptr<Mesh> cubeMesh(new Mesh);
    cubeMesh->vertexBuffer = createBufferResource(device, cubeVertices, sizeof(cubeVertices));
    cubeMesh->vertexCount = cubeVertexCount;
    cubeMesh->vertexStride = cubeVertexStride;
    cubeMesh->indexCount = sizeof(cubeIndices) / sizeof(unsigned short);
    cubeMesh->indexBuffer = createBufferResource(device, cubeIndices, sizeof(cubeIndices));
    return cubeMesh;
}

std::unique_ptr<Mesh> createMarkerMesh(ID3D12Device* device)
{
    std::unique_ptr<Mesh> markerMesh(new Mesh);
    markerMesh->vertexBuffer = createBufferResource(device, markerVertices, sizeof(markerVertices));
    markerMesh->vertexCount = markerVertexCount;
    markerMesh->vertexStride = markerVertexStride;
    markerMesh->indexCount = sizeof(markerIndices) / sizeof(unsigned short);
    markerMesh->indexBuffer = createBufferResource(device, markerIndices, sizeof(markerIndices));
    return markerMesh;
}

Constants<ConstantBufferStruct> createConstants(ID3D12Device* device, UINT maxElements)
{
    Constants<ConstantBufferStruct> toReturn;
    toReturn.constantBuffer = createBufferResource(device, Constants<ConstantBufferStruct>::getConstantsSizeForBuffer() * maxElements);
    return toReturn;
}
}  // namespace

template <typename T>
void Constants<T>::updateConstants(int index, const T& dataToUpdate)
{
    void* mappedMemory;
    D3D12_RANGE readRange{0, 0};
    constantBuffer->Map(0, &readRange, &mappedMemory);
    memcpy(static_cast<char*>(mappedMemory) + index * getConstantsSizeForBuffer(), &dataToUpdate, sizeof(dataToUpdate));
    constantBuffer->Unmap(0, nullptr);
}

template <typename T>
D3D12_GPU_VIRTUAL_ADDRESS Constants<T>::getGPUVirtualAddress(int index)
{
    D3D12_GPU_VIRTUAL_ADDRESS baseAddress = constantBuffer->GetGPUVirtualAddress();
    UINT64 offset = getConstantsSizeForBuffer();
    return constantBuffer->GetGPUVirtualAddress() + offset * index;
}

template <typename T>
UINT Constants<T>::getConstantsSizeForBuffer()
{
    return (sizeof(T) + 255) & ~255;
}

void Mesh::bind(ID3D12GraphicsCommandList* commandList) const
{
    const UINT offset = 0;
    D3D12_VERTEX_BUFFER_VIEW vertexBufferView;
    vertexBufferView.BufferLocation = vertexBuffer->GetGPUVirtualAddress();
    vertexBufferView.SizeInBytes = vertexCount * vertexStride;
    vertexBufferView.StrideInBytes = vertexStride;
    commandList->IASetVertexBuffers(0, 1, &vertexBufferView);

    D3D12_INDEX_BUFFER_VIEW indexBufferView;
    indexBufferView.BufferLocation = indexBuffer->GetGPUVirtualAddress();
    indexBufferView.Format = DXGI_FORMAT_R16_UINT;
    indexBufferView.SizeInBytes = indexCount * 2;

    commandList->IASetIndexBuffer(&indexBufferView);
    commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

void Mesh::draw(ID3D12GraphicsCommandList* context) const { context->DrawIndexedInstanced(indexCount, 1, 0, 0, 0); }

D3D12Renderer::D3D12Renderer(XrInstance instance, XrSystemId systemId, bool noSrgb)
{
    m_format = noSrgb ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

    PFN_xrGetD3D12GraphicsRequirementsKHR pfnGetD3D12GraphicsRequirementsKHR = nullptr;
    XRCHECK(xrGetInstanceProcAddr(instance, "xrGetD3D12GraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&pfnGetD3D12GraphicsRequirementsKHR)));

    XrGraphicsRequirementsD3D12KHR graphicsRequirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
    XRCHECK(pfnGetD3D12GraphicsRequirementsKHR(instance, systemId, &graphicsRequirements));

    const ComPtr<IDXGIFactory2> factory = getFactory();
    const ComPtr<IDXGIAdapter> adapter = getAdapter(factory, graphicsRequirements.adapterLuid);

    HCHECK(D3D12CreateDevice(adapter.Get(), graphicsRequirements.minFeatureLevel, IID_PPV_ARGS(&m_device)));

    for (int i = 0; i < m_perFrameResources.size(); i++) {
        m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_perFrameResources[i].commandAllocator));
        m_perFrameResources[i].cubeConstants = createConstants(m_device.Get(), c_maxCubeCount);
        m_perFrameResources[i].markerConstants = createConstants(m_device.Get(), c_maxMarkerCount);
    }

    m_queue = createCommandQueue(m_device.Get());
    m_cubeMesh = createCubeMesh(m_device.Get());
    m_markerMesh = createMarkerMesh(m_device.Get());

    m_dsvHeap = createDescriptorHeap(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 12);
    m_rtvHeap = createDescriptorHeap(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 12);

    m_vertexShader = compileVertexShader();
    m_pixelShader = compilePixelShader();
    m_rootSignature = createRootSignature(m_device.Get());
    m_pipelineState = createPipelineState(m_device.Get(), m_rootSignature.Get(), m_vertexShader.Get(), m_pixelShader.Get(), m_format);
    m_commandList = createCommandList(m_device.Get(), m_perFrameResources[0].commandAllocator.Get(), m_pipelineState.Get());

    HCHECK(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_frameFence)));
    m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (m_fenceEvent == nullptr) {
        HCHECK(HRESULT_FROM_WIN32(GetLastError()));
    }

    m_graphicsBindings.device = m_device.Get();
    m_graphicsBindings.queue = m_queue.Get();
#ifdef SHOW_WINDOW
    m_window = std::make_unique<Window>(2048, 1152);
    m_swapChain = createSwapChain(factory.Get(), m_queue.Get(), m_window->getHandle(), m_window->getWidth(), m_window->getHeight(), m_format);
#endif
}

D3D12Renderer::~D3D12Renderer()
{
    if (m_fenceEvent != nullptr) {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
}

void D3D12Renderer::insertColorSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) { enumerateSwapchainImages(handle, m_colorSwapchainImagesMap); }

void D3D12Renderer::insertDepthSwapchain(XrSwapchain handle, uint32_t width, uint32_t height) { enumerateSwapchainImages(handle, m_depthSwapchainImagesMap); }

void D3D12Renderer::enumerateSwapchainImages(XrSwapchain handle, std::unordered_map<XrSwapchain, std::vector<XrSwapchainImageD3D12KHR>>& swapchainImagesMap)
{
    uint32_t imageCount;
    XRCHECK(xrEnumerateSwapchainImages(handle, 0, &imageCount, nullptr));

    std::vector<XrSwapchainImageD3D12KHR> swapchainImages(imageCount);
    for (uint32_t i = 0; i < imageCount; i++) {
        swapchainImages[i] = XrSwapchainImageD3D12KHR{XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR};
    }
    XRCHECK(xrEnumerateSwapchainImages(handle, imageCount, &imageCount, reinterpret_cast<XrSwapchainImageBaseHeader*>(swapchainImages.data())));

    swapchainImagesMap.insert(std::make_pair(handle, swapchainImages));
}

void D3D12Renderer::completeFrameRender()
{
    PerFrameResources& currentFrameResources = getCurrentFrameResource();
    m_frameNumber++;
    HCHECK(m_queue->Signal(m_frameFence.Get(), m_frameNumber));
    currentFrameResources.fenceValue = m_frameNumber;
}

ID3D12Resource* D3D12Renderer::getColorResource(XrSwapchain handle, uint32_t index) { return m_colorSwapchainImagesMap[handle][index].texture; }

ID3D12Resource* D3D12Renderer::getDepthResource(XrSwapchain handle, uint32_t index) { return m_depthSwapchainImagesMap[handle][index].texture; }

ID3D12Resource* D3D12Renderer::getDepthResourceLocal(XrSwapchain handle, uint32_t index)
{
    if (m_depthLocalMap.count(handle) > 0 && m_depthLocalMap[handle].size() > index && m_depthLocalMap[handle][index]) {
        return m_depthLocalMap[handle][index].Get();
    } else {
        ComPtr<ID3D12Resource> depthTexture{};
        D3D12_RESOURCE_DESC depthStencilDesc = m_colorSwapchainImagesMap[handle][index].texture->GetDesc();
        depthStencilDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthStencilDesc.DepthOrArraySize = 1;
        depthStencilDesc.MipLevels = 1;
        depthStencilDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_HEAP_PROPERTIES heapProperties;
        heapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        heapProperties.CreationNodeMask = 0;
        heapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
        heapProperties.VisibleNodeMask = 0;

        D3D12_CLEAR_VALUE clearValue;
        clearValue.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        clearValue.DepthStencil.Depth = 1;
        clearValue.DepthStencil.Stencil = 0;
        m_device->CreateCommittedResource(&heapProperties, D3D12_HEAP_FLAG_NONE, &depthStencilDesc, D3D12_RESOURCE_STATES::D3D12_RESOURCE_STATE_COMMON,
            &clearValue, IID_PPV_ARGS(&depthTexture));
        std::vector<ComPtr<ID3D12Resource>>& localSwapChainDepthTextures = m_depthLocalMap[handle];
        if (localSwapChainDepthTextures.size() <= index) {
            localSwapChainDepthTextures.resize(index + 1);
        }
        localSwapChainDepthTextures[index] = depthTexture;
        return depthTexture.Get();
    }
}

void D3D12Renderer::beginFrame()
{
    if (m_frameFence->GetCompletedValue() < getCurrentFrameResource().fenceValue) {
        HCHECK(m_frameFence->SetEventOnCompletion(getCurrentFrameResource().fenceValue, m_fenceEvent));
        WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    }
    getCurrentFrameResource().commandAllocator->Reset();
    m_commandList->Reset(getCurrentFrameResource().commandAllocator.Get(), nullptr);
    getCurrentFrameResource().cubeConstants.lastUsedIndex = 0;
    getCurrentFrameResource().markerConstants.lastUsedIndex = 0;
}
void D3D12Renderer::endFrame()
{
    m_commandList->Close();
    ID3D12CommandList* commandLists[] = {m_commandList.Get()};
    m_queue->ExecuteCommandLists(1, commandLists);
    completeFrameRender();
}


void D3D12Renderer::render(const std::vector<Cube>& cubes, XrSwapchain colorHandle, XrSwapchain depthHandle, uint32_t colorIndex, uint32_t depthIndex,
    const XrCompositionLayerProjectionView& view)
{
    ID3D12Resource* texture = getColorResource(colorHandle, colorIndex);
    D3D12_CPU_DESCRIPTOR_HANDLE renderTargetView = getRTV(texture);

    ID3D12Resource* depthTexture = depthHandle == XR_NULL_HANDLE ? getDepthResourceLocal(colorHandle, colorIndex) : getDepthResource(depthHandle, depthIndex);
    D3D12_CPU_DESCRIPTOR_HANDLE depthView = getDSV(depthTexture);

    transitionResource(m_commandList.Get(), texture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
    transitionResource(m_commandList.Get(), depthTexture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_DEPTH_WRITE);

    clear(renderTargetView, depthView);
    m_commandList->OMSetRenderTargets(1, &renderTargetView, FALSE, &depthView);
    m_commandList->SetPipelineState(m_pipelineState.Get());

    D3D12_VIEWPORT d3dviewport{};
    d3dviewport.TopLeftX = static_cast<float>(view.subImage.imageRect.offset.x);
    d3dviewport.TopLeftY = static_cast<float>(view.subImage.imageRect.offset.y);
    d3dviewport.Width = static_cast<float>(view.subImage.imageRect.extent.width);
    d3dviewport.Height = static_cast<float>(view.subImage.imageRect.extent.height);
    d3dviewport.MinDepth = 0;
    d3dviewport.MaxDepth = 1;
    m_commandList->RSSetViewports(1, &d3dviewport);

    D3D12_RECT scissorRect{};
    scissorRect.top = view.subImage.imageRect.offset.y;
    scissorRect.bottom = view.subImage.imageRect.offset.y + view.subImage.imageRect.extent.height;
    scissorRect.left = view.subImage.imageRect.offset.x;
    scissorRect.right = view.subImage.imageRect.offset.x + view.subImage.imageRect.extent.width;
    m_commandList->RSSetScissorRects(1, &scissorRect);

    const DirectX::XMMATRIX viewMatrix = DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, poseToXmMatrix(view.pose)));
    Matrix4x4f projectionMatrix{};
    createProjectionFov(&projectionMatrix, view.fov, nearZ, farZ);
    const DirectX::XMMATRIX projection = DirectX::XMMatrixTranspose(LoadXrMatrix(projectionMatrix));

    renderCubes(cubes, view, viewMatrix, projection);
    renderMarkers(view, viewMatrix, projection);

    transitionResource(m_commandList.Get(), texture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
    transitionResource(m_commandList.Get(), depthTexture, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COMMON);
}

void D3D12Renderer::copyForWindow(XrSwapchain handle, int index)
{
#ifdef SHOW_WINDOW

    ID3D12Resource* textureToCopy = GetColorResource(handle, index);
    D3D12_RESOURCE_DESC desc = textureToCopy->GetDesc();

    ComPtr<ID3D12Resource> backBuffer;
    m_swapChain->GetBuffer(m_swapChain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&backBuffer));
    D3D12_RESOURCE_DESC backBufferDesc = backBuffer->GetDesc();

    D3D12_TEXTURE_COPY_LOCATION src;
    src.pResource = textureToCopy;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dst;
    dst.pResource = backBuffer.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;

    D3D12_BOX srcBox{0, 0, 0, static_cast<UINT>(min(backBufferDesc.Width, desc.Width)), static_cast<UINT>(min(backBufferDesc.Height, desc.Height)), 1};

    TransitionResource(m_commandList.Get(), backBuffer.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    m_commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, &srcBox);
    TransitionResource(m_commandList.Get(), backBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
#endif
}

bool D3D12Renderer::showWindow()
{
#ifdef SHOW_WINDOW
    return m_window->runEventLoop(m_swapChain.Get());
#endif
    return true;
}

void D3D12Renderer::addMarker(uint64_t markerId, const XrPosef& pose, const XrExtent2Df& markerSize)
{
    m_markers.emplace_back(Marker{markerId, pose, markerSize});
}

void D3D12Renderer::removeMarker(uint64_t markerId)
{
    m_markers.erase(std::remove_if(m_markers.begin(), m_markers.end(), [markerId](const Marker& m) { return m.markerId == markerId; }), m_markers.end());
}

void D3D12Renderer::updateMarkerPose(uint64_t markerId, const XrPosef& pose)
{
    for (Marker& marker : m_markers) {
        if (marker.markerId == markerId) {
            marker.pose = pose;
        }
    }
}

void D3D12Renderer::clear(D3D12_CPU_DESCRIPTOR_HANDLE colorRTV, D3D12_CPU_DESCRIPTOR_HANDLE depthView) const
{
    static const float color[]{0.0f, 0.0f, 0.0f, 0.0f};
    m_commandList->ClearRenderTargetView(colorRTV, color, 0, nullptr);
    if (depthView.ptr) m_commandList->ClearDepthStencilView(depthView, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, nullptr);
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Renderer::getDSV(ID3D12Resource* texture)
{
    const auto iter = m_textureToDSV.find(texture);
    if (iter != m_textureToDSV.end()) {
        return iter->second;
    }

    D3D12_DEPTH_STENCIL_VIEW_DESC depthStencilViewDesc{};
    depthStencilViewDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthStencilViewDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    depthStencilViewDesc.Texture2D.MipSlice = 0;

    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
    dsvHandle.ptr += m_textureToDSV.size() * m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    m_device->CreateDepthStencilView(texture, &depthStencilViewDesc, dsvHandle);
    m_textureToDSV.insert(std::make_pair(texture, dsvHandle));
    return dsvHandle;
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Renderer::getRTV(ID3D12Resource* texture)
{
    const auto iter = m_textureToRTV.find(texture);
    if (iter != m_textureToRTV.end()) {
        return iter->second;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvHandle.ptr += m_textureToRTV.size() * m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = m_format;
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    rtvDesc.Texture2D.MipSlice = 0;
    m_device->CreateRenderTargetView(texture, &rtvDesc, rtvHandle);
    m_textureToRTV.insert(std::make_pair(texture, rtvHandle));
    return rtvHandle;
}

void D3D12Renderer::renderMarkers(const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix)
{
    m_commandList->SetPipelineState(m_pipelineState.Get());

    Constants<ConstantBufferStruct>& constants = getCurrentFrameResource().markerConstants;
    ConstantBufferStruct constantsData{};
    XMStoreFloat4x4(&constantsData.view, viewMatrix);
    XMStoreFloat4x4(&constantsData.projection, projectionMatrix);
    m_markerMesh->bind(m_commandList.Get());

    m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    for (const Marker& marker : m_markers) {
        XMStoreFloat4x4(&constantsData.world, DirectX::XMMatrixTranspose(DirectX::XMMatrixMultiply(
                                                  DirectX::XMMatrixScaling(marker.size.width / 2, 0.01f, marker.size.height / 2), ToXmMatrix(marker.pose, 1))));
        constantsData.alpha = 0.5;
        constants.updateConstants(constants.lastUsedIndex, constantsData);
        m_commandList->SetGraphicsRootConstantBufferView(0, constants.getGPUVirtualAddress(constants.lastUsedIndex));
        m_markerMesh->draw(m_commandList.Get());
        constants.lastUsedIndex++;
    }
}


void D3D12Renderer::renderCubes(const std::vector<Cube>& cubes, const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix,
    const DirectX::XMMATRIX& projectionMatrix)
{
    m_commandList->SetPipelineState(m_pipelineState.Get());

    Constants<ConstantBufferStruct>& constants = getCurrentFrameResource().cubeConstants;
    ConstantBufferStruct constantsData{};
    m_cubeMesh->bind(m_commandList.Get());

    m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    for (const Cube& cube : cubes) {
        if (cube.isPoseNdc) {
            XMStoreFloat4x4(&constantsData.view, DirectX::XMMatrixIdentity());
            XMStoreFloat4x4(&constantsData.projection, DirectX::XMMatrixIdentity());
        } else {
            XMStoreFloat4x4(&constantsData.view, viewMatrix);
            XMStoreFloat4x4(&constantsData.projection, projectionMatrix);
        }
        XMStoreFloat4x4(&constantsData.world, DirectX::XMMatrixTranspose(ToXmMatrix(cube.pose, cube.scale)));
        constantsData.alpha = cube.alpha;
        constants.updateConstants(constants.lastUsedIndex, constantsData);
        m_commandList->SetGraphicsRootConstantBufferView(0, constants.getGPUVirtualAddress(constants.lastUsedIndex));
        m_cubeMesh->draw(m_commandList.Get());
        constants.lastUsedIndex++;
    }
}

D3D12Renderer::PerFrameResources& D3D12Renderer::getCurrentFrameResource()
{
    int index = static_cast<int>(m_frameNumber % static_cast<int64_t>(c_frameCount));
    return m_perFrameResources[index];
}
