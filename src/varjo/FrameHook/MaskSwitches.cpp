#include "MaskSwitches.h"

#include <atomic>

namespace srxr
{
namespace
{
static_assert(std::atomic<uint32_t>::is_always_lock_free, "the frame path reads the packed switches without a lock");

struct Key {
    std::string_view name;
    bool MaskSwitches::*field;
};
constexpr Key kKeys[] = {
    {"cabin", &MaskSwitches::cabin},
    {"wheel", &MaskSwitches::wheel},
    {"button_box", &MaskSwitches::buttonBox},
};
constexpr std::size_t kKeyCount = sizeof(kKeys) / sizeof(kKeys[0]);

std::string_view trim(std::string_view text)
{
    constexpr std::string_view kSpace = " \t\r";
    const std::size_t first = text.find_first_not_of(kSpace);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

// Text from the file, safe and short enough for one log line.
std::string quoted(std::string_view text)
{
    constexpr std::size_t kMaxShown = 40;
    std::string shown = "\"";
    for (const char c : text.substr(0, kMaxShown)) {
        shown += (c >= 0x20 && c < 0x7f) ? c : '?';
    }
    shown += text.size() > kMaxShown ? "...\"" : "\"";
    return shown;
}

// Applies one line. Returns why it was ignored, or an empty string.
std::string applyLine(std::string_view line, MaskSwitches& switches, bool (&seen)[kKeyCount])
{
    const std::size_t equals = line.find('=');
    if (equals == std::string_view::npos) {
        return quoted(line) + " is not \"key = value\"";
    }
    const std::string_view name = trim(line.substr(0, equals));
    const std::string_view value = trim(line.substr(equals + 1));
    for (std::size_t i = 0; i < kKeyCount; i++) {
        if (name != kKeys[i].name) {
            continue;
        }
        if (value != "on" && value != "off") {
            return std::string(name) + " must be on or off, not " + quoted(value);
        }
        if (seen[i]) {
            return std::string(name) + " is already set on an earlier line";
        }
        seen[i] = true;
        switches.*kKeys[i].field = value == "on";
        return {};
    }
    return "unknown key " + quoted(name);
}
}  // namespace

MaskSwitchesParse parseMaskSwitches(std::string_view text)
{
    MaskSwitchesParse result;
    if (text.size() > kMaskSwitchesMaxBytes) {
        result.warnings.push_back("Mask switches: the file is larger than " + std::to_string(kMaskSwitchesMaxBytes) +
                                  " bytes; not used");
        return result;
    }
    constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
    if (text.substr(0, kByteOrderMark.size()) == kByteOrderMark) {
        text.remove_prefix(kByteOrderMark.size());
    }

    MaskSwitches switches;
    bool seen[kKeyCount] = {};
    std::size_t notShown = 0;
    for (std::size_t number = 1; !text.empty(); number++) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);

        line = trim(line.substr(0, line.find('#')));
        if (line.empty()) {
            continue;
        }
        const std::string problem = applyLine(line, switches, seen);
        if (problem.empty()) {
            continue;
        }
        if (result.warnings.size() < kMaskSwitchesMaxWarnings) {
            result.warnings.push_back("Mask switches: line " + std::to_string(number) + " ignored: " + problem);
        } else {
            notShown++;
        }
    }
    if (notShown > 0) {
        result.warnings.push_back("Mask switches: " + std::to_string(notShown) + " more lines ignored");
    }
    result.switches = switches;
    return result;
}

std::string describeMaskSwitches(const MaskSwitches& switches)
{
    const auto word = [](bool on) { return on ? "on" : "off"; };
    return std::string("cabin ") + word(switches.cabin) + ", wheel " + word(switches.wheel) + ", button box " +
           word(switches.buttonBox);
}
}  // namespace srxr
