#include "D3D11RigScene.hpp"

#include <cmath>

namespace
{
constexpr float c_pi = 3.14159265358979f;

void HCheckRig(const char* what, int line, HRESULT hr)
{
    if (FAILED(hr)) {
        printf("%s failed with code %ld at %s:%d\n", what, hr, __FILE__, line);
        abort();
    }
}
#define RIGCHECK(value) HCheckRig(#value, __LINE__, value)

constexpr char* c_vsSource = R"src(
cbuffer ConstantBuffer : register(b0) {
    matrix world;
    matrix view;
    matrix projection;
    float4 color;
    float dilation;
    float maskMode;
    float2 padding;
};

struct VsInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
};

struct VsOutput {
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
};

VsOutput main(VsInput input) {
    VsOutput output;
    // Inflate along the normal so the silhouette slightly over-covers the real object.
    float4 pos = float4(input.position + input.normal * dilation, 1.0f);
    pos = mul(pos, world);
    pos = mul(pos, view);
    pos = mul(pos, projection);
    output.position = pos;
    output.normal = normalize(mul(float4(input.normal, 0.0f), world).xyz);
    return output;
}
)src";

constexpr char* c_psSource = R"src(
cbuffer ConstantBuffer : register(b0) {
    matrix world;
    matrix view;
    matrix projection;
    float4 color;
    float dilation;
    float maskMode;
    float2 padding;
};

struct PsInput {
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
};

float4 main(PsInput input) : SV_TARGET {
    if (maskMode > 0.5f) {
        // Alpha 0 tells the compositor to show video passthrough here.
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    float3 lightDir = normalize(float3(0.4f, 0.8f, 0.45f));
    float lambert = saturate(dot(normalize(input.normal), lightDir)) * 0.7f + 0.3f;
    return float4(color.rgb * lambert, color.a);
}
)src";

DirectX::XMMATRIX XM_CALLCONV primitiveLocalMatrix(const MaskPrimitive& p)
{
    return DirectX::XMMatrixRotationRollPitchYaw(p.eulerRadians.x, p.eulerRadians.y, p.eulerRadians.z) *
           DirectX::XMMatrixTranslation(p.center.x, p.center.y, p.center.z);
}

DirectX::XMMATRIX XM_CALLCONV poseMatrix(const XrPosef& pose)
{
    return DirectX::XMMatrixAffineTransformation(DirectX::g_XMOne, DirectX::g_XMZero,
        DirectX::XMLoadFloat4(reinterpret_cast<const DirectX::XMFLOAT4*>(&pose.orientation)),
        DirectX::XMLoadFloat3(reinterpret_cast<const DirectX::XMFLOAT3*>(&pose.position)));
}
}  // namespace

