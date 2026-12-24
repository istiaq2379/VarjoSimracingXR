// RigMaskEditor: the Masks (rig.json) panel without its UI (M4; SR-14, IF-06, IF-08).
#include "RigMaskEditor.h"

#include "ConfigStore.h"  // pathToUtf8
#include "EmbeddedConfig.h"
#include "JsonSchema.h"
#include "JsonValue.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace srxr::frontend::rigmask {

namespace json = srxr::config::json;
using config::DeviceConfig;
using config::MaskConfig;
using config::MaskOwner;
using config::MaskShape;
using config::RigConfig;
using config::RigProfile;

// ---- Precision -------------------------------------------------------------------------

double roundTo(double value, double step)
{
    if (!std::isfinite(value) || !(step > 0.0)) {
        return value;
    }
    const double inverse = 1.0 / step;
    const double whole = std::round(inverse);
    double r;
    if (whole >= 1.0 && std::fabs(inverse - whole) <= 1.0e-9 * whole) {
        r = std::round(value * whole) / whole;
    } else {
        r = std::round(value / step) * step;
    }
    return r == 0.0 ? 0.0 : r;  // no -0
}

// ---- Masks of the active rig ---------------------------------------------------------------

bool operator==(const MaskRef& a, const MaskRef& b) { return a.owner == b.owner && a.mask == b.mask; }

namespace {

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

// The masks of an owner of the active rig, or nullptr.
const std::vector<MaskConfig>* ownerMasks(const RigConfig& config, MaskOwner owner)
{
    const RigProfile* rig = config.activeRigProfile();
    if (rig == nullptr) {
        return nullptr;
    }
    switch (owner) {
    case MaskOwner::Rig:
        return &rig->masks;
    case MaskOwner::Wheel: {
        const DeviceConfig* d = findDevice(rig->wheels, rig->activeWheel);
        return d ? &d->masks : nullptr;
    }
    case MaskOwner::ButtonBox: {
        const DeviceConfig* d = findDevice(rig->buttonBoxes, rig->activeButtonBox);
        return d ? &d->masks : nullptr;
    }
    }
    return nullptr;
}

const std::string& nameOr(const std::string& name, const std::string& id) { return name.empty() ? id : name; }

}  // namespace

std::vector<MaskListEntry> listMasks(const RigConfig& config)
{
    std::vector<MaskListEntry> out;
    const RigProfile* rig = config.activeRigProfile();
    if (rig == nullptr) {
        return out;
    }
    auto add = [&](MaskOwner owner, const std::string& ownerId, const std::string& ownerName, const std::vector<MaskConfig>& masks) {
        for (std::size_t i = 0; i < masks.size(); ++i) {
            const MaskConfig& m = masks[i];
            MaskListEntry e;
            e.ref = MaskRef{owner, i};
            e.ownerId = ownerId;
            e.id = m.id;
            e.label = std::string(config::toString(owner)) + " " + ownerName + ": " + nameOr(m.name, m.id);
            e.shape = m.shape;
            e.enabled = m.enabled;
            out.push_back(std::move(e));
        }
    };
    add(MaskOwner::Rig, rig->id, nameOr(rig->name, rig->id), rig->masks);
    if (const DeviceConfig* w = findDevice(rig->wheels, rig->activeWheel)) {
        add(MaskOwner::Wheel, w->id, nameOr(w->name, w->id), w->masks);
    }
    if (const DeviceConfig* b = findDevice(rig->buttonBoxes, rig->activeButtonBox)) {
        add(MaskOwner::ButtonBox, b->id, nameOr(b->name, b->id), b->masks);
    }
    return out;
}

const MaskConfig* findMask(const RigConfig& config, const MaskRef& ref)
{
    const std::vector<MaskConfig>* masks = ownerMasks(config, ref.owner);
    if (masks == nullptr || ref.mask >= masks->size()) {
        return nullptr;
    }
    return &(*masks)[ref.mask];
}

MaskConfig* findMask(RigConfig& config, const MaskRef& ref)
{
    return const_cast<MaskConfig*>(findMask(static_cast<const RigConfig&>(config), ref));
}

