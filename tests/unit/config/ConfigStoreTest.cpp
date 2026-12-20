// UT-03 ConfigStore: "Resolve the config folder from two working directories" -> "Same
// absolute path".
//
// Written from src/config/ConfigStore/ConfigStore.h and src/config/README.md at 1bf6684;
// not from the .cpp. Design points checked: the folder is <LOCALAPPDATA>/SimRacingXR/config,
// absolute and normalised, whatever the working directory; LOCALAPPDATA unset, empty or
// relative is an error that says so, with no fallback (no path, never the working
// directory); the injectable environment is asked for LOCALAPPDATA; configFile appends
// the file name; and ConfigLoader never reads from a folder that isn't absolute (what it
// gets when ConfigStore failed), so nothing comes from the working directory.
// On macOS and Linux the injected LOCALAPPDATA is a POSIX absolute path; on Windows a
// drive path.

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "ConfigLoader.h"
#include "ConfigStore.h"
#include "ConfigTestSupport.hpp"
#include "RigConfig.h"

namespace cfg = srxr::config;
namespace fs = std::filesystem;

namespace
{
#ifdef _WIN32
const char* const kLocalAppData = "C:\\Users\\ut\\AppData\\Local";
const char* const kLocalAppDataDotted = "C:\\Users\\ut\\AppData\\Roaming\\..\\Local\\";
#else
const char* const kLocalAppData = "/Users/ut/AppData/Local";
const char* const kLocalAppDataDotted = "/Users/ut/AppData/Roaming/../Local/";
#endif

fs::path expectedFolder() { return fs::path(kLocalAppData) / "SimRacingXR" / "config"; }

// Changes the working directory for one scope.
class WorkingDirectory
{
public:
    explicit WorkingDirectory(const fs::path& to) : m_before(fs::current_path()) { fs::current_path(to); }
    ~WorkingDirectory()
    {
        std::error_code ignored;
        fs::current_path(m_before, ignored);
    }

private:
    fs::path m_before;
};

cfg::EnvironmentLookup envWith(std::optional<std::string> localAppData, std::vector<std::string>* asked = nullptr)
{
    return [localAppData, asked](const char* name) -> std::optional<std::string> {
        if (asked != nullptr) asked->push_back(name);
        if (std::string(name) == "LOCALAPPDATA") return localAppData;
        return std::nullopt;
    };
}
}  // namespace

TEST(ConfigStore, UT03_SameAbsoluteFolderFromTwoWorkingDirectories)
{
    const fs::path tmp = fs::temp_directory_path();
    const fs::path first = tmp / "srxr-ut03-a";
    const fs::path second = tmp / "srxr-ut03-b" / "nested";
    fs::create_directories(first);
    fs::create_directories(second);

    cfg::ConfigFolder fromFirst, fromSecond, fromFirstEnv, fromSecondEnv;
    {
        WorkingDirectory cwd(first);
        fromFirst = cfg::resolveConfigFolder(std::optional<fs::path>(fs::path(kLocalAppData)));
        fromFirstEnv = cfg::resolveConfigFolder(envWith(std::string(kLocalAppData)));
    }
    {
        WorkingDirectory cwd(second);
        fromSecond = cfg::resolveConfigFolder(std::optional<fs::path>(fs::path(kLocalAppData)));
        fromSecondEnv = cfg::resolveConfigFolder(envWith(std::string(kLocalAppData)));
    }
    fs::remove_all(tmp / "srxr-ut03-a");
    fs::remove_all(tmp / "srxr-ut03-b");

    for (const cfg::ConfigFolder* f : {&fromFirst, &fromSecond, &fromFirstEnv, &fromSecondEnv}) {
        ASSERT_TRUE(f->ok) << f->error;
        EXPECT_TRUE(f->path.is_absolute()) << cfg::pathToUtf8(f->path);
        EXPECT_EQ("", f->error);
        EXPECT_EQ(expectedFolder(), f->path) << cfg::pathToUtf8(f->path);
    }
    EXPECT_EQ(fromFirst.path, fromSecond.path);
    EXPECT_EQ(fromFirstEnv.path, fromSecondEnv.path);
    // Never under either working directory.
    EXPECT_EQ(std::string::npos, cfg::pathToUtf8(fromFirst.path).find("srxr-ut03"));
}

