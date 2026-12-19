// UT-26 (proposed): LayerLog, the layer's text log until the Logger replaces it (IF-09).
// Written from the design in src/varjo/FrameHook/LayerLog.h (0b4fdda): write() never
// blocks and never allocates, and drops and counts a line when stopped, busy or full;
// writeOutsideFrame() waits for the lock and drops only when stopped or full; a line
// that arrives while stop() runs is written or counted as dropped, never lost; start()
// creates the folder, truncates the file and fails (staying stopped) when the file
// can't be opened; stop() writes every queued line and is safe when stopped or twice;
// longer lines are cut, never split; a queue of 0 lines is treated as 1.
//
// write() may also drop a line when the writer thread holds the lock. So a test that
// needs a line in the file checks droppedLines() around each write, and the file
// checks are made against the lines that were really queued.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "FrameHookTestSupport.hpp"
#include "LayerLog.h"

namespace
{
// Writes until the line is queued (not counted as dropped). False after 1000 tries.
template <typename... Args>
bool writeQueued(srxr::LayerLog& log, const char* format, Args... args)
{
    for (int attempt = 0; attempt < 1000; ++attempt) {
        const uint64_t before = log.droppedLines();
        log.write(format, args...);
        if (log.droppedLines() == before) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

// The numbers n of every "<marker> n;" in the file, in file order.
std::vector<int> numbersAfter(const std::vector<std::string>& lines, const std::string& marker)
{
    std::vector<int> numbers;
    for (const std::string& line : lines) {
        const size_t at = line.find(marker);
        if (at == std::string::npos) continue;
        int n = -1;
        if (std::sscanf(line.c_str() + at + marker.size(), "%d;", &n) == 1) numbers.push_back(n);
    }
    return numbers;
}

// Writes count numbered lines as fast as possible and returns the numbers that were queued.
std::vector<int> burst(srxr::LayerLog& log, int count)
{
    std::vector<int> queued;
    queued.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        const uint64_t before = log.droppedLines();
        log.write("ut26-burst %d;", i);
        if (log.droppedLines() == before) queued.push_back(i);
    }
    return queued;
}

void expectSameNumbers(const std::vector<int>& expected, const std::vector<int>& actual)
{
    EXPECT_EQ(expected.size(), actual.size());
    for (size_t i = 0; i < expected.size() && i < actual.size(); ++i) {
        if (expected[i] != actual[i]) {
            ADD_FAILURE() << "line " << i << ": expected number " << expected[i] << ", found " << actual[i];
            return;
        }
    }
}
}  // namespace

class LayerLog : public ::testing::Test
{
protected:
    std::filesystem::path logPath(const char* name = "layer.log") const { return m_dir.path() / name; }
    srxr_test::TempDir m_dir;
};

TEST_F(LayerLog, UT26_WritesFormattedLinesInOrder)
{
    srxr::LayerLog log(16);
    ASSERT_TRUE(log.start(logPath()));
    EXPECT_TRUE(log.running());
    for (int i = 0; i < 3; ++i) ASSERT_TRUE(writeQueued(log, "ut26 value=%d name=%s;", i, "wheel"));
    log.stop();
    EXPECT_FALSE(log.running());

    const auto lines = srxr_test::readLines(logPath());
    const auto found = srxr_test::linesContaining(lines, "ut26 value=");
    ASSERT_EQ(3u, found.size());
    EXPECT_NE(std::string::npos, found[0].find("ut26 value=0 name=wheel;"));
    EXPECT_NE(std::string::npos, found[1].find("ut26 value=1 name=wheel;"));
    EXPECT_NE(std::string::npos, found[2].find("ut26 value=2 name=wheel;"));
}

TEST_F(LayerLog, UT26_StopWritesEveryQueuedLine)
{
    srxr::LayerLog log(4096);
    ASSERT_TRUE(log.start(logPath()));
    const std::vector<int> queued = burst(log, 2000);
    log.stop();  // straight away, with lines still queued

    ASSERT_FALSE(queued.empty());
    expectSameNumbers(queued, numbersAfter(srxr_test::readLines(logPath()), "ut26-burst "));
}

TEST_F(LayerLog, UT26_WriteOutsideFrameNeverDropsWhileTheQueueHasRoom)
{
    // A full queue's worth of lines, straight after start while the writer drains:
    // waiting for the lock means none is dropped. Repeated to meet a busy writer.
    for (int round = 0; round < 50; ++round) {
        SCOPED_TRACE("round " + std::to_string(round));
        const std::filesystem::path file = logPath(("outside-" + std::to_string(round) + ".log").c_str());
        srxr::LayerLog log(64);
        ASSERT_TRUE(log.start(file));
        for (int i = 0; i < 64; ++i) log.writeOutsideFrame("ut26-outside %d;", i);
        EXPECT_EQ(0u, log.droppedLines());
        log.stop();
        std::vector<int> expected;
        for (int i = 0; i < 64; ++i) expected.push_back(i);
        expectSameNumbers(expected, numbersAfter(srxr_test::readLines(file), "ut26-outside "));
    }
}

TEST_F(LayerLog, UT26_WriteOutsideFrameDropsAndCountsWhenStoppedOrFull)
{
    {
        srxr::LayerLog log(8);
        log.writeOutsideFrame("%s", "ut26 outside before start;");
        EXPECT_EQ(1u, log.droppedLines());
        ASSERT_TRUE(log.start(logPath("stopped.log")));
        log.stop();
        log.writeOutsideFrame("%s", "ut26 outside after stop;");
        EXPECT_EQ(2u, log.droppedLines());
        const auto lines = srxr_test::readLines(logPath("stopped.log"));
        EXPECT_TRUE(srxr_test::linesContaining(lines, "ut26 outside").empty());
    }
    {
        // A burst into a one-line queue fills it; every line is written or counted, never both.
        constexpr int kLines = 100000;
        srxr::LayerLog log(1);
        ASSERT_TRUE(log.start(logPath("full.log")));
        std::vector<int> queued;
        queued.reserve(kLines);
        for (int i = 0; i < kLines; ++i) {
            const uint64_t before = log.droppedLines();
            log.writeOutsideFrame("ut26-burst %d;", i);
            if (log.droppedLines() == before) queued.push_back(i);
        }
        log.stop();
        EXPECT_GT(log.droppedLines(), 0u);
        EXPECT_EQ(static_cast<uint64_t>(kLines), static_cast<uint64_t>(queued.size()) + log.droppedLines());
        expectSameNumbers(queued, numbersAfter(srxr_test::readLines(logPath("full.log")), "ut26-burst "));
    }
}

TEST_F(LayerLog, UT26_LineArrivingDuringStopIsWrittenOrCounted)
{
    // Four threads write without pause, two each way, while the main thread stops the
    // log. A one-line queue lets the writer finish soon after stop() begins, and long
    // lines keep writers busy between their checks, so some lines arrive while the
    // writer exits. Every attempt must end up in the file or in droppedLines().
    const std::string padding(200, 'p');
    for (int cycle = 0; cycle < 500; ++cycle) {
        const std::filesystem::path file = logPath(("race-" + std::to_string(cycle) + ".log").c_str());
        srxr::LayerLog log(1);
        ASSERT_TRUE(log.start(file));
        std::atomic<bool> go{true};
        std::atomic<int> started{0};
        uint64_t attempts[4] = {0, 0, 0, 0};
        const auto producer = [&](int which) {
            started.fetch_add(1);
            uint64_t n = 0;
            while (go.load(std::memory_order_relaxed)) {
                if (which % 2 == 0) {
                    log.write("ut26-race %d %s;", which, padding.c_str());
                } else {
                    log.writeOutsideFrame("ut26-race %d %s;", which, padding.c_str());
                }
                ++n;
            }
            attempts[which] = n;
        };
        std::thread threads[4] = {std::thread(producer, 0), std::thread(producer, 1), std::thread(producer, 2), std::thread(producer, 3)};
        while (started.load() < 4) std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::microseconds(10 + (cycle % 10) * 10));
        log.stop();
        go.store(false);
        for (std::thread& t : threads) t.join();

        const uint64_t tried = attempts[0] + attempts[1] + attempts[2] + attempts[3];
        const size_t written = srxr_test::linesContaining(srxr_test::readLines(file), "ut26-race ").size();
        ASSERT_EQ(tried, static_cast<uint64_t>(written) + log.droppedLines()) << "cycle " << cycle;
    }
}

