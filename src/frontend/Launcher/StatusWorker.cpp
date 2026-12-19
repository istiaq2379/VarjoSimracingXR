// StatusWorker: the launcher's once-a-second status query (Windows only).
#include "StatusWorker.h"

#include "SystemStatusWin.h"
#include "WinUtil.h"

#include <chrono>
#include <exception>
#include <system_error>
#include <utility>

namespace srxr::frontend {

namespace {

namespace dg = srxr::diagnostics;

constexpr std::size_t kTailBytes = 16 * 1024;
constexpr std::chrono::seconds kInterval{1};

StatusSnapshot query(dg::SystemProbe* probe, const StatusInputs& in, std::uint64_t serial)
{
    const auto started = std::chrono::steady_clock::now();
    StatusSnapshot s;
    s.serial = serial;

    if (probe) {
        try {
            dg::SystemStatusInput statusInput;
            statusInput.layerLogFile = in.layerLog;
            const dg::SystemFacts facts = dg::gatherSystemFacts(*probe, statusInput);
            s.status = dg::evaluateSystemStatus(facts, statusInput);
            s.varjoBaseVersionSource = facts.varjoBaseVersionSource;
        } catch (const std::exception& e) {
            s.status.varjoBase.sentence = std::string("Status query failed: ") + e.what();
        }
    }

    s.manifest = openxr::readLayerManifest(in.manifest);
    s.manifestWarnings = manifestWarnings(in.manifest, s.manifest);
    try {
        openxr::WindowsRegistryStore store(openxr::WindowsRegistryStore::Hive::CurrentUser);
        s.registration = openxr::queryRegistration(store, in.manifest);
        s.registeredPath = openxr::registrationPath(in.manifest);
    } catch (const std::exception& e) {
        s.registration.state = openxr::RegistrationState::QueryFailed;
        s.registration.error = e.what();
    }
    if (s.manifest.valid) {
        s.environmentWarnings = win::globalEnvironmentWarnings({s.manifest.enableEnvironment, s.manifest.disableEnvironment});
    }

    if (const std::optional<std::string> text = readFileTail(in.benchConsoleLog, kTailBytes)) {
        s.benchConsoleExists = true;
        s.benchConsoleTail = lastLines(*text, StatusWorker::kTailLines);
    }
    if (const std::optional<std::string> text = readFileTail(in.layerLog, kTailBytes)) {
        s.layerLogExists = true;
        s.layerLogTail = lastLines(*text, StatusWorker::kTailLines);
        s.layerLogWriteUnixS = win::fileWriteUnixS(in.layerLog);
    }

    s.queryMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    s.valid = true;
    return s;
}

}  // namespace

StatusWorker::StatusWorker(StatusInputs inputs)
    : inputs_(std::move(inputs)), latest_(std::make_shared<const StatusSnapshot>())
{
    thread_ = std::thread([this] { run(); });
}

StatusWorker::~StatusWorker()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) {
        thread_.join();  // at most one query (well under a second) at exit
    }
}

void StatusWorker::setInputs(const StatusInputs& inputs)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        inputs_ = inputs;
        refresh_ = true;
    }
    wake_.notify_all();
}

void StatusWorker::refreshNow()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        refresh_ = true;
    }
    wake_.notify_all();
}

std::shared_ptr<const StatusSnapshot> StatusWorker::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_;
}

void StatusWorker::run()
{
    // The probe lives on this thread only: it keeps VarjoLib.dll loaded once asked.
    std::unique_ptr<dg::SystemProbe> probe;
    try {
        probe = dg::makeWindowsSystemProbe();
    } catch (const std::exception&) {
    }
    std::uint64_t serial = 0;
    for (;;) {
        StatusInputs inputs;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                return;
            }
            inputs = inputs_;
            refresh_ = false;
        }
        auto next = std::make_shared<const StatusSnapshot>(query(probe.get(), inputs, ++serial));
        std::unique_lock<std::mutex> lock(mutex_);
        latest_ = std::move(next);
        wake_.wait_for(lock, kInterval, [this] { return stop_ || refresh_; });
        if (stop_) {
            return;
        }
    }
}

}  // namespace srxr::frontend
