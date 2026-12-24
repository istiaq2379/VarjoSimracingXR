// MaskSwitchFile: the mask switches and their file's text, without Windows (SR-01, SR-14).
#include "MaskSwitchFile.h"

#include <cstddef>

namespace srxr::frontend::maskswitch {

namespace {

std::string_view trimmed(std::string_view text)
{
    constexpr std::string_view kBlanks = " \t\r";
    const std::size_t first = text.find_first_not_of(kBlanks);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kBlanks) - first + 1);
}

// The one place that ties a group to its member.
template <typename Switches>
auto& member(Switches& switches, MaskGroup group)
{
    switch (group) {
    case MaskGroup::Wheel:
        return switches.wheel;
    case MaskGroup::ButtonBox:
        return switches.buttonBox;
    case MaskGroup::Cabin:
        break;
    }
    return switches.cabin;
}

// Applies one line without its comment; returns what is wrong with it, or "". seen has
// a group on once a line has set it.
std::string applyLine(std::string_view line, MaskSwitches& switches, MaskSwitches& seen)
{
    const std::size_t equals = line.find('=');
    if (equals == std::string_view::npos) {
        return "expected \"key = on\" or \"key = off\"";
    }
    const std::string_view key = trimmed(line.substr(0, equals));
    const std::string_view value = trimmed(line.substr(equals + 1));
    for (const MaskGroup group : kMaskGroups) {
        if (key != fileKey(group)) {
            continue;
        }
        if (value != "on" && value != "off") {
            return std::string(key) + " must be on or off, not \"" + std::string(value) + "\"";
        }
        if (isOn(seen, group)) {
            return std::string(key) + " is already set on an earlier line";
        }
        setOn(seen, group, true);
        setOn(switches, group, value == "on");
        return {};
    }
    return "unknown key \"" + std::string(key) + "\"";
}

}  // namespace

const char* fileKey(MaskGroup group)
{
    switch (group) {
    case MaskGroup::Wheel:
        return "wheel";
    case MaskGroup::ButtonBox:
        return "button_box";
    case MaskGroup::Cabin:
        break;
    }
    return "cabin";
}

const char* displayName(MaskGroup group)
{
    switch (group) {
    case MaskGroup::Wheel:
        return "Wheel";
    case MaskGroup::ButtonBox:
        return "Button box";
    case MaskGroup::Cabin:
        break;
    }
    return "Cabin";
}

bool operator==(const MaskSwitches& a, const MaskSwitches& b)
{
    return a.cabin == b.cabin && a.wheel == b.wheel && a.buttonBox == b.buttonBox;
}

bool operator!=(const MaskSwitches& a, const MaskSwitches& b)
{
    return !(a == b);
}

bool isOn(const MaskSwitches& switches, MaskGroup group)
{
    return member(switches, group);
}

void setOn(MaskSwitches& switches, MaskGroup group, bool on)
{
    member(switches, group) = on;
}

bool toggle(MaskSwitches& switches, MaskGroup group)
{
    bool& on = member(switches, group);
    on = !on;
    return on;
}

std::filesystem::path switchesFilePath(const std::filesystem::path& dataRoot)
{
    if (dataRoot.empty()) {
        return {};
    }
    return (dataRoot / "SimRacingXR" / "config" / kFileName).lexically_normal();
}

ParseResult parseSwitches(std::string_view text)
{
    ParseResult result;
    if (text.size() > kMaxBytes) {
        result.problems.push_back("the file is larger than " + std::to_string(kMaxBytes) + " bytes; not used");
        return result;
    }
    constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
    if (text.substr(0, kByteOrderMark.size()) == kByteOrderMark) {
        text.remove_prefix(kByteOrderMark.size());
    }

    MaskSwitches switches;
    MaskSwitches seen{false, false, false};
    for (std::size_t number = 1; !text.empty(); ++number) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);

        line = trimmed(line.substr(0, line.find('#')));
        if (line.empty()) {
            continue;
        }
        const std::string problem = applyLine(line, switches, seen);
        if (!problem.empty()) {
            result.problems.push_back("line " + std::to_string(number) + ": " + problem);
        }
    }
    result.switches = switches;
    return result;
}

std::string switchesText(const MaskSwitches& switches)
{
    std::string text =
        "# SimRacingXR mask switches, written by the launcher and read by the game layer.\n"
        "# on or off; a missing key means on.\n";
    for (const MaskGroup group : kMaskGroups) {
        text += fileKey(group);
        text += isOn(switches, group) ? " = on\n" : " = off\n";
    }
    return text;
}

}  // namespace srxr::frontend::maskswitch
