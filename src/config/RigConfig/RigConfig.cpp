// RigConfig: the mask primitives of rig.json (SR-01, SR-14, IF-06; UT-01).
#include "RigConfig.h"

#include "EmbeddedConfig.h"
#include "JsonSchema.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>
#include <utility>

namespace srxr::config {

namespace det = srxr::detection;

const char* toString(MaskShape shape)
{
    switch (shape) {
    case MaskShape::Box: return "box";
    case MaskShape::Cylinder: return "cylinder";
    case MaskShape::Torus: return "torus";
    }
    return "?";
}

const char* toString(MaskOwner owner)
{
    switch (owner) {
    case MaskOwner::Rig: return "rig";
    case MaskOwner::Wheel: return "wheel";
    case MaskOwner::ButtonBox: return "button box";
    }
    return "?";
}

const RigProfile* RigConfig::activeRigProfile() const
{
    for (const RigProfile& rig : rigs) {
        if (rig.id == activeRig) {
            return &rig;
        }
    }
    return nullptr;
}

// --- Equality ------------------------------------------------------------------------------

bool operator==(const MaskConfig& a, const MaskConfig& b)
{
    if (a.id != b.id || a.name != b.name || a.enabled != b.enabled || a.shape != b.shape ||
        a.positionM != b.positionM || a.rotationDeg != b.rotationDeg || a.marginM != b.marginM ||
        a.softM != b.softM || a.realWorld != b.realWorld) {
        return false;
    }
    switch (a.shape) {
    case MaskShape::Box: return a.sizeM == b.sizeM;
    case MaskShape::Cylinder: return a.radiusM == b.radiusM && a.lengthM == b.lengthM && a.segments == b.segments;
    case MaskShape::Torus:
        return a.majorRadiusM == b.majorRadiusM && a.minorRadiusM == b.minorRadiusM &&
               a.majorSegments == b.majorSegments && a.minorSegments == b.minorSegments;
    }
    return false;
}

bool operator==(const EdgeConfig& a, const EdgeConfig& b) { return a.softM == b.softM && a.steps == b.steps; }

bool operator==(const DeviceConfig& a, const DeviceConfig& b)
{
    return a.id == b.id && a.name == b.name && a.masks == b.masks;
}

bool operator==(const RigProfile& a, const RigProfile& b)
{
    return a.id == b.id && a.name == b.name && a.activeWheel == b.activeWheel &&
           a.activeButtonBox == b.activeButtonBox && a.edges == b.edges && a.realWorld == b.realWorld &&
           a.masks == b.masks && a.wheels == b.wheels && a.buttonBoxes == b.buttonBoxes;
}

bool operator==(const RigConfig& a, const RigConfig& b)
{
    return a.schemaRef == b.schemaRef && a.version == b.version && a.activeRig == b.activeRig && a.rigs == b.rigs;
}

// --- Checks after the schema -------------------------------------------------------------------

namespace {

const json::Value* member(const json::Value& object, const char* name)
{
    return object.type == json::Type::Object ? object.find(name) : nullptr;
}

const std::vector<json::Value>* arrayMember(const json::Value& object, const char* name)
{
    const json::Value* v = member(object, name);
    return (v != nullptr && v->type == json::Type::Array) ? &v->items : nullptr;
}

// Ids of the objects in object[listName] must be unique.
bool uniqueIds(const json::Value& object, const std::string& objectPtr, const char* listName, std::string& error)
{
    const std::vector<json::Value>* list = arrayMember(object, listName);
    if (list == nullptr) {
        return true;
    }
    const std::string listPtr = json::appendPointer(objectPtr, listName);
    for (std::size_t k = 0; k < list->size(); ++k) {
        const json::Value* id = member((*list)[k], "id");
        if (id == nullptr || id->type != json::Type::String) {
            continue;
        }
        for (std::size_t j = 0; j < k; ++j) {
            const json::Value* earlier = member((*list)[j], "id");
            if (earlier != nullptr && earlier->type == json::Type::String && earlier->text == id->text) {
                error = json::describeField(json::appendPointer(json::appendPointer(listPtr, k), "id"), *id,
                                            "\"" + id->text + "\" is used twice (first at " +
                                                json::appendPointer(json::appendPointer(listPtr, j), "id") + ")");
                return false;
            }
        }
    }
    return true;
}

// object[field], a string or null, must be null or one of the ids in object[listName].
bool namesAnId(const json::Value& object, const std::string& objectPtr, const char* field, const char* listName,
               std::string& error)
{
    const json::Value* v = member(object, field);
    if (v == nullptr || v->type != json::Type::String) {
        return true;  // null (none), or the schema already refused it
    }
    std::string known;
    if (const std::vector<json::Value>* list = arrayMember(object, listName)) {
        for (const json::Value& item : *list) {
            const json::Value* id = member(item, "id");
            if (id != nullptr && id->type == json::Type::String) {
                if (id->text == v->text) {
                    return true;
                }
                known += (known.empty() ? "" : ", ") + id->text;
            }
        }
    }
    error = json::describeField(json::appendPointer(objectPtr, field), *v,
                                "\"" + v->text + "\" is not the id of one of " + listName +
                                    (known.empty() ? std::string(" (there are none)") : " (" + known + ")"));
    return false;
}

double numberOr(const json::Value& object, const char* name, double fallback)
{
    const json::Value* v = member(object, name);
    return (v != nullptr && v->type == json::Type::Number) ? v->number : fallback;
}

// A mask's soft edge: its own soft_m, else the rig's edges.soft_m.
double effectiveSoft(const json::Value& mask, double rigSoft)
{
    return numberOr(mask, "soft_m", rigSoft);
}

// Mask ids unique in owner["masks"]; every torus still a ring after its margin and, when it
// has a soft edge, after its outermost soft ring (margin_m + soft edge), as the layer
// builds it (LayerMasks buildMaskMesh, in float: the same sums are checked in float too).
bool checkMasks(const json::Value& owner, const std::string& ownerPtr, double rigSoft, long long rigSteps, std::string& error)
{
    if (!uniqueIds(owner, ownerPtr, "masks", error)) {
        return false;
    }
    const std::vector<json::Value>* masks = arrayMember(owner, "masks");
    if (masks == nullptr) {
        return true;
    }
    for (std::size_t k = 0; k < masks->size(); ++k) {
        const json::Value& mask = (*masks)[k];
        const json::Value* shape = member(mask, "shape");
        if (shape == nullptr || shape->type != json::Type::String || shape->text != "torus") {
            continue;
        }
        const double major = numberOr(mask, "major_radius_m", 0.0);
        const double minor = numberOr(mask, "minor_radius_m", 0.0);
        const double margin = numberOr(mask, "margin_m", 0.0);
        const double soft = rigSteps > 0 ? std::max(0.0, effectiveSoft(mask, rigSoft)) : 0.0;
        const float steps = static_cast<float>(rigSteps > 0 ? rigSteps : 1);
        const float outerF = static_cast<float>(margin) + static_cast<float>(soft) * steps / steps;
        const bool coreRing = minor + margin < major && static_cast<float>(minor) + static_cast<float>(margin) < static_cast<float>(major);
        const bool softRing = soft <= 0.0 ||
                              (minor + margin + soft < major && static_cast<float>(minor) + outerF < static_cast<float>(major));
        if (!coreRing || !softRing) {
            const std::string maskPtr = json::appendPointer(json::appendPointer(ownerPtr, "masks"), k);
            const json::Value* at = member(mask, "minor_radius_m");
            const std::string what =
                !coreRing ? "minor_radius_m + margin_m (" + json::formatNumber(minor + margin) + ") must be less than major_radius_m (" +
                                json::formatNumber(major) + "), or the ring closes up"
                          : "minor_radius_m + margin_m + soft edge (" + json::formatNumber(minor) + " + " + json::formatNumber(margin) +
                                " + " + json::formatNumber(soft) + (member(mask, "soft_m") != nullptr ? " soft_m" : " edges.soft_m") +
                                ") must be less than major_radius_m (" + json::formatNumber(major) +
                                "), or the outer soft ring closes up and the layer can't draw the mask";
            error = json::describeField(json::appendPointer(maskPtr, "minor_radius_m"), at != nullptr ? *at : mask, what);
            return false;
        }
    }
    return true;
}

// Vertices of one shell of a mask, as MaskGeometry builds it (0 for an unknown shape).
std::uint64_t shellVertices(const json::Value& mask)
{
    const json::Value* shape = member(mask, "shape");
    if (shape == nullptr || shape->type != json::Type::String) {
        return 0;
    }
    auto count = [&](const char* name) {
        const double n = numberOr(mask, name, 0.0);
        return n > 0.0 && n < 1.0e6 ? static_cast<std::uint32_t>(n) : 0u;
    };
    if (shape->text == "box") {
        return det::boxMeshSize().vertices;
    }
    if (shape->text == "cylinder") {
        return det::cylinderMeshSize(count("segments")).vertices;
    }
    if (shape->text == "torus") {
        return det::torusMeshSize(count("major_segments"), count("minor_segments")).vertices;
    }
    return 0;
}

// The enabled masks of a rig, its active wheel and its active button box (what the layer
// draws when the rig is active) fit the layer's mesh cap, kMaxMaskMeshVertices. Each
// mask is its core shell plus edges.steps soft rings when its soft edge is above 0.
bool checkMeshSize(const json::Value& rig, const std::string& rigPtr, double rigSoft, long long rigSteps, std::string& error)
{
    std::uint64_t total = 0;
    auto add = [&](const json::Value& owner, const std::string& ownerPtr) {
        const std::vector<json::Value>* masks = arrayMember(owner, "masks");
        if (masks == nullptr) {
            return true;
        }
        for (std::size_t k = 0; k < masks->size(); ++k) {
            const json::Value& mask = (*masks)[k];
            const json::Value* enabled = member(mask, "enabled");
            if (enabled == nullptr || enabled->type != json::Type::Bool || !enabled->boolean) {
                continue;
            }
            const double soft = effectiveSoft(mask, rigSoft);
            const std::uint64_t shells = 1u + (soft > 0.0 && rigSteps > 0 ? static_cast<std::uint64_t>(rigSteps) : 0u);
            total += shells * shellVertices(mask);
            if (total > kMaxMaskMeshVertices) {
                const std::string maskPtr = json::appendPointer(json::appendPointer(ownerPtr, "masks"), k);
                error = json::describeField(maskPtr, mask,
                                            "the enabled masks up to this one need " + std::to_string(total) +
                                                " mesh vertices (with their soft rings), more than the layer's cap of " +
                                                std::to_string(kMaxMaskMeshVertices) +
                                                "; turn masks off, or lower segments or edges.steps");
                return false;
            }
        }
        return true;
    };
    if (!add(rig, rigPtr)) {
        return false;
    }
    for (const auto& [listName, activeName] : {std::pair<const char*, const char*>{"wheels", "active_wheel"},
                                               std::pair<const char*, const char*>{"button_boxes", "active_button_box"}}) {
        const json::Value* active = member(rig, activeName);
        const std::vector<json::Value>* devices = arrayMember(rig, listName);
        if (active == nullptr || active->type != json::Type::String || devices == nullptr) {
            continue;
        }
        for (std::size_t d = 0; d < devices->size(); ++d) {
            const json::Value* id = member((*devices)[d], "id");
            if (id != nullptr && id->type == json::Type::String && id->text == active->text) {
                if (!add((*devices)[d], json::appendPointer(json::appendPointer(rigPtr, listName), d))) {
                    return false;
                }
            }
        }
    }
    return true;
}

}  // namespace

bool checkRigDocument(const json::Value& document, std::string& error)
{
    if (!uniqueIds(document, "", "rigs", error) || !namesAnId(document, "", "active_rig", "rigs", error)) {
        return false;
    }
    const std::vector<json::Value>* rigs = arrayMember(document, "rigs");
    if (rigs == nullptr) {
        return true;
    }
    for (std::size_t r = 0; r < rigs->size(); ++r) {
        const json::Value& rig = (*rigs)[r];
        const std::string rigPtr = json::appendPointer(std::string("/rigs"), r);
        if (!uniqueIds(rig, rigPtr, "wheels", error) || !uniqueIds(rig, rigPtr, "button_boxes", error) ||
            !namesAnId(rig, rigPtr, "active_wheel", "wheels", error) ||
            !namesAnId(rig, rigPtr, "active_button_box", "button_boxes", error)) {
            return false;
        }
        double rigSoft = 0.0;
        long long rigSteps = 0;
        if (const json::Value* edges = member(rig, "edges")) {
            rigSoft = numberOr(*edges, "soft_m", 0.0);
            rigSteps = static_cast<long long>(numberOr(*edges, "steps", 0.0));
        }
        if (!checkMasks(rig, rigPtr, rigSoft, rigSteps, error)) {
            return false;
        }
        for (const char* listName : {"wheels", "button_boxes"}) {
            const std::vector<json::Value>* devices = arrayMember(rig, listName);
            if (devices == nullptr) {
                continue;
            }
            for (std::size_t d = 0; d < devices->size(); ++d) {
                const std::string devicePtr = json::appendPointer(json::appendPointer(rigPtr, listName), d);
                if (!checkMasks((*devices)[d], devicePtr, rigSoft, rigSteps, error)) {
                    return false;
                }
            }
        }
        if (!checkMeshSize(rig, rigPtr, rigSoft, rigSteps, error)) {
            return false;
        }
    }
    return true;
}

// --- From JSON ---------------------------------------------------------------------------------

namespace {

class Reader {
public:
    explicit Reader(std::string& error) : error_(error) {}