int sizeSlotCount(MaskShape shape)
{
    return shape == MaskShape::Box ? 3 : 2;
}

const char* sizeSlotLabel(MaskShape shape, int slot)
{
    static const char* const kBox[3] = {"Width", "Height", "Depth"};
    static const char* const kCylinder[2] = {"Radius", "Length"};
    static const char* const kTorus[2] = {"Major radius", "Minor radius"};
    if (slot < 0 || slot >= sizeSlotCount(shape)) {
        return "";
    }
    switch (shape) {
    case MaskShape::Box:
        return kBox[slot];
    case MaskShape::Cylinder:
        return kCylinder[slot];
    case MaskShape::Torus:
        return kTorus[slot];
    }
    return "";
}

bool isRadiusSlot(MaskShape shape, int slot)
{
    switch (shape) {
    case MaskShape::Box:
        return false;
    case MaskShape::Cylinder:
        return slot == 0;
    case MaskShape::Torus:
        return slot == 0 || slot == 1;
    }
    return false;
}

namespace {

double* sizeSlotPtr(MaskConfig& m, int slot)
{
    if (slot < 0 || slot >= sizeSlotCount(m.shape)) {
        return nullptr;
    }
    switch (m.shape) {
    case MaskShape::Box:
        return &m.sizeM[static_cast<std::size_t>(slot)];
    case MaskShape::Cylinder:
        return slot == 0 ? &m.radiusM : &m.lengthM;
    case MaskShape::Torus:
        return slot == 0 ? &m.majorRadiusM : &m.minorRadiusM;
    }
    return nullptr;
}

int* segmentSlotPtr(MaskConfig& m, int slot)
{
    if (slot < 0 || slot >= segmentSlotCount(m.shape)) {
        return nullptr;
    }
    if (m.shape == MaskShape::Cylinder) {
        return &m.segments;
    }
    return slot == 0 ? &m.majorSegments : &m.minorSegments;
}

}  // namespace

double sizeSlotM(const MaskConfig& mask, int slot)
{
    const double* p = sizeSlotPtr(const_cast<MaskConfig&>(mask), slot);
    return p ? *p : 0.0;
}

void setSizeSlotM(MaskConfig& mask, int slot, double metres)
{
    if (double* p = sizeSlotPtr(mask, slot)) {
        *p = metres;
    }
}

int segmentSlotCount(MaskShape shape)
{
    switch (shape) {
    case MaskShape::Box:
        return 0;
    case MaskShape::Cylinder:
        return 1;
    case MaskShape::Torus:
        return 2;
    }
    return 0;
}

const char* segmentSlotLabel(MaskShape shape, int slot)
{
    if (slot < 0 || slot >= segmentSlotCount(shape)) {
        return "";
    }
    if (shape == MaskShape::Cylinder) {
        return "Facets";
    }
    return slot == 0 ? "Facets around the axis" : "Facets around the tube";
}

int segmentSlot(const MaskConfig& mask, int slot)
{
    const int* p = segmentSlotPtr(const_cast<MaskConfig&>(mask), slot);
    return p ? *p : 0;
}

void setSegmentSlot(MaskConfig& mask, int slot, int count)
{
    if (int* p = segmentSlotPtr(mask, slot)) {
        *p = count;
    }
}

// ---- Clamping ------------------------------------------------------------------------------

namespace {

std::string num(double v) { return json::formatNumber(v); }

class Clamper {
public:
    Clamper(const RigLimits& limits, std::vector<std::string>& notices) : l_(limits), notices_(notices) {}

