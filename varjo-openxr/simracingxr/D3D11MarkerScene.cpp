
#include "D3D11MarkerScene.hpp"
#include "number_atlas_base64.hpp"
#include <wincodec.h>

#define HCHECK(value) HCheck(#value, __LINE__, value)

namespace
{
const float c_markerYScaling = 0.01f;

void HCheck(const char* what, int line, HRESULT hr)
{
    if (FAILED(hr)) {
        printf("%s failed with code %ld at line %d\n", what, hr, line);
        abort();
    }
}

DirectX::XMMATRIX XM_CALLCONV poseToXmMatrix(const XrPosef& pose)
{
    return XMMatrixAffineTransformation(DirectX::g_XMOne, DirectX::g_XMZero, XMLoadFloat4(reinterpret_cast<const DirectX::XMFLOAT4*>(&pose.orientation)),
        XMLoadFloat3(reinterpret_cast<const DirectX::XMFLOAT3*>(&pose.position)));
}

uint8_t base64ToBinary(uint8_t c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    } else if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    } else if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    } else if (c == '+') {
        return 62;
    } else if (c == '/') {
        return 63;
    }
    return 0;
}

std::array<char, 3> decodeBase64Group(const char group[4])
{
    uint8_t c0 = base64ToBinary(group[0]);
    uint8_t c1 = base64ToBinary(group[1]);
    uint8_t c2 = base64ToBinary(group[2]);
    uint8_t c3 = base64ToBinary(group[3]);

    union {
        uint32_t val;
        std::array<char, 3> arr;
    } value;
    value.val = c0 << 18 | c1 << 12 | c2 << 6 | c3;
    std::swap(value.arr[0], value.arr[2]);
    return value.arr;
}

namespace MarkerAxis
{
struct VsConstants {
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4X4 view;
    DirectX::XMFLOAT4X4 projection;
};
static_assert((sizeof(VsConstants) % 16) == 0, "Constant Buffer size must be 16-byte aligned");
struct PsConstants {
    int _padding[4];
};
static_assert(sizeof(PsConstants) % 16 == 0, "Invalid constant buffer size.");

const D3D11_INPUT_ELEMENT_DESC iaDesc[]{
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
};

constexpr char* vsSource = R"src(

cbuffer ConstantBuffer : register(b0) {
    matrix world;
    matrix view;
    matrix projection;
};

struct VsInput {
    float3 position : POSITION;
    float3 color : COLOR;
    float3 normal : TEXCOORD;
};

struct VsOutput {
    float4 position : SV_POSITION;
    float3 color : COLOR;
};

VsOutput main(VsInput input) {
    VsOutput output;
    output.position = float4(input.position, 1.0f);
    output.position = mul(output.position, world);
    output.position = mul(output.position, view);
    output.position = mul(output.position, projection);

    float4 normal = float4(input.normal, 0.0f);
    normal = mul(normal, world);
    normal = mul(normal, view);
    normal = mul(normal, projection);

    output.position.xy += normalize(float2(normal.x, normal.y)) * 0.001;

    output.color = input.color;
    return output;
}
)src";

// Pixel shader source
constexpr char* psSource = R"src(

Texture2D numberAtlas: register(t0);
SamplerState samplerState: register(s0);

cbuffer ConstantBuffer : register(b0) {
    float4 _padding;
};

struct PsInput {
    float4 position : SV_POSITION;
    float3 color : COLOR;
};

float4 main(PsInput input) : SV_TARGET {
    return float4(input.color.rgb, 1.0);
}
)src";
}  // namespace MarkerAxis

