// MaskHotkeys: which key switches which mask group, from launcher.json's "maskHotkeys"
// section (bug fix; SR-01, SR-14). Owner: frontend-dev.
//
// Portable C++17 with no ImGui or platform headers. Only the binding is here: what a
// switch does is MaskSwitchStore, which knows nothing about keys. The launcher registers
// the keys with Windows, so they work while the game has focus and no keyboard code runs
// in the game.
#pragma once

#include "FileAccess.h"
#include "MaskSwitchFile.h"  // MaskGroup
#include "RecenterHotkey.h"  // Hotkey, parseHotkey, toString

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::frontend::maskswitch {

inline constexpr const char* kHotkeysSection = "maskHotkeys";

const char* hotkeyField(MaskGroup group);  // "cabin", "wheel", "buttonBox"

// Ctrl+Shift+1, 2 and 3, the defaults in schemas/launcher.schema.json. Not Ctrl+Alt+digit:
// AltGr on many keyboards sends that.
recenter::Hotkey defaultHotkey(MaskGroup group);

struct GroupHotkey {
    std::optional<recenter::Hotkey> hotkey;  // nullopt: none, and error says why
    std::string error;                       // e.g. "maskHotkeys.wheel (line 9 column 14): ..."
};

struct HotkeysLoad {
    std::array<GroupHotkey, kMaskGroups.size()> keys;  // in the order of kMaskGroups
    bool sectionMissing = false;                       // valid JSON without the section: the defaults
    std::filesystem::path source;                      // the file used; empty: the built-in defaults
    std::vector<std::string> problems;                 // what is wrong beside a single key, e.g. an unknown field

    GroupHotkey& operator[](MaskGroup group) { return keys[static_cast<std::size_t>(group)]; }
    const GroupHotkey& operator[](MaskGroup group) const { return keys[static_cast<std::size_t>(group)]; }
};

// Reads the section from launcher.json text. A missing section or member gives the
// default. A bad value leaves only its own group without a hotkey. Broken JSON, or a
// section that isn't an object, leaves all three without one, with the reason in
// problems. An unknown field is reported and ignored.
HotkeysLoad parseMaskHotkeys(std::string_view launcherJsonText);

// The same from the first launcher.json that has the section (findLauncherSection); the
// defaults when none has. A file that can't be read or is broken is refused, not
// skipped. The texts then name the file.
HotkeysLoad loadMaskHotkeys(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir, const IsFileFn& isFile,
                            const ReadTextFn& readText);

// One key, one action: a group whose hotkey is the recenter hotkey (nullopt: there is
// none) or an earlier group's loses it, with an error that names the other action.
void refuseRepeatedHotkeys(HotkeysLoad& load, const std::optional<recenter::Hotkey>& recenterHotkey);

}  // namespace srxr::frontend::maskswitch
