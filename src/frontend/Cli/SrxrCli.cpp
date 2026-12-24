// SrxrCli: portable decisions of srxr, the command-line launcher (M2, first version
// of M8d; SR-09, SR-12 in part, SR-14, IF-10, IT-02).
#include "SrxrCli.h"

#include "JsonValue.h"

#include <algorithm>
#include <cstddef>

namespace srxr::frontend::cli {

namespace json = srxr::config::json;  // the reader moved to src/config (srxr_config)

namespace {

constexpr const char* kLayerFolder = "layer";
constexpr const char* kLayerManifestName = "SimRacingXR_Layer.json";
constexpr const char* kDataFolder = "SimRacingXR";
constexpr const char* kConfigFolder = "config";
constexpr const char* kGameListName = "launcher.json";
constexpr const char* kLaunchLogName = "srxr-launch.log";

char lowerAscii(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), lowerAscii);
    return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && lower(a) == lower(b);
}

std::string join(const std::vector<std::string>& items, const char* separator)
{
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            out += separator;
        }
        out += items[i];
    }
    return out;
}

// A path written in launcher.json or typed by the person. The files are Windows
// files; on other systems '\' becomes '/' so tests can read them there.
std::filesystem::path textToPath(const std::string& text)
{
#ifdef _WIN32
    return utf8ToPath(text);
#else
    std::string written = text;
    std::replace(written.begin(), written.end(), '\\', '/');
    return utf8ToPath(written);
#endif
}

// The value of a variable in "NAME=value" entries, names case-insensitive.
std::optional<std::string> environmentValue(const std::vector<std::string>& environment, const std::string& name)
{
    for (const std::string& entry : environment) {
        const std::string entryName = environmentName(entry);
        if (environmentNamesEqual(entryName, name)) {
            return entry.size() > entryName.size() ? entry.substr(entryName.size() + 1) : std::string();
        }
    }
    return std::nullopt;
}

// ---- Option table ------------------------------------------------------------------
//
// M8d adds its launch options here (--rig, --wheel, --mask) and to LaunchRequest.

enum class OptionId { NoLayer, LoaderDebug, Exe, Manifest, Config, Force, DryRun };

struct OptionSpec {
    const char* name;
    OptionId id;
    const char* value;  // nullptr: a flag
    bool launchOnly;
    const char* help;
};

const OptionSpec kOptions[] = {
    {"--no-layer", OptionId::NoLayer, nullptr, true,
     "Start the game without the layer (the comparison run): the enable variable removed, the disable variable set."},
    {"--loader-debug", OptionId::LoaderDebug, "<level>", true,
     "Set XR_LOADER_DEBUG for the game only: error, warn, info, verbose or all."},
    {"--exe", OptionId::Exe, "<path>", true, "Start this exe instead of the ones launcher.json lists."},
    {"--manifest", OptionId::Manifest, "<path>", true,
     "The layer manifest to read the variables from (default: layer\\SimRacingXR_Layer.json beside srxr.exe)."},
    {"--config", OptionId::Config, "<path>", false,
     "The game list to use instead of launcher.json from the config folder or beside srxr.exe."},
    {"--force", OptionId::Force, nullptr, true,
     "Start even when a process that must not run is running, or the layer isn't registered here (the layer then "
     "probably doesn't load)."},
    {"--dry-run", OptionId::DryRun, nullptr, true, "Print what would be started, and start nothing."},
};

const OptionSpec* findOption(std::string_view name)
{
    for (const OptionSpec& spec : kOptions) {
        if (name == spec.name) {
            return &spec;
        }
    }
    return nullptr;
}

ParseResult usageError(std::string message)
{
    ParseResult r;
    r.error = std::move(message);
    return r;
}

// ---- launcher.json checks ------------------------------------------------------------

class Checker {
public:
    bool failed() const { return !error_.empty(); }
    const std::string& error() const { return error_; }

    bool fail(const json::Value& at, const std::string& field, const std::string& what)
    {
        if (error_.empty()) {
            error_ = field + " (line " + std::to_string(at.line) + " column " + std::to_string(at.column) + "): " + what;
        }
        return false;
    }

    bool onlyKnownMembers(const json::Value& object, const std::string& field, const std::vector<std::string>& allowed)
    {
        for (const auto& member : object.members) {
            if (std::find(allowed.begin(), allowed.end(), member.first) == allowed.end()) {
                const std::string where = field.empty() ? member.first : field + "." + member.first;
                return fail(member.second, where, "unknown field (allowed: " + join(allowed, ", ") + ")");
            }
        }
        return true;
    }

