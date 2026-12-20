// RigMaskEditor: the launcher's "Masks (rig.json)" panel without its UI (milestone M4
// "Masks from a rig profile"; SR-14, IF-06, IF-08). Owner: frontend-dev.
//
// Portable C++17 with no ImGui or platform headers, so unit-tester can test it on any
// compiler. LauncherApp draws the panel; everything it decides is here:
//
//  - reading %LOCALAPPDATA%\SimRacingXR\config\rig.json with the layer's own checks
//    (RigFileChecker: parse, the embedded rig.schema.json, checkRigDocument), the
//    embedded default when there is no file;
//  - editing the active rig (RigMaskEditor): which wheel and button box are fitted, each
//    mask's on/off switch, the selected mask's position, tilt, sizes (base x hole size
//    factor, as M3), margin, facets, and its soft edge and real-world overrides, and
//    the rig's soft edge, steps and real-world blend. Every edit is rounded to the
//    file's precision and clamped to rig.schema.json's limits (RigLimits), with a
//    notice naming the field;
//  - writing (writeRigFile): the whole RigConfig through rigToJson, checked again with
//    the layer's checks first, so the launcher never writes a file the layer refuses;
//    atomic replace (testmask::writeFileAtomic); refused when the file changed on disk
//    since the panel read or wrote it (someone edited it), so nothing is overwritten
//    unseen. Comments in the file are lost on rewrite (JsonValue writes none);
//  - "Replace with defaults" for a file that fails to load (keeps "<file>.bak").
//
// The throttle is testmask::WriteThrottle (TestMaskFile.h), as M3.
#pragma once