    bool fail(const json::Value& at, const std::string& ptr, const std::string& what)
    {
        if (error_.empty()) {
            error_ = json::describeField(ptr, at, what);
        }
        return false;
    }

    const json::Value* field(const json::Value& object, const std::string& ptr, const char* name, json::Type type,
                             bool required)
    {
        const json::Value* v = member(object, name);
        if (v == nullptr) {
            if (required) {
                fail(object, json::appendPointer(ptr, name), "is missing (a required field)");
            }
            return nullptr;
        }
        if (v->type != type) {
            fail(*v, json::appendPointer(ptr, name), std::string("must be a ") + json::toString(type));
            return nullptr;
        }
        return v;
    }

    bool text(const json::Value& object, const std::string& ptr, const char* name, std::string& out, bool required)
    {
        const json::Value* v = field(object, ptr, name, json::Type::String, required);
        if (v == nullptr) {
            return !required && member(object, name) == nullptr;
        }
        out = v->text;
        return true;
    }

    bool optionalId(const json::Value& object, const std::string& ptr, const char* name, std::optional<std::string>& out)
    {
        const json::Value* v = member(object, name);
        if (v == nullptr) {
            return fail(object, json::appendPointer(ptr, name), "is missing (a required field)");
        }
        if (v->type == json::Type::Null) {
            out.reset();
            return true;
        }
        if (v->type != json::Type::String) {
            return fail(*v, json::appendPointer(ptr, name), "must be a string or null");
        }
        out = v->text;
        return true;
    }

