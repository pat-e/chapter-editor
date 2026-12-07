#include "chapters.hpp"
#include "cli.hpp"
#include "process.hpp"

#include <atomic>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond "\n";    \
            ++g_failures;                                                                \
        }                                                                                \
    } while (false)

#define CHECK_EQ(actual, expected)                                                       \
    do {                                                                                 \
        auto _a = (actual);                                                              \
        auto _e = (expected);                                                            \
        if (!(_a == _e)) {                                                               \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #actual        \
                      << " == " << _a << " (expected " << _e << ")\n";                   \
            ++g_failures;                                                                \
        }                                                                                \
    } while (false)

void testTimeFormattingAndParsing() {
    CHECK_EQ(formatTimeXML(0.0), std::string("00:00:00.000000000"));
    CHECK_EQ(formatTimeDisplay(0.0), std::string("00:00:00.000"));

    // Rounding boundary checks: must never emit :60.000
    CHECK_EQ(formatTimeDisplay(59.9999), std::string("00:01:00.000"));
    CHECK_EQ(formatTimeDisplay(3599.9999), std::string("01:00:00.000"));
    CHECK_EQ(formatTimeXML(59.9999999999), std::string("00:01:00.000000000"));

    // Multi-hour and clamping checks
    CHECK_EQ(formatTimeXML(3661.25), std::string("01:01:01.250000000"));
    CHECK_EQ(formatTimeXML(-5.0), std::string("00:00:00.000000000"));
    CHECK_EQ(formatTimeDisplay(std::numeric_limits<double>::quiet_NaN()), std::string("00:00:00.000"));
    CHECK_EQ(formatTimeDisplay(std::numeric_limits<double>::infinity()), std::string("00:00:00.000"));

    double secs = 0.0;
    CHECK(parseTime("00:01:30.500", secs));
    CHECK(std::abs(secs - 90.5) < 1e-9);

    CHECK(parseTime("  01:02:03.123456789 \n", secs));
    CHECK(std::abs(secs - 3723.123456789) < 1e-9);

    CHECK(parseTime("105:00:00", secs));
    CHECK(std::abs(secs - 378000.0) < 1e-9);

    // Fraction is parsed as exact nanoseconds; digits past 9 are truncated.
    CHECK(parseTime("00:00:00.999999999", secs));
    CHECK_EQ(formatTimeXML(secs), std::string("00:00:00.999999999"));
    CHECK(parseTime("00:00:01.1234567891234", secs));
    CHECK_EQ(formatTimeXML(secs), std::string("00:00:01.123456789"));
    // Round trip through XML formatting must be stable for frame-like timestamps.
    for (double t : {0.04, 1.001, 3599.958, 7261.123456789}) {
        CHECK(parseTime(formatTimeXML(t), secs));
        CHECK_EQ(formatTimeXML(secs), formatTimeXML(t));
    }

    // Malformed strings must fail cleanly
    CHECK(!parseTime("", secs));
    CHECK(!parseTime("invalid", secs));
    CHECK(!parseTime("12:34", secs));
    CHECK(!parseTime("00:60:00.000", secs));
    CHECK(!parseTime("00:00:60.000", secs));
    CHECK(!parseTime("-01:00:00.000", secs));
    CHECK(!parseTime("00:00:12.", secs));
    CHECK(!parseTime("00:00:12.abc", secs));
    CHECK(!parseTime("00:00:01:02", secs));
}

