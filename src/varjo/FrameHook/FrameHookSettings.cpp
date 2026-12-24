#include "FrameHookSettings.h"

#include "D3D11MaskRenderer.h"

#include <cstdlib>
#include <system_error>

namespace srxr
{
namespace
{
std::filesystem::path localAppDataOrTemp()
{
#if defined(_WIN32)
    wchar_t* value = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&value, &length, L"LOCALAPPDATA") == 0 && value != nullptr) {
        std::filesystem::path path(value);
        std::free(value);
        if (!path.empty()) {
            return path;
        }
    }
#endif
    // Never fall back to the working directory: inside a game that is the game's own folder.
    std::error_code error;
    std::filesystem::path temp = std::filesystem::temp_directory_path(error);
    return error ? std::filesystem::path() : temp;
}
}  // namespace

FrameHookSettings bootstrapFrameHookSettings()
{
    FrameHookSettings settings;
    const std::filesystem::path base = localAppDataOrTemp();
    if (!base.empty()) {  // empty: no log at all
        settings.logFile = base / "SimRacingXR" / "logs" / "SimRacingXR_Layer.log";
    }
    settings.logQueueLines = 64;              // 64 s of one-a-second summaries if the disk stalls
    settings.timingWindowNs = 1000000000;     // one summary a second
    settings.timingCapacityFrames = 256;      // covers a 1 s window up to 256 Hz
    settings.loadMaskSettings = &loadMaskSettingsFromSystem;
    settings.makeMaskRenderer = &makeD3D11MaskRenderer;
    settings.maskSettingsFile = &systemMaskSettingsFile;
    settings.maskReloadLogIntervalNs = 1000000000;  // one box line a second while a slider moves
    settings.rigMaskSource = &systemRigMaskSource;
    settings.maskUploadBytesPerFrame = 256 * 1024;  // a cap-sized mesh in about ten frames
    settings.maskWatcherThread = true;
    return settings;
}
}  // namespace srxr