TEST_F(LayerLog, UT26_DropsAndCountsLinesWhenStopped)
{
    srxr::LayerLog log(8);
    EXPECT_FALSE(log.running());
    EXPECT_EQ(0u, log.droppedLines());

    log.write("ut26 before start;");
    EXPECT_EQ(1u, log.droppedLines());

    ASSERT_TRUE(log.start(logPath()));
    ASSERT_TRUE(writeQueued(log, "%s", "ut26 while running;"));
    log.stop();

    const uint64_t afterStop = log.droppedLines();
    log.write("ut26 after stop;");
    EXPECT_EQ(afterStop + 1, log.droppedLines());

    const auto lines = srxr_test::readLines(logPath());
    EXPECT_EQ(1u, srxr_test::linesContaining(lines, "ut26 while running;").size());
    EXPECT_TRUE(srxr_test::linesContaining(lines, "ut26 before start;").empty());
    EXPECT_TRUE(srxr_test::linesContaining(lines, "ut26 after stop;").empty());
}

TEST_F(LayerLog, UT26_DropsAndCountsLinesWhenQueueFull)
{
    constexpr int kLines = 100000;
    srxr::LayerLog log(1);
    ASSERT_TRUE(log.start(logPath()));
    const std::vector<int> queued = burst(log, kLines);
    log.stop();

    // A one-line queue can't keep up with a burst, so lines are dropped; every line
    // is either in the file or counted as dropped, never both.
    EXPECT_GT(log.droppedLines(), 0u);
    EXPECT_EQ(static_cast<uint64_t>(kLines), static_cast<uint64_t>(queued.size()) + log.droppedLines());
    expectSameNumbers(queued, numbersAfter(srxr_test::readLines(logPath()), "ut26-burst "));
}