namespace MarkerPlane
{
struct VsConstants {
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4X4 view;
    DirectX::XMFLOAT4X4 projection;
};
static_assert((sizeof(VsConstants) % 16) == 0, "Constant Buffer size must be 16-byte aligned");
struct PsConstants {
    int markerId = 0;
    int _padding[3];
};
static_assert(sizeof(PsConstants) % 16 == 0, "Invalid constant buffer size.");

D3D11_INPUT_ELEMENT_DESC iaDesc[]{
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
};

// Vertex shader source
constexpr char* vsSource = R"src(

cbuffer ConstantBuffer : register(b0) {
    matrix world;
    matrix view;
    matrix projection;
};

struct VsInput {
    float3 position : POSITION;
    float2 txcoord : TEXCOORD;
};

struct VsOutput {
    float4 position : SV_POSITION;
    float2 txcoord : TEXCOORD;
};

VsOutput main(VsInput input) {
    VsOutput output;
    float4 pos = float4(input.position, 1.0f);
    pos = mul(pos, world);
    pos = mul(pos, view);
    pos = mul(pos, projection);
    output.position = pos;
    output.txcoord = input.txcoord;
    return output;
}
)src";

// Pixel shader source
constexpr char* psSource = R"src(

Texture2D numberAtlas: register(t0);
SamplerState samplerState: register(s0);

cbuffer ConstantBuffer : register(b0) {
    int markerId;
    int3 _padding;
};

struct PsInput {
    float4 position : SV_POSITION;
    float2 texCoord : TEXCOORD0;
};

float map(float val, float min0, float max0, float min1, float max1) {
    float t = (val - min0) / (max0 - min0);
    return t * (max1 - min1) + min1;
}

void drawLetter(int letter, float2 texCoord, float2 min, float2 max, inout float4 color) {
    float letterSize = 0.1;

    texCoord.x = map(texCoord.x, min.x, max.x, 0.0, 1.0);
    texCoord.y = map(texCoord.y, min.y, max.y, 0.0, 1.0);

    if (texCoord.x < 0.01 || texCoord.x > 0.99 ||
        texCoord.y < 0.01 || texCoord.y > 0.99) {
        return;
    }

    texCoord.x *= letterSize;
    texCoord.x += letterSize * float(letter);

    color *= numberAtlas.Sample(samplerState, texCoord);
}

float4 main(PsInput input) : SV_TARGET {
    float4 color = float4(1.0, 1.0, 1.0, 1.0);

    uint id = markerId;
    uint thousands = id / 1000;
    id -= thousands * 1000;

    uint hundreds = id / 100;
    id -= hundreds * 100;

    uint tens = id / 10;
    id -= tens * 10;

    drawLetter(thousands, input.texCoord, float2(0.0, 0.5), float2(0.25, 0.75), color);
    drawLetter(hundreds, input.texCoord, float2(0.25,0.5), float2(0.5, 0.75), color);
    drawLetter(tens, input.texCoord, float2(0.5, 0.5), float2(0.75, 0.75), color);
    drawLetter(id, input.texCoord, float2(0.75, 0.5), float2(1.0, 0.75), color);

    return float4(color.rgb, 1.0);
}
)src";
}  // namespace MarkerPlane

}  // namespace

void D3D11MarkerScene::createBuf(void* bufdata, int datasize, UINT bindFlags, ID3D11Buffer** buf) const
{
    CD3D11_BUFFER_DESC vDesc(datasize, bindFlags);
    D3D11_SUBRESOURCE_DATA subresourceData{};
    subresourceData.pSysMem = bufdata;
    subresourceData.SysMemPitch = 0;
    subresourceData.SysMemSlicePitch = 0;
    HCHECK(m_device->CreateBuffer(&vDesc, &subresourceData, buf));
}

