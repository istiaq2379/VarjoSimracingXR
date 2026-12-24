// MaskSwitchStore: the mask switches as they are in mask-switches.cfg, and the action that
// switches one group (bug fix; SR-01, SR-11, IF-08). Owner: frontend-dev.
//
// Portable C++17; files are reached through FileAccess's seams. switches() is the last
// state read from or written to the file (all on when there is none), so what the
// launcher shows is what the game layer reads. It knows nothing about keys or buttons.
#pragma once

#include "FileAccess.h"
#include "MaskSwitchFile.h"

#include <filesystem>
#include <string>
#include <vector>

namespace srxr::frontend::maskswitch {

class MaskSwitchStore {
public:
    // Touches no file yet. readText may stop after kMaxBytes + 1 bytes: more is refused.
    MaskSwitchStore(std::filesystem::path file, IsFileFn isFile, ReadTextFn readText, ReplaceFileFn replace);

    // Reads the file. No file: all on, and none is created. A file that can't be read or is
    // too large returns false and keeps the last state.
    bool refresh();

    // The action: reads the file again, so a change made by hand isn't lost, switches one
    // group and replaces the file. False, with error set, when the file can't be read or
    // written: nothing is switched then.
    bool toggle(MaskGroup group, std::string& error);

    const MaskSwitches& switches() const { return switches_; }
    // What the last read found wrong: ignored lines, or why the file isn't used.
    const std::vector<std::string>& problems() const { return problems_; }
    const std::filesystem::path& file() const { return file_; }

private:
    std::filesystem::path file_;
    IsFileFn isFile_;
    ReadTextFn readText_;
    ReplaceFileFn replace_;
    MaskSwitches switches_;
    std::vector<std::string> problems_;
};

}  // namespace srxr::frontend::maskswitch