    bool number(const json::Value& object, const std::string& ptr, const char* name, double& out)
    {
        const json::Value* v = field(object, ptr, name, json::Type::Number, true);
        if (v == nullptr) {
            return false;
        }
        out = v->number;
        return true;
    }

    bool optionalNumber(const json::Value& object, const std::string& ptr, const char* name, std::optional<double>& out)
    {
        out.reset();
        if (member(object, name) == nullptr) {
            return true;
        }
        double value = 0.0;
        if (!number(object, ptr, name, value)) {
            return false;
        }
        out = value;
        return true;
    }

    bool integer(const json::Value& object, const std::string& ptr, const char* name, long long& out)
    {
        const json::Value* v = field(object, ptr, name, json::Type::Number, true);
        if (v == nullptr) {
            return false;
        }
        if (!(std::floor(v->number) == v->number) || std::fabs(v->number) > 1e15) {
            return fail(*v, json::appendPointer(ptr, name), "must be an integer");
        }
        out = static_cast<long long>(v->number);
        return true;
    }

    bool smallInteger(const json::Value& object, const std::string& ptr, const char* name, int& out)
    {
        long long value = 0;
        if (!integer(object, ptr, name, value)) {
            return false;
        }
        if (value < 0 || value > 1000000) {
            return fail(*member(object, name), json::appendPointer(ptr, name), "is out of range");
        }
        out = static_cast<int>(value);
        return true;
    }

