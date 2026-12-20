#pragma once

// The Windows SystemProbe (library srxr_diagnostics_win, Windows only). Reads the
// process list (Toolhelp), the registry (OpenXR ActiveRuntime, uninstall entries),
// file version resources, and asks VarjoLib.dll's varjo_IsAvailable(). Opens no
// OpenXR session and starts no Varjo session.

#include "SystemStatus.h"

#include <memory>

namespace srxr::diagnostics
{
std::unique_ptr<SystemProbe> makeWindowsSystemProbe();
}  // namespace srxr::diagnostics
