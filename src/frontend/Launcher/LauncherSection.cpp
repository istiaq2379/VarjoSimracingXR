// LauncherSection: the lookup of a launcher.json section (SR-14).
#include "LauncherSection.h"

#include "LauncherLogic.h"  // pathToUtf8
#include "SrxrCli.h"        // gameListSearchPaths

#include <optional>

namespace srxr::frontend {

SectionLookup findLauncherSection(const std::string& section, const std::filesystem::path& dataRoot,
                                  const std::filesystem::path& exeDir, const IsFileFn& isFile, const ReadTextFn& readText,
                                  const TakeSectionFn& take)
{
    SectionLookup lookup;
    std::string looked;
    for (const std::filesystem::path& file : cli::gameListSearchPaths(dataRoot, exeDir)) {
        const std::string name = pathToUtf8(file);
        looked += (looked.empty() ? "" : ", ") + name;
        if (!isFile(file)) {
            continue;
        }
        const std::optional<std::string> text = readText(file);
        if (!text) {
            lookup.source = file;
            lookup.error = "can't read " + name;
            return lookup;
        }
        if (!take(*text)) {
            lookup.notes.push_back(name + " has no " + section + " section; looking further");
            continue;
        }
        lookup.found = true;
        lookup.source = file;
        return lookup;
    }
    lookup.error = "no launcher.json with a " + section + " section; looked for " + looked;
    return lookup;
}

}  // namespace srxr::frontend
