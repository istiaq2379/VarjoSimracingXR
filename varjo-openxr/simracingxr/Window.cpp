
#include <Windows.h>
#include "Window.h"
#include "KeyQueue.hpp"

static LRESULT CALLBACK WinProc(HWND handle, UINT msg, WPARAM wparam, LPARAM lparam)
{
    // Keys typed into the mirror window reach the calibration keys too (TAB, g, +, c, ...).
    if (msg == WM_CHAR && wparam > 0 && wparam < 128) {
        pushKeyChar(static_cast<char>(wparam));
        return 0;
    }
    if (msg == WM_DESTROY || msg == WM_CLOSE) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(handle, msg, wparam, lparam);
}

Window::Window(int width, int height)
    : m_width(width)
    , m_height(height)
{
    // Define window style
    WNDCLASS wc = {0};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = WinProc;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = "SimRacingXR";
    RegisterClass(&wc);

    // Create the window
    m_handle = CreateWindow("SimRacingXR", "SimRacingXR", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, 100, 100, width, height, nullptr, nullptr, nullptr, nullptr);
}

bool Window::runEventLoop(IDXGISwapChain1* swapChain) const
{
    DXGI_PRESENT_PARAMETERS parameters{};
    swapChain->Present1(0, 0, &parameters);

    MSG msg = {nullptr};
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);

        if (msg.message == WM_QUIT) {
            return false;
        }
    }

    return true;
}