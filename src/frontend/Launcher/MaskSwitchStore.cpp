// MaskSwitchStore: reads and switches mask-switches.cfg (SR-01, SR-11, IF-08).
#include "MaskSwitchStore.h"

#include <optional>
#include <utility>

namespace srxr::frontend::maskswitch {

MaskSwitchStore::MaskSwitchStore(std::filesystem::path file, FileStateFn fileState, ReadTextFn readText, ReplaceFileFn replace,
                                 std::function<void()> pause)
    : file_(std::move(file)),
      fileState_(std::move(fileState)),
      readText_(std::move(readText)),
      replace_(std::move(replace)),
      pause_(std::move(pause))
{
}

bool MaskSwitchStore::refresh()
{
    problems_.clear();
    FileState state = file_.empty() ? FileState::Missing : fileState_(file_);
    if (state == FileState::Missing && seen_) {
        if (pause_) {
            pause_();
        }
        state = fileState_(file_);
    }
    if (state == FileState::Unknown) {
        problems_.push_back("can't tell whether the file is there, or it isn't a file");
        return false;
    }
    seen_ = state == FileState::File;
    if (!seen_) {
        switches_ = MaskSwitches{};
        known_ = true;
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
    known_ = true;
    return true;
}

bool MaskSwitchStore::toggle(MaskGroup group, std::string& error)
{
    if (file_.empty()) {
        error = "LOCALAPPDATA and the temp folder are both unset";
        return false;
    }
    if (!refresh()) {
        error = problems_.front() + " (try again; if it stays, fix or delete it)";  // refresh always says why
        return false;
    }
    MaskSwitches next = switches_;
    maskswitch::toggle(next, group);
    if (!writeFileAtomic(file_, switchesText(next), replace_, error)) {
        return false;
    }
    switches_ = next;
    seen_ = true;
    problems_.clear();  // the bad lines are gone with the old file
    return true;
}

}  // namespace srxr::frontend::maskswitch
