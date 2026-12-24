// UT-31 LauncherLogic, the state behind the launcher's mask switches (SR-01, SR-11, IF-08):
// - MaskSwitchStore: reading mask-switches.cfg and switching one group in it;
// - readTextFileUpTo, the reader the store gets.
// Written from MaskSwitchStore.h, FileAccess.h and the launcher's README (b41d912). Real
// files in a temporary folder; failures are injected through the store's seams.

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include <fstream>
#include <sstream>

#include "FileAccess.h"
#include "MaskSwitchFile.h"
#include "MaskSwitchStore.h"

namespace fs = std::filesystem;
using namespace srxr::frontend::maskswitch;
using srxr::frontend::FileState;
using srxr::frontend::readTextFileUpTo;

namespace {

const MaskSwitches kEveryMaskOn{true, true, true};
const MaskSwitches kCabinOff{false, true, true};
const MaskSwitches kWheelOff{true, false, true};
const MaskSwitches kCabinAndWheelOff{false, false, true};

// A fresh folder under the system temp folder, removed after the test. The names differ
// between test processes, which ctest runs in parallel.
class TempFolder : public ::testing::Test
{
protected:
    void SetUp() override
    {
        static std::atomic<unsigned> counter{0};
        std::random_device random;
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        m_dir = fs::temp_directory_path() / "srxr-unit" /
                ("m" + std::to_string(ticks) + "-" + std::to_string(random()) + "-" + std::to_string(counter.fetch_add(1)));
        fs::create_directories(m_dir);
    }
    void TearDown() override
    {
        std::error_code ignored;
        fs::remove_all(m_dir, ignored);
    }

