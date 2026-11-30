#include "stdafx.h"

#include <string>
#include <vector>

#include "gtest/gtest.h"

#include "runneroptions.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // Parse a command line given as words, the first being the program name
            bool parse(std::vector<std::string> words, RunnerOptions& options, std::string& error)
            {
                std::vector<char*> argv;

                for (auto& word : words)
                    argv.push_back(word.data());

                return parseRunnerOptions(static_cast<int>(argv.size()), argv.data(), options, error);
            }
        }

        TEST(runner_options_test, defaults)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "main.pg"}, options, error));

            EXPECT_EQ(options.script, "main.pg");
            EXPECT_EQ(options.width, 1280);
            EXPECT_EQ(options.height, 720);
            EXPECT_FALSE(options.level.has_value());
            EXPECT_TRUE(options.watch);
            EXPECT_DOUBLE_EQ(options.quitAfter, 0.0);
        }

        TEST(runner_options_test, all_options)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "--width", "800", "--height", "600", "-O1", "--no-watch", "--quit-after", "2.5", "game/main.pg"}, options, error));

            EXPECT_EQ(options.script, "game/main.pg");
            EXPECT_EQ(options.width, 800);
            EXPECT_EQ(options.height, 600);
            ASSERT_TRUE(options.level.has_value());
            EXPECT_EQ(*options.level, VmOptimizationLevel::O1);
            EXPECT_FALSE(options.watch);
            EXPECT_DOUBLE_EQ(options.quitAfter, 2.5);
        }

        TEST(runner_options_test, missing_script)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            EXPECT_FALSE(parse({"columba"}, options, error));
            EXPECT_NE(error.find("no script"), std::string::npos);
        }

        TEST(runner_options_test, bad_number)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            EXPECT_FALSE(parse({"columba", "--width", "wide", "main.pg"}, options, error));
            EXPECT_NE(error.find("--width"), std::string::npos);
        }

        TEST(runner_options_test, two_words_are_a_script_and_an_argument)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "a.pg", "b.pg"}, options, error));

            EXPECT_EQ(options.script, "a.pg");
            EXPECT_EQ(options.programArgs, (std::vector<std::string>{"b.pg"}));
        }

        TEST(runner_options_test, words_after_the_script_are_the_programs)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "--width", "800", "main.pg", "atlas.png", "--width", "3"}, options, error));

            EXPECT_EQ(options.script, "main.pg");
            EXPECT_EQ(options.width, 800);
            EXPECT_EQ(options.programArgs, (std::vector<std::string>{"atlas.png", "--width", "3"}));
        }

        TEST(runner_options_test, unknown_option)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            EXPECT_FALSE(parse({"columba", "--fast", "main.pg"}, options, error));
            EXPECT_NE(error.find("--fast"), std::string::npos);
        }
    }
}
