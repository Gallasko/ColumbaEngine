#include "stdafx.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

#include "programexport.h"
#include "targz.h"

#include "columba_build_id.h"

#include "mocklogger.h"

TEST(BuildId, BuildIdIsSixteenHexDigits)
{
    const std::string id = COLUMBA_BUILD_ID;
    EXPECT_EQ(id.size(), 16u);
    EXPECT_EQ(id.find_first_not_of("0123456789abcdef"), std::string::npos);
    EXPECT_FALSE(std::string(COLUMBA_BUILD_COMMIT).empty());
}

namespace
{
    namespace fs = std::filesystem;

    void putFile(const fs::path& path, const std::string& bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << bytes;
    }

    struct PackFolder
    {
        fs::path root = fs::temp_directory_path() / ("pgpack" + std::to_string(getpid()));

        PackFolder() { fs::remove_all(root); fs::create_directories(root / "shipped"); }
        ~PackFolder() { std::error_code ignored; fs::remove_all(root, ignored); }
    };
}

TEST(ProgramPack, ProgramPackRoundTrip)
{
    PackFolder folder;

    std::string all;
    for (int i = 0; i < 256; ++i)
        all += static_cast<char>(i);

    putFile(folder.root / "shipped" / "main.pgc", all);
    // The names are built from UTF-8, so that they are the same on Windows, whose narrow paths are ANSI
    putFile(folder.root / "shipped" / "a b" / fs::u8path("\xc3\xa9.png"), "abc");
    putFile(folder.root / "shipped" / "empty.txt", "");

    ASSERT_EQ(pg::programexport::writeProgramPack(folder.root / "shipped", folder.root / "program.pack"), "");

    std::vector<std::pair<std::string, std::string>> files;
    ASSERT_EQ(pg::programexport::readProgramPack(folder.root / "program.pack", files), "");

    ASSERT_EQ(files.size(), 3u);
    EXPECT_EQ(files[0], std::make_pair(std::string("a b/\xc3\xa9.png"), std::string("abc")));
    EXPECT_EQ(files[1], std::make_pair(std::string("empty.txt"), std::string("")));
    EXPECT_EQ(files[2], std::make_pair(std::string("main.pgc"), all));
}

TEST(ProgramPack, ProgramPackRefusesANewlineInAName)
{
#ifdef _WIN32
    GTEST_SKIP() << "a Windows file name cannot hold a newline";
#endif

    PackFolder folder;

    putFile(folder.root / "shipped" / "bad\nname", "x");

    const auto problem = pg::programexport::writeProgramPack(folder.root / "shipped", folder.root / "program.pack");

    EXPECT_NE(problem.find("bad"), std::string::npos) << problem;
}

TEST(ProgramPack, ProgramPackIsReadBackAsDamagedWhenCut)
{
    PackFolder folder;

    putFile(folder.root / "shipped" / "main.pgc", "0123456789");
    ASSERT_EQ(pg::programexport::writeProgramPack(folder.root / "shipped", folder.root / "program.pack"), "");

    fs::resize_file(folder.root / "program.pack", fs::file_size(folder.root / "program.pack") - 3);

    std::vector<std::pair<std::string, std::string>> files;
    EXPECT_NE(pg::programexport::readProgramPack(folder.root / "program.pack", files), "");
}

TEST(ProgramPack, ProgramPackRefusesAFileItCannotRead)
{
#ifdef _WIN32
    GTEST_SKIP() << "Windows permissions cannot keep the owner from reading a file";
#else
    if (geteuid() == 0)
        GTEST_SKIP() << "root reads every file";

    PackFolder folder;

    putFile(folder.root / "shipped" / "locked.bin", "secret");
    fs::permissions(folder.root / "shipped" / "locked.bin", fs::perms::none);

    const auto problem = pg::programexport::writeProgramPack(folder.root / "shipped", folder.root / "program.pack");

    EXPECT_NE(problem.find("locked.bin"), std::string::npos) << problem;
#endif
}

TEST(PageSource, PageSourceFillsTheProgramPack)
{
    const std::string page = "var P = @PROGRAM_PACK@;";

    EXPECT_EQ(pg::programexport::pageSource(page, "T", "s", true, "program.pack"), "var P = 'program.pack';");
    EXPECT_EQ(pg::programexport::pageSource(page, "T", "s", true), "var P = '';");
}

