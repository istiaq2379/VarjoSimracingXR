// UT-30 (proposed): SystemStatus, "is the Varjo XR-4 running, is our app running" for the
// GUI (IF-09). Written from the design in src/diagnostics/SystemStatus/SystemStatus.h and
// the SystemStatus section of src/diagnostics/README.md:
//
// - manifestStringValue reads a string value from a runtime manifest, decoding the
//   escapes a Windows path needs; empty when absent.
// - varjoBaseVersionFromPrograms: DisplayVersion of the first uninstall entry whose
//   DisplayName contains "Varjo Base" (case-insensitive); empty when none.
// - gatherSystemFacts asks only the SystemProbe (a fake here): the Varjo processes
//   (case-insensitive), the active runtime and its manifest (library_path made
//   absolute), VarjoLib.dll in the runtime's library folder then the Varjo processes'
//   folders, the Varjo Base version (uninstall entry, else the file version of a
//   running Varjo process, else "unknown"), and the layer log's last session.
// - evaluateSystemStatus is pure and gives the five lines of the README's table with
//   their states and levels, in display order.
//
// No real process list, registry, VarjoLib or OpenXR session is used.

#include <gtest/gtest.h>

#include "LayerLogLines.hpp"
#include "SystemStatus.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace srxr_test;
using srxr::diagnostics::HeadsetPresence;
using srxr::diagnostics::InstalledProgram;
using srxr::diagnostics::LayerSession;
using srxr::diagnostics::StatusLevel;
using srxr::diagnostics::SystemFacts;
using srxr::diagnostics::SystemStatus;
using srxr::diagnostics::SystemStatusInput;

