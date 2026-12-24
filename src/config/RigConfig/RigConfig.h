// RigConfig: the mask primitives of rig.json (SR-01, SR-14, IF-06; UT-01).
// Owner: frontend-dev. Part of srxr_config (src/config).
//
// Design rule (plan, Module design): saved and loaded without loss. rigToJson writes
// text that rigFromJson reads back into an identical RigConfig (numbers are written
// with the fewest digits that read back as the same double).
//
// The file's shape is schemas/rig.schema.json (descriptions on every field) and
// src/config/README.md. In short: a list of rigs, one active; each rig has its own
// masks, the wheels and button boxes that fit it (each with masks) and which of them
// is fitted now, soft edge settings and a real-world blend. Every mask has an on/off
// switch. What the schema can't say, checkRigDocument checks after it: ids unique in
// their list, active ids that exist, and a torus that stays a ring after its margin.
//
// For the layer (IF-06): loadRigConfig(loader) at game start (and on each change of the file), then
// activeMasks(config) gives the masks to draw, already in MaskGeometry's types
// (src/detection) and inflated by their margin. Portable C++17, never throws; nothing
// here runs per frame.
#pragma once

#include "ConfigLoader.h"
#include "JsonValue.h"
#include "MaskGeometry.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace srxr::config {

inline constexpr const char* kRigFileName = "rig.json";
inline constexpr long long kRigFileVersion = 1;  // the only "version" this code reads (no older format exists)

// The most mesh vertices the masks the layer draws for one rig may need: every enabled
// mask of the rig, its active wheel and its active button box, each a core shell plus
// edges.steps soft rings when its soft edge is above 0 (box 8 vertices a shell, cylinder
// 2 x segments + 2, torus major_segments x minor_segments). The same value as the layer's
// fixed mesh cap, kMaxMaskVertices in src/varjo/FrameHook/LayerMasks.h (whose index cap,
// 6 per vertex, no shape exceeds), so checkRigDocument refuses a file the layer could
// only draw in part, and the launcher never writes one.
inline constexpr unsigned long long kMaxMaskMeshVertices = 65536;

enum class MaskShape { Box, Cylinder, Torus };
const char* toString(MaskShape shape);  // "box", "cylinder", "torus", as in the file

// One mask volume, as written in the file. Only the sizes of its shape are used (and
// written, and compared); the others stay 0.
struct MaskConfig {
    std::string id;
    std::string name;  // empty: not in the file
    bool enabled = false;
    MaskShape shape = MaskShape::Box;
    std::array<double, 3> positionM{};    // rig space, metres
    std::array<double, 3> rotationDeg{};  // yaw (+Y), pitch (+X), roll (+Z), applied yaw * pitch * roll
    // Box
    std::array<double, 3> sizeM{};  // full width, height, depth
    // Cylinder (axis along local +Y)
    double radiusM = 0.0;
    double lengthM = 0.0;  // full length
    int segments = 0;
    // Torus (axis along local +Y)
    double majorRadiusM = 0.0;
    double minorRadiusM = 0.0;
    int majorSegments = 0;
    int minorSegments = 0;

    double marginM = 0.0;
    std::optional<double> softM;      // overrides the rig's edges.soft_m
    std::optional<double> realWorld;  // overrides the rig's real_world
};

struct EdgeConfig {
    double softM = 0.0;  // metres the alpha ramps over, from the mask's edge outwards
    int steps = 0;       // rings in the ramp, 1 to 8
};

// A wheel or a button box.
struct DeviceConfig {
    std::string id;
    std::string name;  // empty: not in the file
    std::vector<MaskConfig> masks;
};

struct RigProfile {
    std::string id;
    std::string name;  // empty: not in the file
    std::optional<std::string> activeWheel;      // null in the file: none
    std::optional<std::string> activeButtonBox;  // null in the file: none
    EdgeConfig edges;
    double realWorld = 0.0;  // 1: only the real world inside a mask, 0.5: half and half
    std::vector<MaskConfig> masks;
    std::vector<DeviceConfig> wheels;
    std::vector<DeviceConfig> buttonBoxes;
};

struct RigConfig {
    std::string schemaRef;  // "$schema" as written; empty: not in the file
    long long version = kRigFileVersion;
    std::string activeRig;
    std::vector<RigProfile> rigs;

    // The rig named by activeRig, or nullptr.
    const RigProfile* activeRigProfile() const;
};

