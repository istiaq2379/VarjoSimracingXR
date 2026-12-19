// UT-29 (proposed): LayerRegistration, the development registration of the API layer
// (IF-10, plan build step 3). Written from the design in
// src/openxr/LayerRegistration/LayerRegistration.h and src/openxr/README.md:
//
// - parseLayerManifest / readLayerManifest accept a manifest only when the whole text is
//   valid JSON and file_format_version and api_layer's name, library_path, api_version,
//   implementation_version and disable_environment are strings; enable_environment and
//   description are optional. Never throw.
// - layerLibraryFile resolves library_path against the manifest's folder, keeps an
//   absolute one, and refuses a bare file name.
// - queryRegistration tells NotRegistered, RegisteredHere, RegisteredDisabled,
//   RegisteredElsewhere or QueryFailed, and lists other copies of the manifest in
//   every state; value names compare case-insensitively, as in the registry.
// - registerLayer refuses a missing or invalid manifest, a library_path that finds no
//   DLL, and (unless asked) a manifest without enable_environment; otherwise it leaves
//   exactly one SimRacingXR entry, this one, DWORD 0. Other layers are untouched.
// - unregisterLayer removes this entry (or every SimRacingXR entry), works without the
//   manifest file, and treats nothing to remove as success.
//
// The registry is a fake RegistryStore (FakeRegistryStore below). Nothing here touches
// the real registry, on any platform.

#include <gtest/gtest.h>

#include "LayerRegistration.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using srxr::openxr::LayerManifestInfo;
using srxr::openxr::RegistrationState;
using srxr::openxr::RegistrationStatus;
using srxr::openxr::RegistryStore;
using srxr::openxr::RegistryValue;