namespace
{
std::string lowerAscii(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// An absolute root that is absolute on this platform.
std::string root()
{
#ifdef _WIN32
    return "C:/";
#else
    return "/";
#endif
}

// One spelling per path, whatever separators or "." the code under test used.
std::string key(const std::string& path) { return fs::path(path).lexically_normal().generic_string(); }

bool samePath(const std::string& a, const std::string& b) { return key(a) == key(b); }

class FakeSystemProbe final : public srxr::diagnostics::SystemProbe
{
public:
    std::optional<std::vector<std::string>> processes = std::vector<std::string>{};
    std::map<std::string, std::string> imagePaths;  // lower-case exe name -> full path
    std::optional<std::string> activeRuntime;
    std::map<std::string, std::string> files;       // key(path) -> text
    std::map<std::string, double> fileAges;         // key(path) -> seconds
    std::vector<InstalledProgram> programs;
    std::map<std::string, std::string> versions;    // key(path) -> file version
    HeadsetPresence presence = HeadsetPresence::Available;

    std::vector<std::string> varjoLibAsked;  // paths queryVarjoIsAvailable got

    void addFile(const std::string& path, const std::string& text, double ageS = 1.0)
    {
        files[key(path)] = text;
        fileAges[key(path)] = ageS;
    }

    std::optional<std::vector<std::string>> runningProcessNames() override { return processes; }

    std::optional<std::string> processImagePath(const std::string& exeName) override
    {
        const auto it = imagePaths.find(lowerAscii(exeName));
        if (it == imagePaths.end()) return std::nullopt;
        return it->second;
    }

    std::optional<std::string> activeOpenXrRuntime() override { return activeRuntime; }

    std::optional<std::string> readTextFile(const std::string& path) override
    {
        const auto it = files.find(key(path));
        if (it == files.end()) return std::nullopt;
        return it->second;
    }

    bool fileExists(const std::string& path) override { return files.count(key(path)) != 0; }

    std::optional<double> fileAgeSeconds(const std::string& path) override
    {
        const auto it = fileAges.find(key(path));
        if (it == fileAges.end()) return std::nullopt;
        return it->second;
    }

    std::vector<InstalledProgram> installedPrograms() override { return programs; }

    std::optional<std::string> fileVersion(const std::string& path) override
    {
        const auto it = versions.find(key(path));
        if (it == versions.end()) return std::nullopt;
        return it->second;
    }

    HeadsetPresence queryVarjoIsAvailable(const std::string& varjoLibPath, std::string& detail) override
    {
        varjoLibAsked.push_back(varjoLibPath);
        detail = "fake asked " + varjoLibPath;
        return presence;
    }
};

const std::string kRuntimeDir = root() + "Program Files/Varjo/varjo-openxr";
const std::string kRuntimeManifest = kRuntimeDir + "/VarjoOpenXR.json";
const std::string kCompositorDir = root() + "Program Files/Varjo/Varjo Base";
const std::string kCompositorExe = kCompositorDir + "/VarjoCompositor.exe";
const std::string kLayerLog = root() + "Users/sim/AppData/Local/SimRacingXR/logs/SimRacingXR_Layer.log";

// A runtime manifest in the OpenXR shape, with JSON-escaped backslashes in library_path.
std::string runtimeManifest(const std::string& name, const std::string& libraryPathJson)
{
    return "{\n    \"file_format_version\": \"1.0.0\",\n    \"runtime\": {\n        \"name\": \"" + name + "\",\n        \"library_path\": \"" +
           libraryPathJson + "\"\n    }\n}\n";
}

// A machine with Varjo Base, its runtime, the headset and the bench all up.
FakeSystemProbe healthyMachine()
{
    FakeSystemProbe p;
    p.processes = std::vector<std::string>{"System", "explorer.exe", "VarjoCompositor.exe", "SimRacingXR.exe"};
    p.imagePaths["varjocompositor.exe"] = kCompositorExe;
    p.activeRuntime = kRuntimeManifest;
    p.addFile(kRuntimeManifest, runtimeManifest("Varjo OpenXR", "VarjoOpenXR.dll"));
    p.addFile(kRuntimeDir + "/VarjoLib.dll", "");
    p.programs = {{"Some Other Tool", "1.0"}, {"Varjo Base", "4.10.0.12"}};
    p.addFile(kLayerLog, healthyRun(5), 1.0);
    return p;
}

SystemStatusInput inputWithLog()
{
    SystemStatusInput in;
    in.layerLogFile = kLayerLog;
    return in;
}

LayerSession sessionOf(const std::string& log)
{
    std::istringstream in(log);
    const auto report = srxr::diagnostics::parseLayerLog(in);
    return report.lastSession() != nullptr ? *report.lastSession() : LayerSession{};
}

// Facts for a machine where everything is up and the layer is running now.
SystemFacts healthyFacts()
{
    SystemFacts f;
    f.runningProcesses = std::vector<std::string>{"VarjoCompositor.exe", "SimRacingXR.exe"};
    f.varjoProcessesRunning = {"VarjoCompositor.exe"};
    f.activeRuntimeManifest = kRuntimeManifest;
    f.activeRuntimeManifestRead = true;
    f.activeRuntimeName = "Varjo OpenXR";
    f.activeRuntimeLibraryPath = kRuntimeDir + "/VarjoOpenXR.dll";
    f.headset = HeadsetPresence::Available;
    f.varjoBaseVersion = "4.10.0.12";
    f.varjoBaseVersionSource = "uninstall entry";
    f.layerLogExists = true;
    f.layerLogAgeS = 1.0;
    std::string log = startLine(0.001) + hooksLine(0.002);
    Window w;
    w.frames = 91;
    w.spanMs = 1000.0;
    w.waitP99 = 11.111;
    w.layerP99 = 0.0456;
    w.missed = 2;
    log += windowLine(1.0, Window{}) + windowLine(2.0, w);
    f.layerSession = sessionOf(log);
    return f;
}

SystemStatus evaluate(const SystemFacts& f, const SystemStatusInput& in = {})
{
    return srxr::diagnostics::evaluateSystemStatus(f, in);
}

bool contains(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
}  // namespace

// ================================================================ manifestStringValue

TEST(SystemStatusHelpers, UT30_ManifestStringValueReadsNameAndLibraryPath)
{
    const std::string text = runtimeManifest("Varjo OpenXR", "C:\\\\Program Files\\\\Varjo\\\\varjo-openxr\\\\VarjoOpenXR.dll");
    EXPECT_EQ(srxr::diagnostics::manifestStringValue(text, "name"), "Varjo OpenXR");
    EXPECT_EQ(srxr::diagnostics::manifestStringValue(text, "library_path"), "C:\\Program Files\\Varjo\\varjo-openxr\\VarjoOpenXR.dll");
}

TEST(SystemStatusHelpers, UT30_ManifestStringValueAbsentKeyIsEmpty)
{
    EXPECT_EQ(srxr::diagnostics::manifestStringValue(runtimeManifest("Varjo OpenXR", "x.dll"), "functions"), "");
    EXPECT_EQ(srxr::diagnostics::manifestStringValue("", "name"), "");
    EXPECT_EQ(srxr::diagnostics::manifestStringValue("not json at all", "name"), "");
}

TEST(SystemStatusHelpers, UT30_ManifestStringValueAllowsAnySpacing)
{
    EXPECT_EQ(srxr::diagnostics::manifestStringValue("{\"runtime\":{\"library_path\":\"a.dll\"}}", "library_path"), "a.dll");
    EXPECT_EQ(srxr::diagnostics::manifestStringValue("{\n\t\"runtime\" : {\n\t\t\"library_path\"\t:\n \"b.dll\"\n}}", "library_path"), "b.dll");
}

TEST(SystemStatusHelpers, UT30_VarjoBaseVersionFromTheUninstallEntry)
{
    EXPECT_EQ(srxr::diagnostics::varjoBaseVersionFromPrograms({{"Steam", "2.0"}, {"Varjo Base", "4.10.0.12"}}), "4.10.0.12");
}

TEST(SystemStatusHelpers, UT30_VarjoBaseNameMatchesCaseInsensitivelyAndInsideALongerName)
{
    EXPECT_EQ(srxr::diagnostics::varjoBaseVersionFromPrograms({{"VARJO BASE", "4.9"}}), "4.9");
    EXPECT_EQ(srxr::diagnostics::varjoBaseVersionFromPrograms({{"Varjo Base 4 (x64)", "4.11.1"}}), "4.11.1");
}

TEST(SystemStatusHelpers, UT30_VarjoBaseFirstMatchingEntryWins)
{
    EXPECT_EQ(srxr::diagnostics::varjoBaseVersionFromPrograms({{"Varjo Base", "4.10"}, {"Varjo Base", "3.9"}}), "4.10");
}

TEST(SystemStatusHelpers, UT30_VarjoBaseVersionEmptyWithoutAnEntry)
{
    EXPECT_EQ(srxr::diagnostics::varjoBaseVersionFromPrograms({}), "");
    EXPECT_EQ(srxr::diagnostics::varjoBaseVersionFromPrograms({{"Varjo Lab Tools", "2.0"}, {"Base Camp", "1.0"}}), "");
}

// ================================================================ gatherSystemFacts

TEST(SystemStatusGather, UT30_HealthyMachineFacts)
{
    FakeSystemProbe probe = healthyMachine();
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, inputWithLog());
    ASSERT_TRUE(f.runningProcesses.has_value());
    EXPECT_TRUE(contains(f.varjoProcessesRunning, "VarjoCompositor.exe"));
    ASSERT_TRUE(f.activeRuntimeManifest.has_value());
    EXPECT_TRUE(samePath(*f.activeRuntimeManifest, kRuntimeManifest));
    EXPECT_TRUE(f.activeRuntimeManifestRead);
    EXPECT_EQ(f.activeRuntimeName, "Varjo OpenXR");
    EXPECT_EQ(f.headset, HeadsetPresence::Available);
    EXPECT_EQ(f.varjoBaseVersion, "4.10.0.12");
    EXPECT_TRUE(f.layerLogExists);
    ASSERT_TRUE(f.layerLogAgeS.has_value());
    EXPECT_DOUBLE_EQ(*f.layerLogAgeS, 1.0);
    ASSERT_TRUE(f.layerSession.has_value());
    EXPECT_TRUE(f.layerSession->startSeen);
    EXPECT_EQ(f.layerSession->windows.size(), 5u);
}

TEST(SystemStatusGather, UT30_VarjoProcessesMatchCaseInsensitively)
{
    FakeSystemProbe probe;
    probe.processes = std::vector<std::string>{"varjocompositor.exe", "VARJOHOME.EXE", "notvarjo.exe"};
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_EQ(f.varjoProcessesRunning.size(), 2u);
    for (const std::string& name : f.varjoProcessesRunning) {
        bool inTable = false;
        for (const auto& known : srxr::diagnostics::kVarjoProcessNames) inTable |= (lowerAscii(known.exeName) == lowerAscii(name));
        EXPECT_TRUE(inTable) << name << " is not in kVarjoProcessNames";
    }
}

TEST(SystemStatusGather, UT30_UnreadableProcessListStaysUnknown)
{
    FakeSystemProbe probe;
    probe.processes = std::nullopt;
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_FALSE(f.runningProcesses.has_value());
    EXPECT_TRUE(f.varjoProcessesRunning.empty());
}

TEST(SystemStatusGather, UT30_RelativeRuntimeLibraryPathIsMadeAbsolute)
{
    FakeSystemProbe probe = healthyMachine();
    probe.addFile(kRuntimeManifest, runtimeManifest("Varjo OpenXR", "./bin/VarjoOpenXR.dll"));
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_TRUE(fs::path(f.activeRuntimeLibraryPath).is_absolute()) << f.activeRuntimeLibraryPath;
    EXPECT_TRUE(samePath(f.activeRuntimeLibraryPath, kRuntimeDir + "/bin/VarjoOpenXR.dll")) << f.activeRuntimeLibraryPath;
}

TEST(SystemStatusGather, UT30_AbsoluteRuntimeLibraryPathIsKept)
{
    FakeSystemProbe probe = healthyMachine();
    const std::string elsewhere = root() + "Varjo/runtime/VarjoOpenXR.dll";
    probe.addFile(kRuntimeManifest, runtimeManifest("Varjo OpenXR", elsewhere));
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_TRUE(samePath(f.activeRuntimeLibraryPath, elsewhere)) << f.activeRuntimeLibraryPath;
}

TEST(SystemStatusGather, UT30_NoActiveRuntime)
{
    FakeSystemProbe probe = healthyMachine();
    probe.activeRuntime = std::nullopt;
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_FALSE(f.activeRuntimeManifest.has_value());
    EXPECT_FALSE(f.activeRuntimeManifestRead);
    EXPECT_TRUE(f.activeRuntimeName.empty());
}

TEST(SystemStatusGather, UT30_UnreadableRuntimeManifest)
{
    FakeSystemProbe probe = healthyMachine();
    probe.activeRuntime = root() + "Missing/runtime.json";
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    ASSERT_TRUE(f.activeRuntimeManifest.has_value());
    EXPECT_FALSE(f.activeRuntimeManifestRead);
}

TEST(SystemStatusGather, UT30_VarjoLibInTheRuntimeFolderIsAsked)
{
    FakeSystemProbe probe = healthyMachine();
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    ASSERT_EQ(probe.varjoLibAsked.size(), 1u);
    EXPECT_TRUE(samePath(probe.varjoLibAsked[0], kRuntimeDir + "/VarjoLib.dll")) << probe.varjoLibAsked[0];
    EXPECT_EQ(f.headset, HeadsetPresence::Available);
    EXPECT_FALSE(f.headsetDetail.empty());
}

TEST(SystemStatusGather, UT30_VarjoLibInAVarjoProcessFolderIsAsked)
{
    FakeSystemProbe probe = healthyMachine();
    probe.files.erase(key(kRuntimeDir + "/VarjoLib.dll"));
    probe.addFile(kCompositorDir + "/VarjoLib.dll", "");
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    ASSERT_EQ(probe.varjoLibAsked.size(), 1u);
    EXPECT_TRUE(samePath(probe.varjoLibAsked[0], kCompositorDir + "/VarjoLib.dll")) << probe.varjoLibAsked[0];
    EXPECT_EQ(f.headset, HeadsetPresence::Available);
}

TEST(SystemStatusGather, UT30_RuntimeFolderIsSearchedBeforeProcessFolders)
{
    FakeSystemProbe probe = healthyMachine();
    probe.addFile(kCompositorDir + "/VarjoLib.dll", "");  // in both folders
    srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    ASSERT_FALSE(probe.varjoLibAsked.empty());
    EXPECT_TRUE(samePath(probe.varjoLibAsked[0], kRuntimeDir + "/VarjoLib.dll")) << probe.varjoLibAsked[0];
}

TEST(SystemStatusGather, UT30_SearchFoldersRuntimeThenVarjoProcesses)
{
    FakeSystemProbe probe = healthyMachine();
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    const std::vector<std::string> folders = srxr::diagnostics::varjoLibSearchFolders(f, probe);
    ASSERT_GE(folders.size(), 2u);
    EXPECT_TRUE(samePath(folders[0], kRuntimeDir)) << folders[0];
    bool compositorFolder = false;
    for (size_t i = 1; i < folders.size(); ++i) compositorFolder |= samePath(folders[i], kCompositorDir);
    EXPECT_TRUE(compositorFolder);
}

TEST(SystemStatusGather, UT30_NoVarjoLibLeavesTheHeadsetUnknown)
{
    FakeSystemProbe probe = healthyMachine();
    probe.files.erase(key(kRuntimeDir + "/VarjoLib.dll"));
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_EQ(f.headset, HeadsetPresence::Unknown);
    EXPECT_TRUE(probe.varjoLibAsked.empty());
    EXPECT_FALSE(f.headsetDetail.empty()) << "no reason given for an unknown headset";
}

TEST(SystemStatusGather, UT30_HeadsetNotAvailableIsPassedOn)
{
    FakeSystemProbe probe = healthyMachine();
    probe.presence = HeadsetPresence::NotAvailable;
    EXPECT_EQ(srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{}).headset, HeadsetPresence::NotAvailable);
}