#include "ConfigLoader.h"
#include "RigConfig.h"
#include "RigMaskPanelConfig.h"
#include "TestMaskFile.h"  // ReplaceFileFn, writeFileAtomic, WriteThrottle

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::rigmask {

// ---- Precision -------------------------------------------------------------------------
//
// What an edit is rounded to before it goes into the config, so the file holds 0.3512,
// not 0.35119999999999996 (rigToJson writes the shortest text that reads back as the
// same double). Values read from the file are kept as they are until edited.

inline constexpr double kMetreStep = 0.0001;  // 0.1 mm
inline constexpr double kDegreeStep = 0.01;   // 0.01 deg
inline constexpr double kShareStep = 0.0001;  // real_world, 0.01 %
inline constexpr double kPercentStep = 0.1;   // hole size factor
// When a value must stay above an exclusive minimum (size_m > 0) or a torus must stay a
// ring, it is kept this far inside: 0.1 mm.
inline constexpr double kInsideStepM = 0.0001;

// value rounded to the nearest multiple of step (step > 0). When 1 / step is a whole
// number it is computed as round(value * n) / n, so 0.35119999 with step 0.0001 gives the
// double nearest 0.3512. Never -0; a value that isn't finite is returned as it is.
double roundTo(double value, double step);

// ---- Masks of the active rig ---------------------------------------------------------------

// A mask of the active rig (owner Rig), its active wheel (Wheel) or its active button
// box (ButtonBox): the index in that owner's masks.
struct MaskRef {
    config::MaskOwner owner = config::MaskOwner::Rig;
    std::size_t mask = 0;
};
bool operator==(const MaskRef& a, const MaskRef& b);
inline bool operator!=(const MaskRef& a, const MaskRef& b) { return !(a == b); }

struct MaskListEntry {
    MaskRef ref;
    std::string ownerId;  // the rig's, wheel's or button box's id
    std::string id;       // the mask's id
    std::string label;    // "<owner word> <owner name or id>: <mask name or id>", e.g. "wheel Wheel 1: Wheel rim"
    config::MaskShape shape = config::MaskShape::Box;
    bool enabled = false;
};

// Every mask of the active rig, then of its active wheel, then of its active button box
// (activeMasks' order, disabled ones included). Empty when the active rig isn't found.
std::vector<MaskListEntry> listMasks(const config::RigConfig& config);

// The mask a ref names in the active rig, or nullptr.
config::MaskConfig* findMask(config::RigConfig& config, const MaskRef& ref);
const config::MaskConfig* findMask(const config::RigConfig& config, const MaskRef& ref);

// The editable sizes of a shape, in slots: box 0 width, 1 height, 2 depth (size_m);
// cylinder 0 radius_m, 1 length_m; torus 0 major_radius_m, 1 minor_radius_m.
int sizeSlotCount(config::MaskShape shape);                    // 3, 2, 2
const char* sizeSlotLabel(config::MaskShape shape, int slot);  // "Width", "Height", "Depth", "Radius", "Length", "Major radius", "Minor radius"; "" outside
bool isRadiusSlot(config::MaskShape shape, int slot);          // slider range radiusCm (cylinder 0, torus 0 and 1), else sizeCm
double sizeSlotM(const config::MaskConfig& mask, int slot);    // 0 outside
void setSizeSlotM(config::MaskConfig& mask, int slot, double metres);  // nothing outside

// Facet counts: cylinder 0 segments; torus 0 major_segments, 1 minor_segments; box none.
int segmentSlotCount(config::MaskShape shape);                    // 0, 1, 2
const char* segmentSlotLabel(config::MaskShape shape, int slot);  // "Facets", "Facets around the axis", "Facets around the tube"; "" outside
int segmentSlot(const config::MaskConfig& mask, int slot);        // 0 outside
void setSegmentSlot(config::MaskConfig& mask, int slot, int count);  // nothing outside

// ---- Clamping to the schema ----------------------------------------------------------------

// Clamps every value of every rig to the schema's limits (position_m, rotation_deg, the
// sizes of each mask's shape, segments, margin_m, soft_m, real_world, edges.soft_m,
// edges.steps, the rig's real_world). A size at or below its exclusive minimum becomes
// min + kInsideStepM. A torus whose minor_radius_m + margin_m + soft edge (its soft_m,
// else the rig's edges.soft_m; 0 when edges.steps is 0) is not below its major_radius_m
// (checkRigDocument would refuse it) gets the margin first: margin_m = major - minor -
// soft - kInsideStepM (at least 0); if that is still no ring, margin 0 and
// minor_radius_m = major - soft - kInsideStepM (at least kInsideStepM); if still none,
// major_radius_m = minor + margin + soft + kInsideStepM. The soft edge itself is not
// changed here. Returns one notice per value changed, naming the field as a JSON
// pointer (for a torus: .../margin_m, .../minor_radius_m, .../major_radius_m), e.g.
//   "/rigs/0/masks/0/size_m/0: 6 is above rig.schema.json's maximum 5; written as 5"
std::vector<std::string> clampToLimits(config::RigConfig& config, const RigLimits& limits);

// ---- The editor ------------------------------------------------------------------------------
//
// Holds the config being edited (what is written), the selected mask and its size model:
// the panel shows a base size per slot and one "hole size" factor, and the mask gets
// sizes = base x factor / 100, rounded to kMetreStep and clamped. Selecting a mask (or
// loading) sets the base to its sizes and the factor to 100 %.
//
// Every setter rounds its value (kMetreStep, kDegreeStep, kShareStep, kPercentStep),
// clamps the whole config with clampToLimits (notices() then holds that edit's notices)
// and returns true when the config changed. A setter for the selected mask does nothing
// (false) with no selection; an axis or slot outside its range likewise.
//
// An edit after which a rig's enabled masks would need more mesh vertices than the
// layer's cap (config::maskMeshVertices > config::kMaxMaskMeshVertices; checkRigDocument
// refuses such a file) is undone: the setter returns false and notices() says why. The
// soft edge setters limit the value so no torus that uses it closes its ring (minor +
// margin + soft stays kInsideStepM below major), with a notice; setRigSoftCm counts
// every torus of the active rig, its wheels and button boxes without its own soft_m,
// setSoftOverrideCm the selected torus.
class RigMaskEditor {
public:
    explicit RigMaskEditor(const RigLimits& limits);

    // Takes a config (read from rig.json, or the default). Keeps the selection when the
    // active rig still has a mask with the same owner and id, else selects the first
    // listed mask (none when there is none). The factor goes back to 100 %. The config is
    // clamped as by any edit (a file that passed the schema needs nothing).
    void load(config::RigConfig config);

    const config::RigConfig& config() const { return config_; }
    const config::RigProfile* activeRig() const { return config_.activeRigProfile(); }
    const RigLimits& limits() const { return limits_; }
    // The notices of the last load or setter call; cleared by the next one.
    const std::vector<std::string>& notices() const { return notices_; }

    // Fitted wheel and button box: an id of the active rig's wheels (button boxes) or
    // nullopt for none. False for an unknown id or no change. A selected mask of the one
    // replaced is dropped and the first listed mask selected.
    bool setActiveWheel(const std::optional<std::string>& id);
    bool setActiveButtonBox(const std::optional<std::string>& id);

    bool setEnabled(const MaskRef& ref, bool enabled);

    // Selects a listed mask: base sizes = its sizes, factor 100 %. False when the ref
    // names no mask.
    bool select(const MaskRef& ref);
    std::optional<MaskRef> selected() const { return selected_; }
    const config::MaskConfig* selectedMask() const;

    // The selected mask. Axes: position x, y, z; rotation in the file's order, 0 yaw,
    // 1 pitch, 2 roll.
    bool setPositionCm(int axis, double cm);
    bool setRotationDeg(int axis, double degrees);
    double baseSizeCm(int slot) const;  // 0 outside the shape's slots or with no selection
    bool setBaseSizeCm(int slot, double cm);
    double scalePercent() const { return scalePercent_; }
    bool setScalePercent(double percent);
    bool setMarginCm(double cm);
    bool setSegments(int slot, int count);
    // nullopt: use the rig's value (the key is left out of the file).
    bool setSoftOverrideCm(std::optional<double> cm);
    bool setBlendOverridePercent(std::optional<double> percent);  // real_world x 100

    // The active rig.
    bool setRigSoftCm(double cm);
    bool setRigSteps(int steps);
    bool setRigBlendPercent(double percent);  // real_world x 100

private:
    config::RigProfile* activeRigMutable();
    config::MaskConfig* selectedMutable();
    void selectFirst();
    void resetSizeModel();
    void applySizes(config::MaskConfig& mask) const;
    bool finish(const config::RigConfig& before);

    RigLimits limits_;
    config::RigConfig config_;
    std::optional<MaskRef> selected_;
    std::array<double, 3> baseM_{};
    double scalePercent_ = 100.0;
    std::vector<std::string> notices_;
};

// ---- Checks, as the layer does them ---------------------------------------------------------

// A ConfigLoader with rig.json registered (embedded schema, embedded default,
// checkRigDocument) and no folder, so it never reads the disk: the same checks the layer
// runs on the file (src/varjo RigMasks, through loadRigConfig).
class RigFileChecker {
public:
    RigFileChecker();

    bool ok() const { return ok_; }                      // false: the embedded schema or default didn't register
    const std::string& error() const { return error_; }  // why not

    // Parse, schema, checkRigDocument. False with the file and field named in error,
    // e.g. "rig.json: /rigs/0/masks/0/size_m/2 (line 21 column 33): must be > 0".
    bool check(std::string_view text, std::string& error) const;
    // check, then rigFromJson.
    bool parse(std::string_view text, config::RigConfig& out, std::string& error) const;

private:
    config::ConfigLoader loader_;
    bool ok_ = false;
    std::string error_;
};

struct Serialised {
    bool ok = false;
    std::string text;   // rigToJson(config), when ok
    std::string error;  // the check that refused it
};

// rigToJson(config), checked with checker.check; refused (ok false) when the layer
// would refuse it.
Serialised serialiseRig(const config::RigConfig& config, const RigFileChecker& checker);

// True when the text has a // or /* comment outside strings (lost when the panel
// rewrites the file).
bool hasJsonComments(std::string_view text);

// What the layer will make of the config, as warnings for the panel: activeMasks'
// problems (a mask left out after its margin). A torus whose soft edge would close its
// ring can't occur any more: checkRigDocument refuses it and the editor prevents it.
std::vector<std::string> layerWarnings(const config::RigConfig& config);

// ---- Files ---------------------------------------------------------------------------------

enum class FileState {
    Missing,     // no rig.json: config is the embedded default (the layer uses it too)
    Loaded,      // read and passed the checks: config is the file's
    Refused,     // read but fails a check: error names the field; config is empty
    Unreadable,  // exists but can't be read: error says why; config is empty
};
const char* toString(FileState state);  // "missing", "loaded", "refused", "unreadable"

struct RigFileRead {
    FileState state = FileState::Unreadable;
    config::RigConfig config;
    std::string text;          // the file's text (Loaded, Refused)
    std::string error;
    bool hasComments = false;  // Loaded: the file has comments (lost at the first write)
};

// Reads rig.json with reader (config::readFileFromDisk in the launcher).
RigFileRead readRigFile(const std::filesystem::path& file, const RigFileChecker& checker,
                        const config::FileReader& reader = config::readFileFromDisk);

// What the panel last read from or wrote to the file.
struct DiskState {
    bool exists = false;
    std::string text;
};

struct RigWriteResult {
    bool ok = false;
    bool conflict = false;  // the file isn't what expected says (changed, created or deleted outside the panel): not written
    bool refused = false;   // the config fails the layer's checks: not written
    std::string text;       // what was written, when ok
    std::string error;
};

// Serialises config (serialiseRig) and, when it passes, writes it with
// testmask::writeFileAtomic(replace). With expected, reads the file first and writes
// only when it is still as expected (same existence and same text); otherwise
// conflict. Without expected, overwrites whatever is there.
RigWriteResult writeRigFile(const std::filesystem::path& file, const config::RigConfig& config, const RigFileChecker& checker,
                            const testmask::ReplaceFileFn& replace, const DiskState* expected,
                            const config::FileReader& reader = config::readFileFromDisk);

struct RigReplaceResult {
    bool ok = false;
    std::filesystem::path backup;  // "<file>.bak" when there was a file to keep
    std::string text;              // the default written, when ok
    std::string error;
};

// Keeps the current file (when there is one) as "<file>.bak" and writes the embedded
// default (config/rig.json as shipped) in its place, both with writeFileAtomic. A file
// that exists but can't be read is left alone (ok false): it can't be kept.
RigReplaceResult replaceRigWithDefaults(const std::filesystem::path& file, const testmask::ReplaceFileFn& replace,
                                        const config::FileReader& reader = config::readFileFromDisk);

}  // namespace srxr::frontend::rigmask