    static void write(const fs::path& file, const std::string& text)
    {
        fs::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
    }
    static std::string contents(const fs::path& file)
    {
        std::ifstream in(file, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    fs::path m_dir;
};

class MaskSwitchStoreFile : public TempFolder
{
protected:
    void SetUp() override
    {
        TempFolder::SetUp();
        m_file = switchesFilePath(m_dir);
    }

    MaskSwitchStore makeStore()
    {
        return MaskSwitchStore(
            m_file,
            [this](const fs::path& file) {
                if (m_states.empty()) return srxr::frontend::fileStateStd(file);
                const FileState state = m_states.front();
                m_states.erase(m_states.begin());
                return state;
            },
            [this](const fs::path& file) -> std::optional<std::string> {
                if (m_failRead) return std::nullopt;
                return readTextFileUpTo(file, kMaxBytes + 1);
            },
            [this](const fs::path& from, const fs::path& to, std::string& error) {
                ++m_replaces;
                if (m_failReplace) {
                    error = "the test refuses it";
                    return false;
                }
                return srxr::frontend::replaceFileStd(from, to, error);
            },
            [this] { ++m_pauses; });
    }

    // Nothing but the switches file in its folder: no temp file left behind.
    void expectOnlyTheFile() const
    {
        for (const fs::directory_entry& entry : fs::directory_iterator(m_file.parent_path())) {
            EXPECT_EQ(m_file.filename(), entry.path().filename());
        }
    }

    fs::path m_file;
    bool m_failRead = false;
    bool m_failReplace = false;
    int m_replaces = 0;
    int m_pauses = 0;
    std::vector<FileState> m_states;  // the next checks' answers; empty: the real file's
};

class ReadTextFileUpTo : public TempFolder
{
};

}  // namespace

// =======================================================================================
// MaskSwitchStore
// =======================================================================================

TEST_F(MaskSwitchStoreFile, UT31_WithoutAFileEveryMaskIsOnAndNoneIsCreated)
{
    MaskSwitchStore store = makeStore();
    EXPECT_EQ(m_file, store.file());
    EXPECT_TRUE(store.switches() == kEveryMaskOn);
    EXPECT_TRUE(store.refresh());
    EXPECT_TRUE(store.switches() == kEveryMaskOn);
    EXPECT_TRUE(store.problems().empty());
    EXPECT_FALSE(fs::exists(m_file.parent_path()));
    EXPECT_EQ(0, m_replaces);
}

TEST_F(MaskSwitchStoreFile, UT31_TheFirstToggleWritesTheWholeFile)
{
    MaskSwitchStore store = makeStore();
    std::string error;
    ASSERT_TRUE(store.toggle(MaskGroup::Wheel, error)) << error;
    EXPECT_TRUE(store.switches() == kWheelOff);
    EXPECT_EQ(switchesText(kWheelOff), contents(m_file));
    expectOnlyTheFile();

    // The next launcher reads the same state, and a second toggle switches it back.
    MaskSwitchStore next = makeStore();
    EXPECT_TRUE(next.refresh());
    EXPECT_TRUE(next.switches() == kWheelOff);
    ASSERT_TRUE(next.toggle(MaskGroup::Wheel, error)) << error;
    EXPECT_EQ(switchesText(kEveryMaskOn), contents(m_file));
}

TEST_F(MaskSwitchStoreFile, UT31_RefreshFollowsTheFileAndReportsIgnoredLines)
{
    MaskSwitchStore store = makeStore();
    write(m_file, "cabin = off\nseat = off\n");
    EXPECT_TRUE(store.refresh());
    EXPECT_TRUE(store.switches() == kCabinOff);
    EXPECT_EQ(1u, store.problems().size());

    // Fixed by hand: the problem goes. Removed: every mask is on.
    write(m_file, "cabin = off\n");
    EXPECT_TRUE(store.refresh());
    EXPECT_TRUE(store.problems().empty());
    fs::remove(m_file);
    EXPECT_TRUE(store.refresh());
    EXPECT_TRUE(store.switches() == kEveryMaskOn);
}

TEST_F(MaskSwitchStoreFile, UT31_AnEditByHandIsKeptByTheNextToggle)
{
    MaskSwitchStore store = makeStore();
    write(m_file, "wheel = on\n");
    ASSERT_TRUE(store.refresh());

    // Edited after the last refresh.
    write(m_file, "cabin = off\n");
    std::string error;
    ASSERT_TRUE(store.toggle(MaskGroup::Wheel, error)) << error;
    EXPECT_TRUE(store.switches() == kCabinAndWheelOff);
    EXPECT_EQ(switchesText(kCabinAndWheelOff), contents(m_file));
}

TEST_F(MaskSwitchStoreFile, UT31_AFailedReplaceSwitchesNothing)
{
    const std::string before = "cabin = off\n";
    write(m_file, before);
    MaskSwitchStore store = makeStore();
    ASSERT_TRUE(store.refresh());

    m_failReplace = true;
    std::string error;
    EXPECT_FALSE(store.toggle(MaskGroup::Wheel, error));
    EXPECT_EQ(1, m_replaces);
    EXPECT_NE(std::string::npos, error.find("the test refuses it")) << error;
    EXPECT_TRUE(store.switches() == kCabinOff);
    EXPECT_EQ(before, contents(m_file));
    expectOnlyTheFile();

    m_failReplace = false;
    EXPECT_TRUE(store.toggle(MaskGroup::Wheel, error)) << error;
    EXPECT_TRUE(store.switches() == kCabinAndWheelOff);
}

TEST_F(MaskSwitchStoreFile, UT31_AnUnreadableFileRefusesTheToggleAndKeepsTheState)
{
    const std::string before = "cabin = off\n";
    write(m_file, before);
    MaskSwitchStore store = makeStore();
    ASSERT_TRUE(store.refresh());

    m_failRead = true;
    EXPECT_FALSE(store.refresh());
    EXPECT_TRUE(store.switches() == kCabinOff);
    EXPECT_FALSE(store.problems().empty());
    std::string error;
    EXPECT_FALSE(store.toggle(MaskGroup::Wheel, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(store.switches() == kCabinOff);
    EXPECT_EQ(0, m_replaces);
    EXPECT_EQ(before, contents(m_file));
}

TEST_F(MaskSwitchStoreFile, UT31_ATooLargeFileRefusesTheToggleAndKeepsTheState)
{
    write(m_file, "cabin = off\n");
    MaskSwitchStore store = makeStore();
    ASSERT_TRUE(store.refresh());

    const std::string text = "wheel = off\n";
    const std::string largest = text + std::string(kMaxBytes - text.size(), '#');
    write(m_file, largest + "#");
    EXPECT_FALSE(store.refresh());
    EXPECT_TRUE(store.switches() == kCabinOff);
    EXPECT_FALSE(store.problems().empty());
    std::string error;
    EXPECT_FALSE(store.toggle(MaskGroup::Cabin, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(0, m_replaces);
    EXPECT_EQ(largest + "#", contents(m_file));

    // One byte fewer is accepted.
    write(m_file, largest);
    EXPECT_TRUE(store.refresh());
    EXPECT_TRUE(store.switches() == kWheelOff);
}

TEST_F(MaskSwitchStoreFile, UT31_AFileMissingForAMomentOrInDoubtIsNotTakenAsAllOn)
{
    write(m_file, "cabin = off\n");
    MaskSwitchStore store = makeStore();
    ASSERT_TRUE(store.refresh());

    // Can't tell: refused, nothing switched.
    m_states = {FileState::Unknown};
    std::string error;
    EXPECT_FALSE(store.toggle(MaskGroup::Wheel, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(store.switches() == kCabinOff);
    EXPECT_EQ(0, m_replaces);

    // Missing at one check, back at the next: its switches are kept.
    m_states = {FileState::Missing, FileState::File};
    ASSERT_TRUE(store.toggle(MaskGroup::Wheel, error)) << error;
    EXPECT_EQ(1, m_pauses);
    EXPECT_TRUE(store.switches() == kCabinAndWheelOff);

    // Really gone: checked twice, then the toggle starts from all on.
    fs::remove(m_file);
    ASSERT_TRUE(store.toggle(MaskGroup::Wheel, error)) << error;
    EXPECT_EQ(2, m_pauses);
    EXPECT_TRUE(store.switches() == kWheelOff);
}

TEST_F(MaskSwitchStoreFile, UT31_TheStateIsUnknownUntilAReadHasSucceeded)
{
    write(m_file, std::string(kMaxBytes + 1, '#'));
    MaskSwitchStore store = makeStore();
    EXPECT_FALSE(store.known());
    EXPECT_FALSE(store.refresh());
    EXPECT_FALSE(store.known());
    std::string error;
    EXPECT_FALSE(store.toggle(MaskGroup::Wheel, error));
    EXPECT_FALSE(store.known());

    write(m_file, "cabin = off\n");
    EXPECT_TRUE(store.refresh());
    EXPECT_TRUE(store.known());
    EXPECT_TRUE(store.switches() == kCabinOff);

    // A later failure keeps the last state, which stays known.
    m_failRead = true;
    EXPECT_FALSE(store.refresh());
    EXPECT_TRUE(store.known());
    EXPECT_TRUE(store.switches() == kCabinOff);

    // No file at all is a known state: every mask is on.
    m_failRead = false;
    fs::remove(m_file);
    MaskSwitchStore fresh = makeStore();
    EXPECT_TRUE(fresh.refresh());
    EXPECT_TRUE(fresh.known());
}

TEST_F(MaskSwitchStoreFile, UT31_WithoutAPathNothingIsSwitched)
{
    m_file.clear();
    MaskSwitchStore store = makeStore();
    std::string error;
    EXPECT_FALSE(store.toggle(MaskGroup::Cabin, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(store.switches() == kEveryMaskOn);
    EXPECT_EQ(0, m_replaces);
}

// =======================================================================================
// readTextFileUpTo
// =======================================================================================

TEST_F(ReadTextFileUpTo, UT31_StopsAtTheLimit)
{
    const fs::path file = m_dir / "small.txt";
    const std::string text = "ab\r\ncdef";  // 8 bytes, line ends kept
    write(file, text);
    EXPECT_EQ(std::optional<std::string>(text), readTextFileUpTo(file, 100));
    EXPECT_EQ(std::optional<std::string>(text), readTextFileUpTo(file, 8)) << "exactly the limit";
    EXPECT_EQ(std::optional<std::string>("ab\r\ncde"), readTextFileUpTo(file, 7)) << "one byte over the limit";
}

TEST_F(ReadTextFileUpTo, UT31_AnEmptyFileIsTextAndAMissingOneIsNot)
{
    const fs::path file = m_dir / "empty.txt";
    EXPECT_FALSE(readTextFileUpTo(file, 8).has_value());
    write(file, "");
    EXPECT_EQ(std::optional<std::string>(""), readTextFileUpTo(file, 8));
}