TEST(SystemStatusGather, UT30_VarjoBaseVersionFromUninstallEntryFirst)
{
    FakeSystemProbe probe = healthyMachine();
    probe.versions[key(kCompositorExe)] = "9.9.9.9";
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_EQ(f.varjoBaseVersion, "4.10.0.12");
    EXPECT_EQ(f.varjoBaseVersionSource, "uninstall entry");
}

TEST(SystemStatusGather, UT30_VarjoBaseVersionFromARunningProcessFileVersion)
{
    FakeSystemProbe probe = healthyMachine();
    probe.programs.clear();
    probe.versions[key(kCompositorExe)] = "4.10.0.12";
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_EQ(f.varjoBaseVersion, "4.10.0.12");
    EXPECT_EQ(f.varjoBaseVersionSource.rfind("file version of ", 0), 0u) << f.varjoBaseVersionSource;
}

TEST(SystemStatusGather, UT30_VarjoBaseVersionUnknownWithoutEither)
{
    FakeSystemProbe probe = healthyMachine();
    probe.programs.clear();
    EXPECT_EQ(srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{}).varjoBaseVersion, "unknown");
}

TEST(SystemStatusGather, UT30_LayerLogLastSessionIsTaken)
{
    FakeSystemProbe probe = healthyMachine();
    probe.addFile(kLayerLog, startLine(0.0, "XR_APILAYER_SIMRACINGXR_framehook", "First") + windowLine(1.0, Window{}) +
                                 startLine(0.0, "XR_APILAYER_SIMRACINGXR_framehook", "Second"),
        0.5);
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, inputWithLog());
    ASSERT_TRUE(f.layerSession.has_value());
    EXPECT_EQ(f.layerSession->applicationName, "Second");
    EXPECT_TRUE(f.layerSession->windows.empty());
}