TEST(PageStamp, FilesStampIsTwelveHexDigitsAndFollowsTheBytes)
{
    PackFolder folder;

    putFile(folder.root / "a", "one");
    putFile(folder.root / "b", "two");

    const auto both = pg::programexport::filesStamp({folder.root / "a", folder.root / "b"});

    EXPECT_EQ(both.size(), 12u);
    EXPECT_NE(both, pg::programexport::filesStamp({folder.root / "b", folder.root / "a"}));
    EXPECT_NE(both, pg::programexport::filesStamp({folder.root / "a"}));
}

namespace
{
    // The record as Task 3's ColumbaRunnerRecord.cmake writes it
    void putRecord(const fs::path& dir, const std::string& target, const std::string& buildId)
    {
        putFile(dir / "runner.sz",
                "1.0.0\nrunner: RunnerRecord {\n\ttarget: __PGSA string {" + target + "},\n\tbuildId: __PGSA string {" + buildId +
                    "},\n\tcommit: __PGSA string {02fb0ffecc88},\n\tthreads: __PGSA bool {true}\n}\n");
    }
}

TEST(FindRunner, FindRunnerReadsItsRecord)
{
    PackFolder folder;
    putRecord(folder.root / "linux", "linux", "0123456789abcdef");

    pg::programexport::RunnerRecord record;
    EXPECT_EQ(pg::programexport::findRunner(folder.root, "linux", "0123456789abcdef", record), "");
    EXPECT_EQ(record.target, "linux");
    EXPECT_EQ(record.buildId, "0123456789abcdef");
    EXPECT_EQ(record.commit, "02fb0ffecc88");
    EXPECT_TRUE(record.threads);
}

TEST(FindRunner, FindRunnerRefusesAMissingTarget)
{
    PackFolder folder;
    putRecord(folder.root / "linux", "linux", "0123456789abcdef");

    pg::programexport::RunnerRecord record;
    const auto line = pg::programexport::findRunner(folder.root, "windows", "0123456789abcdef", record);
    EXPECT_EQ(line.rfind("no windows runner in", 0), 0u) << line;

    // The windows runner cannot be built on Linux: its hint says where it comes from
    EXPECT_NE(line.find("the windows runner is built on Windows (make ColumbaRunners in a MinGW tree), or comes with the downloaded columba"),
              std::string::npos) << line;

    const auto web = pg::programexport::findRunner(folder.root, "web", "0123456789abcdef", record);
    EXPECT_NE(web.find("download columba again, or run make ColumbaRunners (desktop) / make ColumbaWebRunners (web) in the tree"),
              std::string::npos) << web;

    // A record of another target in the folder is damaged
    putRecord(folder.root / "windows", "linux", "0123456789abcdef");
    EXPECT_EQ(pg::programexport::findRunner(folder.root, "windows", "0123456789abcdef", record).rfind("no windows runner in", 0), 0u);
}

TEST(FindRunner, FindRunnerRefusesAnotherBuild)
{
    PackFolder folder;
    putRecord(folder.root / "linux", "linux", "fedcba9876543210");

    pg::programexport::RunnerRecord record;
    const auto line = pg::programexport::findRunner(folder.root, "linux", "0123456789abcdef", record);
    EXPECT_NE(line.find("do not read the same bytecode"), std::string::npos) << line;
    EXPECT_NE(line.find("the linux runner was built from 02fb0ffecc88"), std::string::npos) << line;
}

namespace
{
    // A runners folder of stand-in files with records of this build, and a program with a native beside it. The
    // runner is never started: only what the export copies and writes is looked at
    struct PrebuiltScratch
    {
        fs::path root;

