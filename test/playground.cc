#include "stdafx.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "gtest/gtest.h"

#include "playground.h"

#include "Compiler/vm.h"
#include "Compiler/script_errors.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "Systems/coresystems.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            std::string writeMain(const std::string& name, const std::string& text)
            {
                auto folder = fs::temp_directory_path() / ("pg_playground_" + name);
                fs::remove_all(folder);
                fs::create_directories(folder);

                auto path = folder / "main.pg";
                std::ofstream(path) << text;

                return path.string();
            }

            // Every script error line sent to the sink while it lives
            struct ErrorCatcher
            {
                std::vector<std::string> lines;

                ErrorCatcher() { setScriptErrorSink([this](const std::string& text) { lines.push_back(text); }); }
                ~ErrorCatcher() { setScriptErrorSink({}); }
            };

            std::string sampleFolder()
            {
                return std::string(PG_SOURCE_DIR) + "/examples/Columba/playground/samples/";
            }
        }

        TEST(playground_test, the_listing_names_every_function)
        {
            MockLogger logger;

            EntitySystem ecs;
            bool compiled = false;

            const auto listing = bytecodeListing(ecs, writeMain("listing", "fun add(a, b) { return a + b }\nprint(add(1, 2))\n"), compiled);

            EXPECT_TRUE(compiled);
            EXPECT_NE(listing.find("== add =="), std::string::npos) << listing;
            EXPECT_NE(listing.find("== <script"), std::string::npos) << listing;
        }

        TEST(playground_test, the_listing_of_a_broken_script)
        {
            MockLogger logger;

            auto* before = std::cout.rdbuf();

            EntitySystem ecs;
            bool compiled = true;

            bytecodeListing(ecs, writeMain("broken", "var x = ;\n"), compiled);

            EXPECT_FALSE(compiled);
            EXPECT_EQ(std::cout.rdbuf(), before);
        }

        TEST(playground_test, a_multi_line_text_is_one_tagged_line_each)
        {
            std::ostringstream out;

            writePlaygroundLine(out, "error", "a\nb");

            EXPECT_EQ(out.str(), "@pg:error a\n@pg:error b\n");
        }

        TEST(playground_test, a_print_with_newlines_is_one_out_line_each)
        {
            std::ostringstream out;

            // The runner's print sink is this call, with "out"
            writePlaygroundLine(out, "out", "a\nb");

            EXPECT_EQ(out.str(), "@pg:out a\n@pg:out b\n");
        }

        TEST(playground_test, stopped_is_written_once_per_flag)
        {
            std::ostringstream out;
            bool stopped = false;

            writePlaygroundStopped(out, stopped);
            writePlaygroundStopped(out, stopped);

            EXPECT_EQ(out.str(), "@pg:stopped\n");
        }

        TEST(playground_test, each_sample_compiles_and_runs)
        {
            for (const std::string name : {"square.pg", "calculation.pg"})
            {
                MockLogger logger;
                ErrorCatcher errors;

                const auto script = sampleFolder() + name;

                {
                    EntitySystem ecs;
                    bool compiled = false;
                    const auto listing = bytecodeListing(ecs, script, compiled);

                    EXPECT_TRUE(compiled) << name;
                    EXPECT_FALSE(listing.empty()) << name;
                }

                // Run it on a copy in a folder of its own: its systems save beside it
                std::ifstream in(script);
                std::stringstream text;
                text << in.rdbuf();
                const auto main = writeMain(std::string("sample_") + name, text.str());

                EntitySystem ecs;
                MasterRenderer renderer;
                ecs.getComponentRegistry()->setSystemSaveFile((fs::path(main).parent_path() / "systems.sz").string());
                ecs.createSystem<PositionComponentSystem>();
                ecs.createSystem<Simple2DObjectSystem>(&renderer);

                VM vm;
                ecs.setupVm(vm);

                EXPECT_EQ(vm.interpretFromFile(main), InterpretResult::OK) << name;

                for (int i = 0; i < 4; ++i)
                {
                    ecs.sendEvent(TickEvent{16.0f});
                    ecs.executeOnce();
                    ecs.executeOnce();
                }

                EXPECT_TRUE(errors.lines.empty()) << name << ": " << (errors.lines.empty() ? "" : errors.lines[0]);
            }
        }
    }
}
