// UT-36 (proposed; not yet in the plan): the launcher's Test mask (M3) panel without its
// UI, srxr_test_mask_logic (src/frontend/Launcher/TestMaskFile.h, TestMaskPanelConfig.h;
// milestone M3; SR-14, SR-01 through the layer's live box).
// Written from those headers, src/frontend/Launcher/README.md ("4. Test mask"),
// schemas/launcher.schema.json (testMaskPanel) and the layer's file format in
// src/varjo/FrameHook/MaskSettings.h, at 9780b1d; not from the .cpp files.
//
// Proposed row:
//   UT-36 | TestMaskFile, TestMaskPanelConfig (launcher Test mask panel) |
//   Parse, merge and write test-mask.cfg with comments, unknown and unmanaged keys, a
//   byte order mark and CRLF; turn hole size and per-axis sizes into box_size_m; throttle
//   writes while a slider is dragged; replace the file atomically through a replace that
//   fails; read the testMaskPanel section of launcher.json, good and broken, from the
//   user's copy and the bundled one; read what the launcher writes with the layer's own
//   parser |
//   Unmanaged lines, comments, BOM and line endings kept byte for byte; managed keys
//   rewritten on every line and missing ones appended in order; box_size_m = base x
//   hole size / 100; at most one write per interval while dragging and one on release; a
//   failed replace leaves the old file and no temp file; an unparseable file is kept as
//   .bak and replaced; numbers written with '.' in any locale; a bad section refused with
//   the field named, a missing one falls back to the bundled copy; the layer reads the
//   same values the launcher wrote
//
// Not covered here: the Windows replace (WinUtil.h replaceFile, MoveFileExW with 3 tries
// 10 ms apart on a sharing violation) and LauncherApp's ImGui panel; both are Windows only.
// writeFileAtomic is tested through its ReplaceFileFn seam and replaceFileStd.

#include <gtest/gtest.h>

#include "MaskSettings.h"  // the layer's parser, for the round trip (src/varjo/FrameHook/MaskSettings.cpp is built into this test)
#include "TestMaskFile.h"
#include "TestMaskPanelConfig.h"

#include <chrono>
#include <clocale>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <locale>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace srxr::frontend::testmask;

#ifndef SRXR_UT36_REPO_ROOT
#error "SRXR_UT36_REPO_ROOT must be defined (tests/unit/frontend/TestMask.cmake)"
#endif

