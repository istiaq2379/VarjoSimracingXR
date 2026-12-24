// BenchProcess: starts and stops the bench the launcher owns (Windows only; M1,
// IF-10, IT-01). Owner: frontend-dev.
//
// Same rules as installer/dev/Start-BenchWithLayer.ps1: the layer's enable and
// disable variables are set only in the bench's own environment block, never in the
// launcher's, never user-wide. stdout and stderr go to bench-console.log through one
// inherited file handle (the only handle the bench inherits, apart from its console
// input). The bench reads its keys (Esc quits, V, P, A, D, C, M, 1 to 3) from a console, so the
// launcher gives it one: a console window that shows where the output goes and
// passes keys to the bench; it closes when the bench exits. When that console can't
// be made, the bench starts with a console of its own and no redirection (its keys
// still work; its output is not captured that time, and a warning says so).
#pragma once

#include "LauncherLogic.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace srxr::frontend {

struct BenchStartRequest {
    std::filesystem::path benchExe;
    std::string arguments;  // as typed, e.g. --use-hands
    std::filesystem::path workDir;
    std::filesystem::path manifest;
    std::filesystem::path consoleLog;
    std::filesystem::path consolePrevLog;  // the previous log is moved here; empty: just truncate
    LayerMode mode = LayerMode::WithLayer;
    bool loaderDebug = false;  // XR_LOADER_DEBUG=info for the bench only
};

class BenchProcess {
public:
    BenchProcess() = default;
    ~BenchProcess();  // leaves a running bench running; closes the launcher's handles
    BenchProcess(const BenchProcess&) = delete;
    BenchProcess& operator=(const BenchProcess&) = delete;

    // Starts the bench. Refuses while one the launcher started still runs. On success
    // warnings may hold notes (e.g. no console for keys). Returns false and sets error.
    bool start(const BenchStartRequest& request, std::string& error, std::vector<std::string>& warnings);

    // Sends Esc to the bench's console, as a person pressing it: the bench quits
    // cleanly and the layer writes "OpenXR instance destroyed (ok)".
    bool sendEscape(std::string& error);

    // Sends one key (Esc, a letter or a digit, as ASCII) to the bench's console, as a
    // person pressing it. True means the key was delivered, not that the bench acted on it.
    bool sendKey(char key, std::string& error);

    // TerminateProcess on the bench this launcher started, and nothing else. The
    // layer can't write its shutdown line, so the run log shows no clean shutdown.
    bool forceStop(std::string& error);

    // Cheap (no wait): notices that the bench exited and appends "# exit code N" to
    // its console log. Call once per frame.
    void poll();

    bool running() const { return process_ != nullptr; }
    unsigned long processId() const { return processId_; }
    std::optional<LayerMode> lastStartMode() const { return lastMode_; }
    std::optional<std::int64_t> lastStartUnixS() const { return lastStartUnixS_; }
    const std::string& lastExit() const { return lastExit_; }  // e.g. "exit code 0"; empty while running

private:
    void* process_ = nullptr;  // HANDLE
    unsigned long processId_ = 0;
    bool forceStopped_ = false;
    std::filesystem::path consoleLog_;
    std::optional<LayerMode> lastMode_;
    std::optional<std::int64_t> lastStartUnixS_;
    std::string lastExit_;
};

}  // namespace srxr::frontend