void testXmlEscapingAndTitles() {
    const std::string raw = "Tom & Jerry: <Episode \"1\"> 'Pilot'";
    const std::string escaped = xmlEscape(raw);
    CHECK_EQ(escaped, std::string("Tom &amp; Jerry: &lt;Episode &quot;1&quot;&gt; &apos;Pilot&apos;"));
    CHECK_EQ(xmlUnescape(escaped), raw);

    // Single-pass unescaping must NOT double-unescape &amp;lt; into <
    CHECK_EQ(xmlUnescape("&amp;lt;tag&amp;gt;"), std::string("&lt;tag&gt;"));

    // Decimal & hex numeric character references (including UTF-8 and emoji)
    CHECK_EQ(xmlUnescape("Caf&#233; &amp; M&#xFC;nchen &#x1F3AC;"), std::string("Café & München \xF0\x9F\x8E\xAC"));

    // Generic chapter title detection
    CHECK(isGenericChapterTitle("Chapter 1"));
    CHECK(isGenericChapterTitle("Chapter 42"));
    CHECK(!isGenericChapterTitle("Chapter 1: Intro"));
    CHECK(!isGenericChapterTitle("Chapter One"));
    CHECK(!isGenericChapterTitle("Chapter "));
    CHECK(!isGenericChapterTitle("Chapter"));
    CHECK(!isGenericChapterTitle(""));
}

void testSanitizeAndXmlRoundTrip() {
    std::vector<Chapter> chaps = {
        {20.0, "Outro", ""},
        {10.05, "Boss Fight", "jpn"},
        {10.0, "", ""},
        {0.0, "Chapter 1: Awakening", "eng"}
    };
    sanitizeChapters(chaps);
    CHECK_EQ(chaps.size(), size_t(3));
    CHECK_EQ(chaps[0].title, std::string("Chapter 1: Awakening"));
    CHECK_EQ(chaps[1].title, std::string("Boss Fight"));
    CHECK_EQ(chaps[1].language, std::string("jpn"));
    CHECK_EQ(chaps[2].title, std::string("Outro"));

    const std::filesystem::path tmpXml =
        std::filesystem::temp_directory_path() / "chapter_editor_test_roundtrip.xml";

    std::string err;
    CHECK(exportXML(chaps, tmpXml.string(), "eng", err));

    std::vector<Chapter> loaded;
    int loadedCount = 0;
    CHECK(loadXML(loaded, tmpXml.string(), loadedCount, err));
    CHECK_EQ(loadedCount, 3);
    CHECK_EQ(loaded.size(), size_t(3));
    CHECK_EQ(loaded[0].title, std::string("Chapter 1: Awakening"));
    CHECK_EQ(loaded[1].title, std::string("Boss Fight"));
    CHECK_EQ(loaded[1].language, std::string("jpn"));
    CHECK_EQ(loaded[2].title, std::string("Outro"));
    CHECK_EQ(loaded[2].language, std::string("eng"));

    // Test XML comments, attributes, and nested <ChapterAtom> handling
    const std::filesystem::path nestedXml =
        std::filesystem::temp_directory_path() / "chapter_editor_test_nested.xml";
    {
        std::ofstream out(nestedXml);
        out << "<?xml version=\"1.0\"?>\n"
            << "<Chapters><EditionEntry>\n"
            << "  <!-- <ChapterAtom><ChapterTimeStart>00:00:05.000</ChapterTimeStart></ChapterAtom> -->\n"
            << "  <ChapterAtom id=\"outer\">\n"
            << "    <ChapterTimeStart>00:00:10.000</ChapterTimeStart>\n"
            << "    <ChapterAtom>\n"
            << "      <ChapterTimeStart>00:00:15.000</ChapterTimeStart>\n"
            << "      <ChapterDisplay><ChapterString>Sub &amp; Part</ChapterString></ChapterDisplay>\n"
            << "    </ChapterAtom>\n"
            << "    <ChapterDisplay><ChapterString>Outer Main</ChapterString></ChapterDisplay>\n"
            << "  </ChapterAtom>\n"
            << "  <ChapterAtom>\n"
            << "    <ChapterTimeStart>00:00:25.000</ChapterTimeStart>\n"
            << "    <ChapterDisplay><ChapterString>Chapter 3</ChapterString></ChapterDisplay>\n"
            << "  </ChapterAtom>\n"
            << "  <ChapterAtom>\n"
            << "    <ChapterTimeStart>unclosed\n";
    }
    std::vector<Chapter> nestedLoaded;
    int nestedCount = 0;
    CHECK(loadXML(nestedLoaded, nestedXml.string(), nestedCount, err));
    CHECK_EQ(nestedCount, 3);
    CHECK_EQ(nestedLoaded.size(), size_t(3));
    CHECK_EQ(nestedLoaded[0].title, std::string("Outer Main"));
    CHECK_EQ(nestedLoaded[1].title, std::string("Sub & Part"));
    CHECK_EQ(nestedLoaded[2].title, std::string("")); // Generic "Chapter 3" cleared

    std::error_code ec;
    std::filesystem::remove(tmpXml, ec);
    std::filesystem::remove(nestedXml, ec);
}

