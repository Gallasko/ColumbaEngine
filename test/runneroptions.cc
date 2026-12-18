#include "stdafx.h"

#include <filesystem>
#include <fstream>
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

        TEST(runner_options_test, a_given_size_is_marked)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "main.pg"}, options, error));
            EXPECT_FALSE(options.sizeGiven);

            ASSERT_TRUE(parse({"columba", "--width", "640", "main.pg"}, options, error));
            EXPECT_TRUE(options.sizeGiven);
        }

        TEST(runner_options_test, ExportWebOptions)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "--export-web", "out", "--no-threads", "-O2", "--temp", "t", "--verbose", "main.pg"}, options, error)) << error;

            EXPECT_EQ(options.exportWeb, "out");
            EXPECT_TRUE(options.noThreads);
            EXPECT_EQ(options.tempDir, "t");
            EXPECT_TRUE(options.verbose);
            ASSERT_TRUE(options.level.has_value());
            EXPECT_EQ(*options.level, VmOptimizationLevel::O2);
            EXPECT_EQ(options.script, "main.pg");
        }

        TEST(runner_options_test, ExportDesktopOptions)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "--export", "out", "-O2", "--temp", "t", "--verbose", "main.pg"}, options, error)) << error;

            EXPECT_EQ(options.exportDesktop, "out");
            EXPECT_EQ(options.exportWeb, "");
            EXPECT_EQ(options.tempDir, "t");
            EXPECT_TRUE(options.verbose);
            ASSERT_TRUE(options.level.has_value());
            EXPECT_EQ(*options.level, VmOptimizationLevel::O2);
            EXPECT_EQ(options.script, "main.pg");
        }

        TEST(runner_options_test, ExportDesktopRefusals)
        {
            MockLogger logger;

            const std::vector<std::pair<std::vector<std::string>, std::string>> refused = {
                {{"columba", "--export", "a", "--export-web", "b", "main.pg"}, "--export and --export-web cannot be used together"},
                {{"columba", "--export", "a", "--no-threads", "main.pg"}, "--no-threads is an option of --export-web"},
                {{"columba", "--export"}, "--export needs a value"},
                {{"columba", "--export", "out", "--quit-after", "2", "main.pg"}, "--quit-after is not an option of --export"},
                {{"columba", "--export", "out", "--no-watch", "main.pg"}, "--no-watch is not an option of --export"},
                {{"columba", "--export", "out", "main.pg", "level2"}, "--export takes no program arguments: level2"},
            };

            for (const auto& [words, expected] : refused)
            {
                RunnerOptions options;
                std::string error;

                EXPECT_FALSE(parse(words, options, error)) << expected;
                EXPECT_EQ(error, expected);
            }
        }

        TEST(runner_options_test, ExportTargetOptions)
        {
            MockLogger logger;

            RunnerOptions options;
            std::string error;

            ASSERT_TRUE(parse({"columba", "--export", "out", "--target", "windows", "main.pg"}, options, error)) << error;
            EXPECT_EQ(options.exportDesktop, "out");
            EXPECT_EQ(options.target, "windows");
            EXPECT_FALSE(options.prebuilt);

            RunnerOptions web;
            ASSERT_TRUE(parse({"columba", "--export-web", "out", "--prebuilt", "main.pg"}, web, error)) << error;
            EXPECT_TRUE(web.prebuilt);
        }

        TEST(runner_options_test, ExportTargetRefusals)
        {
            MockLogger logger;

            const std::vector<std::pair<std::vector<std::string>, std::string>> refused = {
                {{"columba", "--target", "windows", "main.pg"}, "--target needs --export"},
                {{"columba", "--export", "out", "--target", "macos", "main.pg"}, "--target is linux or windows"},
                {{"columba", "--export-web", "out", "--target", "linux", "main.pg"}, "--target needs --export"},
                {{"columba", "--prebuilt", "main.pg"}, "--prebuilt needs --export or --export-web"},
            };

            for (const auto& [words, expected] : refused)
            {
                RunnerOptions options;
                std::string error;

                EXPECT_FALSE(parse(words, options, error)) << expected;
                EXPECT_EQ(error, expected);
            }
        }

        TEST(runner_options_test, ExportWebRefusals)
        {
            MockLogger logger;

            const std::vector<std::pair<std::vector<std::string>, std::string>> refused = {
                {{"columba", "--no-threads", "main.pg"}, "--no-threads needs --export-web"},
                {{"columba", "--temp", "t", "main.pg"}, "--temp needs --export or --export-web"},
                {{"columba", "--verbose", "main.pg"}, "--verbose needs --export or --export-web"},
                {{"columba", "--export-web"}, "--export-web needs a value"},
                {{"columba", "--export-web", "out", "--quit-after", "2", "main.pg"}, "--quit-after is not an option of --export-web"},
                {{"columba", "--export-web", "out", "--no-watch", "main.pg"}, "--no-watch is not an option of --export-web"},
                {{"columba", "--export-web", "out", "main.pg", "level2"}, "--export-web takes no program arguments: level2"},
            };

            for (const auto& [words, expected] : refused)
            {
                RunnerOptions options;
                std::string error;

                EXPECT_FALSE(parse(words, options, error)) << expected;
                EXPECT_EQ(error, expected);
            }
        }

        namespace
        {
            namespace fs = std::filesystem;

            // A fresh folder holding the named empty files
            std::string folderWith(const std::string& name, const std::vector<std::string>& files)
            {
                auto folder = fs::temp_directory_path() / ("pg_runner_resolve_" + name);
                fs::remove_all(folder);
                fs::create_directories(folder);

                for (const auto& file : files)
                    std::ofstream(folder / file) << "";

                return folder.string();
            }
        }

        TEST(runner_options_test, a_folder_is_its_main_pg)
        {
            auto folder = folderWith("main", {"main.pg"});

            std::string mainPg, projectFile, error;
            ASSERT_TRUE(resolveProgram(folder, mainPg, projectFile, error)) << error;

            EXPECT_EQ(fs::path(mainPg), fs::path(folder) / "main.pg");
            EXPECT_EQ(projectFile, "");
        }

        TEST(runner_options_test, a_folder_with_a_project_needs_no_main_pg)
        {
            auto folder = folderWith("project", {"project.sz"});

            std::string mainPg, projectFile, error;
            ASSERT_TRUE(resolveProgram(folder, mainPg, projectFile, error)) << error;

            EXPECT_EQ(mainPg, "");
            EXPECT_EQ(fs::path(projectFile), fs::path(folder) / "project.sz");
        }

        TEST(runner_options_test, a_main_pg_beside_a_project_has_both)
        {
            auto folder = folderWith("both", {"main.pg", "project.sz"});

            std::string mainPg, projectFile, error;
            ASSERT_TRUE(resolveProgram(folder + "/main.pg", mainPg, projectFile, error)) << error;

            EXPECT_EQ(fs::path(mainPg), fs::path(folder) / "main.pg");
            EXPECT_EQ(fs::path(projectFile), fs::path(folder) / "project.sz");
        }

        TEST(runner_options_test, a_folder_with_neither_is_refused)
        {
            auto folder = folderWith("neither", {});

            std::string mainPg, projectFile, error;
            EXPECT_FALSE(resolveProgram(folder, mainPg, projectFile, error));
            EXPECT_EQ(error, folder + " has no main.pg or project.sz");
        }

        TEST(runner_options_test, a_missing_script_is_refused)
        {
            auto folder = folderWith("missing", {});

            std::string mainPg, projectFile, error;
            EXPECT_FALSE(resolveProgram(folder + "/nope.pg", mainPg, projectFile, error));
            EXPECT_EQ(error, "cannot open " + folder + "/nope.pg");
        }
    }
}
