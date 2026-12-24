// ConfigLoader: loads and checks every JSON config file (SR-14, IF-06, IF-08; UT-02, UT-18).
// Owner: frontend-dev. Part of srxr_config (src/config).
//
// Design rule (plan, Module design): a file that breaks its schema is refused with the
// field named, and the last good config is kept.
//
// Each file is registered once with its schema text (the embedded copy of
// schemas/<name>.schema.json, see EmbeddedConfig.h), an optional built-in default (the
// embedded copy of config/<name>) and an optional check for what the schema can't say
// (RigConfig: unique ids, active ids that exist). load(name) then reads
// <config folder>/<name>, parses it (JsonValue), checks it against the schema and the
// extra check, and either takes it as the new good config or refuses it and keeps
// what was good before:
//
//   file read and good             -> in use: the file           (Source::File)
//   file missing                   -> in use: the built-in default if registered,
//                                     else nothing                (Source::BuiltInDefault / None)
//   not JSON, breaks the schema or
//   fails the extra check, or
//   can't be read                  -> refused; in use: the last good config of this
//                                     file, else the built-in default, else nothing
//
// The error names the file and the field:
//   rig.json: /rigs/0/masks/1/size_m/2 (line 14 column 9): must be > 0
// Every load also returns lines for the log (diagnostics wiring comes later).
//
// Portable C++17, never throws. File reading is injectable for tests. Not thread
// safe: one loader per thread, or the caller locks. Reads happen when asked (at game
// start for the layer), never per frame.
#pragma once

#include "JsonSchema.h"
#include "JsonValue.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace srxr::config {

struct FileRead {
    enum class Status { Ok, Missing, Failed };
    Status status = Status::Failed;
    std::string text;   // when Ok
    std::string error;  // when Failed: why the file couldn't be read
};

using FileReader = std::function<FileRead(const std::filesystem::path& path)>;

// Reads the whole file from disk; Missing when it doesn't exist, Failed (with the
// reason) when it can't be read or is larger than json::kMaxDocumentBytes.
FileRead readFileFromDisk(const std::filesystem::path& path);

// Checks a schema-valid document for what the schema can't express. Returns false
// with the field named (json::describeField) in error.
using ExtraCheck = std::function<bool(const json::Value& document, std::string& error)>;

enum class Source {
    None,            // nothing usable: no file, no good copy, no default
    File,            // this load's file
    LastGood,        // the file was refused; an earlier good copy of it is in use
    BuiltInDefault,  // the embedded default (file missing, or refused before any good copy)
};
const char* toString(Source source);

struct LoadResult {
    bool accepted = false;  // this load read the file and took it
    Source source = Source::None;
    std::shared_ptr<const json::Value> config;  // the document in use; null when source is None
    std::string error;                          // why the file was refused or missing; empty when accepted
    std::vector<std::string> logLines;
};

class ConfigLoader {
public:
    // folder: ConfigStore's folder (resolveConfigFolder*().path). A folder that is not
    // absolute (empty, when ConfigStore failed) is never read: every file counts as
    // missing, so the built-in defaults apply, and nothing comes from the working directory.
    explicit ConfigLoader(std::filesystem::path folder, FileReader reader = readFileFromDisk);

    // Registers <name> (e.g. "rig.json"). The schema must load and the default, when
    // not empty, must pass the schema and the extra check; otherwise false with why in
    // error and nothing registered. Registering a name again replaces it (and forgets
    // its last good config).
    bool registerFile(std::string name, std::string_view schemaText, std::string_view defaultText,
                      ExtraCheck extraCheck, std::string& error);

    // Reads, checks and takes or refuses <folder>/<name>. An unregistered name is refused.
    LoadResult load(std::string_view name);

    // Checks text as if it were <name> without reading the disk or changing what is
    // in use (for the editor before it saves, and for tests).
    LoadResult check(std::string_view name, std::string_view text) const;

    bool isRegistered(std::string_view name) const { return find(name) != nullptr; }

    // The document in use for <name> (last good, or the default), or null.
    std::shared_ptr<const json::Value> current(std::string_view name) const;

    const std::filesystem::path& folder() const { return folder_; }

private:
    struct Entry {
        std::string name;
        json::Schema schema;
        ExtraCheck extraCheck;
        std::shared_ptr<const json::Value> builtInDefault;
        std::shared_ptr<const json::Value> lastGood;  // from a file
    };

    // Parse, schema, extra check. On success out holds the document.
    static bool checkText(const Entry& entry, std::string_view text, json::Value& out, std::string& error);
    const Entry* find(std::string_view name) const;

    std::filesystem::path folder_;
    FileReader reader_;
    std::vector<std::unique_ptr<Entry>> entries_;
};

}  // namespace srxr::config