void testChapterManagerAndOsdHelpers() {
    ChapterManager mgr;
    mgr.addChapter(10.0, "Intro");
    mgr.addChapter(30.0, "Middle");
    CHECK_EQ(mgr.chapters().size(), size_t(2));
    CHECK_EQ(mgr.findActiveChapterIndex(5.0), -1);
    CHECK_EQ(mgr.findActiveChapterIndex(10.0), 0);
    CHECK_EQ(mgr.findActiveChapterIndex(29.9), 0);
    CHECK_EQ(mgr.findActiveChapterIndex(30.0), 1);

    CHECK(mgr.moveChapter(1, 25.0) == ChapterManager::MoveResult::Moved);
    CHECK(std::abs(mgr.chapters()[1].time - 25.0) < 1e-9);
    CHECK_EQ(mgr.chapters()[1].title, std::string("Middle"));

    CHECK(mgr.renameChapter(0, "Opening Scene"));
    CHECK_EQ(mgr.chapters()[0].title, std::string("Opening Scene"));

    Chapter removed;
    CHECK(mgr.removeNearestChapter(25.2, 0.5, removed));
    CHECK_EQ(removed.title, std::string("Middle"));
    CHECK_EQ(mgr.chapters().size(), size_t(1));

    // Undo/redo chain
    CHECK(mgr.canUndo());
    CHECK(mgr.undo());
    CHECK_EQ(mgr.chapters().size(), size_t(2));
    CHECK_EQ(mgr.chapters()[1].title, std::string("Middle"));
    CHECK(mgr.canRedo());
    CHECK(mgr.redo());
    CHECK_EQ(mgr.chapters().size(), size_t(1));

    // UTF-8 pop and OSD escaping
    std::string utf = "A\xC3\xA4";
    popLastUtf8Codepoint(utf);
    CHECK_EQ(utf, std::string("A"));

    CHECK_EQ(escapeMpvOsdText("a\\b ${foo}\nline2"), std::string("a\\\\b $${foo} line2"));
}


void testRevisionsAndNoOpEdits() {
    ChapterManager mgr;
    const uint64_t saved = mgr.revision();

    CHECK(mgr.addChapter(10.0));
    CHECK(mgr.revision() != saved);
    const uint64_t afterAdd = mgr.revision();

    // Adding at (nearly) the same time is rejected and records nothing.
    CHECK(!mgr.addChapter(10.05));
    CHECK_EQ(mgr.revision(), afterAdd);
    CHECK_EQ(mgr.chapters().size(), size_t(1));

    // Undo back to the saved state restores the saved revision (=> "no unsaved changes").
    CHECK(mgr.undo());
    CHECK_EQ(mgr.revision(), saved);
    CHECK(!mgr.canUndo());
    CHECK(mgr.redo());
    CHECK_EQ(mgr.revision(), afterAdd);

    // Renaming to the same (or equivalent generic) title is a no-op.
    CHECK(mgr.renameChapter(0, "Intro"));
    const uint64_t afterRename = mgr.revision();
    CHECK(!mgr.renameChapter(0, "  Intro "));
    CHECK_EQ(mgr.revision(), afterRename);
    CHECK(mgr.renameChapter(0, "Chapter 1"));  // Generic name => auto-name (empty)
    CHECK_EQ(mgr.chapters()[0].title, std::string(""));
    CHECK(!mgr.renameChapter(0, ""));
    CHECK(!mgr.renameChapter(5, "out of range"));

    // Moving onto another chapter must not silently merge them.
    CHECK(mgr.addChapter(20.0, "Second"));
    const uint64_t beforeMove = mgr.revision();
    CHECK(mgr.moveChapter(1, 10.05) == ChapterManager::MoveResult::Collision);
    CHECK(mgr.moveChapter(1, 20.0) == ChapterManager::MoveResult::Unchanged);
    CHECK(mgr.moveChapter(7, 1.0) == ChapterManager::MoveResult::InvalidIndex);
    CHECK_EQ(mgr.revision(), beforeMove);
    CHECK_EQ(mgr.chapters().size(), size_t(2));
    // Moving past another chapter re-sorts the list.
    CHECK(mgr.moveChapter(1, 5.0) == ChapterManager::MoveResult::Moved);
    CHECK_EQ(mgr.chapters()[0].title, std::string("Second"));

    // Undo history is bounded.
    ChapterManager big;
    for (size_t i = 0; i < ChapterManager::kMaxUndoHistory + 20; ++i) {
        CHECK(big.addChapter(static_cast<double>(i)));
    }
    size_t undos = 0;
    while (big.undo()) ++undos;
    CHECK_EQ(undos, ChapterManager::kMaxUndoHistory);
}