std::shared_ptr<D3D11MarkerScene::Texture> D3D11MarkerScene::loadTextureFromMemory(
    ID3D11Device* device, ID3D11DeviceContext* context, const uint8_t* memory, size_t size)
{
    std::shared_ptr<D3D11MarkerScene::Texture> texture;
    bool coInitialized{true};
    const HRESULT hres = CoInitialize(nullptr);
    if (hres == RPC_E_CHANGED_MODE) {
        // Some OpenXR Layers call initialize with MULTITHREADED flag, IWICImagingFactory related functionality
        // here doesnt care is it single threaded initialization or not.
        coInitialized = false;
    } else {
        HCHECK(hres);
    }
    {
        texture = std::make_shared<D3D11MarkerScene::Texture>();
        ComPtr<IWICImagingFactory> imagingFactory;
        HCHECK(CoCreateInstance(
            CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, reinterpret_cast<void**>(imagingFactory.GetAddressOf())));

        ComPtr<IWICStream> stream;
        HCHECK(imagingFactory->CreateStream(stream.GetAddressOf()));

        HCHECK(stream->InitializeFromMemory(const_cast<uint8_t*>(memory), static_cast<DWORD>(size)));

        ComPtr<IWICBitmapDecoder> decoder;
        HCHECK(imagingFactory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()));

        ComPtr<IWICBitmapFrameDecode> frameDecode;
        HCHECK(decoder->GetFrame(0, frameDecode.GetAddressOf()));

        UINT width, height;
        HCHECK(frameDecode->GetSize(&width, &height));

        texture->width = width;
        texture->height = height;

        WICPixelFormatGUID pixelFormat;
        HCHECK(frameDecode->GetPixelFormat(&pixelFormat));

        ComPtr<IWICComponentInfo> componentInfo;
        HCHECK(imagingFactory->CreateComponentInfo(pixelFormat, componentInfo.GetAddressOf()));

        ComPtr<IWICPixelFormatInfo> pixelFormatInfo;
        HCHECK(componentInfo->QueryInterface(pixelFormatInfo.GetAddressOf()));

        UINT channelCount;
        pixelFormatInfo->GetChannelCount(&channelCount);

        std::vector<uint8_t> pixelData(width * height * channelCount);
        HCHECK(frameDecode->CopyPixels(nullptr, width * channelCount, static_cast<UINT>(pixelData.size()), pixelData.data()));

        if (channelCount == 3) {
            std::vector<uint8_t> data(width * height * 4);

            size_t index = 0;
            for (size_t i = 0; i < pixelData.size(); i += 3) {
                data[index++] = pixelData[i + 2];
                data[index++] = pixelData[i + 1];
                data[index++] = pixelData[i + 0];
                data[index++] = 255;
            }

            std::swap(pixelData, data);
        }

        CD3D11_TEXTURE2D_DESC textureDesc{
            DXGI_FORMAT_R8G8B8A8_TYPELESS,
            width,
            height,
            1,
            1,
        };

        D3D11_SUBRESOURCE_DATA initialData{};
        initialData.pSysMem = pixelData.data();
        initialData.SysMemPitch = width * 4;
        HCHECK(device->CreateTexture2D(&textureDesc, &initialData, &texture->texture));

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MostDetailedMip = 0;
        srvDesc.Texture2D.MipLevels = 1;
        HCHECK(device->CreateShaderResourceView(texture->texture.Get(), &srvDesc, texture->srv.GetAddressOf()));

        // Mipmaps
        context->GenerateMips(texture->srv.Get());

        // Sampler state
        D3D11_SAMPLER_DESC samplerDescr = {};
        samplerDescr.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDescr.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
        samplerDescr.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
        samplerDescr.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        samplerDescr.MipLODBias = 0;
        samplerDescr.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDescr.MinLOD = 0;
        samplerDescr.MaxLOD = D3D11_FLOAT32_MAX;
        samplerDescr.MaxAnisotropy = 1;
        samplerDescr.BorderColor[0] = 0;
        samplerDescr.BorderColor[1] = 0;
        samplerDescr.BorderColor[2] = 0;
        samplerDescr.BorderColor[3] = 0;
        HCHECK(device->CreateSamplerState(&samplerDescr, texture->sampler.GetAddressOf()));
    }
    if (coInitialized) {
        // Dont uninitialize if some OpenXR layer had initialized instead of us
        CoUninitialize();
    }
    return texture;
}

std::shared_ptr<D3D11MarkerScene::Texture> D3D11MarkerScene::loadTextureFromBase64(ID3D11Device* device, ID3D11DeviceContext* context, const char* base64)
{
    size_t stringLength = strlen(base64);

    std::vector<uint8_t> data((stringLength / 4) * 3);

    size_t index = 0;
    for (size_t i = 0; i < stringLength; i += 4) {
        const auto arr = decodeBase64Group(&base64[i]);
        data[index++] = arr[0];
        data[index++] = arr[1];
        data[index++] = arr[2];
    }

    return loadTextureFromMemory(device, context, data.data(), data.size());
}

