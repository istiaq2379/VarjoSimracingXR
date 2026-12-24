// UT-15 FrameHook, partly: the launcher's mask switches reach the layer.
//   MaskSwitchWatcher: one check at a time over a fake file, then its thread, then the
//   real file functions in a temporary folder.
//   FrameHookLayer: the state is read when the instance is created, follows changes, goes
//   back to every mask on with the instance, and no failure reaches the game (SR-11).
// Written from the design in MaskSwitchWatcher.h, MaskSwitches.h, FrameHookSettings.h,
// FrameHookLayer.h and src/varjo/README.md (9945871). No headset or runtime.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdlib>
#endif

#include "FakeNextLayer.hpp"
#include "FrameHookLayer.h"
#include "FrameHookTestSupport.hpp"
#include "MaskSwitchWatcher.h"

namespace
{
using srxr::FileStamp;
using srxr::kMaskSwitchButtonBoxOff;
using srxr::kMaskSwitchCabinOff;
using srxr::kMaskSwitchWheelOff;
using srxr::MaskSwitches;
using srxr::MaskSwitchesFile;
using srxr::MaskSwitchesRead;
using srxr::MaskSwitchWatcher;
using Status = srxr::MaskSwitchesRead::Status;

using Lines = std::vector<std::string>;

const char* const kPath = "fake/mask-switches.cfg";
const char* const kAllOn = "cabin on, wheel on, button box on";
const char* const kCabinOff = "cabin off, wheel on, button box on";
const char* const kWheelOff = "cabin on, wheel off, button box on";

// The switches file in memory. Safe to change while a watcher thread reads it.
class FakeFile
{
public:
    // The file as the launcher leaves it: new text and a stamp never used before.
    void write(const std::string& text)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_text = text;
        m_stamp = nextStamp(text);
        m_status = Status::Ok;
    }
    void remove()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status = Status::Missing;
    }
    // There, but it can't be read now. stampWorks: whether its stamp still can.
    void lockOut(bool stampWorks)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status = Status::Unreadable;
        m_stampWorks = stampWorks;
    }
    // Back as it was before remove or lockOut, stamp included.
    void restore()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_status = Status::Ok;
    }
    // The launcher replaces the file during the next read: that read still gets the old
    // text, and the stamp taken after it is the new file's.
    void replaceDuringNextRead(const std::string& text)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingText = text;
    }
    int reads() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_reads;
    }

    MaskSwitchesFile functions()
    {
        MaskSwitchesFile file;
        file.pathForLog = kPath;
        file.stamp = [this]() { return stamp(); };
        file.read = [this]() { return read(); };
        return file;
    }

private:
    FileStamp nextStamp(const std::string& text) { return FileStamp{++m_writes, static_cast<uint64_t>(text.size())}; }

    std::optional<FileStamp> stamp() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_status == Status::Missing || (m_status == Status::Unreadable && !m_stampWorks)) return std::nullopt;
        return m_stamp;
    }
    MaskSwitchesRead read()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ++m_reads;
        MaskSwitchesRead out;
        out.status = m_status;
        if (m_status == Status::Ok) out.text = m_text;
        if (m_pendingText.has_value()) {
            m_text = *m_pendingText;
            m_stamp = nextStamp(m_text);
            m_pendingText.reset();
        }
        return out;
    }

    mutable std::mutex m_mutex;
    Status m_status = Status::Missing;
    bool m_stampWorks = true;
    std::string m_text;
    FileStamp m_stamp;
    int64_t m_writes = 0;
    std::optional<std::string> m_pendingText;
    int m_reads = 0;
};

testing::AssertionResult isStateLine(const std::string& line, const char* state)
{
    if (line.find("Mask switches: ") != std::string::npos && line.find(state) != std::string::npos) return testing::AssertionSuccess();
    return testing::AssertionFailure() << "\"" << line << "\" doesn't give the state \"" << state << "\"";
}

testing::AssertionResult onlyStateLine(const Lines& lines, const char* state)
{
    if (lines.size() != 1) return testing::AssertionFailure() << lines.size() << " lines instead of 1";
    return isStateLine(lines[0], state);
}

