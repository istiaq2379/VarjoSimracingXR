// StatusWorker: everything the launcher shows that needs the system, gathered once a
// second on its own thread so the UI never waits (Windows only; IF-09, IF-10).
// Owner: frontend-dev.
//
// Reads the process list, the registry, VarjoLib's varjo_IsAvailable() (through
// diagnostics' SystemStatus), the layer registration in HKCU, the layer manifest and
// the tails of the bench console and layer logs. Never opens an OpenXR session:
// Varjo runs one OpenXR app at a time, and a status check must not take that slot.
#pragma once

#include "LauncherLogic.h"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace srxr::frontend {

struct StatusInputs {
    std::filesystem::path manifest;
    std::filesystem::path benchConsoleLog;
    std::filesystem::path layerLog;
};

struct StatusSnapshot {
    bool valid = false;        // false until the first query finished
    std::uint64_t serial = 0;  // grows with each query
    double queryMs = 0.0;      // how long the query took

    diagnostics::SystemStatus status;
    std::string varjoBaseVersionSource;  // "uninstall entry", "file version of ...", or empty

    openxr::LayerManifestInfo manifest;
    std::vector<std::string> manifestWarnings;
    openxr::RegistrationStatus registration;
    std::filesystem::path registeredPath;  // registrationPath(manifest)
    std::vector<std::string> environmentWarnings;

    bool benchConsoleExists = false;
    std::string benchConsoleTail;
    bool layerLogExists = false;
    std::optional<std::int64_t> layerLogWriteUnixS;
    std::string layerLogTail;
};

class StatusWorker {
public:
    static constexpr std::size_t kTailLines = 30;

    explicit StatusWorker(StatusInputs inputs);
    ~StatusWorker();
    StatusWorker(const StatusWorker&) = delete;
    StatusWorker& operator=(const StatusWorker&) = delete;

    void setInputs(const StatusInputs& inputs);  // takes effect at the next query
    void refreshNow();                           // wakes the worker for a query now
    std::shared_ptr<const StatusSnapshot> snapshot() const;  // the latest; never null

private:
    void run();

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    bool refresh_ = false;
    StatusInputs inputs_;
    std::shared_ptr<const StatusSnapshot> latest_;
    std::thread thread_;
};

}  // namespace srxr::frontend
