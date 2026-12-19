#include "RunHealth.h"

#include <fstream>
#include <locale>
#include <regex>
#include <sstream>

// Parses the text written by src/varjo/FrameHook/LayerLog.cpp and FrameHookLayer.cpp.
// The patterns below mirror those format strings; when the layer changes a line,
// change the pattern here too (IF-09).

namespace srxr::diagnostics
{
namespace
{
// "[%10.3f] <text>": seconds since the log started, right-aligned in 10 characters.
const std::regex kStamped(R"re(^\[\s*([0-9]+(?:\.[0-9]+)?)\] (.*)$)re");

// startLog(): "SimRacingXR layer %s in \"%.*s\" (engine \"%.*s\"), OpenXR %u.%u requested"
const std::regex kStart(R"re(^SimRacingXR layer (\S+) in "(.*)" \(engine "(.*)"\), OpenXR ([0-9]+)\.([0-9]+) requested$)re");

// startLog(): "Hooks: xrWaitFrame %s, xrEndFrame %s, xrDestroyInstance %s; every other call passes straight through"
// with each %s "on" or "off (not found downstream)".
const std::regex kHooks(R"re(^Hooks: xrWaitFrame ([^,]+), xrEndFrame ([^,]+), xrDestroyInstance ([^;]+);.*$)re");

// recordEndFrame(), once a window.
#define SRXR_NUM "([^\\s,|]+)"
const std::regex kWindow("^frames " SRXR_NUM " in " SRXR_NUM " ms \\| wait ms mean " SRXR_NUM " p99 " SRXR_NUM " max " SRXR_NUM
                         " \\| end ms mean " SRXR_NUM " p99 " SRXR_NUM " max " SRXR_NUM " \\| layer ms per frame mean " SRXR_NUM " p99 " SRXR_NUM
                         " max " SRXR_NUM " \\| missed " SRXR_NUM " \\| dropped " SRXR_NUM ", lock misses " SRXR_NUM ", log lines " SRXR_NUM
                         ", exceptions " SRXR_NUM "$");
#undef SRXR_NUM

// noteCaughtException(): "Caught an exception in %s; the downstream result stands, ..."
const std::regex kException(R"re(^Caught an exception in (\S+); .*$)re");

// createApiLayerInstance(), second live instance.
const std::regex kOtherInstance(R"re(^Another OpenXR instance was created; .*$)re");

// teardown(): "OpenXR instance destroyed (%s); layer idle", %s "ok" or an error text.
const std::regex kDestroyed(R"re(^OpenXR instance destroyed \((.*)\); layer idle$)re");

// Locale-independent: the layer writes with the C locale's '.'.
template <typename T>
bool parseNumber(const std::string& text, T& out)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    T value{};
    in >> value;
    if (in.fail() || !in.eof()) {
        return false;
    }
    out = value;
    return true;
}

bool parseUnsigned32(const std::string& text, uint32_t& out)
{
    if (text.empty() || text[0] == '-') {
        return false;
    }
    unsigned long long value = 0;
    if (!parseNumber(text, value) || value > 0xFFFFFFFFull) {
        return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

bool parseUnsigned64(const std::string& text, uint64_t& out)
{
    if (text.empty() || text[0] == '-') {
        return false;
    }
    unsigned long long value = 0;
    if (!parseNumber(text, value)) {
        return false;
    }
    out = static_cast<uint64_t>(value);
    return true;
}

bool parseWindow(const std::smatch& m, double timeS, LayerWindow& w)
{
    w.timeS = timeS;
    return parseUnsigned32(m[1].str(), w.frames) && parseNumber(m[2].str(), w.displaySpanMs) && parseNumber(m[3].str(), w.waitFrame.meanMs) &&
           parseNumber(m[4].str(), w.waitFrame.p99Ms) && parseNumber(m[5].str(), w.waitFrame.maxMs) && parseNumber(m[6].str(), w.endFrame.meanMs) &&
           parseNumber(m[7].str(), w.endFrame.p99Ms) && parseNumber(m[8].str(), w.endFrame.maxMs) &&
           parseNumber(m[9].str(), w.layerPerFrame.meanMs) && parseNumber(m[10].str(), w.layerPerFrame.p99Ms) &&
           parseNumber(m[11].str(), w.layerPerFrame.maxMs) && parseUnsigned32(m[12].str(), w.missedFrames) &&
           parseUnsigned32(m[13].str(), w.droppedSamples) && parseUnsigned64(m[14].str(), w.lockMissesTotal) &&
           parseUnsigned64(m[15].str(), w.logLinesDroppedTotal) && parseUnsigned64(m[16].str(), w.exceptionsTotal);
}

bool hookOn(const std::string& value) { return value == "on"; }

LayerSession& currentSession(LayerLogReport& report)
{
    if (report.sessions.empty()) {
        report.sessions.emplace_back();  // lines before any start line
    }
    return report.sessions.back();
}

void countUnparsed(LayerLogReport& report)
{
    currentSession(report).unparsedLines++;
    report.unparsedLines++;
}

void parseLine(std::string line, LayerLogReport& report)
{
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    // A UTF-8 byte order mark, if an editor added one.
    if (line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) {
        line.erase(0, 3);
    }
    if (line.find_first_not_of(" \t") == std::string::npos) {
        return;
    }
    report.totalLines++;

    std::smatch stamped;
    double timeS = 0.0;
    if (!std::regex_match(line, stamped, kStamped) || !parseNumber(stamped[1].str(), timeS)) {
        countUnparsed(report);
        return;
    }
    const std::string text = stamped[2].str();
    std::smatch m;

    if (std::regex_match(text, m, kStart)) {
        LayerSession session;
        session.startSeen = true;
        session.startTimeS = timeS;
        session.lastTimeS = timeS;
        session.layerName = m[1].str();
        session.applicationName = m[2].str();
        session.engineName = m[3].str();
        if (!parseUnsigned32(m[4].str(), session.openxrMajor) || !parseUnsigned32(m[5].str(), session.openxrMinor)) {
            session.openxrMajor = 0;
            session.openxrMinor = 0;
        }
        report.sessions.push_back(std::move(session));
        return;
    }

    LayerSession& session = currentSession(report);
    session.lastTimeS = timeS;

    if (std::regex_match(text, m, kWindow)) {
        LayerWindow window;
        if (parseWindow(m, timeS, window)) {
            session.windows.push_back(window);
        } else {
            countUnparsed(report);
        }
    } else if (std::regex_match(text, m, kHooks)) {
        session.hooksLineSeen = true;
        session.waitFrameHooked = hookOn(m[1].str());
        session.endFrameHooked = hookOn(m[2].str());
        session.destroyInstanceHooked = hookOn(m[3].str());
    } else if (std::regex_match(text, m, kException)) {
        session.exceptionLines.push_back(LayerExceptionLine{timeS, m[1].str()});
    } else if (std::regex_match(text, m, kOtherInstance)) {
        session.otherInstances++;
    } else if (std::regex_match(text, m, kDestroyed)) {
        session.instanceDestroyedSeen = true;
        session.instanceDestroyedOk = m[1].str() == "ok";
        session.instanceDestroyedTimeS = timeS;
    } else {
        countUnparsed(report);
    }
}
}  // namespace

LayerLogReport parseLayerLog(std::istream& in)
{
    LayerLogReport report;
    report.fileRead = true;
    std::string line;
    while (std::getline(in, line)) {
        try {
            parseLine(line, report);
        } catch (const std::exception&) {
            // std::regex can throw on pathological input (complexity, stack); the line
            // is dropped and counted, the rest of the log still counts.
            countUnparsed(report);
        }
    }
    return report;
}

LayerLogReport parseLayerLogFile(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        return LayerLogReport{};
    }
    return parseLayerLog(in);
}
}  // namespace srxr::diagnostics
