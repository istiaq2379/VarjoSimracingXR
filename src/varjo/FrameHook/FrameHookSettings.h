#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>

#include "MaskSwitchWatcher.h"
#include "ModulePin.h"
#include "RecenterWatcher.h"

namespace srxr
{
// Settings the frame hook reads once, when the game's OpenXR instance is created.
struct FrameHookSettings {
    std::filesystem::path logFile;  // the layer's text log, truncated at each instance creation; empty: no log
    uint32_t logQueueLines = 0;     // lines queued for the log writer before new ones are dropped
    int64_t timingWindowNs = 0;     // predicted display time one timing summary covers
    uint32_t timingCapacityFrames = 0;  // frames stored per timing window; a full window closes early

    // The launcher's recenter requests (RecenterWatcher.h): called once when the game's
    // instance is created, for the request file to watch. Empty, or one without a stamp
    // function: no recenter (what a test gets unless it sets one).
    std::function<RecenterFile()> recenterFile;
    uint32_t recenterPollMs = 0;  // how often that file is checked; 0: recenter off
    // true: the watcher polls on its own thread. false: no thread; a test calls
    // FrameHookLayer::pollRecenter() for one check.
    bool recenterThread = true;

    // The launcher's mask switches (MaskSwitchWatcher.h): called once when the game's
    // instance is created, for the switches file to read and watch. Empty, or one without
    // both functions: every mask on (what a test gets unless it sets one).
    std::function<MaskSwitchesFile()> maskSwitchesFile;
    uint32_t maskSwitchPollMs = 0;  // how often that file is checked; 0: never read, every mask on
    // true: the watcher polls on its own thread. false: no thread; a test calls
    // FrameHookLayer::pollMaskSwitches() for one check.
    bool maskSwitchThread = true;

    // Called before either watcher thread starts; false: neither starts (ModulePin.h).
    // Not called for a watcher without a thread. A test sets its own to make it fail.
    bool (*pinModule)() noexcept = &pinThisModule;
};

// BOOTSTRAP ONLY. ConfigLoader and diagnostics.json don't exist yet (build step 2).
// Until they do, these values stand in for diagnostics.json: the log goes to
// %LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log (the system temp folder
// when LOCALAPPDATA is unset, and on other platforms; no log if neither exists,
// never the working directory), and timing is summarised
// once a second, the plan's diagnostics row rate. Recenter requests come from
// systemRecenterFile (%LOCALAPPDATA%\SimRacingXR\config\recenter.request), checked four
// times a second, and the mask switches from systemMaskSwitchesFile (mask-switches.cfg in
// the same folder), checked as often. Replace with values read
// through IF-06 once frontend-dev's ConfigLoader lands.
FrameHookSettings bootstrapFrameHookSettings();
}  // namespace srxr
