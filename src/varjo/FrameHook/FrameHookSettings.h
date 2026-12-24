#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>

#include "MaskRenderer.h"
#include "MaskSettings.h"
#include "RigMasks.h"

namespace srxr
{
// Settings the frame hook reads once, when the game's OpenXR instance is created.
struct FrameHookSettings {
    std::filesystem::path logFile;  // the layer's text log, truncated at each instance creation; empty: no log
    uint32_t logQueueLines = 0;     // lines queued for the log writer before new ones are dropped
    int64_t timingWindowNs = 0;     // predicted display time one timing summary covers
    uint32_t timingCapacityFrames = 0;  // frames stored per timing window; a full window closes early

    // Called once when the game's instance is created: the layer mode and the test box
    // (MaskSettings.h). Empty: mode passthrough, no settings lines in the log, which is
    // M2's behaviour and what a test gets unless it sets one.
    std::function<MaskSettingsLoad()> loadMaskSettings;
    // Makes the mask renderer at session start in mode mask. Empty, or one that returns
    // nullptr: masking is unavailable and frames pass through (UT-15 puts a fake here).
    MaskRendererFactory makeMaskRenderer;

    // Live reload of the test box in mode mask (MaskSettingsWatcher.h): called once when
    // masking is configured, for the file and environment to watch. Empty: no live
    // reload, the box stays as loadMaskSettings gave it (what a test gets unless it sets one).
    // The period is MaskSettings::liveReloadMs (key live_reload_ms, 0 = off).
    std::function<MaskSettingsFile()> maskSettingsFile;
    // At most one "Mask box now" log line per this many nanoseconds while the box changes
    // (plus the last value once it is steady this long); 0 logs every change.
    int64_t maskReloadLogIntervalNs = 0;
    // The masks (M4): called once when masking is configured, for where rig.json lives
    // (RigMasks.h). The masks then come from rig.json, live: a RigMaskWatcher reloads it
    // every live_reload_ms, and test-mask.cfg's box_* keys are ignored. Empty, or a
    // source that is not available (no config folder): the M3 test box from the mask
    // settings, with its live box (what a test gets unless it sets one).
    std::function<RigMaskSource()> rigMaskSource;
    // A new mask mesh (rig.json changed) goes to the GPU in steps of at most this many
    // bytes, one step at the first mask draw of a frame, into buffers the draws don't
    // use; the draws switch to it when it is all in. Bounds the frame-path cost of an
    // edit (SR-07: layer CPU 0.3 ms): the largest mesh the cap allows (65536 vertices,
    // 393216 indices, about 2.6 MB) takes about ten frames at 256 KiB. 0: all in one
    // frame (what a test gets unless it sets one).
    uint32_t maskUploadBytesPerFrame = 0;
    // true: the watchers poll on their own threads every live_reload_ms. false: no thread;
    // FrameHookLayer::pollMaskSettings() and pollRigMasks() run one check (unit tests: no sleeps, the
    // layer's injected clock).
    bool maskWatcherThread = true;
};

// BOOTSTRAP ONLY. ConfigLoader and diagnostics.json don't exist yet (build step 2).
// Until they do, these values stand in for diagnostics.json: the log goes to
// %LOCALAPPDATA%\SimRacingXR\logs\SimRacingXR_Layer.log (the system temp folder
// when LOCALAPPDATA is unset, and on other platforms; no log if neither exists,
// never the working directory), and timing is summarised
// once a second, the plan's diagnostics row rate. Replace with values read
// through IF-06 once frontend-dev's ConfigLoader lands.
// The mask settings come from loadMaskSettingsFromSystem (MaskSettings.h), the live
// reload watches systemMaskSettingsFile with one box log line a second at most, and
// the renderer comes from makeD3D11MaskRenderer (nullptr off Windows), and the masks
// from rig.json in the config folder (systemRigMaskSource).
FrameHookSettings bootstrapFrameHookSettings();
}  // namespace srxr