TEST(SystemStatusGather, UT30_NoLayerLogPathMeansNoLog)
{
    FakeSystemProbe probe = healthyMachine();
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, SystemStatusInput{});
    EXPECT_FALSE(f.layerLogExists);
    EXPECT_FALSE(f.layerSession.has_value());
}

TEST(SystemStatusGather, UT30_MissingLayerLogFile)
{
    FakeSystemProbe probe = healthyMachine();
    probe.files.erase(key(kLayerLog));
    probe.fileAges.erase(key(kLayerLog));
    const SystemFacts f = srxr::diagnostics::gatherSystemFacts(probe, inputWithLog());
    EXPECT_FALSE(f.layerLogExists);
    EXPECT_FALSE(f.layerSession.has_value());
}

TEST(SystemStatusGather, UT30_ProbeThatKnowsNothingDoesNotThrow)
{
    FakeSystemProbe probe;
    probe.processes = std::nullopt;
    probe.presence = HeadsetPresence::Unknown;
    SystemFacts f;
    EXPECT_NO_THROW(f = srxr::diagnostics::gatherSystemFacts(probe, inputWithLog()));
    EXPECT_FALSE(f.runningProcesses.has_value());
    EXPECT_EQ(f.headset, HeadsetPresence::Unknown);
    EXPECT_EQ(f.varjoBaseVersion, "unknown");
    EXPECT_FALSE(f.layerLogExists);
    SystemStatus s;
    EXPECT_NO_THROW(s = srxr::diagnostics::querySystemStatus(probe, inputWithLog()));
    EXPECT_EQ(s.lines().size(), 5u);
}