ComPtr<ID3DBlob> compileShader(const char* src, const char* target)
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

void D3D11MarkerScene::initMarkerShaders()
{
    ComPtr<ID3DBlob> compiledVertexShader = compileShader(MarkerPlane::vsSource, "vs_4_0");
    ComPtr<ID3DBlob> compiledPixelShader = compileShader(MarkerPlane::psSource, "ps_4_0");

    HCHECK(m_device->CreateVertexShader(
        compiledVertexShader->GetBufferPointer(), compiledVertexShader->GetBufferSize(), nullptr, m_markerShader.vertexShader.GetAddressOf()));
    HCHECK(m_device->CreatePixelShader(compiledPixelShader->GetBufferPointer(), compiledPixelShader->GetBufferSize(), nullptr, &m_markerShader.pixelShader));

    HCHECK(m_device->CreateInputLayout(MarkerPlane::iaDesc, sizeof(MarkerPlane::iaDesc) / sizeof(*(MarkerPlane::iaDesc)),
        compiledVertexShader->GetBufferPointer(), compiledVertexShader->GetBufferSize(), &m_markerShader.inputLayout));

    //// Create buffer for vertex shader constants
    createBuf(m_device, sizeof(MarkerPlane::VsConstants), D3D11_BIND_CONSTANT_BUFFER, &m_markerShader.vsConstantBuffer);

    //// Create buffer for pixel shader constants
    createBuf(m_device, sizeof(MarkerPlane::PsConstants), D3D11_BIND_CONSTANT_BUFFER, &m_markerShader.psConstantBuffer);
}

void D3D11MarkerScene::initAxisShaders()
{
    ComPtr<ID3DBlob> compiledVertexShader = compileShader(MarkerAxis::vsSource, "vs_4_0");
    ComPtr<ID3DBlob> compiledPixelShader = compileShader(MarkerAxis::psSource, "ps_4_0");

    HCHECK(m_device->CreateVertexShader(
        compiledVertexShader->GetBufferPointer(), compiledVertexShader->GetBufferSize(), nullptr, m_axisShader.vertexShader.GetAddressOf()));
    HCHECK(m_device->CreatePixelShader(compiledPixelShader->GetBufferPointer(), compiledPixelShader->GetBufferSize(), nullptr, &m_axisShader.pixelShader));

    HCHECK(m_device->CreateInputLayout(MarkerAxis::iaDesc, sizeof(MarkerAxis::iaDesc) / sizeof(*(MarkerAxis::iaDesc)), compiledVertexShader->GetBufferPointer(),
        compiledVertexShader->GetBufferSize(), &m_axisShader.inputLayout));

    //// Create buffer for vertex shader constants
    createBuf(m_device, sizeof(MarkerAxis::VsConstants), D3D11_BIND_CONSTANT_BUFFER, &m_axisShader.vsConstantBuffer);

    //// Create buffer for pixel shader constants
    createBuf(m_device, sizeof(MarkerAxis::PsConstants), D3D11_BIND_CONSTANT_BUFFER, &m_axisShader.psConstantBuffer);
}


void D3D11MarkerScene::init(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (m_initialized) {
        printf("D3D11MarkerScene already initialized");
        abort();
    }
    m_initialized = true;
    m_device = device;
    m_context = context;
    m_texture = loadTextureFromBase64(m_device, m_context, c_number_atlas_base64);
    initMarkerGeometry();
    initMarkerShaders();
    initAxisGeometry();
    initAxisShaders();
}

