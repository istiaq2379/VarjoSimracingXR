// LauncherApp: the one window of SimRacingXR_Launcher, drawn with Dear ImGui
// (Windows only; M1, IF-09, IF-10, IT-01; the same ImGui setup the ConfigEditor
// will use). Owner: frontend-dev.
//
// Sections, top to bottom: Status, Layer registration, Bench, Run log. The UI thread
// only draws and reacts to buttons; the system status comes from StatusWorker.
#pragma once

#include "BenchProcess.h"
#include "LauncherLogic.h"
#include "StatusWorker.h"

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
    void drawRunLog(const StatusSnapshot& s);

    void startBench(const StatusSnapshot& s, LayerMode mode);
    void writeRunLog(const StatusSnapshot& s, const std::vector<std::string>& acceptedWarnings);
    void applyPaths();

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
};

}  // namespace srxr::frontend