    // A required or optional string member; nonEmpty refuses "".
    bool readString(const json::Value& object, const std::string& field, const char* key, bool required, bool nonEmpty,
                    std::string& out)
    {
        const json::Value* v = object.find(key);
        const std::string where = field + "." + key;
        if (v == nullptr) {
            return !required || fail(object, where, "missing (required)");
        }
        if (v->type != json::Type::String) {
            return fail(*v, where, std::string("must be a string, not ") + json::toString(v->type));
        }
        if (nonEmpty && v->text.empty()) {
            return fail(*v, where, "must not be empty");
        }
        out = v->text;
        return true;
    }

    bool readStringArray(const json::Value& object, const std::string& field, const char* key, bool required,
                         bool needItems, bool nonEmptyItems, std::vector<std::string>& out)
    {
        const json::Value* v = object.find(key);
        const std::string where = field + "." + key;
        if (v == nullptr) {
            return !required || fail(object, where, "missing (required)");
        }
        if (v->type != json::Type::Array) {
            return fail(*v, where, std::string("must be an array of strings, not ") + json::toString(v->type));
        }
        if (needItems && v->items.empty()) {
            return fail(*v, where, "must list at least one entry");
        }
        out.clear();
        for (std::size_t i = 0; i < v->items.size(); ++i) {
            const json::Value& item = v->items[i];
            const std::string itemWhere = where + "[" + std::to_string(i) + "]";
            if (item.type != json::Type::String) {
                return fail(item, itemWhere, std::string("must be a string, not ") + json::toString(item.type));
            }
            if (nonEmptyItems && item.text.empty()) {
                return fail(item, itemWhere, "must not be empty");
            }
            out.push_back(item.text);
        }
        return true;
    }

private:
    std::string error_;
};

bool validGameId(const std::string& id)
{
    if (id.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum && (i == 0 || (c != '_' && c != '-'))) {
            return false;
        }
    }
    return true;
}

bool hasPathSeparator(const std::string& text)
{
    return text.find('/') != std::string::npos || text.find('\\') != std::string::npos;
}

bool readGame(Checker& check, const json::Value& v, std::size_t index, GameEntry& game)
{
    const std::string field = "games[" + std::to_string(index) + "]";
    if (v.type != json::Type::Object) {
        return check.fail(v, field, std::string("must be an object, not ") + json::toString(v.type));
    }
    if (!check.onlyKnownMembers(v, field,
                                {"id", "name", "exeCandidates", "arguments", "layerProcess", "mustNotBeRunning", "note"})) {
        return false;
    }
    if (!check.readString(v, field, "id", true, true, game.id)) {
        return false;
    }
    if (!validGameId(game.id)) {
        return check.fail(*v.find("id"), field + ".id",
                          "\"" + game.id + "\" must be lower-case letters, digits, '-' and '_', starting with a letter or digit");
    }
    if (!check.readString(v, field, "name", true, true, game.name) ||
        !check.readStringArray(v, field, "exeCandidates", true, true, true, game.exeCandidates) ||
        !check.readStringArray(v, field, "arguments", false, false, false, game.arguments) ||
        !check.readString(v, field, "layerProcess", false, false, game.layerProcess) ||
        !check.readStringArray(v, field, "mustNotBeRunning", false, false, true, game.mustNotBeRunning) ||
        !check.readString(v, field, "note", false, false, game.note)) {
        return false;
    }
    if (v.find("layerProcess") != nullptr && game.layerProcess.empty()) {
        return check.fail(*v.find("layerProcess"), field + ".layerProcess", "must not be empty (leave the field out instead)");
    }
    if (hasPathSeparator(game.layerProcess)) {
        return check.fail(*v.find("layerProcess"), field + ".layerProcess", "must be an exe file name, not a path");
    }
    const json::Value* running = v.find("mustNotBeRunning");
    for (std::size_t i = 0; i < game.mustNotBeRunning.size(); ++i) {
        if (hasPathSeparator(game.mustNotBeRunning[i])) {
            return check.fail(running->items[i], field + ".mustNotBeRunning[" + std::to_string(i) + "]",
                              "must be an exe file name, not a path");
        }
    }
    return true;
}

std::string registrationList(const std::vector<std::filesystem::path>& paths)
{
    std::vector<std::string> shown;
    for (const auto& p : paths) {
        shown.push_back(pathToUtf8(p));
    }
    return join(shown, ", ");
}

