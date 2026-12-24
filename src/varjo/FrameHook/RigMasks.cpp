#include "RigMasks.h"

#include "ConfigStore.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <system_error>
#include <utility>

namespace srxr
{
namespace
{
bool blank(const std::string& text)
{
    return text.find_first_not_of(" \t\r\n") == std::string::npos;
}

std::optional<MaskFileStamp> statFile(const std::filesystem::path& file)
{
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(file, error);
    if (error) {
        return std::nullopt;
    }
    const uintmax_t size = std::filesystem::file_size(file, error);
    if (error) {
        return std::nullopt;
    }
    MaskFileStamp stamp;
    stamp.modified = static_cast<int64_t>(modified.time_since_epoch().count());
    stamp.size = static_cast<uint64_t>(size);
    return stamp;
}
}  // namespace

RigMaskSource systemRigMaskSource()
{
    RigMaskSource source;
    try {
        const config::ConfigFolder folder = config::resolveConfigFolderFromSystem();
        if (!folder.ok) {
            source.why = folder.error;
            return source;
        }
        const std::filesystem::path file = config::configFile(folder, config::kRigFileName);
        source.available = true;
        source.folder = folder.path;
        source.read = &config::readFileFromDisk;
        source.stat = [file]() -> std::optional<MaskFileStamp> {
            try {
                return statFile(file);
            } catch (...) {
                return std::nullopt;
            }
        };
        source.pathForLog = config::pathToUtf8(file);
    } catch (const std::exception& e) {
        source = RigMaskSource{};
        source.why = std::string("resolving the config folder failed: ") + e.what();
    } catch (...) {
        source = RigMaskSource{};
        source.why = "resolving the config folder failed";
    }
    return source;
}

std::vector<LayerMask> layerMasksFromRig(const config::ActiveMasks& active)
{
    std::vector<LayerMask> masks;
    masks.reserve(active.masks.size());
    for (const config::ActiveMask& a : active.masks) {
        LayerMask mask;
        mask.name = std::string(config::toString(a.owner)) + " " + a.ownerId + "/" + a.id;
        switch (a.shape) {
        case config::MaskShape::Box:
            mask.primitive = a.box;
            break;
        case config::MaskShape::Cylinder:
            mask.primitive = a.cylinder;
            mask.radialSegments = a.segments;
            break;
        case config::MaskShape::Torus:
            mask.primitive = a.torus;
            mask.majorSegments = a.majorSegments;
            mask.minorSegments = a.minorSegments;
            break;
        }
        mask.marginM = 0.0f;  // activeMasks already inflated the primitive by margin_m
        mask.softM = a.softM;
        mask.softSteps = a.edgeSteps;
        mask.realWorld = a.realWorld;
        masks.push_back(std::move(mask));
    }
    return masks;
}

RigMaskReader::RigMaskReader(const RigMaskSource& source)
    : m_source(source)
    , m_next(std::make_shared<config::FileRead>())
    , m_loader(source.folder, [next = m_next](const std::filesystem::path&) { return *next; })
{
}

RigMaskLoad RigMaskReader::load(const config::FileRead& text)
{
    *m_next = text;
    const config::RigLoad rig = config::loadRigConfig(m_loader);
    *m_next = config::FileRead{};
    RigMaskLoad out;
    out.accepted = rig.load.accepted;
    out.source = rig.load.source;
    out.error = rig.load.error;
    out.logLines = rig.load.logLines;
    if (!rig.ok) {
        return out;
    }
    const config::ActiveMasks active = config::activeMasks(rig.config);
    for (const std::string& problem : active.problems) {
        out.logLines.push_back("rig.json: " + problem);
    }
    if (!active.ok) {
        return out;
    }
    out.usable = true;
    out.masks = layerMasksFromRig(active);
    return out;
}

RigMaskLoad RigMaskReader::loadFromSource()
{
    config::FileRead text;
    if (m_source.read) {
        text = m_source.read(m_source.folder / config::kRigFileName);
    } else {
        text.status = config::FileRead::Status::Missing;
    }
    return load(text);
}

MaskMeshCounts buildLayerMesh(const std::vector<LayerMask>& masks, const MaskMeshLimits& limits, detection::Mesh& mesh, std::vector<float>& alphas,
    std::vector<std::string>& lines, const char* summaryPrefix)
{
    MaskMeshReport report;
    buildMaskMesh(masks, limits, mesh, alphas, report);
    lines.insert(lines.end(), report.lines.begin(), report.lines.end());
    char skipped[48] = "";
    if (report.skipped > 0) {
        std::snprintf(skipped, sizeof(skipped), ", %u skipped (real_world 0)", report.skipped);
    }
    char text[288];
    std::snprintf(text, sizeof(text), "%s: %u masks drawn (%u refused%s), %u shells, mesh %zu vertices %zu indices (cap %zu, %zu)", summaryPrefix,
        report.drawn, report.refused, skipped, report.shells, mesh.positions.size(), mesh.indices.size(), limits.maxVertices, limits.maxIndices);
    lines.emplace_back(text);
    MaskMeshCounts counts;
    counts.masks = report.drawn;
    counts.refused = report.refused;
    counts.shells = report.shells;
    counts.coreIndices = report.coreIndices;
    counts.skipped = report.skipped;
    return counts;
}

RigMaskWatcher::RigMaskWatcher(std::unique_ptr<RigMaskReader> reader, std::optional<MaskFileStamp> startStamp, MaskMeshStore& store, MaskMeshLimits limits,
    int64_t logIntervalNs)
    : m_reader(std::move(reader))
    , m_store(store)
    , m_limits(limits)
    , m_logIntervalNs(logIntervalNs)
    , m_lastStamp(startStamp)
{
}

RigMaskWatcher::~RigMaskWatcher() { stop(); }

void RigMaskWatcher::logApplied(std::vector<std::string>& logLines) const
{
    logLines.insert(logLines.end(), m_appliedLines.begin(), m_appliedLines.end());
}

void RigMaskWatcher::poll(int64_t nowNs, std::vector<std::string>& logLines)
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    ++m_checks;
    pollLocked(nowNs, logLines);
    // The rate limit's tail: a change held back is logged once the interval has passed.
    if (m_pendingLog && (!m_loggedAny || nowNs - m_lastLogNs >= m_logIntervalNs)) {
        logApplied(logLines);
        m_loggedAny = true;
        m_lastLogNs = nowNs;
        m_pendingLog = false;
    }
}

