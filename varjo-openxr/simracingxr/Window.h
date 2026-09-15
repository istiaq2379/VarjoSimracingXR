#pragma once
#include <Windows.h>
#include <dxgi.h>

class Window
{
public:
    Window(int width, int height);
    ~Window() = default;

    HWND getHandle() const { return m_handle; }
    int getWidth() const { return m_width; }
    int getHeight() const { return m_height; }

    bool runEventLoop(IDXGISwapChain1* swapChain) const;

private:
    HWND m_handle;
    int m_width;
    int m_height;
};