namespace
{
std::string lowerAscii(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upperAscii(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// The implicit layers key in memory. Value names compare case-insensitively, as in the
// Windows registry: setting a value whose name differs only in case overwrites it and
// keeps the stored name, deleting by any casing removes it.
class FakeRegistryStore final : public RegistryStore
{
public:
    std::vector<RegistryValue> values;
    bool failList = false;
    bool failSet = false;
    bool failDelete = false;
    int listCalls = 0;
    int setCalls = 0;
    int deleteCalls = 0;

    void add(const fs::path& name, uint32_t data = 0, bool isDword = true)
    {
        RegistryValue v;
        v.name = name;
        v.data = data;
        v.isDword = isDword;
        values.push_back(v);
    }

    const RegistryValue* find(const fs::path& name) const
    {
        for (const RegistryValue& v : values)
            if (sameName(v.name, name)) return &v;
        return nullptr;
    }

    bool listValues(std::vector<RegistryValue>& out, std::string& error) override
    {
        ++listCalls;
        if (failList) {
            error = "fake: list failed";
            return false;
        }
        out = values;
        return true;
    }

    bool setDword(const fs::path& name, uint32_t data, std::string& error) override
    {
        ++setCalls;
        if (failSet) {
            error = "fake: set failed";
            return false;
        }
        for (RegistryValue& v : values) {
            if (sameName(v.name, name)) {
                v.isDword = true;
                v.data = data;
                return true;
            }
        }
        add(name, data, true);
        return true;
    }

    bool deleteValue(const fs::path& name, std::string& error) override
    {
        ++deleteCalls;
        if (failDelete) {
            error = "fake: delete failed";
            return false;
        }
        values.erase(std::remove_if(values.begin(), values.end(), [&](const RegistryValue& v) { return sameName(v.name, name); }),
            values.end());
        return true;  // a missing value deletes as done
    }

private:
    static bool sameName(const fs::path& a, const fs::path& b) { return lowerAscii(a.string()) == lowerAscii(b.string()); }
};

struct ManifestFields {
    bool fileFormatVersion = true;
    bool name = true;
    bool libraryPath = true;
    bool apiVersion = true;
    bool implementationVersion = true;
    bool description = true;
    bool enableEnvironment = true;
    bool disableEnvironment = true;
    std::string libraryPathJson = "./SimRacingXR_Layer.dll";  // JSON string content, already escaped
};

const char* const kLayerName = "XR_APILAYER_SIMRACINGXR_framehook";
const char* const kEnableEnv = "ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK";
const char* const kDisableEnv = "DISABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK";

// A manifest in the shape src/varjo/FrameHook/SimRacingXR_Layer.json.in generates.
std::string manifestText(const ManifestFields& f = {})
{
    std::vector<std::string> layer;
    if (f.name) layer.push_back(std::string("\"name\": \"") + kLayerName + "\"");
    if (f.libraryPath) layer.push_back("\"library_path\": \"" + f.libraryPathJson + "\"");
    if (f.apiVersion) layer.push_back("\"api_version\": \"1.0\"");
    if (f.implementationVersion) layer.push_back("\"implementation_version\": \"0.1.0\"");
    if (f.description) layer.push_back("\"description\": \"SimRacingXR frame hook: passes every OpenXR call through and logs frame timing\"");
    if (f.enableEnvironment) layer.push_back(std::string("\"enable_environment\": \"") + kEnableEnv + "\"");
    if (f.disableEnvironment) layer.push_back(std::string("\"disable_environment\": \"") + kDisableEnv + "\"");

    std::string text = "{\n";
    if (f.fileFormatVersion) text += "    \"file_format_version\": \"1.0.0\",\n";
    text += "    \"api_layer\": {\n";
    for (size_t i = 0; i < layer.size(); ++i) {
        text += "        " + layer[i];
        text += (i + 1 < layer.size()) ? ",\n" : "\n";
    }
    text += "    }\n}\n";
    return text;
}

void writeFile(const fs::path& file, const std::string& text)
{
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

// A temporary folder per test, removed afterwards.
class LayerRegistrationTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        static std::atomic<int> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir_ = fs::temp_directory_path() / ("srxr_ut29_" + std::to_string(stamp) + "_" + std::to_string(counter++));
        fs::create_directories(dir_);
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }

    // Writes SimRacingXR_Layer.json (and the DLL beside it) into <dir>/<sub>.
    fs::path makeLayer(const std::string& sub, const ManifestFields& fields = {}, bool withDll = true)
    {
        const fs::path folder = dir_ / sub;
        const fs::path manifest = folder / "SimRacingXR_Layer.json";
        writeFile(manifest, manifestText(fields));
        if (withDll) writeFile(folder / "SimRacingXR_Layer.dll", "not a real dll");
        return manifest;
    }

    fs::path dir_;
};

int countEntriesNamed(const FakeRegistryStore& store, const std::string& fileName)
{
    int n = 0;
    for (const RegistryValue& v : store.values)
        if (lowerAscii(v.name.filename().string()) == lowerAscii(fileName)) ++n;
    return n;
}
}  // namespace

// ---------------------------------------------------------------- manifest parsing

TEST(LayerManifest, UT29_ValidManifestGivesEveryField)
{
    const LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText());
    EXPECT_TRUE(info.valid) << info.error;
    EXPECT_TRUE(info.error.empty());
    EXPECT_EQ(info.fileFormatVersion, "1.0.0");
    EXPECT_EQ(info.name, kLayerName);
    EXPECT_EQ(info.libraryPath, "./SimRacingXR_Layer.dll");
    EXPECT_EQ(info.apiVersion, "1.0");
    EXPECT_EQ(info.implementationVersion, "0.1.0");
    EXPECT_EQ(info.description, "SimRacingXR frame hook: passes every OpenXR call through and logs frame timing");
    EXPECT_EQ(info.enableEnvironment, kEnableEnv);
    EXPECT_EQ(info.disableEnvironment, kDisableEnv);
}

TEST(LayerManifest, UT29_EnableEnvironmentAndDescriptionAreOptional)
{
    ManifestFields f;
    f.enableEnvironment = false;
    f.description = false;
    const LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText(f));
    EXPECT_TRUE(info.valid) << info.error;
    EXPECT_TRUE(info.enableEnvironment.empty());
    EXPECT_TRUE(info.description.empty());
    EXPECT_EQ(info.disableEnvironment, kDisableEnv);
}

