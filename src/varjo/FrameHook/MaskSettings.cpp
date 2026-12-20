#include "MaskSettings.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace srxr
{
namespace
{
// The documented defaults (README and MaskSettings.h). A 0.6 x 0.35 x 0.4 m box,
// 0.35 m below and 0.5 m in front of the reference space origin: where both hands sit
// on a wheel rim when the space was recentred in the driving position.
constexpr float kDefaultBoxCenterM[3] = {0.0f, -0.35f, -0.5f};
constexpr float kDefaultBoxSizeM[3] = {0.6f, 0.35f, 0.4f};
constexpr float kDefaultNearM = 0.05f;
constexpr float kDefaultFarM = 100.0f;
// The views the mask was drawn with and the views the game submits count as the same
// within these (the "pose mismatch" count in the mask summary line).
constexpr float kDefaultPoseMatchMm = 1.0f;
constexpr float kDefaultPoseMatchDeg = 0.1f;

constexpr const char* kEnvPrefix = "SRXR_MASK_";
constexpr const char* kKeys[] = {"mode", "box_anchor", "box_center_m", "box_size_m", "box_rotation_deg", "force_alpha_one", "near_m", "far_m", "pose_match_mm", "pose_match_deg"};

std::string_view trim(std::string_view text)
{
    const char* const space = " \t\r\n";
    const size_t first = text.find_first_not_of(space);
    if (first == std::string_view::npos) {
        return {};
    }
    const size_t last = text.find_last_not_of(space);
    return text.substr(first, last - first + 1);
}

// A decimal number: optional sign, digits with an optional '.', optional exponent.
// Written out because strtof follows the process locale (a game may set one with a
// decimal comma) and floating-point from_chars isn't on every toolchain yet.
bool parseFloat(std::string_view text, float& out)
{
    text = trim(text);
    if (text.empty() || text.size() > 32) {
        return false;
    }
    size_t i = 0;
    bool negative = false;
    if (text[i] == '+' || text[i] == '-') {
        negative = text[i] == '-';
        ++i;
    }
    double value = 0.0;
    int digits = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        value = value * 10.0 + (text[i] - '0');
        ++i;
        ++digits;
    }
    if (i < text.size() && text[i] == '.') {
        ++i;
        double scale = 0.1;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            value += (text[i] - '0') * scale;
            scale *= 0.1;
            ++i;
            ++digits;
        }
    }
    if (digits == 0) {
        return false;
    }
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        bool negativeExponent = false;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
            negativeExponent = text[i] == '-';
            ++i;
        }
        int exponent = 0;
        int exponentDigits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9' && exponent < 100) {
            exponent = exponent * 10 + (text[i] - '0');
            ++i;
            ++exponentDigits;
        }
        if (exponentDigits == 0) {
            return false;
        }
        value *= std::pow(10.0, negativeExponent ? -exponent : exponent);
    }
    if (i != text.size()) {
        return false;
    }
    value = negative ? -value : value;
    if (!std::isfinite(value) || std::fabs(value) > 1.0e6) {
        return false;
    }
    out = static_cast<float>(value);
    return true;
}

bool parseFloat3(std::string_view text, float (&out)[3])
{
    float values[3] = {};
    for (int k = 0; k < 3; ++k) {
        const size_t comma = text.find(',');
        const std::string_view part = k < 2 ? text.substr(0, comma) : text;
        if ((k < 2 && comma == std::string_view::npos) || !parseFloat(part, values[k])) {
            return false;
        }
        if (k < 2) {
            text.remove_prefix(comma + 1);
        }
    }
    for (int k = 0; k < 3; ++k) {
        out[k] = values[k];
    }
    return true;
}

std::string quoted(std::string_view text) { return "\"" + std::string(text) + "\""; }
}  // namespace

MaskSettings defaultMaskSettings()
{
    MaskSettings settings;
    for (int k = 0; k < 3; ++k) {
        settings.boxCenterM[k] = kDefaultBoxCenterM[k];
        settings.boxSizeM[k] = kDefaultBoxSizeM[k];
        settings.boxRotationDeg[k] = 0.0f;
    }
    settings.mode = LayerMode::PassThrough;  // M2's "the game looks unchanged" stays the default
    settings.anchor = BoxAnchor::ReferenceSpace;
    settings.forceAlphaOne = true;
    settings.nearM = kDefaultNearM;
    settings.farM = kDefaultFarM;
    settings.poseMatchMm = kDefaultPoseMatchMm;
    settings.poseMatchDeg = kDefaultPoseMatchDeg;
    return settings;
}

