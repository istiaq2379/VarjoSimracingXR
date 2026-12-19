#include "SystemStatusWin.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace srxr::diagnostics
{
namespace
{
std::string toUtf8(const std::wstring& wide)
{
    if (wide.empty()) {
        return {};
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), bytes, nullptr, nullptr);
    return out;
}

std::wstring toWide(const std::string& utf8)
{
    if (utf8.empty()) {
        return {};
    }
    const int chars = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (chars <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), chars);
    return out;
}

// A REG_SZ value; nullopt when absent. flags carries the registry view (64 or 32 bit).
std::optional<std::wstring> readRegString(HKEY root, const std::wstring& subKey, const wchar_t* name, DWORD flags)
{
    DWORD bytes = 0;
    if (RegGetValueW(root, subKey.c_str(), name, RRF_RT_REG_SZ | flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes == 0) {
        return std::nullopt;
    }
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subKey.c_str(), name, RRF_RT_REG_SZ | flags, nullptr, value.data(), &bytes) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    value.resize(wcsnlen(value.c_str(), value.size()));
    return value;
}

void collectUninstall(REGSAM view, std::vector<InstalledProgram>& out)
{
    const wchar_t* const root = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, root, 0, KEY_READ | view, &key) != ERROR_SUCCESS) {
        return;
    }
    const DWORD flags = (view == KEY_WOW64_32KEY) ? RRF_SUBKEY_WOW6432KEY : RRF_SUBKEY_WOW6464KEY;
    for (DWORD index = 0;; ++index) {
        wchar_t name[256];
        DWORD nameChars = static_cast<DWORD>(std::size(name));
        const LONG status = RegEnumKeyExW(key, index, name, &nameChars, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (status != ERROR_SUCCESS) {
            continue;
        }
        const std::wstring subKey = std::wstring(root) + L"\\" + name;
        const std::optional<std::wstring> displayName = readRegString(HKEY_LOCAL_MACHINE, subKey, L"DisplayName", flags);
        if (!displayName) {
            continue;
        }
        const std::optional<std::wstring> displayVersion = readRegString(HKEY_LOCAL_MACHINE, subKey, L"DisplayVersion", flags);
        out.push_back(InstalledProgram{toUtf8(*displayName), displayVersion ? toUtf8(*displayVersion) : std::string()});
    }
    RegCloseKey(key);
}

// varjo_Bool varjo_IsAvailable(void) from the Varjo native SDK (Varjo_api.h);
// varjo_Bool is int32_t. Needs no session and no license.
using VarjoIsAvailableFn = int32_t (*)();

class WindowsSystemProbe final : public SystemProbe
{
public:
    std::optional<std::vector<std::string>> runningProcessNames() override
    {
        std::vector<std::string> names;
        if (!forEachProcess([&names](const PROCESSENTRY32W& entry) {
                names.push_back(toUtf8(entry.szExeFile));
                return false;
            })) {
            return std::nullopt;
        }
        return names;
    }

    std::optional<std::string> processImagePath(const std::string& exeName) override
    {
        const std::wstring wanted = toWide(exeName);
        std::optional<std::string> path;
        forEachProcess([&](const PROCESSENTRY32W& entry) {
            if (_wcsicmp(entry.szExeFile, wanted.c_str()) != 0) {
                return false;
            }
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (process == nullptr) {
                return false;  // try another process of that name
            }
            wchar_t image[MAX_PATH * 4];
            DWORD chars = static_cast<DWORD>(std::size(image));
            if (QueryFullProcessImageNameW(process, 0, image, &chars)) {
                path = toUtf8(std::wstring(image, chars));
            }
            CloseHandle(process);
            return path.has_value();
        });
        return path;
    }

    std::optional<std::string> activeOpenXrRuntime() override
    {
        // The 64-bit view: the loader of a 64-bit app reads this one.
        const std::optional<std::wstring> value =
            readRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", L"ActiveRuntime", RRF_SUBKEY_WOW6464KEY);
        if (!value || value->empty()) {
            return std::nullopt;
        }
        return toUtf8(*value);
    }

    std::optional<std::string> readTextFile(const std::string& path) override
    {
        // The layer keeps its log open while it writes; MSVC's ifstream opens shared.
        std::ifstream in(std::filesystem::u8path(path), std::ios::in | std::ios::binary);
        if (!in.is_open()) {
            return std::nullopt;
        }
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    }

    bool fileExists(const std::string& path) override
    {
        std::error_code error;
        return std::filesystem::is_regular_file(std::filesystem::u8path(path), error);
    }