TEST(LayerManifest, UT29_EachRequiredFieldMissingIsRefused)
{
    struct Case {
        const char* field;
        bool ManifestFields::*member;
    };
    const Case cases[] = {
        {"file_format_version", &ManifestFields::fileFormatVersion},
        {"name", &ManifestFields::name},
        {"library_path", &ManifestFields::libraryPath},
        {"api_version", &ManifestFields::apiVersion},
        {"implementation_version", &ManifestFields::implementationVersion},
        {"disable_environment", &ManifestFields::disableEnvironment},
    };
    for (const Case& c : cases) {
        ManifestFields f;
        f.*(c.member) = false;
        const LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText(f));
        EXPECT_FALSE(info.valid) << "accepted without " << c.field;
        EXPECT_FALSE(info.error.empty()) << "no error without " << c.field;
    }
}

TEST(LayerManifest, UT29_RequiredFieldThatIsNotAStringIsRefused)
{
    std::string text = manifestText();
    const std::string from = "\"api_version\": \"1.0\"";
    text.replace(text.find(from), from.size(), "\"api_version\": 1.0");
    const LayerManifestInfo info = srxr::openxr::parseLayerManifest(text);
    EXPECT_FALSE(info.valid);
    EXPECT_FALSE(info.error.empty());
}

TEST(LayerManifest, UT29_MissingApiLayerObjectIsRefused)
{
    const LayerManifestInfo info = srxr::openxr::parseLayerManifest("{ \"file_format_version\": \"1.0.0\" }");
    EXPECT_FALSE(info.valid);
    EXPECT_FALSE(info.error.empty());
}

TEST(LayerManifest, UT29_TextThatIsNotValidJsonIsRefusedWithoutThrowing)
{
    const std::string good = manifestText();
    const std::string bad[] = {
        "",
        "   ",
        "not json",
        "[]",
        good.substr(0, good.size() / 2),                     // cut short
        good + "}",                                            // extra closing brace
        good + "trailing",                                     // text after the root
        good.substr(0, good.rfind('}')) + ",}",                // trailing comma in the root
        "{ 'file_format_version': '1.0.0' }",                  // single quotes
        "// comment\n" + good,                                 // comments are not JSON
        std::string("{\"a\": \"\x01\"}"),                      // raw control character in a string
        std::string(good).replace(good.find("\"name\""), 6, "name"),  // unquoted key
    };
    for (const std::string& text : bad) {
        LayerManifestInfo info;
        EXPECT_NO_THROW(info = srxr::openxr::parseLayerManifest(text));
        EXPECT_FALSE(info.valid) << "accepted: " << text;
        EXPECT_FALSE(info.error.empty()) << "no error for: " << text;
    }
}

TEST(LayerManifest, UT29_JsonEscapesAreDecoded)
{
    ManifestFields f;
    f.libraryPathJson = ".\\\\SimRacingXR_Layer.dll";  // JSON ".\\SimRacingXR_Layer.dll", as the Windows build writes it
    std::string text = manifestText(f);
    const std::string from = "\"api_version\": \"1.0\"";
    text.replace(text.find(from), from.size(), "\"api_version\": \"\\u0031.0\"");  // \u0031 is '1'
    const LayerManifestInfo info = srxr::openxr::parseLayerManifest(text);
    ASSERT_TRUE(info.valid) << info.error;
    EXPECT_EQ(info.libraryPath, ".\\SimRacingXR_Layer.dll");
    EXPECT_EQ(info.apiVersion, "1.0");
}

TEST_F(LayerRegistrationTest, UT29_ReadManifestFromFile)
{
    const fs::path manifest = makeLayer("bin");
    const LayerManifestInfo info = srxr::openxr::readLayerManifest(manifest);
    EXPECT_TRUE(info.valid) << info.error;
    EXPECT_EQ(info.name, kLayerName);
}

