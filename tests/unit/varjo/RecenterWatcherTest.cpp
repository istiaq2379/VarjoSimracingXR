// RecenterWatcher (src/varjo/FrameHook/RecenterWatcher.h) and the file stamp it reads,
// stampFile and systemConfigFile (ConfigFile.h). SR-04, SR-14. Part of UT-15; the
// layer's side is FrameHook.UT15_Recenter* in FrameHookLayerTest.cpp.
// Written from the headers' design, not from the .cpp files: a request is any
// change of the stamp after the watcher was made, or the file appearing when none was
// there; no file, a file going away and one that comes back with the last stamp are not.
// The stamp function is a fake; only the StampFile cases touch the disk, in a temp folder.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "ConfigFile.h"
#include "FrameHookTestSupport.hpp"
#include "RecenterWatcher.h"

namespace
{
using Stamp = std::optional<srxr::FileStamp>;

Stamp stampOf(int64_t modified, uint64_t size = 45) { return srxr::FileStamp{modified, size}; }

// What the stamp function returns: the queued stamps first, then the current one.
class FakeStamp
{
public:
    void set(const Stamp& stamp)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stamp = stamp;
    }
    void queue(const std::vector<Stamp>& stamps)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue = stamps;
    }
    int calls()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_calls;
    }
    srxr::RecenterWatcher::StampFunction function()
    {
        return [this]() -> Stamp {
            std::lock_guard<std::mutex> lock(m_mutex);
            ++m_calls;
            if (m_queue.empty()) return m_stamp;
            const Stamp next = m_queue.front();
            m_queue.erase(m_queue.begin());
            return next;
        };
    }

private:
    std::mutex m_mutex;
    Stamp m_stamp;
    std::vector<Stamp> m_queue;
    int m_calls = 0;
};

class RecenterWatcher : public ::testing::Test
{
protected:
    FakeStamp m_file;
    std::atomic<uint32_t> m_requests{0};
};
}  // namespace

TEST_F(RecenterWatcher, UT15_FilePresentAtCreationIsNoRequest)
{
    m_file.set(stampOf(10));
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);
    EXPECT_EQ(1, m_file.calls()) << "the baseline is read once, at creation";
    for (int i = 0; i < 3; ++i) EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(0u, m_requests.load());
}

TEST_F(RecenterWatcher, UT15_EveryNewStampIsExactlyOneRequest)
{
    m_file.set(stampOf(10, 45));
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);
    // Later, larger, earlier (a clock set back): any change of either value counts.
    const Stamp changes[] = {stampOf(11, 45), stampOf(11, 46), stampOf(5, 46)};
    uint32_t expected = 0;
    for (const Stamp& change : changes) {
        SCOPED_TRACE(expected);
        m_file.set(change);
        EXPECT_TRUE(watcher.poll());
        EXPECT_EQ(++expected, m_requests.load());
        EXPECT_FALSE(watcher.poll());
        EXPECT_FALSE(watcher.poll());
        EXPECT_EQ(expected, m_requests.load());
    }
}

TEST_F(RecenterWatcher, UT15_ChangesBetweenTwoChecksAreOneRequest)
{
    m_file.set(stampOf(10));
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);
    m_file.set(stampOf(11));
    m_file.set(stampOf(12));
    m_file.set(stampOf(13));
    EXPECT_TRUE(watcher.poll());
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(1u, m_requests.load());
}

TEST_F(RecenterWatcher, UT15_MissingFileIsNoRequestAndItsFirstAppearanceIsOne)
{
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);
    for (int i = 0; i < 3; ++i) EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(0u, m_requests.load());
    m_file.set(stampOf(10));
    EXPECT_TRUE(watcher.poll());
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(1u, m_requests.load());
}

