// WindowsRegistryStore: the implicit API layers key in the Windows registry (IF-10).
// Built only on Windows (see CMakeLists.txt); wide-character Win32 registry API.
#ifdef _WIN32

#include "LayerRegistration.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace srxr::openxr {
namespace {

constexpr wchar_t kImplicitLayersKey[] = L"Software\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit";

std::string narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "?";
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string win32Message(LSTATUS code)
{
    wchar_t* text = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, static_cast<DWORD>(code), 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::wstring w = (n && text) ? std::wstring(text, n) : std::wstring();
    if (text) LocalFree(text);
    while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n' || w.back() == L' ' || w.back() == L'.')) w.pop_back();
    return narrow(w) + " (error " + std::to_string(static_cast<long>(code)) + ")";
}

HKEY rootOf(WindowsRegistryStore::Hive hive)
{
    return hive == WindowsRegistryStore::Hive::LocalMachine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

std::string keyText(WindowsRegistryStore::Hive hive)
{
    return std::string(hive == WindowsRegistryStore::Hive::LocalMachine ? "HKLM\\" : "HKCU\\") + narrow(kImplicitLayersKey);
}

class Key {
public:
    ~Key() { if (h) RegCloseKey(h); }
    HKEY h = nullptr;
};

}  // namespace

bool WindowsRegistryStore::listValues(std::vector<RegistryValue>& values, std::string& error)
{
    values.clear();
    Key key;
    LSTATUS rc = RegOpenKeyExW(rootOf(hive_), kImplicitLayersKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key.h);
    if (rc == ERROR_FILE_NOT_FOUND) return true;  // no implicit layers registered at all
    if (rc != ERROR_SUCCESS) {
        error = "can't open " + keyText(hive_) + ": " + win32Message(rc);
        return false;
    }
    DWORD maxNameChars = 0;
    rc = RegQueryInfoKeyW(key.h, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &maxNameChars, nullptr,
                          nullptr, nullptr);
    if (rc != ERROR_SUCCESS) {
        error = "can't query " + keyText(hive_) + ": " + win32Message(rc);
        return false;
    }
    std::wstring name(static_cast<std::size_t>(maxNameChars) + 1, L'\0');
    int regrows = 0;
    for (DWORD index = 0;;) {
        DWORD nameChars = static_cast<DWORD>(name.size());
        DWORD type = 0;
        DWORD bytes = 0;
        rc = RegEnumValueW(key.h, index, name.data(), &nameChars, nullptr, &type, nullptr, &bytes);
        if (rc == ERROR_NO_MORE_ITEMS) break;
        if (rc == ERROR_MORE_DATA && regrows++ < 4) {  // a longer name was added while listing: grow, retry
            name.resize(name.size() * 2 + 256);
            continue;
        }
        if (rc != ERROR_SUCCESS) {
            error = "can't list " + keyText(hive_) + ": " + win32Message(rc);
            return false;
        }
        RegistryValue value;
        value.name = std::filesystem::path(std::wstring(name.data(), nameChars));
        value.isDword = (type == REG_DWORD && bytes == sizeof(DWORD));
        if (value.isDword) {
            DWORD data = 0;
            DWORD size = sizeof(data);
            const std::wstring valueName(name.data(), nameChars);
            rc = RegQueryValueExW(key.h, valueName.c_str(), nullptr, &type, reinterpret_cast<BYTE*>(&data), &size);
            if (rc != ERROR_SUCCESS || type != REG_DWORD) value.isDword = false;
            value.data = data;
        }
        values.push_back(std::move(value));
        ++index;
    }
    return true;
}

bool WindowsRegistryStore::setDword(const std::filesystem::path& name, std::uint32_t data, std::string& error)
{
    Key key;
    LSTATUS rc = RegCreateKeyExW(rootOf(hive_), kImplicitLayersKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                                 KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key.h, nullptr);
    if (rc != ERROR_SUCCESS) {
        error = "can't create " + keyText(hive_) + ": " + win32Message(rc);
        return false;
    }
    const DWORD value = data;
    rc = RegSetValueExW(key.h, name.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    if (rc != ERROR_SUCCESS) {
        error = "can't set " + narrow(name.native()) + " under " + keyText(hive_) + ": " + win32Message(rc);
        return false;
    }
    return true;
}

bool WindowsRegistryStore::deleteValue(const std::filesystem::path& name, std::string& error)
{
    Key key;
    LSTATUS rc = RegOpenKeyExW(rootOf(hive_), kImplicitLayersKey, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key.h);
    if (rc == ERROR_FILE_NOT_FOUND) return true;
    if (rc != ERROR_SUCCESS) {
        error = "can't open " + keyText(hive_) + ": " + win32Message(rc);
        return false;
    }
    rc = RegDeleteValueW(key.h, name.c_str());
    if (rc == ERROR_FILE_NOT_FOUND) return true;
    if (rc != ERROR_SUCCESS) {
        error = "can't delete " + narrow(name.native()) + " under " + keyText(hive_) + ": " + win32Message(rc);
        return false;
    }
    return true;
}

}  // namespace srxr::openxr

#endif  // _WIN32