TEST_F(LayerRegistrationTest, UT29_ReadMissingManifestIsRefusedWithoutThrowing)
{
    LayerManifestInfo info;
    EXPECT_NO_THROW(info = srxr::openxr::readLayerManifest(dir_ / "nowhere" / "SimRacingXR_Layer.json"));
    EXPECT_FALSE(info.valid);
    EXPECT_FALSE(info.error.empty());
}

// ---------------------------------------------------------------- layerLibraryFile

TEST_F(LayerRegistrationTest, UT29_RelativeLibraryPathResolvesBesideTheManifest)
{
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText());
    ASSERT_TRUE(info.valid);
    std::string error;
    const fs::path dll = srxr::openxr::layerLibraryFile(manifest, info, error);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_EQ(dll.lexically_normal(), (dir_ / "bin" / "SimRacingXR_Layer.dll").lexically_normal());
}

TEST_F(LayerRegistrationTest, UT29_AbsoluteLibraryPathIsKeptAsWritten)
{
    const fs::path absoluteDll = dir_ / "elsewhere" / "SimRacingXR_Layer.dll";
    ASSERT_TRUE(absoluteDll.is_absolute());
    LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText());
    ASSERT_TRUE(info.valid);
    info.libraryPath = absoluteDll.string();
    std::string error;
    const fs::path dll = srxr::openxr::layerLibraryFile(dir_ / "bin" / "SimRacingXR_Layer.json", info, error);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_EQ(dll.lexically_normal(), absoluteDll.lexically_normal());
}

TEST_F(LayerRegistrationTest, UT29_BareLibraryFileNameIsRefused)
{
    LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText());
    ASSERT_TRUE(info.valid);
    info.libraryPath = "SimRacingXR_Layer.dll";
    std::string error;
    const fs::path dll = srxr::openxr::layerLibraryFile(dir_ / "bin" / "SimRacingXR_Layer.json", info, error);
    EXPECT_TRUE(dll.empty());
    EXPECT_FALSE(error.empty());
}

TEST_F(LayerRegistrationTest, UT29_LibraryFileIsResolvedEvenWhenItDoesNotExist)
{
    // layerLibraryFile does not check that the file exists.
    LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText());
    ASSERT_TRUE(info.valid);
    std::string error;
    const fs::path dll = srxr::openxr::layerLibraryFile(dir_ / "empty" / "SimRacingXR_Layer.json", info, error);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_FALSE(dll.empty());
    EXPECT_FALSE(fs::exists(dll));
}

#ifdef _WIN32
TEST_F(LayerRegistrationTest, UT29_WindowsBackslashLibraryPathResolvesBesideTheManifest)
{
    // The Windows build writes library_path as ".\\SimRacingXR_Layer.dll" (JSON-escaped).
    ManifestFields f;
    f.libraryPathJson = ".\\\\SimRacingXR_Layer.dll";
    LayerManifestInfo info = srxr::openxr::parseLayerManifest(manifestText(f));
    ASSERT_TRUE(info.valid) << info.error;
    std::string error;
    const fs::path dll = srxr::openxr::layerLibraryFile(dir_ / "bin" / "SimRacingXR_Layer.json", info, error);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_EQ(dll.lexically_normal(), (dir_ / "bin" / "SimRacingXR_Layer.dll").lexically_normal());
}
#endif

// ---------------------------------------------------------------- registrationPath, toString

TEST(LayerRegistrationPath, UT29_RegistrationPathIsAbsoluteAndLexicallyNormal)
{
    const fs::path relative = fs::path("some") / "dir" / ".." / "bin" / "." / "SimRacingXR_Layer.json";
    const fs::path registered = srxr::openxr::registrationPath(relative);
    EXPECT_TRUE(registered.is_absolute());
    EXPECT_EQ(registered, registered.lexically_normal());
    EXPECT_EQ(registered, (fs::current_path() / "some" / "bin" / "SimRacingXR_Layer.json").lexically_normal());
}