// With the layer on: a layer the loader won't load from this manifest (not registered,
// registered disabled, or another copy registered) refuses the start unless --force,
// which makes it a warning. A registration that can't be read, and other copies next
// to this one, only warn.
void addRegistrationChecks(const openxr::RegistrationStatus& status, const std::filesystem::path& manifest, bool force,
                           LaunchPlan& plan)
{
    const std::string shown = pathToUtf8(manifest);
    auto refuse = [&](const std::string& message) {
        if (force) {
            plan.warnings.push_back(message + " (--force: starting anyway; the layer will probably not load.)");
        } else {
            plan.refusals.push_back(message + " (--force starts anyway.)");
        }
    };
    switch (status.state) {
    case openxr::RegistrationState::NotRegistered:
        refuse("The layer is not registered, so the OpenXR loader won't load it: register " + shown +
               " with SimRacingXR_Launcher (Register layer) or scripts\\Register-Layer.ps1 first.");
        return;
    case openxr::RegistrationState::RegisteredDisabled:
        refuse("The layer is registered but disabled (its registry value isn't DWORD 0), so the loader skips it: "
               "register it again.");
        break;
    case openxr::RegistrationState::RegisteredElsewhere:
        refuse("Another copy of the layer is registered (" + registrationList(status.otherSimRacingXREntries) + "), not " +
               shown + ": the loader would load that copy. Register this one to be sure which DLL runs.");
        return;
    case openxr::RegistrationState::QueryFailed:
        plan.warnings.push_back("Can't read the layer registration: " + status.error);
        return;
    case openxr::RegistrationState::RegisteredHere:
        break;
    }
    if (!status.otherSimRacingXREntries.empty()) {
        plan.warnings.push_back("Other copies of the layer are registered too (" +
                                registrationList(status.otherSimRacingXREntries) +
                                "): register this one again to remove them.");
    }
}

}  // namespace

// ---- Arguments ----------------------------------------------------------------------

const std::vector<std::string>& loaderDebugLevels()
{
    static const std::vector<std::string> levels = {"error", "warn", "info", "verbose", "all"};
    return levels;
}

ParseResult parseArguments(const std::vector<std::string>& args)
{
    if (args.empty()) {
        return usageError("no command given");
    }
    ParseResult r;
    Request& q = r.request;
    const std::string& first = args[0];
    if (first == "help" || first == "--help" || first == "-h" || first == "/?") {
        q.command = Command::Help;  // anything after it is ignored: "srxr help launch" shows the help
        r.ok = true;
        return r;
    }
    if (first == "--version" || first == "version") {
        if (args.size() > 1) {
            return usageError("unexpected argument '" + args[1] + "' after " + first);
        }
        q.command = Command::Version;
        r.ok = true;
        return r;
    }
    if (first == "list") {
        q.command = Command::List;
    } else if (first == "launch") {
        q.command = Command::Launch;
    } else if (!first.empty() && first[0] == '-') {
        return usageError("unknown option '" + first + "' (a command comes first: launch, list, help)");
    } else {
        return usageError("unknown command '" + first + "' (commands: launch, list, help)");
    }
    const std::string commandName = "srxr " + first;

    std::vector<OptionId> seen;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--") {
            if (q.command != Command::Launch) {
                return usageError("'--' (game arguments) is only for srxr launch");
            }
            q.launch.gameArguments.assign(args.begin() + static_cast<std::ptrdiff_t>(i) + 1, args.end());
            break;
        }
        if (a.size() > 1 && a[0] == '-') {
            std::string name = a;
            std::optional<std::string> inlineValue;
            const std::size_t eq = a.find('=');
            if (a.rfind("--", 0) == 0 && eq != std::string::npos) {
                name = a.substr(0, eq);
                inlineValue = a.substr(eq + 1);
            }
            const OptionSpec* spec = findOption(name);
            if (spec == nullptr || (spec->launchOnly && q.command != Command::Launch)) {
                return usageError("unknown option '" + name + "' for " + commandName + " (see srxr help)");
            }
            if (std::find(seen.begin(), seen.end(), spec->id) != seen.end()) {
                return usageError(std::string(spec->name) + " given twice");
            }
            seen.push_back(spec->id);
            std::string value;
            if (spec->value != nullptr) {
                if (inlineValue) {
                    value = *inlineValue;
                } else if (i + 1 < args.size() && args[i + 1].rfind("--", 0) != 0) {
                    value = args[++i];  // "--exe --dry-run" is a missing value, not a path named --dry-run
                }
                if (value.empty()) {
                    return usageError(std::string(spec->name) + " needs a value: " + spec->name + " " + spec->value);
                }
            } else if (inlineValue) {
                return usageError(std::string(spec->name) + " takes no value");
            }
            switch (spec->id) {
            case OptionId::NoLayer: q.launch.mode = LayerMode::WithoutLayer; break;
            case OptionId::LoaderDebug: {
                const std::string level = lower(value);
                const auto& levels = loaderDebugLevels();
                if (std::find(levels.begin(), levels.end(), level) == levels.end()) {
                    return usageError("unknown --loader-debug level '" + value + "' (levels: " + join(levels, ", ") + ")");
                }
                q.launch.loaderDebug = level;
                break;
            }
            case OptionId::Exe: q.launch.exe = textToPath(value); break;
            case OptionId::Manifest: q.launch.manifest = textToPath(value); break;
            case OptionId::Config: q.configFile = textToPath(value); break;
            case OptionId::Force: q.launch.force = true; break;
            case OptionId::DryRun: q.launch.dryRun = true; break;
            }
            continue;
        }
        if (q.command == Command::Launch && q.launch.gameId.empty()) {
            q.launch.gameId = lower(a);
            continue;
        }
        return usageError("unexpected argument '" + a + "' for " + commandName +
                          (q.command == Command::Launch ? " (game arguments go after --)" : ""));
    }
    if (q.command == Command::Launch && q.launch.gameId.empty()) {
        return usageError("srxr launch needs a game id (srxr list shows them)");
    }
    r.ok = true;
    return r;
}

