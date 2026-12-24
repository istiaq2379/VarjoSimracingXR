// ConfigLoader: loads and checks every JSON config file (SR-14, IF-06, IF-08; UT-02, UT-18).
#include "ConfigLoader.h"

#include "ConfigStore.h"

#include <fstream>
#include <system_error>
#include <utility>

namespace srxr::config {

namespace fs = std::filesystem;

FileRead readFileFromDisk(const fs::path& path)
{
    FileRead read;
    std::error_code ec;
    const fs::file_status status = fs::status(path, ec);
    if (status.type() == fs::file_type::not_found) {
        read.status = FileRead::Status::Missing;
        return read;
    }
    if (ec) {
        read.error = "can't look at the file: " + ec.message();
        return read;
    }
    if (!fs::is_regular_file(status)) {
        read.error = "is not a file";
        return read;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        read.error = "can't open the file (in use or no permission?)";
        return read;
    }
    // One byte more than the reader takes, so a larger file is reported as too large.
    std::string text(json::kMaxDocumentBytes + 1, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (in.bad()) {
        read.error = "reading the file failed";
        return read;
    }
    text.resize(static_cast<std::size_t>(in.gcount()));
    if (text.size() > json::kMaxDocumentBytes) {
        read.error = "the file is larger than 1 MiB";
        return read;
    }
    read.text = std::move(text);
    read.status = FileRead::Status::Ok;
    return read;
}

const char* toString(Source source)
{
    switch (source) {
    case Source::None: return "none";
    case Source::File: return "file";
    case Source::LastGood: return "last good";
    case Source::BuiltInDefault: return "built-in default";
    }
    return "?";
}

ConfigLoader::ConfigLoader(fs::path folder, FileReader reader)
    : folder_(std::move(folder)), reader_(reader ? std::move(reader) : FileReader(readFileFromDisk))
{
}

bool ConfigLoader::checkText(const Entry& entry, std::string_view text, json::Value& out, std::string& error)
{
    json::ParseResult parsed = json::parse(text);
    if (!parsed.ok) {
        error = "not valid JSON: " + parsed.error;
        return false;
    }
    std::vector<json::SchemaError> errors;
    if (!entry.schema.validate(parsed.value, errors)) {
        error = errors.empty() ? std::string("breaks its schema") : errors.front().toString();
        if (errors.size() > 1) {
            error += " (and " + std::to_string(errors.size() - 1) + " more)";
        }
        return false;
    }
    if (entry.extraCheck && !entry.extraCheck(parsed.value, error)) {
        if (error.empty()) {
            error = "refused by its check";
        }
        return false;
    }
    out = std::move(parsed.value);
    return true;
}

bool ConfigLoader::registerFile(std::string name, std::string_view schemaText, std::string_view defaultText,
                                ExtraCheck extraCheck, std::string& error)
{
    auto entry = std::make_unique<Entry>();
    entry->name = std::move(name);
    entry->extraCheck = std::move(extraCheck);
    std::string schemaError;
    if (!entry->schema.load(schemaText, schemaError)) {
        error = entry->name + ": " + schemaError;
        return false;
    }
    if (!defaultText.empty()) {
        json::Value value;
        std::string defaultError;
        if (!checkText(*entry, defaultText, value, defaultError)) {
            error = entry->name + ": the built-in default is refused: " + defaultError;
            return false;
        }
        entry->builtInDefault = std::make_shared<const json::Value>(std::move(value));
    }
    for (auto& existing : entries_) {
        if (existing->name == entry->name) {
            existing = std::move(entry);
            return true;
        }
    }
    entries_.push_back(std::move(entry));
    return true;
}

const ConfigLoader::Entry* ConfigLoader::find(std::string_view name) const
{
    for (const auto& entry : entries_) {
        if (entry->name == name) {
            return entry.get();
        }
    }
    return nullptr;
}

std::shared_ptr<const json::Value> ConfigLoader::current(std::string_view name) const
{
    const Entry* entry = find(name);
    if (entry == nullptr) {
        return nullptr;
    }
    return entry->lastGood ? entry->lastGood : entry->builtInDefault;
}

LoadResult ConfigLoader::check(std::string_view name, std::string_view text) const
{
    LoadResult result;
    const Entry* entry = find(name);
    if (entry == nullptr) {
        result.error = std::string(name) + ": no schema registered for this file";
        return result;
    }
    json::Value value;
    std::string error;
    if (!checkText(*entry, text, value, error)) {
        result.error = std::string(name) + ": " + error;
        return result;
    }
    result.accepted = true;
    result.source = Source::File;
    result.config = std::make_shared<const json::Value>(std::move(value));
    return result;
}

LoadResult ConfigLoader::load(std::string_view name)
{
    LoadResult result;
    Entry* entry = nullptr;
    for (auto& e : entries_) {
        if (e->name == name) {
            entry = e.get();
        }
    }
    if (entry == nullptr) {
        result.error = std::string(name) + ": no schema registered for this file";
        result.logLines.push_back("config: " + result.error);
        return result;
    }
    const fs::path path = folder_ / fs::path(std::string(name));
    const std::string where = pathToUtf8(path);
    // Never the working directory: without an absolute folder (ConfigStore couldn't
    // resolve one) nothing is read and the file counts as missing.
    FileRead read;
    if (folder_.is_absolute()) {
        read = reader_(path);
    } else {
        read.status = FileRead::Status::Missing;
        result.logLines.push_back("config: no config folder (LOCALAPPDATA unset?), so " + entry->name +
                                  " is not read from disk");
    }

    auto fallBack = [&](const std::string& why) {
        if (entry->lastGood) {
            result.source = Source::LastGood;
            result.config = entry->lastGood;
            result.logLines.push_back("config: " + why + "; keeping the last good " + entry->name);
        } else if (entry->builtInDefault) {
            result.source = Source::BuiltInDefault;
            result.config = entry->builtInDefault;
            result.logLines.push_back("config: " + why + "; using the built-in default " + entry->name);
        } else {
            result.source = Source::None;
            result.logLines.push_back("config: " + why + "; no " + entry->name + " to use");
        }
    };

    if (read.status == FileRead::Status::Missing) {
        const std::string notFound =
            folder_.is_absolute() ? entry->name + " not found at " + where : entry->name + " not read (no config folder)";
        result.error = entry->name + ": " + (folder_.is_absolute() ? "not found at " + where : "not read (no config folder)");
        // No file means "use the default": a fresh install, or the person deleted their
        // copy to go back to it. Without a default, the last good copy (if any) stays.
        if (entry->builtInDefault) {
            result.source = Source::BuiltInDefault;
            result.config = entry->builtInDefault;
            result.logLines.push_back("config: " + notFound + "; using the built-in default (copy config\\" +
                                      entry->name + " into the config folder to change it)");
        } else {
            fallBack(notFound);
        }
        return result;
    }
    if (read.status == FileRead::Status::Failed) {
        result.error = entry->name + ": can't read " + where + ": " + read.error;
        fallBack("refused " + where + ": " + read.error);
        return result;
    }

    json::Value value;
    std::string error;
    if (!checkText(*entry, read.text, value, error)) {
        result.error = entry->name + ": " + error;
        fallBack("refused " + where + ": " + error);
        return result;
    }
    entry->lastGood = std::make_shared<const json::Value>(std::move(value));
    result.accepted = true;
    result.source = Source::File;
    result.config = entry->lastGood;
    result.logLines.push_back("config: loaded " + where);
    return result;
}

}  // namespace srxr::config
