// SimRacingXR_Launcher: a small desktop window that shows whether the Varjo XR-4 and
// SimRacingXR are running, registers the layer, starts the bench with or without it
// and writes the run log (milestone M1; IF-09, IF-10, IT-01). Owner: frontend-dev.
//
// Dear ImGui with the Win32 and D3D11 backends, as the plan sets for the desktop
// app (the ConfigEditor builds on the same setup). Based on Dear ImGui's
// example_win32_directx11 (MIT).
#include "LauncherApp.h"
#include "LauncherLogic.h"
#include "SystemStatus.h"
#include "WinUtil.h"

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include <windows.h>
#include <d3d11.h>

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

// Declared by imgui_impl_win32.h only under #if 0, so the app declares it.
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

ID3D11Device* gDevice = nullptr;
ID3D11DeviceContext* gContext = nullptr;
IDXGISwapChain* gSwapChain = nullptr;
ID3D11RenderTargetView* gTarget = nullptr;
bool gOccluded = false;
UINT gResizeWidth = 0;
UINT gResizeHeight = 0;
srxr::frontend::LauncherApp* gApp = nullptr;  // set while the app exists, for WM_HOTKEY

void createRenderTarget()
{
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(gSwapChain->GetBuffer(0, IID_PPV_ARGS(&back))) && back) {
        gDevice->CreateRenderTargetView(back, nullptr, &gTarget);
        back->Release();
    }
}

void cleanupRenderTarget()
{
    if (gTarget) {
        gTarget->Release();
        gTarget = nullptr;
    }
}

bool createDevice(HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                               &gSwapChain, &gDevice, &level, &gContext);
    if (hr == DXGI_ERROR_UNSUPPORTED) {  // no hardware device: WARP, still fine for a small window
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                                           &gSwapChain, &gDevice, &level, &gContext);
    }
    if (FAILED(hr)) {
        return false;
    }
    createRenderTarget();
    return true;
}

void cleanupDevice()
{
    cleanupRenderTarget();
    if (gSwapChain) {
        gSwapChain->Release();
        gSwapChain = nullptr;
    }
    if (gContext) {
        gContext->Release();
        gContext = nullptr;
    }
    if (gDevice) {
        gDevice->Release();
        gDevice = nullptr;
    }
}

LRESULT WINAPI wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) {
        return true;
    }
    switch (msg) {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            return 0;
        }
        gResizeWidth = static_cast<UINT>(LOWORD(lParam));
        gResizeHeight = static_cast<UINT>(HIWORD(lParam));
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) {  // no ALT application menu
            return 0;
        }
        break;
    case WM_HOTKEY:
        // Handled here, not in draw(): this also runs while the window is minimised or
        // hidden (nothing is drawn) and while it is dragged (Windows runs the loop).
        if (gApp != nullptr && gApp->onHotkey(static_cast<int>(wParam))) {
            return 0;
        }
        break;
    case WM_DESTROY:
        if (gApp != nullptr) {
            gApp->releaseRecenterHotkey();  // the window is gone when the app's destructor runs
        }
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Segoe UI when Windows has it (paths may hold any Latin letter), else ImGui's own font.
ImFont* loadFonts(float scale, float pixels)
{
    ImGuiIO& io = ImGui::GetIO();
    wchar_t windowsDir[MAX_PATH] = {};
    const UINT n = GetWindowsDirectoryW(windowsDir, MAX_PATH);
    const std::string segoe = n ? srxr::frontend::win::narrow(std::wstring(windowsDir, n) + L"\\Fonts\\segoeui.ttf") : std::string();
    std::error_code ec;
    const bool haveSegoe = !segoe.empty() && std::filesystem::is_regular_file(srxr::frontend::utf8ToPath(segoe), ec);
    ImFont* body = nullptr;
    ImFont* headline = nullptr;
    if (haveSegoe) {
        // ImGui opens font files with its own UTF-8 aware fopen on Windows.
        body = io.Fonts->AddFontFromFileTTF(segoe.c_str(), pixels * scale, nullptr, io.Fonts->GetGlyphRangesDefault());
        headline = io.Fonts->AddFontFromFileTTF(segoe.c_str(), pixels * 1.5f * scale, nullptr, io.Fonts->GetGlyphRangesDefault());
    }
    if (body == nullptr) {
        ImFontConfig config;
        config.SizePixels = 13.0f * scale;
        body = io.Fonts->AddFontDefault(&config);
        ImFontConfig big;
        big.SizePixels = 20.0f * scale;
        headline = io.Fonts->AddFontDefault(&big);
    }
    io.FontDefault = body;
    return headline;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    namespace sf = srxr::frontend;
    ImGui_ImplWin32_EnableDpiAwareness();
    const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));

    const sf::BuildIdentity build = sf::buildIdentity();
    const std::wstring title = sf::win::widen("SimRacingXR Launcher " + build.version + " (" + build.commit + ")");

    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, wndProc, 0, 0, instance, nullptr, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr,
                   L"SimRacingXRLauncher", nullptr};
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, 100, 100, static_cast<int>(860 * scale),
                              static_cast<int>(980 * scale), nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd || !createDevice(hwnd)) {
        cleanupDevice();
        if (hwnd) {
            DestroyWindow(hwnd);
        }
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        MessageBoxW(nullptr, L"Can't create a Direct3D 11 device for the launcher window.", L"SimRacingXR Launcher", MB_ICONERROR);
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // nothing written to the working directory
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImFont* headline = loadFonts(scale, 17.0f);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(gDevice, gContext);

    {
        const sf::LauncherPaths paths = sf::defaultLauncherPaths(sf::win::launcherExePath(), sf::win::dataRoot(),
                                                                 srxr::diagnostics::defaultLayerLogFile());
        auto app = std::make_unique<sf::LauncherApp>(hwnd, paths);
        app->setHeadlineFont(headline);
        gApp = app.get();

        const float clear[4] = {0.10f, 0.10f, 0.11f, 1.0f};
        bool done = false;
        while (!done) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.message == WM_QUIT) {
                    done = true;
                }
            }
            if (done) {
                break;
            }
            // Minimised or hidden: draw nothing, wake a few times a second.
            if (gOccluded && gSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
                Sleep(100);
                continue;
            }
            gOccluded = false;
            if (gResizeWidth != 0 && gResizeHeight != 0) {
                cleanupRenderTarget();
                gSwapChain->ResizeBuffers(0, gResizeWidth, gResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
                gResizeWidth = gResizeHeight = 0;
                createRenderTarget();
            }

            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            app->draw();
            ImGui::Render();
            gContext->OMSetRenderTargets(1, &gTarget, nullptr);
            gContext->ClearRenderTargetView(gTarget, clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            // vsync: a status window needs no more than the display rate.
            const HRESULT hr = gSwapChain->Present(1, 0);
            gOccluded = hr == DXGI_STATUS_OCCLUDED;
        }
        gApp = nullptr;
        // app (and its status thread) end here, before ImGui and the device.
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanupDevice();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}