std::string helpText()
{
    std::string text =
        "srxr: starts a sim racing game with the SimRacingXR OpenXR layer enabled for that game only.\n"
        "\n"
        "Usage:\n"
        "  srxr list                     the games srxr knows, from launcher.json\n"
        "  srxr launch <game> [options] [-- <game arguments>]\n"
        "  srxr help                     this text\n"
        "  srxr --version\n"
        "\n"
        "Options:\n";
    for (const OptionSpec& spec : kOptions) {
        std::string left = std::string("  ") + spec.name + (spec.value ? std::string(" ") + spec.value : std::string());
        if (left.size() < 26) {
            left.append(26 - left.size(), ' ');
        } else {
            left += ' ';
        }
        text += left + spec.help + (spec.launchOnly ? "" : " (list and launch)") + "\n";
    }
    text +=
        "\n"
        "The layer's enable variable is set in the started game's environment only, never user-wide.\n"
        "Close the game fully before srxr starts it: a process already running doesn't get the variable.\n"
        "\n"
        "Examples:\n"
        "  srxr launch iracing --loader-debug info\n"
        "  srxr launch iracing --no-layer\n"
        "\n"
        "Exit codes: 0 started (or listed, or a dry run with nothing refused), 1 refused or failed, 2 bad arguments.\n";
    return text;
}

std::string versionText(const std::string& version, const std::string& commit, const std::string& branch)
{
    return "srxr " + version + " (commit " + commit + ", branch " + branch + ")\n";
}

// ---- Game list ------------------------------------------------------------------------

GameListResult parseGameList(std::string_view text)
{
    GameListResult result;
    const json::ParseResult parsed = json::parse(text);
    if (!parsed.ok) {
        result.error = "not valid JSON: " + parsed.error;
        return result;
    }
    const json::Value& root = parsed.value;
    Checker check;
    if (root.type != json::Type::Object) {
        check.fail(root, "(top level)", std::string("must be an object, not ") + json::toString(root.type));
        result.error = check.error();
        return result;
    }
    auto done = [&]() {
        result.error = check.error();
        return result;
    };
    // testMaskPanel and rigMaskPanel belong to SimRacingXR_Launcher (TestMaskPanelConfig,
    // RigMaskPanelConfig), which checks them.
    if (!check.onlyKnownMembers(root, "", {"$schema", "version", "games", "testMaskPanel", "rigMaskPanel"})) {
        return done();
    }
    std::string schemaRef;
    if (!check.readString(root, "", "$schema", false, false, schemaRef)) {
        return done();
    }
    const json::Value* version = root.find("version");
    if (version == nullptr) {
        check.fail(root, "version", "missing (required)");
        return done();
    }
    if (version->type != json::Type::Number || !version->integer) {
        check.fail(*version, "version", "must be an integer");
        return done();
    }
    if (version->number > kGameListVersion) {
        check.fail(*version, "version",
                   version->text + " is from a newer srxr; this one reads version " + std::to_string(kGameListVersion));
        return done();
    }
    if (version->number != kGameListVersion) {
        check.fail(*version, "version", "must be " + std::to_string(kGameListVersion));
        return done();
    }
    result.list.version = kGameListVersion;

    const json::Value* games = root.find("games");
    if (games == nullptr) {
        check.fail(root, "games", "missing (required)");
        return done();
    }
    if (games->type != json::Type::Array) {
        check.fail(*games, "games", std::string("must be an array, not ") + json::toString(games->type));
        return done();
    }
    if (games->items.empty()) {
        check.fail(*games, "games", "must list at least one game");
        return done();
    }
    for (std::size_t i = 0; i < games->items.size(); ++i) {
        GameEntry game;
        if (!readGame(check, games->items[i], i, game)) {
            return done();
        }
        for (std::size_t k = 0; k < result.list.games.size(); ++k) {
            if (result.list.games[k].id == game.id) {
                check.fail(*games->items[i].find("id"), "games[" + std::to_string(i) + "].id",
                           "\"" + game.id + "\" is already used by games[" + std::to_string(k) + "]");
                return done();
            }
        }
        result.list.games.push_back(std::move(game));
    }
    result.ok = true;
    return result;
}

