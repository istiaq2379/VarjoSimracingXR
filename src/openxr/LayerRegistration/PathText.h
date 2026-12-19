// Internal to LayerRegistration: UTF-8 text for paths, the same in C++17 and C++20.
#pragma once

#include <filesystem>
#include <string>

namespace srxr::openxr::detail {

inline std::string pathToUtf8(const std::filesystem::path& p)
{
#if defined(__cpp_char8_t)
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
#else
    return p.u8string();
#endif
}

inline std::filesystem::path utf8ToPath(const std::string& s)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
#else
    return std::filesystem::u8path(s);
#endif
}

}  // namespace srxr::openxr::detail
