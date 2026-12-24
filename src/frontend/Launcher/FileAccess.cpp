// FileAccess: the launcher's small file helpers (SR-14, IF-08).
#include "FileAccess.h"

#include <fstream>
#include <ios>
#include <sstream>
#include <system_error>

namespace srxr::frontend {

bool isFileStd(const std::filesystem::path& file)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec);
}

FileState fileStateStd(const std::filesystem::path& file)
{
    std::error_code ec;  // also set for a missing file, so only the type counts
    switch (std::filesystem::status(file, ec).type()) {
    case std::filesystem::file_type::regular:
        return FileState::File;
    case std::filesystem::file_type::not_found:
        return FileState::Missing;
    default:
        return FileState::Unknown;
    }
}

std::optional<std::string> readTextFileStd(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::in | std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        return std::nullopt;
    }
    return text.str();
}

std::optional<std::string> readTextFileUpTo(const std::filesystem::path& file, std::size_t maxBytes)
{
    std::ifstream in(file, std::ios::in | std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string text(maxBytes, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (in.bad()) {
        return std::nullopt;
    }
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
}

bool replaceFileStd(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error)
{
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    return true;
}

bool writeFileAtomic(const std::filesystem::path& file, const std::string& text, const ReplaceFileFn& replace, std::string& error)
{
    if (file.empty() || !file.has_filename()) {
        error = "no file name";
        return false;
    }
    std::error_code ec;
    const std::filesystem::path folder = file.parent_path();
    if (!folder.empty()) {
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            error = "can't create the folder: " + ec.message();
            return false;
        }
    }
    std::filesystem::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!out) {
            error = "can't create the temp file";
            return false;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            std::filesystem::remove(temp, ec);
            error = "can't write the temp file";
            return false;
        }
    }
    std::string replaceError;
    const ReplaceFileFn& doReplace = replace ? replace : ReplaceFileFn(replaceFileStd);
    if (!doReplace(temp, file, replaceError)) {
        std::filesystem::remove(temp, ec);
        error = "can't replace the file: " + replaceError;
        return false;
    }
    return true;
}

}  // namespace srxr::frontend