void D3D11MarkerScene::initMarkerGeometry()
{
    float s = 1.0f;

    // clang-format off
    // Vertex data for marker
    float markerVertexData[] = {
        -s, s,  -s, 0, 0,
        s,  s,  -s, 1, 0,
        s,  s,  s,  1, 1,
        -s, s,  s,  0, 1,
        -s, -s, -s, 0, 0,
        s,  -s, -s, 1, 0,
        s,  -s, s,  1, 1,
        -s, -s, s,  0, 1,
    };

    // Index data for marker
    unsigned int markerIndexData[] = {
        // front
        0, 1, 2,
        0, 2, 3,
        // right
        1, 5, 6,
        6, 2, 1,
        // back
        7, 5, 6,
        5, 7, 4,
        // left
        4, 0, 3,
        3, 7, 4,
        // bottom
        4, 5, 1,
        1, 0, 4,
        // top
        3, 2, 6,
        6, 7, 3
    };
    // clang-format on

    createBuf(markerVertexData, sizeof(markerVertexData), D3D11_BIND_VERTEX_BUFFER, &m_markerGeometry.vertexBuffer);
    m_markerGeometry.vertexStride = 5 * sizeof(float);
    m_markerGeometry.indexCount = sizeof markerIndexData / sizeof(unsigned int);
    createBuf(markerIndexData, sizeof(markerIndexData), D3D11_BIND_INDEX_BUFFER, &m_markerGeometry.indexBuffer);
}

void D3D11MarkerScene::initAxisGeometry()
{
    constexpr float r = 1.0f;
    // clang-format off
    // Vertex data for marker axis
    float markerAxisVertexData[] = {
        0, r, 0,    1, 0, 0,    -1, 0, 0,
        0, r, 0,    1, 0, 0,    1, 0, 0,
        0, r, -r,   1, 0, 0,    -1, 0, 0,
        0, r, -r,   1, 0, 0,    1, 0, 0,

        0, r, 0,    0, 1, 0,    0, 0, -1,
        0, r, 0,    0, 1, 0,    0, 0, 1,
        r, r, 0,    0, 1, 0,    0, 0, -1,
        r, r, 0,    0, 1, 0,    0, 0, 1
    };

    // Index data for marker axis
    unsigned int markerAxisIndexData[] = {
        0, 3, 1,
        0, 2, 3,

        4, 7, 5,
        4, 6, 7,
    };
    // clang-format on

    createBuf(markerAxisVertexData, sizeof(markerAxisVertexData), D3D11_BIND_VERTEX_BUFFER, &m_axisGeometry.vertexBuffer);
    m_axisGeometry.vertexStride = 9 * sizeof(float);
    m_axisGeometry.indexCount = sizeof markerAxisIndexData / sizeof(unsigned int);
    createBuf(markerAxisIndexData, sizeof(markerAxisIndexData), D3D11_BIND_INDEX_BUFFER, &m_axisGeometry.indexBuffer);
}