const char* toString(LayerMode mode)
{
    switch (mode) {
    case LayerMode::Off:
        return "off";
    case LayerMode::PassThrough:
        return "passthrough";
    case LayerMode::Mask:
        return "mask";
    }
    return "?";
}

const char* toString(BoxAnchor anchor)
{
    switch (anchor) {
    case BoxAnchor::ReferenceSpace:
        return "reference_space";
    case BoxAnchor::FirstHeadPose:
        return "first_head_pose";
    }
    return "?";
}

bool applyMaskSetting(std::string_view key, std::string_view value, MaskSettings& settings, std::string& error)
{
    key = trim(key);
    value = trim(value);
    MaskSettings next = settings;
    bool ok = false;
    const char* expected = "";
    if (key == "mode") {
        expected = "off, passthrough or mask";
        ok = true;
        if (value == "off") {
            next.mode = LayerMode::Off;
        } else if (value == "passthrough") {
            next.mode = LayerMode::PassThrough;
        } else if (value == "mask") {
            next.mode = LayerMode::Mask;
        } else {
            ok = false;
        }
    } else if (key == "box_anchor") {
        expected = "reference_space or first_head_pose";
        ok = true;
        if (value == "reference_space") {
            next.anchor = BoxAnchor::ReferenceSpace;
        } else if (value == "first_head_pose") {
            next.anchor = BoxAnchor::FirstHeadPose;
        } else {
            ok = false;
        }
    } else if (key == "box_center_m") {
        expected = "three numbers x, y, z in metres";
        ok = parseFloat3(value, next.boxCenterM);
    } else if (key == "box_size_m") {
        expected = "three numbers > 0: width, height, depth in metres";
        ok = parseFloat3(value, next.boxSizeM) && next.boxSizeM[0] > 0.0f && next.boxSizeM[1] > 0.0f && next.boxSizeM[2] > 0.0f;
    } else if (key == "box_rotation_deg") {
        expected = "three numbers: yaw, pitch, roll in degrees";
        ok = parseFloat3(value, next.boxRotationDeg);
    } else if (key == "force_alpha_one") {
        expected = "true or false";
        ok = true;
        if (value == "true") {
            next.forceAlphaOne = true;
        } else if (value == "false") {
            next.forceAlphaOne = false;
        } else {
            ok = false;
        }
    } else if (key == "near_m") {
        expected = "a number > 0 in metres";
        ok = parseFloat(value, next.nearM) && next.nearM > 0.0f;
    } else if (key == "far_m") {
        expected = "a number > 0 in metres";
        ok = parseFloat(value, next.farM) && next.farM > 0.0f;
    } else if (key == "pose_match_mm") {
        expected = "a number > 0 in millimetres";
        ok = parseFloat(value, next.poseMatchMm) && next.poseMatchMm > 0.0f;
    } else if (key == "pose_match_deg") {
        expected = "a number > 0 in degrees";
        ok = parseFloat(value, next.poseMatchDeg) && next.poseMatchDeg > 0.0f;
    } else {
        error = "unknown field " + quoted(key);
        return false;
    }
    if (!ok) {
        error = "field " + std::string(key) + ": " + quoted(value) + " is not " + expected;
        return false;
    }
    settings = next;
    return true;
}

bool checkMaskSettings(const MaskSettings& settings, std::string& error)
{
    if (!(settings.nearM < settings.farM)) {
        error = "field far_m: must be greater than near_m";
        return false;
    }
    return true;
}

bool parseMaskSettingsText(std::string_view text, MaskSettings& settings, std::string& error)
{
    MaskSettings next = settings;
    size_t lineNumber = 0;
    while (!text.empty()) {
        ++lineNumber;
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (lineNumber == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF && static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.remove_prefix(3);  // a UTF-8 byte order mark from Notepad
        }
        const size_t hash = line.find('#');
        line = trim(line.substr(0, hash));
        if (line.empty()) {
            continue;
        }
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            error = "line " + std::to_string(lineNumber) + ": expected key = value";
            return false;
        }
        std::string fieldError;
        if (!applyMaskSetting(line.substr(0, equals), line.substr(equals + 1), next, fieldError)) {
            error = "line " + std::to_string(lineNumber) + ": " + fieldError;
            return false;
        }
    }
    std::string checkError;
    if (!checkMaskSettings(next, checkError)) {
        error = checkError;
        return false;
    }
    settings = next;
    return true;
}