// Waits for another thread, never for a fixed time. False after 10 s.
bool eventually(const std::function<bool()>& condition)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// A watcher over a fake file, polled by the test itself.
class MaskSwitchWatcherPoll : public ::testing::Test
{
protected:
    uint32_t packed() const { return m_packed.load(); }

    FakeFile m_file;
    std::atomic<uint32_t> m_packed{0};
    MaskSwitchWatcher m_watcher{m_file.functions(), m_packed};
};
}  // namespace

// ---------------------------------------------------------------------------------
// One check at a time

TEST_F(MaskSwitchWatcherPoll, UT15_ReadsNothingBeforeTheFirstPoll)
{
    EXPECT_EQ(0, m_file.reads());
    EXPECT_EQ(0u, packed());
}

TEST_F(MaskSwitchWatcherPoll, UT15_FirstPollReadsTheFileAndNamesIt)
{
    m_file.write("cabin = off\nbutton_box = off\n");
    const Lines lines = m_watcher.poll();
    ASSERT_TRUE(onlyStateLine(lines, "cabin off, wheel on, button box off"));
    EXPECT_NE(std::string::npos, lines[0].find(kPath));
    EXPECT_EQ(kMaskSwitchCabinOff | kMaskSwitchButtonBoxOff, packed());
}

TEST_F(MaskSwitchWatcherPoll, UT15_FirstPollLogsTheStateEvenWhenEveryMaskIsOn)
{
    m_file.write("cabin = on\nwheel = on\nbutton_box = on\n");
    EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kAllOn));
    EXPECT_EQ(0u, packed());
}

TEST_F(MaskSwitchWatcherPoll, UT15_FirstPollWithoutAFileIsEveryMaskOn)
{
    const Lines lines = m_watcher.poll();
    ASSERT_TRUE(onlyStateLine(lines, kAllOn));
    EXPECT_NE(std::string::npos, lines[0].find(kPath));
    EXPECT_EQ(0u, packed());

    // Still no file: nothing more to say.
    for (int i = 0; i < 4; ++i) EXPECT_TRUE(m_watcher.poll().empty());

    // The launcher writes its first file.
    m_file.write("wheel = off\n");
    EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kWheelOff));
    EXPECT_EQ(kMaskSwitchWheelOff, packed());
}

TEST(MaskSwitchWatcherStart, UT15_FirstPollOfAnUnreadableFileIsEveryMaskOnAndTriesAgain)
{
    for (const bool stampWorks : {true, false}) {
        SCOPED_TRACE(stampWorks ? "the stamp works" : "no stamp either");
        FakeFile file;
        std::atomic<uint32_t> packed{0};
        MaskSwitchWatcher watcher(file.functions(), packed);
        file.write("cabin = off\n");
        file.lockOut(stampWorks);
        EXPECT_TRUE(onlyStateLine(watcher.poll(), kAllOn));
        EXPECT_EQ(0u, packed.load());

        // Readable again with the same stamp: the next check reads it.
        file.restore();
        EXPECT_TRUE(onlyStateLine(watcher.poll(), kCabinOff));
        EXPECT_EQ(kMaskSwitchCabinOff, packed.load());
    }
}

TEST_F(MaskSwitchWatcherPoll, UT15_AChangeIsPublishedAndLoggedOnce)
{
    m_file.write("cabin = off\n");
    m_watcher.poll();

    m_file.write("wheel = off\n");
    EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kWheelOff));
    EXPECT_EQ(kMaskSwitchWheelOff, packed());

    const int reads = m_file.reads();
    for (int i = 0; i < 3; ++i) EXPECT_TRUE(m_watcher.poll().empty());
    EXPECT_EQ(kMaskSwitchWheelOff, packed());
    EXPECT_EQ(reads, m_file.reads()) << "an unchanged stamp needs no read";
}

TEST_F(MaskSwitchWatcherPoll, UT15_SameSwitchesWithANewStampLogNothing)
{
    m_file.write("cabin = off\n");
    m_watcher.poll();
    m_file.write("cabin = off\n");
    EXPECT_TRUE(m_watcher.poll().empty());
    m_file.write("# the same switches in other words\ncabin = off\nwheel = on\n");
    EXPECT_TRUE(m_watcher.poll().empty());
    EXPECT_EQ(kMaskSwitchCabinOff, packed());
}

