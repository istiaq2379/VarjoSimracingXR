// MaskSwitchStore: reads and switches mask-switches.cfg (SR-01, SR-11, IF-08).
#include "MaskSwitchStore.h"

#include <optional>
#include <utility>

namespace srxr::frontend::maskswitch {

MaskSwitchStore::MaskSwitchStore(std::filesystem::path file, IsFileFn isFile, ReadTextFn readText, ReplaceFileFn replace)
    : file_(std::move(file)), isFile_(std::move(isFile)), readText_(std::move(readText)), replace_(std::move(replace))
{
}

bool MaskSwitchStore::refresh()
{
    problems_.clear();
    if (file_.empty() || !isFile_(file_)) {
        switches_ = MaskSwitches{};
        return true;
    }
    const std::optional<std::string> text = readText_(file_);
    if (!text) {
        problems_.push_back("the file can't be read");
        return false;
    }
    ParseResult parsed = parseSwitches(*text);
    problems_ = std::move(parsed.problems);
    if (!parsed.switches) {
        return false;
    }
    switches_ = *parsed.switches;
    return true;
}

bool MaskSwitchStore::toggle(MaskGroup group, std::string& error)
{
    if (file_.empty()) {
        error = "LOCALAPPDATA and the temp folder are both unset";
        return false;
    }
    if (!refresh()) {
        error = problems_.front() + " (fix or delete it)";  // refresh always says why
        return false;
    }
    MaskSwitches next = switches_;
    maskswitch::toggle(next, group);
    if (!writeFileAtomic(file_, switchesText(next), replace_, error)) {
        return false;
    }
    switches_ = next;
    problems_.clear();  // the bad lines are gone with the old file
    return true;
}

}  // namespace srxr::frontend::maskswitch