    void value(double& v, const Limit& limit, const std::string& ptr)
    {
        if (!std::isfinite(v)) {
            const double to = limit.exclusiveMin ? limit.min + kInsideStepM : std::max(limit.min, std::min(0.0, limit.max));
            notices_.push_back(ptr + ": not a number; written as " + num(to));
            v = to;
            return;
        }
        if (v > limit.max) {
            notices_.push_back(ptr + ": " + num(v) + " is above rig.schema.json's maximum " + num(limit.max) + "; written as " + num(limit.max));
            v = limit.max;
        } else if (limit.exclusiveMin && v <= limit.min) {
            const double to = roundTo(limit.min + kInsideStepM, kMetreStep);
            notices_.push_back(ptr + ": " + num(v) + " must be above rig.schema.json's minimum " + num(limit.min) + "; written as " + num(to));
            v = to;
        } else if (!limit.exclusiveMin && v < limit.min) {
            notices_.push_back(ptr + ": " + num(v) + " is below rig.schema.json's minimum " + num(limit.min) + "; written as " + num(limit.min));
            v = limit.min;
        }
    }

    void integer(int& v, const IntLimit& limit, const std::string& ptr)
    {
        if (v > limit.max) {
            notices_.push_back(ptr + ": " + std::to_string(v) + " is above rig.schema.json's maximum " + std::to_string(limit.max) +
                               "; written as " + std::to_string(limit.max));
            v = limit.max;
        } else if (v < limit.min) {
            notices_.push_back(ptr + ": " + std::to_string(v) + " is below rig.schema.json's minimum " + std::to_string(limit.min) +
                               "; written as " + std::to_string(limit.min));
            v = limit.min;
        }
    }

    // rigSoft, rigSteps: the rig's edges, for a torus's soft ring.
    void mask(MaskConfig& m, const std::string& ptr, double rigSoft, int rigSteps)
    {
        for (std::size_t k = 0; k < 3; ++k) {
            value(m.positionM[k], l_.positionM, json::appendPointer(json::appendPointer(ptr, "position_m"), k));
            value(m.rotationDeg[k], l_.rotationDeg, json::appendPointer(json::appendPointer(ptr, "rotation_deg"), k));
        }
        switch (m.shape) {
        case MaskShape::Box:
            for (std::size_t k = 0; k < 3; ++k) {
                value(m.sizeM[k], l_.sizeM, json::appendPointer(json::appendPointer(ptr, "size_m"), k));
            }
            break;
        case MaskShape::Cylinder:
            value(m.radiusM, l_.sizeM, json::appendPointer(ptr, "radius_m"));
            value(m.lengthM, l_.sizeM, json::appendPointer(ptr, "length_m"));
            integer(m.segments, l_.segments, json::appendPointer(ptr, "segments"));
            break;
        case MaskShape::Torus:
            value(m.majorRadiusM, l_.sizeM, json::appendPointer(ptr, "major_radius_m"));
            value(m.minorRadiusM, l_.sizeM, json::appendPointer(ptr, "minor_radius_m"));
            integer(m.majorSegments, l_.segments, json::appendPointer(ptr, "major_segments"));
            integer(m.minorSegments, l_.segments, json::appendPointer(ptr, "minor_segments"));
            break;
        }
        value(m.marginM, l_.marginM, json::appendPointer(ptr, "margin_m"));
        if (m.softM) {
            value(*m.softM, l_.softM, json::appendPointer(ptr, "soft_m"));
        }
        if (m.realWorld) {
            value(*m.realWorld, l_.realWorld, json::appendPointer(ptr, "real_world"));
        }
        if (m.shape == MaskShape::Torus) {
            ring(m, ptr, rigSteps > 0 ? std::max(0.0, m.softM.value_or(rigSoft)) : 0.0);
        }
    }

