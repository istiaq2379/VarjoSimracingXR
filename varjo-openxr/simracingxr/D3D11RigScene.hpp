#pragma once

#include "IRenderer.hpp"
#include "RigConfig.hpp"

#include <vector>

// Draws the procedural cockpit mask. In calibration mode the primitives are shaded solid
// so they can be aligned against the real rig; in mask mode the same geometry is drawn
// alpha-only, so the compositor shows video passthrough wherever the rig is.
class D3D11RigScene
{
public:
    void init(ID3D11Device* device, ID3D11DeviceContext* dc, const RigConfig& config);
    void setConfig(const RigConfig& config);
    void render(const RigState& state, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix);

private:
    struct Vertex {
        DirectX::XMFLOAT3 position;
        DirectX::XMFLOAT3 normal;
    };

    struct Batch {
        uint32_t indexOffset = 0;
        uint32_t indexCount = 0;
        size_t primitiveIndex = 0;
    };

    struct Constants {
        DirectX::XMFLOAT4X4 world;
        DirectX::XMFLOAT4X4 view;
        DirectX::XMFLOAT4X4 projection;
        DirectX::XMFLOAT4 color;
        float dilation;
        float maskMode;
        float padding[2];
    };
    static_assert(sizeof(Constants) % 16 == 0, "Constant buffer must be 16-byte aligned");

    void initShaders();
    void initStates();
    void buildGeometry();

    RigConfig m_config;
    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_dc = nullptr;

    std::vector<Batch> m_batches;
    uint32_t m_indexCount = 0;

    ComPtr<ID3D11Buffer> m_vertexBuffer;
    ComPtr<ID3D11Buffer> m_indexBuffer;
    ComPtr<ID3D11Buffer> m_constantBuffer;
    ComPtr<ID3D11VertexShader> m_vertexShader;
    ComPtr<ID3D11PixelShader> m_pixelShader;
    ComPtr<ID3D11InputLayout> m_inputLayout;
    ComPtr<ID3D11BlendState> m_solidBlendState;
    ComPtr<ID3D11BlendState> m_maskBlendState;
};
