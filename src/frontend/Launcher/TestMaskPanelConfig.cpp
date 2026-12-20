// TestMaskPanelConfig: the "testMaskPanel" section of launcher.json (M3; SR-14).
#include "TestMaskPanelConfig.h"

#include "JsonValue.h"
#include "LauncherLogic.h"  // pathToUtf8
#include "SrxrCli.h"        // gameListSearchPaths

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <system_error>

namespace srxr::frontend::testmask {

namespace json = srxr::config::json;  // the reader moved to src/config (srxr_config)

namespace {

constexpr const char* kSection = "testMaskPanel";
constexpr std::int64_t kMinWriteIntervalMs = 10;    // schema minimum
constexpr std::int64_t kMaxWriteIntervalMs = 2000;  // schema maximum

std::string joinNames(const std::vector<std::string>& names)
{
    std::string out;
    for (const std::string& n : names) {
        out += (out.empty() ? "" : ", ") + n;
    }
    return out;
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

    // An object with exactly these members (all required, no others).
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

    bool number(const json::Value& v, const std::string& field, float& out)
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

    bool triple(const json::Value& v, const std::string& field, float (&out)[3])
    {
        if (v.type != json::Type::Array || v.items.size() != 3) {
            return fail(v, field, "must be an array of three numbers");
        }
        float values[3] = {};
        for (std::size_t k = 0; k < 3; ++k) {
            if (!number(v.items[k], field + "[" + std::to_string(k) + "]", values[k])) {
                return false;
            }
        }
        for (int k = 0; k < 3; ++k) {
            out[k] = values[k];
        }
        return true;
    }

    bool range(const json::Value& v, const std::string& field, bool positiveMin, Range& out)
    {
        if (!object(v, field, {"min", "max"})) {
            return false;
        }
        Range r;
        if (!number(*v.find("min"), field + ".min", r.min) || !number(*v.find("max"), field + ".max", r.max)) {
            return false;
        }
        if (positiveMin && !(r.min > 0.0f)) {
            return fail(*v.find("min"), field + ".min", "must be greater than 0");
        }
        if (!(r.min < r.max)) {
            return fail(*v.find("max"), field + ".max", "must be greater than min");
        }
        out = r;
        return true;
    }

    // Each of the three values (times factor, for a unit change) inside the range.
    bool inside(const json::Value& v, const std::string& field, const float (&values)[3], float factor, const Range& r,
                const std::string& rangeField, std::size_t first = 0, std::size_t count = 3)
    {
        for (std::size_t k = first; k < first + count; ++k) {
            const float shown = values[k] * factor;
            if (shown < r.min || shown > r.max) {
                return fail(v.items[k], field + "[" + std::to_string(k) + "]", "is outside " + rangeField);
            }
        }
        return true;
    }

private:
    std::string error_;
};

}  // namespace

PanelConfigResult parsePanelConfig(std::string_view launcherJsonText)
{
    PanelConfigResult result;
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
    PanelConfig c;
    auto done = [&]() {
        result.error = check.error();
        return result;
    };
    if (!check.object(*section, s, {"writeIntervalMs", "maxBoxSizeM", "defaults", "ranges"})) {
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

    const json::Value& maxSize = *section->find("maxBoxSizeM");
    if (!check.number(maxSize, s + ".maxBoxSizeM", c.maxBoxSizeM)) {
        return done();
    }
    if (!(c.maxBoxSizeM > 0.0f)) {
        check.fail(maxSize, s + ".maxBoxSizeM", "must be greater than 0");
        return done();
    }

    const json::Value& ranges = *section->find("ranges");
    const std::string r = s + ".ranges";
    if (!check.object(ranges, r, {"holeScalePercent", "boxSizeCm", "boxCenterCm", "pitchRollDeg", "yawDeg"}) ||
        !check.range(*ranges.find("holeScalePercent"), r + ".holeScalePercent", true, c.holeScalePercent) ||
        !check.range(*ranges.find("boxSizeCm"), r + ".boxSizeCm", true, c.boxSizeCm) ||
        !check.range(*ranges.find("boxCenterCm"), r + ".boxCenterCm", false, c.boxCenterCm) ||
        !check.range(*ranges.find("pitchRollDeg"), r + ".pitchRollDeg", false, c.pitchRollDeg) ||
        !check.range(*ranges.find("yawDeg"), r + ".yawDeg", false, c.yawDeg)) {
        return done();
    }

    const json::Value& defaults = *section->find("defaults");
    const std::string d = s + ".defaults";
    if (!check.object(defaults, d, {"mode", "boxCenterM", "boxSizeM", "boxRotationDeg"})) {
        return done();
    }
    const json::Value& mode = *defaults.find("mode");
    if (mode.type != json::Type::String || !parseMode(mode.text, c.defaults.mode) || mode.text != toString(c.defaults.mode)) {
        check.fail(mode, d + ".mode", "must be \"off\", \"passthrough\" or \"mask\"");
        return done();
    }
    const json::Value& center = *defaults.find("boxCenterM");
    const json::Value& size = *defaults.find("boxSizeM");
    const json::Value& rotation = *defaults.find("boxRotationDeg");
    if (!check.triple(center, d + ".boxCenterM", c.defaults.centerM) || !check.triple(size, d + ".boxSizeM", c.defaults.sizeM) ||
        !check.triple(rotation, d + ".boxRotationDeg", c.defaults.rotationDeg)) {
        return done();
    }
    for (std::size_t k = 0; k < 3; ++k) {
        if (!(c.defaults.sizeM[k] > 0.0f)) {
            check.fail(size.items[k], d + ".boxSizeM[" + std::to_string(k) + "]", "must be greater than 0");
            return done();
        }
        if (c.defaults.sizeM[k] > c.maxBoxSizeM) {
            check.fail(size.items[k], d + ".boxSizeM[" + std::to_string(k) + "]", "must be at most maxBoxSizeM");
            return done();
        }
    }
    if (c.boxSizeCm.max / 100.0f * c.holeScalePercent.max / 100.0f > c.maxBoxSizeM) {
        check.fail(*ranges.find("holeScalePercent"), r + ".holeScalePercent.max",
                   "times boxSizeCm.max gives a size above maxBoxSizeM (the layer's limit)");
        return done();
    }
    if (!check.inside(center, d + ".boxCenterM", c.defaults.centerM, 100.0f, c.boxCenterCm, r + ".boxCenterCm") ||
        !check.inside(size, d + ".boxSizeM", c.defaults.sizeM, 100.0f, c.boxSizeCm, r + ".boxSizeCm") ||
        !check.inside(rotation, d + ".boxRotationDeg", c.defaults.rotationDeg, 1.0f, c.yawDeg, r + ".yawDeg", 0, 1) ||
        !check.inside(rotation, d + ".boxRotationDeg", c.defaults.rotationDeg, 1.0f, c.pitchRollDeg, r + ".pitchRollDeg", 1, 2)) {
        return done();
    }
    if (!(c.holeScalePercent.min <= 100.0f && c.holeScalePercent.max >= 100.0f)) {
        check.fail(*ranges.find("holeScalePercent"), r + ".holeScalePercent", "must include 100 (the size as read)");
        return done();
    }

    result.ok = true;
    result.config = c;
    return result;
}

PanelConfigLoad loadPanelConfig(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir, const IsFileFn& isFile,
                                const ReadTextFn& readText)
{
    PanelConfigLoad load;
    const std::vector<std::filesystem::path> candidates = cli::gameListSearchPaths(dataRoot, exeDir);
    std::vector<std::string> looked;
    for (const std::filesystem::path& file : candidates) {
        looked.push_back(pathToUtf8(file));
        if (!isFile(file)) {
            continue;
        }
        const std::optional<std::string> text = readText(file);
        if (!text) {
            load.error = "can't read " + pathToUtf8(file);
            return load;
        }
        const PanelConfigResult parsed = parsePanelConfig(*text);
        if (parsed.sectionMissing) {
            load.notes.push_back(pathToUtf8(file) + " has no testMaskPanel section; looking further");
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
    load.error = "no launcher.json with a testMaskPanel section; looked for " + joinNames(looked);
    return load;
}

bool isFileStd(const std::filesystem::path& file)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec);
}

std::optional<std::string> readTextFileStd(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::in | std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        return std::nullopt;
    }
    return text.str();
}

}  // namespace srxr::frontend::testmask
