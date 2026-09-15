#pragma once



using Microsoft::WRL::ComPtr;

class D3D11MarkerScene
{
public:
    void init(ID3D11Device* device, ID3D11DeviceContext* context);
    void render(const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix);
    void addMarker(uint64_t markerId, const XrPosef& pose, const XrExtent2Df& markerSize);
    void removeMarker(uint64_t markerId);
    void updateMarkerPose(uint64_t markerId, XrPosef pose);

private:
    struct Texture {
        int width;
        int height;
        ComPtr<ID3D11Texture2D> texture;         //!< GPU texture
        ComPtr<ID3D11Texture2D> stagingTexture;  //!< CPU staging texture
        ComPtr<ID3D11SamplerState> sampler;      //!< Texture sampler state
        ComPtr<ID3D11ShaderResourceView> srv;    //!< Shader resource view
    };

    struct Shader {
        ComPtr<ID3D11VertexShader> vertexShader;
        ComPtr<ID3D11InputLayout> inputLayout;
        ComPtr<ID3D11PixelShader> pixelShader;
        ComPtr<ID3D11Buffer> vsConstantBuffer;
        ComPtr<ID3D11Buffer> psConstantBuffer;
    };

    struct Geometry {
        ComPtr<ID3D11Buffer> vertexBuffer;
        int vertexStride;
        ComPtr<ID3D11Buffer> indexBuffer;
        int indexCount;
    };

    struct Marker {
        uint64_t markerId;
        XrPosef pose;
        XrExtent2Df size;
    };

private:
    static std::shared_ptr<D3D11MarkerScene::Texture> loadTextureFromMemory(
        ID3D11Device* device, ID3D11DeviceContext* context, const uint8_t* memory, size_t size);
    static std::shared_ptr<D3D11MarkerScene::Texture> loadTextureFromBase64(ID3D11Device* device, ID3D11DeviceContext* context, const char* base64);
    void initMarkerGeometry();
    void initAxisGeometry();
    void initMarkerShaders();
    void initAxisShaders();
    void createBuf(void* bufdata, int datasize, UINT bindFlags, ID3D11Buffer** buf) const;
    void renderMarkers(const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix);
    void renderAxes(const XrCompositionLayerProjectionView& view, const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projectionMatrix);

    ID3D11Device* m_device{nullptr};
    ID3D11DeviceContext* m_context{nullptr};
    std::shared_ptr<Texture> m_texture;
    std::vector<Marker> m_markers;
    Shader m_markerShader;
    Shader m_axisShader;
    Geometry m_markerGeometry;
    Geometry m_axisGeometry;
    bool m_initialized{false};
};
