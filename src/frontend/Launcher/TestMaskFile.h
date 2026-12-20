// TestMaskFile: the launcher's side of the layer's test mask file (milestone M3, build
// step 3; SR-14, IF-08 in its bootstrap form, IT-03). Owner: frontend-dev.
//
// Portable C++17 with no ImGui or platform headers, so unit-tester can test it on any
// compiler. The "Test mask (M3)" panel of SimRacingXR_Launcher uses it to read
// %LOCALAPPDATA%\SimRacingXR\config\test-mask.cfg, change the keys the panel manages,
// and write the file back atomically while the game runs.
//
// The file format belongs to the layer (src/varjo/FrameHook/MaskSettings.h): one
// "key = value" per line, '#' starts a comment, a UTF-8 byte order mark on line 1 is
// allowed, keys are lower case, a key given twice takes the last value, and the layer
// refuses the whole file when any line is bad. The layer picks up box_center_m,
// box_size_m and box_rotation_deg while the game runs (within about 250 ms); the other
// keys, mode included, need a game restart.
//
// The panel manages four keys: mode, box_center_m, box_size_m, box_rotation_deg. Every
// other line (comments, blank lines, the layer's other keys) is kept as it is.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::testmask {

// ---- The values ------------------------------------------------------------------

// The layer's mode key (MaskSettings.h LayerMode). Needs a game restart.
enum class Mode { Off, PassThrough, Mask };
const char* toString(Mode mode);  // "off", "passthrough", "mask": the file's words
bool parseMode(std::string_view text, Mode& mode);

// The four keys the panel writes, in the file's units.
struct BoxValues {
    Mode mode = Mode::PassThrough;
    float centerM[3] = {0.0f, 0.0f, 0.0f};       // box_center_m: x, y, z in metres
    float sizeM[3] = {0.0f, 0.0f, 0.0f};         // box_size_m: full width, height, depth in metres, each > 0
    float rotationDeg[3] = {0.0f, 0.0f, 0.0f};   // box_rotation_deg: yaw (about +Y), pitch (about +X), roll (about +Z)
};
bool operator==(const BoxValues& a, const BoxValues& b);
bool operator!=(const BoxValues& a, const BoxValues& b);

// ---- The hole size model -----------------------------------------------------------
//
// The panel shows a base size per axis (width, height, depth) and one uniform "hole
// size" factor. The file gets only their product, box_size_m = base x scale, so the
// layer needs nothing new and the file stays the one source of truth: when the panel
// reads the file, the base is the size found there and the factor starts at 100 %.

struct PanelState {
    Mode mode = Mode::PassThrough;
    float centerM[3] = {0.0f, 0.0f, 0.0f};
    float baseSizeM[3] = {0.0f, 0.0f, 0.0f};
    float scalePercent = 100.0f;
    float rotationDeg[3] = {0.0f, 0.0f, 0.0f};  // yaw, pitch, roll

    // The values to write: sizeM = baseSizeM x scalePercent / 100.
    BoxValues toValues() const;
    // Base = values.sizeM, factor 100 %.
    static PanelState fromValues(const BoxValues& values);
};

// The layer refuses a whole file whose box_size_m has a value above its limit
// (MaskSettings.h kMaxMaskBoxSizeM, 5 m), so the launcher never writes one: each size
// above maxSizeM is set to maxSizeM. maxSizeM is launcher.json's
// testMaskPanel.maxBoxSizeM; 0 or less means no limit. Returns true when a size was
// clamped.
bool clampBoxSize(BoxValues& values, float maxSizeM);

// ---- Keys ----------------------------------------------------------------------

inline constexpr const char* kFileName = "test-mask.cfg";
inline constexpr const char* kKeyMode = "mode";
inline constexpr const char* kKeyCenter = "box_center_m";
inline constexpr const char* kKeySize = "box_size_m";
inline constexpr const char* kKeyRotation = "box_rotation_deg";

// One of the four keys above.
bool isManagedKey(std::string_view key);
// A key the layer knows, as of this launcher (MaskSettings.cpp kKeys: mode, box_anchor,
// box_center_m, box_size_m, box_rotation_deg, force_alpha_one, near_m, far_m,
// pose_match_mm, pose_match_deg, live_reload_ms). The layer refuses a file with a key it
// doesn't know; the launcher only warns, since a newer layer may know more keys.
bool isLayerKey(std::string_view key);

// <dataRoot>\SimRacingXR\config\test-mask.cfg, lexically normal; empty when dataRoot is.
std::filesystem::path testMaskFilePath(const std::filesystem::path& dataRoot);

// ---- Reading -----------------------------------------------------------------------

struct ParseResult {
    bool ok = false;
    BoxValues values;   // the file's values over the defaults given; the defaults when !ok
    std::string error;  // "line N: ...", naming the field; empty when ok
    std::vector<std::string> warnings;  // "line N: ..." for each key isLayerKey doesn't know (kept, not refused)
};

// Reads the text as the layer does. Refused (ok false): a line that isn't blank or a
// comment and has no '=', and a bad value for one of the four managed keys (box_size_m
// needs three numbers > 0, and each at most maxSizeM when maxSizeM > 0, as the layer
// refuses a bigger one). A key isLayerKey doesn't know is a warning, not a refusal:
// the file is still merged into and the line kept. Values of the layer's other keys
// are left for the layer to check.
ParseResult parseTestMaskText(std::string_view text, const BoxValues& defaults, float maxSizeM = 0.0f);