// ================================================================ evaluateSystemStatus

TEST(SystemStatusEvaluate, UT30_FiveLinesInDisplayOrder)
{
    const std::vector<srxr::diagnostics::StatusLine> lines = evaluate(healthyFacts()).lines();
    ASSERT_EQ(lines.size(), 5u);
    EXPECT_EQ(lines[0].name, "Varjo Base");
    EXPECT_EQ(lines[1].name, "OpenXR runtime");
    EXPECT_EQ(lines[2].name, "Headset");
    EXPECT_EQ(lines[3].name, "Bench app");
    EXPECT_EQ(lines[4].name, "SimRacingXR layer");
    for (const auto& line : lines) EXPECT_FALSE(line.sentence.empty()) << line.name;
}

TEST(SystemStatusEvaluate, UT30_HealthyMachineIsAllGreen)
{
    const SystemStatus s = evaluate(healthyFacts());
    EXPECT_EQ(s.varjoBase.state, "Running");
    EXPECT_EQ(s.openxrRuntime.state, "Varjo");
    EXPECT_EQ(s.headset.state, "Connected");
    EXPECT_EQ(s.benchApp.state, "Running");
    EXPECT_EQ(s.layer.state, "Active");
    for (const auto& line : s.lines()) EXPECT_EQ(line.level, StatusLevel::Green) << line.name << " " << line.state;
}