void testMergeAndAtomicExport() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() /
                                      ("chapter_editor_test_" + randomToken());
    std::filesystem::create_directories(dir);
    const std::filesystem::path xml = dir / "chapters.xml";

    ChapterManager mgr;
    // Explicit languages: merging an exported file back is then an exact no-op (otherwise the
    // XML's language would fill in the blank in-memory language, which is a real change).
    CHECK(mgr.addChapter(1.0, "One", "eng"));
    CHECK(mgr.addChapter(2.0, "Two", "eng"));
    std::string err;
    CHECK(exportXML(mgr.chapters(), xml.string(), "eng", err));

    // Merging the same file again changes nothing and records no undo step.
    const uint64_t rev = mgr.revision();
    int count = 0;
    CHECK(mgr.mergeFromXML(xml.string(), count, err));
    CHECK_EQ(count, 2);
    CHECK_EQ(mgr.revision(), rev);

    // Missing file reports an error without touching state.
    CHECK(!mgr.mergeFromXML((dir / "missing.xml").string(), count, err));
    CHECK_EQ(mgr.revision(), rev);

    // A failed export (unwritable target) must leave the existing file intact and no temp files.
    std::vector<Chapter> other = {{5.0, "Five", ""}};
    CHECK(!exportXML(other, (dir / "no_such_dir" / "x.xml").string(), "eng", err));
    std::vector<Chapter> reloaded;
    CHECK(loadXML(reloaded, xml.string(), count, err));
    CHECK_EQ(reloaded.size(), size_t(2));
    size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        (void)entry;
        ++files;
    }
    CHECK_EQ(files, size_t(1));

    // Overwriting through a symlink replaces the target file, not the link.
#ifndef _WIN32
    const std::filesystem::path link = dir / "link.xml";
    std::filesystem::create_symlink(xml, link);
    CHECK(exportXML(other, link.string(), "eng", err));
    CHECK(std::filesystem::is_symlink(link));
    reloaded.clear();
    CHECK(loadXML(reloaded, xml.string(), count, err));
    CHECK_EQ(reloaded.size(), size_t(1));
