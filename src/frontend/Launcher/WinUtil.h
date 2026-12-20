// WinUtil: the Windows calls of SimRacingXR_Launcher (Windows only). Owner: frontend-dev.
// UTF-8 inside the launcher, UTF-16 at every Windows API call.
#pragma once

#include "LauncherLogic.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace srxr::frontend::win {

std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& utf16);
std::string narrow(const wchar_t* utf16, std::size_t length);

// "<message> (error <code>)" for a Win32 error code.
std::string errorText(unsigned long code);

std::filesystem::path launcherExePath();
// %LOCALAPPDATA%, or the temp folder when it is unset (as the layer does). Empty if neither.
std::filesystem::path dataRoot();

// The launcher's environment, one "NAME=value" (UTF-8) per entry.
std::vector<std::string> currentEnvironment();
// A CREATE_UNICODE_ENVIRONMENT block: each entry, a NUL, and a final NUL.
std::wstring environmentBlock(const std::vector<std::string>& entries);

// Last write time of a file in Unix seconds; nullopt when it doesn't exist.
std::optional<std::int64_t> fileWriteUnixS(const std::filesystem::path& file);

// Warnings when the layer's variables are set user-wide or machine-wide (HKCU\Environment,
// HKLM\...\Session Manager\Environment), as installer/dev/LayerRegistration.ps1 warns.
std::vector<std::string> globalEnvironmentWarnings(const LayerVariables& variables);

// Opens a folder in Explorer. Returns false and sets error on failure.
bool openFolder(const std::filesystem::path& folder, std::string& error);
// Puts UTF-8 text on the clipboard as Unicode text.
bool copyToClipboard(void* hwnd, const std::string& text, std::string& error);

}  // namespace srxr::frontend::win
