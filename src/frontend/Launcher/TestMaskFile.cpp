// TestMaskFile: the launcher's side of the layer's test mask file (M3; SR-14, IT-03).
#include "TestMaskFile.h"

#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace srxr::frontend::testmask {

namespace {

constexpr const char* kManagedKeys[] = {kKeyMode, kKeyCenter, kKeySize, kKeyRotation};
// MaskSettings.cpp kKeys: the keys the layer accepts.
constexpr const char* kLayerKeys[] = {"mode",   "box_anchor", "box_center_m",  "box_size_m",     "box_rotation_deg", "force_alpha_one",
                                      "near_m", "far_m",      "pose_match_mm", "pose_match_deg", "live_reload_ms"};
constexpr int kMetreDecimals = 4;   // 0.1 mm
constexpr int kDegreeDecimals = 2;  // 0.01 degree

std::string_view trim(std::string_view text)
{
    const char* const space = " \t\r\n";
    const std::size_t first = text.find_first_not_of(space);
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = text.find_last_not_of(space);
    return text.substr(first, last - first + 1);
}

bool hasBom(std::string_view text)
{
    return text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
           static_cast<unsigned char>(text[2]) == 0xBF;
}

// The layer's number grammar (MaskSettings.cpp parseFloat): optional sign, digits with
// an optional '.', optional exponent; no locale.
bool parseNumber(std::string_view text, float& out)
{
    text = trim(text);
    if (text.empty() || text.size() > 32) {
        return false;
    }
    std::size_t i = 0;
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

bool parseTriple(std::string_view text, float (&out)[3])
{
    float values[3] = {};
    for (int k = 0; k < 3; ++k) {
        const std::size_t comma = text.find(',');
        if (k < 2 && comma == std::string_view::npos) {
            return false;
        }
        const std::string_view part = k < 2 ? text.substr(0, comma) : text;
        if (!parseNumber(part, values[k])) {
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

void copy3(const float (&from)[3], float (&to)[3])
{
    for (int k = 0; k < 3; ++k) {
        to[k] = from[k];
    }
}

bool equal3(const float (&a)[3], const float (&b)[3])
{
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

std::string quoted(std::string_view text)
{
    return "\"" + std::string(text) + "\"";
}

// One line of a file and its end: content without the line end, and the end itself
// ("\n", "\r\n" or "" for a last line without one).
struct Line {
    std::string_view content;
    std::string_view end;
};

std::vector<Line> splitLines(std::string_view text)
{
    std::vector<Line> lines;
    while (!text.empty()) {
        const std::size_t newline = text.find('\n');
        Line line;
        if (newline == std::string_view::npos) {
            line.content = text;
            text = {};
        } else {
            const bool crlf = newline > 0 && text[newline - 1] == '\r';
            line.content = text.substr(0, crlf ? newline - 1 : newline);
            line.end = text.substr(crlf ? newline - 1 : newline, crlf ? 2 : 1);
            text.remove_prefix(newline + 1);
        }
        lines.push_back(line);
    }
    return lines;
}

// The key of a "key = value" line (comment removed, trimmed), or empty.
std::string_view lineKey(std::string_view content)
{
    const std::string_view body = trim(content.substr(0, content.find('#')));
    const std::size_t equals = body.find('=');
    if (equals == std::string_view::npos) {
        return {};
    }
    return trim(body.substr(0, equals));
}

std::optional<std::string> readWholeFile(const std::filesystem::path& file, std::string& error)
{
    std::ifstream in(file, std::ios::in | std::ios::binary);
    if (!in) {
        error = "can't open the file";
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        error = "can't read the file";
        return std::nullopt;
    }
    return text.str();
}

}  // namespace

// ---- The values ----------------------------------------------------------------------

const char* toString(Mode mode)
{
    switch (mode) {
    case Mode::Off:
        return "off";
    case Mode::PassThrough:
        return "passthrough";
    case Mode::Mask:
        return "mask";
    }
    return "passthrough";
}

bool parseMode(std::string_view text, Mode& mode)
{
    text = trim(text);
    if (text == "off") {
        mode = Mode::Off;
    } else if (text == "passthrough") {
        mode = Mode::PassThrough;
    } else if (text == "mask") {
        mode = Mode::Mask;
    } else {
        return false;
    }
    return true;
}

bool operator==(const BoxValues& a, const BoxValues& b)
{
    return a.mode == b.mode && equal3(a.centerM, b.centerM) && equal3(a.sizeM, b.sizeM) && equal3(a.rotationDeg, b.rotationDeg);
}

bool operator!=(const BoxValues& a, const BoxValues& b)
{
    return !(a == b);
}

BoxValues PanelState::toValues() const
{
    BoxValues v;
    v.mode = mode;
    copy3(centerM, v.centerM);
    for (int k = 0; k < 3; ++k) {
        v.sizeM[k] = baseSizeM[k] * scalePercent / 100.0f;
    }
    copy3(rotationDeg, v.rotationDeg);
    return v;
}

PanelState PanelState::fromValues(const BoxValues& values)
{
    PanelState s;
    s.mode = values.mode;
    copy3(values.centerM, s.centerM);
    copy3(values.sizeM, s.baseSizeM);
    s.scalePercent = 100.0f;
    copy3(values.rotationDeg, s.rotationDeg);
    return s;
}

// ---- Keys ------------------------------------------------------------------------------

bool isManagedKey(std::string_view key)
{
    for (const char* k : kManagedKeys) {
        if (key == k) {
            return true;
        }
    }
    return false;
}

bool isLayerKey(std::string_view key)
{
    for (const char* k : kLayerKeys) {
        if (key == k) {
            return true;
        }
    }
    return false;
}

std::filesystem::path testMaskFilePath(const std::filesystem::path& dataRoot)
{
    if (dataRoot.empty()) {
        return {};
    }
    return (dataRoot / "SimRacingXR" / "config" / kFileName).lexically_normal();
}

// ---- Reading ---------------------------------------------------------------------------

bool clampBoxSize(BoxValues& values, float maxSizeM)
{
    if (!(maxSizeM > 0.0f)) {
        return false;
    }
    bool clamped = false;
    for (float& size : values.sizeM) {
        if (size > maxSizeM) {
            size = maxSizeM;
            clamped = true;
        }
    }
    return clamped;
}

ParseResult parseTestMaskText(std::string_view text, const BoxValues& defaults, float maxSizeM)
{
    ParseResult result;
    result.values = defaults;
    BoxValues next = defaults;
    const bool bom = hasBom(text);
    if (bom) {
        text.remove_prefix(3);
    }
    std::size_t lineNumber = 0;
    for (const Line& line : splitLines(text)) {
        ++lineNumber;
        const std::string_view body = trim(line.content.substr(0, line.content.find('#')));
        if (body.empty()) {
            continue;
        }
        const std::size_t equals = body.find('=');
        const std::string prefix = "line " + std::to_string(lineNumber) + ": ";
        if (equals == std::string_view::npos) {
            result.error = prefix + "expected key = value";
            return result;
        }
        const std::string_view key = trim(body.substr(0, equals));
        const std::string_view value = trim(body.substr(equals + 1));
        if (!isLayerKey(key)) {
            result.warnings.push_back(prefix + "field " + quoted(key) +
                                      " is not one the launcher knows; it is kept, but the layer refuses the whole file if it "
                                      "doesn't know it either");
            continue;
        }
        bool ok = true;
        const char* expected = "";
        if (key == kKeyMode) {
            expected = "off, passthrough or mask";
            ok = parseMode(value, next.mode);
        } else if (key == kKeyCenter) {
            expected = "three numbers x, y, z in metres";
            ok = parseTriple(value, next.centerM);
        } else if (key == kKeySize) {
            expected = maxSizeM > 0.0f ? "three numbers > 0 and at most the layer's limit: width, height, depth in metres"
                                       : "three numbers > 0: width, height, depth in metres";
            float size[3] = {};
            ok = parseTriple(value, size) && size[0] > 0.0f && size[1] > 0.0f && size[2] > 0.0f;
            if (ok && maxSizeM > 0.0f) {
                ok = size[0] <= maxSizeM && size[1] <= maxSizeM && size[2] <= maxSizeM;
            }
            if (ok) {
                copy3(size, next.sizeM);
            }
        } else if (key == kKeyRotation) {
            expected = "three numbers: yaw, pitch, roll in degrees";
            ok = parseTriple(value, next.rotationDeg);
        }
        if (!ok) {
            result.error = prefix + "field " + std::string(key) + ": " + quoted(value) + " is not " + expected;
            return result;
        }
    }
    result.ok = true;
    result.values = next;
    return result;
}

// ---- Writing ---------------------------------------------------------------------------

std::string formatNumber(float value, int decimals)
{
    if (decimals < 0) {
        decimals = 0;
    }
    if (decimals > 6) {
        decimals = 6;
    }
    long long scale = 1;
    for (int k = 0; k < decimals; ++k) {
        scale *= 10;
    }
    double v = static_cast<double>(value);
    if (!std::isfinite(v)) {
        v = 0.0;
    }
    const long long scaled = std::llround(v * static_cast<double>(scale));
    const bool negative = scaled < 0;
    const unsigned long long magnitude = negative ? static_cast<unsigned long long>(-scaled) : static_cast<unsigned long long>(scaled);
    const unsigned long long whole = magnitude / static_cast<unsigned long long>(scale);
    unsigned long long fraction = magnitude % static_cast<unsigned long long>(scale);
    std::string out = (negative && magnitude != 0) ? "-" : "";
    out += std::to_string(whole);
    if (fraction != 0) {
        std::string digits = std::to_string(fraction);
        digits.insert(0, static_cast<std::size_t>(decimals) - digits.size(), '0');
        while (!digits.empty() && digits.back() == '0') {
            digits.pop_back();
        }
        out += "." + digits;
    }
    return out;
}

std::string formatTriple(const float (&values)[3], int decimals)
{
    return formatNumber(values[0], decimals) + ", " + formatNumber(values[1], decimals) + ", " + formatNumber(values[2], decimals);
}

std::string managedValueText(std::string_view key, const BoxValues& values)
{
    if (key == kKeyMode) {
        return toString(values.mode);
    }
    if (key == kKeyCenter) {
        return formatTriple(values.centerM, kMetreDecimals);
    }
    if (key == kKeySize) {
        return formatTriple(values.sizeM, kMetreDecimals);
    }
    if (key == kKeyRotation) {
        return formatTriple(values.rotationDeg, kDegreeDecimals);
    }
    return {};
}

std::string newFileText(const BoxValues& values)
{
    std::string out =
        "# SimRacingXR test mask (M3), read by the SimRacingXR layer. Written by SimRacingXR_Launcher\n"
        "# (Test mask panel), which rewrites only mode and the box_* lines and keeps every other line.\n"
        "# box_center_m, box_size_m and box_rotation_deg apply while the game runs; mode needs a game restart.\n";
    for (const char* key : kManagedKeys) {
        out += std::string(key) + " = " + managedValueText(key, values) + "\n";
    }
    return out;
}

std::string mergeTestMaskText(std::string_view current, const BoxValues& values)
{
    if (current.empty()) {
        return newFileText(values);
    }
    std::string out;
    out.reserve(current.size() + 256);
    if (hasBom(current)) {
        out.append(current.substr(0, 3));
        current.remove_prefix(3);
    }
    const std::string eol = current.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
    bool seen[4] = {false, false, false, false};
    for (const Line& line : splitLines(current)) {
        const std::string_view key = lineKey(line.content);
        int managed = -1;
        for (int k = 0; k < 4; ++k) {
            if (key == kManagedKeys[k]) {
                managed = k;
            }
        }
        if (managed < 0) {
            out.append(line.content);
            out.append(line.end);
            continue;
        }
        seen[managed] = true;
        out += std::string(key) + " = " + managedValueText(key, values);
        const std::size_t hash = line.content.find('#');
        if (hash != std::string_view::npos) {
            const std::string_view before = line.content.substr(0, hash);
            const std::size_t lastText = before.find_last_not_of(" \t");
            std::string_view gap = lastText == std::string_view::npos ? std::string_view() : before.substr(lastText + 1);
            out.append(gap.empty() ? std::string_view(" ") : gap);
            out.append(line.content.substr(hash));
        }
        out.append(line.end);
    }
    bool anyMissing = false;
    for (bool s : seen) {
        anyMissing = anyMissing || !s;
    }
    if (anyMissing && !out.empty() && out.back() != '\n') {
        out += eol;
    }
    for (int k = 0; k < 4; ++k) {
        if (!seen[k]) {
            out += std::string(kManagedKeys[k]) + " = " + managedValueText(kManagedKeys[k], values) + eol;
        }
    }
    return out;
}

// ---- Throttle --------------------------------------------------------------------------

bool WriteThrottle::shouldWrite(std::int64_t nowMs, bool editing) const
{
    if (!pending_) {
        return false;
    }
    if (!lastWriteMs_) {
        return true;
    }
    if (editing || lastFailed_) {
        return nowMs - *lastWriteMs_ >= intervalMs_;
    }
    return true;
}

void WriteThrottle::written(std::int64_t nowMs)
{
    pending_ = false;
    lastFailed_ = false;
    lastWriteMs_ = nowMs;
}

void WriteThrottle::failed(std::int64_t nowMs)
{
    pending_ = true;
    lastFailed_ = true;
    lastWriteMs_ = nowMs;
}

// ---- Files -----------------------------------------------------------------------------

bool replaceFileStd(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error)
{
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    return true;
}

LoadResult loadTestMaskFile(const std::filesystem::path& file, const BoxValues& defaults, float maxSizeM)
{
    LoadResult result;
    result.values = defaults;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        result.ok = !ec;
        if (ec) {
            result.error = ec.message();
        }
        return result;
    }
    result.exists = true;
    std::string error;
    const std::optional<std::string> text = readWholeFile(file, error);
    if (!text) {
        result.error = error;
        return result;
    }
    const ParseResult parsed = parseTestMaskText(*text, defaults, maxSizeM);
    result.ok = parsed.ok;
    result.values = parsed.values;
    result.error = parsed.error;
    result.warnings = parsed.warnings;
    return result;
}

bool writeFileAtomic(const std::filesystem::path& file, const std::string& text, const ReplaceFileFn& replace, std::string& error)
{
    if (file.empty() || !file.has_filename()) {
        error = "no file name";
        return false;
    }
    std::error_code ec;
    const std::filesystem::path folder = file.parent_path();
    if (!folder.empty()) {
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            error = "can't create the folder: " + ec.message();
            return false;
        }
    }
    std::filesystem::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!out) {
            error = "can't create the temp file";
            return false;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            std::filesystem::remove(temp, ec);
            error = "can't write the temp file";
            return false;
        }
    }
    std::string replaceError;
    const ReplaceFileFn& doReplace = replace ? replace : ReplaceFileFn(replaceFileStd);
    if (!doReplace(temp, file, replaceError)) {
        std::filesystem::remove(temp, ec);
        error = "can't replace the file: " + replaceError;
        return false;
    }
    return true;
}

WriteResult writeTestMaskFile(const std::filesystem::path& file, const BoxValues& valuesIn, const ReplaceFileFn& replace,
                              float maxSizeM)
{
    WriteResult result;
    BoxValues values = valuesIn;
    result.sizeClamped = clampBoxSize(values, maxSizeM);
    std::error_code ec;
    std::string current;
    if (std::filesystem::exists(file, ec)) {
        std::string readError;
        const std::optional<std::string> text = readWholeFile(file, readError);
        if (!text) {
            result.error = readError + "; not written";
            return result;
        }
        current = *text;
    } else if (ec) {
        result.error = ec.message() + "; not written";
        return result;
    }
    std::string next;
    if (!current.empty() && !parseTestMaskText(current, values, maxSizeM).ok) {
        std::filesystem::path backup = file;
        backup += ".bak";
        std::string backupError;
        if (!writeFileAtomic(backup, current, replace, backupError)) {
            result.error = "can't keep the unreadable file as " + backup.filename().string() + " (" + backupError + "); not written";
            return result;
        }
        result.replacedUnreadable = true;
        result.backup = backup;
        next = newFileText(values);
    } else {
        next = mergeTestMaskText(current, values);
    }
    if (!writeFileAtomic(file, next, replace, result.error)) {
        return result;
    }
    result.ok = true;
    return result;
}

}  // namespace srxr::frontend::testmask
