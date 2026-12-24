// WinUtil: the Windows calls of SimRacingXR_Launcher (Windows only).
#include "WinUtil.h"

#include <windows.h>
#include <shellapi.h>

#include <cstdlib>
#include <cstring>
#include <system_error>
#include <utility>


namespace srxr::frontend::win {

std::wstring widen(const std::string& utf8)
{
    if (utf8.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

std::string narrow(const wchar_t* utf16, std::size_t length)
{
    if (utf16 == nullptr || length == 0) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, utf16, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, utf16, static_cast<int>(length), out.data(), n, nullptr, nullptr);
    return out;
}

std::string narrow(const std::wstring& utf16)
{
    return narrow(utf16.data(), utf16.size());
}

std::optional<std::wstring> widenStrict(const std::string& utf8)
{
    if (utf8.empty()) {
        return std::wstring();
    }
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) {
        return std::nullopt;
    }
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out.data(), n) != n) {
        return std::nullopt;
    }
    return out;
}

std::optional<std::string> narrowStrict(const wchar_t* utf16, std::size_t length)
{
    if (utf16 == nullptr || length == 0) {
        return std::string();
    }
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, utf16, static_cast<int>(length), nullptr, 0, nullptr,
                                      nullptr);
    if (n <= 0) {
        return std::nullopt;
    }
    std::string out(static_cast<std::size_t>(n), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, utf16, static_cast<int>(length), out.data(), n, nullptr,
                            nullptr) != n) {
        return std::nullopt;
    }
    return out;
}


std::string errorText(unsigned long code)
{
    wchar_t* buffer = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::string text = n ? narrow(buffer, n) : std::string("unknown error");
    if (buffer) {
        LocalFree(buffer);
    }
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '.')) {
        text.pop_back();
    }
    return text + " (error " + std::to_string(code) + ")";
}

std::filesystem::path launcherExePath()
{
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0) {
            return {};
        }
        if (n < buffer.size()) {
            buffer.resize(n);
            return std::filesystem::path(buffer);
        }
        buffer.resize(buffer.size() * 2);  // truncated: long path
    }
}

std::filesystem::path dataRoot()
{
    wchar_t* value = nullptr;
    size_t length = 0;
    std::filesystem::path root;
    if (_wdupenv_s(&value, &length, L"LOCALAPPDATA") == 0 && value != nullptr) {
        root = std::filesystem::path(value);
        std::free(value);
    }
    if (root.empty()) {
        std::error_code error;
        root = std::filesystem::temp_directory_path(error);
        if (error) {
            return {};
        }
    }
    return root;
}

std::vector<std::string> currentEnvironment(std::vector<std::string>* invalidNames)

{
    std::vector<std::string> out;
    wchar_t* block = GetEnvironmentStringsW();
    if (block == nullptr) {
        return out;
    }
    for (const wchar_t* p = block; *p != L'\0';) {
        const std::size_t length = std::wcslen(p);
        if (std::optional<std::string> entry = narrowStrict(p, length)) {
            out.push_back(std::move(*entry));
        } else if (invalidNames != nullptr) {
            invalidNames->push_back(environmentName(narrow(p, length)));
        }

        p += length + 1;
    }
    FreeEnvironmentStringsW(block);
    return out;
}

std::string invalidEnvironmentError(const std::vector<std::string>& invalidNames)
{
    if (invalidNames.empty()) {
        return {};
    }
    std::string names;
    for (const std::string& name : invalidNames) {
        names += (names.empty() ? "" : ", ") + name;
    }
    return "The environment variable(s) " + names +
           " are not valid UTF-16 and can't be passed on unchanged: fix or remove them, then start again.";
}

bool environmentBlock(const std::vector<std::string>& entries, std::wstring& block, std::string& error)
{
    block.clear();
    for (const std::string& entry : entries) {
        if (entry.empty()) {
            continue;
        }
        const std::optional<std::wstring> wide = widenStrict(entry);
        if (!wide) {
            block.clear();
            error = "The environment variable " + environmentName(entry) +
                    " is not valid UTF-8 and can't be passed on unchanged: fix or remove it, then start again.";
            return false;
        }
        block += *wide;

        block += L'\0';
    }
    if (block.empty()) {
        block += L'\0';  // an empty block still needs two NULs
    }
    block += L'\0';
    return true;

}

std::optional<std::int64_t> fileWriteUnixS(const std::filesystem::path& file)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) {
        return std::nullopt;
    }
    ULARGE_INTEGER t;
    t.LowPart = data.ftLastWriteTime.dwLowDateTime;
    t.HighPart = data.ftLastWriteTime.dwHighDateTime;
    constexpr std::uint64_t kTicksPerSecond = 10000000ULL;
    constexpr std::uint64_t kEpochDifferenceS = 11644473600ULL;  // 1601-01-01 to 1970-01-01
    return static_cast<std::int64_t>(t.QuadPart / kTicksPerSecond) - static_cast<std::int64_t>(kEpochDifferenceS);
}