TEST_F(MaskSwitchWatcherPoll, UT15_AFileReplacedDuringTheReadIsLeftToTheNextCheck)
{
    m_file.write("cabin = off\n");
    m_watcher.poll();

    m_file.write("button_box = off\n");
    m_file.replaceDuringNextRead("wheel = off\n");
    EXPECT_TRUE(m_watcher.poll().empty());
    EXPECT_EQ(kMaskSwitchCabinOff, packed()) << "the last state stays";

    EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kWheelOff));
    EXPECT_EQ(kMaskSwitchWheelOff, packed());
}

TEST_F(MaskSwitchWatcherPoll, UT15_AnUnreadableFileKeepsTheLastState)
{
    for (const bool stampWorks : {true, false}) {
        SCOPED_TRACE(stampWorks ? "the stamp works" : "no stamp either");
        m_file.write("cabin = off\n");
        m_watcher.poll();
        ASSERT_EQ(kMaskSwitchCabinOff, packed());

        // For more checks than a missing file gets.
        m_file.write("wheel = off\n");
        m_file.lockOut(stampWorks);
        for (uint32_t i = 0; i < MaskSwitchWatcher::kChecksUntilGone + 3; ++i) {
            EXPECT_TRUE(m_watcher.poll().empty());
            EXPECT_EQ(kMaskSwitchCabinOff, packed());
        }

        m_file.restore();
        EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kWheelOff));
        EXPECT_EQ(kMaskSwitchWheelOff, packed());
    }
}

TEST_F(MaskSwitchWatcherPoll, UT15_ARemovedFileNeedsEveryCheckInARow)
{
    m_file.write("cabin = off\n");
    m_watcher.poll();

    m_file.remove();
    for (uint32_t i = 1; i < MaskSwitchWatcher::kChecksUntilGone; ++i) {
        EXPECT_TRUE(m_watcher.poll().empty());
        EXPECT_EQ(kMaskSwitchCabinOff, packed());
    }
    EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kAllOn));
    EXPECT_EQ(0u, packed());
    for (int i = 0; i < 3; ++i) EXPECT_TRUE(m_watcher.poll().empty());

    // Back with the stamp it had: read again, since its switches no longer count.
    m_file.restore();
    EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kCabinOff));
    EXPECT_EQ(kMaskSwitchCabinOff, packed());
}

TEST_F(MaskSwitchWatcherPoll, UT15_AFileMissingForAMomentKeepsItsSwitches)
{
    m_file.write("cabin = off\n");
    m_watcher.poll();

    // Between the missing checks the file is there once, or there but unreadable.
    for (const bool readable : {true, false}) {
        SCOPED_TRACE(readable ? "there in between" : "unreadable in between");
        for (int round = 0; round < 3; ++round) {
            m_file.remove();
            for (uint32_t i = 1; i < MaskSwitchWatcher::kChecksUntilGone; ++i) EXPECT_TRUE(m_watcher.poll().empty());
            if (readable) {
                m_file.restore();
            } else {
                m_file.lockOut(false);
            }
            EXPECT_TRUE(m_watcher.poll().empty());
            EXPECT_EQ(kMaskSwitchCabinOff, packed());
        }
    }
}

TEST_F(MaskSwitchWatcherPoll, UT15_ARefusedFileKeepsTheLastStateAndWarnsOnce)
{
    m_file.write("cabin = off\n");
    m_watcher.poll();

    const std::string tooLarge = "wheel = off\n" + std::string(srxr::kMaskSwitchesMaxBytes, '#');
    m_file.write(tooLarge);
    EXPECT_EQ(srxr::parseMaskSwitches(tooLarge).warnings, m_watcher.poll());
    EXPECT_EQ(kMaskSwitchCabinOff, packed());
    EXPECT_TRUE(m_watcher.poll().empty()) << "the same refused file is not warned about again";

    m_file.write("wheel = off\n");
    EXPECT_TRUE(onlyStateLine(m_watcher.poll(), kWheelOff));
    EXPECT_EQ(kMaskSwitchWheelOff, packed());
}