#endif

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testCliParsing() {
    auto parse = [](std::vector<std::string> args, CliOptions& opts, std::string& err) {
        std::vector<char*> argv;
        static std::string prog = "chapter-editor";
        argv.push_back(prog.data());
        for (auto& a : args) argv.push_back(a.data());
        return parseArgs(static_cast<int>(argv.size()), argv.data(), opts, err);
    };

    CliOptions opts;
    std::string err;
    CHECK(parse({"dir/movie.mkv"}, opts, err));
    CHECK_EQ(opts.outputMkv, (std::filesystem::path("dir") / "movie_chaptered.mkv").string());
    CHECK_EQ(opts.chaptersXml, (std::filesystem::path("dir") / "movie_chapters.xml").string());
    CHECK(!opts.explicitChaptersXml);

    opts = CliOptions{};
    CHECK(parse({"-o", "out.mkv", "-c", "c.xml", "--lang", "ger", "--overwrite", "--", "-dash.mkv"}, opts, err));
    CHECK_EQ(opts.inputFile, std::string("-dash.mkv"));
    CHECK_EQ(opts.outputMkv, std::string("out.mkv"));
    CHECK_EQ(opts.defaultLang, std::string("ger"));
    CHECK(opts.overwrite && opts.explicitChaptersXml);

    opts = CliOptions{};
    CHECK(parse({"a.mkv"}, opts, err));
    CHECK_EQ(opts.hwdec, std::string("auto-safe"));
    opts = CliOptions{};
    CHECK(parse({"--hwdec", "vaapi", "a.mkv"}, opts, err));
    CHECK_EQ(opts.hwdec, std::string("vaapi"));
    opts = CliOptions{};
    CHECK(!parse({"a.mkv", "--hwdec"}, opts, err));
    opts = CliOptions{};
    CHECK(!parse({"--hwdec", "", "a.mkv"}, opts, err));

    // Default outputs keep non-ASCII names intact.
    opts = CliOptions{};
    CHECK(parse({"\xC3\x86on Flux \xE2\x98\x85.mkv"}, opts, err));
    CHECK_EQ(opts.outputMkv, std::string("\xC3\x86on Flux \xE2\x98\x85_chaptered.mkv"));
    CHECK_EQ(opts.chaptersXml, std::string("\xC3\x86on Flux \xE2\x98\x85_chapters.xml"));

    opts = CliOptions{};
    CHECK(!parse({}, opts, err));
    CHECK(!parse({"a.mkv", "b.mkv"}, opts, err));
    opts = CliOptions{};
    CHECK(!parse({"--bogus", "a.mkv"}, opts, err));
    opts = CliOptions{};
    CHECK(!parse({"a.mkv", "-o"}, opts, err));

    // Output paths that would clobber the source video are rejected.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() /
                                      ("chapter_editor_cli_" + randomToken());
    std::filesystem::create_directories(dir);
    const std::string video = (dir / "v.mkv").string();
    { std::ofstream(video) << "x"; }

    opts = CliOptions{};
    CHECK(parse({video}, opts, err));
    CHECK(validateOutputPaths(opts, err));

    opts = CliOptions{};
    CHECK(parse({"-c", video, video}, opts, err));
    CHECK(!validateOutputPaths(opts, err));

    opts = CliOptions{};
    CHECK(parse({"-o", (dir / "." / "v.mkv").string(), video}, opts, err));
    CHECK(!validateOutputPaths(opts, err));

    opts = CliOptions{};
    CHECK(parse({"-o", (dir / "same").string(), "-c", (dir / "same").string(), video}, opts, err));
    CHECK(!validateOutputPaths(opts, err));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testProgressParsing() {
    int pct = -1;
    CHECK(parseProgressPercent("Progress: 42%", pct));
    CHECK_EQ(pct, 42);
    CHECK(parseProgressPercent("Fortschritt: 100% ", pct));
    CHECK_EQ(pct, 100);
    CHECK(!parseProgressPercent("Progress: 142%", pct));
    CHECK(!parseProgressPercent("Volume 50%", pct));
    CHECK(!parseProgressPercent("Error: something", pct));
    CHECK(!parseProgressPercent("", pct));
    CHECK(!parseProgressPercent("%", pct));
}

void testUnicodePaths() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() /
                                      ("chapter_editor_paths_" + randomToken());
    std::filesystem::create_directories(dir);
    const std::string video = pathToUtf8(dir / "v.mkv");
    { std::ofstream(pathFromUtf8(video)) << "x"; }
    CHECK(pathsReferToSameFile(video, pathToUtf8(dir / "." / "v.mkv")));
    CHECK(pathsReferToSameFile(pathToUtf8(dir / "new.mkv"), pathToUtf8(dir / "sub" / ".." / "new.mkv")));
    CHECK(!pathsReferToSameFile(video, pathToUtf8(dir / "v_chaptered.mkv")));

    // Non-ASCII file names round-trip through the UTF-8 helpers.
    const std::string unicodeName = pathToUtf8(dir / pathFromUtf8("Caf\xC3\xA9 \xE2\x98\x85.xml"));
    std::vector<Chapter> chaps = {{1.0, "\xD0\x96", "jpn"}};
    std::string err;
    CHECK(exportXML(chaps, unicodeName, "eng", err));
    std::vector<Chapter> back;
    int count = 0;
    CHECK(loadXML(back, unicodeName, count, err));
    CHECK_EQ(count, 1);
    if (back.size() == 1) {
        CHECK_EQ(back[0].title, std::string("\xD0\x96"));
        CHECK_EQ(back[0].language, std::string("jpn"));  // Per-chapter language wins over the default.
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testProcessExecution() {
    ProcessResult missing = runProcess({"definitely_nonexistent_binary_999999"}, true);
    CHECK(!missing.launched);
    CHECK_EQ(missing.exitCode, -1);

#ifndef _WIN32
    // Verify arguments containing shell metacharacters are passed verbatim without shell expansion.
    const std::filesystem::path probeFile =
        std::filesystem::temp_directory_path() / "chapter_editor_process_probe.txt";
    const std::string dangerousArg = "$(echo PWNED) \"$HOME\" 'single'";
    ProcessResult echoRes = runProcess(
        {"/bin/sh", "-c", "printf '%s' \"$1\" > \"$2\"", "sh", dangerousArg, probeFile.string()},
        true);
    CHECK(echoRes.launched);
    CHECK_EQ(echoRes.exitCode, 0);

    std::ifstream in(probeFile, std::ios::binary);
    std::string written((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK_EQ(written, dangerousArg);

    std::error_code ec;
    std::filesystem::remove(probeFile, ec);

    // Output capture splits on both '\n' and '\r' (MKVToolNix progress redraws).
    std::vector<std::string> lines;
    ProcessResult capRes = runProcess(
        {"/bin/sh", "-c", "printf 'Progress: 10%%\\rProgress: 100%%\\rDone\\nError: bad thing\\n' ; echo err >&2; exit 2"},
        false,
        [&](const std::string& line, bool) { lines.push_back(line); });
    CHECK(capRes.launched);
    CHECK_EQ(capRes.exitCode, 2);
    CHECK_EQ(lines.size(), size_t(5));
    if (lines.size() == 5) {
        CHECK_EQ(lines[0], std::string("Progress: 10%"));
        CHECK_EQ(lines[2], std::string("Done"));
        CHECK_EQ(lines[3], std::string("Error: bad thing"));
        CHECK_EQ(lines[4], std::string("err"));
    }

    ProcessResult missingCap = runProcess({"definitely_nonexistent_binary_999999"}, false,
                                          [](const std::string&, bool) {});
    CHECK(!missingCap.launched);

    // Raising the cancel flag terminates a running tool promptly.
    std::atomic<bool> cancel{false};
    const auto t0 = std::chrono::steady_clock::now();
    std::thread canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        cancel.store(true);
    });
    ProcessResult cancelled = runProcess({"/bin/sh", "-c", "echo started; sleep 30"}, false,
                                         [](const std::string&, bool) {}, &cancel);
    canceller.join();
    CHECK(cancelled.launched);
    CHECK(cancelled.cancelled);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(10));
#endif
}

} // namespace

int main() {
    testTimeFormattingAndParsing();
    testXmlEscapingAndTitles();
    testSanitizeAndXmlRoundTrip();
    testChapterManagerAndOsdHelpers();
    testRevisionsAndNoOpEdits();
    testMergeAndAtomicExport();
    testCliParsing();
    testUnicodePaths();
    testProgressParsing();
    testProcessExecution();

    if (g_failures == 0) {
        std::cout << "All chapter-editor unit tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " assertion(s) failed.\n";
    return 1;
}