        PrebuiltScratch()
        {
            const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
            root = fs::temp_directory_path() / ("pg_prebuilt_" + std::string(info->name()) + "_" + std::to_string(getpid()));
            fs::remove_all(root);

            for (const char* desktop : {"linux", "windows"})
            {
                const auto dir = runners() / desktop;
                putFile(dir / (std::string(desktop) == "windows" ? "columba-runner.exe" : "columba-runner"), "runner");
                putFile(dir / "res" / "logManager.pg", "print(1)");
                putFile(dir / "shader" / "a.vs", "shader");
                putFile(dir / "THIRD-PARTY.md", "notices");
                putRecord(dir, desktop, COLUMBA_BUILD_ID);
            }

            const auto web = runners() / "web";
            putFile(web / "columba.js", "js");
            putFile(web / "columba.wasm", "wasm");
            putFile(web / "columba.data", "data");
            putFile(web / "THIRD-PARTY.md", "notices");
            putFile(web / "index.html.in", "<title>@TITLE@</title> stamp=@STAMP@ threads=@NEEDS_THREADS@ pack=@PROGRAM_PACK@");
            putRecord(web, "web", COLUMBA_BUILD_ID);

            putFile(program() / "main.pg", "native fun step(x: int): int\n{\n    return x + 1\n}\n\nprint(step(1))\n");
            putFile(program() / "sprite.png", "png");
        }

        ~PrebuiltScratch() { std::error_code ignored; fs::remove_all(root, ignored); }

        fs::path runners() const { return root / "runners"; }
        fs::path program() const { return root / "natives"; }
        fs::path out() const { return root / "out"; }

        pg::RunnerOptions desktop() const
        {
            pg::RunnerOptions options;
            options.script = program().string();
            options.exportDesktop = out().string();
            return options;
        }

        pg::RunnerOptions web() const
        {
            pg::RunnerOptions options;
            options.script = program().string();
            options.exportWeb = out().string();
            return options;
        }

        // The export run with its output captured: (exit code, output)
        std::pair<int, std::string> run(const pg::RunnerOptions& options, const std::string& target) const
        {
            pg::MockLogger logger;

            testing::internal::CaptureStdout();
            const int code = pg::programexport::runPrebuilt(options, target, runners());
            return {code, testing::internal::GetCapturedStdout()};
        }
    };