    bool triple(const json::Value& object, const std::string& ptr, const char* name, std::array<double, 3>& out)
    {
        const json::Value* v = field(object, ptr, name, json::Type::Array, true);
        if (v == nullptr) {
            return false;
        }
        if (v->items.size() != 3) {
            return fail(*v, json::appendPointer(ptr, name), "must have 3 numbers");
        }
        for (std::size_t k = 0; k < 3; ++k) {
            if (v->items[k].type != json::Type::Number) {
                return fail(v->items[k], json::appendPointer(json::appendPointer(ptr, name), k), "must be a number");
            }
            out[k] = v->items[k].number;
        }
        return true;
    }

    bool mask(const json::Value& v, const std::string& ptr, MaskConfig& out)
    {
        if (v.type != json::Type::Object) {
            return fail(v, ptr, "must be an object");
        }
        std::string shape;
        const json::Value* enabled = field(v, ptr, "enabled", json::Type::Bool, true);
        if (!text(v, ptr, "id", out.id, true) || !text(v, ptr, "name", out.name, false) || enabled == nullptr ||
            !text(v, ptr, "shape", shape, true) || !triple(v, ptr, "position_m", out.positionM) ||
            !triple(v, ptr, "rotation_deg", out.rotationDeg) || !number(v, ptr, "margin_m", out.marginM) ||
            !optionalNumber(v, ptr, "soft_m", out.softM) || !optionalNumber(v, ptr, "real_world", out.realWorld)) {
            return false;
        }
        out.enabled = enabled->boolean;
        if (shape == "box") {
            out.shape = MaskShape::Box;
            return triple(v, ptr, "size_m", out.sizeM);
        }
        if (shape == "cylinder") {
            out.shape = MaskShape::Cylinder;
            return number(v, ptr, "radius_m", out.radiusM) && number(v, ptr, "length_m", out.lengthM) &&
                   smallInteger(v, ptr, "segments", out.segments);
        }
        if (shape == "torus") {
            out.shape = MaskShape::Torus;
            return number(v, ptr, "major_radius_m", out.majorRadiusM) &&
                   number(v, ptr, "minor_radius_m", out.minorRadiusM) &&
                   smallInteger(v, ptr, "major_segments", out.majorSegments) &&
                   smallInteger(v, ptr, "minor_segments", out.minorSegments);
        }
        return fail(*member(v, "shape"), json::appendPointer(ptr, "shape"), "must be box, cylinder or torus");
    }

