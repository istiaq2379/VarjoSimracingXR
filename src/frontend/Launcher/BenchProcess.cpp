// BenchProcess: starts and stops the bench the launcher owns (Windows only).
#include "BenchProcess.h"

#include "WinUtil.h"

#include <windows.h>

#include <cstdio>
#include <ctime>
#include <system_error>
#include <vector>

namespace srxr::frontend {

namespace {

// A HANDLE closed at scope end.
struct ScopedHandle {
    HANDLE h = nullptr;
    ScopedHandle() = default;
    explicit ScopedHandle(HANDLE handle) : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    ~ScopedHandle() { reset(); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    void reset()
    {
        if (h) {
            CloseHandle(h);
            h = nullptr;
        }
    }
};

bool writeUtf8(HANDLE file, const std::string& text)
{
    DWORD written = 0;
    return WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
}

void appendLine(const std::filesystem::path& file, const std::string& line)
{
    ScopedHandle h(CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (h.h) {
        writeUtf8(h.h, line + "\r\n");
    }
}

// A console for the bench's keys: allocated by the launcher, inherited by the bench,
// then freed by the launcher so only the bench stays attached (closing the window
// then ends the bench, never the launcher). Returns the inheritable console input.
HANDLE allocateKeyConsole(const std::filesystem::path& consoleLog, std::vector<std::string>& warnings)
{
    if (!AllocConsole()) {
        warnings.push_back("Can't allocate a console for the bench's keys: " + win::errorText(GetLastError()));
        return nullptr;
    }
    SetConsoleTitleW(L"SimRacingXR bench - keys: Esc quits, V view offset, P passthrough, A anchor, D delete anchors, C recentre, "
                     L"M masks, 1 cabin, 2 wheel, 3 button box");
    {
        ScopedHandle out(CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                     OPEN_EXISTING, 0, nullptr));
        if (out.h) {
            const std::wstring note =
                L"SimRacingXR bench (started by SimRacingXR_Launcher)\r\n"
                L"Click here and press keys for the bench: Esc quits cleanly; V, P, A, D and C (recentre) as in the bench.\r\n"
                L"M switches all masks between see-through and solid; 1 cabin, 2 wheel, 3 button box mask on or off.\r\n"
                L"Its output goes to " + consoleLog.wstring() + L" and the launcher shows it.\r\n"
                L"Closing this window ends the bench without a clean shutdown.\r\n";
            DWORD written = 0;
            WriteConsoleW(out.h, note.c_str(), static_cast<DWORD>(note.size()), &written, nullptr);
        }
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) {
        warnings.push_back("Can't open the console input for the bench: " + win::errorText(GetLastError()));
        FreeConsole();
        return nullptr;
    }
    return in;
}

}  // namespace

BenchProcess::~BenchProcess()
{
    if (process_) {
        CloseHandle(static_cast<HANDLE>(process_));
    }
}

bool BenchProcess::start(const BenchStartRequest& r, std::string& error, std::vector<std::string>& warnings)
{
    poll();
    if (process_) {
        error = "The bench the launcher started is still running (pid " + std::to_string(processId_) + ").";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(r.benchExe, ec)) {
        error = "No bench app at " + pathToUtf8(r.benchExe) + ".";
        return false;
    }
    if (r.consoleLog.empty() || r.workDir.empty()) {
        error = "No folder for the bench's logs: LOCALAPPDATA and the temp folder are both unset.";
        return false;
    }

    // The layer's variables come from its manifest only.
    const openxr::LayerManifestInfo info = openxr::readLayerManifest(r.manifest);
    if (!info.valid) {
        if (r.mode == LayerMode::WithLayer) {
            error = "Can't start with the layer: " + info.error;
            return false;
        }
        warnings.push_back("Can't read the manifest, so the layer's variables are left as they are: " + info.error);
    } else if (r.mode == LayerMode::WithLayer) {
        for (const std::string& w : manifestWarnings(r.manifest, info)) {
            warnings.push_back(w);
        }
    }
    LayerVariables variables;
    if (info.valid) {
        variables.enableEnvironment = info.enableEnvironment;
        variables.disableEnvironment = info.disableEnvironment;
    }
    const std::string loaderDebug = r.loaderDebug ? "info" : "";
    std::vector<std::string> invalidNames;
    const std::vector<std::string> parentEnvironment = win::currentEnvironment(&invalidNames);
    if (!invalidNames.empty()) {
        error = win::invalidEnvironmentError(invalidNames);
        return false;
    }
    const std::vector<std::string> childEnvironment = buildChildEnvironment(parentEnvironment, variables, r.mode, loaderDebug);
    std::wstring environment;
    if (!win::environmentBlock(childEnvironment, environment, error)) {
        return false;
    }


    std::filesystem::create_directories(r.workDir, ec);
    std::filesystem::create_directories(r.consoleLog.parent_path(), ec);
    if (!r.consolePrevLog.empty()) {
        // Keep the run before. No log yet is fine; anything else (the file held open
        // without delete sharing, e.g. by an editor or a virus scanner) gets one retry.
        bool moved = MoveFileExW(r.consoleLog.c_str(), r.consolePrevLog.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
        DWORD moveError = moved ? ERROR_SUCCESS : GetLastError();
        if (!moved && moveError != ERROR_FILE_NOT_FOUND && moveError != ERROR_PATH_NOT_FOUND) {
            Sleep(250);
            moved = MoveFileExW(r.consoleLog.c_str(), r.consolePrevLog.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
            moveError = moved ? ERROR_SUCCESS : GetLastError();
        }
        if (!moved && moveError != ERROR_FILE_NOT_FOUND && moveError != ERROR_PATH_NOT_FOUND) {
            warnings.push_back("Can't keep the previous bench console log as " + pathToUtf8(r.consolePrevLog) + ": " +
                               win::errorText(moveError) + ". It is overwritten by this run.");
        }
    }

    // The console log: truncated, inheritable, readable by the launcher while the bench writes.
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    ScopedHandle log(CreateFileW(r.consoleLog.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!log.h) {
        error = "Can't create " + pathToUtf8(r.consoleLog) + ": " + win::errorText(GetLastError());
        return false;
    }

    BenchStartInfo header;
    header.benchExe = r.benchExe;
    header.arguments = r.arguments;
    header.workDir = r.workDir;
    header.manifest = r.manifest;
    header.manifestInfo = info;
    header.mode = r.mode;
    header.loaderDebug = loaderDebug;
    header.dateUtc = utcIso(std::time(nullptr));
    for (const std::string& line : benchConsoleHeader(header)) {
        writeUtf8(log.h, line + "\r\n");
    }
    for (const std::string& w : warnings) {
        writeUtf8(log.h, "# warning: " + w + "\r\n");
    }

    const std::size_t warningsBefore = warnings.size();
    ScopedHandle consoleIn(allocateKeyConsole(r.consoleLog, warnings));
    const bool haveConsole = consoleIn.h != nullptr;
    if (!haveConsole) {
        // The bench reads its keys only from the console on its stdin, so it must never
        // start with redirected handles and no console input: Esc could not reach it and
        // it could not quit cleanly. Start it with its own console and no redirection
        // instead; its keys work, but its output stays in that window this time.
        warnings.push_back("The bench gets its own console window for its keys, so its output is not captured in " +
                           pathToUtf8(r.consoleLog) + " this time; the launcher shows only the header and the exit code.");
    }
    for (std::size_t i = warningsBefore; i < warnings.size(); ++i) {
        writeUtf8(log.h, "# warning: " + warnings[i] + "\r\n");
    }
    if (!haveConsole) {
        writeUtf8(log.h, "# console output: not captured (shown in the bench's own console window)\r\n");
    }

    std::wstring commandLine = win::widen(buildCommandLine(r.benchExe, r.arguments));
    PROCESS_INFORMATION pi{};
    BOOL created = FALSE;
    DWORD createError = 0;
    if (haveConsole) {
        // Inherit exactly these two handles, nothing else the launcher has open.
        HANDLE inheritList[2] = {log.h, consoleIn.h};
        SIZE_T attributeBytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
        std::vector<unsigned char> attributeStorage(attributeBytes);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes)) {
            error = "Can't prepare the bench's handles: " + win::errorText(GetLastError());
            consoleIn.reset();
            FreeConsole();
            return false;
        }
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inheritList, sizeof(inheritList),
                                       nullptr, nullptr)) {
            error = "Can't prepare the bench's handles: " + win::errorText(GetLastError());
            DeleteProcThreadAttributeList(attributes);
            consoleIn.reset();
            FreeConsole();
            return false;
        }

        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = consoleIn.h;
        si.StartupInfo.hStdOutput = log.h;
        si.StartupInfo.hStdError = log.h;
        si.lpAttributeList = attributes;
        // No CREATE_NEW_CONSOLE: the bench shares the console just allocated.
        created = CreateProcessW(r.benchExe.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                                 EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, environment.data(),
                                 r.workDir.c_str(), &si.StartupInfo, &pi);
        createError = created ? 0 : GetLastError();
        DeleteProcThreadAttributeList(attributes);
        consoleIn.reset();
        FreeConsole();  // the bench keeps the console; the launcher never stays attached
    } else {
        // Its own console, standard handles from that console, nothing inherited.
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        created = CreateProcessW(r.benchExe.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                                 CREATE_NEW_CONSOLE | CREATE_UNICODE_ENVIRONMENT, environment.data(), r.workDir.c_str(), &si,
                                 &pi);
        createError = created ? 0 : GetLastError();
    }
    if (!created) {
        writeUtf8(log.h, "# failed to start: " + win::errorText(createError) + "\r\n");
        error = "Can't start " + pathToUtf8(r.benchExe) + ": " + win::errorText(createError);
        return false;
    }
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    processId_ = pi.dwProcessId;
    forceStopped_ = false;
    consoleLog_ = r.consoleLog;
    lastMode_ = r.mode;
    lastStartUnixS_ = static_cast<std::int64_t>(std::time(nullptr));
    lastExit_.clear();
    return true;  // log closes here; the bench holds its own handle
}

bool BenchProcess::sendEscape(std::string& error)
{
    return sendKey('\x1B', error);
}

bool BenchProcess::sendKey(char key, std::string& error)
{
    // For Esc, letters and digits the virtual key code is the upper-case ASCII code.
    const char upper = key >= 'a' && key <= 'z' ? static_cast<char>(key - 'a' + 'A') : key;
    const WORD virtualKey = static_cast<WORD>(upper);
    const std::string name = virtualKey == VK_ESCAPE ? "Esc" : std::string(1, upper);
    poll();
    if (!process_) {
        error = "The launcher has no running bench.";
        return false;
    }
    if (!AttachConsole(processId_)) {
        error = "Can't reach the bench's console: " + win::errorText(GetLastError()) + ". Press " + name + " in its console window.";
        return false;
    }
    bool ok = false;
    {
        ScopedHandle in(CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, 0, nullptr));
        if (in.h) {
            INPUT_RECORD keys[2]{};
            for (int i = 0; i < 2; ++i) {
                keys[i].EventType = KEY_EVENT;
                keys[i].Event.KeyEvent.bKeyDown = i == 0 ? TRUE : FALSE;
                keys[i].Event.KeyEvent.wRepeatCount = 1;
                keys[i].Event.KeyEvent.wVirtualKeyCode = virtualKey;
                keys[i].Event.KeyEvent.wVirtualScanCode = static_cast<WORD>(MapVirtualKeyW(virtualKey, MAPVK_VK_TO_VSC));
                keys[i].Event.KeyEvent.uChar.UnicodeChar = static_cast<WCHAR>(key);
            }
            DWORD written = 0;
            ok = WriteConsoleInputW(in.h, keys, 2, &written) && written == 2;
        }
        if (!ok) {
            error = "Can't send " + name + " to the bench: " + win::errorText(GetLastError()) + ". Press " + name +
                    " in its console window.";
        }
    }
    FreeConsole();
    return ok;
}

bool BenchProcess::forceStop(std::string& error)
{
    poll();
    if (!process_) {
        error = "The launcher has no running bench.";
        return false;
    }
    if (!TerminateProcess(static_cast<HANDLE>(process_), 1)) {
        error = "Can't stop the bench: " + win::errorText(GetLastError());
        return false;
    }
    forceStopped_ = true;
    return true;  // poll() records the exit once the process is gone
}

void BenchProcess::poll()
{
    if (!process_ || WaitForSingleObject(static_cast<HANDLE>(process_), 0) != WAIT_OBJECT_0) {
        return;
    }
    DWORD code = 0;
    GetExitCodeProcess(static_cast<HANDLE>(process_), &code);
    CloseHandle(static_cast<HANDLE>(process_));
    process_ = nullptr;
    char hex[16];
    std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(code));
    lastExit_ = "exit code " + std::to_string(static_cast<long>(static_cast<int>(code))) + " (" + hex + ")";
    if (forceStopped_) {
        lastExit_ += ", force stopped by the launcher";
    }
    appendLine(consoleLog_, "# " + lastExit_);
}

}  // namespace srxr::frontend
