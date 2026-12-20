#pragma once

// RigMasks: the layer's masks from rig.json, at game start and live (M4 "Masks from a
// rig profile"; SR-01, SR-14, IF-06, IF-08; UT-15). Plain C++17 with no OpenXR or
// platform headers, so it is unit-tested anywhere.
//
// rig.json goes through srxr_config (src/config, frontend-dev): ConfigLoader reads it
// from the config folder, checks it against the embedded schema and RigConfig's extra
// check, and refuses a bad file with the field named, keeping the last good one (a
// missing file means the built-in default, which reproduces the M3 test box).
// activeMasks gives the enabled masks of the active rig, wheel and button box as
// MaskGeometry primitives already inflated by their margin_m; layerMasksFromRig turns
// them into LayerMasks with marginM 0, so nothing is inflated twice.
//
// RigMaskWatcher keeps the masks live: on its own thread, every live_reload_ms, it
// stats rig.json; when the stamp changed it reads the file (a file still being written
// is left for the next check), loads it through the same ConfigLoader, rebuilds the
// LayerMask list and the mesh with its alphas (buildMaskMesh) in its own storage, and
// publishes the mesh to the layer's MaskMeshStore (which checks it in full). The release
// hook uploads it on the render thread in steps, one at the first draw of each frame
// (MaskRenderer::beginMeshUpload and stepMeshUpload), and switches to it when it is all
// in. A refused file is logged once per distinct error and the masks in use stay; so do
// they when the file goes away or is empty. A file that can't be read is treated as not
// yet seen: read again at the next check, its cause logged once. Applied changes are logged at most once per logIntervalNs
// (plus the settled state once it has been steady that long), as M3's box watcher does.
//
// Threading and allocation as MaskSettingsWatcher: the thread touches only the file
// functions, its ConfigLoader, the MaskMeshStore and the log sink, never OpenXR, D3D or
// the layer's locks. It allocates (file text, the mesh, log lines); the frame path
// never does. poll() can be called directly with no thread (tests).

#include "ConfigLoader.h"
#include "LayerMasks.h"
#include "MaskSettings.h"
#include "RigConfig.h"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace srxr
{
// Where rig.json comes from, as functions, so tests run without files.
struct RigMaskSource {
    bool available = false;        // false: no config folder (why says so); the layer then uses the M3 test box
    std::string why;
    std::filesystem::path folder;  // the absolute config folder (ConfigStore)
    config::FileReader read;       // reads a file of the folder (config::readFileFromDisk)
    std::function<std::optional<MaskFileStamp>()> stat;  // rig.json's stamp; nullopt: no file
    std::string pathForLog;        // rig.json's full path, for the log
};

// %LOCALAPPDATA%\SimRacingXR\config\rig.json (resolveConfigFolderFromSystem). Never throws.
RigMaskSource systemRigMaskSource();

// The active masks as LayerMasks, in activeMasks' order, named "<owner> <owner id>/<id>".
// marginM is 0: activeMasks already inflated each primitive by its margin_m.
std::vector<LayerMask> layerMasksFromRig(const config::ActiveMasks& active);

// One rig.json load.
struct RigMaskLoad {
    bool accepted = false;  // the file was read and taken: masks are its masks
    bool usable = false;    // masks hold the masks in use (the file, the last good one or the built-in default)
    config::Source source = config::Source::None;
    std::vector<LayerMask> masks;
    std::vector<std::string> logLines;  // ConfigLoader's lines and activeMasks' problems
    std::string error;                  // why the file was refused, when it was
};

// rig.json through one ConfigLoader. Not thread-safe: instance setup uses it first, then
// only the watcher thread.
class RigMaskReader
{
public:
    explicit RigMaskReader(const RigMaskSource& source);

    // Loads text as rig.json's content (what the source's read returned; Missing for no file).
    RigMaskLoad load(const config::FileRead& text);
    // Reads rig.json through the source, then loads it.
    RigMaskLoad loadFromSource();

    const RigMaskSource& source() const { return m_source; }

private:
    RigMaskSource m_source;
    std::shared_ptr<config::FileRead> m_next;  // what the loader's reader hands back
    config::ConfigLoader m_loader;
};

class RigMaskWatcher
{
public:
    using ClockNs = std::function<int64_t()>;
    using LogSink = std::function<void(const std::string&)>;

    // reader: the reader instance setup loaded rig.json with (the watcher owns it from
    // now on). startStamp: rig.json's stamp before that load (nullopt: no file then), so
    // an unchanged file isn't loaded again. store receives every applied mesh.
    RigMaskWatcher(std::unique_ptr<RigMaskReader> reader, std::optional<MaskFileStamp> startStamp, MaskMeshStore& store, MaskMeshLimits limits,
        int64_t logIntervalNs);
    ~RigMaskWatcher();  // stop()

    RigMaskWatcher(const RigMaskWatcher&) = delete;
    RigMaskWatcher& operator=(const RigMaskWatcher&) = delete;

    // One check at time nowNs (monotonic). Log lines are appended to logLines.
    void poll(int64_t nowNs, std::vector<std::string>& logLines);

    // Runs poll every periodMs on a thread, lines to sink. False, with the cause, when the
    // thread can't start (the masks then stay as loaded). periodMs must be > 0.
    bool start(uint32_t periodMs, ClockNs clock, LogSink sink, std::string& error);
    void stop() noexcept;  // wakes and joins the thread; safe when not started and twice

    uint64_t appliedChanges() const;  // meshes published by poll
    uint64_t checks() const;

private:
    void pollLocked(int64_t nowNs, std::vector<std::string>& logLines);
    void logApplied(std::vector<std::string>& logLines) const;

    std::unique_ptr<RigMaskReader> m_reader;
    MaskMeshStore& m_store;
    const MaskMeshLimits m_limits;
    const int64_t m_logIntervalNs;

    mutable std::mutex m_pollMutex;  // the poll state below; never taken on the frame path
    std::optional<MaskFileStamp> m_lastStamp;
    bool m_reportedMissing = false;
    bool m_reportedEmpty = false;
    std::string m_lastError;
    detection::Mesh m_mesh;          // the watcher's own build storage
    std::vector<float> m_alphas;
    std::vector<std::string> m_appliedLines;  // the last applied change, for the log
    bool m_loggedAny = false;
    int64_t m_lastLogNs = 0;
    bool m_pendingLog = false;
    uint64_t m_applied = 0;
    uint64_t m_checks = 0;

    std::mutex m_threadMutex;
    std::condition_variable m_wake;
    bool m_stopping = false;
    std::thread m_thread;
};

// The mesh for a mask list as the layer logs and publishes it: buildMaskMesh within
// limits, then one summary line after the per-mask lines in lines. Returns the counts;
// mesh and alphas hold the mesh (empty when no mask could be drawn).
MaskMeshCounts buildLayerMesh(const std::vector<LayerMask>& masks, const MaskMeshLimits& limits, detection::Mesh& mesh, std::vector<float>& alphas,
    std::vector<std::string>& lines, const char* summaryPrefix);
}  // namespace srxr