std::vector<std::filesystem::path> gameListSearchPaths(const std::filesystem::path& dataRoot,
                                                       const std::filesystem::path& exeDir)
{
    std::vector<std::filesystem::path> out;
    if (!dataRoot.empty()) {
        out.push_back((dataRoot / kDataFolder / kConfigFolder / kGameListName).lexically_normal());
    }
    if (!exeDir.empty()) {
        out.push_back((exeDir / kConfigFolder / kGameListName).lexically_normal());
    }
    return out;
}

const GameEntry* findGame(const GameList& list, std::string_view id)
{
    for (const GameEntry& game : list.games) {
        if (equalsIgnoreCase(game.id, id)) {
            return &game;
        }
    }
    return nullptr;
}

// ---- Environment variables in paths --------------------------------------------------

ExpandResult expandEnvironmentVariables(const std::string& text, const std::vector<std::string>& environment)
{
    ExpandResult r;
    std::string out;
    std::size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c != '%') {
            out += c;
            ++i;
            continue;
        }
        const std::size_t close = text.find('%', i + 1);
        if (close == std::string::npos) {
            out.append(text, i, std::string::npos);  // a lone '%' stays as it is
            break;
        }
        if (close == i + 1) {
            out += '%';  // "%%": the first one stays, the second may open a name
            ++i;
            continue;
        }
        const std::string name = text.substr(i + 1, close - i - 1);
        const std::optional<std::string> value = environmentValue(environment, name);
        if (!value) {
            r.missing = name;
            r.text = text;
            return r;
        }
        out += *value;
        i = close + 1;
    }
    r.ok = true;
    r.text = out;
    return r;
}

// ---- Launch plan ----------------------------------------------------------------------

std::filesystem::path defaultManifestPath(const std::filesystem::path& exeDir)
{
    return (exeDir / kLayerFolder / kLayerManifestName).lexically_normal();
}

std::filesystem::path launchLogPath(const std::filesystem::path& dataRoot)
{
    if (dataRoot.empty()) {
        return {};
    }
    return (dataRoot / kDataFolder / "logs" / kLaunchLogName).lexically_normal();
}