TEST(SystemStatusEvaluate, UT30_VarjoBaseRunningSentenceGivesTheVersion)
{
    const SystemStatus s = evaluate(healthyFacts());
    EXPECT_EQ(s.varjoBaseVersion, "4.10.0.12");
    EXPECT_NE(s.varjoBase.sentence.find("4.10.0.12"), std::string::npos) << s.varjoBase.sentence;
}

TEST(SystemStatusEvaluate, UT30_VarjoBaseNotRunningIsRed)
{
    SystemFacts f = healthyFacts();
    f.varjoProcessesRunning.clear();
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.varjoBase.state, "NotRunning");
    EXPECT_EQ(s.varjoBase.level, StatusLevel::Red);
}

TEST(SystemStatusEvaluate, UT30_UnreadableProcessListIsAmberForVarjoBaseAndBench)
{
    SystemFacts f = healthyFacts();
    f.runningProcesses = std::nullopt;
    f.varjoProcessesRunning.clear();
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.varjoBase.state, "Unknown");
    EXPECT_EQ(s.varjoBase.level, StatusLevel::Amber);
    EXPECT_EQ(s.benchApp.state, "Unknown");
    EXPECT_EQ(s.benchApp.level, StatusLevel::Amber);
}

TEST(SystemStatusEvaluate, UT30_RuntimeIsVarjoByPathOrByName)
{
    SystemFacts byPath = healthyFacts();
    byPath.activeRuntimeName = "";
    byPath.activeRuntimeManifestRead = false;
    byPath.activeRuntimeManifest = root() + "Program Files/VARJO/runtime.json";
    EXPECT_EQ(evaluate(byPath).openxrRuntime.state, "Varjo");
    EXPECT_EQ(evaluate(byPath).openxrRuntime.level, StatusLevel::Green);

    SystemFacts byName = healthyFacts();
    byName.activeRuntimeManifest = root() + "Runtimes/xr/runtime.json";
    byName.activeRuntimeName = "VARJO OpenXR Runtime";
    EXPECT_EQ(evaluate(byName).openxrRuntime.state, "Varjo");
}