TEST_F(LayerLog, UT26_StopIsSafeTwiceAndWhenNeverStarted)
{
    {
        srxr::LayerLog log(4);
        log.stop();
        log.stop();
        EXPECT_FALSE(log.running());
    }
    {
        srxr::LayerLog log(4);
        ASSERT_TRUE(log.start(logPath()));
        ASSERT_TRUE(writeQueued(log, "%s", "ut26 once;"));
        log.stop();
        log.stop();
        EXPECT_FALSE(log.running());
    }
    EXPECT_EQ(1u, srxr_test::linesContaining(srxr_test::readLines(logPath()), "ut26 once;").size());
}

TEST_F(LayerLog, UT26_StartFailsAndStaysStoppedWhenFileCantBeOpened)
{
    const std::filesystem::path blocker = m_dir.path() / "blocker";
    srxr_test::writeTextFile(blocker, "x");
    struct Case {
        const char* what;
        std::filesystem::path file;
    };
    const Case cases[] = {
        {"folder would sit under a file", blocker / "logs" / "layer.log"},
        {"path is a folder", m_dir.path()},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        srxr::LayerLog log(4);
        EXPECT_FALSE(log.start(c.file));
        EXPECT_FALSE(log.running());
        log.write("ut26 nowhere;");
        EXPECT_EQ(1u, log.droppedLines());
        log.stop();
        EXPECT_FALSE(log.running());
    }
}

TEST_F(LayerLog, UT26_StartCreatesFolderAndTruncatesFile)
{
    const std::filesystem::path file = m_dir.path() / "a" / "b" / "layer.log";
    {
        srxr::LayerLog log(4);
        ASSERT_TRUE(log.start(file));
        ASSERT_TRUE(writeQueued(log, "%s", "ut26 first run;"));
        log.stop();
    }
    EXPECT_TRUE(std::filesystem::is_regular_file(file));
    {
        srxr::LayerLog log(4);
        ASSERT_TRUE(log.start(file));
        ASSERT_TRUE(writeQueued(log, "%s", "ut26 second run;"));
        log.stop();
    }
    const auto lines = srxr_test::readLines(file);
    EXPECT_TRUE(srxr_test::linesContaining(lines, "ut26 first run;").empty());
    EXPECT_EQ(1u, srxr_test::linesContaining(lines, "ut26 second run;").size());
}

