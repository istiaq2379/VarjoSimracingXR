// ConfigStore: where the config folder lives (SR-14, IF-06, IF-08; UT-03).
#include "ConfigStore.h"

#include <cstdlib>

namespace srxr::config {

namespace fs = std::filesystem;

namespace {

fs::path fromUtf8(const std::string& text)
{
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(text.begin(), text.end()));
#else
    return fs::u8path(text);
#endif
}

}  // namespace

std::string pathToUtf8(const fs::path& path)
{
#if defined(__cpp_char8_t)
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
#else
    return path.u8string();
#endif
}

ConfigFolder resolveConfigFolder(const std::optional<fs::path>& localAppData)
{
    ConfigFolder folder;
    if (!localAppData || localAppData->empty()) {
        folder.error = std::string("No config folder: ") + kLocalAppDataVariable +
                       " is not set. SimRacingXR keeps its config in %LOCALAPPDATA%\\SimRacingXR\\config "
                       "and never in the working directory.";
        return folder;
    }
    if (!localAppData->is_absolute()) {
        folder.error = std::string("No config folder: ") + kLocalAppDataVariable + " is \"" + pathToUtf8(*localAppData) +
                       "\", which is not an absolute path. SimRacingXR never resolves its config folder "
                       "against the working directory.";
        return folder;
    }
    folder.path = (*localAppData / kAppFolderName / kConfigFolderName).lexically_normal();
    folder.ok = true;
    return folder;
}

ConfigFolder resolveConfigFolder(const EnvironmentLookup& env)
{
    std::optional<fs::path> localAppData;
    if (env) {
        if (const std::optional<std::string> value = env(kLocalAppDataVariable)) {
            localAppData = fromUtf8(*value);
        }
    }
    return resolveConfigFolder(localAppData);
}

ConfigFolder resolveConfigFolderFromSystem()
{
    std::optional<fs::path> localAppData;
#if defined(_WIN32)
    wchar_t* value = nullptr;
    std::size_t length = 0;
    if (_wdupenv_s(&value, &length, L"LOCALAPPDATA") == 0 && value != nullptr) {
        localAppData = fs::path(value);
        std::free(value);
    }
#else
    if (const char* value = std::getenv(kLocalAppDataVariable)) {
        localAppData = fromUtf8(value);
    }
#endif
    return resolveConfigFolder(localAppData);
}

fs::path configFile(const ConfigFolder& folder, std::string_view fileName)
{
    return folder.path / fromUtf8(std::string(fileName));
}

}  // namespace srxr::config
