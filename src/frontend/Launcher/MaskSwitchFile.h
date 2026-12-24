// MaskSwitchFile: the cabin, wheel and button box masks on or off, the launcher's side
// (bug fix; SR-01, SR-14). Owner: frontend-dev.
//
// Portable C++17 with no Windows calls and no file access. The launcher writes the
// state to %LOCALAPPDATA%\SimRacingXR\config\mask-switches.cfg and the game layer reads
// it, so nothing reads the keyboard inside the game. The file is UTF-8 text:
//
//   # comment
//   cabin = on
//   wheel = off
//   button_box = on
//
// A missing file or key means on. Here is what an action does (toggle one group); the
// key or button that triggers it is bound elsewhere.
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::maskswitch {

// ---- The groups ------------------------------------------------------------------

enum class MaskGroup { Cabin, Wheel, ButtonBox };
inline constexpr std::array<MaskGroup, 3> kMaskGroups = {MaskGroup::Cabin, MaskGroup::Wheel, MaskGroup::ButtonBox};

const char* fileKey(MaskGroup group);      // "cabin", "wheel", "button_box"
const char* displayName(MaskGroup group);  // "Cabin", "Wheel", "Button box"

// true: the mask is on.
struct MaskSwitches {
    bool cabin = true;
    bool wheel = true;
    bool buttonBox = true;
};
bool operator==(const MaskSwitches& a, const MaskSwitches& b);
bool operator!=(const MaskSwitches& a, const MaskSwitches& b);

bool isOn(const MaskSwitches& switches, MaskGroup group);
void setOn(MaskSwitches& switches, MaskGroup group, bool on);

// The action: switches one group, leaves the others alone and returns its new state.
bool toggle(MaskSwitches& switches, MaskGroup group);

// ---- The file --------------------------------------------------------------------

inline constexpr const char* kFileName = "mask-switches.cfg";

// <dataRoot>\SimRacingXR\config\mask-switches.cfg, lexically normal; empty when dataRoot is.
std::filesystem::path switchesFilePath(const std::filesystem::path& dataRoot);

// The largest text accepted, as in the layer.
inline constexpr std::size_t kMaxBytes = 4096;

struct ParseResult {
    std::optional<MaskSwitches> switches;  // nullopt: refused (over kMaxBytes); keep the last state
    std::vector<std::string> problems;     // why it was refused, or one per ignored line: "line 3: ..."
};

// Follows the layer's reader (src/varjo/FrameHook/MaskSwitches.h). A line it can't use
// is ignored and reported, and a key without a usable line is on. Keys and values are
// lower case. Spaces and tabs around them, blank lines, CRLF, a UTF-8 byte order mark
// and a comment after a value are accepted. The first usable line of a key counts; a
// later one is ignored and reported.
ParseResult parseSwitches(std::string_view text);

// The whole file: a short comment header, then every key. Lines end with "\n".
std::string switchesText(const MaskSwitches& switches);

}  // namespace srxr::frontend::maskswitch