// Equal when everything that is saved is equal (for MaskConfig: the sizes of its
// shape only). UT-01 compares with these.
bool operator==(const MaskConfig& a, const MaskConfig& b);
bool operator==(const EdgeConfig& a, const EdgeConfig& b);
bool operator==(const DeviceConfig& a, const DeviceConfig& b);
bool operator==(const RigProfile& a, const RigProfile& b);
bool operator==(const RigConfig& a, const RigConfig& b);
inline bool operator!=(const MaskConfig& a, const MaskConfig& b) { return !(a == b); }
inline bool operator!=(const RigConfig& a, const RigConfig& b) { return !(a == b); }

// --- Reading and writing ---------------------------------------------------------------

// The checks after the schema: rig ids unique, active_rig names a rig; per rig, wheel
// ids and button box ids unique, active_wheel and active_button_box name one (or are
// null); mask ids unique per rig, wheel and button box; a torus's minor_radius_m +
// margin_m below its major_radius_m, and, when its soft edge (its soft_m, else the rig's
// edges.soft_m) is above 0, minor_radius_m + margin_m + soft edge below it too (the
// layer's outermost soft ring); per rig, the enabled masks of the rig, its active wheel
// and its active button box within kMaxMaskMeshVertices. False with the field named in error, e.g.
//   /rigs/0/wheels/1/id (line 30 column 17): "wheel_1" is used twice (first at /rigs/0/wheels/0/id)
// Registered with ConfigLoader as rig.json's extra check.
bool checkRigDocument(const json::Value& document, std::string& error);

// A RigConfig from a document that passed the schema and checkRigDocument. False with
// the field named in error when it didn't (a field missing or of the wrong type).
bool rigFromJson(const json::Value& document, RigConfig& out, std::string& error);

// The document for a RigConfig, members in the schema's order.
json::Value rigToJsonValue(const RigConfig& config);

// rig.json text for a RigConfig (no comments). rigFromJson(parse(rigToJson(c))) == c.
std::string rigToJson(const RigConfig& config);

// --- With ConfigLoader ------------------------------------------------------------------

// Registers rig.json with the embedded schema (schemas/rig.schema.json), the embedded
// default (config/rig.json) and checkRigDocument.
bool registerRigFile(ConfigLoader& loader, std::string& error);

struct RigLoad {
    bool ok = false;     // config holds a rig config (from the file, the last good one or the default)
    RigConfig config;
    LoadResult load;     // what ConfigLoader did: source, error, log lines
};

// loader.load("rig.json") turned into a RigConfig. Registers rig.json (registerRigFile)
// first if the loader doesn't know it yet.
RigLoad loadRigConfig(ConfigLoader& loader);

// --- The masks to draw ---------------------------------------------------------------------

enum class MaskOwner { Rig, Wheel, ButtonBox };
const char* toString(MaskOwner owner);  // "rig", "wheel", "button box"

// One mask ready for MaskGeometry: the primitive of its shape in rig space, already
// inflated by margin_m (the others are left default), with its effective soft edge and
// real-world share.
struct ActiveMask {
    MaskOwner owner = MaskOwner::Rig;
    std::string ownerId;  // the rig's, wheel's or button box's id
    std::string id;       // the mask's id
    MaskShape shape = MaskShape::Box;
    detection::Box box;            // shape Box
    detection::Cylinder cylinder;  // shape Cylinder
    detection::Torus torus;        // shape Torus
    std::uint32_t segments = 0;       // Cylinder: radial segments
    std::uint32_t majorSegments = 0;  // Torus
    std::uint32_t minorSegments = 0;  // Torus
    float marginM = 0.0f;             // already applied to the primitive; for logs
    float softM = 0.0f;               // the mask's soft_m, else the rig's edges.soft_m
    std::uint32_t edgeSteps = 0;      // the rig's edges.steps
    float realWorld = 0.0f;           // the mask's real_world, else the rig's
};

struct ActiveMasks {
    bool ok = false;       // the active rig was found
    std::string rigId;
    std::vector<ActiveMask> masks;      // enabled rig masks, then the active wheel's, then the active button box's
    std::vector<std::string> problems;  // a mask left out (invalid after its margin), or why !ok
};

// The enabled masks of the active rig, its active wheel and its active button box.
ActiveMasks activeMasks(const RigConfig& config);

// The mesh vertices the layer needs for a rig when it is active: every enabled mask of the
// rig, its active wheel and its active button box, a core shell plus edges.steps soft
// rings each when its soft edge (its soft_m, else edges.soft_m) is above 0. The count
// checkRigDocument holds to kMaxMaskMeshVertices; the launcher refuses an edit beyond it.
std::uint64_t maskMeshVertices(const RigProfile& rig);

// One line for the log, e.g. "rig rig_a/test_box box centre (0, -0.35, -0.5) m ...".
std::string describe(const ActiveMask& mask);

}  // namespace srxr::config