TEST(SystemStatusEvaluate, UT30_AnotherRuntimeIsAmber)
{
    SystemFacts f = healthyFacts();
    f.activeRuntimeManifest = root() + "Program Files/Steam/steamxr_win64.json";
    f.activeRuntimeName = "SteamVR";
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.openxrRuntime.state, "Other");
    EXPECT_EQ(s.openxrRuntime.level, StatusLevel::Amber);
}

TEST(SystemStatusEvaluate, UT30_NoRuntimeIsRed)
{
    SystemFacts f = healthyFacts();
    f.activeRuntimeManifest = std::nullopt;
    f.activeRuntimeManifestRead = false;
    f.activeRuntimeName.clear();
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.openxrRuntime.state, "NotSet");
    EXPECT_EQ(s.openxrRuntime.level, StatusLevel::Red);
}

TEST(SystemStatusEvaluate, UT30_HeadsetStates)
{
    SystemFacts f = healthyFacts();
    f.headset = HeadsetPresence::Unknown;
    EXPECT_EQ(evaluate(f).headset.state, "Unknown");
    EXPECT_EQ(evaluate(f).headset.level, StatusLevel::Amber);
    f.headset = HeadsetPresence::NotAvailable;
    EXPECT_EQ(evaluate(f).headset.state, "NotFound");
    EXPECT_EQ(evaluate(f).headset.level, StatusLevel::Red);
}

TEST(SystemStatusEvaluate, UT30_BenchNotRunningIsRed)
{
    SystemFacts f = healthyFacts();
    f.runningProcesses = std::vector<std::string>{"VarjoCompositor.exe"};
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.benchApp.state, "NotRunning");
    EXPECT_EQ(s.benchApp.level, StatusLevel::Red);
}

TEST(SystemStatusEvaluate, UT30_BenchExeNameIsAnInput)
{
    SystemFacts f = healthyFacts();
    f.runningProcesses = std::vector<std::string>{"VarjoCompositor.exe", "OtherBench.exe"};
    SystemStatusInput in;
    in.benchExeName = "OtherBench.exe";
    EXPECT_EQ(evaluate(f, in).benchApp.state, "Running");
    EXPECT_EQ(evaluate(f).benchApp.state, "NotRunning");
}

TEST(SystemStatusEvaluate, UT30_ActiveLayerGivesTheLatestWindow)
{
    const SystemStatus s = evaluate(healthyFacts());
    ASSERT_EQ(s.layer.state, "Active");
    ASSERT_TRUE(s.layerActivity.has_value());
    EXPECT_DOUBLE_EQ(s.layerActivity->windowTimeS, 2.0);
    EXPECT_NEAR(s.layerActivity->fps, 90.0, 1e-9);  // (91 - 1) frames over 1000 ms
    EXPECT_NEAR(s.layerActivity->waitP99Ms, 11.111, 1e-9);
    EXPECT_NEAR(s.layerActivity->layerP99Ms, 0.0456, 1e-9);
    EXPECT_EQ(s.layerActivity->missedFrames, 2u);
    EXPECT_NE(s.layer.sentence.find("90"), std::string::npos) << "sentence has no fps: " << s.layer.sentence;
}

