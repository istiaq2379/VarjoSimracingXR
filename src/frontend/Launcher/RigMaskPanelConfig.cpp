// RigMaskPanelConfig: limits from rig.schema.json and launcher.json's rigMaskPanel (M4; SR-14).
#include "RigMaskPanelConfig.h"

#include "EmbeddedConfig.h"
#include "JsonValue.h"
#include "LauncherLogic.h"  // pathToUtf8
#include "SrxrCli.h"        // gameListSearchPaths

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace srxr::frontend::rigmask {

namespace json = srxr::config::json;

namespace {

constexpr const char* kSection = "rigMaskPanel";
constexpr std::int64_t kMinWriteIntervalMs = 10;    // launcher.schema.json minimum
constexpr std::int64_t kMaxWriteIntervalMs = 2000;  // launcher.schema.json maximum

// ---- The schema --------------------------------------------------------------------

const json::Value* walk(const json::Value& root, std::initializer_list<const char*> path)
{
    const json::Value* v = &root;
    for (const char* name : path) {
        if (v->type != json::Type::Object) {
            return nullptr;
        }
        v = v->find(name);
        if (v == nullptr) {
            return nullptr;
        }
    }
    return v;
}

std::string pathText(std::initializer_list<const char*> path)
{
    std::string out = "#";
    for (const char* name : path) {
        out += "/";
        out += name;
    }
    return out;
}

class SchemaReader {
public:
    explicit SchemaReader(const json::Value& root) : root_(root) {}
    const std::string& error() const { return error_; }

    // minimum (or exclusiveMinimum) and maximum of the schema object at path.
    bool limit(std::initializer_list<const char*> path, Limit& out)
    {
        const json::Value* at = walk(root_, path);
        if (at == nullptr || at->type != json::Type::Object) {
            return fail(pathText(path) + ": missing");
        }
        const json::Value* min = at->find("minimum");
        const json::Value* exclusiveMin = at->find("exclusiveMinimum");
        const json::Value* max = at->find("maximum");
        Limit l;
        if (min != nullptr && min->type == json::Type::Number) {
            l.min = min->number;
        } else if (exclusiveMin != nullptr && exclusiveMin->type == json::Type::Number) {
            l.min = exclusiveMin->number;
            l.exclusiveMin = true;
        } else {
            return fail(pathText(path) + ": no minimum or exclusiveMinimum");
        }
        if (max == nullptr || max->type != json::Type::Number) {
            return fail(pathText(path) + ": no maximum");
        }
        l.max = max->number;
        if (!(l.min < l.max)) {
            return fail(pathText(path) + ": minimum must be below maximum");
        }
        out = l;
        return true;
    }

    bool intLimit(std::initializer_list<const char*> path, IntLimit& out)
    {
        Limit l;
        if (!limit(path, l)) {
            return false;
        }
        if (l.exclusiveMin || l.min != std::floor(l.min) || l.max != std::floor(l.max) || std::fabs(l.min) > 1.0e9 ||
            std::fabs(l.max) > 1.0e9) {
            return fail(pathText(path) + ": needs a whole-number minimum and maximum");
        }
        out.min = static_cast<int>(l.min);
        out.max = static_cast<int>(l.max);
        return true;
    }

private:
    bool fail(const std::string& what)
    {
        if (error_.empty()) {
            error_ = what;
        }
        return false;
    }

    const json::Value& root_;
    std::string error_;
};

// ---- launcher.json -----------------------------------------------------------------

std::string joinNames(const std::vector<std::string>& names)
{
    std::string out;
    for (const std::string& n : names) {
        out += (out.empty() ? "" : ", ") + n;
    }
    return out;
}

std::string number(double v)
{
    return json::formatNumber(v);
}

class Checker {
public:
    const std::string& error() const { return error_; }

    bool fail(const json::Value& at, const std::string& field, const std::string& what)
    {
        if (error_.empty()) {
            error_ = field + " (line " + std::to_string(at.line) + " column " + std::to_string(at.column) + "): " + what;
        }
        return false;
    }

    bool object(const json::Value& v, const std::string& field, const std::vector<std::string>& members)
    {
        if (v.type != json::Type::Object) {
            return fail(v, field, std::string("must be an object, not ") + json::toString(v.type));
        }
        for (const auto& m : v.members) {
            if (std::find(members.begin(), members.end(), m.first) == members.end()) {
                return fail(m.second, field + "." + m.first, "unknown field (allowed: " + joinNames(members) + ")");
            }
        }
        for (const std::string& name : members) {
            if (v.find(name) == nullptr) {
                return fail(v, field + "." + name, "missing (required)");
            }
        }
        return true;
    }

    bool numberValue(const json::Value& v, const std::string& field, float& out)
    {
        if (v.type != json::Type::Number) {
            return fail(v, field, std::string("must be a number, not ") + json::toString(v.type));
        }
        if (!std::isfinite(v.number) || std::fabs(v.number) > 1.0e6) {
            return fail(v, field, "must be a number from -1000000 to 1000000");
        }
        out = static_cast<float>(v.number);
        return true;
    }

    // A range with min < max, inside [lo, hi] (the schema's limit in the slider's unit).
    // positiveMin: min must be > 0 as well.
    bool range(const json::Value& v, const std::string& field, double lo, double hi, bool positiveMin, Range& out)
    {
        if (!object(v, field, {"min", "max"})) {
            return false;
        }
        Range r;
        const json::Value& min = *v.find("min");
        const json::Value& max = *v.find("max");
        if (!numberValue(min, field + ".min", r.min) || !numberValue(max, field + ".max", r.max)) {
            return false;
        }
        if (positiveMin && !(r.min > 0.0f)) {
            return fail(min, field + ".min", "must be greater than 0");
        }
        if (!(r.min < r.max)) {
            return fail(max, field + ".max", "must be greater than min");
        }
        if (static_cast<double>(r.min) < lo) {
            return fail(min, field + ".min", "must be at least " + number(lo) + " (rig.schema.json)");
        }
        if (static_cast<double>(r.max) > hi) {
            return fail(max, field + ".max", "must be at most " + number(hi) + " (rig.schema.json)");
        }
        out = r;
        return true;
    }

private:
    std::string error_;
};

}  // namespace

RigLimitsResult rigLimitsFromSchema(std::string_view schemaText)
{
    RigLimitsResult result;
    const json::ParseResult parsed = json::parse(schemaText);
    if (!parsed.ok) {
        result.error = "rig.schema.json is not valid JSON: " + parsed.error;
        return result;
    }
    SchemaReader r(parsed.value);
    RigLimits l;
    const bool ok = r.limit({"$defs", "position_m", "items"}, l.positionM) && r.limit({"$defs", "rotation_deg", "items"}, l.rotationDeg) &&
                    r.limit({"$defs", "size_m"}, l.sizeM) && r.limit({"$defs", "mask", "properties", "margin_m"}, l.marginM) &&
                    r.limit({"$defs", "soft_m"}, l.softM) && r.limit({"$defs", "real_world"}, l.realWorld) &&
                    r.intLimit({"$defs", "edges", "properties", "steps"}, l.steps) && r.intLimit({"$defs", "segments"}, l.segments);
    if (!ok) {
        result.error = "rig.schema.json: " + r.error();
        return result;
    }
    result.ok = true;
    result.limits = l;
    return result;
}

RigLimitsResult embeddedRigLimits()
{
    const std::string_view schema = config::embeddedSchema("rig.json");
    if (schema.empty()) {
        RigLimitsResult result;
        result.error = "no rig.schema.json built into srxr_config";
        return result;
    }
    return rigLimitsFromSchema(schema);
}

RigPanelConfigResult parseRigPanelConfig(std::string_view launcherJsonText, const RigLimits& limits)
{
    RigPanelConfigResult result;
    const json::ParseResult parsed = json::parse(launcherJsonText);
    if (!parsed.ok) {
        result.error = "not valid JSON: " + parsed.error;
        return result;
    }
    const json::Value& root = parsed.value;
    if (root.type != json::Type::Object) {
        result.error = "(top level): must be an object, not " + std::string(json::toString(root.type));
        return result;
    }
    const json::Value* section = root.find(kSection);
    if (section == nullptr) {
        result.sectionMissing = true;
        result.error = std::string(kSection) + ": missing";
        return result;
    }
    const std::string s = kSection;
    Checker check;
    RigPanelConfig c;
    auto done = [&]() {
        result.error = check.error();
        return result;
    };
    if (!check.object(*section, s, {"writeIntervalMs", "ranges"})) {
        return done();
    }
    const json::Value& interval = *section->find("writeIntervalMs");
    if (interval.type != json::Type::Number || !interval.integer) {
        check.fail(interval, s + ".writeIntervalMs", "must be an integer");
        return done();
    }
    if (interval.number < static_cast<double>(kMinWriteIntervalMs) || interval.number > static_cast<double>(kMaxWriteIntervalMs)) {
        check.fail(interval, s + ".writeIntervalMs",
                   "must be from " + std::to_string(kMinWriteIntervalMs) + " to " + std::to_string(kMaxWriteIntervalMs));
        return done();
    }
    c.writeIntervalMs = static_cast<std::int64_t>(interval.number);

    const json::Value& ranges = *section->find("ranges");
    const std::string r = s + ".ranges";
    const double big = 1.0e6;
    if (!check.object(ranges, r, {"holeScalePercent", "positionCm", "pitchRollDeg", "yawDeg", "sizeCm", "radiusCm", "marginCm"}) ||
        !check.range(*ranges.find("holeScalePercent"), r + ".holeScalePercent", -big, big, true, c.holeScalePercent) ||
        !check.range(*ranges.find("positionCm"), r + ".positionCm", limits.positionM.min * 100.0, limits.positionM.max * 100.0, false,
                     c.positionCm) ||
        !check.range(*ranges.find("pitchRollDeg"), r + ".pitchRollDeg", limits.rotationDeg.min, limits.rotationDeg.max, false,
                     c.pitchRollDeg) ||
        !check.range(*ranges.find("yawDeg"), r + ".yawDeg", limits.rotationDeg.min, limits.rotationDeg.max, false, c.yawDeg) ||
        !check.range(*ranges.find("sizeCm"), r + ".sizeCm", limits.sizeM.min * 100.0, limits.sizeM.max * 100.0, true, c.sizeCm) ||
        !check.range(*ranges.find("radiusCm"), r + ".radiusCm", limits.sizeM.min * 100.0, limits.sizeM.max * 100.0, true, c.radiusCm) ||
        !check.range(*ranges.find("marginCm"), r + ".marginCm", limits.marginM.min * 100.0, limits.marginM.max * 100.0, false,
                     c.marginCm)) {
        return done();
    }
    const json::Value& scale = *ranges.find("holeScalePercent");
    if (!(c.holeScalePercent.min <= 100.0f && c.holeScalePercent.max >= 100.0f)) {
        check.fail(scale, r + ".holeScalePercent", "must include 100 (the size as read)");
        return done();
    }
    const double maxScale = static_cast<double>(c.holeScalePercent.max) / 100.0;
    const double maxSizeCm = limits.sizeM.max * 100.0;
    if (static_cast<double>(c.sizeCm.max) * maxScale > maxSizeCm) {
        check.fail(scale, r + ".holeScalePercent.max",
                   "times sizeCm.max gives a size above " + number(maxSizeCm) + " cm (rig.schema.json's size_m maximum)");
        return done();
    }
    if (static_cast<double>(c.radiusCm.max) * maxScale > maxSizeCm) {
        check.fail(scale, r + ".holeScalePercent.max",
                   "times radiusCm.max gives a size above " + number(maxSizeCm) + " cm (rig.schema.json's size_m maximum)");
        return done();
    }
    result.ok = true;
    result.config = c;
    return result;
}

RigPanelConfigLoad loadRigPanelConfig(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir,
                                      const testmask::IsFileFn& isFile, const testmask::ReadTextFn& readText,
                                      const RigLimits& limits)
{
    RigPanelConfigLoad load;
    std::vector<std::string> looked;
    for (const std::filesystem::path& file : cli::gameListSearchPaths(dataRoot, exeDir)) {
        looked.push_back(pathToUtf8(file));
        if (!isFile(file)) {
            continue;
        }
        const std::optional<std::string> text = readText(file);
        if (!text) {
            load.error = "can't read " + pathToUtf8(file);
            return load;
        }
        const RigPanelConfigResult parsed = parseRigPanelConfig(*text, limits);
        if (parsed.sectionMissing) {
            load.notes.push_back(pathToUtf8(file) + " has no rigMaskPanel section; looking further");
            continue;
        }
        if (!parsed.ok) {
            load.error = pathToUtf8(file) + " is refused: " + parsed.error;
            return load;
        }
        load.ok = true;
        load.config = parsed.config;
        load.source = file;
        return load;
    }
    load.error = "no launcher.json with a rigMaskPanel section; looked for " + joinNames(looked);
    return load;
}

}  // namespace srxr::frontend::rigmask