TEST_F(RecenterWatcher, UT15_FileThatComesBackCountsOnlyWithANewStamp)
{
    m_file.set(stampOf(10));
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);
    m_file.set(std::nullopt);
    EXPECT_FALSE(watcher.poll());
    EXPECT_FALSE(watcher.poll());
    m_file.set(stampOf(10));  // the stamp of the baseline
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(0u, m_requests.load());

    m_file.set(std::nullopt);
    EXPECT_FALSE(watcher.poll());
    m_file.set(stampOf(20));
    EXPECT_TRUE(watcher.poll());
    EXPECT_EQ(1u, m_requests.load());

    m_file.set(std::nullopt);
    EXPECT_FALSE(watcher.poll());
    m_file.set(stampOf(20));  // the stamp of the last request
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(1u, m_requests.load());
}

TEST_F(RecenterWatcher, UT15_StampChangingDuringACheckWaitsForTheNextAndCountsOnce)
{
    m_file.set(stampOf(10));
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);

    // Being replaced right now: the two reads of one check differ.
    m_file.queue({stampOf(11), stampOf(12)});
    m_file.set(stampOf(12));
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(0u, m_requests.load());
    EXPECT_TRUE(watcher.poll());
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(1u, m_requests.load());

    // Gone at the second read, then there.
    m_file.queue({stampOf(13), std::nullopt});
    m_file.set(stampOf(13));
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(1u, m_requests.load());
    EXPECT_TRUE(watcher.poll());
    EXPECT_FALSE(watcher.poll());
    EXPECT_EQ(2u, m_requests.load());

    // The same while the file appears for the first time.
    FakeStamp absent;
    std::atomic<uint32_t> requests{0};
    srxr::RecenterWatcher second(absent.function(), requests);
    absent.queue({stampOf(1, 0), stampOf(1, 45)});
    absent.set(stampOf(1, 45));
    EXPECT_FALSE(second.poll());
    EXPECT_TRUE(second.poll());
    EXPECT_FALSE(second.poll());
    EXPECT_EQ(1u, requests.load());
}

TEST_F(RecenterWatcher, UT15_ThreadCountsARequestLogsOneLineAndStops)
{
    m_file.set(stampOf(10));
    std::mutex linesMutex;
    std::vector<std::string> lines;
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);
    const auto sink = [&](const std::string& line) {
        std::lock_guard<std::mutex> lock(linesMutex);
        lines.push_back(line);
    };
    std::string error;
    ASSERT_TRUE(watcher.start(1, sink, error)) << error;

    const auto waitFor = [](const std::function<bool()>& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return done();
    };
    // It polls, and the file of before is no request.
    ASSERT_TRUE(waitFor([&]() { return m_file.calls() >= 4; }));
    EXPECT_EQ(0u, m_requests.load());

    m_file.set(stampOf(11));
    ASSERT_TRUE(waitFor([&]() { return m_requests.load() != 0; }));
    const int seen = m_file.calls();
    ASSERT_TRUE(waitFor([&]() { return m_file.calls() >= seen + 3; }));  // more checks, no second count
    watcher.stop();
    EXPECT_EQ(1u, m_requests.load());
    {
        std::lock_guard<std::mutex> lock(linesMutex);
        ASSERT_EQ(1u, lines.size());
        EXPECT_EQ(srxr::RecenterWatcher::requestLine(1), lines[0]);
        EXPECT_NE(std::string::npos, lines[0].find("Recenter request 1 received")) << lines[0];
    }

    // Stopped: no more checks. Stopping again is harmless.
    const int calls = m_file.calls();
    m_file.set(stampOf(12));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    EXPECT_EQ(calls, m_file.calls());
    EXPECT_EQ(1u, m_requests.load());
    watcher.stop();
}