    // checkRigDocument: minor_radius_m + margin_m (+ the soft edge, when above 0) below
    // major_radius_m. Fixed margin first, then the minor radius, then the major radius;
    // the soft edge is never changed here (RigMaskEditor limits it when it is edited).
    void ring(MaskConfig& m, const std::string& ptr, double soft)
    {
        if (m.minorRadiusM + m.marginM + soft < m.majorRadiusM) {
            return;
        }
        const double minorWas = m.minorRadiusM;
        const double marginWas = m.marginM;
        const double majorWas = m.majorRadiusM;
        m.marginM = std::max(0.0, roundTo(m.majorRadiusM - m.minorRadiusM - soft - kInsideStepM, kMetreStep));
        if (!(m.minorRadiusM + m.marginM + soft < m.majorRadiusM)) {
            m.marginM = 0.0;
            m.minorRadiusM = std::max(kInsideStepM, roundTo(m.majorRadiusM - soft - kInsideStepM, kMetreStep));
        }
        if (!(m.minorRadiusM + m.marginM + soft < m.majorRadiusM)) {
            m.majorRadiusM = roundTo(m.minorRadiusM + m.marginM + soft + kInsideStepM, kMetreStep);
        }
        const std::string why = " (minor_radius_m + margin_m" + std::string(soft > 0.0 ? " + soft edge " + num(soft) : std::string()) +
                                " must stay below major_radius_m: " + num(minorWas) + " + " + num(marginWas) +
                                (soft > 0.0 ? " + " + num(soft) : std::string()) + " >= " + num(majorWas) + ")";
        if (m.marginM != marginWas) {
            notices_.push_back(json::appendPointer(ptr, "margin_m") + ": " + num(marginWas) + why + "; written as " + num(m.marginM));
        }
        if (m.minorRadiusM != minorWas) {
            notices_.push_back(json::appendPointer(ptr, "minor_radius_m") + ": " + num(minorWas) + why + "; written as " +
                               num(m.minorRadiusM));
        }
        if (m.majorRadiusM != majorWas) {
            notices_.push_back(json::appendPointer(ptr, "major_radius_m") + ": " + num(majorWas) + why + "; written as " +
                               num(m.majorRadiusM));
        }
    }

    void masks(std::vector<MaskConfig>& list, const std::string& ownerPtr, const RigProfile& r)
    {
        const std::string ptr = json::appendPointer(ownerPtr, "masks");
        for (std::size_t i = 0; i < list.size(); ++i) {
            mask(list[i], json::appendPointer(ptr, i), r.edges.softM, r.edges.steps);
        }
    }

    void devices(std::vector<DeviceConfig>& list, const std::string& rigPtr, const char* name, const RigProfile& r)
    {
        const std::string ptr = json::appendPointer(rigPtr, name);
        for (std::size_t i = 0; i < list.size(); ++i) {
            masks(list[i].masks, json::appendPointer(ptr, i), r);
        }
    }

    void rig(RigProfile& r, const std::string& ptr)
    {
        value(r.edges.softM, l_.softM, json::appendPointer(json::appendPointer(ptr, "edges"), "soft_m"));
        integer(r.edges.steps, l_.steps, json::appendPointer(json::appendPointer(ptr, "edges"), "steps"));
        value(r.realWorld, l_.realWorld, json::appendPointer(ptr, "real_world"));
        masks(r.masks, ptr, r);
        devices(r.wheels, ptr, "wheels", r);
        devices(r.buttonBoxes, ptr, "button_boxes", r);
    }

private:
    const RigLimits& l_;
    std::vector<std::string>& notices_;
};

}  // namespace

std::vector<std::string> clampToLimits(RigConfig& config, const RigLimits& limits)
{
    std::vector<std::string> notices;
    Clamper c(limits, notices);
    for (std::size_t i = 0; i < config.rigs.size(); ++i) {
        c.rig(config.rigs[i], json::appendPointer("/rigs", i));
    }
    return notices;
}

// ---- The editor ------------------------------------------------------------------------------

RigMaskEditor::RigMaskEditor(const RigLimits& limits) : limits_(limits) {}

void RigMaskEditor::load(RigConfig config)
{
    std::optional<std::pair<MaskOwner, std::string>> keep;
    if (const MaskConfig* m = selectedMask()) {
        keep = std::make_pair(selected_->owner, m->id);
    }
    config_ = std::move(config);
    notices_ = clampToLimits(config_, limits_);
    selected_.reset();
    if (keep) {
        for (const MaskListEntry& e : listMasks(config_)) {
            if (e.ref.owner == keep->first && e.id == keep->second) {
                selected_ = e.ref;
                break;
            }
        }
    }
    if (!selected_) {
        selectFirst();
    }
    resetSizeModel();
}

RigProfile* RigMaskEditor::activeRigMutable()
{
    return const_cast<RigProfile*>(config_.activeRigProfile());
}

