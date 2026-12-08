#include "stdafx.h"

#include "gtest/gtest.h"

#include "webprogram.h"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            // A folder of the test's own, removed when it ends
            struct Scratch
            {
                fs::path dir;

                Scratch()
                {
                    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
                    dir = fs::temp_directory_path() / ("pg_webprogram_" + std::string(info->name()) + "_" + std::to_string(getpid()));
                    fs::remove_all(dir);
                    fs::create_directories(dir);
                }

                ~Scratch() { fs::remove_all(dir); }
            };
        }

        TEST(PrepareWebRun, PrepareWebRunKeepsTheExportedSettings)
        {
            const WebProgram program = {"/x/main.pg", "", 2, 800, 600, "boids"};

            RunnerOptions options;
            std::string mainPg, error;
            std::optional<ProjectFile> project;

            ASSERT_TRUE(prepareWebRun(program, options, mainPg, project, error)) << error;

            EXPECT_EQ(options.width, 800);
            EXPECT_EQ(options.height, 600);
            ASSERT_TRUE(options.level.has_value());
            EXPECT_EQ(*options.level, VmOptimizationLevel::O2);
            EXPECT_EQ(options.saveName, "boids");
            EXPECT_FALSE(options.watch);
            EXPECT_EQ(options.launchFolder, "/program");
            EXPECT_EQ(mainPg, "/x/main.pg");
            EXPECT_FALSE(project.has_value());
        }

        TEST(PrepareWebRun, PrepareWebRunDefaultLevel)
        {
            const WebProgram program = {"/x/main.pg", "", -1, 800, 600, "boids"};

            RunnerOptions options;
            std::string mainPg, error;
            std::optional<ProjectFile> project;

            ASSERT_TRUE(prepareWebRun(program, options, mainPg, project, error)) << error;

            EXPECT_FALSE(options.level.has_value());
        }

        TEST(PrepareWebRun, PrepareWebRunReadsTheProject)
        {
            Scratch scratch;
            const auto path = (scratch.dir / "project.sz").string();

            std::ofstream(path) << "1.0.0\nproject: ProjectFile {\n\tname: __PGSA string {x},\n\twidth: __PGSA int {640}\n}\n";

            const WebProgram program = {"", path.c_str(), -1, 800, 600, "x"};

            RunnerOptions options;
            std::string mainPg, error;
            std::optional<ProjectFile> project;

            ASSERT_TRUE(prepareWebRun(program, options, mainPg, project, error)) << error;

            EXPECT_EQ(options.width, 640);
            ASSERT_TRUE(project.has_value());
            EXPECT_EQ(project->name, "x");
            EXPECT_EQ(mainPg, "");
        }

        TEST(PrepareWebRun, PrepareWebRunRefusesABrokenProject)
        {
            Scratch scratch;
            const auto path = (scratch.dir / "project.sz").string();

            std::ofstream(path) << "1.0.0\nproject: ProjectFile {\n\tname: __PGSA string {x},\n\twidth: __PGSA int {0}\n}\n";

            const WebProgram program = {"/x/main.pg", path.c_str(), -1, 800, 600, "x"};

            RunnerOptions options;
            std::string mainPg, error;
            std::optional<ProjectFile> project;

            EXPECT_FALSE(prepareWebRun(program, options, mainPg, project, error));
            EXPECT_EQ(error.rfind("project.sz", 0), 0u) << error;
        }
    }
}
