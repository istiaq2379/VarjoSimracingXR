// RecenterHotkey: SimRacingXR's own recenter key, the launcher's side
// (SR-04, SR-14, UT-36). Owner: frontend-dev.
//
// Portable C++17 with no ImGui or platform headers. The launcher registers the hotkey
// of launcher.json's "recenter" section (schemas/launcher.schema.json) with Windows, so
// it works while the game has focus and no keyboard code runs in the game. Each request
// replaces %LOCALAPPDATA%\SimRacingXR\config\recenter.request; the layer takes any
// change of the file's write time or size as one request and ignores the content.
// Here: the hotkey's text, the section, and the request file's path and text.
#pragma once

#include "FileAccess.h"  // IsFileFn, ReadTextFn

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::recenter {

// ---- The request file (whatever triggers the request) --------------------------------

inline constexpr const char* kRequestFileName = "recenter.request";

// <dataRoot>\SimRacingXR\config\recenter.request, lexically normal; empty when dataRoot is.
std::filesystem::path requestFilePath(const std::filesystem::path& dataRoot);

// One line for a person to read: "2026-12-24T17:06:28Z recenter request 3\n" (UTC).
std::string requestText(std::time_t time, std::uint64_t counter);

// ---- The hotkey ------------------------------------------------------------------

// Modifier bits, with the values of Windows' MOD_ALT, MOD_CONTROL, MOD_SHIFT and
// MOD_WIN (WinUtil.cpp checks that they match).
inline constexpr std::uint32_t kModAlt = 0x1;
inline constexpr std::uint32_t kModCtrl = 0x2;
inline constexpr std::uint32_t kModShift = 0x4;
inline constexpr std::uint32_t kModWin = 0x8;

struct Hotkey {
    std::uint32_t modifiers = 0;   // kMod... bits
    std::uint32_t virtualKey = 0;  // the Windows virtual-key code; 0: none
};
bool operator==(const Hotkey& a, const Hotkey& b);
bool operator!=(const Hotkey& a, const Hotkey& b);

// Reads "Ctrl+Alt+Home": names joined by '+', in any order and any case, spaces and
// tabs around a name allowed (not inside one). Modifiers: Ctrl, Alt, Shift, Win. Keys:
// A-Z, 0-9, F1-F24, Home, End, PageUp, PageDown, Insert, Delete, Up, Down, Left, Right,
// Space, Numpad0-Numpad9. Exactly one key, and at least one of Ctrl, Alt or Win, so a
// plain driving key can't be taken from the game; F13-F24 need no modifier. Refused,
// with error set and out left alone: an empty text or part, an unknown name, a
// modifier given twice, no key or more than one, a missing modifier, Shift with a
// Numpad key (Windows then sends the arrow and Home keys instead), and Delete with
// both Ctrl and Alt (Windows keeps it for itself).
bool parseHotkey(std::string_view text, Hotkey& out, std::string& error);

// The canonical text, modifiers in the order Ctrl, Alt, Shift, Win: "Ctrl+Alt+Home".
// Empty when virtualKey isn't one of the keys above.
std::string toString(const Hotkey& hotkey);

// ---- launcher.json's "recenter" section ----------------------------------------------

struct SectionResult {
    bool ok = false;
    bool sectionMissing = false;  // valid JSON without "recenter" (ok false)
    Hotkey hotkey;
    std::string error;  // names the field, e.g. "recenter.hotkey (line 40 column 15): ..."
};

// Reads and checks the "recenter" section of launcher.json text: an object with exactly
// the member "hotkey", a string parseHotkey accepts. The rest isn't checked here.
SectionResult parseRecenterSection(std::string_view launcherJsonText);

struct ConfigLoad {
    bool ok = false;
    Hotkey hotkey;
    std::filesystem::path source;    // the file the section came from; also set when that file is refused
    std::string error;               // why there is no hotkey; names the file and the field
    std::vector<std::string> notes;  // e.g. a file skipped because it has no section
};

// Looks in srxr's places for launcher.json (cli::gameListSearchPaths): the person's copy
// in <dataRoot>\SimRacingXR\config, then the bundled one in <exeDir>\config. A missing
// file, or one without the section (with a note), is skipped; one that can't be read or
// is broken is refused, not skipped.
ConfigLoad loadRecenterConfig(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir,
                              const IsFileFn& isFile, const ReadTextFn& readText);

}  // namespace srxr::frontend::recenter