// ---- Writing -----------------------------------------------------------------------

// A number as the file writes it: '.' as the decimal point whatever the locale, at most
// `decimals` digits after it (rounded), trailing zeros dropped, never "-0".
std::string formatNumber(float value, int decimals);
// "x, y, z", each with formatNumber.
std::string formatTriple(const float (&values)[3], int decimals);
// The value text written for each managed key: metres to 0.1 mm (4 decimals), degrees
// to 0.01 (2 decimals).
std::string managedValueText(std::string_view key, const BoxValues& values);

// The current text with every line of a managed key rewritten as "key = value" (a
// trailing comment on that line is kept; a key given twice gets the value on every
// line) and the managed keys it lacks appended at the end, in the order mode,
// box_center_m, box_size_m, box_rotation_deg. Everything else is kept byte for byte,
// a byte order mark included. Appended lines use "\r\n" when the text has any, else
// "\n". Empty text gives newFileText(values).
std::string mergeTestMaskText(std::string_view current, const BoxValues& values);

// A new file: a comment header saying who writes it, then the four keys.
std::string newFileText(const BoxValues& values);

// ---- Throttle ------------------------------------------------------------------------

// When to write while a slider is dragged: at most once per interval while editing,
// and at once when the edit ends (the slider is released). Times are milliseconds on
// a steady clock. The interval is launcher.json's testMaskPanel.writeIntervalMs; 0
// (the default until it is set) writes at every change. A failed write stays pending
// and is tried again once the interval has passed, editing or not, so a write that
// fails on release is not lost and a lasting failure is tried at most once per
// interval.
class WriteThrottle {
public:
    explicit WriteThrottle(std::int64_t intervalMs = 0) : intervalMs_(intervalMs) {}

    void setInterval(std::int64_t intervalMs) { intervalMs_ = intervalMs; }
    std::int64_t interval() const { return intervalMs_; }

    // A value changed and is not written yet.
    void changed() { pending_ = true; }
    bool pending() const { return pending_; }

    // True when a change is pending and either the edit has ended (editing false) or
    // nothing was written yet, or at least the interval has passed since the last write.
    bool shouldWrite(std::int64_t nowMs, bool editing) const;

    // A write succeeded at nowMs: the change is no longer pending.
    void written(std::int64_t nowMs);
    // A write failed at nowMs: the change stays pending, tried again after the interval.
    void failed(std::int64_t nowMs);
    bool lastFailed() const { return lastFailed_; }

    // Drops a pending change without writing (e.g. the file was read again).
    void discard()
    {
        pending_ = false;
        lastFailed_ = false;
    }

private:
    std::int64_t intervalMs_;
    bool pending_ = false;
    std::optional<std::int64_t> lastWriteMs_;
    bool lastFailed_ = false;
};

// ---- Files (std::filesystem, with a seam for the atomic replace) ----------------------

// Replaces `to` with `from` in one step, `to` existing or not. Windows uses
// MoveFileExW(MOVEFILE_REPLACE_EXISTING), retried on a sharing violation while the layer
// reads the file (WinUtil.h replaceFile); the default below,
// std::filesystem::rename, does the same on POSIX and is what the tests use.
using ReplaceFileFn = std::function<bool(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error)>;
bool replaceFileStd(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error);

struct LoadResult {
    bool exists = false;  // false: no file (the layer uses its defaults); ok is true then
    bool ok = false;      // read and parsed
    BoxValues values;     // the file's values over the defaults; the defaults when !ok or !exists
    std::string error;    // why it can't be read or parsed
    std::vector<std::string> warnings;  // ParseResult::warnings
};
// maxSizeM as for parseTestMaskText.
LoadResult loadTestMaskFile(const std::filesystem::path& file, const BoxValues& defaults, float maxSizeM = 0.0f);

// Writes `text` next to `file` as "<file>.tmp" and replaces `file` with it, creating
// the folder when it is missing. The temp file is removed when the replace fails.
bool writeFileAtomic(const std::filesystem::path& file, const std::string& text, const ReplaceFileFn& replace, std::string& error);

struct WriteResult {
    bool ok = false;
    bool replacedUnreadable = false;   // the file didn't parse: it was kept as backup and a new one written
    bool sizeClamped = false;          // a size was above maxSizeM and was written as maxSizeM
    std::filesystem::path backup;      // "<file>.bak" when replacedUnreadable
    std::string error;
};

// Reads the file as it is now (so changes made in an editor meanwhile are kept), merges
// the values into it with mergeTestMaskText and writes it with writeFileAtomic. A file
// that doesn't parse (parseTestMaskText) is not merged into, since the layer would
// still refuse it: it is copied to "<file>.bak" and replaced by newFileText(values).
// A file that exists but can't be read is left alone (ok false).
// The values are first clamped with clampBoxSize(maxSizeM), and maxSizeM is passed to
// parseTestMaskText for the check of the current file.
WriteResult writeTestMaskFile(const std::filesystem::path& file, const BoxValues& values, const ReplaceFileFn& replace,
                              float maxSizeM = 0.0f);

}  // namespace srxr::frontend::testmask