    bool masks(const json::Value& owner, const std::string& ownerPtr, bool required, std::vector<MaskConfig>& out)
    {
        out.clear();
        const json::Value* list = field(owner, ownerPtr, "masks", json::Type::Array, required);
        if (list == nullptr) {
            return !required && member(owner, "masks") == nullptr;
        }
        const std::string listPtr = json::appendPointer(ownerPtr, "masks");
        for (std::size_t k = 0; k < list->items.size(); ++k) {
            MaskConfig m;
            if (!mask(list->items[k], json::appendPointer(listPtr, k), m)) {
                return false;
            }
            out.push_back(std::move(m));
        }
        return true;
    }

    bool devices(const json::Value& rig, const std::string& rigPtr, const char* name, std::vector<DeviceConfig>& out)
    {
        out.clear();
        const json::Value* list = field(rig, rigPtr, name, json::Type::Array, false);
        if (list == nullptr) {
            return member(rig, name) == nullptr;  // optional: none
        }
        const std::string listPtr = json::appendPointer(rigPtr, name);
        for (std::size_t k = 0; k < list->items.size(); ++k) {
            const json::Value& v = list->items[k];
            const std::string ptr = json::appendPointer(listPtr, k);
            if (v.type != json::Type::Object) {
                return fail(v, ptr, "must be an object");
            }
            DeviceConfig d;
            if (!text(v, ptr, "id", d.id, true) || !text(v, ptr, "name", d.name, false) ||
                !masks(v, ptr, true, d.masks)) {
                return false;
            }
            out.push_back(std::move(d));
        }
        return true;
    }