TEST(LayerRegistrationPath, UT29_EveryStateHasItsOwnName)
{
    const RegistrationState states[] = {RegistrationState::NotRegistered, RegistrationState::RegisteredHere,
        RegistrationState::RegisteredDisabled, RegistrationState::RegisteredElsewhere, RegistrationState::QueryFailed};
    std::set<std::string> names;
    for (RegistrationState s : states) {
        const char* name = srxr::openxr::toString(s);
        ASSERT_NE(name, nullptr);
        EXPECT_FALSE(std::string(name).empty());
        names.insert(name);
    }
    EXPECT_EQ(names.size(), 5u);
}

// ---------------------------------------------------------------- queryRegistration

TEST_F(LayerRegistrationTest, UT29_EmptyKeyIsNotRegistered)
{
    FakeRegistryStore store;
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, dir_ / "bin" / "SimRacingXR_Layer.json");
    EXPECT_EQ(s.state, RegistrationState::NotRegistered);
    EXPECT_TRUE(s.otherSimRacingXREntries.empty());
}

TEST_F(LayerRegistrationTest, UT29_OtherLayersDoNotCount)
{
    FakeRegistryStore store;
    store.add(dir_ / "other" / "XR_APILAYER_SOMEONE_else.json");
    store.add(dir_ / "bin" / "SimRacingXR_Layer.dll");  // same folder, not a manifest of ours
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, dir_ / "bin" / "SimRacingXR_Layer.json");
    EXPECT_EQ(s.state, RegistrationState::NotRegistered);
    EXPECT_TRUE(s.otherSimRacingXREntries.empty());
}

TEST_F(LayerRegistrationTest, UT29_ThisManifestWithDwordZeroIsRegisteredHere)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    store.add(srxr::openxr::registrationPath(manifest), 0);
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, manifest);
    EXPECT_EQ(s.state, RegistrationState::RegisteredHere);
    EXPECT_TRUE(s.otherSimRacingXREntries.empty());
}

TEST_F(LayerRegistrationTest, UT29_QueryDoesNotNeedTheManifestFile)
{
    const fs::path manifest = dir_ / "gone" / "SimRacingXR_Layer.json";
    ASSERT_FALSE(fs::exists(manifest));
    FakeRegistryStore store;
    store.add(srxr::openxr::registrationPath(manifest), 0);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredHere);
}

TEST_F(LayerRegistrationTest, UT29_EntryNameDifferingOnlyInCaseIsRegisteredHere)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    store.add(fs::path(upperAscii(srxr::openxr::registrationPath(manifest).string())), 0);
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, manifest);
    EXPECT_EQ(s.state, RegistrationState::RegisteredHere);
    EXPECT_TRUE(s.otherSimRacingXREntries.empty()) << "the same value, in another case, was listed as another copy";
}

TEST_F(LayerRegistrationTest, UT29_RelativeManifestPathMatchesTheAbsoluteEntry)
{
    FakeRegistryStore store;
    const fs::path relative = fs::path("srxr_ut29_rel") / "SimRacingXR_Layer.json";
    store.add((fs::current_path() / relative).lexically_normal(), 0);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, relative).state, RegistrationState::RegisteredHere);
}

TEST_F(LayerRegistrationTest, UT29_NonZeroDataIsRegisteredDisabled)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    store.add(srxr::openxr::registrationPath(manifest), 1);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredDisabled);
}

TEST_F(LayerRegistrationTest, UT29_NonDwordValueIsRegisteredDisabled)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    store.add(srxr::openxr::registrationPath(manifest), 0, /*isDword=*/false);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredDisabled);
}

TEST_F(LayerRegistrationTest, UT29_AnotherCopyOnlyIsRegisteredElsewhere)
{
    FakeRegistryStore store;
    const fs::path other = srxr::openxr::registrationPath(dir_ / "old-build" / "SimRacingXR_Layer.json");
    store.add(other, 0);
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, dir_ / "bin" / "SimRacingXR_Layer.json");
    EXPECT_EQ(s.state, RegistrationState::RegisteredElsewhere);
    ASSERT_EQ(s.otherSimRacingXREntries.size(), 1u);
    EXPECT_EQ(s.otherSimRacingXREntries[0], other);
}

