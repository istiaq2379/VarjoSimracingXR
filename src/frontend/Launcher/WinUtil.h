// WinUtil: the Windows calls of SimRacingXR_Launcher (Windows only). Owner: frontend-dev.
// UTF-8 inside the launcher, UTF-16 at every Windows API call.
#pragma once

#include "LauncherLogic.h"
#include "RecenterHotkey.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace srxr::frontend::win {

// Lenient: an invalid sequence becomes U+FFFD (for messages, titles and paths shown).

std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& utf16);
std::string narrow(const wchar_t* utf16, std::size_t length);

// Strict (MB_ERR_INVALID_CHARS, WC_ERR_INVALID_CHARS): nullopt when the text isn't
// valid UTF-8 or UTF-16, for what must reach a child process unchanged.
std::optional<std::wstring> widenStrict(const std::string& utf8);
std::optional<std::string> narrowStrict(const wchar_t* utf16, std::size_t length);

// "<message> (error <code>)" for a Win32 error code.
std::string errorText(unsigned long code);

std::filesystem::path launcherExePath();
// %LOCALAPPDATA%, or the temp folder when it is unset (as the layer does). Empty if neither.
std::filesystem::path dataRoot();

// The launcher's environment, one "NAME=value" (UTF-8) per entry. An entry that isn't
// valid UTF-16 can't be passed on unchanged: it is left out, and its name (with U+FFFD
// for the bad part) is added to invalidNames when given. A caller that starts a child
// refuses the start when invalidNames isn't empty (invalidEnvironmentError).
std::vector<std::string> currentEnvironment(std::vector<std::string>* invalidNames = nullptr);
// The message for those names; empty when there are none.
std::string invalidEnvironmentError(const std::vector<std::string>& invalidNames);
// A CREATE_UNICODE_ENVIRONMENT block: each entry, a NUL, and a final NUL. Empty
// entries are skipped (an empty one would end the block early). False, with error
// naming the variable, when an entry isn't valid UTF-8: the child must never get a
// cut or changed environment.
bool environmentBlock(const std::vector<std::string>& entries, std::wstring& block, std::string& error);


// Last write time of a file in Unix seconds; nullopt when it doesn't exist.
std::optional<std::int64_t> fileWriteUnixS(const std::filesystem::path& file);

// Warnings when the layer's variables are set user-wide or machine-wide (HKCU\Environment,
// HKLM\...\Session Manager\Environment), as installer/dev/LayerRegistration.ps1 warns.
std::vector<std::string> globalEnvironmentWarnings(const LayerVariables& variables);

// Replaces `to` with `from` in one step (MoveFileExW with MOVEFILE_REPLACE_EXISTING and
// MOVEFILE_WRITE_THROUGH), `to` existing or not; both on the same volume. A sharing
// violation or access denied (the layer reading the file) is tried again, 3 tries
// 10 ms apart. The ReplaceFileFn (FileAccess.h) for the files the layer watches.
bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error);

// Waits (Sleep). For a few milliseconds at most on the UI thread.
void pauseMs(unsigned int milliseconds);

// Registers a system-wide hotkey (RegisterHotKey with MOD_NOREPEAT): Windows then posts
// WM_HOTKEY with this id to hwnd, whichever program has focus. Call both on the thread
// that owns hwnd. The error says when the combination is already taken.
bool registerHotkey(void* hwnd, int id, const recenter::Hotkey& hotkey, std::string& error);
void unregisterHotkey(void* hwnd, int id);

// Opens a folder in Explorer. Returns false and sets error on failure.
bool openFolder(const std::filesystem::path& folder, std::string& error);
// Puts UTF-8 text on the clipboard as Unicode text.
bool copyToClipboard(void* hwnd, const std::string& text, std::string& error);

}  // namespace srxr::frontend::win
