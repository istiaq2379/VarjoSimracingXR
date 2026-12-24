// LauncherApp: the one window of SimRacingXR_Launcher (Windows only).
#include "LauncherApp.h"

#include "WinUtil.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <sstream>
#include <system_error>

#ifndef SRXR_LAUNCHER_VERSION
#define SRXR_LAUNCHER_VERSION "0.0.0"
#endif
#ifndef SRXR_BUILD_COMMIT
#define SRXR_BUILD_COMMIT "local"
#endif
#ifndef SRXR_BUILD_BRANCH
#define SRXR_BUILD_BRANCH "local"
#endif

namespace srxr::frontend {

namespace {

namespace dg = srxr::diagnostics;

const ImVec4 kGreen(0.25f, 0.78f, 0.35f, 1.0f);
const ImVec4 kAmber(0.96f, 0.70f, 0.12f, 1.0f);
const ImVec4 kRed(0.92f, 0.28f, 0.24f, 1.0f);
const ImVec4 kGrey(0.62f, 0.62f, 0.62f, 1.0f);

ImVec4 levelColor(dg::StatusLevel level)
{
    switch (level) {
    case dg::StatusLevel::Green:
        return kGreen;
    case dg::StatusLevel::Amber:
        return kAmber;
    case dg::StatusLevel::Red:
        return kRed;
    }
    return kAmber;
}

// A filled dot the height of a text line, then the cursor stays on the same line.
void dot(const ImVec4& color, float scale = 1.0f)
{
    const float h = ImGui::GetTextLineHeight();
    const float r = h * 0.32f * scale;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r + 1.0f, p.y + h * 0.5f), r, ImGui::GetColorU32(color));
    ImGui::Dummy(ImVec2(2.0f * r + 4.0f, h));
    ImGui::SameLine();
}