    bool rig(const json::Value& v, const std::string& ptr, RigProfile& out)
    {
        if (v.type != json::Type::Object) {
            return fail(v, ptr, "must be an object");
        }
        const json::Value* edges = field(v, ptr, "edges", json::Type::Object, true);
        if (!text(v, ptr, "id", out.id, true) || !text(v, ptr, "name", out.name, false) ||
            !optionalId(v, ptr, "active_wheel", out.activeWheel) ||
            !optionalId(v, ptr, "active_button_box", out.activeButtonBox) || edges == nullptr) {
            return false;
        }
        const std::string edgesPtr = json::appendPointer(ptr, "edges");
        return number(*edges, edgesPtr, "soft_m", out.edges.softM) &&
               smallInteger(*edges, edgesPtr, "steps", out.edges.steps) &&
               number(v, ptr, "real_world", out.realWorld) && masks(v, ptr, true, out.masks) &&
               devices(v, ptr, "wheels", out.wheels) && devices(v, ptr, "button_boxes", out.buttonBoxes);
    }

private:
    std::string& error_;
};

}  // namespace

bool rigFromJson(const json::Value& document, RigConfig& out, std::string& error)
{
    error.clear();
    RigConfig config;
    Reader read(error);
    if (document.type != json::Type::Object) {
        return read.fail(document, "", "must be an object");
    }
    const json::Value* rigs = read.field(document, "", "rigs", json::Type::Array, true);
    if (!read.text(document, "", "$schema", config.schemaRef, false) ||
        !read.integer(document, "", "version", config.version) ||
        !read.text(document, "", "active_rig", config.activeRig, true) || rigs == nullptr) {
        return false;
    }
    if (config.version > kRigFileVersion) {
        return read.fail(*document.find("version"), "/version",
                         "is " + std::to_string(config.version) + "; this SimRacingXR reads up to version " +
                             std::to_string(kRigFileVersion) + " (a newer file?)");
    }
    // Version 1 is the first format: nothing older to migrate from yet. A later version
    // adds its migration here, before the fields are read, and writes kRigFileVersion.
    for (std::size_t k = 0; k < rigs->items.size(); ++k) {
        RigProfile rig;
        if (!read.rig(rigs->items[k], json::appendPointer(std::string("/rigs"), k), rig)) {
            return false;
        }
        config.rigs.push_back(std::move(rig));
    }
    out = std::move(config);
    return true;
}

// --- To JSON -----------------------------------------------------------------------------------

namespace {

json::Value triple(const std::array<double, 3>& v)
{
    json::Value a = json::Value::makeArray();
    for (const double x : v) {
        a.push(json::Value::makeNumber(x));
    }
    return a;
}

json::Value maskValue(const MaskConfig& m)
{
    json::Value o = json::Value::makeObject();
    o.add("id", json::Value::makeString(m.id));
    if (!m.name.empty()) {
        o.add("name", json::Value::makeString(m.name));
    }
    o.add("enabled", json::Value::makeBool(m.enabled));
    o.add("shape", json::Value::makeString(toString(m.shape)));
    o.add("position_m", triple(m.positionM));
    o.add("rotation_deg", triple(m.rotationDeg));
    switch (m.shape) {
    case MaskShape::Box: o.add("size_m", triple(m.sizeM)); break;
    case MaskShape::Cylinder:
        o.add("radius_m", json::Value::makeNumber(m.radiusM));
        o.add("length_m", json::Value::makeNumber(m.lengthM));
        o.add("segments", json::Value::makeInteger(m.segments));
        break;
    case MaskShape::Torus:
        o.add("major_radius_m", json::Value::makeNumber(m.majorRadiusM));
        o.add("minor_radius_m", json::Value::makeNumber(m.minorRadiusM));
        o.add("major_segments", json::Value::makeInteger(m.majorSegments));
        o.add("minor_segments", json::Value::makeInteger(m.minorSegments));
        break;
    }
    o.add("margin_m", json::Value::makeNumber(m.marginM));
    if (m.softM) {
        o.add("soft_m", json::Value::makeNumber(*m.softM));
    }
    if (m.realWorld) {
        o.add("real_world", json::Value::makeNumber(*m.realWorld));
    }
    return o;
}

json::Value masksValue(const std::vector<MaskConfig>& masks)
{
    json::Value a = json::Value::makeArray();
    for (const MaskConfig& m : masks) {
        a.push(maskValue(m));
    }
    return a;
}

json::Value devicesValue(const std::vector<DeviceConfig>& devices)
{
    json::Value a = json::Value::makeArray();
    for (const DeviceConfig& d : devices) {
        json::Value o = json::Value::makeObject();
        o.add("id", json::Value::makeString(d.id));
        if (!d.name.empty()) {
            o.add("name", json::Value::makeString(d.name));
        }
        o.add("masks", masksValue(d.masks));
        a.push(std::move(o));
    }
    return a;
}

json::Value optionalIdValue(const std::optional<std::string>& id)
{
    return id ? json::Value::makeString(*id) : json::Value::makeNull();
}

}  // namespace

json::Value rigToJsonValue(const RigConfig& config)
{
    json::Value root = json::Value::makeObject();
    if (!config.schemaRef.empty()) {
        root.add("$schema", json::Value::makeString(config.schemaRef));
    }
    root.add("version", json::Value::makeInteger(config.version));
    root.add("active_rig", json::Value::makeString(config.activeRig));
    json::Value& rigs = root.add("rigs", json::Value::makeArray());
    for (const RigProfile& rig : config.rigs) {
        json::Value o = json::Value::makeObject();
        o.add("id", json::Value::makeString(rig.id));
        if (!rig.name.empty()) {
            o.add("name", json::Value::makeString(rig.name));
        }
        o.add("active_wheel", optionalIdValue(rig.activeWheel));
        o.add("active_button_box", optionalIdValue(rig.activeButtonBox));
        json::Value& edges = o.add("edges", json::Value::makeObject());
        edges.add("soft_m", json::Value::makeNumber(rig.edges.softM));
        edges.add("steps", json::Value::makeInteger(rig.edges.steps));
        o.add("real_world", json::Value::makeNumber(rig.realWorld));
        o.add("masks", masksValue(rig.masks));
        o.add("wheels", devicesValue(rig.wheels));
        o.add("button_boxes", devicesValue(rig.buttonBoxes));
        rigs.push(std::move(o));
    }
    return root;
}

std::string rigToJson(const RigConfig& config) { return json::write(rigToJsonValue(config)); }

// --- With ConfigLoader -------------------------------------------------------------------------

bool registerRigFile(ConfigLoader& loader, std::string& error)
{
    return loader.registerFile(kRigFileName, embeddedSchema(kRigFileName), embeddedDefault(kRigFileName),
                               checkRigDocument, error);
}

RigLoad loadRigConfig(ConfigLoader& loader)
{
    RigLoad result;
    if (!loader.isRegistered(kRigFileName)) {
        std::string error;
        if (!registerRigFile(loader, error)) {
            result.load.error = error;
            result.load.logLines.push_back("config: can't check rig.json: " + error);
            return result;
        }
    }
    result.load = loader.load(kRigFileName);
    if (!result.load.config) {
        return result;
    }
    std::string error;
    if (!rigFromJson(*result.load.config, result.config, error)) {
        // Can't happen for a document that passed the schema and checkRigDocument.
        result.load.error = std::string(kRigFileName) + ": " + error;
        result.load.logLines.push_back("config: rig.json passed its checks but can't be read: " + error);
        return result;
    }
    result.ok = true;
    return result;
}

// --- The masks to draw ---------------------------------------------------------------------------

namespace {

det::Quat fromYawPitchRollDeg(double yawDeg, double pitchDeg, double rollDeg)
{
    // Same convention and float steps as the M3 test box (src/varjo MaskMath.h).
    constexpr float kRadPerDeg = 3.14159265358979323846f / 180.0f;
    const det::Quat yaw = det::fromAxisAngle({0.0f, 1.0f, 0.0f}, static_cast<float>(yawDeg) * kRadPerDeg);
    const det::Quat pitch = det::fromAxisAngle({1.0f, 0.0f, 0.0f}, static_cast<float>(pitchDeg) * kRadPerDeg);
    const det::Quat roll = det::fromAxisAngle({0.0f, 0.0f, 1.0f}, static_cast<float>(rollDeg) * kRadPerDeg);
    return yaw * (pitch * roll);
}

det::Pose poseOf(const MaskConfig& m)
{
    det::Pose pose;
    pose.orientation = fromYawPitchRollDeg(m.rotationDeg[0], m.rotationDeg[1], m.rotationDeg[2]);
    pose.position = {static_cast<float>(m.positionM[0]), static_cast<float>(m.positionM[1]),
                     static_cast<float>(m.positionM[2])};
    return pose;
}

std::uint32_t segmentCount(int n) { return n > 0 ? static_cast<std::uint32_t>(n) : 0u; }

void addMasks(const std::vector<MaskConfig>& masks, MaskOwner owner, const std::string& ownerId,
              const RigProfile& rig, ActiveMasks& out)
{
    for (const MaskConfig& m : masks) {
        if (!m.enabled) {
            continue;
        }
        ActiveMask a;
        a.owner = owner;
        a.ownerId = ownerId;
        a.id = m.id;
        a.shape = m.shape;
        a.marginM = static_cast<float>(m.marginM);
        a.softM = static_cast<float>(m.softM.value_or(rig.edges.softM));
        a.edgeSteps = segmentCount(rig.edges.steps);
        a.realWorld = static_cast<float>(m.realWorld.value_or(rig.realWorld));
        bool valid = false;
        switch (m.shape) {
        case MaskShape::Box: {
            det::Box box;
            box.pose = poseOf(m);
            box.halfExtents = {0.5f * static_cast<float>(m.sizeM[0]), 0.5f * static_cast<float>(m.sizeM[1]),
                               0.5f * static_cast<float>(m.sizeM[2])};
            if (const std::optional<det::Box> grown = det::inflate(box, a.marginM)) {
                a.box = *grown;
                valid = true;
            }
            break;
        }
        case MaskShape::Cylinder: {
            det::Cylinder cylinder;
            cylinder.pose = poseOf(m);
            cylinder.radius = static_cast<float>(m.radiusM);
            cylinder.halfHeight = 0.5f * static_cast<float>(m.lengthM);
            a.segments = segmentCount(m.segments);
            if (const std::optional<det::Cylinder> grown = det::inflate(cylinder, a.marginM)) {
                a.cylinder = *grown;
                valid = a.segments >= det::kMinSegments;
            }
            break;
        }
        case MaskShape::Torus: {
            det::Torus torus;
            torus.pose = poseOf(m);
            torus.majorRadius = static_cast<float>(m.majorRadiusM);
            torus.minorRadius = static_cast<float>(m.minorRadiusM);
            a.majorSegments = segmentCount(m.majorSegments);
            a.minorSegments = segmentCount(m.minorSegments);
            if (const std::optional<det::Torus> grown = det::inflate(torus, a.marginM)) {
                a.torus = *grown;
                valid = a.majorSegments >= det::kMinSegments && a.minorSegments >= det::kMinSegments;
            }
            break;
        }
        }
        if (!valid) {
            out.problems.push_back(std::string(toString(owner)) + " " + ownerId + " mask " + m.id +
                                   " left out: not a valid " + toString(m.shape) + " after its margin of " +
                                   json::formatNumber(m.marginM) + " m");
            continue;
        }
        out.masks.push_back(std::move(a));
    }
}

const DeviceConfig* findDevice(const std::vector<DeviceConfig>& devices, const std::optional<std::string>& id)
{
    if (!id) {
        return nullptr;
    }
    for (const DeviceConfig& d : devices) {
        if (d.id == *id) {
            return &d;
        }
    }
    return nullptr;
}

// The shortest text that reads back as the same float: -0.35, not -0.3499999940395355.
std::string f(float v)
{
    if (!std::isfinite(v)) {
        return json::formatNumber(static_cast<double>(v));
    }
    std::string text;
    for (int precision = 1; precision <= 9; ++precision) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out.precision(precision);
        out << v;
        text = out.str();
        std::istringstream in(text);
        in.imbue(std::locale::classic());
        float back = 0.0f;
        in >> back;
        if (back == v) {
            break;
        }
    }
    return text;
}

}  // namespace