void D3D11RigScene::init(ID3D11Device* device, ID3D11DeviceContext* dc, const RigConfig& config)
{
    m_device = device;
    m_dc = dc;
    m_config = config;

    initShaders();
    initStates();

    CD3D11_BUFFER_DESC cbDesc(sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
    RIGCHECK(m_device->CreateBuffer(&cbDesc, nullptr, m_constantBuffer.GetAddressOf()));

    buildGeometry();
}

void D3D11RigScene::setConfig(const RigConfig& config)
{
    m_config = config;
    if (m_device) buildGeometry();
}

void D3D11RigScene::initShaders()
{
    ComPtr<ID3DBlob> vsBlob;
    ComPtr<ID3DBlob> psBlob;
    ComPtr<ID3DBlob> errors;

    RIGCHECK(D3DCompile(c_vsSource, strlen(c_vsSource), "rig_vs", nullptr, nullptr, "main", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, &errors));
    RIGCHECK(D3DCompile(c_psSource, strlen(c_psSource), "rig_ps", nullptr, nullptr, "main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, &errors));

    RIGCHECK(m_device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_vertexShader));
    RIGCHECK(m_device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_pixelShader));

    const D3D11_INPUT_ELEMENT_DESC iaDesc[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    RIGCHECK(m_device->CreateInputLayout(iaDesc, _countof(iaDesc), vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &m_inputLayout));
}

void D3D11RigScene::initStates()
{
    D3D11_BLEND_DESC solid{};
    solid.RenderTarget[0].BlendEnable = FALSE;
    solid.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    RIGCHECK(m_device->CreateBlendState(&solid, &m_solidBlendState));

    // Mask pass writes only alpha, leaving whatever colour is already in the target untouched.
    D3D11_BLEND_DESC mask{};
    mask.RenderTarget[0].BlendEnable = FALSE;
    mask.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALPHA;
    RIGCHECK(m_device->CreateBlendState(&mask, &m_maskBlendState));
}

void D3D11RigScene::buildGeometry()
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    m_batches.clear();

    auto addBox = [&](const XrVector3f& half) {
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        const DirectX::XMFLOAT3 normals[6]{{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}};
        const DirectX::XMFLOAT3 corners[8]{{-half.x, -half.y, -half.z}, {half.x, -half.y, -half.z}, {half.x, half.y, -half.z}, {-half.x, half.y, -half.z},
            {-half.x, -half.y, half.z}, {half.x, -half.y, half.z}, {half.x, half.y, half.z}, {-half.x, half.y, half.z}};
        const int faces[6][4]{{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 4, 7, 3}, {1, 2, 6, 5}, {0, 1, 5, 4}, {3, 7, 6, 2}};
        for (int f = 0; f < 6; f++) {
            const uint32_t start = static_cast<uint32_t>(vertices.size());
            for (int v = 0; v < 4; v++) vertices.push_back({corners[faces[f][v]], normals[f]});
            indices.insert(indices.end(), {start, start + 1, start + 2, start, start + 2, start + 3});
        }
        (void)base;
    };

    auto addCylinder = [&](float radius, float halfHeight) {
        constexpr int segments = 48;
        const uint32_t sideStart = static_cast<uint32_t>(vertices.size());
        for (int i = 0; i <= segments; i++) {
            const float a = (static_cast<float>(i) / segments) * 2.0f * c_pi;
            const DirectX::XMFLOAT3 n{std::cos(a), 0.0f, std::sin(a)};
            vertices.push_back({{n.x * radius, -halfHeight, n.z * radius}, n});
            vertices.push_back({{n.x * radius, halfHeight, n.z * radius}, n});
        }
        for (int i = 0; i < segments; i++) {
            const uint32_t s = sideStart + i * 2;
            indices.insert(indices.end(), {s, s + 1, s + 3, s, s + 3, s + 2});
        }
        for (int cap = 0; cap < 2; cap++) {
            const float y = cap == 0 ? -halfHeight : halfHeight;
            const DirectX::XMFLOAT3 n{0.0f, cap == 0 ? -1.0f : 1.0f, 0.0f};
            const uint32_t center = static_cast<uint32_t>(vertices.size());
            vertices.push_back({{0.0f, y, 0.0f}, n});
            for (int i = 0; i <= segments; i++) {
                const float a = (static_cast<float>(i) / segments) * 2.0f * c_pi;
                vertices.push_back({{std::cos(a) * radius, y, std::sin(a) * radius}, n});
            }
            for (int i = 0; i < segments; i++) {
                if (cap == 0) {
                    indices.insert(indices.end(), {center, center + 1 + i + 1, center + 1 + i});
                } else {
                    indices.insert(indices.end(), {center, center + 1 + i, center + 1 + i + 1});
                }
            }
        }
    };

    auto addTorus = [&](float ringRadius, float tubeRadius) {
        constexpr int ringSegments = 64;
        constexpr int tubeSegments = 20;
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        for (int i = 0; i <= ringSegments; i++) {
            const float u = (static_cast<float>(i) / ringSegments) * 2.0f * c_pi;
            const DirectX::XMFLOAT3 ringDir{std::cos(u), std::sin(u), 0.0f};
            for (int j = 0; j <= tubeSegments; j++) {
                const float v = (static_cast<float>(j) / tubeSegments) * 2.0f * c_pi;
                const DirectX::XMFLOAT3 n{ringDir.x * std::cos(v), ringDir.y * std::cos(v), std::sin(v)};
                vertices.push_back({{ringDir.x * ringRadius + n.x * tubeRadius, ringDir.y * ringRadius + n.y * tubeRadius, n.z * tubeRadius}, n});
            }
        }
        for (int i = 0; i < ringSegments; i++) {
            for (int j = 0; j < tubeSegments; j++) {
                const uint32_t a = base + i * (tubeSegments + 1) + j;
                const uint32_t b = a + tubeSegments + 1;
                indices.insert(indices.end(), {a, b, b + 1, a, b + 1, a + 1});
            }
        }
    };

    for (size_t i = 0; i < m_config.primitives.size(); i++) {
        const MaskPrimitive& p = m_config.primitives[i];
        Batch batch;
        batch.indexOffset = static_cast<uint32_t>(indices.size());
        batch.primitiveIndex = i;

        switch (p.shape) {
            case MaskShape::Box: addBox(p.size); break;
            case MaskShape::Cylinder: addCylinder(p.size.x, p.size.y); break;
            case MaskShape::Torus: addTorus(p.size.x, p.size.y); break;
        }

        batch.indexCount = static_cast<uint32_t>(indices.size()) - batch.indexOffset;
        m_batches.push_back(batch);
    }

    m_indexCount = static_cast<uint32_t>(indices.size());
    if (vertices.empty()) return;

    m_vertexBuffer.Reset();
    m_indexBuffer.Reset();

    D3D11_BUFFER_DESC vbDesc{};
    vbDesc.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(Vertex));
    vbDesc.Usage = D3D11_USAGE_DEFAULT;
    vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vbData{vertices.data(), 0, 0};
    RIGCHECK(m_device->CreateBuffer(&vbDesc, &vbData, &m_vertexBuffer));

    D3D11_BUFFER_DESC ibDesc{};
    ibDesc.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint32_t));
    ibDesc.Usage = D3D11_USAGE_DEFAULT;
    ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA ibData{indices.data(), 0, 0};
    RIGCHECK(m_device->CreateBuffer(&ibDesc, &ibData, &m_indexBuffer));
}

