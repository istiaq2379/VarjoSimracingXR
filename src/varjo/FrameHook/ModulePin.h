#pragma once

// ModulePin: keeps the layer's DLL loaded while its watcher threads can run (SR-11).
//
// The threads are joined in the xrDestroyInstance hook, but that hook may never run: a
// layer above this one can fail after this one's create succeeded, or a game can free the
// OpenXR loader. A thread that wakes after the DLL is unloaded crashes the game.
// Microsoft's C runtime already holds one reference to the DLL for each running
// std::thread, so a single, balanced FreeLibrary doesn't unload it. The pin also covers
// what that doesn't: a FreeLibrary too many, or a runtime that couldn't take its
// reference (it ignores that failure). So the DLL is pinned before the first watcher
// thread starts, and it then stays loaded until the process ends, also after a normal
// xrDestroyInstance.

namespace srxr
{
// Pins the module this code is linked into (the layer DLL, or a test program). Done once:
// later calls return the first result. True on other platforms, where it does nothing.
bool pinThisModule() noexcept;
}  // namespace srxr
