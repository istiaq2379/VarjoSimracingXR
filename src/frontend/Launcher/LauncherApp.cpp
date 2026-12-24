// LauncherApp: the one window of SimRacingXR_Launcher (Windows only).
#include "LauncherApp.h"

#include "WinUtil.h"

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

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

// How long a mask-switches.cfg that has just gone gets to come back: an editor may be
// replacing it. Fixed mechanics, not a setting; it runs on the UI thread, so it is short.
constexpr unsigned int kMaskFileRecheckMs = 20;

std::string localTimeText(std::time_t time)
{
    std::tm local{};
    char text[16] = {};
    if (localtime_s(&local, &time) != 0 || std::strftime(text, sizeof(text), "%H:%M:%S", &local) == 0) {
        return "unknown time";
    }
    return text;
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
      worker_(StatusInputs{paths.layerManifest, paths.benchConsoleLog, paths.layerLog}),
      // One byte more than the limit, so a file that is too large is seen as such.
      maskStore_(maskswitch::switchesFilePath(win::dataRoot()), fileStateStd,
                 [](const std::filesystem::path& file) { return readTextFileUpTo(file, maskswitch::kMaxBytes + 1); },
                 win::replaceFile, [] { win::pauseMs(kMaskFileRecheckMs); })
{
    applyPaths();

    const std::filesystem::path root = win::dataRoot();
    recenterFile_ = recenter::requestFilePath(root);
    recenterConfig_ = recenter::loadRecenterConfig(root, paths_.launcherDir, isFileStd, readTextFileStd);
    if (!recenterConfig_.ok) {
        recenterHotkeyError_ = "No recenter hotkey: " + recenterConfig_.error;
    } else {
        std::string error;
        recenterHotkeyActive_ = win::registerHotkey(hwnd_, kRecenterHotkeyId, recenterConfig_.hotkey, error);
        if (!recenterHotkeyActive_) {
            recenterHotkeyError_ = "Can't use the recenter hotkey " + recenter::toString(recenterConfig_.hotkey) + ": " + error +
                                   ". Change recenter.hotkey in " + pathToUtf8(recenterConfig_.source) +
                                   " and start the launcher again.";
        }
    }

    maskStore_.refresh();  // what it finds wrong is shown; no file is created
    registerMaskHotkeys(root);
}

LauncherApp::~LauncherApp()
{
    releaseHotkeys();
}

// One by one: a key that can't be used turns off only itself.
void LauncherApp::registerMaskHotkeys(const std::filesystem::path& dataRoot)
{
    maskHotkeys_ = maskswitch::loadMaskHotkeys(dataRoot, paths_.launcherDir, isFileStd, readTextFileStd);
    maskswitch::refuseRepeatedHotkeys(maskHotkeys_, recenterConfig_.ok ? std::optional(recenterConfig_.hotkey) : std::nullopt);
    for (const maskswitch::MaskGroup group : maskswitch::kMaskGroups) {
        maskswitch::GroupHotkey& key = maskHotkeys_[group];
        if (!key.hotkey) {
            continue;
        }
        std::string error;
        bool& active = maskHotkeyActive_[static_cast<std::size_t>(group)];
        active = win::registerHotkey(hwnd_, maskHotkeyId(group), *key.hotkey, error);
        if (!active) {
            key.error = "can't use " + recenter::toString(*key.hotkey) + ": " + error + ". Set another one as " +
                        maskswitch::kHotkeysSection + "." + maskswitch::hotkeyField(group) +
                        " in launcher.json and start the launcher again.";
        }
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
    drawRecenter();
    drawMasks();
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
    // The bench owns the mask state; it prints the result to its log, shown below.
    struct MaskButton {
        const char* label;
        char key;
        const char* tooltip;
    };
    static constexpr MaskButton kMaskButtons[] = {
        {"All masks (M)", 'm', "Switches between see-through masks and solid shapes."},
        {"Cabin (1)", '1', "Switches the cabin mask on or off. The bench log below shows the result."},
        {"Wheel (2)", '2', "Switches the wheel mask on or off. The bench log below shows the result."},
        {"Button box (3)", '3', "Switches the button box mask on or off. The bench log below shows the result."},
    };
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Masks:");
    for (const MaskButton& b : kMaskButtons) {
        ImGui::SameLine();
        if (ImGui::Button(b.label)) {
            benchError_.clear();
            std::string error;
            if (!bench_.sendKey(b.key, error)) {
                benchError_ = error;
            }
        }
        ImGui::SetItemTooltip("%s", b.tooltip);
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

// ---- 4. Recenter ----------------------------------------------------------------
//
// SimRacingXR's own recenter, separate from the game's. The launcher only sends requests:
// recenter.request for the layer, and the recentre key for a bench it started. It can't
// see whether either was applied.

bool LauncherApp::onHotkey(int id)
{
    switch (id) {
    case kRecenterHotkeyId:
        requestRecenter();
        return true;
    default:
        break;
    }
    for (const maskswitch::MaskGroup group : maskswitch::kMaskGroups) {
        if (id == maskHotkeyId(group)) {
            toggleMaskGroup(group);
            return true;
        }
    }
    return false;
}

void LauncherApp::requestRecenter()
{
    constexpr char kBenchRecentreKey = 'c';  // the bench's own key (varjo-openxr/simracingxr/main.cpp)

    const std::time_t now = std::time(nullptr);
    const std::string at = localTimeText(now);
    ++recenterCounter_;
    recenterWriteError_.clear();
    recenterBenchError_.clear();
    std::string sentTo;

    // The layer. A failed write is not tried again later: a recenter long after the key
    // press would surprise.
    std::string error;
    if (recenterFile_.empty()) {
        recenterWriteError_ = "Recenter request at " + at + " not written for the layer: LOCALAPPDATA and the temp folder are both unset.";
    } else if (!writeFileAtomic(recenterFile_, recenter::requestText(now, recenterCounter_), win::replaceFile, error)) {
        recenterWriteError_ = "Recenter request at " + at + " not written for the layer (" + pathToUtf8(recenterFile_) + "): " +
                              error + ". Try again.";
    } else {
        sentTo = "request file written for the layer";
    }

    // The bench, when this launcher started one and it still runs.
    bench_.poll();
    if (bench_.running()) {
        std::string benchError;
        if (!bench_.sendKey(kBenchRecentreKey, benchError)) {
            recenterBenchError_ = "Recenter request at " + at + " not sent to the bench: " + benchError;
        } else {
            sentTo += std::string(sentTo.empty() ? "" : "; ") + "C sent to the bench (the bench console shows the result)";
        }
    }
    if (!sentTo.empty()) {
        recenterInfo_ = "Last request at " + at + ": " + sentTo + ".";
    }
}

void LauncherApp::releaseHotkeys()
{
    if (recenterHotkeyActive_) {
        win::unregisterHotkey(hwnd_, kRecenterHotkeyId);
        recenterHotkeyActive_ = false;
    }
    for (const maskswitch::MaskGroup group : maskswitch::kMaskGroups) {
        bool& active = maskHotkeyActive_[static_cast<std::size_t>(group)];
        if (active) {
            win::unregisterHotkey(hwnd_, maskHotkeyId(group));
            active = false;
        }
    }
}

void LauncherApp::drawRecenter()
{
    if (!ImGui::CollapsingHeader("Recenter", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (ImGui::Button("Recenter now")) {
        requestRecenter();
    }
    if (recenterHotkeyActive_) {
        ImGui::SameLine();
        ImGui::Text("Hotkey: %s", recenter::toString(recenterConfig_.hotkey).c_str());
    } else if (!recenterHotkeyError_.empty()) {
        wrappedColored(kRed, recenterHotkeyError_);
        for (const std::string& note : recenterConfig_.notes) {
            wrappedColored(kGrey, note);
        }
    }
    if (!recenterInfo_.empty()) {
        wrapped(recenterInfo_);
    }
    if (!recenterWriteError_.empty()) {
        wrappedColored(kRed, recenterWriteError_);
    }
    if (!recenterBenchError_.empty()) {
        wrappedColored(kRed, recenterBenchError_);
    }
    wrappedColored(kGrey, "The launcher must stay open (minimised is fine). In a bench started from this launcher: look straight "
                          "ahead, and the rig moves to your head. In a game the request reaches the layer (from this build or "
                          "later), but the layer has no mask to move until milestone M3.");
}

// ---- 5. Masks in games -----------------------------------------------------------
//
// The switches the game layer reads from mask-switches.cfg. The bench doesn't take its
// masks from that file: it has its own on/off state, switched by its keys 1, 2 and 3.

void LauncherApp::toggleMaskGroup(maskswitch::MaskGroup group)
{
    const std::string name = maskswitch::displayName(group);
    const std::string at = localTimeText(std::time(nullptr));
    maskInfo_.clear();
    maskWriteError_.clear();
    maskBenchError_.clear();

    std::string error;
    if (maskStore_.toggle(group, error)) {
        maskInfo_ = name + " switched " + (maskswitch::isOn(maskStore_.switches(), group) ? "on" : "off") + " for games at " + at + ".";
    } else {
        maskWriteError_ = name + " not switched for games at " + at + ". " + pathToUtf8(maskStore_.file()) + ": " + error + ".";
    }

    // The bench, when this launcher started one and it still runs: its own key for this mask.
    bench_.poll();
    if (bench_.running()) {
        const char key = static_cast<char>('1' + static_cast<int>(group));
        std::string benchError;
        if (bench_.sendKey(key, benchError)) {
            maskInfo_ += std::string(maskInfo_.empty() ? "" : " ") + "Key " + key + " sent to the bench at " + at +
                         ": it switches its own mask (the bench console shows the result).";
        } else {
            maskBenchError_ = name + ": key " + key + " not sent to the bench at " + at + ": " + benchError;
        }
    }
}

void LauncherApp::drawMasks()
{
    if (!ImGui::CollapsingHeader("Masks in games", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    // A change made by hand shows up here too.
    constexpr double kRefreshPeriodS = 1.0;
    if (ImGui::GetTime() >= maskRefreshS_) {
        maskRefreshS_ = ImGui::GetTime() + kRefreshPeriodS;
        maskStore_.refresh();
    }

    const bool known = maskStore_.known();
    if (!known) {
        wrappedColored(kRed, "Which masks are on in games is unknown: " + pathToUtf8(maskStore_.file()) +
                                 " can't be used. Fix or delete it; the switches work again then.");
    }
    for (const maskswitch::MaskGroup group : maskswitch::kMaskGroups) {
        const maskswitch::GroupHotkey& key = maskHotkeys_[group];
        bool on = known && maskswitch::isOn(maskStore_.switches(), group);
        const std::string label = std::string(maskswitch::displayName(group)) + (known ? "" : " (unknown)");
        ImGui::BeginDisabled(!known);
        const bool clicked = ImGui::Checkbox(label.c_str(), &on);
        ImGui::EndDisabled();
        if (clicked) {
            toggleMaskGroup(group);  // the next frame shows what the file holds then
        }
        ImGui::SameLine();
        if (maskHotkeyActive_[static_cast<std::size_t>(group)]) {
            ImGui::Text("Hotkey: %s", recenter::toString(*key.hotkey).c_str());
        } else {
            wrappedColored(kRed, "No hotkey" + (key.error.empty() ? std::string() : ": " + key.error));
        }
    }
    for (const std::string& problem : maskHotkeys_.problems) {
        wrappedColored(kRed, "Mask hotkeys: " + problem);
    }
    for (const std::string& problem : maskStore_.problems()) {
        wrappedColored(kAmber, pathToUtf8(maskStore_.file()) + ": " + problem);
    }
    if (!maskInfo_.empty()) {
        wrapped(maskInfo_);
    }
    if (!maskWriteError_.empty()) {
        wrappedColored(kRed, maskWriteError_);
    }
    if (!maskBenchError_.empty()) {
        wrappedColored(kRed, maskBenchError_);
    }
    wrappedColored(kGrey, "The launcher must stay open (minimised is fine). The game layer in this version reads these switches but "
                          "draws no masks until milestones M3 and M4. A bench started from this launcher gets the key too, but "
                          "keeps its own on/off state, so it may not match the boxes.");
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