TEST_F(LayerRegistrationTest, UT29_OtherCopiesAreListedNextToRegisteredHere)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    const fs::path otherA = srxr::openxr::registrationPath(dir_ / "a" / "SimRacingXR_Layer.json");
    const fs::path otherB = srxr::openxr::registrationPath(dir_ / "b" / "SimRacingXR_Layer.json");
    store.add(otherA, 1);
    store.add(srxr::openxr::registrationPath(manifest), 0);
    store.add(otherB, 0, /*isDword=*/false);
    store.add(dir_ / "x" / "Unrelated.json");
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, manifest);
    EXPECT_EQ(s.state, RegistrationState::RegisteredHere);
    ASSERT_EQ(s.otherSimRacingXREntries.size(), 2u);
    EXPECT_NE(std::find(s.otherSimRacingXREntries.begin(), s.otherSimRacingXREntries.end(), otherA), s.otherSimRacingXREntries.end());
    EXPECT_NE(std::find(s.otherSimRacingXREntries.begin(), s.otherSimRacingXREntries.end(), otherB), s.otherSimRacingXREntries.end());
}

TEST_F(LayerRegistrationTest, UT29_OtherCopiesAreListedNextToRegisteredDisabled)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    store.add(srxr::openxr::registrationPath(manifest), 7);
    store.add(srxr::openxr::registrationPath(dir_ / "a" / "SimRacingXR_Layer.json"), 0);
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, manifest);
    EXPECT_EQ(s.state, RegistrationState::RegisteredDisabled);
    EXPECT_EQ(s.otherSimRacingXREntries.size(), 1u);
}

TEST_F(LayerRegistrationTest, UT29_UnreadableKeyIsQueryFailedWithItsError)
{
    FakeRegistryStore store;
    store.failList = true;
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, dir_ / "bin" / "SimRacingXR_Layer.json");
    EXPECT_EQ(s.state, RegistrationState::QueryFailed);
    EXPECT_FALSE(s.error.empty());
}

// ---------------------------------------------------------------- registerLayer

TEST_F(LayerRegistrationTest, UT29_RegisterAddsThisManifestEnabled)
{
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    std::string error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error)) << error;
    ASSERT_EQ(store.values.size(), 1u);
    EXPECT_EQ(store.values[0].name, srxr::openxr::registrationPath(manifest));
    EXPECT_TRUE(store.values[0].isDword);
    EXPECT_EQ(store.values[0].data, 0u);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredHere);
}

TEST_F(LayerRegistrationTest, UT29_RegisterEnablesADisabledEntry)
{
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    store.add(srxr::openxr::registrationPath(manifest), 1);
    std::string error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error)) << error;
    ASSERT_EQ(store.values.size(), 1u);
    EXPECT_EQ(store.values[0].data, 0u);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredHere);
}

TEST_F(LayerRegistrationTest, UT29_RegisterRemovesEveryOtherCopyAndKeepsOtherLayers)
{
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    const fs::path unrelated = dir_ / "x" / "XR_APILAYER_SOMEONE_else.json";
    store.add(srxr::openxr::registrationPath(dir_ / "old-a" / "SimRacingXR_Layer.json"), 0);
    store.add(unrelated, 0);
    store.add(srxr::openxr::registrationPath(dir_ / "old-b" / "SimRacingXR_Layer.json"), 1);
    std::string error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error)) << error;

    EXPECT_EQ(countEntriesNamed(store, "SimRacingXR_Layer.json"), 1);
    EXPECT_NE(store.find(srxr::openxr::registrationPath(manifest)), nullptr);
    EXPECT_NE(store.find(unrelated), nullptr) << "another vendor's layer was removed";
    const RegistrationStatus s = srxr::openxr::queryRegistration(store, manifest);
    EXPECT_EQ(s.state, RegistrationState::RegisteredHere);
    EXPECT_TRUE(s.otherSimRacingXREntries.empty());
}