void wrappedColored(const ImVec4& color, const std::string& text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void wrapped(const std::string& text)
{
    ImGui::TextWrapped("%s", text.c_str());
}

// A read-only box with the last lines of a log, kept scrolled to the end.
void logBox(const char* id, const std::string& text, bool exists, const std::filesystem::path& file)
{
    ImGui::TextUnformatted(id);
    ImGui::SameLine();
    ImGui::TextColored(kGrey, "%s", pathToUtf8(file).c_str());
    const float height = ImGui::GetTextLineHeightWithSpacing() * 10.0f;
    if (ImGui::BeginChild(id, ImVec2(0.0f, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        if (!exists) {
            ImGui::TextColored(kGrey, "(no file yet)");
        } else if (text.empty()) {
            ImGui::TextColored(kGrey, "(empty)");
        } else {
            ImGui::TextUnformatted(text.c_str(), text.c_str() + text.size());
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f) {
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::EndChild();
}

bool writeFile(const std::filesystem::path& file, const std::string& text)
{
    std::ofstream out(file, std::ios::out | std::ios::trunc | std::ios::binary);
    out << text;
    out.close();
    return static_cast<bool>(out);
}

}  // namespace

BuildIdentity buildIdentity()
{
    return {SRXR_LAUNCHER_VERSION, SRXR_BUILD_COMMIT, SRXR_BUILD_BRANCH};
}

LauncherApp::LauncherApp(void* hwnd, LauncherPaths paths)
    : hwnd_(hwnd),
      paths_(paths),
      build_(buildIdentity()),
      manifestText_(pathToUtf8(paths.layerManifest)),
      benchExeText_(pathToUtf8(paths.benchExe)),
      worker_(StatusInputs{paths.layerManifest, paths.benchConsoleLog, paths.layerLog})
{
    applyPaths();

    const std::filesystem::path root = win::dataRoot();
    testMaskConfig_ = testmask::loadPanelConfig(root, paths_.launcherDir, testmask::isFileStd, testmask::readTextFileStd);
    testMaskFile_ = testmask::testMaskFilePath(root);
    if (testMaskConfig_.ok) {
        testMaskThrottle_.setInterval(testMaskConfig_.config.writeIntervalMs);
        readTestMaskFile();
    }

    // Masks (rig.json): the folder the layer reads (no temp fallback, unlike test-mask.cfg).
    rigLimits_ = rigmask::embeddedRigLimits();
    if (rigLimits_.ok) {
        rigPanel_ = rigmask::loadRigPanelConfig(root, paths_.launcherDir, testmask::isFileStd, testmask::readTextFileStd,
                                                rigLimits_.limits);
    }
    rigFolder_ = config::resolveConfigFolderFromSystem();
    if (rigLimits_.ok && rigPanel_.ok && rigFolder_.ok && rigChecker_.ok()) {
        rigFile_ = config::configFile(rigFolder_, config::kRigFileName);
        rigEditor_.emplace(rigLimits_.limits);
        rigThrottle_.setInterval(rigPanel_.config.writeIntervalMs);
        readRigFile();
    }
}

void LauncherApp::applyPaths()
{
    paths_.layerManifest = utf8ToPath(manifestText_);
    paths_.benchExe = utf8ToPath(benchExeText_);
    std::error_code ec;
    benchExeFound_ = std::filesystem::is_regular_file(paths_.benchExe, ec);
    worker_.setInputs(StatusInputs{paths_.layerManifest, paths_.benchConsoleLog, paths_.layerLog});
}

void LauncherApp::draw()
{
    bench_.poll();
    const std::shared_ptr<const StatusSnapshot> snapshot = worker_.snapshot();
    const StatusSnapshot& s = *snapshot;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("SimRacingXR Launcher", nullptr, flags);

    drawStatus(s);
    drawRegistration(s);
    drawBench(s);
    drawTestMask();
    drawRigMasks();
    drawRunLog(s);

    ImGui::Separator();
    ImGui::TextColored(kGrey, "SimRacingXR Launcher %s | commit %s | branch %s | %s", build_.version.c_str(),
                       build_.commit.c_str(), build_.branch.c_str(), pathToUtf8(paths_.launcherDir).c_str());
    ImGui::End();
}

// ---- 1. Status ----------------------------------------------------------------

void LauncherApp::drawStatus(const StatusSnapshot& s)
{
    if (!ImGui::CollapsingHeader("Status", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (!s.valid) {
        ImGui::TextColored(kGrey, "Checking the system...");
        return;
    }
    const Headline varjo = varjoHeadline(s.status);
    const Headline app = applicationHeadline(s.status);
    for (const Headline* h : {&varjo, &app}) {
        if (headlineFont_) {
            ImGui::PushFont(headlineFont_);
        }
        dot(levelColor(h->level));
        ImGui::TextColored(levelColor(h->level), "%s", h->text.c_str());
        if (headlineFont_) {
            ImGui::PopFont();
        }
        ImGui::Indent();
        ImGui::PushStyleColor(ImGuiCol_Text, kGrey);
        wrapped(h->detail);
        ImGui::PopStyleColor();
        ImGui::Unindent();
    }
    ImGui::Spacing();

    for (const dg::StatusLine& line : s.status.lines()) {
        dot(levelColor(line.level));
        ImGui::Text("%s: %s.", line.name.c_str(), line.state.c_str());
        ImGui::SameLine();
        wrapped(line.sentence);
    }
    ImGui::Text("Varjo Base version: %s (%s)", s.status.varjoBaseVersion.c_str(),
                s.varjoBaseVersionSource.empty() ? "no source found" : s.varjoBaseVersionSource.c_str());
    if (s.status.layerActivity && s.status.layer.state == "Active") {
        const dg::LayerActivity& a = *s.status.layerActivity;
        ImGui::Text("Layer timing: %.1f fps, wait p99 %.2f ms, layer p99 %.3f ms, missed %u", a.fps, a.waitP99Ms, a.layerP99Ms,
                    a.missedFrames);
    }
    ImGui::TextColored(kGrey, "Checked every second without opening an OpenXR session (last check took %.0f ms).", s.queryMs);
}

// ---- 2. Layer registration -------------------------------------------------------

void LauncherApp::drawRegistration(const StatusSnapshot& s)
{
    if (!ImGui::CollapsingHeader("Layer registration", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ImGui::SetNextItemWidth(-160.0f);
    ImGui::InputText("Layer manifest", &manifestText_);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        applyPaths();
    }
    if (!s.valid) {
        return;
    }
    const openxr::RegistrationState state = s.registration.state;
    const ImVec4 stateColor = state == openxr::RegistrationState::RegisteredHere ? kGreen
                              : state == openxr::RegistrationState::NotRegistered ? kRed
                                                                                   : kAmber;
    dot(stateColor);
    ImGui::Text("State: %s (HKCU implicit API layers)", openxr::toString(state));
    if (state == openxr::RegistrationState::RegisteredHere || state == openxr::RegistrationState::RegisteredDisabled) {
        ImGui::Text("Registered manifest: %s", pathToUtf8(s.registeredPath).c_str());
    }
    if (!s.registration.error.empty()) {
        wrappedColored(kRed, s.registration.error);
    }
    if (!s.registration.otherSimRacingXREntries.empty()) {
        ImGui::TextColored(kAmber, "Other SimRacingXR entries:");
        for (const std::filesystem::path& other : s.registration.otherSimRacingXREntries) {
            ImGui::BulletText("%s", pathToUtf8(other).c_str());
        }
    }
    if (s.manifest.valid) {
        ImGui::TextColored(kGrey, "Layer %s %s; enable %s; disable %s", s.manifest.name.c_str(),
                           s.manifest.implementationVersion.c_str(),
                           s.manifest.enableEnvironment.empty() ? "(none)" : s.manifest.enableEnvironment.c_str(),
                           s.manifest.disableEnvironment.c_str());
    }
    for (const std::string& w : s.manifestWarnings) {
        wrappedColored(kAmber, w);
    }
    for (const std::string& w : s.environmentWarnings) {
        wrappedColored(kAmber, w);
    }

    if (ImGui::Button("Register layer")) {
        registrationError_.clear();
        registrationInfo_.clear();
        openxr::WindowsRegistryStore store;
        std::string error;
        if (openxr::registerLayer(store, paths_.layerManifest, error)) {
            registrationInfo_ = "Registered " + pathToUtf8(openxr::registrationPath(paths_.layerManifest)) +
                                "; other SimRacingXR entries were removed.";
        } else {
            registrationError_ = error;
        }
        worker_.refreshNow();
    }
    ImGui::SameLine();
    if (ImGui::Button("Unregister")) {
        registrationError_.clear();
        registrationInfo_.clear();
        openxr::WindowsRegistryStore store;
        std::string error;
        if (openxr::unregisterLayer(store, paths_.layerManifest, error)) {
            registrationInfo_ = "Unregistered this manifest.";
        } else {
            registrationError_ = error;
        }
        worker_.refreshNow();
    }
    if (!s.registration.otherSimRacingXREntries.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Unregister all copies")) {
            registrationError_.clear();
            registrationInfo_.clear();
            openxr::WindowsRegistryStore store;
            std::string error;
            if (openxr::unregisterLayer(store, paths_.layerManifest, error, true)) {
                registrationInfo_ = "Unregistered every SimRacingXR_Layer.json entry.";
            } else {
                registrationError_ = error;
            }
            worker_.refreshNow();
        }
    }
    if (!registrationInfo_.empty()) {
        wrappedColored(kGreen, registrationInfo_);
    }
    if (!registrationError_.empty()) {
        wrappedColored(kRed, registrationError_);
    }
}

// ---- 3. Bench -----------------------------------------------------------------

void LauncherApp::startBench(const StatusSnapshot& s, LayerMode mode)
{
    benchError_.clear();
    benchWarnings_.clear();
    benchInfo_.clear();
    if (mode == LayerMode::WithLayer && s.valid) {
        switch (s.registration.state) {
        case openxr::RegistrationState::RegisteredHere:
            break;
        case openxr::RegistrationState::RegisteredElsewhere:
            benchWarnings_.push_back("Another copy of the layer is registered, not this one: if it is enabled, the bench "
                                     "gets that copy. Press Register layer.");
            break;
        case openxr::RegistrationState::QueryFailed:
            benchWarnings_.push_back("Can't read the layer registration: " + s.registration.error);
            break;
        default:
            benchWarnings_.push_back(std::string("The layer is ") + openxr::toString(s.registration.state) +
                                     ", so the loader won't load it. Press Register layer first.");
            break;
        }
    }
    for (const std::string& w : s.environmentWarnings) {
        benchWarnings_.push_back(w);
    }
    BenchStartRequest r;
    r.benchExe = paths_.benchExe;
    r.arguments = benchArguments_;
    r.workDir = paths_.benchWorkDir;
    r.manifest = paths_.layerManifest;
    r.consoleLog = paths_.benchConsoleLog;
    r.consolePrevLog = paths_.benchConsolePrevLog;
    r.mode = mode;
    r.loaderDebug = loaderDebug_;
    std::string error;
    if (bench_.start(r, error, benchWarnings_)) {
        benchInfo_ = "Started the bench " + std::string(toString(mode)) + " (pid " + std::to_string(bench_.processId()) + ").";
        pendingRunLogWarnings_.clear();
        runLog_.reset();
    } else {
        benchError_ = error;
    }
    worker_.refreshNow();
}

void LauncherApp::drawBench(const StatusSnapshot& s)
{
    if (!ImGui::CollapsingHeader("Bench", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ImGui::SetNextItemWidth(-160.0f);
    ImGui::InputText("Bench app", &benchExeText_);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        applyPaths();
    }
    if (!benchExeFound_) {
        ImGui::TextColored(kRed, "No bench app at this path.");
    }
    ImGui::SetNextItemWidth(-160.0f);
    ImGui::InputTextWithHint("Bench arguments", "e.g. --use-hands", &benchArguments_);
    ImGui::TextColored(kGrey, "Working folder %s", pathToUtf8(paths_.benchWorkDir).c_str());

    const bool running = bench_.running();
    ImGui::BeginDisabled(running);
    if (ImGui::Button("Start with layer")) {
        startBench(s, LayerMode::WithLayer);
    }
    ImGui::SameLine();
    if (ImGui::Button("Start without layer")) {
        startBench(s, LayerMode::WithoutLayer);
    }
    ImGui::SameLine();
    ImGui::Checkbox("Loader debug log", &loaderDebug_);
    ImGui::SetItemTooltip("Sets XR_LOADER_DEBUG=info for the bench only: the OpenXR loader writes which API layers it loads, in order, into the bench console log.");
    ImGui::EndDisabled();

    ImGui::BeginDisabled(!running);
    if (ImGui::Button("Quit bench (send Esc)")) {
        benchError_.clear();
        std::string error;
        if (!bench_.sendEscape(error)) {
            benchError_ = error;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Force stop (no clean shutdown)")) {
        benchError_.clear();
        std::string error;
        if (!bench_.forceStop(error)) {
            benchError_ = error;
        }
    }
    ImGui::EndDisabled();
    ImGui::TextColored(kGrey, "Quit the bench with Esc in its console window for a clean run.");

    if (running) {
        dot(kGreen);
        ImGui::Text("The launcher's bench runs %s (pid %lu).", bench_.lastStartMode() ? toString(*bench_.lastStartMode()) : "",
                    bench_.processId());
    } else if (!bench_.lastExit().empty()) {
        dot(kGrey);
        ImGui::Text("The bench ended: %s.", bench_.lastExit().c_str());
    }
    if (!benchInfo_.empty() && running) {
        wrappedColored(kGreen, benchInfo_);
    }
    for (const std::string& w : benchWarnings_) {
        wrappedColored(kAmber, w);
    }
    if (!benchError_.empty()) {
        wrappedColored(kRed, benchError_);
    }

    logBox("Bench console", s.benchConsoleTail, s.benchConsoleExists, paths_.benchConsoleLog);
    logBox("Layer log", s.layerLogTail, s.layerLogExists, paths_.layerLog);
}

// ---- 4. Layer mode (test-mask.cfg, M3) --------------------------------------------------
//
// Writes the layer's test-mask.cfg (TestMaskFile.h). Since M4 the panel shows only the
// mode key (needs a game restart): the layer ignores the box_* keys while rig.json holds
// the masks, so their sliders are gone. The box values read from the file are written
// back unchanged.

void LauncherApp::readTestMaskFile()
{
    const testmask::LoadResult r =
        testmask::loadTestMaskFile(testMaskFile_, testMaskConfig_.config.defaults, testMaskConfig_.config.maxBoxSizeM);
    testMaskFileExists_ = r.exists;
    testMaskReadError_ = r.ok ? std::string() : (r.error.empty() ? std::string("unknown error") : r.error);
    testMaskReadWarnings_ = r.warnings;
    testMask_ = testmask::PanelState::fromValues(r.values);
    testMaskThrottle_.discard();
    testMaskWriteError_.clear();
    testMaskInfo_.clear();
}

bool LauncherApp::writeTestMaskFile()
{
    const testmask::WriteResult r = testmask::writeTestMaskFile(testMaskFile_, testMask_.toValues(), win::replaceFile,
                                                                testMaskConfig_.config.maxBoxSizeM);
    if (!r.ok) {
        testMaskWriteError_ = "Can't write " + pathToUtf8(testMaskFile_) + ": " + r.error + " (tried again after a moment)";
        return false;
    }
    testMaskWriteError_.clear();
    testMaskFileExists_ = true;
    if (r.replacedUnreadable) {
        testMaskInfo_ = "Replaced the unreadable test-mask.cfg with a new one; the old one is kept as " + pathToUtf8(r.backup) + ".";
    }
    testMaskReadError_.clear();
    return true;
}

void LauncherApp::drawTestMask()
{
    if (!ImGui::CollapsingHeader("Layer mode (test-mask.cfg)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (!testMaskConfig_.ok) {
        wrappedColored(kRed, "Layer mode unavailable: " + testMaskConfig_.error);
        for (const std::string& note : testMaskConfig_.notes) {
            wrappedColored(kGrey, note);
        }
        return;
    }
    if (testMaskFile_.empty()) {
        wrappedColored(kRed, "No config folder: LOCALAPPDATA and the temp folder are both unset.");
        return;
    }
    ImGui::PushID("testmask");

    ImGui::Text("File:");
    ImGui::SameLine();
    ImGui::TextColored(kGrey, "%s", pathToUtf8(testMaskFile_).c_str());
    if (!testMaskReadError_.empty()) {
        wrappedColored(kAmber, "test-mask.cfg can't be read: " + testMaskReadError_ +
                                   ". The mode shown is the default. The file is left as it is until you change the mode; "
                                   "then it is replaced by a new one and the old one is kept as test-mask.cfg.bak.");
    } else if (!testMaskFileExists_) {
        wrappedColored(kGrey, "No test-mask.cfg yet: the layer uses its defaults (shown). Changing the mode creates the file.");
    }
    for (const std::string& w : testMaskReadWarnings_) {
        wrappedColored(kAmber, w);
    }

    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    // Mode: the order of testmask::Mode.
    int mode = static_cast<int>(testMask_.mode);
    if (ImGui::Combo("Mode", &mode, "off\0passthrough\0mask\0")) {
        testMask_.mode = static_cast<testmask::Mode>(mode);
        changed = true;
    }
    ImGui::SameLine();
    ImGui::TextColored(kAmber, "needs a game restart");
    ImGui::SameLine();
    if (ImGui::Button("Reload from file")) {
        readTestMaskFile();
        changed = false;
    }
    wrappedColored(kGrey, "mask cuts the masks of rig.json (below) into the game's frames; passthrough leaves the frames alone. "
                          "The layer's other keys (box_anchor, near_m, far_m, live_reload_ms, ...) stay as written in the file. "
                          "Its box_* keys are ignored while rig.json holds the masks, so the M3 box sliders are gone.");

    // A mode change is one click: written at once (the throttle only delays while editing).
    if (changed) {
        testMaskThrottle_.changed();
    }
    const std::int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count();
    // A failed write stays pending and is tried again after the interval (the error stays shown).
    if (testMaskThrottle_.shouldWrite(nowMs, false)) {
        if (writeTestMaskFile()) {
            testMaskThrottle_.written(nowMs);
        } else {
            testMaskThrottle_.failed(nowMs);
        }
    }
    if (!testMaskWriteError_.empty()) {
        wrappedColored(kRed, testMaskWriteError_);
    }
    if (!testMaskInfo_.empty()) {
        wrappedColored(kAmber, testMaskInfo_);
    }
    ImGui::PopID();
}

// ---- 5. Masks (rig.json, M4) --------------------------------------------------------------
//
// Edits %LOCALAPPDATA%\SimRacingXR\config\rig.json through RigMaskEditor (all decisions
// there). The layer watches the file and applies a change while the game runs (its
// live_reload_ms). Every write is the whole RigConfig, checked as the layer checks it.

void LauncherApp::readRigFile()
{
    rigRead_ = rigmask::readRigFile(rigFile_, rigChecker_);
    rigDisk_ = rigmask::DiskState{rigRead_.state != rigmask::FileState::Missing, rigRead_.text};
    if (rigEditor_ && (rigRead_.state == rigmask::FileState::Loaded || rigRead_.state == rigmask::FileState::Missing)) {
        rigEditor_->load(std::move(rigRead_.config));
        rigNotices_ = rigEditor_->notices();
    } else {
        rigNotices_.clear();
    }
    rigRead_.config = config::RigConfig();
    rigThrottle_.discard();
    rigConflict_ = false;
    rigWriteError_.clear();
    rigInfo_.clear();
}

bool LauncherApp::writeRigFile(bool overwrite)
{
    const rigmask::RigWriteResult r = rigmask::writeRigFile(rigFile_, rigEditor_->config(), rigChecker_, win::replaceFile,
                                                            overwrite ? nullptr : &rigDisk_);
    if (r.conflict) {
        rigConflict_ = true;
        rigWriteError_ = r.error + ". Reload it (your unwritten changes are dropped) or overwrite it with the panel's values.";
        return false;
    }
    if (!r.ok) {
        rigWriteError_ = "Can't write " + pathToUtf8(rigFile_) + ": " + r.error + (r.refused ? "" : " (tried again after a moment)");
        return false;
    }
    rigConflict_ = false;
    rigWriteError_.clear();
    rigDisk_ = rigmask::DiskState{true, r.text};
    rigRead_.state = rigmask::FileState::Loaded;
    rigRead_.hasComments = false;
    return true;
}

void LauncherApp::drawRigMasks()
{
    if (!ImGui::CollapsingHeader("Masks (rig.json)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (!rigLimits_.ok) {
        wrappedColored(kRed, "Masks panel unavailable: " + rigLimits_.error);
        return;
    }
    if (!rigPanel_.ok) {
        wrappedColored(kRed, "Masks panel unavailable: " + rigPanel_.error);
        for (const std::string& note : rigPanel_.notes) {
            wrappedColored(kGrey, note);
        }
        return;
    }
    if (!rigChecker_.ok()) {
        wrappedColored(kRed, "Masks panel unavailable: can't check rig.json: " + rigChecker_.error());
        return;
    }
    if (!rigFolder_.ok || !rigEditor_) {
        wrappedColored(kRed, "Masks panel unavailable: no config folder (" + rigFolder_.error +
                                 "). The layer has none either and cuts the M3 test box from test-mask.cfg.");
        return;
    }
    ImGui::PushID("rigmasks");

    ImGui::Text("File:");
    ImGui::SameLine();
    ImGui::TextColored(kGrey, "%s", pathToUtf8(rigFile_).c_str());
    wrappedColored(kGrey, "The layer applies a change while the game runs, at its next check of the file (live_reload_ms), when "
                          "Mode is mask. The panel writes the whole file: comments in rig.json are lost. "
                          "Ranges: " + pathToUtf8(rigPanel_.source) + " (rigMaskPanel); limits: rig.schema.json.");

    if (rigRead_.state == rigmask::FileState::Unreadable || rigRead_.state == rigmask::FileState::Refused) {
        if (rigRead_.state == rigmask::FileState::Unreadable) {
            wrappedColored(kRed, "rig.json can't be read: " + rigRead_.error);
        } else {
            wrappedColored(kRed, "rig.json is refused: " + rigRead_.error);
            wrappedColored(kGrey, "The layer refuses it too and keeps the masks it had (at game start: the built-in default). "
                                  "Fix the field in an editor and press Reload, or replace the file with the default.");
            if (ImGui::Button("Replace with defaults")) {
                const rigmask::RigReplaceResult r = rigmask::replaceRigWithDefaults(rigFile_, win::replaceFile);
                if (r.ok) {
                    readRigFile();
                    rigInfo_ = "Replaced rig.json with the default" +
                               (r.backup.empty() ? std::string(".") : "; the old one is kept as " + pathToUtf8(r.backup) + ".");
                } else {
                    rigWriteError_ = "Can't replace rig.json: " + r.error;
                }
            }
            ImGui::SetItemTooltip("Keeps the current file as rig.json.bak, then writes the shipped default.");
            ImGui::SameLine();
        }
        if (ImGui::Button("Reload from file")) {
            readRigFile();
        }
        if (!rigWriteError_.empty()) {
            wrappedColored(kRed, rigWriteError_);
        }
        ImGui::PopID();
        return;
    }
    if (rigRead_.state == rigmask::FileState::Missing) {
        wrappedColored(kGrey, "No rig.json yet: the layer uses the built-in default (shown). Changing a value creates the file.");
    } else if (rigRead_.hasComments) {
        wrappedColored(kAmber, "This rig.json has comments: they are lost at the first change written from here.");
    }

    rigmask::RigMaskEditor& ed = *rigEditor_;
    const rigmask::RigLimits& lim = rigLimits_.limits;
    const rigmask::RigPanelConfig& c = rigPanel_.config;
    const config::RigProfile* rig = ed.activeRig();
    if (rig == nullptr) {
        wrappedColored(kRed, "active_rig names no rig.");
        ImGui::PopID();
        return;
    }

    bool changed = false;
    bool editing = false;
    auto noteEdit = [&](bool configChanged) {
        if (configChanged) {
            changed = true;
            rigNotices_ = ed.notices();  // the clamps of this edit; none clears the old ones
        }
    };
    // A double slider; returns the new value when moved.
    auto slider = [&](const char* label, double value, double lo, double hi, const char* format, double& out) {
        double v = value;
        const bool moved = ImGui::SliderScalar(label, ImGuiDataType_Double, &v, &lo, &hi, format, ImGuiSliderFlags_AlwaysClamp);
        editing |= ImGui::IsItemActive();
        if (moved) {
            out = v;
        }
        return moved;
    };
    auto sliderInt = [&](const char* label, int value, int lo, int hi, int& out) {
        int v = value;
        const bool moved = ImGui::SliderInt(label, &v, lo, hi, "%d", ImGuiSliderFlags_AlwaysClamp);
        editing |= ImGui::IsItemActive();
        if (moved) {
            out = v;
        }
        return moved;
    };

    ImGui::Text("Rig: %s (%s)", rig->name.empty() ? rig->id.c_str() : rig->name.c_str(), rig->id.c_str());
    if (ed.config().rigs.size() > 1) {
        ImGui::SameLine();
        ImGui::TextColored(kGrey, "(the other rigs in the file are kept; active_rig in the file picks the rig)");
    }
    ImGui::PushItemWidth(ImGui::GetFontSize() * 22.0f);

    // Fitted wheel and button box, "(none)" first.
    auto deviceCombo = [&](const char* label, const std::vector<config::DeviceConfig>& devices,
                           const std::optional<std::string>& active, bool wheel) {
        std::string preview = "(none)";
        for (const config::DeviceConfig& d : devices) {
            if (active && d.id == *active) {
                preview = d.name.empty() ? d.id : d.name + " (" + d.id + ")";
            }
        }
        if (ImGui::BeginCombo(label, preview.c_str())) {
            std::optional<std::optional<std::string>> pick;
            if (ImGui::Selectable("(none)", !active)) {
                pick = std::optional<std::string>();
            }
            for (const config::DeviceConfig& d : devices) {
                const std::string text = d.name.empty() ? d.id : d.name + " (" + d.id + ")";
                const bool isActive = active && d.id == *active;
                if (ImGui::Selectable(text.c_str(), isActive)) {
                    pick = std::optional<std::string>(d.id);
                }
                if (isActive) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
            if (pick) {
                noteEdit(wheel ? ed.setActiveWheel(*pick) : ed.setActiveButtonBox(*pick));
            }
        }
    };
    deviceCombo("Wheel fitted", rig->wheels, rig->activeWheel, true);
    rig = ed.activeRig();
    deviceCombo("Button box fitted", rig->buttonBoxes, rig->activeButtonBox, false);
    rig = ed.activeRig();

    // Every mask of the rig, the fitted wheel and the fitted button box: on/off and select.
    ImGui::SeparatorText("Masks");
    const std::vector<rigmask::MaskListEntry> list = rigmask::listMasks(ed.config());
    if (list.empty()) {
        ImGui::TextColored(kGrey, "No masks in the rig, the fitted wheel or the fitted button box.");
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
        const rigmask::MaskListEntry& e = list[i];
        ImGui::PushID(static_cast<int>(i));
        bool on = e.enabled;
        if (ImGui::Checkbox("##on", &on)) {
            noteEdit(ed.setEnabled(e.ref, on));
        }
        ImGui::SetItemTooltip("On: the layer draws this mask. Off: kept in the file, not drawn.");
        ImGui::SameLine();
        const std::string text = e.label + "  [" + config::toString(e.shape) + ", " + e.id + "]";
        const bool isSelected = ed.selected() && *ed.selected() == e.ref;
        if (ImGui::Selectable(text.c_str(), isSelected)) {
            ed.select(e.ref);
        }
        ImGui::PopID();
    }

    // The selected mask.
    if (const config::MaskConfig* m = ed.selectedMask()) {
        const std::string title = "Selected: " + (m->name.empty() ? m->id : m->name);
        ImGui::SeparatorText(title.c_str());
        double v = 0.0;
        int n = 0;

        if (slider("Hole size", ed.scalePercent(), c.holeScalePercent.min, c.holeScalePercent.max, "%.0f %%", v)) {
            noteEdit(ed.setScalePercent(v));
        }
        ImGui::SetItemTooltip("Grows or shrinks the whole shape: each size is its base size below times this factor.");
        for (int k = 0; k < rigmask::sizeSlotCount(m->shape); ++k) {
            const testmask::Range& r = rigmask::isRadiusSlot(m->shape, k) ? c.radiusCm : c.sizeCm;
            if (slider(rigmask::sizeSlotLabel(m->shape, k), ed.baseSizeCm(k), r.min, r.max, "%.1f cm", v)) {
                noteEdit(ed.setBaseSizeCm(k, v));
            }
        }
        for (int k = 0; k < rigmask::segmentSlotCount(m->shape); ++k) {
            if (sliderInt(rigmask::segmentSlotLabel(m->shape, k), rigmask::segmentSlot(*m, k), lim.segments.min, lim.segments.max, n)) {
                noteEdit(ed.setSegments(k, n));
            }
        }
        if (slider("Margin", m->marginM * 100.0, c.marginCm.min, c.marginCm.max, "%.1f cm", v)) {
            noteEdit(ed.setMarginCm(v));
        }
        ImGui::SetItemTooltip("Grows the mask on every side by this much.");

        // rotation_deg is yaw, pitch, roll.
        if (slider("Pitch (tilt forward/back)", m->rotationDeg[1], c.pitchRollDeg.min, c.pitchRollDeg.max, "%.1f deg", v)) {
            noteEdit(ed.setRotationDeg(1, v));
        }
        if (slider("Roll (tilt sideways)", m->rotationDeg[2], c.pitchRollDeg.min, c.pitchRollDeg.max, "%.1f deg", v)) {
            noteEdit(ed.setRotationDeg(2, v));
        }
        if (slider("Yaw (turn)", m->rotationDeg[0], c.yawDeg.min, c.yawDeg.max, "%.1f deg", v)) {
            noteEdit(ed.setRotationDeg(0, v));
        }
        if (ImGui::TreeNode("Position (centre)")) {
            ImGui::TextColored(kGrey, "Rig space: x right, y up, z back (-z is forward), from the reference space origin.");
            static const char* const kAxes[3] = {"x (right)", "y (up)", "z (back)"};
            for (int k = 0; k < 3; ++k) {
                if (slider(kAxes[k], m->positionM[static_cast<std::size_t>(k)] * 100.0, c.positionCm.min, c.positionCm.max, "%.1f cm", v)) {
                    noteEdit(ed.setPositionCm(k, v));
                }
            }
            ImGui::TreePop();
        }

        // Per-mask overrides of the rig's soft edge and blend.
        bool ownSoft = m->softM.has_value();
        if (ImGui::Checkbox("Own soft edge", &ownSoft)) {
            noteEdit(ed.setSoftOverrideCm(ownSoft ? std::optional<double>(rig->edges.softM * 100.0) : std::nullopt));
        }
        if (m->softM) {
            ImGui::SameLine();
            if (slider("##ownsoft", *m->softM * 100.0, 0.0, lim.softM.max * 100.0, "%.1f cm", v)) {
                noteEdit(ed.setSoftOverrideCm(v));
            }
        }
        bool ownBlend = m->realWorld.has_value();
        if (ImGui::Checkbox("Own real world blend", &ownBlend)) {
            noteEdit(ed.setBlendOverridePercent(ownBlend ? std::optional<double>(rig->realWorld * 100.0) : std::nullopt));
        }
        if (m->realWorld) {
            ImGui::SameLine();
            if (slider("##ownblend", *m->realWorld * 100.0, lim.realWorld.min * 100.0, lim.realWorld.max * 100.0, "%.0f %%", v)) {
                noteEdit(ed.setBlendOverridePercent(v));
            }
        }
    }

    // The whole rig.
    rig = ed.activeRig();
    ImGui::SeparatorText("Whole rig");
    {
        double v = 0.0;
        int n = 0;
        if (slider("Soft edge", rig->edges.softM * 100.0, 0.0, lim.softM.max * 100.0, "%.1f cm", v)) {
            noteEdit(ed.setRigSoftCm(v));
        }
        ImGui::SetItemTooltip("Each mask fades out over this distance from its edge outwards; 0 is a hard edge.");
        if (sliderInt("Soft edge steps", rig->edges.steps, lim.steps.min, lim.steps.max, n)) {
            noteEdit(ed.setRigSteps(n));
        }
        if (slider("Real world blend", rig->realWorld * 100.0, lim.realWorld.min * 100.0, lim.realWorld.max * 100.0, "%.0f %%", v)) {
            noteEdit(ed.setRigBlendPercent(v));
        }
        ImGui::SetItemTooltip("How much of the real world shows inside a mask: 100 %% only the real world, 0 %% only the game.");
    }
    ImGui::PopItemWidth();

    if (ImGui::Button("Reload from file")) {
        readRigFile();
        changed = false;
    }
    ImGui::SetItemTooltip("Reads rig.json again (e.g. after editing it by hand), dropping changes not yet written.");
    if (rigConflict_) {
        ImGui::SameLine();
        if (ImGui::Button("Overwrite with the panel's values")) {
            if (writeRigFile(true)) {
                rigThrottle_.discard();
            }
        }
    }

    // Throttled write: at most once per interval while a slider is held, once on release.
    // While the file changed outside the panel, nothing is written until Reload or Overwrite.
    if (changed) {
        rigThrottle_.changed();
    }
    const std::int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count();
    if (!rigConflict_ && rigThrottle_.shouldWrite(nowMs, editing)) {
        if (writeRigFile(false)) {
            rigThrottle_.written(nowMs);
        } else {
            rigThrottle_.failed(nowMs);
        }
    }

    // What the layer will draw.
    const config::ActiveMasks active = config::activeMasks(ed.config());
    if (active.masks.empty()) {
        wrappedColored(kAmber, "No mask is on: the layer draws none and leaves the frames unmasked (no_masks).");
    } else {
        ImGui::TextColored(kGrey, "The layer draws %zu mask%s.", active.masks.size(), active.masks.size() == 1 ? "" : "s");
    }
    for (const std::string& w : rigmask::layerWarnings(ed.config())) {
        wrappedColored(kAmber, w);
    }
    for (const std::string& note : rigNotices_) {
        wrappedColored(kAmber, "Clamped to rig.schema.json: " + note);
    }
    if (!rigWriteError_.empty()) {
        wrappedColored(kRed, rigWriteError_);
    }
    if (!rigInfo_.empty()) {
        wrappedColored(kAmber, rigInfo_);
    }
    ImGui::PopID();
}

// ---- 6. Run log ---------------------------------------------------------------

void LauncherApp::writeRunLog(const StatusSnapshot& s, const std::vector<std::string>& acceptedWarnings)
{
    runLogError_.clear();
    runLog_.reset();
    if (paths_.logsDir.empty()) {
        runLogError_ = "No logs folder: LOCALAPPDATA and the temp folder are both unset.";
        return;
    }
    // Read each file once, so the summary and the text in the run log agree.
    const std::string layerText = readWholeFile(paths_.layerLog).value_or(std::string());
    const std::string consoleText = readWholeFile(paths_.benchConsoleLog).value_or(std::string());
    std::istringstream layerStream(layerText);
    const dg::LayerLogReport report = dg::parseLayerLog(layerStream);
    const dg::LayerSession none;
    const dg::LayerSession* session = report.lastSession();

    const std::time_t now = std::time(nullptr);
    dg::RunHealthInput input;
    input.commit = build_.commit;
    input.branch = build_.branch;
    input.date = utcIso(now);
    input.target = "bench";
    input.varjoBase = varjoBaseText_.empty() ? "n/a" : varjoBaseText_;
    input.warmupS = warmupS_;
    const dg::RunHealth health = dg::evaluateRunHealth(session ? *session : none, input);

    RunLogHeaderInfo header;
    header.launcherVersion = build_.version;
    header.layerLog = paths_.layerLog;
    header.benchConsoleLog = paths_.benchConsoleLog;
    header.varjoBaseSource = varjoBaseEdited_ ? "typed in the launcher" : s.varjoBaseVersionSource;
    header.lastStartMode = bench_.lastStartMode();
    header.acceptedWarnings = acceptedWarnings;
    const std::string text = dg::formatRunLog(runLogHeaderLines(header, report, health), consoleText, layerText, health);

    std::error_code ec;
    std::filesystem::create_directories(paths_.logsDir, ec);
    const std::filesystem::path file = paths_.logsDir / runLogFileName(now);
    if (!writeFile(file, text)) {
        runLogError_ = "Can't write " + pathToUtf8(file) + ".";
        return;
    }
    runLog_ = RunLogResult{file, health.result == dg::Verdict::Pass, health.failReasons};
}

void LauncherApp::drawRunLog(const StatusSnapshot& s)
{
    if (!ImGui::CollapsingHeader("Run log", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (!varjoBaseEdited_ && s.valid) {
        varjoBaseText_ = s.status.varjoBaseVersion == "unknown" ? "n/a" : s.status.varjoBaseVersion;
    }
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::InputText("Varjo Base version", &varjoBaseText_)) {
        varjoBaseEdited_ = true;
    }
    if (varjoBaseEdited_) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Use detected")) {
            varjoBaseEdited_ = false;
        }
    }
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputDouble("Warm-up s", &warmupS_, 1.0, 5.0, "%.1f");
    if (warmupS_ < 0.0) {
        warmupS_ = 0.0;
    }

    if (pendingRunLogWarnings_.empty()) {
        if (ImGui::Button("Write run log")) {
            RunLogContext context;
            context.lastStartMode = bench_.lastStartMode();
            context.lastStartUnixS = bench_.lastStartUnixS();
            context.benchRunning = bench_.running();
            context.layerLogWriteUnixS = win::fileWriteUnixS(paths_.layerLog);  // now, not the last snapshot's
            context.layerLogExists = context.layerLogWriteUnixS.has_value();
            pendingRunLogWarnings_ = runLogWarnings(context);
            if (pendingRunLogWarnings_.empty()) {
                writeRunLog(s, {});
            }
        }
    } else {
        for (const std::string& w : pendingRunLogWarnings_) {
            wrappedColored(kAmber, w);
        }
        if (ImGui::Button("Write run log anyway")) {
            const std::vector<std::string> accepted = pendingRunLogWarnings_;
            pendingRunLogWarnings_.clear();
            writeRunLog(s, accepted);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            pendingRunLogWarnings_.clear();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Open logs folder")) {
        std::string error;
        if (!win::openFolder(paths_.logsDir, error)) {
            runLogError_ = error;
        }
    }

    if (runLog_) {
        if (headlineFont_) {
            ImGui::PushFont(headlineFont_);
        }
        ImGui::TextColored(runLog_->pass ? kGreen : kRed, "%s", runLog_->pass ? "PASS" : "FAIL");
        if (headlineFont_) {
            ImGui::PopFont();
        }
        for (const std::string& reason : runLog_->reasons) {
            ImGui::Bullet();
            wrappedColored(kRed, reason);
        }
        const std::string path = pathToUtf8(runLog_->file);
        ImGui::TextUnformatted(path.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy path")) {
            std::string error;
            if (!win::copyToClipboard(hwnd_, path, error)) {
                runLogError_ = error;
            }
        }
        ImGui::TextColored(kGrey, "For a pull request, copy it to tests/results/runs/<branch with / as ->.log.");
    }
    if (!runLogError_.empty()) {
        wrappedColored(kRed, runLogError_);
    }
}

}  // namespace srxr::frontend
