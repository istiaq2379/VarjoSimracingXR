// MaskHotkeys: launcher.json's maskHotkeys section, without Windows (SR-01, SR-14).
#include "MaskHotkeys.h"

#include "JsonValue.h"
#include "LauncherLogic.h"  // pathToUtf8
#include "LauncherSection.h"

#include <cstdint>

namespace srxr::frontend::maskswitch {

namespace {

std::string at(const json::Value& v)
{
    return " (line " + std::to_string(v.line) + " column " + std::to_string(v.column) + "): ";
}

std::string fieldPath(MaskGroup group)
{
    return std::string(kHotkeysSection) + "." + hotkeyField(group);
}

HotkeysLoad defaults()
{
    HotkeysLoad load;
    for (const MaskGroup group : kMaskGroups) {
        load[group].hotkey = defaultHotkey(group);
    }
    return load;
}

// No hotkeys at all, for one reason.
HotkeysLoad refused(const std::string& why)
{
    HotkeysLoad load;
    load.problems.push_back(why);
    return load;
}

bool isHotkeyField(const std::string& name)
{
    for (const MaskGroup group : kMaskGroups) {
        if (name == hotkeyField(group)) {
            return true;
        }
    }
    return false;
}

}  // namespace

const char* hotkeyField(MaskGroup group)
{
    switch (group) {
    case MaskGroup::Wheel:
        return "wheel";
    case MaskGroup::ButtonBox:
        return "buttonBox";
    case MaskGroup::Cabin:
        break;
    }
    return "cabin";
}

recenter::Hotkey defaultHotkey(MaskGroup group)
{
    // A digit's virtual-key code is its ASCII code.
    const std::uint32_t key = static_cast<std::uint32_t>('1') + static_cast<std::uint32_t>(group);
    return recenter::Hotkey{recenter::kModCtrl | recenter::kModShift, key};
}

HotkeysLoad parseMaskHotkeys(std::string_view launcherJsonText)
{
    const json::ParseResult parsed = json::parse(launcherJsonText);
    if (!parsed.ok) {
        return refused("not valid JSON: " + parsed.error);
    }
    const json::Value& root = parsed.value;
    if (root.type != json::Type::Object) {
        return refused(std::string("(top level): must be an object, not ") + json::toString(root.type));
    }
    HotkeysLoad load = defaults();
    const json::Value* section = root.find(kHotkeysSection);
    if (section == nullptr) {
        load.sectionMissing = true;
        return load;
    }
    if (section->type != json::Type::Object) {
        return refused(kHotkeysSection + at(*section) + "must be an object, not " + json::toString(section->type));
    }
    for (const auto& member : section->members) {
        if (!isHotkeyField(member.first)) {
            load.problems.push_back(std::string(kHotkeysSection) + "." + member.first + at(member.second) +
                                    "unknown field, ignored (allowed: cabin, wheel, buttonBox)");
        }
    }
    for (const MaskGroup group : kMaskGroups) {
        const json::Value* value = section->find(hotkeyField(group));
        if (value == nullptr) {
            continue;  // the default
        }
        GroupHotkey& key = load[group];
        key.hotkey.reset();
        if (value->type != json::Type::String) {
            key.error = fieldPath(group) + at(*value) + "must be a string, not " + json::toString(value->type);
            continue;
        }
        recenter::Hotkey hotkey;
        std::string why;
        if (recenter::parseHotkey(value->text, hotkey, why)) {
            key.hotkey = hotkey;
        } else {
            key.error = fieldPath(group) + at(*value) + why;
        }
    }
    return load;
}

HotkeysLoad loadMaskHotkeys(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir, const IsFileFn& isFile,
                            const ReadTextFn& readText)
{
    HotkeysLoad load;
    const SectionLookup lookup =
        findLauncherSection(kHotkeysSection, dataRoot, exeDir, isFile, readText, [&load](const std::string& text) {
            load = parseMaskHotkeys(text);
            return !load.sectionMissing;
        });
    if (!lookup.found) {
        if (lookup.source.empty()) {  // no file has the section
            load = defaults();
            load.sectionMissing = true;
        } else {
            load = refused(lookup.error);
            load.source = lookup.source;
        }
        return load;
    }
    load.source = lookup.source;
    const std::string prefix = pathToUtf8(lookup.source) + ": ";
    for (std::string& problem : load.problems) {
        problem.insert(0, prefix);
    }
    for (GroupHotkey& key : load.keys) {
        if (!key.error.empty()) {
            key.error.insert(0, prefix);
        }
    }
    return load;
}

void refuseRepeatedHotkeys(HotkeysLoad& load, const std::optional<recenter::Hotkey>& recenterHotkey)
{
    for (std::size_t i = 0; i < kMaskGroups.size(); ++i) {
        GroupHotkey& key = load[kMaskGroups[i]];
        if (!key.hotkey) {
            continue;
        }
        std::string other;
        if (recenterHotkey && *key.hotkey == *recenterHotkey) {
            other = "recenter (recenter.hotkey)";
        }
        for (std::size_t j = 0; j < i && other.empty(); ++j) {
            const GroupHotkey& earlier = load[kMaskGroups[j]];
            if (earlier.hotkey && *earlier.hotkey == *key.hotkey) {
                other = std::string("the mask ") + displayName(kMaskGroups[j]) + " (" + fieldPath(kMaskGroups[j]) + ")";
            }
        }
        if (!other.empty()) {
            key.error = recenter::toString(*key.hotkey) + " is already the hotkey for " + other + ". Set another one as " +
                        fieldPath(kMaskGroups[i]) + " in launcher.json and start the launcher again.";
            key.hotkey.reset();
        }
    }
}

}  // namespace srxr::frontend::maskswitch