LaunchPlan buildLaunchPlan(const LaunchInput& in, const FileExists& isFile)
{
    LaunchPlan plan;
    const LaunchRequest& rq = in.request;
    const GameEntry& game = in.game;
    auto exists = [&isFile](const std::filesystem::path& p) { return !p.empty() && isFile && isFile(p); };

    // The exe: --exe, or the first candidate that exists.
    if (!rq.exe.empty()) {
        if (exists(rq.exe)) {
            plan.exe = rq.exe.lexically_normal();
        } else {
            plan.refusals.push_back("No file at " + pathToUtf8(rq.exe) + " (--exe).");
        }
    } else {
        for (std::size_t k = 0; k < game.exeCandidates.size(); ++k) {
            const std::string& candidate = game.exeCandidates[k];
            const std::string label = "exe candidate " + std::to_string(k + 1) + ": ";
            const ExpandResult expanded = expandEnvironmentVariables(candidate, in.parentEnvironment);
            if (!expanded.ok) {
                plan.notes.push_back(label + "%" + expanded.missing + "% is not set, skipped (" + candidate + ")");
                continue;
            }
            const std::filesystem::path p = textToPath(expanded.text).lexically_normal();
            if (exists(p)) {
                plan.exe = p;
                plan.notes.push_back(label + "found " + pathToUtf8(p));
                break;
            }
            plan.notes.push_back(label + "not found: " + pathToUtf8(p));
        }
        if (plan.exe.empty()) {
            plan.refusals.push_back("No exe found for " + game.name + ": none of the " +
                                    std::to_string(game.exeCandidates.size()) + " path(s) in " +
                                    pathToUtf8(in.gameListFile) +
                                    " exists. Pass --exe <path>, or put a copy of launcher.json with the right path in "
                                    "%LOCALAPPDATA%\\SimRacingXR\\config.");
        }
    }
    if (!plan.exe.empty()) {
        plan.workDir = plan.exe.parent_path();
    }

    // Processes that would not get the environment.
    for (const std::string& name : game.mustNotBeRunning) {
        const bool running = std::any_of(in.runningProcesses.begin(), in.runningProcesses.end(),
                                         [&name](const std::string& p) { return equalsIgnoreCase(p, name); });
        if (!running) {
            continue;
        }
        const std::string message = name + " is already running, and a process srxr doesn't start doesn't get the "
                                           "environment srxr sets. Close " + game.name +
                                    " fully first (including its tray icon), then run srxr again.";
        if (rq.force) {
            plan.warnings.push_back(message + " (--force: starting anyway; the layer setting may not apply.)");
        } else {
            plan.refusals.push_back(message + " (--force starts anyway.)");
        }
    }
    if (!in.processListRead && !game.mustNotBeRunning.empty()) {
        plan.warnings.push_back("Can't read the list of running processes: make sure none of " +
                                join(game.mustNotBeRunning, ", ") + " is running.");
    }

    // The layer's variables, from the manifest.
    const openxr::LayerManifestInfo& m = in.manifestInfo;
    LayerVariables variables;
    if (m.valid) {
        variables.enableEnvironment = m.enableEnvironment;
        variables.disableEnvironment = m.disableEnvironment;
    }
    if (rq.mode == LayerMode::WithLayer) {
        if (!m.valid) {
            plan.refusals.push_back("The layer manifest can't be used: " + m.error +
                                    ". Pass --manifest <path to SimRacingXR_Layer.json>.");
        } else {
            if (m.enableEnvironment.empty()) {
                plan.warnings.push_back("The manifest has no enable_environment: if it is registered, the layer loads "
                                        "into every OpenXR app, not just " + game.name + ".");
            }
            std::string error;
            const std::filesystem::path library = openxr::layerLibraryFile(in.manifest, m, error);
            if (library.empty()) {
                plan.refusals.push_back("The manifest's library_path can't be resolved: " + error);
            } else if (!exists(library)) {
                plan.refusals.push_back("The manifest's library_path finds no DLL at " + pathToUtf8(library) +
                                        ": the loader would skip the layer.");
            }
            if (in.registration) {
                addRegistrationChecks(*in.registration, in.manifest, rq.force, plan);
            }
        }
    } else if (!m.valid) {
        plan.warnings.push_back("The layer manifest can't be read (" + m.error +
                                "), so its disable variable isn't set: the layer stays out only because srxr doesn't "
                                "set its enable variable.");
    }

    plan.environment = buildChildEnvironment(in.parentEnvironment, variables, rq.mode, rq.loaderDebug);
    std::vector<std::string> shownNames;
    for (const std::string& name : {variables.enableEnvironment, variables.disableEnvironment,
                                    std::string(kLoaderDebugVariable)}) {
        if (name.empty() || std::any_of(shownNames.begin(), shownNames.end(),
                                        [&name](const std::string& n) { return environmentNamesEqual(n, name); })) {
            continue;
        }
        shownNames.push_back(name);
        const std::optional<std::string> value = environmentValue(plan.environment, name);
        plan.environmentChanges.push_back(value ? name + "=" + *value : name + " not set");
    }

    // The command line: the game's own arguments, then the ones after "--".
    std::vector<std::string> arguments = game.arguments;
    arguments.insert(arguments.end(), rq.gameArguments.begin(), rq.gameArguments.end());
    if (!plan.exe.empty()) {
        plan.commandLine = quoteCommandLineArgument(pathToUtf8(plan.exe));
        for (const std::string& a : arguments) {
            plan.commandLine += ' ';
            plan.commandLine += quoteCommandLineArgument(a);
        }
    }

    // The header, in the style of the bench's console log header.
    std::string layer = rq.mode == LayerMode::WithLayer ? "on" : "off";
    if (m.valid) {
        layer += " (" + m.name + "; enable " + (m.enableEnvironment.empty() ? std::string("(none)") : m.enableEnvironment) +
                 "; disable " + m.disableEnvironment + ")";
    } else {
        layer += " (manifest not read: " + m.error + ")";
    }
    std::string gameLine = "# game " + game.name + " (" + game.id + ")";
    if (!game.layerProcess.empty()) {
        gameLine += ", OpenXR in " + game.layerProcess;
    }
    plan.header = {
        "# " + std::string(kLaunchLogName) + " " + in.dateUtc + " (srxr " + in.version + ")",
        gameLine,
        "# exe " + (plan.exe.empty() ? std::string("(not found)") : pathToUtf8(plan.exe)),
    };
    if (!arguments.empty()) {
        std::vector<std::string> quoted;
        for (const std::string& a : arguments) {
            quoted.push_back(quoteCommandLineArgument(a));
        }
        plan.header.push_back("# arguments " + join(quoted, " "));
    }
    plan.header.push_back("# workdir " + (plan.workDir.empty() ? std::string("(none)") : pathToUtf8(plan.workDir)));
    plan.header.push_back("# manifest " + pathToUtf8(in.manifest));
    plan.header.push_back("# layer " + layer);
    plan.header.push_back("# environment " + join(plan.environmentChanges, ", "));
    plan.header.push_back(std::string("# XR_LOADER_DEBUG ") + (rq.loaderDebug.empty() ? "not set by srxr" : rq.loaderDebug));
    plan.header.push_back("# games " + pathToUtf8(in.gameListFile));
    if (!in.logFile.empty()) {
        plan.header.push_back("# log " + pathToUtf8(in.logFile));
    }

    plan.canStart = plan.refusals.empty();
    return plan;
}