void RigMaskWatcher::pollLocked(int64_t nowNs, std::vector<std::string>& logLines)
{
    const RigMaskSource& source = m_reader->source();
    const std::optional<MaskFileStamp> stamp = source.stat ? source.stat() : std::nullopt;
    if (!stamp.has_value()) {
        if (m_lastStamp.has_value() && !m_reportedMissing) {
            logLines.push_back("rig.json: " + source.pathForLog + " is gone; the masks in use stay until it is back");
            m_reportedMissing = true;
        }
        m_lastStamp.reset();  // re-read whatever comes back, even with the old stamp
        return;
    }
    m_reportedMissing = false;
    if (m_lastStamp.has_value() && *m_lastStamp == *stamp) {
        return;  // unchanged since the last read
    }
    config::FileRead text;
    if (source.read) {
        text = source.read(source.folder / config::kRigFileName);
    } else {
        text.status = config::FileRead::Status::Missing;
    }
    const std::optional<MaskFileStamp> after = source.stat ? source.stat() : std::nullopt;
    if (text.status == config::FileRead::Status::Missing || !after.has_value() || *after != *stamp) {
        return;  // gone again, or still being written: the next check tries again
    }
    if (text.status == config::FileRead::Status::Failed) {
        // Like a file not yet seen: the stamp is not recorded, so the next check reads it
        // again (a sharing violation or a file still locked by the editor clears by itself).
        // Logged once per distinct cause.
        const std::string error = "could not be read (" + (text.error.empty() ? std::string("no cause given") : text.error) + ")";
        if (error != m_lastError) {
            logLines.push_back("rig.json: " + source.pathForLog + " " + error + "; the masks in use stay, it is read again at the next check");
            m_lastError = error;
        }
        return;
    }
    m_lastStamp = stamp;
    if (text.status == config::FileRead::Status::Ok && blank(text.text)) {
        if (!m_reportedEmpty) {
            logLines.push_back("rig.json: " + source.pathForLog + " is empty; ignored, the masks in use stay");
            m_reportedEmpty = true;
        }
        return;
    }
    m_reportedEmpty = false;

    const RigMaskLoad load = m_reader->load(text);
    if (!load.accepted || !load.usable) {
        const std::string error = load.error.empty() ? std::string("no usable active rig") : load.error;
        if (error != m_lastError) {
            for (const std::string& line : load.logLines) {
                logLines.push_back(line);
            }
            logLines.push_back("rig.json: change not applied (" + error + "); the masks in use stay");
            m_lastError = error;
        }
        return;
    }
    m_lastError.clear();

    std::vector<std::string> lines = load.logLines;
    const MaskMeshCounts counts = buildLayerMesh(load.masks, m_limits, m_mesh, m_alphas, lines, "Rig masks now (live)");
    std::string why;
    if (!m_store.publish(m_mesh, m_alphas, counts, &why)) {
        logLines.push_back("rig.json: the new mesh could not be handed to the renderer (" + why + "); the masks in use stay");
        return;
    }
    ++m_applied;
    m_appliedLines = std::move(lines);
    if (!m_loggedAny || nowNs - m_lastLogNs >= m_logIntervalNs) {
        logApplied(logLines);
        m_loggedAny = true;
        m_lastLogNs = nowNs;
        m_pendingLog = false;
    } else {
        m_pendingLog = true;
    }
}

bool RigMaskWatcher::start(uint32_t periodMs, ClockNs clock, LogSink sink, std::string& error)
{
    stop();
    if (periodMs == 0 || !clock) {
        error = "no period or no clock";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_threadMutex);
        m_stopping = false;
    }
    try {
        m_thread = std::thread([this, periodMs, clock = std::move(clock), sink = std::move(sink)]() {
            std::vector<std::string> lines;
            std::unique_lock<std::mutex> lock(m_threadMutex);
            while (!m_stopping) {
                if (m_wake.wait_for(lock, std::chrono::milliseconds(periodMs), [this]() { return m_stopping; })) {
                    break;
                }
                lock.unlock();
                try {
                    lines.clear();
                    poll(clock(), lines);
                    for (const std::string& line : lines) {
                        if (sink) {
                            sink(line);
                        }
                    }
                } catch (...) {
                    // A failed check (out of memory, say) leaves the masks as they are; the next one tries again.
                }
                lock.lock();
            }
        });
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    return true;
}

void RigMaskWatcher::stop() noexcept
{
    try {
        {
            std::lock_guard<std::mutex> lock(m_threadMutex);
            m_stopping = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    } catch (...) {
        // join can only fail on a thread that isn't joinable or is this one; neither happens here.
    }
}

uint64_t RigMaskWatcher::appliedChanges() const
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    return m_applied;
}

uint64_t RigMaskWatcher::checks() const
{
    std::lock_guard<std::mutex> lock(m_pollMutex);
    return m_checks;
}
}  // namespace srxr
