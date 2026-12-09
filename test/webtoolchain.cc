#include "stdafx.h"

#include "gtest/gtest.h"

#include "webtoolchain.h"

#include <unistd.h>

#include <algorithm>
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

            struct Scratch
            {
                fs::path dir;

                Scratch()
                {
                    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
                    dir = fs::temp_directory_path() / ("pg_webtoolchain_" + std::string(info->name()) + "_" + std::to_string(getpid()));
                    fs::remove_all(dir);
                    fs::create_directories(dir);
                }

                ~Scratch() { fs::remove_all(dir); }
            };

            // As CMake writes it in a web tree (file(GENERATE))
            const char* const record =
                "1.0.0\n"
                "toolchain: WebToolchain {\n"
                "\ttree: __PGSA string {/x/em-nothreads},\n"
                "\tcompiler: __PGSA string {/emsdk/upstream/emscripten/em++},\n"
                "\tcompileFlags: Vector {\n"
                "\t\t__PGSA string {-O3},\n"
                "\t\t__PGSA string {-I/repo/src/Engine}\n"
                "\t},\n"
                "\tlinkInputs: Vector {\n"
                "\t\t__PGSA string {/x/em-nothreads/libColumbaWebRunner.a},\n"
                "\t\t__PGSA string {/x/em-nothreads/libColumbaEngine.a}\n"
                "\t},\n"
                "\tlinkFlags: Vector {\n"
                "\t\t__PGSA string {-sFORCE_FILESYSTEM=1}\n"
                "\t},\n"
                "\tengineFiles: Vector {\n"
                "\t\t__PGSA string {/repo/shader@/engine/shader}\n"
                "\t},\n"
                "\tthreads: __PGSA bool {false}\n"
                "}\n";
        }

        TEST(ReadWebToolchain, ReadWebToolchainReadsEveryField)
        {
            Scratch scratch;
            fs::create_directories(scratch.dir / "export");
            std::ofstream(scratch.dir / "export" / "columba_web_toolchain.sz") << record;

            WebToolchain toolchain;
            std::string error;

            ASSERT_TRUE(readWebToolchain(scratch.dir.string(), toolchain, error)) << error;

            EXPECT_EQ(toolchain.tree, "/x/em-nothreads");
            EXPECT_EQ(toolchain.compiler, "/emsdk/upstream/emscripten/em++");
            EXPECT_EQ(toolchain.compileFlags, (std::vector<std::string>{"-O3", "-I/repo/src/Engine"}));
            EXPECT_EQ(toolchain.linkInputs, (std::vector<std::string>{"/x/em-nothreads/libColumbaWebRunner.a", "/x/em-nothreads/libColumbaEngine.a"}));
            EXPECT_EQ(toolchain.linkFlags, (std::vector<std::string>{"-sFORCE_FILESYSTEM=1"}));
            EXPECT_EQ(toolchain.engineFiles, (std::vector<std::string>{"/repo/shader@/engine/shader"}));
            EXPECT_FALSE(toolchain.threads);
        }

        TEST(ReadWebToolchain, ReadWebToolchainMissingTellsWhatToBuild)
        {
            Scratch scratch;

            WebToolchain toolchain;
            std::string error;

            EXPECT_FALSE(readWebToolchain(scratch.dir.string(), toolchain, error));
            EXPECT_NE(error.find("run make ColumbaWebRunner in " + scratch.dir.string()), std::string::npos) << error;
        }

        // The trees this build was configured with: each one's record, once it is built
        TEST(ReadWebToolchain, ReadWebToolchainOfTheRealTrees)
        {
            for (const auto& [tree, threads] : {std::pair<std::string, bool>{COLUMBA_WEB_TREE, true}, {COLUMBA_WEB_NOTHREADS_TREE, false}})
            {
                // The record is written by the configure, the stamp by the runner's build
                if (not fs::exists(fs::path(tree) / "export" / "columba_web_toolchain.sz") or
                    not fs::exists(fs::path(tree) / "export" / "columba_web_built.stamp"))
                    GTEST_SKIP() << "no runner built in " << tree << ": make ColumbaWebRunner there";

                WebToolchain toolchain;
                std::string error;

                ASSERT_TRUE(readWebToolchain(tree, toolchain, error)) << error;

                EXPECT_EQ(toolchain.threads, threads) << tree;
                EXPECT_FALSE(toolchain.compiler.empty()) << tree;
                EXPECT_EQ(toolchain.linkInputs.size(), 2u) << tree;

                for (const auto& input : toolchain.linkInputs)
                    EXPECT_TRUE(fs::exists(input)) << input;
            }
        }

        TEST(ReadToolchainRecord, ReadToolchainRecordNamesItsRunner)
        {
            Scratch scratch;

            WebToolchain toolchain;
            std::string error;

            EXPECT_FALSE(readToolchainRecord(scratch.dir.string(), "columba_desktop_toolchain.sz", toolchain, error));
            EXPECT_NE(error.find("run make ColumbaDesktopRunner in " + scratch.dir.string()), std::string::npos) << error;

            // The desktop record is written by cmake, and only when its static libraries are there: the line says so
            EXPECT_NE(error.find("run cmake . in " + scratch.dir.string()), std::string::npos) << error;
            EXPECT_NE(error.find("apt install libpng-dev zlib1g-dev"), std::string::npos) << error;
        }

        // This tree's record, once make ColumbaDesktopRunner (or make Columba) wrote it
        TEST(ReadDesktopRecord, ReadDesktopRecordOfThisTree)
        {
            const fs::path record = fs::path(COLUMBA_DESKTOP_TREE) / "export" / "columba_desktop_toolchain.sz";

            if (not fs::exists(record))
                GTEST_SKIP() << "no " << record << ": make ColumbaDesktopRunner";

            WebToolchain toolchain;
            std::string error;

            ASSERT_TRUE(readToolchainRecord(COLUMBA_DESKTOP_TREE, "columba_desktop_toolchain.sz", toolchain, error)) << error;

            EXPECT_TRUE(toolchain.threads);

            auto endsWith = [](const std::string& text, const std::string& suffix) {
                return text.size() >= suffix.size() and text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
            };

            bool png = false, z = false;

            for (const auto& input : toolchain.linkInputs)
            {
                png = png or endsWith(input, "libpng16.a") or endsWith(input, "libpng.a");   // MinGW's has no version
                z = z or endsWith(input, "libz.a");

                // From the system, only what every Linux desktop has
                if (endsWith(input, ".so") or input.find(".so.") != std::string::npos)
                {
                    const auto name = fs::path(input).filename().string();
                    const bool allowed = name.rfind("libGL", 0) == 0 or name.rfind("libOpenGL", 0) == 0 or name.rfind("libX", 0) == 0
                                      or name.rfind("libxcb", 0) == 0;
                    EXPECT_TRUE(allowed) << input;
                }

                if (input.rfind("-", 0) != 0)
                    EXPECT_TRUE(fs::exists(input)) << input;
            }

            EXPECT_TRUE(png);
            EXPECT_TRUE(z);
            EXPECT_NE(std::find(toolchain.linkFlags.begin(), toolchain.linkFlags.end(), "-static-libstdc++"), toolchain.linkFlags.end());
            EXPECT_NE(std::find(toolchain.linkFlags.begin(), toolchain.linkFlags.end(), "-static-libgcc"), toolchain.linkFlags.end());
        }
    }
}