TEST_F(MaskSwitchWatcherPoll, UT15_ParserWarningsAreReturnedForEachFileRead)
{
    const std::string text = "cabin = off\nseat = off\nwheel = maybe\n";
    const Lines warnings = srxr::parseMaskSwitches(text).warnings;
    ASSERT_EQ(2u, warnings.size());

    m_file.write(text);
    const Lines first = m_watcher.poll();
    ASSERT_EQ(3u, first.size());
    EXPECT_TRUE(isStateLine(first[0], kCabinOff));
    EXPECT_EQ(warnings, Lines(first.begin() + 1, first.end()));
    EXPECT_TRUE(m_watcher.poll().empty());

    // Written again: the state didn't change, so only the warnings come.
    m_file.write(text);
    EXPECT_EQ(warnings, m_watcher.poll());
    EXPECT_EQ(kMaskSwitchCabinOff, packed());
}

// ---------------------------------------------------------------------------------
// The thread

TEST(MaskSwitchWatcherThread, UT15_PollsUntilStopped)
{
    FakeFile file;
    file.write("cabin = off\n");
    std::atomic<uint32_t> packed{0};
    std::mutex linesMutex;
    Lines lines;
    const auto lineCount = [&]() {
        std::lock_guard<std::mutex> lock(linesMutex);
        return lines.size();
    };
    const auto sink = [&](const std::string& line) {
        std::lock_guard<std::mutex> lock(linesMutex);
        lines.push_back(line);
    };

    MaskSwitchWatcher watcher(file.functions(), packed);
    std::string error;
    ASSERT_TRUE(watcher.start(1, sink, error)) << error;
    ASSERT_TRUE(eventually([&]() { return lineCount() == 1; }));
    EXPECT_EQ(kMaskSwitchCabinOff, packed.load());
    file.write("wheel = off\n");
    ASSERT_TRUE(eventually([&]() { return lineCount() == 2; }));
    EXPECT_EQ(kMaskSwitchWheelOff, packed.load());

    watcher.stop();
    EXPECT_TRUE(isStateLine(lines[0], kCabinOff));
    EXPECT_TRUE(isStateLine(lines[1], kWheelOff));

    // Joined: a change after stop is seen by nobody.
    const int reads = file.reads();
    file.write("button_box = off\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(reads, file.reads());
    EXPECT_EQ(2u, lines.size());
    EXPECT_EQ(kMaskSwitchWheelOff, packed.load());
}

TEST(MaskSwitchWatcherThread, UT15_StopWakesALongWaitAndIsSafeTwice)
{
    FakeFile file;
    std::atomic<uint32_t> packed{0};
    MaskSwitchWatcher watcher(file.functions(), packed);
    watcher.stop();  // not started yet

    std::string error;
    ASSERT_TRUE(watcher.start(60'000, [](const std::string&) {}, error)) << error;
    const auto before = std::chrono::steady_clock::now();
    watcher.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(10)) << "stop waited for the period";
    watcher.stop();
}

TEST(MaskSwitchWatcherThread, UT15_DestructorStopsTheThread)
{
    FakeFile file;
    std::atomic<uint32_t> packed{0};
    {
        MaskSwitchWatcher watcher(file.functions(), packed);
        std::string error;
        ASSERT_TRUE(watcher.start(1, [](const std::string&) {}, error)) << error;
        ASSERT_TRUE(eventually([&]() { return file.reads() > 0; }));
    }
    const int reads = file.reads();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(reads, file.reads());
}

TEST(MaskSwitchWatcherThread, UT15_PeriodZeroFailsWithACause)
{
    FakeFile file;
    std::atomic<uint32_t> packed{0};
    MaskSwitchWatcher watcher(file.functions(), packed);
    std::string error;
    EXPECT_FALSE(watcher.start(0, [](const std::string&) {}, error));
    EXPECT_FALSE(error.empty());
    watcher.stop();
    EXPECT_EQ(0, file.reads());
}

// ---------------------------------------------------------------------------------
// The real file: %LOCALAPPDATA%\SimRacingXR\config\mask-switches.cfg

#if defined(_WIN32)
namespace
{
// LOCALAPPDATA for this process only, put back when the object goes. value nullptr: unset.
class LocalAppData
{
public:
    explicit LocalAppData(const wchar_t* value)
    {
        wchar_t* old = nullptr;
        size_t length = 0;
        if (_wdupenv_s(&old, &length, L"LOCALAPPDATA") == 0 && old != nullptr) {
            m_old = old;
            std::free(old);
        }
        _wputenv_s(L"LOCALAPPDATA", value != nullptr ? value : L"");  // an empty value removes it
    }
    ~LocalAppData() { _wputenv_s(L"LOCALAPPDATA", m_old.c_str()); }
    LocalAppData(const LocalAppData&) = delete;
    LocalAppData& operator=(const LocalAppData&) = delete;

private:
    std::wstring m_old;
};
}  // namespace

TEST(MaskSwitchesSystemFile, UT15_ReadsTheLaunchersFile)
{
    srxr_test::TempDir dir;
    const LocalAppData redirect(dir.path().c_str());
    const std::filesystem::path path = dir.path() / "SimRacingXR" / "config" / "mask-switches.cfg";

    const MaskSwitchesFile file = srxr::systemMaskSwitchesFile();
    ASSERT_TRUE(file.stamp && file.read);
    EXPECT_NE(std::string::npos, file.pathForLog.find("mask-switches.cfg"));

    // No folder, then a folder without the file.
    EXPECT_FALSE(file.stamp().has_value());
    EXPECT_EQ(Status::Missing, file.read().status);
    std::filesystem::create_directories(path.parent_path());
    EXPECT_FALSE(file.stamp().has_value());
    EXPECT_EQ(Status::Missing, file.read().status);

    // The bytes come back as they are.
    const std::string text = "cabin = off\r\nwheel = on\r\n";
    srxr_test::writeTextFile(path, text);
    MaskSwitchesRead read = file.read();
    EXPECT_EQ(Status::Ok, read.status);
    EXPECT_EQ(text, read.text);
    const std::optional<FileStamp> stamp = file.stamp();
    ASSERT_TRUE(stamp.has_value());
    EXPECT_EQ(text.size(), stamp->size);
    EXPECT_TRUE(file.stamp() == stamp);

    // An empty file is there, not missing.
    srxr_test::writeTextFile(path, "");
    read = file.read();
    EXPECT_EQ(Status::Ok, read.status);
    EXPECT_TRUE(read.text.empty());
    EXPECT_TRUE(file.stamp() != stamp);

    // The largest file comes whole; of a larger one, enough to see that it is.
    srxr_test::writeTextFile(path, std::string(srxr::kMaskSwitchesMaxBytes, '#'));
    EXPECT_EQ(srxr::kMaskSwitchesMaxBytes, file.read().text.size());
    srxr_test::writeTextFile(path, std::string(srxr::kMaskSwitchesMaxBytes * 3, '#'));
    read = file.read();
    EXPECT_EQ(Status::Ok, read.status);
    EXPECT_EQ(srxr::kMaskSwitchesMaxBytes + 1, read.text.size());
}

TEST(MaskSwitchesSystemFile, UT15_AFileHeldByAnotherProgramIsUnreadableNotMissing)
{
    srxr_test::TempDir dir;
    const LocalAppData redirect(dir.path().c_str());
    const std::filesystem::path path = dir.path() / "SimRacingXR" / "config" / "mask-switches.cfg";
    std::filesystem::create_directories(path.parent_path());
    srxr_test::writeTextFile(path, "cabin = off\n");
    const MaskSwitchesFile file = srxr::systemMaskSwitchesFile();

    const HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(INVALID_HANDLE_VALUE, held);
    const Status whileHeld = file.read().status;
    CloseHandle(held);
    EXPECT_EQ(Status::Unreadable, whileHeld);
    EXPECT_EQ(Status::Ok, file.read().status);
}

TEST(MaskSwitchesSystemFile, UT15_TheLauncherCanReplaceTheFileWhileItIsBeingRead)
{
    srxr_test::TempDir dir;
    const LocalAppData redirect(dir.path().c_str());
    const std::filesystem::path path = dir.path() / "SimRacingXR" / "config" / "mask-switches.cfg";
    std::filesystem::create_directories(path.parent_path());
    srxr_test::writeTextFile(path, "cabin = off\n");
    const MaskSwitchesFile file = srxr::systemMaskSwitchesFile();

    // Reads far more often than the layer's, against the launcher's way of writing: a new file
    // renamed over the old one, tried 3 times 10 ms apart (WinUtil's replaceFile), since
    // Windows refuses it while the file is open.
    std::atomic<bool> done{false};
    std::atomic<int> reads{0};
    std::thread reader([&]() {
        while (!done.load()) {
            file.stamp();
            file.read();
            reads.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    const bool started = eventually([&]() { return reads.load() > 0; });
    int failed = 0;
    std::string firstError;
    const std::filesystem::path next = path.parent_path() / "mask-switches.cfg.tmp";
    for (int i = 0; i < 100; ++i) {
        srxr_test::writeTextFile(next, i % 2 == 0 ? "wheel = off\n" : "cabin = off\n");
        std::error_code error;
        for (int attempt = 1; attempt <= 3; ++attempt) {
            std::filesystem::rename(next, path, error);
            if (!error || attempt == 3) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (error && failed++ == 0) firstError = error.message();
    }
    done.store(true);
    reader.join();
    EXPECT_TRUE(started);
    EXPECT_EQ(0, failed) << "first error: " << firstError;
}

TEST(MaskSwitchesSystemFile, UT15_WithoutLocalAppDataTheFileIsMissing)
{
    const LocalAppData unset(nullptr);
    const MaskSwitchesFile file = srxr::systemMaskSwitchesFile();
    ASSERT_TRUE(file.stamp && file.read);
    EXPECT_FALSE(file.stamp().has_value());
    EXPECT_EQ(Status::Missing, file.read().status);
}
#else
TEST(MaskSwitchesSystemFile, UT15_OnOtherPlatformsTheFileIsMissing)
{
    const MaskSwitchesFile file = srxr::systemMaskSwitchesFile();
    ASSERT_TRUE(file.stamp && file.read);
    EXPECT_FALSE(file.stamp().has_value());
    EXPECT_EQ(Status::Missing, file.read().status);
}
#endif

// ---------------------------------------------------------------------------------
// The layer

namespace
{
const MaskSwitches kEveryMaskOn{true, true, true};

class FrameHookMaskSwitches : public ::testing::Test
{
protected:
    void SetUp() override
    {
        srxr_test::resetFakeNext();
        srxr_test::setFakeClock(5'000'000'000, 1'000);

        m_next.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
        m_next.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
        m_next.structSize = sizeof(XrApiLayerNextInfo);
        std::snprintf(m_next.layerName, XR_MAX_API_LAYER_NAME_SIZE, "%s", SRXR_LAYER_NAME);
        m_next.nextGetInstanceProcAddr = &srxr_test::fakeNextGetInstanceProcAddr;
        m_next.nextCreateApiLayerInstance = &srxr_test::fakeNextCreateApiLayerInstance;
        m_layerInfo.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
        m_layerInfo.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
        m_layerInfo.structSize = sizeof(XrApiLayerCreateInfo);
        m_layerInfo.nextInfo = &m_next;

        m_settings.logFile = m_dir.path() / "layer.log";
        m_settings.logQueueLines = 64;
        m_settings.timingWindowNs = 100'000'000;
        m_settings.timingCapacityFrames = 64;
        m_settings.maskSwitchesFile = [this]() {
            ++m_fileAsked;
            return m_file.functions();
        };
        m_settings.maskSwitchPollMs = 1;
        m_settings.maskSwitchThread = false;
    }

    std::unique_ptr<srxr::FrameHookLayer> makeLayer() const
    {
        return std::make_unique<srxr::FrameHookLayer>(SRXR_LAYER_NAME, m_settings, &srxr_test::fakeClockNs);
    }

    // As the loader does it; also checks the game's result and handle.
    XrInstance create(srxr::FrameHookLayer& layer) const
    {
        XrInstanceCreateInfo game{};
        game.type = XR_TYPE_INSTANCE_CREATE_INFO;
        std::snprintf(game.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "%s", "UT fake game");
        game.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
        XrInstance instance = XR_NULL_HANDLE;
        EXPECT_EQ(XR_SUCCESS, layer.createApiLayerInstance(&game, &m_layerInfo, &instance));
        EXPECT_TRUE(instance != XR_NULL_HANDLE);
        EXPECT_EQ(srxr_test::fakeNext().lastCreatedInstance, instance);
        return instance;
    }

    // The mask switch lines of the log. Complete only after the instance is destroyed.
    Lines loggedStates() const { return srxr_test::linesContaining(srxr_test::readLines(m_settings.logFile), "Mask switches: "); }

    srxr_test::TempDir m_dir;
    FakeFile m_file;
    int m_fileAsked = 0;
    srxr::FrameHookSettings m_settings;
    XrApiLayerNextInfo m_next{};
    XrApiLayerCreateInfo m_layerInfo{};
};
}  // namespace

TEST_F(FrameHookMaskSwitches, UT15_StateIsReadAtInstanceCreationFollowedAndLogged)
{
    m_file.write("cabin = off\n");
    auto layer = makeLayer();
    EXPECT_EQ(0, m_file.reads());
    EXPECT_TRUE(layer->maskSwitches() == kEveryMaskOn);
    layer->pollMaskSwitches();  // no instance: does nothing
    EXPECT_EQ(0, m_file.reads());

    const XrInstance instance = create(*layer);
    EXPECT_EQ(1, m_fileAsked);
    EXPECT_TRUE(layer->maskSwitches() == (MaskSwitches{false, true, true})) << "known before the first frame";

    m_file.write("wheel = off\nbutton_box = off\n");
    layer->pollMaskSwitches();
    EXPECT_TRUE(layer->maskSwitches() == (MaskSwitches{true, false, false}));
    layer->pollMaskSwitches();

    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(instance));
    const Lines states = loggedStates();
    ASSERT_EQ(2u, states.size());
    EXPECT_TRUE(isStateLine(states[0], kCabinOff));
    EXPECT_TRUE(isStateLine(states[1], "cabin on, wheel off, button box off"));
}

TEST_F(FrameHookMaskSwitches, UT15_WarningsReachTheLog)
{
    const std::string text = "seat = off\n";
    m_file.write(text);
    const Lines warnings = srxr::parseMaskSwitches(text).warnings;
    ASSERT_EQ(1u, warnings.size());
    auto layer = makeLayer();
    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(create(*layer)));
    EXPECT_EQ(1u, srxr_test::linesContaining(srxr_test::readLines(m_settings.logFile), warnings[0]).size());
}

TEST_F(FrameHookMaskSwitches, UT15_EveryMaskIsOnAgainAfterDestroyAndTheNextInstanceReadsAfresh)
{
    m_file.write("cabin = off\n");
    auto layer = makeLayer();
    const XrInstance first = create(*layer);
    ASSERT_TRUE(layer->maskSwitches() == (MaskSwitches{false, true, true}));
    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(first));
    EXPECT_TRUE(layer->maskSwitches() == kEveryMaskOn);

    const int reads = m_file.reads();
    layer->pollMaskSwitches();
    EXPECT_EQ(reads, m_file.reads());
    EXPECT_TRUE(layer->maskSwitches() == kEveryMaskOn);

    // The same file, unchanged: a new instance still reads it.
    const XrInstance second = create(*layer);
    EXPECT_EQ(2, m_fileAsked);
    EXPECT_TRUE(layer->maskSwitches() == (MaskSwitches{false, true, true}));
    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(second));
    const Lines states = loggedStates();  // the log starts again with each instance
    ASSERT_EQ(1u, states.size());
    EXPECT_TRUE(isStateLine(states[0], kCabinOff));

    // And one changed while no instance was there.
    m_file.write("wheel = off\n");
    const XrInstance third = create(*layer);
    EXPECT_TRUE(layer->maskSwitches() == (MaskSwitches{true, false, true}));
    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(third));
}

TEST_F(FrameHookMaskSwitches, UT15_ItsThreadFollowsAChangeAndEndsWithTheInstance)
{
    m_settings.maskSwitchThread = true;
    m_file.write("cabin = off\n");
    auto layer = makeLayer();
    const XrInstance instance = create(*layer);
    EXPECT_TRUE(layer->maskSwitches() == (MaskSwitches{false, true, true}));
    m_file.write("wheel = off\n");
    EXPECT_TRUE(eventually([&]() { return layer->maskSwitches() == MaskSwitches{true, false, true}; }));

    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(instance));
    const int reads = m_file.reads();
    m_file.write("button_box = off\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(reads, m_file.reads());
    EXPECT_TRUE(layer->maskSwitches() == kEveryMaskOn);
}

TEST_F(FrameHookMaskSwitches, UT15_WhenTheDllCannotBeKeptLoadedTheSwitchesAreReadOnceWithoutAThread)
{
    m_settings.maskSwitchThread = true;
    m_settings.pinModule = []() noexcept { return false; };
    m_file.write("cabin = off\n");
    auto layer = makeLayer();
    const XrInstance instance = create(*layer);
    const int reads = m_file.reads();
    m_file.write("wheel = off\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(reads, m_file.reads());
    EXPECT_TRUE(layer->maskSwitches() == (MaskSwitches{false, true, true}));

    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(instance));
    EXPECT_EQ(1u, srxr_test::linesContaining(srxr_test::readLines(m_settings.logFile), "can't be kept loaded").size());
}

TEST_F(FrameHookMaskSwitches, UT15_SwitchedOffOrIncompleteSettingsMeanEveryMaskOn)
{
    m_file.write("cabin = off\n");
    MaskSwitchesFile noStamp = m_file.functions();
    noStamp.stamp = nullptr;
    MaskSwitchesFile noRead = m_file.functions();
    noRead.read = nullptr;
    const srxr::FrameHookSettings good = m_settings;
    for (int i = 0; i < 4; ++i) {
        const char* const names[] = {"poll period 0", "no file setting", "no stamp function", "no read function"};
        SCOPED_TRACE(names[i]);
        m_settings = good;
        if (i == 0) m_settings.maskSwitchPollMs = 0;
        if (i == 1) m_settings.maskSwitchesFile = nullptr;
        if (i == 2) m_settings.maskSwitchesFile = [&]() { return noStamp; };
        if (i == 3) m_settings.maskSwitchesFile = [&]() { return noRead; };
        auto layer = makeLayer();
        const XrInstance instance = create(*layer);
        layer->pollMaskSwitches();
        EXPECT_TRUE(layer->maskSwitches() == kEveryMaskOn);
        EXPECT_EQ(0, m_file.reads());
        EXPECT_EQ(0u, layer->caughtExceptions());
        EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(instance));
    }
}

