// RecenterHotkey: SimRacingXR's own recenter key, without Windows (SR-04, SR-14).
#include "RecenterHotkey.h"

#include "JsonValue.h"
#include "LauncherLogic.h"  // pathToUtf8, utcIso
#include "SrxrCli.h"        // gameListSearchPaths

#include <cstddef>
#include <optional>

namespace srxr::frontend::recenter {

namespace {

constexpr const char* kSection = "recenter";
constexpr const char* kHotkeyField = "hotkey";
constexpr const char* kDataFolder = "SimRacingXR";
constexpr const char* kConfigFolder = "config";

struct Name {
    const char* text;
    std::uint32_t value;
};

// In the canonical order.
constexpr Name kModifiers[] = {{"Ctrl", kModCtrl}, {"Alt", kModAlt}, {"Shift", kModShift}, {"Win", kModWin}};

// Windows virtual-key codes (WinUser.h VK_...), written out so this file needs no windows.h.
constexpr std::uint32_t kVkDelete = 0x2E;
constexpr std::uint32_t kVkNumpad0 = 0x60;
constexpr std::uint32_t kVkF1 = 0x70;
constexpr std::uint32_t kVkF13 = 0x7C;
constexpr std::uint32_t kVkF24 = 0x87;
constexpr Name kNamedKeys[] = {
    {"Space", 0x20}, {"PageUp", 0x21}, {"PageDown", 0x22}, {"End", 0x23},    {"Home", 0x24},        {"Left", 0x25},
    {"Up", 0x26},    {"Right", 0x27},  {"Down", 0x28},     {"Insert", 0x2D}, {"Delete", kVkDelete},
};

constexpr const char* kKeyList =
    "A-Z, 0-9, F1-F24, Home, End, PageUp, PageDown, Insert, Delete, Up, Down, Left, Right, Space, Numpad0-Numpad9";

// ASCII only, whatever the locale.
char upper(char c)
{
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

bool sameName(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (upper(a[i]) != upper(b[i])) {
            return false;
        }
    }
    return true;
}

std::string_view trimmed(std::string_view text)
{
    const std::size_t first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

std::string quoted(std::string_view text)
{
    return "\"" + std::string(text) + "\"";
}

// A key's canonical name; empty when it isn't one of ours.
std::string keyName(std::uint32_t key)
{
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
        return std::string(1, static_cast<char>(key));
    }
    if (key >= kVkF1 && key <= kVkF24) {
        return "F" + std::to_string(key - kVkF1 + 1);
    }
    if (key >= kVkNumpad0 && key <= kVkNumpad0 + 9) {
        return "Numpad" + std::to_string(key - kVkNumpad0);
    }
    for (const Name& named : kNamedKeys) {
        if (named.value == key) {
            return named.text;
        }
    }
    return {};
}

// The virtual-key code with this name; 0 when there is none.
std::uint32_t keyFromName(std::string_view name)
{
    for (std::uint32_t key = 1; key <= kVkF24; ++key) {
        const std::string known = keyName(key);
        if (!known.empty() && sameName(name, known)) {
            return key;
        }
    }
    return 0;
}

std::uint32_t modifierFromName(std::string_view name)
{
    for (const Name& modifier : kModifiers) {
        if (sameName(name, modifier.text)) {
            return modifier.value;
        }
    }
    return 0;
}

std::string at(const json::Value& v)
{
    return " (line " + std::to_string(v.line) + " column " + std::to_string(v.column) + "): ";
}

}  // namespace

// ---- The request file ------------------------------------------------------------------

std::filesystem::path requestFilePath(const std::filesystem::path& dataRoot)
{
    if (dataRoot.empty()) {
        return {};
    }
    return (dataRoot / kDataFolder / kConfigFolder / kRequestFileName).lexically_normal();
}

std::string requestText(std::time_t time, std::uint64_t counter)
{
    return utcIso(time) + " recenter request " + std::to_string(counter) + "\n";
}

// ---- The hotkey ------------------------------------------------------------------

bool operator==(const Hotkey& a, const Hotkey& b)
{
    return a.modifiers == b.modifiers && a.virtualKey == b.virtualKey;
}

bool operator!=(const Hotkey& a, const Hotkey& b)
{
    return !(a == b);
}

bool parseHotkey(std::string_view text, Hotkey& out, std::string& error)
{
    if (trimmed(text).empty()) {
        error = "is empty; write a combination like \"Ctrl+Alt+Home\"";
        return false;
    }
    Hotkey hotkey;
    std::size_t start = 0;
    while (true) {
        const std::size_t plus = text.find('+', start);
        const std::string_view part =
            trimmed(text.substr(start, plus == std::string_view::npos ? std::string_view::npos : plus - start));
        if (part.empty()) {
            error = quoted(text) + " has an empty part; write names joined by single '+' signs, like \"Ctrl+Alt+Home\"";
            return false;
        }
        if (const std::uint32_t modifier = modifierFromName(part)) {
            if ((hotkey.modifiers & modifier) != 0) {
                error = quoted(text) + " has " + quoted(part) + " twice";
                return false;
            }
            hotkey.modifiers |= modifier;
        } else if (const std::uint32_t key = keyFromName(part)) {
            if (hotkey.virtualKey != 0) {
                error = quoted(text) + " has more than one key (" + keyName(hotkey.virtualKey) + " and " + keyName(key) +
                        "); use exactly one";
                return false;
            }
            hotkey.virtualKey = key;
        } else {
            error = quoted(text) + " has an unknown name " + quoted(part) + " (modifiers: Ctrl, Alt, Shift, Win; keys: " +
                    kKeyList + ")";
            return false;
        }
        if (plus == std::string_view::npos) {
            break;
        }
        start = plus + 1;
    }
    if (hotkey.virtualKey == 0) {
        error = quoted(text) + " has no key, only modifiers (keys: " + kKeyList + ")";
        return false;
    }
    const bool standsAlone = hotkey.virtualKey >= kVkF13 && hotkey.virtualKey <= kVkF24;
    if (!standsAlone && (hotkey.modifiers & (kModCtrl | kModAlt | kModWin)) == 0) {
        error = quoted(text) + " needs Ctrl, Alt or Win, so it doesn't take a plain key from the game (only F13-F24 can stand alone)";
        return false;
    }
    if ((hotkey.modifiers & kModShift) != 0 && hotkey.virtualKey >= kVkNumpad0 && hotkey.virtualKey <= kVkNumpad0 + 9) {
        error = quoted(text) + " can't work: with Shift, Windows sends the arrow and Home keys instead of the Numpad digits; leave out Shift";
        return false;
    }
    if (hotkey.virtualKey == kVkDelete && (hotkey.modifiers & kModCtrl) != 0 && (hotkey.modifiers & kModAlt) != 0) {
        error = quoted(text) + " is kept by Windows for itself; use another key";
        return false;
    }
    out = hotkey;
    return true;
}

std::string toString(const Hotkey& hotkey)
{
    const std::string key = keyName(hotkey.virtualKey);
    if (key.empty()) {
        return {};
    }
    std::string out;
    for (const Name& modifier : kModifiers) {
        if ((hotkey.modifiers & modifier.value) != 0) {
            out += std::string(modifier.text) + "+";
        }
    }
    return out + key;
}

// ---- launcher.json's "recenter" section ----------------------------------------------

SectionResult parseRecenterSection(std::string_view launcherJsonText)
{
    SectionResult result;
    const json::ParseResult parsed = json::parse(launcherJsonText);
    if (!parsed.ok) {
        result.error = "not valid JSON: " + parsed.error;
        return result;
    }
    const json::Value& root = parsed.value;
    if (root.type != json::Type::Object) {
        result.error = std::string("(top level): must be an object, not ") + json::toString(root.type);
        return result;
    }
    const json::Value* section = root.find(kSection);
    if (section == nullptr) {
        result.sectionMissing = true;
        result.error = std::string(kSection) + ": missing";
        return result;
    }
    if (section->type != json::Type::Object) {
        result.error = kSection + at(*section) + "must be an object, not " + json::toString(section->type);
        return result;
    }
    for (const auto& member : section->members) {
        if (member.first != kHotkeyField) {
            result.error = std::string(kSection) + "." + member.first + at(member.second) + "unknown field (allowed: " +
                           kHotkeyField + ")";
            return result;
        }
    }
    const std::string field = std::string(kSection) + "." + kHotkeyField;
    const json::Value* hotkey = section->find(kHotkeyField);
    if (hotkey == nullptr) {
        result.error = field + at(*section) + "missing (required)";
        return result;
    }
    if (hotkey->type != json::Type::String) {
        result.error = field + at(*hotkey) + "must be a string, not " + json::toString(hotkey->type);
        return result;
    }
    std::string why;
    if (!parseHotkey(hotkey->text, result.hotkey, why)) {
        result.error = field + at(*hotkey) + why;
        return result;
    }
    result.ok = true;
    return result;
}

ConfigLoad loadRecenterConfig(const std::filesystem::path& dataRoot, const std::filesystem::path& exeDir,
                              const IsFileFn& isFile, const ReadTextFn& readText)
{
    ConfigLoad load;
    std::string looked;
    for (const std::filesystem::path& file : cli::gameListSearchPaths(dataRoot, exeDir)) {
        const std::string name = pathToUtf8(file);
        looked += (looked.empty() ? "" : ", ") + name;
        if (!isFile(file)) {
            continue;
        }
        const std::optional<std::string> text = readText(file);
        if (!text) {
            load.source = file;
            load.error = "can't read " + name;
            return load;
        }
        const SectionResult parsed = parseRecenterSection(*text);
        if (parsed.sectionMissing) {
            load.notes.push_back(name + " has no recenter section; looking further");
            continue;
        }
        load.source = file;
        if (!parsed.ok) {
            load.error = name + " is refused: " + parsed.error;
            return load;
        }
        load.ok = true;
        load.hotkey = parsed.hotkey;
        return load;
    }
    load.error = "no launcher.json with a recenter section; looked for " + looked;
    return load;
}

}  // namespace srxr::frontend::recenter
