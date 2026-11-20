#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <string>

#include "gtest/gtest.h"

#include "Files/enginepaths.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            // A fresh empty folder under the system temp folder
            fs::path makeFolder(const std::string& name)
            {
                auto folder = fs::temp_directory_path() / ("pg_enginepaths_" + name);
                fs::remove_all(folder);
                fs::create_directories(folder);
                return folder;
            }

            // The two things that make a folder an engine root
            void fillEngineFiles(const fs::path& folder, bool withShaders = true)
            {
                fs::create_directories(folder / "res");
                std::ofstream(folder / "res" / "logManager.pg") << "print(\"log\")\n";

                if (withShaders)
                    fs::create_directories(folder / "shader");
            }
        }

        TEST(engine_paths_test, empty_root_keeps_relative_paths)
        {
            MockLogger logger;

            setEngineRoot("");

            EXPECT_EQ(enginePath("res/None.png"), "res/None.png");
        }

        TEST(engine_paths_test, root_gets_one_trailing_slash)
        {
            MockLogger logger;

            setEngineRoot("/opt/columba");
            EXPECT_EQ(enginePath("shader/default.vs"), "/opt/columba/shader/default.vs");

            setEngineRoot("/opt/columba/");
            EXPECT_EQ(enginePath("shader/default.vs"), "/opt/columba/shader/default.vs");

            setEngineRoot("");
        }

        TEST(engine_paths_test, finds_root_next_to_binary_first)
        {
            MockLogger logger;

            auto exeDir = makeFolder("exe_first_a");
            auto cwd = makeFolder("exe_first_b");
            fillEngineFiles(exeDir);
            fillEngineFiles(cwd);

            EXPECT_EQ(findEngineRoot(exeDir.string(), cwd.string()), exeDir.string() + "/");

            fs::remove_all(exeDir);
            fs::remove_all(cwd);
        }

        TEST(engine_paths_test, falls_back_to_cwd)
        {
            MockLogger logger;

            auto exeDir = makeFolder("fallback_a");
            auto cwd = makeFolder("fallback_b");
            fillEngineFiles(cwd);

            EXPECT_EQ(findEngineRoot(exeDir.string(), cwd.string()), cwd.string() + "/");

            fs::remove_all(exeDir);
            fs::remove_all(cwd);
        }

        TEST(engine_paths_test, a_folder_without_shaders_is_not_a_root)
        {
            MockLogger logger;

            auto exeDir = makeFolder("noshader_a");
            auto cwd = makeFolder("noshader_b");
            fillEngineFiles(exeDir, false);

            EXPECT_EQ(findEngineRoot(exeDir.string(), cwd.string()), "");

            fs::remove_all(exeDir);
            fs::remove_all(cwd);
        }

        TEST(engine_paths_test, a_marker_file_must_be_there_too)
        {
            MockLogger logger;

            // The repo root holds res/logManager.pg and shader/ but not a runner's own files
            auto exeDir = makeFolder("marker_a");
            auto cwd = makeFolder("marker_b");
            fillEngineFiles(cwd);

            EXPECT_EQ(findEngineRoot(exeDir.string(), cwd.string(), "res/font/default.ttf"), "");

            fs::create_directories(cwd / "res" / "font");
            std::ofstream(cwd / "res" / "font" / "default.ttf") << "font";

            EXPECT_EQ(findEngineRoot(exeDir.string(), cwd.string(), "res/font/default.ttf"), cwd.string() + "/");

            fs::remove_all(exeDir);
            fs::remove_all(cwd);
        }
    }
}
