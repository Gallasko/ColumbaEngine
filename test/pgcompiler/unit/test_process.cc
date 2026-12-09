#include "gtest/gtest.h"

#include "Helpers/process.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <string>
#include <thread>

#ifndef _WIN32
#include <signal.h>
#include <unistd.h>
#endif

#ifndef _WIN32

namespace pg
{
    namespace test
    {
        namespace
        {
            double secondsSince(std::chrono::steady_clock::time_point start)
            {
                return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            }
        }

        TEST(ProcessRun, CodeAndOutputs)
        {
            auto r = process::run({"sh", "-c", "printf out; printf err >&2; exit 3"}, {});
            EXPECT_EQ(r.code, 3);
            EXPECT_EQ(r.out, "out");
            EXPECT_EQ(r.err, "err");
        }

        TEST(ProcessRun, InputAndCwd)
        {
            process::Options withInput;
            withInput.input = "abc";
            EXPECT_EQ(process::run({"cat"}, withInput).out, "abc");

            process::Options inTmp;
            inTmp.cwd = "/tmp";
            EXPECT_EQ(process::run({"pwd"}, inTmp).out, "/tmp\n");
        }

        TEST(ProcessRun, EnvAdded)
        {
            process::Options options;
            options.env = {{"PG_T", "x"}};
            EXPECT_EQ(process::run({"sh", "-c", "printf %s \"$PG_T\""}, options).out, "x");
        }

        TEST(ProcessRun, CannotStart)
        {
            auto r = process::run({"/no/such/program"}, {});
            EXPECT_EQ(r.code, 127);
            EXPECT_NE(r.err.find("/no/such/program"), std::string::npos) << r.err;
        }

        TEST(ProcessRun, ChunksArriveAsTheyCome)
        {
            const auto start = std::chrono::steady_clock::now();
            double firstAt = -1.0;
            std::string seen;

            process::Options options;
            options.onOutput = [&](const std::string& chunk, bool isErr) {
                EXPECT_FALSE(isErr);
                if (firstAt < 0.0)
                    firstAt = secondsSince(start);
                seen += chunk;
            };

            auto r = process::run({"sh", "-c", "printf a; sleep 0.4; printf b"}, options);
            EXPECT_GE(firstAt, 0.0);
            EXPECT_LT(firstAt, 0.3);
            EXPECT_EQ(seen, "ab");
            EXPECT_EQ(r.out, "ab");
        }

        TEST(ProcessRun, StopKillsTheGroup)
        {
            const int pid = process::start({"sh", "-c", "sleep 30 & sleep 30"}, "");
            ASSERT_GT(pid, 0);

            const auto start = std::chrono::steady_clock::now();
            process::stop(pid);
            EXPECT_LT(secondsSince(start), 4.0);

            errno = 0;
            EXPECT_NE(kill(-pid, 0), 0);
            EXPECT_EQ(errno, ESRCH);
        }

        TEST(ProcessRun, OwnGroupPidGiven)
        {
            int calls = 0;
            int given = 0;
            bool leads = false;

            process::Options options;
            options.ownGroup = true;
            options.onStart = [&](int pid) {
                ++calls;
                given = pid;
                leads = getpgid(pid) == pid;
            };

            auto r = process::run({"sh", "-c", "sleep 0.2"}, options);
            EXPECT_EQ(r.code, 0);
            EXPECT_EQ(calls, 1);
            EXPECT_GT(given, 0);
            EXPECT_TRUE(leads);
        }
    }
}

#else

// The same contract on Windows, through cmd.exe
namespace pg
{
    namespace test
    {
        TEST(ProcessRun, CodeAndOutputs)
        {
            auto r = process::run({"cmd", "/c", "echo out& echo err 1>&2& exit /b 3"}, {});
            EXPECT_EQ(r.code, 3);
            EXPECT_EQ(r.out, "out\r\n");
            EXPECT_EQ(r.err, "err \r\n");
        }

        TEST(ProcessRun, InputAndCwd)
        {
            process::Options withInput;
            withInput.input = "abc\r\n";

            auto r = process::run({"findstr", "b"}, withInput);
            EXPECT_EQ(r.code, 0);
            EXPECT_EQ(r.out, "abc\r\n");

            process::Options inWindows;
            inWindows.cwd = "C:\\Windows";

            auto cwd = process::run({"cmd", "/c", "cd"}, inWindows);
            EXPECT_EQ(cwd.out, "C:\\Windows\r\n");
        }

        TEST(ProcessRun, LargeInputAndOutputTogether)
        {
            // Both larger than a pipe's buffer: written and read together, neither waits on the other
            process::Options options;
            for (int i = 0; i < 1024; ++i)
                options.input += std::string(1022, 'x') + "\r\n";   // findstr takes lines of up to 8 KB

            auto r = process::run({"findstr", "x"}, options);
            EXPECT_EQ(r.code, 0);
            EXPECT_EQ(r.out.size(), options.input.size());
        }

        TEST(ProcessRun, ArgumentsKeepTheirSpacesAndQuotes)
        {
            // A word given to a C program comes back as it was: findstr /c: takes the whole literal
            process::Options options;
            options.input = "say \"a b\" here\r\nother\r\n";

            auto r = process::run({"findstr", "/c:\"a b\""}, options);
            EXPECT_EQ(r.code, 0) << r.err;
            EXPECT_EQ(r.out, "say \"a b\" here\r\n");
        }

        TEST(ProcessRun, EnvAdded)
        {
            process::Options options;
            options.env = {{"PG_PROCESS_TEST", "v w"}};

            auto r = process::run({"cmd", "/c", "echo %PG_PROCESS_TEST%"}, options);
            EXPECT_EQ(r.out, "v w\r\n");
        }

        TEST(ProcessRun, CannotStart)
        {
            auto r = process::run({"pg_no_such_program_xyz"}, {});
            EXPECT_EQ(r.code, 127);
            EXPECT_NE(r.err.find("cannot start"), std::string::npos) << r.err;

            process::Options nowhere;
            nowhere.cwd = "C:\\pg_no_such_folder_xyz";
            EXPECT_EQ(process::run({"cmd", "/c", "exit 0"}, nowhere).code, 127);
        }

        TEST(ProcessRun, ChunksArriveAsTheyCome)
        {
            process::Options options;
            std::string seen;
            options.onOutput = [&seen](const std::string& chunk, bool isErr) {
                if (not isErr)
                    seen += chunk;
            };

            auto r = process::run({"cmd", "/c", "echo one& echo two"}, options);
            EXPECT_EQ(r.code, 0);
            EXPECT_EQ(seen, r.out);
            EXPECT_EQ(r.out, "one\r\ntwo\r\n");
        }

        TEST(ProcessRun, StopEndsTheRunAndWhatItStarted)
        {
            process::Options options;
            std::atomic<int> pid{0};
            options.onStart = [&pid](int started) { pid = started; };

            const auto start = std::chrono::steady_clock::now();

            std::thread stopper([&pid]() {
                while (pid == 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));

                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                process::stop(pid);
            });

            // cmd's child (ping) holds the pipes open: the run ends only when the job took both
            auto r = process::run({"cmd", "/c", "ping -n 30 127.0.0.1 >nul"}, options);
            stopper.join();

            EXPECT_EQ(r.code, 128 + 15);
            EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 10.0);
        }

        TEST(ProcessStart, StartsDetachedAndStops)
        {
            const int pid = process::start({"cmd", "/c", "ping -n 30 127.0.0.1 >nul"}, "");
            ASSERT_GT(pid, 0);
            process::stop(pid);
        }
    }
}

#endif