std::vector<std::string> planText(const LaunchPlan& plan)
{
    std::vector<std::string> lines = plan.header;
    for (const std::string& note : plan.notes) {
        lines.push_back("# " + note);
    }
    for (const std::string& warning : plan.warnings) {
        lines.push_back("WARNING: " + warning);
    }
    for (const std::string& refusal : plan.refusals) {
        lines.push_back("REFUSED: " + refusal);
    }
    return lines;
}

std::string listText(const GameList& list, const std::filesystem::path& source,
                     const std::vector<std::string>& environment, const FileExists& isFile)
{
    std::string text = "Games in " + pathToUtf8(source) + ":\n";
    for (const GameEntry& game : list.games) {
        text += "\n  " + game.id + "  " + game.name + "\n";
        std::string found;
        std::vector<std::string> tried;
        for (const std::string& candidate : game.exeCandidates) {
            const ExpandResult expanded = expandEnvironmentVariables(candidate, environment);
            if (!expanded.ok) {
                tried.push_back(candidate + " (%" + expanded.missing + "% not set)");
                continue;
            }
            const std::filesystem::path p = textToPath(expanded.text).lexically_normal();
            if (isFile && isFile(p)) {
                found = pathToUtf8(p);
                break;
            }
            tried.push_back(pathToUtf8(p));
        }
        if (!found.empty()) {
            text += "    exe: " + found + "\n";
        } else {
            text += "    exe: not found (tried " + join(tried, "; ") + ")\n";
        }
        if (!game.layerProcess.empty()) {
            text += "    OpenXR in: " + game.layerProcess + "\n";
        }
        if (!game.mustNotBeRunning.empty()) {
            text += "    must not be running: " + join(game.mustNotBeRunning, ", ") + "\n";
        }
        if (!game.note.empty()) {
            text += "    note: " + game.note + "\n";
        }
    }
    text += "\nStart one with: srxr launch <id>   (srxr help for the options)\n";
    return text;
}

// ---- The whole program ------------------------------------------------------------------