std::uint64_t maskMeshVertices(const RigProfile& rig)
{
    std::uint64_t total = 0;
    auto add = [&](const std::vector<MaskConfig>& masks) {
        for (const MaskConfig& m : masks) {
            if (!m.enabled) {
                continue;
            }
            std::uint64_t shell = 0;
            switch (m.shape) {
            case MaskShape::Box:
                shell = det::boxMeshSize().vertices;
                break;
            case MaskShape::Cylinder:
                shell = det::cylinderMeshSize(segmentCount(m.segments)).vertices;
                break;
            case MaskShape::Torus:
                shell = det::torusMeshSize(segmentCount(m.majorSegments), segmentCount(m.minorSegments)).vertices;
                break;
            }
            const double soft = m.softM.value_or(rig.edges.softM);
            const std::uint64_t rings = soft > 0.0 && rig.edges.steps > 0 ? static_cast<std::uint64_t>(rig.edges.steps) : 0u;
            total += (1u + rings) * shell;
        }
    };
    add(rig.masks);
    if (const DeviceConfig* w = findDevice(rig.wheels, rig.activeWheel)) {
        add(w->masks);
    }
    if (const DeviceConfig* b = findDevice(rig.buttonBoxes, rig.activeButtonBox)) {
        add(b->masks);
    }
    return total;
}