void D3D11MarkerScene::renderMarkers(
    const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix)
{
    for (Marker& marker : m_markers) {
        {
            std::vector<ID3D11ShaderResourceView*> srvs;
            std::vector<ID3D11SamplerState*> samplers;

            srvs.push_back(m_texture->srv.Get());
            samplers.push_back(m_texture->sampler.Get());


            m_context->PSSetShaderResources(0, static_cast<UINT>(srvs.size()), srvs.data());
            m_context->PSSetSamplers(0, static_cast<UINT>(samplers.size()), samplers.data());
        }

        MarkerPlane::VsConstants vsConstants;
        XMStoreFloat4x4(&vsConstants.view, viewMatrix);
        XMStoreFloat4x4(&vsConstants.projection, projectionMatrix);
        DirectX::XMMATRIX scaling = DirectX::XMMatrixScaling(             //
            (marker.size.width / 2),                                      //
            (marker.size.width + marker.size.height) * c_markerYScaling,  //
            (marker.size.height / 2));                                    //
        DirectX::XMMATRIX world = DirectX::XMMatrixTranspose(scaling * poseToXmMatrix(marker.pose));
        XMStoreFloat4x4(&vsConstants.world, world);

        MarkerPlane::PsConstants psConstants;
        psConstants.markerId = static_cast<int>(marker.markerId);

        m_context->UpdateSubresource(m_markerShader.vsConstantBuffer.Get(), 0, nullptr, &vsConstants, 0, 0);
        m_context->UpdateSubresource(m_markerShader.psConstantBuffer.Get(), 0, nullptr, &psConstants, 0, 0);

        {
            UINT stride = m_markerGeometry.vertexStride;
            UINT offset = 0;
            ID3D11Buffer* bufs[]{m_markerGeometry.vertexBuffer.Get()};
            m_context->IASetVertexBuffers(0, sizeof(bufs) / sizeof(*(bufs)), bufs, &stride, &offset);
        }
        m_context->IASetIndexBuffer(m_markerGeometry.indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_context->IASetInputLayout(m_markerShader.inputLayout.Get());
        m_context->VSSetShader(m_markerShader.vertexShader.Get(), nullptr, 0);
        m_context->VSSetConstantBuffers(0, 1, m_markerShader.vsConstantBuffer.GetAddressOf());

        m_context->PSSetShader(m_markerShader.pixelShader.Get(), nullptr, 0);
        m_context->PSSetConstantBuffers(0, 1, m_markerShader.psConstantBuffer.GetAddressOf());

        m_context->DrawIndexed(m_markerGeometry.indexCount, 0, 0);
    }
}

void D3D11MarkerScene::renderAxes(const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix)
{
    for (Marker& marker : m_markers) {
        MarkerAxis::VsConstants vsConstants;
        XMStoreFloat4x4(&vsConstants.view, viewMatrix);
        XMStoreFloat4x4(&vsConstants.projection, projectionMatrix);
        // Y coordinate is scaled further forward so that the marker plane does not hide the axis
        DirectX::XMMATRIX scaling = DirectX::XMMatrixScaling(                       //
            0.8f * (marker.size.width / 2),                                         //
            (marker.size.width + marker.size.height) * c_markerYScaling + 0.0001f,  //
            0.8f * (marker.size.height / 2));                                       //
        DirectX::XMMATRIX world = DirectX::XMMatrixTranspose(scaling * poseToXmMatrix(marker.pose));
        XMStoreFloat4x4(&vsConstants.world, world);

        m_context->UpdateSubresource(m_axisShader.vsConstantBuffer.Get(), 0, nullptr, &vsConstants, 0, 0);

        {
            UINT stride = m_axisGeometry.vertexStride;
            UINT offset = 0;
            ID3D11Buffer* bufs[]{m_axisGeometry.vertexBuffer.Get()};
            m_context->IASetVertexBuffers(0, sizeof(bufs) / sizeof(*(bufs)), bufs, &stride, &offset);
        }
        m_context->IASetIndexBuffer(m_axisGeometry.indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_context->IASetInputLayout(m_axisShader.inputLayout.Get());
        m_context->VSSetShader(m_axisShader.vertexShader.Get(), nullptr, 0);
        m_context->VSSetConstantBuffers(0, 1, m_axisShader.vsConstantBuffer.GetAddressOf());

        m_context->PSSetShader(m_axisShader.pixelShader.Get(), nullptr, 0);
        m_context->PSSetConstantBuffers(0, 1, m_axisShader.psConstantBuffer.GetAddressOf());

        m_context->DrawIndexed(m_axisGeometry.indexCount, 0, 0);
    }
}

void D3D11MarkerScene::render(const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix)
{
    renderMarkers(view, viewMatrix, projectionMatrix);
    renderAxes(view, viewMatrix, projectionMatrix);
}

void D3D11MarkerScene::addMarker(uint64_t markerId, const XrPosef& pose, const XrExtent2Df& markerSize)
{
    Marker marker;
    marker.markerId = markerId;
    marker.pose = pose;
    marker.size = markerSize;
    m_markers.push_back(marker);
}

void D3D11MarkerScene::removeMarker(uint64_t markerId)
{
    auto pred = [markerId](const Marker& m) { return m.markerId == markerId; };
    m_markers.erase(std::remove_if(m_markers.begin(), m_markers.end(), pred), m_markers.end());
}

void D3D11MarkerScene::updateMarkerPose(uint64_t markerId, XrPosef pose)
{
    for (auto& marker : m_markers) {
        if (marker.markerId == markerId) {
            marker.pose = pose;
        }
    }
}