int runCli(const std::vector<std::string>& args, CliPlatform& platform, const BuildInfo& build)
{
    const ParseResult parsed = parseArguments(args);
    if (!parsed.ok) {
        platform.err("srxr: " + parsed.error + "\nRun 'srxr help' for the usage.\n");
        return kExitUsage;
    }
    const Request& q = parsed.request;
    if (q.command == Command::Help) {
        platform.out(helpText());
        return kExitOk;
    }
    if (q.command == Command::Version) {
        platform.out(versionText(build.version, build.commit, build.branch));
        return kExitOk;
    }

    const FileExists isFile = [&platform](const std::filesystem::path& p) { return platform.isFile(p); };
    const std::filesystem::path exeDir = platform.exeDir();
    const std::filesystem::path dataRoot = platform.dataRoot();

    // launcher.json: --config, or the first of the search paths that exists.
    std::vector<std::filesystem::path> searched =
        q.configFile.empty() ? gameListSearchPaths(dataRoot, exeDir)
                             : std::vector<std::filesystem::path>{platform.absolute(q.configFile)};
    std::filesystem::path gameListFile;
    for (const auto& candidate : searched) {
        if (platform.isFile(candidate)) {
            gameListFile = candidate;
            break;
        }
    }
    if (gameListFile.empty()) {
        std::vector<std::string> shown;
        for (const auto& p : searched) {
            shown.push_back(pathToUtf8(p));
        }
        platform.err("srxr: no game list found; looked for " + join(shown, ", ") + "\n");
        return kExitRefused;
    }
    const std::optional<std::string> gameListText = platform.readFile(gameListFile);
    if (!gameListText) {
        platform.err("srxr: can't read " + pathToUtf8(gameListFile) + "\n");
        return kExitRefused;
    }
    const GameListResult games = parseGameList(*gameListText);
    if (!games.ok) {
        platform.err("srxr: " + pathToUtf8(gameListFile) + " is refused: " + games.error + "\n");
        return kExitRefused;
    }

    const std::vector<std::string> environment = platform.environment();
    if (q.command == Command::List) {
        platform.out(listText(games.list, gameListFile, environment, isFile));
        return kExitOk;
    }

    // Launch.
    const GameEntry* game = findGame(games.list, q.launch.gameId);
    if (game == nullptr) {
        std::vector<std::string> ids;
        for (const GameEntry& g : games.list.games) {
            ids.push_back(g.id);
        }
        platform.err("srxr: unknown game '" + q.launch.gameId + "' (known: " + join(ids, ", ") + ", from " +
                     pathToUtf8(gameListFile) + ")\n");
        return kExitUsage;
    }

    LaunchInput in;
    in.request = q.launch;
    if (!in.request.exe.empty()) {
        in.request.exe = platform.absolute(in.request.exe);
    }
    in.game = *game;
    in.parentEnvironment = environment;
    in.manifest = q.launch.manifest.empty() ? defaultManifestPath(exeDir) : platform.absolute(q.launch.manifest);
    if (const std::optional<std::string> text = platform.readFile(in.manifest)) {
        in.manifestInfo = openxr::parseLayerManifest(*text);
        if (!in.manifestInfo.valid) {
            in.manifestInfo.error = pathToUtf8(in.manifest) + ": " + in.manifestInfo.error;
        }
    } else {
        in.manifestInfo.error = "no manifest file at " + pathToUtf8(in.manifest);
    }
    bool listRead = true;
    in.runningProcesses = platform.runningProcesses(listRead);
    in.processListRead = listRead;
    if (in.request.mode == LayerMode::WithLayer && in.manifestInfo.valid) {
        in.registration = platform.registration(in.manifest);
    }
    in.gameListFile = gameListFile;
    in.logFile = in.request.dryRun ? std::filesystem::path() : launchLogPath(dataRoot);
    in.dateUtc = platform.utcNow();
    in.version = build.version;

    LaunchPlan plan = buildLaunchPlan(in, isFile);
    if (in.manifestInfo.valid) {
        for (const std::string& w : platform.globalEnvironmentWarnings(
                 {in.manifestInfo.enableEnvironment, in.manifestInfo.disableEnvironment})) {
            plan.warnings.push_back(w);
        }
    }

    std::vector<std::string> lines = planText(plan);
    std::string printed;
    for (const std::string& line : lines) {
        printed += line + "\n";
    }
    platform.out(printed);

    if (!plan.canStart) {
        platform.err("srxr: " + game->name + " not started (" + std::to_string(plan.refusals.size()) +
                     " refusal(s) above).\n");
        return kExitRefused;
    }
    if (q.launch.dryRun) {
        platform.out("Dry run: nothing started.\n");
        return kExitOk;
    }

    std::uint32_t processId = 0;
    std::string error;
    if (!platform.start(plan, processId, error)) {
        lines.push_back("# start failed: " + error);
        std::string ignored;
        if (!in.logFile.empty()) {
            platform.writeLines(in.logFile, lines, ignored);
        }
        platform.err("srxr: can't start " + pathToUtf8(plan.exe) + ": " + error + "\n");
        return kExitRefused;
    }
    const std::string started = "# started " + pathToUtf8(plan.exe.filename()) + ", process id " +
                                std::to_string(processId) + ", " + toString(q.launch.mode) + "; srxr does not wait for it";
    lines.push_back(started);
    platform.out(started.substr(2) + ".\n");
    if (!in.logFile.empty()) {
        std::string logError;
        if (!platform.writeLines(in.logFile, lines, logError)) {
            platform.err("srxr: warning: can't write " + pathToUtf8(in.logFile) + ": " + logError + "\n");
        }
    }
    return kExitOk;
}

}  // namespace srxr::frontend::cli
