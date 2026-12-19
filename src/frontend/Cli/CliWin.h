// CliWin: the Windows side of srxr (M2; SR-09, IF-10, IT-02). Windows only.
// Owner: frontend-dev. UTF-8 inside, UTF-16 at every Windows API call (through
// the launcher's WinUtil).
#pragma once

#include "SrxrCli.h"

namespace srxr::frontend::cli {

class WindowsCliPlatform final : public CliPlatform {
public:
    std::vector<std::string> environment() override;
    std::filesystem::path exeDir() override;
    std::filesystem::path dataRoot() override;
    std::filesystem::path absolute(const std::filesystem::path& path) override;
    bool isFile(const std::filesystem::path& file) override;
    std::optional<std::string> readFile(const std::filesystem::path& file) override;
    // Toolhelp32 snapshot: the exe file name of every process.
    std::vector<std::string> runningProcesses(bool& ok) override;
    // HKCU implicit layers key (where the launcher and Register-Layer.ps1 register).
    std::optional<openxr::RegistrationStatus> registration(const std::filesystem::path& manifest) override;
    std::vector<std::string> globalEnvironmentWarnings(const LayerVariables& variables) override;
    std::string utcNow() override;
    // CreateProcessW with the plan's UTF-16 environment block (CREATE_UNICODE_ENVIRONMENT),
    // no inherited handles; closes its handles at once and does not wait. Fails, naming
    // the variable, when srxr's environment had an entry that isn't valid UTF-16 or the
    // plan has one that isn't valid UTF-8, instead of passing on a cut or changed block.
    bool start(const LaunchPlan& plan, std::uint32_t& processId, std::string& error) override;
    bool writeLines(const std::filesystem::path& file, const std::vector<std::string>& lines, std::string& error) override;
    // WriteConsoleW on a console, UTF-8 bytes with CRLF when redirected to a file or pipe.
    // A failed write (closed pipe, full disk) is ignored: there is nowhere left to report it.
    void out(const std::string& text) override;
    void err(const std::string& text) override;

private:
    // Names of srxr's environment entries that aren't valid UTF-16 (left out of
    // environment()); start() refuses while there are any.
    std::vector<std::string> invalidEnvironment_;
};

}  // namespace srxr::frontend::cli