MaskConfig* RigMaskEditor::selectedMutable()
{
    return selected_ ? findMask(config_, *selected_) : nullptr;
}

const MaskConfig* RigMaskEditor::selectedMask() const
{
    return selected_ ? findMask(config_, *selected_) : nullptr;
}

void RigMaskEditor::selectFirst()
{
    const std::vector<MaskListEntry> list = listMasks(config_);
    if (list.empty()) {
        selected_.reset();
    } else {
        selected_ = list.front().ref;
    }
}

void RigMaskEditor::resetSizeModel()
{
    scalePercent_ = 100.0;
    baseM_ = {0.0, 0.0, 0.0};
    if (const MaskConfig* m = selectedMask()) {
        for (int k = 0; k < sizeSlotCount(m->shape); ++k) {
            baseM_[static_cast<std::size_t>(k)] = sizeSlotM(*m, k);
        }
    }
}

void RigMaskEditor::applySizes(MaskConfig& mask) const
{
    for (int k = 0; k < sizeSlotCount(mask.shape); ++k) {
        setSizeSlotM(mask, k, roundTo(baseM_[static_cast<std::size_t>(k)] * scalePercent_ / 100.0, kMetreStep));
    }
}

bool RigMaskEditor::finish(const RigConfig& before)
{
    notices_ = clampToLimits(config_, limits_);
    // The layer's mesh cap (checkRigDocument refuses a file beyond it): such an edit is undone.
    for (const RigProfile& rig : config_.rigs) {
        const std::uint64_t vertices = config::maskMeshVertices(rig);
        if (vertices > config::kMaxMaskMeshVertices) {
            notices_.assign(1, "not changed: rig " + rig.id + "'s enabled masks would need " + std::to_string(vertices) +
                                   " mesh vertices with their soft rings, more than the layer's cap of " +
                                   std::to_string(config::kMaxMaskMeshVertices) +
                                   "; turn a mask off, or lower its facets or the soft edge steps");
            const std::optional<MaskRef> keep = selected_;
            config_ = before;
            if (keep && findMask(config_, *keep) == nullptr) {
                selectFirst();
                resetSizeModel();
            }
            return false;
        }
    }
    return !(config_ == before);
}

namespace {

// The largest soft edge every torus that uses it allows (minor_radius_m + margin_m + soft
// below major_radius_m, kInsideStepM inside), rounded down to kMetreStep; nullopt when
// no torus limits it. rigLevel: the tori without their own soft_m; else only `only`.
std::optional<double> torusSoftLimit(const RigProfile& rig, const MaskConfig* only)
{
    std::optional<double> limit;
    auto consider = [&](const MaskConfig& m) {
        if (m.shape != MaskShape::Torus) {
            return;
        }
        const double room = std::floor((m.majorRadiusM - m.minorRadiusM - m.marginM - kInsideStepM) / kMetreStep) * kMetreStep;
        const double r = roundTo(std::max(0.0, room), kMetreStep);
        limit = limit ? std::min(*limit, r) : r;
    };
    if (only != nullptr) {
        consider(*only);
        return limit;
    }
    auto all = [&](const std::vector<MaskConfig>& masks) {
        for (const MaskConfig& m : masks) {
            if (!m.softM) {
                consider(m);
            }
        }
    };
    all(rig.masks);
    for (const DeviceConfig& d : rig.wheels) {
        all(d.masks);
    }
    for (const DeviceConfig& d : rig.buttonBoxes) {
        all(d.masks);
    }
    return limit;
}

}  // namespace

bool RigMaskEditor::setActiveWheel(const std::optional<std::string>& id)
{
    notices_.clear();
    RigProfile* rig = activeRigMutable();
    if (rig == nullptr || rig->activeWheel == id || (id && findDevice(rig->wheels, id) == nullptr)) {
        return false;
    }
    const RigConfig before = config_;
    rig->activeWheel = id;
    if (selected_ && selected_->owner == MaskOwner::Wheel) {
        selectFirst();
        resetSizeModel();
    }
    return finish(before);
}