TEST_F(LayerRegistrationTest, UT29_RegisterOverAnEntryInAnotherCaseLeavesOneEnabledEntry)
{
    // The registry matches value names case-insensitively: an entry for this manifest in
    // another case is the same value, not another copy to remove.
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    store.add(fs::path(upperAscii(srxr::openxr::registrationPath(manifest).string())), 1);
    std::string error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error)) << error;
    ASSERT_EQ(store.values.size(), 1u) << "registration left no entry or more than one";
    EXPECT_EQ(store.values[0].data, 0u);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredHere);
}

TEST_F(LayerRegistrationTest, UT29_RegisterTwiceIsTheSameAsOnce)
{
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    std::string error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error)) << error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error)) << error;
    ASSERT_EQ(store.values.size(), 1u);
    EXPECT_EQ(store.values[0].data, 0u);
}

TEST_F(LayerRegistrationTest, UT29_RegisterRefusesAMissingManifest)
{
    FakeRegistryStore store;
    store.add(srxr::openxr::registrationPath(dir_ / "old" / "SimRacingXR_Layer.json"), 0);
    std::string error;
    EXPECT_FALSE(srxr::openxr::registerLayer(store, dir_ / "nowhere" / "SimRacingXR_Layer.json", error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(store.values.size(), 1u) << "a refused registration changed the key";
    EXPECT_EQ(store.setCalls, 0);
    EXPECT_EQ(store.deleteCalls, 0);
}

TEST_F(LayerRegistrationTest, UT29_RegisterRefusesAnInvalidManifest)
{
    ManifestFields f;
    f.disableEnvironment = false;
    const fs::path manifest = makeLayer("bin", f);
    FakeRegistryStore store;
    std::string error;
    EXPECT_FALSE(srxr::openxr::registerLayer(store, manifest, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(store.values.empty());
    EXPECT_EQ(store.setCalls, 0);
}

TEST_F(LayerRegistrationTest, UT29_RegisterRefusesWhenTheLibraryIsMissing)
{
    const fs::path manifest = makeLayer("bin", {}, /*withDll=*/false);
    FakeRegistryStore store;
    std::string error;
    EXPECT_FALSE(srxr::openxr::registerLayer(store, manifest, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(store.values.empty());
    EXPECT_EQ(store.setCalls, 0);
}

TEST_F(LayerRegistrationTest, UT29_RegisterRefusesABareLibraryFileName)
{
    ManifestFields f;
    f.libraryPathJson = "SimRacingXR_Layer.dll";
    const fs::path manifest = makeLayer("bin", f);  // the DLL is beside it, but the loader wouldn't look there
    FakeRegistryStore store;
    std::string error;
    EXPECT_FALSE(srxr::openxr::registerLayer(store, manifest, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(store.values.empty());
}

TEST_F(LayerRegistrationTest, UT29_RegisterRefusesAManifestWithoutEnableEnvironment)
{
    ManifestFields f;
    f.enableEnvironment = false;
    const fs::path manifest = makeLayer("bin", f);
    FakeRegistryStore store;
    std::string error;
    EXPECT_FALSE(srxr::openxr::registerLayer(store, manifest, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(store.values.empty());
    EXPECT_EQ(store.setCalls, 0);
}

TEST_F(LayerRegistrationTest, UT29_RegisterWithoutEnableEnvironmentWhenAsked)
{
    ManifestFields f;
    f.enableEnvironment = false;
    const fs::path manifest = makeLayer("bin", f);
    FakeRegistryStore store;
    std::string error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error, /*requireEnableEnvironment=*/false)) << error;
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredHere);
}

TEST_F(LayerRegistrationTest, UT29_RegisterReportsAFailedWrite)
{
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    store.failSet = true;
    std::string error;
    EXPECT_FALSE(srxr::openxr::registerLayer(store, manifest, error));
    EXPECT_FALSE(error.empty());
    EXPECT_NE(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredHere);
}

TEST_F(LayerRegistrationTest, UT29_RegisterReportsAnUnreadableKey)
{
    // Without the list it can't remove the other copies, so "only one" can't be kept.
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    store.failList = true;
    std::string error;
    EXPECT_FALSE(srxr::openxr::registerLayer(store, manifest, error));
    EXPECT_FALSE(error.empty());
}

// ---------------------------------------------------------------- unregisterLayer

TEST_F(LayerRegistrationTest, UT29_UnregisterRemovesThisEntryOnly)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    const fs::path other = srxr::openxr::registrationPath(dir_ / "old" / "SimRacingXR_Layer.json");
    const fs::path unrelated = dir_ / "x" / "XR_APILAYER_SOMEONE_else.json";
    store.add(srxr::openxr::registrationPath(manifest), 0);
    store.add(other, 0);
    store.add(unrelated, 0);
    std::string error;
    ASSERT_TRUE(srxr::openxr::unregisterLayer(store, manifest, error)) << error;
    EXPECT_EQ(store.find(srxr::openxr::registrationPath(manifest)), nullptr);
    EXPECT_NE(store.find(other), nullptr);
    EXPECT_NE(store.find(unrelated), nullptr);
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::RegisteredElsewhere);
}

TEST_F(LayerRegistrationTest, UT29_UnregisterAllRemovesEverySimRacingXREntry)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    const fs::path unrelated = dir_ / "x" / "XR_APILAYER_SOMEONE_else.json";
    store.add(srxr::openxr::registrationPath(manifest), 0);
    store.add(srxr::openxr::registrationPath(dir_ / "old-a" / "SimRacingXR_Layer.json"), 0);
    store.add(srxr::openxr::registrationPath(dir_ / "old-b" / "SimRacingXR_Layer.json"), 1);
    store.add(unrelated, 0);
    std::string error;
    ASSERT_TRUE(srxr::openxr::unregisterLayer(store, manifest, error, /*allSimRacingXREntries=*/true)) << error;
    EXPECT_EQ(countEntriesNamed(store, "SimRacingXR_Layer.json"), 0);
    EXPECT_NE(store.find(unrelated), nullptr) << "another vendor's layer was removed";
    EXPECT_EQ(srxr::openxr::queryRegistration(store, manifest).state, RegistrationState::NotRegistered);
}

TEST_F(LayerRegistrationTest, UT29_UnregisterRemovesAnEntryInAnotherCase)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    store.add(fs::path(upperAscii(srxr::openxr::registrationPath(manifest).string())), 0);
    std::string error;
    ASSERT_TRUE(srxr::openxr::unregisterLayer(store, manifest, error)) << error;
    EXPECT_TRUE(store.values.empty());
}

TEST_F(LayerRegistrationTest, UT29_UnregisterWorksWhenTheManifestIsGone)
{
    const fs::path manifest = makeLayer("bin");
    FakeRegistryStore store;
    std::string error;
    ASSERT_TRUE(srxr::openxr::registerLayer(store, manifest, error)) << error;
    fs::remove_all(manifest.parent_path());
    ASSERT_TRUE(srxr::openxr::unregisterLayer(store, manifest, error)) << error;
    EXPECT_TRUE(store.values.empty());
}

TEST_F(LayerRegistrationTest, UT29_UnregisterWithNothingToRemoveSucceeds)
{
    FakeRegistryStore store;
    store.add(dir_ / "x" / "XR_APILAYER_SOMEONE_else.json", 0);
    std::string error;
    EXPECT_TRUE(srxr::openxr::unregisterLayer(store, dir_ / "bin" / "SimRacingXR_Layer.json", error)) << error;
    EXPECT_TRUE(srxr::openxr::unregisterLayer(store, dir_ / "bin" / "SimRacingXR_Layer.json", error, true)) << error;
    EXPECT_EQ(store.values.size(), 1u);
}

TEST_F(LayerRegistrationTest, UT29_UnregisterReportsAFailedDelete)
{
    FakeRegistryStore store;
    const fs::path manifest = dir_ / "bin" / "SimRacingXR_Layer.json";
    store.add(srxr::openxr::registrationPath(manifest), 0);
    store.failDelete = true;
    std::string error;
    EXPECT_FALSE(srxr::openxr::unregisterLayer(store, manifest, error));
    EXPECT_FALSE(error.empty());
}
