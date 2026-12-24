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


// ---- 4. Test mask (M3) ------------------------------------------------------------
//
// Writes the layer's test-mask.cfg (TestMaskFile.h). The layer picks up the box's
// centre, size and rotation while the game runs; mode needs a game restart.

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
    if (!ImGui::CollapsingHeader("Test mask (M3)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (!testMaskConfig_.ok) {
        wrappedColored(kRed, "Test mask panel unavailable: " + testMaskConfig_.error);
        for (const std::string& note : testMaskConfig_.notes) {
            wrappedColored(kGrey, note);
        }
        return;
    }
    if (testMaskFile_.empty()) {
        wrappedColored(kRed, "No config folder: LOCALAPPDATA and the temp folder are both unset.");
        return;
    }
    const testmask::PanelConfig& c = testMaskConfig_.config;
    ImGui::PushID("testmask");

    ImGui::Text("File:");
    ImGui::SameLine();
    ImGui::TextColored(kGrey, "%s", pathToUtf8(testMaskFile_).c_str());
    if (!testMaskReadError_.empty()) {
        wrappedColored(kAmber, "test-mask.cfg can't be read: " + testMaskReadError_ +
                                   ". The sliders show the defaults. The file is left as it is until you change a value; "
                                   "then it is replaced by a new one and the old one is kept as test-mask.cfg.bak.");
    } else if (!testMaskFileExists_) {
        wrappedColored(kGrey, "No test-mask.cfg yet: the layer uses its defaults (shown). Changing a value creates the file.");
    }
    for (const std::string& w : testMaskReadWarnings_) {
        wrappedColored(kAmber, w);
    }
    wrappedColored(kGrey, "Size, tilt and position reach a running game at the layer's next check of the file (its live_reload_ms "
                          "setting). Mode needs the game restarted. "
                          "Ranges and defaults: " + pathToUtf8(testMaskConfig_.source) + " (testMaskPanel).");

    bool changed = false;
    bool editing = false;
    const ImGuiSliderFlags clamp = ImGuiSliderFlags_AlwaysClamp;
    ImGui::PushItemWidth(ImGui::GetFontSize() * 22.0f);

    // Mode: the order of testmask::Mode.
    int mode = static_cast<int>(testMask_.mode);
    if (ImGui::Combo("Mode", &mode, "off\0passthrough\0mask\0")) {
        testMask_.mode = static_cast<testmask::Mode>(mode);
        changed = true;
    }
    ImGui::SameLine();
    ImGui::TextColored(kAmber, "needs a game restart");

    // Size: base per axis, times the uniform hole size factor.
    ImGui::SeparatorText("Size");
    changed |= ImGui::SliderFloat("Hole size", &testMask_.scalePercent, c.holeScalePercent.min, c.holeScalePercent.max, "%.0f %%",
                                  clamp);
    editing |= ImGui::IsItemActive();
    static const char* const kSizeLabels[3] = {"Width", "Height", "Depth"};
    for (int k = 0; k < 3; ++k) {
        float cm = testMask_.baseSizeM[k] * 100.0f;
        if (ImGui::SliderFloat(kSizeLabels[k], &cm, c.boxSizeCm.min, c.boxSizeCm.max, "%.1f cm", clamp)) {
            testMask_.baseSizeM[k] = cm / 100.0f;
            changed = true;
        }
        editing |= ImGui::IsItemActive();
    }

    // Tilt and turn: box_rotation_deg is yaw, pitch, roll.
    ImGui::SeparatorText("Tilt and turn");
    changed |= ImGui::SliderFloat("Pitch (tilt forward/back)", &testMask_.rotationDeg[1], c.pitchRollDeg.min, c.pitchRollDeg.max,
                                  "%.1f deg", clamp);
    editing |= ImGui::IsItemActive();
    changed |= ImGui::SliderFloat("Roll (tilt sideways)", &testMask_.rotationDeg[2], c.pitchRollDeg.min, c.pitchRollDeg.max,
                                  "%.1f deg", clamp);
    editing |= ImGui::IsItemActive();
    changed |= ImGui::SliderFloat("Yaw (turn)", &testMask_.rotationDeg[0], c.yawDeg.min, c.yawDeg.max, "%.1f deg", clamp);
    editing |= ImGui::IsItemActive();

    // Position, collapsed: box_center_m in the game's reference space.
    if (ImGui::TreeNode("Position (box centre)")) {
        ImGui::TextColored(kGrey, "x right, y up, z back (-z is forward), from the reference space origin (the recentred head).");
        static const char* const kCenterLabels[3] = {"x (right)", "y (up)", "z (back)"};
        for (int k = 0; k < 3; ++k) {
            float cm = testMask_.centerM[k] * 100.0f;
            if (ImGui::SliderFloat(kCenterLabels[k], &cm, c.boxCenterCm.min, c.boxCenterCm.max, "%.1f cm", clamp)) {
                testMask_.centerM[k] = cm / 100.0f;
                changed = true;
            }
            editing |= ImGui::IsItemActive();
        }
        ImGui::TreePop();
    }
    ImGui::PopItemWidth();

    if (ImGui::Button("Reset to defaults")) {
        const testmask::Mode keptMode = testMask_.mode;
        testMask_ = testmask::PanelState::fromValues(c.defaults);
        testMask_.mode = keptMode;
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Size, hole size, tilt and position back to the defaults. Mode is kept (it needs a game restart).");
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload from file")) {
        readTestMaskFile();
        changed = false;
    }

    // Throttled write: at most once per interval while a slider is held, once on release.
    if (changed) {
        testMaskThrottle_.changed();
    }
    const std::int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count();
    // A failed write stays pending and is tried again after the interval (the error stays shown).
    if (testMaskThrottle_.shouldWrite(nowMs, editing)) {
        if (writeTestMaskFile()) {
            testMaskThrottle_.written(nowMs);
        } else {
            testMaskThrottle_.failed(nowMs);
        }
    }

    // What is written: sizes above the layer's limit are clamped to it (clampBoxSize).
    testmask::BoxValues v = testMask_.toValues();
    const bool sizeClamped = testmask::clampBoxSize(v, c.maxBoxSizeM);
    ImGui::TextColored(kGrey, "box_size_m = %s (%.0f %% of the base)", testmask::managedValueText(testmask::kKeySize, v).c_str(),
                       testMask_.scalePercent);
    ImGui::TextColored(kGrey, "box_rotation_deg = %s   box_center_m = %s",
                       testmask::managedValueText(testmask::kKeyRotation, v).c_str(),
                       testmask::managedValueText(testmask::kKeyCenter, v).c_str());
    if (sizeClamped) {
        wrappedColored(kAmber, "A size is above the layer's limit of " + testmask::formatNumber(c.maxBoxSizeM, 2) +
                                   " m and is written as " + testmask::formatNumber(c.maxBoxSizeM, 2) +
                                   " m (the layer would refuse the whole file). Lower Hole size or the base size.");
    }
    if (!testMaskWriteError_.empty()) {
        wrappedColored(kRed, testMaskWriteError_);
    }
    if (!testMaskInfo_.empty()) {
        wrappedColored(kAmber, testMaskInfo_);
    }
    ImGui::PopID();
}

// ---- 5. Run log ---------------------------------------------------------------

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