bool RigMaskEditor::setActiveButtonBox(const std::optional<std::string>& id)
{
    notices_.clear();
    RigProfile* rig = activeRigMutable();
    if (rig == nullptr || rig->activeButtonBox == id || (id && findDevice(rig->buttonBoxes, id) == nullptr)) {
        return false;
    }
    const RigConfig before = config_;
    rig->activeButtonBox = id;
    if (selected_ && selected_->owner == MaskOwner::ButtonBox) {
        selectFirst();
        resetSizeModel();
    }
    return finish(before);
}

bool RigMaskEditor::setEnabled(const MaskRef& ref, bool enabled)
{
    notices_.clear();
    MaskConfig* m = findMask(config_, ref);
    if (m == nullptr) {
        return false;
    }
    const RigConfig before = config_;
    m->enabled = enabled;
    return finish(before);
}

bool RigMaskEditor::select(const MaskRef& ref)
{
    notices_.clear();
    if (findMask(config_, ref) == nullptr) {
        return false;
    }
    selected_ = ref;
    resetSizeModel();
    return true;
}

bool RigMaskEditor::setPositionCm(int axis, double cm)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    if (m == nullptr || axis < 0 || axis > 2) {
        return false;
    }
    const RigConfig before = config_;
    m->positionM[static_cast<std::size_t>(axis)] = roundTo(cm / 100.0, kMetreStep);
    return finish(before);
}

bool RigMaskEditor::setRotationDeg(int axis, double degrees)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    if (m == nullptr || axis < 0 || axis > 2) {
        return false;
    }
    const RigConfig before = config_;
    m->rotationDeg[static_cast<std::size_t>(axis)] = roundTo(degrees, kDegreeStep);
    return finish(before);
}

double RigMaskEditor::baseSizeCm(int slot) const
{
    const MaskConfig* m = selectedMask();
    if (m == nullptr || slot < 0 || slot >= sizeSlotCount(m->shape)) {
        return 0.0;
    }
    return baseM_[static_cast<std::size_t>(slot)] * 100.0;
}

bool RigMaskEditor::setBaseSizeCm(int slot, double cm)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    if (m == nullptr || slot < 0 || slot >= sizeSlotCount(m->shape)) {
        return false;
    }
    const RigConfig before = config_;
    const std::size_t k = static_cast<std::size_t>(slot);
    baseM_[k] = roundTo(cm / 100.0, kMetreStep);
    // Only this slot: the others keep their values exactly as read until they are edited.
    setSizeSlotM(*m, slot, roundTo(baseM_[k] * scalePercent_ / 100.0, kMetreStep));
    return finish(before);
}

bool RigMaskEditor::setScalePercent(double percent)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    const double p = roundTo(percent, kPercentStep);
    if (m == nullptr || !(p > 0.0)) {
        return false;
    }
    const RigConfig before = config_;
    scalePercent_ = p;
    applySizes(*m);
    return finish(before);
}

bool RigMaskEditor::setMarginCm(double cm)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    if (m == nullptr) {
        return false;
    }
    const RigConfig before = config_;
    m->marginM = roundTo(cm / 100.0, kMetreStep);
    return finish(before);
}

bool RigMaskEditor::setSegments(int slot, int count)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    if (m == nullptr || slot < 0 || slot >= segmentSlotCount(m->shape)) {
        return false;
    }
    const RigConfig before = config_;
    setSegmentSlot(*m, slot, count);
    return finish(before);
}

bool RigMaskEditor::setSoftOverrideCm(std::optional<double> cm)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    if (m == nullptr) {
        return false;
    }
    const RigConfig before = config_;
    m->softM = cm ? std::optional<double>(roundTo(*cm / 100.0, kMetreStep)) : std::nullopt;
    std::string limited;
    if (m->softM && m->shape == MaskShape::Torus) {
        const std::optional<double> limit = torusSoftLimit(*activeRig(), m);
        if (limit && *m->softM > *limit) {
            limited = "soft edge limited to " + num(*limit) + " m: a wider one would close this torus's ring";
            m->softM = *limit;
        }
    }
    const bool changed = finish(before);
    if (!limited.empty()) {
        notices_.push_back(limited);
    }
    return changed;
}

