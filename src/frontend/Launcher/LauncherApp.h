// LauncherApp: the one window of SimRacingXR_Launcher, drawn with Dear ImGui
// (Windows only; M1, IF-09, IF-10, IT-01; the same ImGui setup the ConfigEditor
// will use). Owner: frontend-dev.
//
// Sections, top to bottom: Status, Layer registration, Bench, Layer mode (the layer's
// test-mask.cfg mode key, through TestMaskFile; M3), Masks (rig.json, through
// RigMaskEditor; M4), Run log. The UI thread
// only draws and reacts to buttons; the system status comes from StatusWorker.
#pragma once

#include "BenchProcess.h"
#include "ConfigStore.h"
#include "LauncherLogic.h"
#include "RigMaskEditor.h"
#include "RigMaskPanelConfig.h"
#include "StatusWorker.h"
#include "TestMaskFile.h"
#include "TestMaskPanelConfig.h"


#include <memory>
#include <optional>
#include <string>
#include <vector>

struct ImFont;

namespace srxr::frontend {

// Build identity, from the compile definitions SRXR_LAUNCHER_VERSION, SRXR_BUILD_COMMIT
// and SRXR_BUILD_BRANCH (CMake cache variables, default "local").
struct BuildIdentity {
    std::string version;
    std::string commit;
    std::string branch;
};
BuildIdentity buildIdentity();

class LauncherApp {
public:
    LauncherApp(void* hwnd, LauncherPaths paths);

    void setHeadlineFont(ImFont* font) { headlineFont_ = font; }

    // Draws the whole window into the current ImGui frame, filling the viewport.
    void draw();

private:
    void drawStatus(const StatusSnapshot& s);
    void drawRegistration(const StatusSnapshot& s);
    void drawBench(const StatusSnapshot& s);
    void drawTestMask();  // "Layer mode (test-mask.cfg)": the mode key only since M4
    void drawRigMasks();  // "Masks (rig.json)"
    void drawRunLog(const StatusSnapshot& s);
    void startBench(const StatusSnapshot& s, LayerMode mode);
    void writeRunLog(const StatusSnapshot& s, const std::vector<std::string>& acceptedWarnings);
    void applyPaths();
    void readTestMaskFile();   // (re)reads test-mask.cfg into the sliders, dropping unwritten changes
    bool writeTestMaskFile();  // merges the sliders' values into test-mask.cfg now; false when it failed
    void readRigFile();               // (re)reads rig.json into the editor, dropping unwritten changes
    bool writeRigFile(bool overwrite);  // writes the editor's config now; overwrite: even if the file changed outside


    void* hwnd_;
    LauncherPaths paths_;
    BuildIdentity build_;
    ImFont* headlineFont_ = nullptr;

    // Editable paths (UTF-8) and bench arguments.
    std::string manifestText_;
    std::string benchExeText_;
    std::string benchArguments_;
    bool loaderDebug_ = false;
    bool benchExeFound_ = false;

    StatusWorker worker_;
    BenchProcess bench_;

    std::string registrationError_;
    std::string registrationInfo_;
    std::string benchError_;
    std::vector<std::string> benchWarnings_;
    std::string benchInfo_;

    // Run log.
    std::string varjoBaseText_;
    bool varjoBaseEdited_ = false;
    double warmupS_ = 5.0;
    std::vector<std::string> pendingRunLogWarnings_;  // non-empty: waiting for a confirm click
    struct RunLogResult {
        std::filesystem::path file;
        bool pass = false;
        std::vector<std::string> reasons;
    };
    std::optional<RunLogResult> runLog_;
    std::string runLogError_;

    // Test mask (M3): ranges and defaults from launcher.json's testMaskPanel section,
    // the sliders' state, and test-mask.cfg.
    testmask::PanelConfigLoad testMaskConfig_;
    std::filesystem::path testMaskFile_;  // <dataRoot>\SimRacingXR\config\test-mask.cfg
    testmask::PanelState testMask_;
    testmask::WriteThrottle testMaskThrottle_;
    bool testMaskFileExists_ = false;
    std::string testMaskReadError_;   // non-empty: the file doesn't parse; the sliders show the defaults
    std::vector<std::string> testMaskReadWarnings_;  // keys the launcher doesn't know, from the last read
    std::string testMaskWriteError_;
    std::string testMaskInfo_;

    // Masks (rig.json, M4): limits from rig.schema.json, ranges from launcher.json's
    // rigMaskPanel section, the config folder the layer reads (ConfigStore, no fallback),
    // the editor and what the panel last read or wrote.
    rigmask::RigLimitsResult rigLimits_;
    rigmask::RigPanelConfigLoad rigPanel_;
    rigmask::RigFileChecker rigChecker_;
    config::ConfigFolder rigFolder_;
    std::filesystem::path rigFile_;  // <LOCALAPPDATA>\SimRacingXR\config\rig.json
    std::optional<rigmask::RigMaskEditor> rigEditor_;
    rigmask::RigFileRead rigRead_;   // state, error and comments of the last read (config moved to the editor)
    rigmask::DiskState rigDisk_;     // the file as last read or written, for the changed-outside check
    testmask::WriteThrottle rigThrottle_;
    bool rigConflict_ = false;       // the file changed outside the panel: writes wait for Reload or Overwrite
    std::vector<std::string> rigNotices_;  // clamps of the last edit that had any
    std::string rigWriteError_;
    std::string rigInfo_;
};

}  // namespace srxr::frontend
