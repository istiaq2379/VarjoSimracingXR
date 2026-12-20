#pragma once

// MaskSettings: what the layer does with the game's frames, and the hard-coded test
// box of build step 3 (M3, IT-03). Plain C++17 with no OpenXR or platform headers, so
// it is unit-tested anywhere.
//
// BOOTSTRAP ONLY, like bootstrapFrameHookSettings. The plan puts these values in
// pipeline.json (the render route), games.json (on or off per game) and rig.json (the
// mask primitives), read through ConfigLoader and checked against their schemas
// (SR-14, IF-06). None of those exists yet, so until they do the layer reads a small
// key = value file and environment variables when the game creates its OpenXR
// instance. Nothing here is a tunable number in code: every value below has a
// documented default and can be changed on the rig without a rebuild. live_reload_ms
// and the live box's log rate limit (FrameHookSettings::maskReloadLogIntervalNs, set in
// bootstrapFrameHookSettings) are bootstrap settings too and move with the rest in M4.
//
// Live keys: box_center_m, box_size_m and box_rotation_deg are also re-read while the
// game runs (MaskSettingsWatcher.h), so the launcher's sliders move the hole without a
// restart. Every other key is read once, at instance creation; a change to one of them
// in the file is logged as needing a game restart and ignored until then.
//
// Sources, later ones win:
//   1. the defaults below (kDefault* in MaskSettings.cpp, listed in src/varjo/README.md)
//   2. %LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg, if it exists. One "key = value"
//      per line, '#' starts a comment. A file with any bad line is refused as a whole
//      (the defaults stand) and the log names the line and the field.
//   3. environment variables SRXR_MASK_<KEY in capitals>, for example
//      SRXR_MASK_MODE=mask. A bad variable is refused on its own and named in the log.
//
// Keys:
//   mode              off | passthrough | mask                  (default passthrough)
//   box_anchor        reference_space | first_head_pose         (default reference_space)
//   box_center_m      x, y, z in metres, in the anchor's space  (default 0, -0.35, -0.5)
//   box_size_m        full width, height, depth in metres, > 0 and at most
//                     kMaxMaskBoxSizeM (5 m), so a bad file can't cover the view  (default 0.6, 0.35, 0.4)
//   box_rotation_deg  yaw, pitch, roll in degrees               (default 0, 0, 0)
//   force_alpha_one   true | false                              (default true)
//   near_m, far_m     projection planes in metres, 0 < near < far (default 0.05, 100)
//   pose_match_mm, pose_match_deg  > 0: drawn and submitted views count as the same within
//                     these, else "pose mismatch" in the mask summary (default 1, 0.1)
//   live_reload_ms    how often the layer checks the file for a new box while the game
//                     runs, whole milliseconds, 0 = never (live reload off), at most
//                     kMaxLiveReloadMs                           (default 250)
// Environment variables are applied together and then checked once (near_m < far_m);
// if that check fails, all of them are refused.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr
{
// The largest box side the layer accepts, metres (box_size_m). A safety limit, not a
// tunable: larger sizes are refused with the field named, the last good box stays.
constexpr float kMaxMaskBoxSizeM = 5.0f;
// The longest live_reload_ms the layer accepts (10 s).
constexpr uint32_t kMaxLiveReloadMs = 10000;

// What the layer does with the game's frames (FrameHook states, plan Module design).
enum class LayerMode {
    Off,          // step aside: hook nothing at all, not even the timing
    PassThrough,  // M2 behaviour: time the frames, submit them unchanged (the default)
    Mask,         // cut the test box: alpha 0 inside it, submitted with alpha blend
};

// The space the box pose is given in.
enum class BoxAnchor {
    // The space the game locates its views in and submits its projection layer in
    // (iRacing: expected LOCAL, whose origin is the head at the last recentre, -Z
    // forward, +Y up). Recentre in the driving position and the box follows.
    ReferenceSpace,
    // The head pose of the first views the game locates in the session, yaw only (the
    // box stays level). For a game whose reference space is STAGE (origin on the floor).
    FirstHeadPose,
};

struct MaskSettings {
    LayerMode mode = LayerMode::PassThrough;
    BoxAnchor anchor = BoxAnchor::ReferenceSpace;
    float boxCenterM[3] = {0.0f, 0.0f, 0.0f};
    float boxSizeM[3] = {0.0f, 0.0f, 0.0f};   // full sizes, not half extents
    float boxRotationDeg[3] = {0.0f, 0.0f, 0.0f};  // yaw (about +Y), pitch (about +X), roll (about +Z), applied yaw * pitch * roll
    bool forceAlphaOne = true;  // write alpha 1 outside the box first, so a game that writes alpha < 1 shows no passthrough there
    float nearM = 0.0f;
    float farM = 0.0f;
    float poseMatchMm = 0.0f;   // pose mismatch above this position difference, millimetres
    float poseMatchDeg = 0.0f;  // or above this rotation difference, degrees
    uint32_t liveReloadMs = 0;  // file check period while the game runs; 0: no live reload
};

// The documented defaults (see the table above and src/varjo/README.md).
MaskSettings defaultMaskSettings();

const char* toString(LayerMode mode);
const char* toString(BoxAnchor anchor);

// One key and value, as in the file (key in lower case). Returns false and says why in
// error, settings unchanged, when the key is unknown or the value is bad.
bool applyMaskSetting(std::string_view key, std::string_view value, MaskSettings& settings, std::string& error);

// Checks what single values can't: near < far. Returns false and says why.
bool checkMaskSettings(const MaskSettings& settings, std::string& error);

// Parses a whole file. Returns false, settings unchanged, on the first bad line, with
// the line number and the field in error.
bool parseMaskSettingsText(std::string_view text, MaskSettings& settings, std::string& error);

// The result of loading: the settings to use, and lines for the layer log (where the
// values came from, what was refused, the values used).
struct MaskSettingsLoad {
    MaskSettings settings;
    std::vector<std::string> logLines;
};

using EnvironmentLookup = std::function<std::optional<std::string>(const char* name)>;

// The SRXR_MASK_* variables that are set, read once: the live reload re-applies these
// after each file parse, so a variable still wins over the file for its key.
struct MaskEnvironmentValue {
    std::string key;    // as in the file, e.g. box_size_m
    std::string name;   // the variable, e.g. SRXR_MASK_BOX_SIZE_M
    std::string value;
};
using MaskEnvironment = std::vector<MaskEnvironmentValue>;
MaskEnvironment snapshotMaskEnvironment(const EnvironmentLookup& env);

// Defaults, then the file text (refused as a whole on any bad line: false, with the
// line and field in error, settings unchanged), then the variables, applied together
// and checked once as at instance creation (an inconsistent set is ignored as a whole).
// Used by the live reload; no log lines.
bool resolveMaskSettings(std::string_view fileText, const MaskEnvironment& env, MaskSettings& settings, std::string& error);

// The keys read only at instance creation that differ between a and b, comma-separated
// ("mode, near_m"), or empty when none does. The live keys are not compared.
std::string restartKeysChanged(const MaskSettings& a, const MaskSettings& b);

// The file's identity for change detection: any change to either value means re-read.
struct MaskFileStamp {
    int64_t modified = 0;  // last write time, in the file system's own ticks
    uint64_t size = 0;
    bool operator==(const MaskFileStamp& other) const { return modified == other.modified && size == other.size; }
    bool operator!=(const MaskFileStamp& other) const { return !(*this == other); }
};

// The settings file and the environment, as functions, so the live reload is tested
// without files (UT-15, UT-35): a test hands FrameHookSettings::maskSettingsFile its own.
struct MaskSettingsFile {
    std::string pathForLog;                                // names the file in the log
    std::function<std::optional<MaskFileStamp>()> stat;    // nullopt: no file (or no config folder)
    std::function<std::optional<std::string>()> read;      // nullopt: no file, or it can't be opened now
    EnvironmentLookup env;                                 // read once, when the watcher starts
};

// %LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg and the process environment (no file
// on other platforms or without LOCALAPPDATA). Never throws from stat or read.
MaskSettingsFile systemMaskSettingsFile();

// Defaults, then fileText (when it has a value; filePathForLog only names it in the
// log), then the SRXR_MASK_* variables env returns.
MaskSettingsLoad loadMaskSettings(const std::optional<std::string>& fileText, const std::string& filePathForLog, const EnvironmentLookup& env);

// The same with the real file and the process environment (systemMaskSettingsFile).
MaskSettingsLoad loadMaskSettingsFromSystem();

// One line with every value, for the log.
std::string describeMaskSettings(const MaskSettings& settings);
}  // namespace srxr