    std::string readFile(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    std::vector<std::string> filesIn(const fs::path& folder)
    {
        std::vector<std::string> files;

        for (const auto& entry : fs::recursive_directory_iterator(folder))
            if (entry.is_regular_file())
                files.push_back(fs::relative(entry.path(), folder).generic_string());

        std::sort(files.begin(), files.end());
        return files;
    }
}

// The folder of the system the tests run on: a Linux export made on Windows is an archive instead
TEST(RunPrebuilt, RunPrebuiltLaysOutAFolderForTheHost)
{
    PrebuiltScratch scratch;

    const std::string target = pg::programexport::hostTarget();
    const bool windows = target == "windows";

    const auto [code, text] = scratch.run(scratch.desktop(), target);
    ASSERT_EQ(code, 0) << text;

    const auto out = scratch.out();
    const auto files = filesIn(out);

    for (const char* expected : {windows ? "natives.exe" : "natives", "res/logManager.pg", "shader/a.vs", "THIRD-PARTY.md", "program/program.sz",
                                 "program/main.pgc", "program/sprite.png", ".columba_export"})
        EXPECT_NE(std::find(files.begin(), files.end(), expected), files.end()) << expected << " missing from " << out;

    EXPECT_EQ(std::find(files.begin(), files.end(), "runner.sz"), files.end());
    EXPECT_EQ(std::find(files.begin(), files.end(), windows ? "columba-runner.exe" : "columba-runner"), files.end());
    EXPECT_EQ(std::find(files.begin(), files.end(), "program/main.pg"), files.end());

    if (target == "linux")
    {
        EXPECT_NE(fs::status(out / "natives").permissions() & fs::perms::owner_exec, fs::perms::none);
    }

    pg::ProgramFacts facts;
    std::string error;
    ASSERT_TRUE(pg::readProgramFacts((out / "program" / "program.sz").string(), facts, error)) << error;
    EXPECT_EQ(facts.mainPg, "main.pg");
    EXPECT_EQ(facts.projectFile, "");
    EXPECT_EQ(facts.saveName, "");

    EXPECT_NE(text.find("Exported " + out.string() + " (" + target + ", prebuilt runner)"), std::string::npos) << text;
}

TEST(RunPrebuilt, RunPrebuiltNamesAWindowsExecutable)
{
    PrebuiltScratch scratch;

    const auto [code, text] = scratch.run(scratch.desktop(), "windows");
    ASSERT_EQ(code, 0) << text;

    EXPECT_TRUE(fs::is_regular_file(scratch.out() / "natives.exe"));
    EXPECT_FALSE(fs::exists(scratch.out() / "columba-runner.exe"));
    EXPECT_FALSE(fs::exists(scratch.out() / "runner.sz"));
    EXPECT_TRUE(fs::is_regular_file(scratch.out() / "program" / "program.sz"));
    EXPECT_NE(text.find("(windows, prebuilt runner)"), std::string::npos) << text;
}

TEST(RunPrebuilt, RunPrebuiltWritesAPage)
{
    PrebuiltScratch scratch;

    const auto [code, text] = scratch.run(scratch.web(), "web");
    ASSERT_EQ(code, 0) << text;

    const auto out = scratch.out();

    EXPECT_EQ(filesIn(out), (std::vector<std::string>{".columba_web", "THIRD-PARTY.md", "columba.data", "columba.js", "columba.wasm", "index.html",
                                                       "program.pack"}));

    const auto stamp = pg::programexport::filesStamp({out / "columba.js", out / "columba.wasm", out / "columba.data", out / "program.pack"});
    EXPECT_EQ(readFile(out / "index.html"), "<title>natives</title> stamp=" + stamp + " threads=true pack='program.pack'");

    std::vector<std::pair<std::string, std::string>> packed;
    ASSERT_EQ(pg::programexport::readProgramPack(out / "program.pack", packed), "");

    std::vector<std::string> names;
    for (const auto& file : packed)
        names.push_back(file.first);

    EXPECT_NE(std::find(names.begin(), names.end(), "program.sz"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "main.pgc"), names.end());
    EXPECT_EQ(std::find(names.begin(), names.end(), "main.pg"), names.end());

    // The page's facts are absolute, under /program, and it saves under the out folder's name
    const auto facts = std::find_if(packed.begin(), packed.end(), [](const auto& file) { return file.first == "program.sz"; });
    ASSERT_NE(facts, packed.end());
    EXPECT_NE(facts->second.find("mainPg: __PGSA string {/program/main.pg}"), std::string::npos) << facts->second;
    EXPECT_NE(facts->second.find("saveName: __PGSA string {out}"), std::string::npos) << facts->second;

    EXPECT_NE(text.find("Exported " + out.string() + " (web, prebuilt runner)"), std::string::npos) << text;
}

TEST(RunPrebuilt, RunPrebuiltWritesTheFactsOfAProjectAlone)
{
    PrebuiltScratch scratch;

    fs::remove(scratch.program() / "main.pg");
    putFile(scratch.program() / "project.sz", "1.0.0\nproject: ProjectFile {\n\tname: __PGSA string {Alone}\n}\n");

    const auto [code, text] = scratch.run(scratch.desktop(), pg::programexport::hostTarget());
    ASSERT_EQ(code, 0) << text;

    pg::ProgramFacts facts;
    std::string error;
    ASSERT_TRUE(pg::readProgramFacts((scratch.out() / "program" / "program.sz").string(), facts, error)) << error;
    EXPECT_EQ(facts.mainPg, "");
    EXPECT_EQ(facts.projectFile, "project.sz");
}

TEST(RunPrebuilt, RunPrebuiltRefusesTheProgramsOwnFacts)
{
    PrebuiltScratch scratch;

    putFile(scratch.program() / "program.sz", "mine");

    const auto [code, text] = scratch.run(scratch.desktop(), "linux");

    EXPECT_EQ(code, 1);
    EXPECT_NE(text.find("the program has its own program.sz, which the export writes: rename it"), std::string::npos) << text;
    EXPECT_FALSE(fs::exists(scratch.out()));

    // A page also writes program.pack
    fs::remove(scratch.program() / "program.sz");
    putFile(scratch.program() / "program.pack", "mine");

    const auto [webCode, webText] = scratch.run(scratch.web(), "web");

    EXPECT_EQ(webCode, 1);
    EXPECT_NE(webText.find("the program has its own program.pack, which the export writes: rename it"), std::string::npos) << webText;
    EXPECT_FALSE(fs::exists(scratch.out()));
}

TEST(RunPrebuilt, RunPrebuiltRefusesAMissingTargetBeforeWriting)
{
    PrebuiltScratch scratch;

    fs::remove_all(scratch.runners() / "windows");

    const auto [code, text] = scratch.run(scratch.desktop(), "windows");

    EXPECT_EQ(code, 1);
    EXPECT_NE(text.find("Export failed: no windows runner in " + scratch.runners().string()), std::string::npos) << text;
    EXPECT_FALSE(fs::exists(scratch.out()));
}

TEST(RunPrebuilt, RunPrebuiltKeepsSavesOverACompiledExport)
{
    PrebuiltScratch scratch;

    // What a compiled export of the same program left, with a save
    const std::string target = pg::programexport::hostTarget();
    const std::string executable = target == "windows" ? "natives.exe" : "natives";

    putFile(scratch.out() / ".columba_export", "");
    putFile(scratch.out() / executable, "linked");
    putFile(scratch.out() / "program" / "save" / "a.sz", "progress");

    const auto [code, text] = scratch.run(scratch.desktop(), target);
    ASSERT_EQ(code, 0) << text;

    EXPECT_EQ(readFile(scratch.out() / "program" / "save" / "a.sz"), "progress");
    EXPECT_EQ(readFile(scratch.out() / executable), "runner");
}

#ifdef _WIN32
TEST(RunPrebuilt, RunPrebuiltWritesALinuxExportAsATarGzOnWindows)
{
    PrebuiltScratch scratch;

    const auto [code, text] = scratch.run(scratch.desktop(), "linux");
    ASSERT_EQ(code, 0) << text;

    fs::path archive = scratch.out();
    archive += ".tar.gz";

    EXPECT_TRUE(fs::is_regular_file(archive));
    EXPECT_FALSE(fs::exists(scratch.out()));
    EXPECT_NE(text.find("Exported " + archive.string() + " (linux, prebuilt runner): unpack it on Linux"), std::string::npos) << text;
}
#endif

// The page's title and save folder are UTF-8 on every system, as the web runner reads them
TEST(RunPrebuilt, RunPrebuiltNamesAPageInUtf8)
{
    PrebuiltScratch scratch;

    const auto program = scratch.root / fs::u8path("jeu-\xc3\xa9");
    const auto out = scratch.root / fs::u8path("page-\xc3\xa9");
    fs::copy(scratch.program(), program, fs::copy_options::recursive);

    pg::RunnerOptions options;
    options.script = program.string();
    options.exportWeb = out.string();

    const auto [code, text] = scratch.run(options, "web");
    ASSERT_EQ(code, 0) << text;

    EXPECT_NE(readFile(out / "index.html").find("<title>jeu-\xc3\xa9</title>"), std::string::npos) << readFile(out / "index.html");

    std::vector<std::pair<std::string, std::string>> packed;
    ASSERT_EQ(pg::programexport::readProgramPack(out / "program.pack", packed), "");

    const auto facts = std::find_if(packed.begin(), packed.end(), [](const auto& file) { return file.first == "program.sz"; });
    ASSERT_NE(facts, packed.end());
    EXPECT_NE(facts->second.find("saveName: __PGSA string {page-\xc3\xa9}"), std::string::npos) << facts->second;
}

TEST(ShippedProgram, ShippedProgramLeavesOutAnEarlierArchiveOfTheExport)
{
    PackFolder folder;

    const auto program = folder.root / "game";
    putFile(program / "sprite.png", "png");
    putFile(program / "out.tar.gz", "an earlier export");

    const pg::programexport::CompiledProgram compiled;
    const auto dir = folder.root / "dir";
    ASSERT_EQ(pg::programexport::writeShippedProgram(program, program / "out", dir, compiled, dir), "");

    EXPECT_TRUE(fs::is_regular_file(dir / "program" / "sprite.png"));
    EXPECT_FALSE(fs::exists(dir / "program" / "out.tar.gz"));
}

TEST(RunPrebuilt, RunPrebuiltNamesItsNatives)
{
    PrebuiltScratch scratch;

    const auto [code, text] = scratch.run(scratch.desktop(), "linux");
    ASSERT_EQ(code, 0) << text;

    EXPECT_NE(text.find("native fun 'step' runs as bytecode (prebuilt runner)"), std::string::npos) << text;
}

TEST(RunPrebuilt, RunPrebuiltRefusesATemplateWithoutThePack)
{
    PrebuiltScratch scratch;

    // The page template of a web runner built before program.pack existed
    putFile(scratch.runners() / "web" / "index.html.in", "<title>@TITLE@</title> stamp=@STAMP@");

    const auto [code, text] = scratch.run(scratch.web(), "web");

    EXPECT_EQ(code, 1);
    EXPECT_NE(text.find("does not load program.pack: rebuild the web runners"), std::string::npos) << text;
    EXPECT_FALSE(fs::exists(scratch.out()));
}

TEST(TarGz, ExportsAsTarGzOnlyFromWindowsToLinux)
{
    using pg::programexport::exportsAsTarGz;

    EXPECT_TRUE(exportsAsTarGz("windows", "linux"));
    EXPECT_FALSE(exportsAsTarGz("windows", "windows"));
    EXPECT_FALSE(exportsAsTarGz("linux", "linux"));
    EXPECT_FALSE(exportsAsTarGz("linux", "windows"));
}

#ifndef _WIN32
namespace
{
    std::string runCommand(const std::string& command)
    {
        std::string text;

        if (FILE* pipe = popen((command + " 2>&1").c_str(), "r"))
        {
            char buffer[512];

            while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
                text += buffer;

            pclose(pipe);
        }

        return text;
    }
}
#endif

TEST(TarGz, TarGzKeepsTheExecutableBit)
{
    const auto root = fs::temp_directory_path() / ("pg_targz_" + std::to_string(getpid()));
    fs::remove_all(root);

    const std::string longDir(60, 'd');
    const std::string longName = longDir + "/" + longDir + "/" + std::string(40, 'f') + ".txt";

    putFile(root / "folder" / "game", "runner bytes");
    putFile(root / "folder" / "program" / "main.pgc", std::string(1000, 'x'));
    putFile(root / "folder" / "res" / "a b.txt", "spaced");
    putFile(root / "folder" / longName, "long");
    putFile(root / "folder" / "res" / fs::u8path("\xc3\xa9.txt"), "accent");

    const auto archive = root / "out.tar.gz";
    ASSERT_EQ(pg::writeTarGz(root / "folder", "natives", archive, "game"), "");

#ifdef _WIN32
    GTEST_SKIP() << "needs tar";
#else
    const auto listing = runCommand("tar -tvzf '" + archive.string() + "'");

    auto lineOf = [&](const std::string& name) {
        const auto at = listing.find(name);
        const auto begin = listing.rfind('\n', at);
        return at == std::string::npos ? std::string() : listing.substr(begin == std::string::npos ? 0 : begin + 1, listing.find('\n', at) - begin);
    };

    EXPECT_NE(lineOf("natives/game").find("-rwxr-xr-x"), std::string::npos) << listing;
    EXPECT_NE(lineOf("natives/program/main.pgc").find("-rw-r--r--"), std::string::npos) << listing;
    EXPECT_NE(lineOf("natives/res/a b.txt").find("-rw-r--r--"), std::string::npos) << listing;
    EXPECT_NE(lineOf("natives/res/\xc3\xa9.txt").find("-rw-r--r--"), std::string::npos) << listing;
    EXPECT_NE(lineOf("natives/program/").find("drwxr-xr-x"), std::string::npos) << listing;

    const auto unpacked = root / "unpacked";
    fs::create_directories(unpacked);
    EXPECT_EQ(runCommand("tar -xzf '" + archive.string() + "' -C '" + unpacked.string() + "'"), "");

    EXPECT_EQ(readFile(unpacked / "natives" / "game"), "runner bytes");
    EXPECT_EQ(readFile(unpacked / "natives" / "program" / "main.pgc"), std::string(1000, 'x'));
    EXPECT_EQ(readFile(unpacked / "natives" / "res" / "a b.txt"), "spaced");
    EXPECT_EQ(readFile(unpacked / "natives" / longName), "long");
    EXPECT_EQ(readFile(unpacked / "natives" / "res" / "\xc3\xa9.txt"), "accent");
#endif

    fs::remove_all(root);
}

TEST(TarGz, TarGzRefusesAPathThatCannotBeSplit)
{
    const auto root = fs::temp_directory_path() / ("pg_targz_long_" + std::to_string(getpid()));
    fs::remove_all(root);

    putFile(root / "folder" / "game", "runner");
    putFile(root / "folder" / (std::string(120, 'n') + ".txt"), "x");

    const auto archive = root / "out.tar.gz";
    EXPECT_NE(pg::writeTarGz(root / "folder", "natives", archive, "game"), "");
    EXPECT_FALSE(fs::exists(archive));

    fs::remove_all(root);
}
