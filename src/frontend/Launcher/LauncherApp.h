// LauncherApp: the one window of SimRacingXR_Launcher, drawn with Dear ImGui
// (Windows only; M1, IF-09, IF-10, IT-01; the same ImGui setup the ConfigEditor
// will use). Owner: frontend-dev.
//
// Sections, top to bottom: Status, Layer registration, Bench, Recenter, Masks in games,
// Run log. The UI thread only draws and reacts to buttons and hotkeys; the system status
// comes from StatusWorker.
#pragma once

#include "BenchProcess.h"
#include "LauncherLogic.h"
#include "MaskHotkeys.h"
#include "MaskSwitchStore.h"
#include "RecenterHotkey.h"
#include "StatusWorker.h"

#include <array>
#include <cstdint>
#include <filesystem>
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
    ~LauncherApp();
    LauncherApp(const LauncherApp&) = delete;
    LauncherApp& operator=(const LauncherApp&) = delete;

    void setHeadlineFont(ImFont* font) { headlineFont_ = font; }

    // Draws the whole window into the current ImGui frame, filling the viewport.
    void draw();

    // A WM_HOTKEY with this id, straight from the window procedure: nothing is drawn while
    // the window is minimised, hidden or dragged, so what it calls uses no ImGui. False
    // when the id isn't one of the launcher's.
    bool onHotkey(int id);

    // The recenter action: asks the layer to recenter by replacing recenter.request, and
    // sends the bench's own recentre key when a bench this launcher started runs. Each
    // is tried whatever the other does; the time and each error are recorded. It doesn't
    // know what triggered it (the hotkey, the button). UI thread only.
    void requestRecenter();

    // The mask action: switches one group on or off in mask-switches.cfg, which the game
    // layer reads, and sends the bench its own key for that mask when a bench this
    // launcher started runs. When the file can't be written, the state shown stays as it
    // was. It doesn't know what triggered it (a hotkey, a checkbox). UI thread only.
    void toggleMaskGroup(maskswitch::MaskGroup group);

    // Gives every hotkey back to Windows, while the window still exists. Safe to call twice.
    void releaseHotkeys();

private:
    // WM_HOTKEY ids: per window, so any fixed values that differ do.
    static constexpr int kRecenterHotkeyId = 1;
    static constexpr int kFirstMaskHotkeyId = 2;  // 2, 3, 4: cabin, wheel, button box
    static constexpr int maskHotkeyId(maskswitch::MaskGroup group) { return kFirstMaskHotkeyId + static_cast<int>(group); }

    void drawStatus(const StatusSnapshot& s);
    void drawRegistration(const StatusSnapshot& s);
    void drawBench(const StatusSnapshot& s);
    void drawRecenter();
    void drawMasks();
    void drawRunLog(const StatusSnapshot& s);

    void startBench(const StatusSnapshot& s, LayerMode mode);
    void writeRunLog(const StatusSnapshot& s, const std::vector<std::string>& acceptedWarnings);
    void applyPaths();
    void registerMaskHotkeys(const std::filesystem::path& dataRoot);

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

    // The recenter action (requestRecenter).
    std::filesystem::path recenterFile_;  // <dataRoot>\SimRacingXR\config\recenter.request
    std::uint64_t recenterCounter_ = 0;   // requests tried since the launcher started
    std::string recenterInfo_;            // the last request that was sent: when and where to
    std::string recenterWriteError_;      // the last request didn't reach the request file
    std::string recenterBenchError_;      // the last request didn't reach the bench

    // Its hotkey, from launcher.json's recenter section.
    recenter::ConfigLoad recenterConfig_;
    bool recenterHotkeyActive_ = false;
    std::string recenterHotkeyError_;  // why there is no hotkey

    // The mask action (toggleMaskGroup). The store holds the state in the file.
    maskswitch::MaskSwitchStore maskStore_;
    double maskRefreshS_ = 0.0;   // ImGui time of the next look at the file, while the section is drawn
    std::string maskInfo_;        // what the last switch did, and when
    std::string maskWriteError_;  // the last switch didn't reach the file
    std::string maskBenchError_;  // the last switch didn't reach the bench

    // Its hotkeys, from launcher.json's maskHotkeys section, in the order of kMaskGroups.
    maskswitch::HotkeysLoad maskHotkeys_;
    std::array<bool, maskswitch::kMaskGroups.size()> maskHotkeyActive_{};
};

}  // namespace srxr::frontend
