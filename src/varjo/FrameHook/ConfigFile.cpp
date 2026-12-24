#include "ConfigFile.h"

#include <cstdlib>
#include <system_error>

namespace srxr
{
std::optional<FileStamp> stampFile(const std::filesystem::path& file)
{
    if (file.empty()) {
        return std::nullopt;
    }
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(file, error);
    if (error) {
        return std::nullopt;
    }
    const uintmax_t size = std::filesystem::file_size(file, error);
    if (error) {
        return std::nullopt;
    }
    FileStamp stamp;
    stamp.modified = static_cast<int64_t>(modified.time_since_epoch().count());
    stamp.size = static_cast<uint64_t>(size);
    return stamp;
}

std::filesystem::path systemConfigFile(const char* name)
{
    std::filesystem::path file;
#if defined(_WIN32)
    wchar_t* base = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&base, &length, L"LOCALAPPDATA") == 0 && base != nullptr) {
        if (base[0] != L'\0') {
            file = std::filesystem::path(base) / "SimRacingXR" / "config" / name;
        }
        std::free(base);
    }
#else
    (void)name;
#endif
    return file;
}
}  // namespace srxr