TEST(ConfigStore, UT03_FolderIsNormalised)
{
    const cfg::ConfigFolder f = cfg::resolveConfigFolder(envWith(std::string(kLocalAppDataDotted)));
    ASSERT_TRUE(f.ok) << f.error;
    EXPECT_EQ(expectedFolder(), f.path) << cfg::pathToUtf8(f.path);
}

TEST(ConfigStore, UT03_EnvironmentIsAskedForLocalAppData)
{
    std::vector<std::string> asked;
    const cfg::ConfigFolder f = cfg::resolveConfigFolder(envWith(std::string(kLocalAppData), &asked));
    ASSERT_TRUE(f.ok) << f.error;
    ASSERT_FALSE(asked.empty());
    EXPECT_EQ(std::string(cfg::kLocalAppDataVariable), asked[0]);
    EXPECT_STREQ("LOCALAPPDATA", cfg::kLocalAppDataVariable);
}

TEST(ConfigStore, UT03_UnsetEmptyOrRelativeLocalAppDataIsAnErrorWithNoFallback)
{
    struct Case {
        const char* what;
        std::optional<std::string> value;
    };
    const Case cases[] = {
        {"unset", std::nullopt},
        {"empty", std::string()},
        {"relative", std::string("AppData/Local")},
        {"dot", std::string(".")},
#ifdef _WIN32
        {"drive-relative", std::string("C:AppData")},
        {"root-relative", std::string("\\Users\\ut")},
#endif
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.what);
        const cfg::ConfigFolder viaEnv = cfg::resolveConfigFolder(envWith(c.value));
        EXPECT_FALSE(viaEnv.ok);
        EXPECT_TRUE(viaEnv.path.empty()) << "fell back to " << cfg::pathToUtf8(viaEnv.path);
        EXPECT_FALSE(viaEnv.error.empty());
        EXPECT_NE(std::string::npos, viaEnv.error.find("LOCALAPPDATA")) << viaEnv.error;

        const std::optional<fs::path> asPath = c.value ? std::optional<fs::path>(fs::path(*c.value)) : std::nullopt;
        const cfg::ConfigFolder viaPath = cfg::resolveConfigFolder(asPath);
        EXPECT_FALSE(viaPath.ok);
        EXPECT_TRUE(viaPath.path.empty()) << "fell back to " << cfg::pathToUtf8(viaPath.path);
        EXPECT_FALSE(viaPath.error.empty());
    }
}

TEST(ConfigStore, UT03_ConfigFileIsTheFolderPlusTheName)
{
    const cfg::ConfigFolder f = cfg::resolveConfigFolder(envWith(std::string(kLocalAppData)));
    ASSERT_TRUE(f.ok) << f.error;
    EXPECT_EQ(expectedFolder() / "rig.json", cfg::configFile(f, "rig.json"));
    EXPECT_EQ(expectedFolder() / "rig.json", cfg::configFile(f, cfg::kRigFileName));
}

TEST(ConfigStore, UT03_LoaderNeverReadsFromAFolderThatIsNotAbsolute)
{
    // A failed ConfigStore hands the loader an empty folder; a relative one must not be read either.
    for (const fs::path& folder : {fs::path(), fs::path("config"), fs::path(".")}) {
        SCOPED_TRACE(cfg::pathToUtf8(folder));
        srxr_config_test::FakeDisk disk;
        // Even with a rig.json where a relative path would find it.
        disk.files[fs::path("config") / "rig.json"] = "{ not json";
        disk.files[fs::path("rig.json")] = "{ not json";
        cfg::ConfigLoader loader(folder, disk.reader());
        const cfg::RigLoad rig = cfg::loadRigConfig(loader);
        EXPECT_TRUE(disk.asked.empty()) << "read " << cfg::pathToUtf8(disk.asked.front());
        ASSERT_TRUE(rig.ok);
        EXPECT_EQ(cfg::Source::BuiltInDefault, rig.load.source);
        EXPECT_FALSE(rig.load.accepted);
    }
}