TEST_F(FrameHookMaskSwitches, UT15_AFailingSwitchesFileCostsOnlyTheSwitches)
{
    m_file.write("cabin = off\n");
    for (const bool settingThrows : {true, false}) {
        SCOPED_TRACE(settingThrows ? "maskSwitchesFile throws" : "its read function throws");
        m_settings.maskSwitchesFile = [this, settingThrows]() {
            if (settingThrows) throw std::runtime_error("no switches file");
            MaskSwitchesFile file = m_file.functions();
            file.read = []() -> MaskSwitchesRead { throw std::runtime_error("read threw"); };
            return file;
        };
        std::optional<FileStamp> request;
        m_settings.recenterFile = [&request]() {
            srxr::RecenterFile file;
            file.pathForLog = "fake/recenter.request";
            file.stamp = [&request]() { return request; };
            return file;
        };
        m_settings.recenterPollMs = 1;
        m_settings.recenterThread = false;

        auto layer = makeLayer();
        const XrInstance instance = create(*layer);
        EXPECT_TRUE(layer->log().running()) << "the layer still times this instance";
        EXPECT_TRUE(layer->maskSwitches() == kEveryMaskOn);

        request = FileStamp{1, 1};
        layer->pollRecenter();
        EXPECT_EQ(1u, layer->recenterRequests());
        EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(instance));
    }
}

TEST_F(FrameHookMaskSwitches, UT15_ReadingTheSwitchesDoesNotAllocate)
{
    m_file.write("cabin = off\nbutton_box = off\n");
    auto layer = makeLayer();
    const XrInstance instance = create(*layer);
    int wrong = 0;
    srxr_test::startCountingAllocations();
    for (int i = 0; i < 1000; ++i) {
        const MaskSwitches now = layer->maskSwitches();
        if (now.cabin || !now.wheel || now.buttonBox) ++wrong;
    }
    const uint64_t allocations = srxr_test::stopCountingAllocations();
    EXPECT_EQ(0u, allocations);
    EXPECT_EQ(0, wrong);
    EXPECT_EQ(XR_SUCCESS, layer->destroyInstance(instance));
}