    std::optional<double> fileAgeSeconds(const std::string& path) override
    {
        // GetFileAttributesEx reads the file's own record, which NTFS updates on each
        // write, even while the writer keeps the file open.
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(toWide(path).c_str(), GetFileExInfoStandard, &data)) {
            return std::nullopt;
        }
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        const auto ticks = [](const FILETIME& t) { return (static_cast<uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        const uint64_t written = ticks(data.ftLastWriteTime);
        const uint64_t current = ticks(now);
        return current > written ? static_cast<double>(current - written) / 1.0e7 : 0.0;  // 100 ns ticks
    }

    std::vector<InstalledProgram> installedPrograms() override
    {
        std::vector<InstalledProgram> programs;
        collectUninstall(KEY_WOW64_64KEY, programs);
        collectUninstall(KEY_WOW64_32KEY, programs);
        return programs;
    }

    std::optional<std::string> fileVersion(const std::string& path) override
    {
        const std::wstring wide = toWide(path);
        DWORD ignored = 0;
        const DWORD bytes = GetFileVersionInfoSizeW(wide.c_str(), &ignored);
        if (bytes == 0) {
            return std::nullopt;
        }
        std::vector<unsigned char> block(bytes);
        if (!GetFileVersionInfoW(wide.c_str(), 0, bytes, block.data())) {
            return std::nullopt;
        }
        VS_FIXEDFILEINFO* info = nullptr;
        UINT infoBytes = 0;
        if (!VerQueryValueW(block.data(), L"\\", reinterpret_cast<void**>(&info), &infoBytes) || info == nullptr || infoBytes < sizeof(VS_FIXEDFILEINFO)) {
            return std::nullopt;
        }
        // The product version: the release the file belongs to, not the file's own build.
        return std::to_string(HIWORD(info->dwProductVersionMS)) + "." + std::to_string(LOWORD(info->dwProductVersionMS)) + "." +
               std::to_string(HIWORD(info->dwProductVersionLS)) + "." + std::to_string(LOWORD(info->dwProductVersionLS));
    }

    HeadsetPresence queryVarjoIsAvailable(const std::string& varjoLibPath, std::string& detail) override
    {
        // Asked once a second: load the DLL and look up varjo_IsAvailable once per path,
        // then reuse both. A new path (Varjo Base moved or updated) loads that one.
        // Every module stays loaded for the life of the process: unloading a library
        // that may have started threads is riskier than keeping one small DLL mapped.
        if (varjoLibPath != varjoLibPath_ || varjoModule_ == nullptr) {
            varjoLibPath_ = varjoLibPath;
            varjoIsAvailable_ = nullptr;
            varjoModule_ = LoadLibraryExW(toWide(varjoLibPath).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (varjoModule_ == nullptr) {
                // Not cached as a failure: the next call tries again, as before.
                detail = "can't load " + varjoLibPath + " (error " + std::to_string(GetLastError()) + ")";
                return HeadsetPresence::Unknown;
            }
            varjoIsAvailable_ =
                reinterpret_cast<VarjoIsAvailableFn>(reinterpret_cast<void*>(GetProcAddress(varjoModule_, "varjo_IsAvailable")));
        }
        if (varjoIsAvailable_ == nullptr) {
            detail = varjoLibPath + " has no varjo_IsAvailable";
            return HeadsetPresence::Unknown;
        }
        detail = "varjo_IsAvailable in " + varjoLibPath;
        return varjoIsAvailable_() != 0 ? HeadsetPresence::Available : HeadsetPresence::NotAvailable;
    }

private:
    // Calls visit for each process until it returns true. False if the list can't be read.
    template <typename Visit>
    static bool forEachProcess(Visit visit)
    {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            return false;
        }
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        bool ok = Process32FirstW(snapshot, &entry) != FALSE;
        const bool listed = ok;
        while (ok) {
            if (visit(entry)) {
                break;
            }
            ok = Process32NextW(snapshot, &entry) != FALSE;
        }
        CloseHandle(snapshot);
        return listed;
    }

    // The VarjoLib.dll last asked for, its module and its varjo_IsAvailable (null when
    // the DLL has none). One probe lives on one thread, so no lock.
    std::string varjoLibPath_;
    HMODULE varjoModule_ = nullptr;
    VarjoIsAvailableFn varjoIsAvailable_ = nullptr;
};
}  // namespace

std::unique_ptr<SystemProbe> makeWindowsSystemProbe() { return std::make_unique<WindowsSystemProbe>(); }
}  // namespace srxr::diagnostics