namespace
{
BoxValues layerDefaults()
{
    BoxValues v;
    v.mode = Mode::PassThrough;
    const float c[3] = {0.0f, -0.35f, -0.5f}, s[3] = {0.6f, 0.35f, 0.4f};
    for (int i = 0; i < 3; ++i) {
        v.centerM[i] = c[i];
        v.sizeM[i] = s[i];
        v.rotationDeg[i] = 0.0f;
    }
    return v;
}

BoxValues sample()
{
    BoxValues v;
    v.mode = Mode::Mask;
    const float c[3] = {0.1f, -0.3f, -0.65f}, s[3] = {0.8f, 0.45f, 0.3f}, r[3] = {-12.5f, 15.0f, 7.25f};
    for (int i = 0; i < 3; ++i) {
        v.centerM[i] = c[i];
        v.sizeM[i] = s[i];
        v.rotationDeg[i] = r[i];
    }
    return v;
}

std::string readAll(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

void writeAll(const fs::path& p, const std::string& text)
{
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

std::vector<std::string> splitLines(const std::string& text)
{
    std::vector<std::string> lines;
    std::string line;
    for (char c : text) {
        if (c == '\n') {
            lines.push_back(line);
            line.clear();
        } else {
            line += c;
        }
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

size_t countLinesStartingWith(const std::string& text, const std::string& key)
{
    size_t n = 0;
    for (const std::string& l : splitLines(text)) {
        size_t i = 0;
        if (l.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;
        while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) ++i;
        if (l.compare(i, key.size(), key) == 0) {
            size_t j = i + key.size();
            while (j < l.size() && (l[j] == ' ' || l[j] == '\t')) ++j;
            if (j < l.size() && l[j] == '=') ++n;
        }
    }
    return n;
}

void expectValuesNear(const BoxValues& expected, const BoxValues& got)
{
    EXPECT_EQ(expected.mode, got.mode);
    for (int i = 0; i < 3; ++i) {
        EXPECT_NEAR(expected.centerM[i], got.centerM[i], 1e-4f) << "centre " << i;
        EXPECT_NEAR(expected.sizeM[i], got.sizeM[i], 1e-4f) << "size " << i;
        EXPECT_NEAR(expected.rotationDeg[i], got.rotationDeg[i], 1e-2f) << "rotation " << i;
    }
}

// A fresh folder under the system temp folder, removed afterwards.
class TempFolder
{
public:
    TempFolder()
    {
        std::random_device rd;
        path_ = fs::temp_directory_path() / ("srxr-ut36-" + std::to_string(rd()) + "-" + std::to_string(rd()));
        fs::create_directories(path_);
    }
    ~TempFolder()
    {
        std::error_code ec;
        fs::permissions(path_, fs::perms::owner_all, fs::perm_options::add, ec);
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

// Sets a locale with ',' as the decimal point for the C and C++ libraries while alive.
class CommaLocale
{
public:
    CommaLocale()
    {
        const char* old = std::setlocale(LC_ALL, nullptr);
        oldC_ = old != nullptr ? old : "C";
        for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "fr_FR.UTF-8", "German_Germany.1252", "de-DE"}) {
            if (std::setlocale(LC_ALL, name) != nullptr) {
                try {
                    oldCpp_ = std::locale::global(std::locale(name));
                } catch (const std::exception&) {
                }
                active_ = true;
                name_ = name;
                break;
            }
        }
    }
    ~CommaLocale()
    {
        std::setlocale(LC_ALL, oldC_.c_str());
        std::locale::global(oldCpp_);
    }
    bool active() const { return active_; }
    const std::string& name() const { return name_; }

private:
    std::string oldC_;
    std::locale oldCpp_ = std::locale::classic();
    bool active_ = false;
    std::string name_;
};
}  // namespace

// ---- Values, the size model, keys --------------------------------------------------

TEST(TestMaskValues, UT36_ModeWordsAreTheLayers)
{
    EXPECT_STREQ("off", toString(Mode::Off));
    EXPECT_STREQ("passthrough", toString(Mode::PassThrough));
    EXPECT_STREQ("mask", toString(Mode::Mask));
    Mode m = Mode::Off;
    EXPECT_TRUE(parseMode("mask", m));
    EXPECT_EQ(Mode::Mask, m);
    EXPECT_TRUE(parseMode("passthrough", m));
    EXPECT_EQ(Mode::PassThrough, m);
    EXPECT_TRUE(parseMode("off", m));
    EXPECT_EQ(Mode::Off, m);
    for (const char* bad : {"", "on", "pass-through", "masked"}) {
        m = Mode::Mask;
        EXPECT_FALSE(parseMode(bad, m)) << bad;
        EXPECT_EQ(Mode::Mask, m) << bad;
    }
    BoxValues a = sample(), b = sample();
    EXPECT_TRUE(a == b);
    b.rotationDeg[2] = 8.0f;
    EXPECT_TRUE(a != b);
}

TEST(TestMaskValues, UT36_HoleSizeIsBaseTimesFactor)
{
    PanelState st;
    st.mode = Mode::Mask;
    const float base[3] = {0.6f, 0.35f, 0.4f};
    for (int i = 0; i < 3; ++i) {
        st.baseSizeM[i] = base[i];
        st.centerM[i] = 0.1f * static_cast<float>(i);
        st.rotationDeg[i] = 5.0f * static_cast<float>(i);
    }
    for (float pct : {25.0f, 50.0f, 100.0f, 150.0f, 300.0f}) {
        st.scalePercent = pct;
        const BoxValues v = st.toValues();
        for (int i = 0; i < 3; ++i) {
            EXPECT_NEAR(base[i] * pct / 100.0f, v.sizeM[i], 1e-6f) << pct << "% axis " << i;
            EXPECT_FLOAT_EQ(st.centerM[i], v.centerM[i]);
            EXPECT_FLOAT_EQ(st.rotationDeg[i], v.rotationDeg[i]);
        }
        EXPECT_EQ(Mode::Mask, v.mode);
    }
    const PanelState back = PanelState::fromValues(sample());
    EXPECT_FLOAT_EQ(100.0f, back.scalePercent);
    for (int i = 0; i < 3; ++i) EXPECT_FLOAT_EQ(sample().sizeM[i], back.baseSizeM[i]);
    EXPECT_TRUE(back.toValues() == sample());
}

TEST(TestMaskValues, UT36_ManagedAndLayerKeys)
{
    for (const char* k : {"mode", "box_center_m", "box_size_m", "box_rotation_deg"}) {
        EXPECT_TRUE(isManagedKey(k)) << k;
        EXPECT_TRUE(isLayerKey(k)) << k;
    }
    for (const char* k : {"box_anchor", "force_alpha_one", "near_m", "far_m", "pose_match_mm", "pose_match_deg", "live_reload_ms"}) {
        EXPECT_FALSE(isManagedKey(k)) << k;
        EXPECT_TRUE(isLayerKey(k)) << k;
    }
    for (const char* k : {"", "box", "hole_size", "box_size"}) {
        EXPECT_FALSE(isManagedKey(k)) << k;
        EXPECT_FALSE(isLayerKey(k)) << k;
    }
    EXPECT_STREQ("test-mask.cfg", kFileName);
    const fs::path p = testMaskFilePath(fs::path("/data") / "x" / ".." / "root");
    EXPECT_EQ((fs::path("/data") / "root" / "SimRacingXR" / "config" / "test-mask.cfg").lexically_normal(), p);
    EXPECT_EQ(p, p.lexically_normal());
    EXPECT_TRUE(testMaskFilePath(fs::path()).empty());
}

// ---- Reading ------------------------------------------------------------------------

TEST(TestMaskParse, UT36_ReadsTheFileAsTheLayerDoes)
{
    const std::string text =
        "\xEF\xBB\xBF# written by hand\r\n"
        "mode = mask\r\n"
        "\r\n"
        "  box_center_m=0.1, -0.3 ,-0.65   # trailing comment\r\n"
        "box_size_m = 0.8, 0.45, 0.3\r\n"
        "box_rotation_deg = -12.5, 15, 7.25\r\n"
        "near_m = banana\r\n";  // the layer's other keys are left for the layer to check
    const ParseResult r = parseTestMaskText(text, layerDefaults());
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.error.empty());
    EXPECT_TRUE(r.warnings.empty());
    expectValuesNear(sample(), r.values);

    // Keys it lacks take the defaults given; a key given twice takes the last value.
    const ParseResult partial = parseTestMaskText("box_size_m = 1, 1, 1\nbox_size_m = 0.5, 0.5, 0.5\n", layerDefaults());
    ASSERT_TRUE(partial.ok) << partial.error;
    BoxValues expected = layerDefaults();
    for (float& s : expected.sizeM) s = 0.5f;
    expectValuesNear(expected, partial.values);

    const ParseResult empty = parseTestMaskText("", sample());
    ASSERT_TRUE(empty.ok);
    EXPECT_TRUE(empty.values == sample());
}

TEST(TestMaskParse, UT36_BadLinesAreRefusedNamingLineAndField)
{
    struct Case {
        const char* line;
        const char* field;
    };
    const Case cases[] = {
        {"mode = on", "mode"},
        {"box_size_m = 0, 1, 1", "box_size_m"},
        {"box_size_m = 1, -1, 1", "box_size_m"},
        {"box_size_m = 1, 1", "box_size_m"},
        {"box_center_m = a, b, c", "box_center_m"},
        {"box_center_m = 1, 2, 3, 4", "box_center_m"},
        {"box_rotation_deg = 1, 2", "box_rotation_deg"},
        {"box_rotation_deg = nan, 0, 0", "box_rotation_deg"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.line);
        const ParseResult r = parseTestMaskText(std::string("# header\nnear_m = 0.05\n") + c.line + "\n", layerDefaults());
        EXPECT_FALSE(r.ok);
        EXPECT_NE(std::string::npos, r.error.find("line 3")) << r.error;
        EXPECT_NE(std::string::npos, r.error.find(c.field)) << r.error;
        EXPECT_TRUE(r.values == layerDefaults());
    }
    const ParseResult noEquals = parseTestMaskText("mode = mask\nthis line has no equals\n", layerDefaults());
    EXPECT_FALSE(noEquals.ok);
    EXPECT_NE(std::string::npos, noEquals.error.find("line 2")) << noEquals.error;
    EXPECT_TRUE(noEquals.values == layerDefaults());
}

TEST(TestMaskParse, UT36_UnknownKeyIsAWarningNotARefusal)
{
    const ParseResult r = parseTestMaskText("mode = mask\nhole_tint = red\nbox_size_m = 0.5, 0.5, 0.5\n", layerDefaults());
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(1u, r.warnings.size());
    EXPECT_NE(std::string::npos, r.warnings[0].find("line 2")) << r.warnings[0];
    EXPECT_NE(std::string::npos, r.warnings[0].find("hole_tint")) << r.warnings[0];
    EXPECT_EQ(Mode::Mask, r.values.mode);
    EXPECT_FLOAT_EQ(0.5f, r.values.sizeM[0]);
    // A comment that looks like a key is a comment.
    const ParseResult c = parseTestMaskText("# mode = off\n#box_size_m = 0\n", layerDefaults());
    ASSERT_TRUE(c.ok) << c.error;
    EXPECT_TRUE(c.warnings.empty());
    EXPECT_TRUE(c.values == layerDefaults());
}

// ---- Writing ------------------------------------------------------------------------

TEST(TestMaskWrite, UT36_NumbersUseADotRoundAndDropTrailingZeros)
{
    EXPECT_EQ("0.35", formatNumber(0.35f, 4));
    EXPECT_EQ("-0.5", formatNumber(-0.5f, 4));
    EXPECT_EQ("1", formatNumber(1.0f, 4));
    EXPECT_EQ("0", formatNumber(0.0f, 4));
    EXPECT_EQ("0", formatNumber(-0.0f, 4));
    EXPECT_EQ("0", formatNumber(-0.00001f, 4));  // never "-0"
    EXPECT_EQ("0.1235", formatNumber(0.123456f, 4));
    EXPECT_EQ("12.35", formatNumber(12.3456f, 2));
    EXPECT_EQ("100", formatNumber(100.0f, 2));
    EXPECT_EQ("-180", formatNumber(-180.0f, 2));
    const float triple[3] = {0.0f, -0.35f, -0.5f};
    EXPECT_EQ("0, -0.35, -0.5", formatTriple(triple, 4));
    // The managed keys: mode as a word, metres to 0.1 mm, degrees to 0.01.
    BoxValues v = sample();
    v.centerM[0] = 0.123456f;
    v.rotationDeg[0] = 12.3456f;
    EXPECT_EQ("mask", managedValueText(kKeyMode, v));
    EXPECT_EQ("0.1235, -0.3, -0.65", managedValueText(kKeyCenter, v));
    EXPECT_EQ("0.8, 0.45, 0.3", managedValueText(kKeySize, v));
    EXPECT_EQ("12.35, 15, 7.25", managedValueText(kKeyRotation, v));
}

TEST(TestMaskWrite, UT36_NumbersUseADotInACommaLocale)
{
    CommaLocale comma;
    ASSERT_TRUE(comma.active()) << "no locale with a decimal comma on this machine";
    char probe[16];
    std::snprintf(probe, sizeof(probe), "%.1f", 0.5);
    EXPECT_STREQ("0,5", probe) << "the locale " << comma.name() << " should use a decimal comma";
    EXPECT_EQ("0.35", formatNumber(0.35f, 4));
    EXPECT_EQ("-12.5", formatNumber(-12.5f, 2));
    const std::string text = newFileText(sample());
    const ParseResult back = parseTestMaskText(text, layerDefaults());
    ASSERT_TRUE(back.ok) << back.error << "\n" << text;
    expectValuesNear(sample(), back.values);
    EXPECT_NE(std::string::npos, text.find("box_size_m = 0.8, 0.45, 0.3")) << text;
}

TEST(TestMaskWrite, UT36_MergeKeepsEveryOtherLineByteForByte)
{
    const std::string current =
        "\xEF\xBB\xBF# my notes\r\n"
        "mode = passthrough   # needs a restart\r\n"
        "near_m = 0.05\r\n"
        "\r\n"
        "box_size_m = 1, 1, 1\r\n"
        "   # indented comment, mode = off\r\n"
        "hole_tint = red\r\n"
        "box_size_m = 2, 2, 2\r\n";
    const std::string merged = mergeTestMaskText(current, sample());
    const std::vector<std::string> lines = splitLines(merged);
    ASSERT_GE(lines.size(), 10u) << merged;
    EXPECT_EQ("\xEF\xBB\xBF# my notes\r", lines[0]);
    EXPECT_EQ(0u, lines[1].find("mode = mask")) << lines[1];
    EXPECT_NE(std::string::npos, lines[1].find("# needs a restart")) << lines[1];
    EXPECT_EQ("near_m = 0.05\r", lines[2]);
    EXPECT_EQ("\r", lines[3]);
    EXPECT_EQ("box_size_m = 0.8, 0.45, 0.3\r", lines[4]);
    EXPECT_EQ("   # indented comment, mode = off\r", lines[5]);
    EXPECT_EQ("hole_tint = red\r", lines[6]);
    EXPECT_EQ("box_size_m = 0.8, 0.45, 0.3\r", lines[7]);  // a key given twice gets the value on every line
    // The missing managed keys appended at the end, in order, with the file's CRLF.
    EXPECT_EQ("box_center_m = 0.1, -0.3, -0.65\r", lines[8]);
    EXPECT_EQ("box_rotation_deg = -12.5, 15, 7.25\r", lines[9]);
    EXPECT_EQ(10u, lines.size()) << merged;
    EXPECT_EQ(std::string::npos, merged.find("\n\n")) << "no bare LF inside a CRLF file";
    for (size_t i = 0; i < merged.size(); ++i) {
        if (merged[i] == '\n') EXPECT_TRUE(i > 0 && merged[i - 1] == '\r') << "LF without CR at " << i;
    }
    const ParseResult back = parseTestMaskText(merged, layerDefaults());
    ASSERT_TRUE(back.ok) << back.error;
    expectValuesNear(sample(), back.values);
}

TEST(TestMaskWrite, UT36_MergeAppendsInOrderWithTheFilesLineEndings)
{
    const std::string lf = mergeTestMaskText("near_m = 0.05\n", sample());
    EXPECT_EQ(std::string::npos, lf.find('\r'));
    const size_t mode = lf.find("mode = mask\n"), centre = lf.find("box_center_m ="), size = lf.find("box_size_m ="), rot = lf.find("box_rotation_deg =");
    ASSERT_NE(std::string::npos, mode) << lf;
    EXPECT_EQ(0u, lf.find("near_m = 0.05\n"));
    EXPECT_LT(mode, centre);
    EXPECT_LT(centre, size);
    EXPECT_LT(size, rot);
    // No newline at the end of the old text: its last line stays whole.
    const std::string noNewline = mergeTestMaskText("near_m = 0.05", sample());
    EXPECT_EQ(1u, countLinesStartingWith(noNewline, "near_m")) << noNewline;
    EXPECT_NE(std::string::npos, noNewline.find("near_m = 0.05\n")) << noNewline;
    const ParseResult back = parseTestMaskText(noNewline, layerDefaults());
    ASSERT_TRUE(back.ok) << back.error << "\n" << noNewline;
    expectValuesNear(sample(), back.values);
    // Merging twice changes nothing more.
    EXPECT_EQ(lf, mergeTestMaskText(lf, sample()));
    // Empty text: a new file.
    EXPECT_EQ(newFileText(sample()), mergeTestMaskText("", sample()));
}

TEST(TestMaskWrite, UT36_NewFileHasACommentHeaderAndTheFourKeys)
{
    const std::string text = newFileText(sample());
    ASSERT_FALSE(text.empty());
    EXPECT_EQ('#', text[0]);
    for (const char* k : {kKeyMode, kKeyCenter, kKeySize, kKeyRotation}) EXPECT_EQ(1u, countLinesStartingWith(text, k)) << k << "\n" << text;
    const ParseResult back = parseTestMaskText(text, layerDefaults());
    ASSERT_TRUE(back.ok) << back.error;
    EXPECT_TRUE(back.warnings.empty());
    expectValuesNear(sample(), back.values);
}

// ---- Throttle -----------------------------------------------------------------------

TEST(TestMaskThrottle, UT36_AtMostOncePerIntervalWhileDraggingAndOnceOnRelease)
{
    WriteThrottle t(100);
    EXPECT_EQ(100, t.interval());
    EXPECT_FALSE(t.pending());
    EXPECT_FALSE(t.shouldWrite(0, true));
    EXPECT_FALSE(t.shouldWrite(0, false));
    t.changed();
    EXPECT_TRUE(t.pending());
    EXPECT_TRUE(t.shouldWrite(0, true));  // nothing written yet
    t.written(0);
    EXPECT_FALSE(t.pending());
    t.changed();
    EXPECT_FALSE(t.shouldWrite(50, true));
    EXPECT_FALSE(t.shouldWrite(99, true));
    EXPECT_TRUE(t.shouldWrite(100, true));
    t.written(100);
    t.changed();
    EXPECT_TRUE(t.shouldWrite(120, false));  // released: at once
    t.written(120);
    EXPECT_FALSE(t.shouldWrite(500, false));
    t.changed();
    t.discard();
    EXPECT_FALSE(t.pending());
    EXPECT_FALSE(t.shouldWrite(1000, false));

    // A one-second drag at 60 Hz with a change every frame, then release.
    WriteThrottle drag(100);
    int writes = 0;
    int64_t lastWrite = -1000;
    for (int frame = 0; frame <= 60; ++frame) {
        const int64_t now = frame * 1000 / 60;
        drag.changed();
        if (drag.shouldWrite(now, true)) {
            EXPECT_GE(now - lastWrite, 100) << "two writes closer than the interval";
            lastWrite = now;
            drag.written(now);
            ++writes;
        }
    }
    EXPECT_GE(writes, 9);
    EXPECT_LE(writes, 11);
    const bool pendingAtRelease = drag.pending();
    if (pendingAtRelease) {
        EXPECT_TRUE(drag.shouldWrite(1001, false));
        drag.written(1001);
    }
    EXPECT_FALSE(drag.shouldWrite(1002, false));

    // Interval 0: every change is written.
    WriteThrottle every;
    EXPECT_EQ(0, every.interval());
    for (int64_t now = 0; now < 5; ++now) {
        every.changed();
        EXPECT_TRUE(every.shouldWrite(now, true)) << now;
        every.written(now);
    }
    every.setInterval(250);
    EXPECT_EQ(250, every.interval());
}

// ---- Files ----------------------------------------------------------------------------

namespace
{
fs::path tmpOf(const fs::path& file) { return fs::path(file.string() + ".tmp"); }
fs::path bakOf(const fs::path& file) { return fs::path(file.string() + ".bak"); }

struct RecordingReplace {
    int calls = 0;
    fs::path from, to;
    bool fail = false;
    ReplaceFileFn fn()
    {
        return [this](const fs::path& f, const fs::path& t, std::string& error) {
            ++calls;
            from = f;
            to = t;
            if (fail) {
                error = "UT-36 injected sharing violation";
                return false;
            }
            return replaceFileStd(f, t, error);
        };
    }
};
}  // namespace

TEST(TestMaskFiles, UT36_WriteFileAtomicCreatesTheFolderAndReplacesInOneStep)
{
    TempFolder dir;
    const fs::path file = dir.path() / "SimRacingXR" / "config" / "test-mask.cfg";
    RecordingReplace replace;
    std::string error;
    const std::string text = "mode = mask\r\nbox_size_m = 0.5, 0.5, 0.5\r\n";
    ASSERT_TRUE(writeFileAtomic(file, text, replace.fn(), error)) << error;
    EXPECT_EQ(text, readAll(file));  // byte for byte, CRLF kept
    EXPECT_EQ(1, replace.calls);
    EXPECT_EQ(tmpOf(file), replace.from);
    EXPECT_EQ(file, replace.to);
    EXPECT_FALSE(fs::exists(tmpOf(file)));
    // Over an existing file.
    ASSERT_TRUE(writeFileAtomic(file, "mode = off\n", replace.fn(), error)) << error;
    EXPECT_EQ("mode = off\n", readAll(file));
    EXPECT_FALSE(fs::exists(tmpOf(file)));
}

TEST(TestMaskFiles, UT36_FailedReplaceKeepsTheOldFileAndLeavesNoTemp)
{
    TempFolder dir;
    const fs::path file = dir.path() / "test-mask.cfg";
    writeAll(file, "mode = passthrough\n");
    RecordingReplace replace;
    replace.fail = true;
    std::string error;
    EXPECT_FALSE(writeFileAtomic(file, "mode = mask\n", replace.fn(), error));
    EXPECT_FALSE(error.empty());
    EXPECT_GE(replace.calls, 1);
    EXPECT_EQ("mode = passthrough\n", readAll(file));
    EXPECT_FALSE(fs::exists(tmpOf(file)));

    const WriteResult w = writeTestMaskFile(file, sample(), replace.fn());
    EXPECT_FALSE(w.ok);
    EXPECT_FALSE(w.error.empty());
    EXPECT_EQ("mode = passthrough\n", readAll(file));
    EXPECT_FALSE(fs::exists(tmpOf(file)));
}

TEST(TestMaskFiles, UT36_ReplaceFileStdReplacesAnExistingFile)
{
    TempFolder dir;
    writeAll(dir.path() / "a", "new");
    writeAll(dir.path() / "b", "old");
    std::string error;
    ASSERT_TRUE(replaceFileStd(dir.path() / "a", dir.path() / "b", error)) << error;
    EXPECT_EQ("new", readAll(dir.path() / "b"));
    EXPECT_FALSE(fs::exists(dir.path() / "a"));
    EXPECT_FALSE(replaceFileStd(dir.path() / "missing", dir.path() / "b", error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ("new", readAll(dir.path() / "b"));
}

TEST(TestMaskFiles, UT36_LoadReportsMissingGoodAndBadFiles)
{
    TempFolder dir;
    const fs::path file = dir.path() / "test-mask.cfg";
    const LoadResult none = loadTestMaskFile(file, layerDefaults());
    EXPECT_FALSE(none.exists);
    EXPECT_TRUE(none.ok);
    EXPECT_TRUE(none.values == layerDefaults());

    writeAll(file, newFileText(sample()) + "hole_tint = red\n");
    const LoadResult good = loadTestMaskFile(file, layerDefaults());
    EXPECT_TRUE(good.exists);
    ASSERT_TRUE(good.ok) << good.error;
    expectValuesNear(sample(), good.values);
    ASSERT_EQ(1u, good.warnings.size());
    EXPECT_NE(std::string::npos, good.warnings[0].find("hole_tint"));

    writeAll(file, "mode = mask\nbox_size_m = 0, 0, 0\n");
    const LoadResult bad = loadTestMaskFile(file, layerDefaults());
    EXPECT_TRUE(bad.exists);
    EXPECT_FALSE(bad.ok);
    EXPECT_NE(std::string::npos, bad.error.find("box_size_m")) << bad.error;
    EXPECT_TRUE(bad.values == layerDefaults());
}

TEST(TestMaskFiles, UT36_WriteMergesIntoTheFileAsItIsNow)
{
    TempFolder dir;
    const fs::path file = dir.path() / "SimRacingXR" / "config" / "test-mask.cfg";
    // No file: created.
    WriteResult w = writeTestMaskFile(file, sample(), replaceFileStd);
    ASSERT_TRUE(w.ok) << w.error;
    EXPECT_FALSE(w.replacedUnreadable);
    LoadResult l = loadTestMaskFile(file, layerDefaults());
    ASSERT_TRUE(l.ok) << l.error;
    expectValuesNear(sample(), l.values);

    // Edited by hand meanwhile: the edits are kept, only managed lines change.
    writeAll(file, "# mine\nnear_m = 0.07\nbox_size_m = 1, 1, 1\n");
    BoxValues other = sample();
    other.sizeM[0] = 0.25f;
    w = writeTestMaskFile(file, other, nullptr);  // empty replace: the default (replaceFileStd)
    ASSERT_TRUE(w.ok) << w.error;
    const std::string text = readAll(file);
    EXPECT_EQ(0u, text.find("# mine\nnear_m = 0.07\nbox_size_m = 0.25, 0.45, 0.3\n")) << text;
    EXPECT_FALSE(fs::exists(tmpOf(file)));
    EXPECT_FALSE(fs::exists(bakOf(file)));
}

TEST(TestMaskFiles, UT36_UnparseableFileIsKeptAsBakAndReplaced)
{
    TempFolder dir;
    const fs::path file = dir.path() / "test-mask.cfg";
    const std::string broken = "# hand edit\nmode = mask\nthis has no equals sign\n";
    writeAll(file, broken);
    const WriteResult w = writeTestMaskFile(file, sample(), replaceFileStd);
    ASSERT_TRUE(w.ok) << w.error;
    EXPECT_TRUE(w.replacedUnreadable);
    EXPECT_EQ(bakOf(file), w.backup);
    EXPECT_EQ(broken, readAll(bakOf(file)));
    EXPECT_EQ(newFileText(sample()), readAll(file));
    EXPECT_FALSE(fs::exists(tmpOf(file)));
}

#ifndef _WIN32
TEST(TestMaskFiles, UT36_FileThatCantBeReadIsLeftAlone)
{
    TempFolder dir;
    const fs::path file = dir.path() / "test-mask.cfg";
    writeAll(file, "mode = passthrough\n");
    fs::permissions(file, fs::perms::none);
    if (std::ifstream(file).good()) {
        fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
        GTEST_SKIP() << "running with rights that read any file (root)";
    }
    const WriteResult w = writeTestMaskFile(file, sample(), replaceFileStd);
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_FALSE(w.ok);
    EXPECT_FALSE(w.error.empty());
    EXPECT_EQ("mode = passthrough\n", readAll(file));
    EXPECT_FALSE(fs::exists(bakOf(file)));
}
#endif

// ---- Panel config (launcher.json testMaskPanel) ----------------------------------------

namespace
{
std::string shippedLauncherJson() { return readAll(fs::path(SRXR_UT36_REPO_ROOT) / "config" / "launcher.json"); }

// The shipped file with one piece of text replaced (must be found).
std::string shippedWith(const std::string& from, const std::string& to)
{
    std::string text = shippedLauncherJson();
    const size_t at = text.find(from);
    EXPECT_NE(std::string::npos, at) << "not in config/launcher.json: " << from;
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

// The shipped file without its testMaskPanel section.
std::string shippedWithoutSection()
{
    std::string text = shippedLauncherJson();
    const size_t key = text.find("\"testMaskPanel\"");
    EXPECT_NE(std::string::npos, key);
    size_t comma = text.rfind(',', key);
    size_t open = text.find('{', key);
    int depth = 0;
    size_t end = open;
    for (; end < text.size(); ++end) {
        if (text[end] == '{') ++depth;
        if (text[end] == '}' && --depth == 0) break;
    }
    text.erase(comma, end + 1 - comma);
    return text;
}
}  // namespace

TEST(TestMaskPanelConfig, UT36_ShippedSectionHasTheDocumentedValues)
{
    const PanelConfigResult r = parsePanelConfig(shippedLauncherJson());
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(r.sectionMissing);
    EXPECT_EQ(100, r.config.writeIntervalMs);
    expectValuesNear(layerDefaults(), r.config.defaults);
    EXPECT_EQ(Mode::PassThrough, r.config.defaults.mode);
    EXPECT_FLOAT_EQ(25.0f, r.config.holeScalePercent.min);
    EXPECT_FLOAT_EQ(300.0f, r.config.holeScalePercent.max);
    EXPECT_FLOAT_EQ(5.0f, r.config.boxSizeCm.min);
    EXPECT_FLOAT_EQ(150.0f, r.config.boxSizeCm.max);
    EXPECT_FLOAT_EQ(-150.0f, r.config.boxCenterCm.min);
    EXPECT_FLOAT_EQ(150.0f, r.config.boxCenterCm.max);
    EXPECT_FLOAT_EQ(-90.0f, r.config.pitchRollDeg.min);
    EXPECT_FLOAT_EQ(90.0f, r.config.pitchRollDeg.max);
    EXPECT_FLOAT_EQ(-180.0f, r.config.yawDeg.min);
    EXPECT_FLOAT_EQ(180.0f, r.config.yawDeg.max);
}

TEST(TestMaskPanelConfig, UT36_BrokenSectionIsRefusedNamingTheField)
{
    struct Case {
        const char* from;
        const char* to;
        const char* field;
    };
    const Case cases[] = {
        {"\"writeIntervalMs\": 100", "\"writeIntervalMs\": 5", "writeIntervalMs"},
        {"\"writeIntervalMs\": 100", "\"writeIntervalMs\": 2001", "writeIntervalMs"},
        {"\"writeIntervalMs\": 100", "\"writeIntervalMs\": 100.5", "writeIntervalMs"},
        {"\"writeIntervalMs\": 100,", "", "writeIntervalMs"},
        {"\"writeIntervalMs\": 100,", "\"writeIntervalMs\": 100, \"extra\": 1,", "extra"},
        {"\"mode\": \"passthrough\"", "\"mode\": \"on\"", "mode"},
        {"\"boxSizeM\": [0.6, 0.35, 0.4]", "\"boxSizeM\": [0.6, 0.35]", "boxSizeM"},
        {"\"boxSizeM\": [0.6, 0.35, 0.4]", "\"boxSizeM\": [0.6, 0, 0.4]", "boxSizeM"},
        {"\"boxCenterM\": [0.0, -0.35, -0.5]", "\"boxCenterM\": [2.0, -0.35, -0.5]", "boxCenterM"},
        {"\"boxRotationDeg\": [0.0, 0.0, 0.0]", "\"boxRotationDeg\": [0.0, 120.0, 0.0]", "boxRotationDeg"},
        {"\"yawDeg\": { \"min\": -180, \"max\": 180 }", "\"yawDeg\": { \"min\": 180, \"max\": -180 }", "yawDeg"},
        {"\"yawDeg\": { \"min\": -180, \"max\": 180 }", "\"yawDeg\": { \"min\": -180 }", "yawDeg"},
        {"\"holeScalePercent\": { \"min\": 25, \"max\": 300 }", "\"holeScalePercent\": { \"min\": 0, \"max\": 300 }", "holeScalePercent"},
        {"\"holeScalePercent\": { \"min\": 25, \"max\": 300 }", "\"holeScalePercent\": { \"min\": 110, \"max\": 300 }", "holeScalePercent"},
        {"\"boxSizeCm\": { \"min\": 5, \"max\": 150 }", "\"boxSizeCm\": { \"min\": 0, \"max\": 150 }", "boxSizeCm"},
        {"\"boxSizeCm\": { \"min\": 5, \"max\": 150 }", "\"boxSizeCm\": { \"min\": 5, \"max\": 50 }", "boxSize"},  // default 60 cm outside
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.to);
        const PanelConfigResult r = parsePanelConfig(shippedWith(c.from, c.to));
        EXPECT_FALSE(r.ok);
        EXPECT_FALSE(r.sectionMissing);
        EXPECT_NE(std::string::npos, r.error.find("testMaskPanel")) << r.error;
        EXPECT_NE(std::string::npos, r.error.find(c.field)) << r.error;
    }
    const PanelConfigResult notJson = parsePanelConfig("{ \"testMaskPanel\": ");
    EXPECT_FALSE(notJson.ok);
    EXPECT_FALSE(notJson.sectionMissing);
    EXPECT_FALSE(notJson.error.empty());
    const PanelConfigResult missing = parsePanelConfig(shippedWithoutSection());
    EXPECT_FALSE(missing.ok);
    EXPECT_TRUE(missing.sectionMissing);
}

TEST(TestMaskPanelConfig, UT36_LoadPrefersTheUsersCopyAndFallsBackWhenItHasNoSection)
{
    const fs::path dataRoot = fs::path("/fake/local");
    const fs::path exeDir = fs::path("/fake/bundle");
    const fs::path user = (dataRoot / "SimRacingXR" / "config" / "launcher.json").lexically_normal();
    const fs::path bundled = (exeDir / "config" / "launcher.json").lexically_normal();
    std::map<std::string, std::optional<std::string>> files;
    const IsFileFn isFile = [&](const fs::path& p) { return files.count(p.lexically_normal().generic_string()) != 0; };
    const ReadTextFn readText = [&](const fs::path& p) -> std::optional<std::string> {
        const auto it = files.find(p.lexically_normal().generic_string());
        return it == files.end() ? std::nullopt : it->second;
    };
    const std::string u = user.generic_string(), b = bundled.generic_string();
    const std::string userText = shippedWith("\"writeIntervalMs\": 100", "\"writeIntervalMs\": 40");

    // Only the bundled copy.
    files[b] = shippedLauncherJson();
    PanelConfigLoad l = loadPanelConfig(dataRoot, exeDir, isFile, readText);
    ASSERT_TRUE(l.ok) << l.error;
    EXPECT_EQ(bundled, l.source.lexically_normal());
    EXPECT_EQ(100, l.config.writeIntervalMs);

    // The user's copy wins.
    files[u] = userText;
    l = loadPanelConfig(dataRoot, exeDir, isFile, readText);
    ASSERT_TRUE(l.ok) << l.error;
    EXPECT_EQ(user, l.source.lexically_normal());
    EXPECT_EQ(40, l.config.writeIntervalMs);

    // A user copy without the section is skipped with a note.
    files[u] = shippedWithoutSection();
    l = loadPanelConfig(dataRoot, exeDir, isFile, readText);
    ASSERT_TRUE(l.ok) << l.error;
    EXPECT_EQ(bundled, l.source.lexically_normal());
    EXPECT_FALSE(l.notes.empty());

    // A broken or unreadable user copy is refused, not skipped, and named.
    files[u] = shippedWith("\"yawDeg\": { \"min\": -180, \"max\": 180 }", "\"yawDeg\": { \"min\": 180, \"max\": -180 }");
    l = loadPanelConfig(dataRoot, exeDir, isFile, readText);
    EXPECT_FALSE(l.ok);
    EXPECT_NE(std::string::npos, l.error.find("yawDeg")) << l.error;
    EXPECT_NE(std::string::npos, l.error.find("launcher.json")) << l.error;
    files[u] = std::string("{ not json");
    l = loadPanelConfig(dataRoot, exeDir, isFile, readText);
    EXPECT_FALSE(l.ok);
    EXPECT_NE(std::string::npos, l.error.find("launcher.json")) << l.error;
    files[u] = std::nullopt;  // exists, can't be read
    l = loadPanelConfig(dataRoot, exeDir, isFile, readText);
    EXPECT_FALSE(l.ok);
    EXPECT_FALSE(l.error.empty());

    // Neither file: no config, with a reason.
    files.clear();
    l = loadPanelConfig(dataRoot, exeDir, isFile, readText);
    EXPECT_FALSE(l.ok);
    EXPECT_FALSE(l.error.empty());

    // The std::filesystem versions.
    TempFolder dir;
    writeAll(dir.path() / "x.json", "{}");
    EXPECT_TRUE(isFileStd(dir.path() / "x.json"));
    EXPECT_FALSE(isFileStd(dir.path()));
    EXPECT_FALSE(isFileStd(dir.path() / "missing"));
    EXPECT_EQ(std::optional<std::string>("{}"), readTextFileStd(dir.path() / "x.json"));
    EXPECT_FALSE(readTextFileStd(dir.path() / "missing").has_value());
}

// ---- The layer reads what the launcher writes ------------------------------------------

namespace
{
srxr::LayerMode layerMode(Mode m)
{
    return m == Mode::Off ? srxr::LayerMode::Off : m == Mode::Mask ? srxr::LayerMode::Mask : srxr::LayerMode::PassThrough;
}

void expectLayerReads(const std::string& text, const BoxValues& v)
{
    srxr::MaskSettings s = srxr::defaultMaskSettings();
    std::string error;
    ASSERT_TRUE(srxr::parseMaskSettingsText(text, s, error)) << error << "\n" << text;
    EXPECT_EQ(layerMode(v.mode), s.mode);
    for (int i = 0; i < 3; ++i) {
        EXPECT_NEAR(v.centerM[i], s.boxCenterM[i], 1e-4f) << "centre " << i;
        EXPECT_NEAR(v.sizeM[i], s.boxSizeM[i], 1e-4f) << "size " << i;
        EXPECT_NEAR(v.rotationDeg[i], s.boxRotationDeg[i], 1e-2f) << "rotation " << i;
    }
}
}  // namespace

TEST(TestMaskLayerRoundTrip, UT36_LayerParsesWhatTheLauncherWrites)
{
    expectLayerReads(newFileText(sample()), sample());
    // Merged into a file with the layer's other keys, CRLF and a BOM.
    const std::string current = "\xEF\xBB\xBF# rig\r\nnear_m = 0.05\r\nfar_m = 100\r\nforce_alpha_one = true\r\nlive_reload_ms = 250\r\nmode = off\r\n";
    expectLayerReads(mergeTestMaskText(current, sample()), sample());
    // Hole size slider at the ends of its default range, and the extreme tilts.
    PanelState st = PanelState::fromValues(layerDefaults());
    st.mode = Mode::Mask;
    for (float pct : {25.0f, 300.0f}) {
        st.scalePercent = pct;
        st.rotationDeg[0] = -180.0f;
        st.rotationDeg[1] = 90.0f;
        st.rotationDeg[2] = -90.0f;
        SCOPED_TRACE(pct);
        expectLayerReads(newFileText(st.toValues()), st.toValues());
    }
    // In a comma locale too.
    CommaLocale comma;
    ASSERT_TRUE(comma.active());
    expectLayerReads(mergeTestMaskText(current, sample()), sample());
}

TEST(TestMaskLayerRoundTrip, UT36_BundledDefaultsMatchTheLayersDefaults)
{
    const PanelConfigResult r = parsePanelConfig(shippedLauncherJson());
    ASSERT_TRUE(r.ok) << r.error;
    const srxr::MaskSettings d = srxr::defaultMaskSettings();
    EXPECT_EQ(layerMode(r.config.defaults.mode), d.mode);
    for (int i = 0; i < 3; ++i) {
        EXPECT_FLOAT_EQ(d.boxCenterM[i], r.config.defaults.centerM[i]) << i;
        EXPECT_FLOAT_EQ(d.boxSizeM[i], r.config.defaults.sizeM[i]) << i;
        EXPECT_FLOAT_EQ(d.boxRotationDeg[i], r.config.defaults.rotationDeg[i]) << i;
    }
}

// ---- The layer's size limit and failed writes (review findings 3 and 4) -----------------

TEST(TestMaskLimits, UT36_SizesAboveTheLayersLimitAreClampedAndTheLayerAcceptsTheFile)
{
    const PanelConfigResult cfg = parsePanelConfig(shippedLauncherJson());
    ASSERT_TRUE(cfg.ok) << cfg.error;
    EXPECT_FLOAT_EQ(srxr::kMaxMaskBoxSizeM, cfg.config.maxBoxSizeM);

    PanelState s = PanelState::fromValues(layerDefaults());
    s.baseSizeM[0] = 2.0f;  // e.g. read from the file
    s.scalePercent = 300.0f;
    BoxValues v = s.toValues();
    EXPECT_TRUE(clampBoxSize(v, cfg.config.maxBoxSizeM));
    EXPECT_FLOAT_EQ(cfg.config.maxBoxSizeM, v.sizeM[0]);
    EXPECT_FLOAT_EQ(0.35f * 3.0f, v.sizeM[1]);
    EXPECT_FALSE(clampBoxSize(v, cfg.config.maxBoxSizeM));
    BoxValues unlimited = s.toValues();
    EXPECT_FALSE(clampBoxSize(unlimited, 0.0f));

    srxr::MaskSettings layer = srxr::defaultMaskSettings();
    std::string error;
    EXPECT_TRUE(srxr::parseMaskSettingsText(newFileText(v), layer, error)) << error;

    // A file above the limit is unreadable for the launcher, as for the layer.
    EXPECT_TRUE(parseTestMaskText("box_size_m = 6, 1, 1\n", layerDefaults()).ok);
    EXPECT_FALSE(parseTestMaskText("box_size_m = 6, 1, 1\n", layerDefaults(), cfg.config.maxBoxSizeM).ok);
    EXPECT_TRUE(parseTestMaskText("box_size_m = 5, 1, 1\n", layerDefaults(), cfg.config.maxBoxSizeM).ok);

    // Ranges that could pass the limit, or a larger default, are refused.
    for (const auto& c : {std::make_pair(std::string("\"maxBoxSizeM\": 5.0"), std::string("\"maxBoxSizeM\": 4.0")),
                          std::make_pair(std::string("\"maxBoxSizeM\": 5.0"), std::string("\"maxBoxSizeM\": 0")),
                          std::make_pair(std::string("\"maxBoxSizeM\": 5.0,"), std::string(""))}) {
        SCOPED_TRACE(c.second);
        const PanelConfigResult r = parsePanelConfig(shippedWith(c.first, c.second));
        EXPECT_FALSE(r.ok);
        EXPECT_NE(std::string::npos, r.error.find("testMaskPanel")) << r.error;
    }
}

TEST(TestMaskLimits, UT36_AFailedWriteStaysPendingAndIsRetriedAfterTheInterval)
{
    WriteThrottle t(100);
    t.changed();
    ASSERT_TRUE(t.shouldWrite(0, false));
    t.failed(0);  // the write on release failed
    EXPECT_TRUE(t.pending());
    EXPECT_TRUE(t.lastFailed());
    EXPECT_FALSE(t.shouldWrite(50, false));  // rate-limited even though the slider is released
    EXPECT_TRUE(t.shouldWrite(100, false));
    t.written(100);
    EXPECT_FALSE(t.pending());
    EXPECT_FALSE(t.lastFailed());
    t.changed();
    EXPECT_TRUE(t.shouldWrite(101, false));  // after a success, a release writes at once again
}