void D3D11RigScene::render(const RigState& state, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix)
{
    if (!state.visible || m_indexCount == 0 || !m_vertexBuffer) return;

    const UINT stride = sizeof(Vertex);
    const UINT offset = 0;
    m_dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_dc->IASetInputLayout(m_inputLayout.Get());
    m_dc->IASetVertexBuffers(0, 1, m_vertexBuffer.GetAddressOf(), &stride, &offset);
    m_dc->IASetIndexBuffer(m_indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
    m_dc->VSSetShader(m_vertexShader.Get(), nullptr, 0);
    m_dc->PSSetShader(m_pixelShader.Get(), nullptr, 0);
    m_dc->VSSetConstantBuffers(0, 1, m_constantBuffer.GetAddressOf());
    m_dc->PSSetConstantBuffers(0, 1, m_constantBuffer.GetAddressOf());

    const float blendFactor[4]{0, 0, 0, 0};
    m_dc->OMSetBlendState(state.maskMode ? m_maskBlendState.Get() : m_solidBlendState.Get(), blendFactor, 0xffffffff);

    // Row vectors: the calibrated rig pose first, then the per-frame pose (the seated anchor) places it in appSpace.
    const DirectX::XMMATRIX rig = poseMatrix(m_config.rigPose) * poseMatrix(state.rigPose);

    const DirectX::XMVECTOR axis =
        DirectX::XMVector3Normalize(DirectX::XMVectorSet(m_config.hubAxis.x, m_config.hubAxis.y, m_config.hubAxis.z, 0.0f));
    const DirectX::XMMATRIX toHub = DirectX::XMMatrixTranslation(-m_config.hubCenter.x, -m_config.hubCenter.y, -m_config.hubCenter.z);
    const DirectX::XMMATRIX fromHub = DirectX::XMMatrixTranslation(m_config.hubCenter.x, m_config.hubCenter.y, m_config.hubCenter.z);
    const DirectX::XMMATRIX steer = toHub * DirectX::XMMatrixRotationAxis(axis, state.steeringAngleRadians) * fromHub;

    Constants constants{};
    XMStoreFloat4x4(&constants.view, viewMatrix);
    XMStoreFloat4x4(&constants.projection, projectionMatrix);
    constants.dilation = m_config.dilation;
    constants.maskMode = state.maskMode ? 1.0f : 0.0f;

    for (const Batch& batch : m_batches) {
        const MaskPrimitive& p = m_config.primitives[batch.primitiveIndex];
        if (!p.enabled) continue;

        DirectX::XMMATRIX world = primitiveLocalMatrix(p);
        if (p.rotatesWithSteering) world = world * steer;
        world = world * rig;

        XMStoreFloat4x4(&constants.world, DirectX::XMMatrixTranspose(world));

        const bool selected = static_cast<int>(batch.primitiveIndex) == state.selectedPrimitive;
        constants.color = selected ? DirectX::XMFLOAT4{1.0f, 0.55f, 0.1f, 1.0f} : DirectX::XMFLOAT4{0.25f, 0.55f, 0.95f, 1.0f};

        m_dc->UpdateSubresource(m_constantBuffer.Get(), 0, nullptr, &constants, 0, 0);
        m_dc->DrawIndexed(batch.indexCount, batch.indexOffset, 0);
    }

    m_dc->OMSetBlendState(m_solidBlendState.Get(), blendFactor, 0xffffffff);
}
