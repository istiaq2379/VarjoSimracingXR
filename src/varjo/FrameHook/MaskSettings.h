#pragma once

// MaskSettings: what the layer does with the game's frames, and the hard-coded test
// box of build step 3 (M3, IT-03). Plain C++17 with no OpenXR or platform headers, so
// it is unit-tested anywhere.
//
// BOOTSTRAP ONLY, like bootstrapFrameHookSettings. The plan puts these values in
// pipeline.json (the render route), games.json (on or off per game) and rig.json (the
// mask primitives), read through ConfigLoader and checked against their schemas
// (SR-14, IF-06). None of those exists yet, so until they do the layer reads a small
// key = value file and environment variables, once, when the game creates its OpenXR
// instance. Nothing here is a tunable number in code: every value below has a
// documented default and can be changed on the rig without a rebuild.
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
//   box_size_m        full width, height, depth in metres, > 0  (default 0.6, 0.35, 0.4)
//   box_rotation_deg  yaw, pitch, roll in degrees               (default 0, 0, 0)
//   force_alpha_one   true | false                              (default true)
//   near_m, far_m     projection planes in metres, 0 < near < far (default 0.05, 100)
//   pose_match_mm, pose_match_deg  > 0: drawn and submitted views count as the same within
//                     these, else "pose mismatch" in the mask summary (default 1, 0.1)
// Environment variables are applied together and then checked once (near_m < far_m);
// if that check fails, all of them are refused.

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr
{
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

// Defaults, then fileText (when it has a value; filePathForLog only names it in the
// log), then the SRXR_MASK_* variables env returns.
MaskSettingsLoad loadMaskSettings(const std::optional<std::string>& fileText, const std::string& filePathForLog, const EnvironmentLookup& env);

// The same with the real file (%LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg; no file
// on other platforms or without LOCALAPPDATA) and the process environment.
MaskSettingsLoad loadMaskSettingsFromSystem();

// One line with every value, for the log.
std::string describeMaskSettings(const MaskSettings& settings);
}  // namespace srxr
