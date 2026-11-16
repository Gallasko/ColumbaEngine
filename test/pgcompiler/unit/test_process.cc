#include "gtest/gtest.h"

#include "Helpers/process.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <string>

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

#endif
