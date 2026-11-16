#include "gtest/gtest.h"

#include "model/runner.h"

#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

#include <signal.h>

using namespace writer;

namespace
{
    // A stand-in for the article tool: the first argument says what to do
    const char* Script =
        "case \"$1\" in\n"
        "  slow) sleep 1;;\n"
        "  partial) printf a; sleep 0.5; printf 'b\\n';;\n"
        "  fail) echo bad; exit 2;;\n"
        "  rt) printf '\\033[31m[Error]: Runtime error occurred\\033[0m\\n';;\n"
        "  long) echo $$ > \"$2\"; sleep 30;;\n"
        "  lines) printf 'one\\r\\ntwo\\nthree'; printf 'err\\n' >&2;;\n"
        "  env) printf '%s\\n' \"$ARTICLE_SITE\";;\n"
        "  *) echo quick;;\n"
        "esac\n";

    std::unique_ptr<CommandRunner> makeRunner()
    {
        return std::make_unique<CommandRunner>(std::vector<std::string>{"sh", "-c", Script, "sh"},
                                               std::vector<std::pair<std::string, std::string>>{{"ARTICLE_SITE", "/the/site"}});
    }

    double secondsSince(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    // Polls until Finished (or 5 s), every event kept
    std::vector<RunnerEvent> untilFinished(CommandRunner& runner)
    {
        std::vector<RunnerEvent> all;
        const auto start = std::chrono::steady_clock::now();
        while (secondsSince(start) < 5.0)
        {
            for (auto& e : runner.poll())
            {
                all.push_back(e);
                if (e.kind == RunnerEvent::Finished)
                    return all;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        ADD_FAILURE() << "the command never finished";
        return all;
    }

    std::vector<std::string> linesOf(const std::vector<RunnerEvent>& events, bool isErr = false)
    {
        std::vector<std::string> lines;
        for (const auto& e : events)
            if (e.kind == RunnerEvent::Line and e.isErr == isErr)
                lines.push_back(e.text);
        return lines;
    }
}

TEST(WriterLineSplitter, LinesAcrossChunks)
{
    LineSplitter splitter;
    EXPECT_EQ(splitter.feed("a\nb"), (std::vector<std::string>{"a"}));
    EXPECT_EQ(splitter.feed("c\n"), (std::vector<std::string>{"bc"}));
    EXPECT_EQ(splitter.feed("d\r\ne"), (std::vector<std::string>{"d"}));
    EXPECT_EQ(splitter.flush(), "e");
    EXPECT_EQ(splitter.flush(), "");
}

TEST(WriterRunner, LinesOutAndErrThenFinished)
{
    auto runner = makeRunner();
    ASSERT_TRUE(runner->start({"lines"}));
    auto events = untilFinished(*runner);
    EXPECT_EQ(linesOf(events), (std::vector<std::string>{"one", "two", "three"}));
    EXPECT_EQ(linesOf(events, true), (std::vector<std::string>{"err"}));
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.back().code, 0);
    EXPECT_FALSE(events.back().failed);
    EXPECT_EQ(events.back().args, (std::vector<std::string>{"lines"}));
    EXPECT_FALSE(runner->busy());
}

TEST(WriterRunner, APartialLineWaitsForItsEndAndPollNeverBlocks)
{
    auto runner = makeRunner();
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(runner->start({"partial"}));

    std::vector<RunnerEvent> early;
    while (secondsSince(start) < 0.35)
    {
        const auto before = std::chrono::steady_clock::now();
        auto got = runner->poll();
        EXPECT_LT(secondsSince(before), 0.005);
        early.insert(early.end(), got.begin(), got.end());
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(linesOf(early).empty());

    auto rest = untilFinished(*runner);
    EXPECT_EQ(linesOf(rest), (std::vector<std::string>{"ab"}));
}

TEST(WriterRunner, OneAtATime)
{
    auto runner = makeRunner();
    ASSERT_TRUE(runner->start({"slow"}));
    EXPECT_TRUE(runner->busy());
    EXPECT_FALSE(runner->start({"quick"}));
    untilFinished(*runner);
    EXPECT_TRUE(runner->start({"quick"}));
    untilFinished(*runner);
}

TEST(WriterRunner, FailuresByCodeAndByRuntimeError)
{
    auto runner = makeRunner();
    ASSERT_TRUE(runner->start({"fail"}));
    auto failed = untilFinished(*runner);
    EXPECT_EQ(failed.back().code, 2);
    EXPECT_TRUE(failed.back().failed);

    ASSERT_TRUE(runner->start({"rt"}));
    auto rt = untilFinished(*runner);
    EXPECT_EQ(rt.back().code, 0);
    EXPECT_TRUE(rt.back().failed);
    EXPECT_EQ(linesOf(rt), (std::vector<std::string>{"[Error]: Runtime error occurred"}));
}

TEST(WriterRunner, TheEnvironmentIsPassed)
{
    auto runner = makeRunner();
    ASSERT_TRUE(runner->start({"env"}));
    EXPECT_EQ(linesOf(untilFinished(*runner)), (std::vector<std::string>{"/the/site"}));
    EXPECT_EQ(runner->query({"env"}).out, "/the/site\n");
}

TEST(WriterRunner, ClosingStopsTheCommand)
{
    const auto pidFile = std::filesystem::temp_directory_path() / "pg_writer_runner_pid";
    std::filesystem::remove(pidFile);

    auto runner = makeRunner();
    ASSERT_TRUE(runner->start({"long", pidFile.string()}));
    const auto waitStart = std::chrono::steady_clock::now();
    while (not std::filesystem::exists(pidFile) and secondsSince(waitStart) < 2.0)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    int pid = 0;
    std::ifstream(pidFile) >> pid;
    ASSERT_GT(pid, 0);

    const auto start = std::chrono::steady_clock::now();
    runner.reset();
    EXPECT_LT(secondsSince(start), 4.0);
    errno = 0;
    EXPECT_NE(kill(-pid, 0), 0);
    EXPECT_EQ(errno, ESRCH);
    std::filesystem::remove(pidFile);
}

TEST(WriterRunner, AQueryRunsWhileACommandDoes)
{
    auto runner = makeRunner();
    ASSERT_TRUE(runner->start({"slow"}));
    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(runner->query({"quick"}).out, "quick\n");
    EXPECT_LT(secondsSince(start), 0.5);
    untilFinished(*runner);
}