TEST(SystemStatusEvaluate, UT30_StaleLogIsIdle)
{
    SystemFacts f = healthyFacts();
    f.layerLogAgeS = 30.0;
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.layer.state, "Idle");
    EXPECT_EQ(s.layer.level, StatusLevel::Amber);
}

TEST(SystemStatusEvaluate, UT30_UnknownLogAgeIsNotActive)
{
    SystemFacts f = healthyFacts();
    f.layerLogAgeS = std::nullopt;
    EXPECT_EQ(evaluate(f).layer.state, "Idle");
}

TEST(SystemStatusEvaluate, UT30_ActiveWindowIsAnInput)
{
    SystemFacts f = healthyFacts();
    f.layerLogAgeS = 5.0;
    SystemStatusInput in;
    EXPECT_EQ(evaluate(f, in).layer.state, "Idle");
    in.activeWindowS = 10.0;
    EXPECT_EQ(evaluate(f, in).layer.state, "Active");
}

TEST(SystemStatusEvaluate, UT30_DestroyedInstanceIsIdle)
{
    SystemFacts f = healthyFacts();
    f.layerSession = sessionOf(healthyRun(3));  // ends with "OpenXR instance destroyed (ok)"
    f.layerLogAgeS = 0.5;
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.layer.state, "Idle");
    EXPECT_EQ(s.layer.level, StatusLevel::Amber);
}

TEST(SystemStatusEvaluate, UT30_LogWithoutWindowsIsIdleWithNoActivity)
{
    SystemFacts f = healthyFacts();
    f.layerSession = sessionOf(startLine(0.0) + hooksLine(0.0));
    f.layerLogAgeS = 0.5;
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.layer.state, "Idle");
    EXPECT_FALSE(s.layerActivity.has_value());
}

TEST(SystemStatusEvaluate, UT30_NoLogIsNotSeen)
{
    SystemFacts f = healthyFacts();
    f.layerLogExists = false;
    f.layerLogAgeS = std::nullopt;
    f.layerSession = std::nullopt;
    const SystemStatus s = evaluate(f);
    EXPECT_EQ(s.layer.state, "NotSeen");
    EXPECT_EQ(s.layer.level, StatusLevel::Red);
}

TEST(SystemStatusEvaluate, UT30_LogWithoutStartLineIsNotSeen)
{
    SystemFacts f = healthyFacts();
    f.layerSession = sessionOf(windowLine(1.0, Window{}));  // a session with startSeen == false
    EXPECT_EQ(evaluate(f).layer.state, "NotSeen");
    f.layerSession = std::nullopt;  // an empty log
    EXPECT_EQ(evaluate(f).layer.state, "NotSeen");
    EXPECT_EQ(evaluate(f).layer.level, StatusLevel::Red);
}

TEST(SystemStatusQuery, UT30_QueryIsGatherThenEvaluate)
{
    FakeSystemProbe probe = healthyMachine();
    // healthyRun ends with a destroyed instance, so give the layer a live log.
    std::string log = startLine(0.0) + hooksLine(0.0);
    Window w;
    w.frames = 91;
    w.spanMs = 1000.0;
    log += windowLine(1.0, w);
    probe.addFile(kLayerLog, log, 0.5);
    const SystemStatus s = srxr::diagnostics::querySystemStatus(probe, inputWithLog());
    EXPECT_EQ(s.varjoBase.state, "Running");
    EXPECT_EQ(s.openxrRuntime.state, "Varjo");
    EXPECT_EQ(s.headset.state, "Connected");
    EXPECT_EQ(s.benchApp.state, "Running");
    EXPECT_EQ(s.layer.state, "Active");
    EXPECT_EQ(s.varjoBaseVersion, "4.10.0.12");
}