TEST_F(RecenterWatcher, UT15_StopIsSafeWithoutAThreadAndWakesALongPeriod)
{
    srxr::RecenterWatcher watcher(m_file.function(), m_requests);
    watcher.stop();
    watcher.stop();
    std::string error;
    ASSERT_TRUE(watcher.start(600'000, [](const std::string&) {}, error)) << error;
    const auto before = std::chrono::steady_clock::now();
    watcher.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(60)) << "stop must wake the thread, not wait out its period";
}

// ---- The stamp of a real file ------------------------------------------------------

TEST(StampFile, UT15_StampFollowsWriteTimeAndSizeOfARealFile)
{
    srxr_test::TempDir dir;
    const std::filesystem::path file = dir.path() / "recenter.request";
    srxr_test::writeTextFile(file, "request 1\n");
    const Stamp first = srxr::stampFile(file);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(10u, first->size);
    EXPECT_TRUE(first == srxr::stampFile(file)) << "an untouched file keeps its stamp";

    // The same size, written later.
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(2));
    const Stamp later = srxr::stampFile(file);
    ASSERT_TRUE(later.has_value());
    EXPECT_EQ(first->size, later->size);
    EXPECT_GT(later->modified, first->modified);
    EXPECT_TRUE(first != later);

    // Another size, the write time put back.
    const auto time = std::filesystem::last_write_time(file);
    srxr_test::writeTextFile(file, "request 10\n");
    std::filesystem::last_write_time(file, time);
    const Stamp longer = srxr::stampFile(file);
    ASSERT_TRUE(longer.has_value());
    EXPECT_EQ(later->modified, longer->modified);
    EXPECT_EQ(11u, longer->size);
    EXPECT_TRUE(later != longer);

    // An empty file is still a file.
    srxr_test::writeTextFile(file, "");
    const Stamp empty = srxr::stampFile(file);
    ASSERT_TRUE(empty.has_value());
    EXPECT_EQ(0u, empty->size);
}

TEST(StampFile, UT15_MissingFileOrEmptyPathHasNoStamp)
{
    srxr_test::TempDir dir;
    const std::filesystem::path file = dir.path() / "recenter.request";
    EXPECT_FALSE(srxr::stampFile(file).has_value());
    EXPECT_FALSE(srxr::stampFile(dir.path() / "no-folder" / "recenter.request").has_value());
    EXPECT_FALSE(srxr::stampFile(std::filesystem::path()).has_value());
    srxr_test::writeTextFile(file, "x");
    EXPECT_TRUE(srxr::stampFile(file).has_value());
    std::filesystem::remove(file);
    EXPECT_FALSE(srxr::stampFile(file).has_value());
}

#ifdef _WIN32
TEST(StampFile, UT15_SystemFilesAreUnderLocalAppData)
{
    // The variable is changed for this process only and points at a temp folder: the
    // person's own folder is never touched.
    std::string before;
    {
        char* value = nullptr;
        size_t size = 0;
        if (_dupenv_s(&value, &size, "LOCALAPPDATA") == 0 && value != nullptr) before = value;
        std::free(value);
    }
    srxr_test::TempDir dir;
    ASSERT_EQ(0, _putenv_s("LOCALAPPDATA", dir.path().string().c_str()));
    const std::filesystem::path expected = dir.path() / "SimRacingXR" / "config" / "recenter.request";
    EXPECT_EQ(expected.lexically_normal(), srxr::systemConfigFile("recenter.request").lexically_normal());
    const srxr::RecenterFile file = srxr::systemRecenterFile();
    EXPECT_NE(std::string::npos, file.pathForLog.find("recenter.request")) << file.pathForLog;

    ASSERT_EQ(0, _putenv_s("LOCALAPPDATA", ""));  // unset
    EXPECT_TRUE(srxr::systemConfigFile("recenter.request").empty());
    const srxr::RecenterFile none = srxr::systemRecenterFile();
    ASSERT_EQ(0, _putenv_s("LOCALAPPDATA", before.c_str()));
    if (none.stamp) EXPECT_FALSE(none.stamp().has_value());

    ASSERT_TRUE(static_cast<bool>(file.stamp));
    EXPECT_FALSE(file.stamp().has_value());
    std::filesystem::create_directories(expected.parent_path());
    srxr_test::writeTextFile(expected, "x");
    const Stamp stamp = file.stamp();
    ASSERT_TRUE(stamp.has_value());
    EXPECT_EQ(1u, stamp->size);
}
#endif
