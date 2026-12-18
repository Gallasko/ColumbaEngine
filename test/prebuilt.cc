#include "stdafx.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

#include "programexport.h"

#include "columba_build_id.h"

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
    putFile(folder.root / "shipped" / "a b" / "\xc3\xa9.png", "abc");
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
    if (geteuid() == 0)
        GTEST_SKIP() << "root reads every file";

    PackFolder folder;

    putFile(folder.root / "shipped" / "locked.bin", "secret");
    fs::permissions(folder.root / "shipped" / "locked.bin", fs::perms::none);

    const auto problem = pg::programexport::writeProgramPack(folder.root / "shipped", folder.root / "program.pack");

    EXPECT_NE(problem.find("locked.bin"), std::string::npos) << problem;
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