bool RigMaskEditor::setBlendOverridePercent(std::optional<double> percent)
{
    notices_.clear();
    MaskConfig* m = selectedMutable();
    if (m == nullptr) {
        return false;
    }
    const RigConfig before = config_;
    m->realWorld = percent ? std::optional<double>(roundTo(*percent / 100.0, kShareStep)) : std::nullopt;
    return finish(before);
}

bool RigMaskEditor::setRigSoftCm(double cm)
{
    notices_.clear();
    RigProfile* rig = activeRigMutable();
    if (rig == nullptr) {
        return false;
    }
    const RigConfig before = config_;
    rig->edges.softM = roundTo(cm / 100.0, kMetreStep);
    std::string limited;
    const std::optional<double> limit = torusSoftLimit(*rig, nullptr);
    if (limit && rig->edges.softM > *limit) {
        limited = "soft edge limited to " + num(*limit) + " m: a wider one would close the ring of a torus that uses the rig's soft edge";
        rig->edges.softM = *limit;
    }
    const bool changed = finish(before);
    if (!limited.empty()) {
        notices_.push_back(limited);
    }
    return changed;
}

bool RigMaskEditor::setRigSteps(int steps)
{
    notices_.clear();
    RigProfile* rig = activeRigMutable();
    if (rig == nullptr) {
        return false;
    }
    const RigConfig before = config_;
    rig->edges.steps = steps;
    return finish(before);
}

bool RigMaskEditor::setRigBlendPercent(double percent)
{
    notices_.clear();
    RigProfile* rig = activeRigMutable();
    if (rig == nullptr) {
        return false;
    }
    const RigConfig before = config_;
    rig->realWorld = roundTo(percent / 100.0, kShareStep);
    return finish(before);
}

// ---- Checks --------------------------------------------------------------------------------

namespace {

config::FileRead neverRead(const std::filesystem::path&)
{
    config::FileRead r;
    r.status = config::FileRead::Status::Missing;
    return r;
}

}  // namespace

RigFileChecker::RigFileChecker() : loader_(std::filesystem::path(), neverRead)
{
    ok_ = config::registerRigFile(loader_, error_);
}

bool RigFileChecker::check(std::string_view text, std::string& error) const
{
    if (!ok_) {
        error = "can't check rig.json: " + error_;
        return false;
    }
    const config::LoadResult r = loader_.check(config::kRigFileName, text);
    if (!r.accepted || !r.config) {
        error = r.error.empty() ? std::string("rig.json: refused") : r.error;
        return false;
    }
    return true;
}

bool RigFileChecker::parse(std::string_view text, RigConfig& out, std::string& error) const
{
    if (!ok_) {
        error = "can't check rig.json: " + error_;
        return false;
    }
    const config::LoadResult r = loader_.check(config::kRigFileName, text);
    if (!r.accepted || !r.config) {
        error = r.error.empty() ? std::string("rig.json: refused") : r.error;
        return false;
    }
    RigConfig parsed;
    std::string why;
    if (!config::rigFromJson(*r.config, parsed, why)) {
        error = std::string(config::kRigFileName) + ": " + why;
        return false;
    }
    out = std::move(parsed);
    return true;
}

Serialised serialiseRig(const RigConfig& config, const RigFileChecker& checker)
{
    Serialised s;
    std::string text = config::rigToJson(config);
    if (!checker.check(text, s.error)) {
        return s;
    }
    s.ok = true;
    s.text = std::move(text);
    return s;
}