MaskSettingsLoad loadMaskSettings(const std::optional<std::string>& fileText, const std::string& filePathForLog, const EnvironmentLookup& env)
{
    MaskSettingsLoad load;
    load.settings = defaultMaskSettings();
    if (fileText.has_value()) {
        std::string error;
        if (parseMaskSettingsText(*fileText, load.settings, error)) {
            load.logLines.push_back("Mask settings: read " + filePathForLog);
        } else {
            load.logLines.push_back("Mask settings: refused " + filePathForLog + " (" + error + "); its values are ignored");
        }
    } else {
        load.logLines.push_back("Mask settings: no file " + (filePathForLog.empty() ? std::string("(no config folder)") : filePathForLog) + "; defaults");
    }

    if (env) {
        MaskSettings fromEnvironment = load.settings;
        std::vector<std::string> accepted;
        for (const char* key : kKeys) {
            std::string name = kEnvPrefix;
            for (const char* c = key; *c != '\0'; ++c) {
                name += static_cast<char>(*c >= 'a' && *c <= 'z' ? *c - 'a' + 'A' : *c);
            }
            const std::optional<std::string> value = env(name.c_str());
            if (!value.has_value()) {
                continue;
            }
            std::string error;
            if (applyMaskSetting(key, *value, fromEnvironment, error)) {
                accepted.push_back(name + "=" + *value);
            } else {
                load.logLines.push_back("Mask settings: refused " + name + " (" + error + ")");
            }
        }
        // Checked once, after every variable: a pair such as near_m and far_m may only
        // be consistent together. If the result fails, all the variables are refused.
        std::string error;
        if (!accepted.empty() && checkMaskSettings(fromEnvironment, error)) {
            load.settings = fromEnvironment;
            for (const std::string& item : accepted) {
                load.logLines.push_back("Mask settings: " + item + " from the environment");
            }
        } else if (!accepted.empty()) {
            load.logLines.push_back("Mask settings: refused the SRXR_MASK_* variables together (" + error + ")");
        }
    }
    load.logLines.push_back("Mask settings used: " + describeMaskSettings(load.settings));
    return load;
}

MaskSettingsLoad loadMaskSettingsFromSystem()
{
    std::filesystem::path file;
    EnvironmentLookup env;
#if defined(_WIN32)
    wchar_t* base = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&base, &length, L"LOCALAPPDATA") == 0 && base != nullptr) {
        if (base[0] != L'\0') {
            file = std::filesystem::path(base) / "SimRacingXR" / "config" / "test-mask.cfg";
        }
        std::free(base);
    }
    env = [](const char* name) -> std::optional<std::string> {
        char* value = nullptr;
        size_t size = 0;
        if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
            return std::nullopt;
        }
        std::string text(value);
        std::free(value);
        return text;
    };
#else
    env = [](const char* name) -> std::optional<std::string> {
        const char* value = std::getenv(name);
        return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
    };
#endif
    std::optional<std::string> text;
    if (!file.empty()) {
        std::ifstream in(file, std::ios::binary);
        if (in) {
            text = std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    }
    // C++17: u8string() is a std::string of UTF-8 bytes (the log is UTF-8).
    return loadMaskSettings(text, file.u8string(), env);
}

std::string describeMaskSettings(const MaskSettings& s)
{
    char text[400];
    std::snprintf(text, sizeof(text),
        "mode=%s box_anchor=%s box_center_m=%.3f,%.3f,%.3f box_size_m=%.3f,%.3f,%.3f box_rotation_deg=%.1f,%.1f,%.1f force_alpha_one=%s near_m=%.3f far_m=%.1f pose_match_mm=%.2f pose_match_deg=%.2f",
        toString(s.mode), toString(s.anchor), s.boxCenterM[0], s.boxCenterM[1], s.boxCenterM[2], s.boxSizeM[0], s.boxSizeM[1], s.boxSizeM[2],
        s.boxRotationDeg[0], s.boxRotationDeg[1], s.boxRotationDeg[2], s.forceAlphaOne ? "true" : "false", s.nearM, s.farM, s.poseMatchMm, s.poseMatchDeg);
    return text;
}
}  // namespace srxr
