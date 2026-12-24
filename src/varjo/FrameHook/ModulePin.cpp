#include "ModulePin.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace srxr
{
bool pinThisModule() noexcept
{
#if defined(_WIN32)
    static const bool pinned = []() noexcept {
        HMODULE module = nullptr;
        return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                   reinterpret_cast<LPCWSTR>(&pinThisModule), &module) != 0;
    }();
    return pinned;
#else
    return true;
#endif
}
}  // namespace srxr