bool hasJsonComments(std::string_view text)
{
    bool inString = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (inString) {
            if (c == '\\') {
                ++i;  // skip the escaped character
            } else if (c == '"') {
                inString = false;
            }
            continue;
        }
        if (c == '"') {
            inString = true;
        } else if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*')) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> layerWarnings(const RigConfig& config)
{
    std::vector<std::string> out;
    const config::ActiveMasks active = config::activeMasks(config);
    for (const std::string& p : active.problems) {
        out.push_back(p);
    }
    return out;
}

// ---- Files ---------------------------------------------------------------------------------

const char* toString(FileState state)
{
    switch (state) {
    case FileState::Missing:
        return "missing";
    case FileState::Loaded:
        return "loaded";
    case FileState::Refused:
        return "refused";
    case FileState::Unreadable:
        return "unreadable";
    }
    return "unreadable";
}

RigFileRead readRigFile(const std::filesystem::path& file, const RigFileChecker& checker, const config::FileReader& reader)
{
    RigFileRead out;
    const config::FileRead r = reader ? reader(file) : config::readFileFromDisk(file);
    switch (r.status) {
    case config::FileRead::Status::Missing:
        if (!checker.parse(config::embeddedDefault(config::kRigFileName), out.config, out.error)) {
            out.state = FileState::Unreadable;
            out.error = "no rig.json, and the built-in default can't be read: " + out.error;
            return out;
        }
        out.state = FileState::Missing;
        return out;
    case config::FileRead::Status::Failed:
        out.state = FileState::Unreadable;
        out.error = r.error.empty() ? std::string("can't read the file") : r.error;
        return out;
    case config::FileRead::Status::Ok:
        break;
    }
    out.text = r.text;
    if (!checker.parse(r.text, out.config, out.error)) {
        out.state = FileState::Refused;
        out.config = RigConfig();
        return out;
    }
    out.state = FileState::Loaded;
    out.hasComments = hasJsonComments(r.text);
    return out;
}

RigWriteResult writeRigFile(const std::filesystem::path& file, const RigConfig& config, const RigFileChecker& checker,
                            const testmask::ReplaceFileFn& replace, const DiskState* expected, const config::FileReader& reader)
{
    RigWriteResult result;
    Serialised s = serialiseRig(config, checker);
    if (!s.ok) {
        result.refused = true;
        result.error = "not written, the layer would refuse it: " + s.error;
        return result;
    }
    if (expected != nullptr) {
        const config::FileRead now = reader ? reader(file) : config::readFileFromDisk(file);
        if (now.status == config::FileRead::Status::Failed) {
            result.error = "can't read rig.json to check it wasn't changed meanwhile: " + now.error + "; not written";
            return result;
        }
        const bool exists = now.status == config::FileRead::Status::Ok;
        if (exists != expected->exists || (exists && now.text != expected->text)) {
            result.conflict = true;
            result.error = !exists ? "rig.json was deleted outside the launcher; not written"
                           : !expected->exists ? "rig.json was created outside the launcher; not written"
                                               : "rig.json was changed outside the launcher; not written";
            return result;
        }
    }
    if (!testmask::writeFileAtomic(file, s.text, replace, result.error)) {
        return result;
    }
    result.ok = true;
    result.text = std::move(s.text);
    return result;
}

RigReplaceResult replaceRigWithDefaults(const std::filesystem::path& file, const testmask::ReplaceFileFn& replace,
                                        const config::FileReader& reader)
{
    RigReplaceResult result;
    const std::string_view def = config::embeddedDefault(config::kRigFileName);
    if (def.empty()) {
        result.error = "no default rig.json built into srxr_config";
        return result;
    }
    const config::FileRead now = reader ? reader(file) : config::readFileFromDisk(file);
    if (now.status == config::FileRead::Status::Failed) {
        result.error = "can't read rig.json to keep a copy (" + now.error + "); left as it is";
        return result;
    }
    if (now.status == config::FileRead::Status::Ok) {
        std::filesystem::path backup = file;
        backup += ".bak";
        std::string error;
        if (!testmask::writeFileAtomic(backup, now.text, replace, error)) {
            result.error = "can't keep the old rig.json as " + config::pathToUtf8(backup.filename()) + " (" + error + "); left as it is";
            return result;
        }
        result.backup = backup;
    }
    const std::string text(def);
    if (!testmask::writeFileAtomic(file, text, replace, result.error)) {
        return result;
    }
    result.ok = true;
    result.text = text;
    return result;
}

}  // namespace srxr::frontend::rigmask