namespace {
bool registryValueSet(HKEY root, const wchar_t* subKey, const std::string& name)
{
    if (name.empty()) {
        return false;
    }
    DWORD size = 0;
    const LSTATUS status = RegGetValueW(root, subKey, widen(name).c_str(), RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                                        nullptr, nullptr, &size);
    return status == ERROR_SUCCESS && size > sizeof(wchar_t);  // more than an empty string
}
}  // namespace

std::vector<std::string> globalEnvironmentWarnings(const LayerVariables& v)
{
    struct Scope {
        HKEY root;
        const wchar_t* key;
        const char* name;
    };
    const Scope scopes[] = {
        {HKEY_CURRENT_USER, L"Environment", "user"},
        {HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", "machine"},
    };
    std::vector<std::string> out;
    for (const Scope& s : scopes) {
        if (registryValueSet(s.root, s.key, v.enableEnvironment)) {
            out.push_back(v.enableEnvironment + " is set for the whole " + s.name +
                          ", so the layer loads into every OpenXR app. Remove it from the " + s.name + " environment.");
        }
        if (registryValueSet(s.root, s.key, v.disableEnvironment)) {
            out.push_back(v.disableEnvironment + " is set for the whole " + s.name +
                          ", so the layer never loads in other apps (the launcher clears it for the bench only).");
        }
    }
    return out;
}

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error)
{
    // Another process may have the file open for a moment without delete sharing, as the
    // layer has when it reads a file it watches, and a replace during that time fails
    // with a sharing violation or access denied. Those are tried again; any other error
    // is reported at once.
    // Fixed retry mechanics, not a setting: 3 tries, 10 ms apart, at most 20 ms of
    // waiting on the UI thread.
    constexpr int kTries = 3;
    constexpr DWORD kRetryDelayMs = 10;
    DWORD code = ERROR_SUCCESS;
    for (int attempt = 1; attempt <= kTries; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
            return true;
        }
        code = GetLastError();
        if ((code != ERROR_SHARING_VIOLATION && code != ERROR_ACCESS_DENIED) || attempt == kTries) {
            break;
        }
        Sleep(kRetryDelayMs);
    }
    error = errorText(code);
    return false;
}

void pauseMs(unsigned int milliseconds)
{
    Sleep(milliseconds);
}

static_assert(recenter::kModAlt == MOD_ALT && recenter::kModCtrl == MOD_CONTROL && recenter::kModShift == MOD_SHIFT &&
                  recenter::kModWin == MOD_WIN,
              "RecenterHotkey.h's modifier bits must be Windows' MOD_ values");

bool registerHotkey(void* hwnd, int id, const recenter::Hotkey& hotkey, std::string& error)
{
    if (RegisterHotKey(static_cast<HWND>(hwnd), id, hotkey.modifiers | MOD_NOREPEAT, hotkey.virtualKey) != 0) {
        return true;
    }
    const DWORD code = GetLastError();
    error = code == ERROR_HOTKEY_ALREADY_REGISTERED
                ? std::string("it is already used by Windows or another program (or a second SimRacingXR Launcher is open)")
                : errorText(code);
    return false;
}

void unregisterHotkey(void* hwnd, int id)
{
    UnregisterHotKey(static_cast<HWND>(hwnd), id);
}

bool openFolder(const std::filesystem::path& folder, std::string& error)
{
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    const HINSTANCE result = ShellExecuteW(nullptr, L"explore", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        error = "Can't open " + pathToUtf8(folder) + " in Explorer (code " +
                std::to_string(reinterpret_cast<INT_PTR>(result)) + ")";
        return false;
    }
    return true;
}

bool copyToClipboard(void* hwnd, const std::string& text, std::string& error)
{
    const std::wstring wide = widen(text);
    if (!OpenClipboard(static_cast<HWND>(hwnd))) {
        error = "Can't open the clipboard: " + errorText(GetLastError());
        return false;
    }
    EmptyClipboard();
    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (memory != nullptr) {
        if (void* target = GlobalLock(memory)) {
            std::memcpy(target, wide.c_str(), bytes);
            GlobalUnlock(memory);
            ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        }
        if (!ok) {
            GlobalFree(memory);  // the clipboard owns it only after SetClipboardData succeeds
        }
    }
    CloseClipboard();
    if (!ok) {
        error = "Can't copy to the clipboard.";
    }
    return ok;
}

}  // namespace srxr::frontend::win