TEST_F(LayerLog, UT26_RestartsAfterStop)
{
    // The layer keeps one log and starts it again for each new instance.
    srxr::LayerLog log(4);
    ASSERT_TRUE(log.start(logPath("one.log")));
    ASSERT_TRUE(writeQueued(log, "%s", "ut26 run one;"));
    log.stop();
    ASSERT_TRUE(log.start(logPath("two.log")));
    EXPECT_TRUE(log.running());
    ASSERT_TRUE(writeQueued(log, "%s", "ut26 run two;"));
    log.stop();

    const auto one = srxr_test::readLines(logPath("one.log"));
    const auto two = srxr_test::readLines(logPath("two.log"));
    EXPECT_EQ(1u, srxr_test::linesContaining(one, "ut26 run one;").size());
    EXPECT_TRUE(srxr_test::linesContaining(one, "ut26 run two;").empty());
    EXPECT_EQ(1u, srxr_test::linesContaining(two, "ut26 run two;").size());
    EXPECT_TRUE(srxr_test::linesContaining(two, "ut26 run one;").empty());
}

TEST_F(LayerLog, UT26_LongLineIsCutNotSplit)
{
    const std::string longText(1000, 'x');
    srxr::LayerLog log(8);
    ASSERT_TRUE(log.start(logPath()));
    ASSERT_TRUE(writeQueued(log, "ut26-long %s;", longText.c_str()));
    ASSERT_TRUE(writeQueued(log, "%s", "ut26-after;"));
    log.stop();

    const auto lines = srxr_test::readLines(logPath());
    const auto withX = srxr_test::linesContaining(lines, "xxxx");
    ASSERT_EQ(1u, withX.size()) << "the long line was split or lost";
    EXPECT_NE(std::string::npos, withX[0].find("ut26-long x"));
    size_t xs = 0;
    for (char ch : withX[0]) xs += ch == 'x' ? 1 : 0;
    EXPECT_LT(xs, srxr::LayerLog::kLineBytes);
    EXPECT_GT(xs, srxr::LayerLog::kLineBytes / 2);
    const auto after = srxr_test::linesContaining(lines, "ut26-after;");
    ASSERT_EQ(1u, after.size());
    EXPECT_EQ(std::string::npos, after[0].find("xxxx"));
}

TEST_F(LayerLog, UT26_ZeroQueueLinesIsTreatedAsOne)
{
    srxr::LayerLog log(0);
    ASSERT_TRUE(log.start(logPath()));
    EXPECT_TRUE(writeQueued(log, "%s", "ut26 zero queue;"));
    log.stop();
    EXPECT_EQ(1u, srxr_test::linesContaining(srxr_test::readLines(logPath()), "ut26 zero queue;").size());
}

TEST_F(LayerLog, UT26_WriteDoesntAllocate)
{
    const std::string longText(1000, 'y');
    srxr::LayerLog log(256);
    ASSERT_TRUE(log.start(logPath()));

    srxr_test::startCountingAllocations();
    for (int i = 0; i < 100; ++i) log.write("ut26 alloc %d %s %.3f;", i, "wheel", 1.5);
    log.write("ut26 alloc long %s;", longText.c_str());
    const uint64_t whileRunning = srxr_test::stopCountingAllocations();

    log.stop();
    srxr_test::startCountingAllocations();
    for (int i = 0; i < 5; ++i) log.write("ut26 stopped %d;", i);  // the drop path
    const uint64_t whileStopped = srxr_test::stopCountingAllocations();

    EXPECT_EQ(0u, whileRunning);
    EXPECT_EQ(0u, whileStopped);
}
