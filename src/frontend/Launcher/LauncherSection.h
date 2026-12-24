// LauncherSection: finds the launcher.json that holds one of the launcher's own sections
// ("recenter", "maskHotkeys"), so each section is looked up the same way (SR-14). Owner:
// frontend-dev. Portable C++17 with no ImGui or platform headers.
#pragma once

#include "FileAccess.h"  // IsFileFn, ReadTextFn

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace srxr::frontend {

struct SectionLookup {
    bool found = false;              // a file's text was accepted by `take`
    std::filesystem::path source;    // that file, or the one that can't be read
    std::string error;               // can't read a file, or no file has the section (source empty then)
    std::vector<std::string> notes;  // e.g. a file skipped because it has no section
};

// Gets a file's text and returns false when that file has no such section, so the next
// one is tried. A file it finds broken it accepts (true) and reports itself: a mistake
// in the person's copy must not silently start the bundled one.
using TakeSectionFn = std::function<bool(const std::string& text)>;

// Looks in srxr's places for launcher.json (cli::gameListSearchPaths): the person's copy
// in <dataRoot>\SimRacingXR\config, then the bundled one in <exeDir>\config. A missing
// file, or one without the section (with a note), is skipped; one that can't be read
// ends the search.
SectionLookup findLauncherSection(const std::string& section, const std::filesystem::path& dataRoot,
                                  const std::filesystem::path& exeDir, const IsFileFn& isFile, const ReadTextFn& readText,
                                  const TakeSectionFn& take);

}  // namespace srxr::frontend