ActiveMasks activeMasks(const RigConfig& config)
{
    ActiveMasks out;
    const RigProfile* rig = config.activeRigProfile();
    if (rig == nullptr) {
        out.problems.push_back("active_rig \"" + config.activeRig + "\" is not one of the rigs");
        return out;
    }
    out.ok = true;
    out.rigId = rig->id;
    addMasks(rig->masks, MaskOwner::Rig, rig->id, *rig, out);
    if (const DeviceConfig* wheel = findDevice(rig->wheels, rig->activeWheel)) {
        addMasks(wheel->masks, MaskOwner::Wheel, wheel->id, *rig, out);
    } else if (rig->activeWheel) {
        out.problems.push_back("active_wheel \"" + *rig->activeWheel + "\" is not one of rig " + rig->id + "'s wheels");
    }
    if (const DeviceConfig* box = findDevice(rig->buttonBoxes, rig->activeButtonBox)) {
        addMasks(box->masks, MaskOwner::ButtonBox, box->id, *rig, out);
    } else if (rig->activeButtonBox) {
        out.problems.push_back("active_button_box \"" + *rig->activeButtonBox + "\" is not one of rig " + rig->id +
                               "'s button boxes");
    }
    return out;
}

std::string describe(const ActiveMask& mask)
{
    const det::Pose& pose = mask.shape == MaskShape::Box        ? mask.box.pose
                            : mask.shape == MaskShape::Cylinder ? mask.cylinder.pose
                                                                : mask.torus.pose;
    std::string out = std::string(toString(mask.owner)) + " " + mask.ownerId + "/" + mask.id + " " + toString(mask.shape) +
                      " centre (" + f(pose.position.x) + ", " + f(pose.position.y) + ", " + f(pose.position.z) +
                      ") m, orientation (" + f(pose.orientation.x) + ", " + f(pose.orientation.y) + ", " +
                      f(pose.orientation.z) + ", " + f(pose.orientation.w) + ")";
    switch (mask.shape) {
    case MaskShape::Box:
        out += ", size with margin " + f(2.0f * mask.box.halfExtents.x) + " x " + f(2.0f * mask.box.halfExtents.y) +
               " x " + f(2.0f * mask.box.halfExtents.z) + " m";
        break;
    case MaskShape::Cylinder:
        out += ", radius with margin " + f(mask.cylinder.radius) + " m, length with margin " +
               f(2.0f * mask.cylinder.halfHeight) + " m, " + std::to_string(mask.segments) + " segments";
        break;
    case MaskShape::Torus:
        out += ", major radius " + f(mask.torus.majorRadius) + " m, minor radius with margin " +
               f(mask.torus.minorRadius) + " m, " + std::to_string(mask.majorSegments) + " x " +
               std::to_string(mask.minorSegments) + " segments";
        break;
    }
    out += ", margin " + f(mask.marginM) + " m, soft edge " + f(mask.softM) + " m in " + std::to_string(mask.edgeSteps) +
           " steps, real world " + f(mask.realWorld);
    return out;
}

}  // namespace srxr::config
