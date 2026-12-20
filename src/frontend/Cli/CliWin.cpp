// CliWin: the Windows side of srxr (Windows only).
#include "CliWin.h"

#include "WinUtil.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <ctime>
#include <fstream>
#include <system_error>

namespace srxr::frontend::cli {

namespace {

// Writes all of text, or stops at the first failure (a closed pipe or console, a full
// disk): the caller can't report that anywhere, so it is ignored.
void writeHandle(DWORD which, const std::string& text)
{
    HANDLE h = GetStdHandle(which);
    if (h == nullptr || h == INVALID_HANDLE_VALUE || text.empty()) {
        return;
    }
    DWORD mode = 0;
    if (GetConsoleMode(h, &mode)) {
        const std::wstring wide = win::widen(text);
        std::size_t done = 0;
        while (done < wide.size()) {
            DWORD written = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(wide.size() - done, 16 * 1024));
            if (!WriteConsoleW(h, wide.data() + done, chunk, &written, nullptr) || written == 0) {
                return;
            }
            done += written;
        }
        return;
    }
    // A file or a pipe: UTF-8 bytes with CRLF, as Notepad and PowerShell expect. A "\n"
    // that already follows a '\r' is left alone, so "\r\n" stays "\r\n".
    std::string bytes;
    bytes.reserve(text.size() + text.size() / 16);
    char previous = '\0';
    for (const char c : text) {
        if (c == '\n' && previous != '\r') {
            bytes += '\r';
        }
        bytes += c;
        previous = c;
    }
    std::size_t done = 0;
    while (done < bytes.size()) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - done, 1u << 20));
        if (!WriteFile(h, bytes.data() + done, chunk, &written, nullptr) || written == 0) {
            return;
        }
        done += written;
    }
}

}  // namespace

std::vector<std::string> WindowsCliPlatform::environment()
{
    invalidEnvironment_.clear();
    return win::currentEnvironment(&invalidEnvironment_);
}

std::filesystem::path WindowsCliPlatform::exeDir()
{
    return win::launcherExePath().lexically_normal().parent_path();
}

std::filesystem::path WindowsCliPlatform::dataRoot()
{
    return win::dataRoot();
}

std::filesystem::path WindowsCliPlatform::absolute(const std::filesystem::path& path)
{
    std::error_code ec;
    const std::filesystem::path p = std::filesystem::absolute(path, ec);
    return ec ? path : p.lexically_normal();
}

bool WindowsCliPlatform::isFile(const std::filesystem::path& file)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec);
}

std::optional<std::string> WindowsCliPlatform::readFile(const std::filesystem::path& file)
{
    return readWholeFile(file);
}

std::vector<std::string> WindowsCliPlatform::runningProcesses(bool& ok)
{
    std::vector<std::string> names;
    ok = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return names;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        ok = true;
        do {
            names.push_back(win::narrow(entry.szExeFile));
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return names;
}

std::optional<openxr::RegistrationStatus> WindowsCliPlatform::registration(const std::filesystem::path& manifest)
{
    openxr::WindowsRegistryStore store;
    return openxr::queryRegistration(store, manifest);
}

std::vector<std::string> WindowsCliPlatform::globalEnvironmentWarnings(const LayerVariables& variables)
{
    return win::globalEnvironmentWarnings(variables);
}

std::string WindowsCliPlatform::utcNow()
{
    return utcIso(std::time(nullptr));
}

bool WindowsCliPlatform::start(const LaunchPlan& plan, std::uint32_t& processId, std::string& error)
{
    if (!invalidEnvironment_.empty()) {
        error = win::invalidEnvironmentError(invalidEnvironment_);
        return false;
    }
    std::wstring environment;
    if (!win::environmentBlock(plan.environment, environment, error)) {
        return false;
    }
    const std::optional<std::wstring> wideCommandLine = win::widenStrict(plan.commandLine);
    if (!wideCommandLine) {
        error = "the command line is not valid UTF-8";
        return false;
    }
    std::wstring commandLine = *wideCommandLine;  // CreateProcessW may write into it
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // A GUI exe (the iRacing UI) ignores CREATE_NEW_CONSOLE; a console exe gets its own
    // window instead of sharing srxr's, which closes when srxr returns.
    const BOOL created = CreateProcessW(plan.exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                                        CREATE_UNICODE_ENVIRONMENT | CREATE_NEW_CONSOLE, environment.data(),
                                        plan.workDir.empty() ? nullptr : plan.workDir.c_str(), &si, &pi);
    if (!created) {
        const DWORD code = GetLastError();
        error = win::errorText(code);
        if (code == ERROR_ELEVATION_REQUIRED) {
            error += ". The exe asks for administrator rights: run srxr from a terminal opened as administrator "
                     "(an elevated start through the shell would drop the layer's variable).";
        }
        return false;
    }
    processId = pi.dwProcessId;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool WindowsCliPlatform::writeLines(const std::filesystem::path& file, const std::vector<std::string>& lines,
                                    std::string& error)
{
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream outFile(file, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!outFile.is_open()) {
        error = "can't open the file for writing";
        return false;
    }
    for (const std::string& line : lines) {
        outFile << line << "\r\n";
    }
    outFile.close();
    if (!outFile) {
        error = "write failed";
        return false;
    }
    return true;
}

void WindowsCliPlatform::out(const std::string& text)
{
    writeHandle(STD_OUTPUT_HANDLE, text);
}

void WindowsCliPlatform::err(const std::string& text)
{
    writeHandle(STD_ERROR_HANDLE, text);
}

}  // namespace srxr::frontend::cli
