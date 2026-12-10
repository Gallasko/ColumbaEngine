#include "stdafx.h"

#include <algorithm>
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
#include "Helpers/inputmodule_vm.h"
#include "Input/input.h"
#include "Input/inputcomponent.h"
#include "Systems/coresystems.h"
#include "Systems/windowmodule.h"
#include "Systems/windowrequests.h"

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
            for (const std::string name : {"square.pg", "calculation.pg", "fits.pg"})
            {
                MockLogger logger;
                ErrorCatcher errors;

                const auto script = sampleFolder() + name;

                Input input;
                WindowRequests requests;
                requests.setCurrentSize(960, 540);

                {
                    EntitySystem ecs;
                    ecs.addCustomVmModuleRegistrar([&input](VM& vm) { vm.addNativeModule("input", InputModuleVM{&input}); });
                    ecs.addCustomVmModuleRegistrar([&requests](VM& vm) { vm.addNativeModule("window", WindowModule{&requests}); });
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
                ecs.addCustomVmModuleRegistrar([&input](VM& vm) { vm.addNativeModule("input", InputModuleVM{&input}); });
                ecs.addCustomVmModuleRegistrar([&requests](VM& vm) { vm.addNativeModule("window", WindowModule{&requests}); });
                MasterRenderer renderer;
                ecs.getComponentRegistry()->setSystemSaveFile((fs::path(main).parent_path() / "systems.sz").string());
                ecs.createSystem<PositionComponentSystem>();
                ecs.createSystem<Simple2DObjectSystem>(&renderer);

                VM vm;
                ecs.setupVm(vm);

                EXPECT_EQ(vm.interpretFromFile(main), InterpretResult::OK) << name;

                // Frames 0-1 idle, then the button, the space key and the mouse are down and the mouse moves,
                // and a click is sent: the pressed branches of the entries run too
                for (int i = 0; i < 6; ++i)
                {
                    if (i == 2)
                    {
                        input.grabMouse(1);
                        input.grabKey(SDL_SCANCODE_SPACE);
                        input.registerMouseMove(Point2D{300.f, 200.f}, Point2D{5.f, 5.f});
                        ecs.sendEvent(OnMouseClick{Point2D{300.f, 200.f}, 1});
                    }

                    if (i == 4)
                        input.registerMouseMove(Point2D{320.f, 210.f}, Point2D{20.f, 10.f});

                    ecs.sendEvent(TickEvent{16.0f});
                    ecs.executeOnce();
                    ecs.executeOnce();
                }

                EXPECT_TRUE(errors.lines.empty()) << name << ": " << (errors.lines.empty() ? "" : errors.lines[0]);
            }
        }

        namespace
        {
            struct CheatEntry
            {
                std::string group;
                std::string title;
                std::string description;
                std::string example;
            };

            // The entries of cheatsheet.pg: a "//// Group | Title" line opens one, its "// " lines are the
            // description, the rest up to the next marker is the example
            std::vector<CheatEntry> readCheatSheet()
            {
                std::ifstream in(std::string(PG_SOURCE_DIR) + "/examples/Columba/playground/cheatsheet.pg");
                std::vector<CheatEntry> entries;
                std::string line;
                bool inDescription = false;

                while (std::getline(in, line))
                {
                    const auto bar = line.find('|');

                    // Same rules as parseCheatSheet in playground.js: a "//// " line without a bar is no marker
                    if (line.rfind("//// ", 0) == 0 and bar != std::string::npos)
                    {
                        CheatEntry entry;

                        {
                            auto trim = [](std::string text) {
                                const auto first = text.find_first_not_of(' ');
                                const auto last = text.find_last_not_of(' ');
                                return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
                            };

                            entry.group = trim(line.substr(5, bar - 5));
                            entry.title = trim(line.substr(bar + 1));
                        }

                        entries.push_back(entry);
                        inDescription = true;
                    }
                    else if (not entries.empty())
                    {
                        auto& entry = entries.back();

                        if (inDescription and (line == "//" or line.rfind("// ", 0) == 0))
                        {
                            entry.description += (line.size() > 3 ? line.substr(3) : std::string()) + "\n";
                        }
                        else
                        {
                            inDescription = false;
                            entry.example += line + "\n";
                        }
                    }
                }

                for (auto& entry : entries)
                {
                    while (not entry.example.empty() and (entry.example.back() == '\n' or entry.example.back() == ' '))
                        entry.example.pop_back();

                    entry.example += "\n";
                }

                return entries;
            }
        }

        TEST(playground_test, each_cheat_sheet_entry_runs)
        {
            const auto entries = readCheatSheet();

            ASSERT_GE(entries.size(), 9u);

            int index = 0;

            for (const auto& entry : entries)
            {
                const auto label = entry.group + " | " + entry.title;

                EXPECT_FALSE(entry.group.empty()) << label;
                EXPECT_FALSE(entry.title.empty()) << label;
                EXPECT_FALSE(entry.description.empty()) << label;
                EXPECT_NE(entry.example.size(), 1u) << label;

                MockLogger logger;
                ErrorCatcher errors;

                const auto main = writeMain("cheat_" + std::to_string(index++), entry.example);

                Input input;
                WindowRequests requests;
                requests.setCurrentSize(960, 540);

                EntitySystem ecs;
                ecs.addCustomVmModuleRegistrar([&input](VM& vm) { vm.addNativeModule("input", InputModuleVM{&input}); });
                ecs.addCustomVmModuleRegistrar([&requests](VM& vm) { vm.addNativeModule("window", WindowModule{&requests}); });
                MasterRenderer renderer;
                ecs.getComponentRegistry()->setSystemSaveFile((fs::path(main).parent_path() / "systems.sz").string());
                ecs.createSystem<PositionComponentSystem>();
                ecs.createSystem<Simple2DObjectSystem>(&renderer);

                VM vm;
                ecs.setupVm(vm);

                EXPECT_EQ(vm.interpretFromFile(main), InterpretResult::OK) << label;

                // Frames 0-1 idle, then the button, the space key and the mouse are down and the mouse moves,
                // and a click is sent: the pressed branches of the entries run too
                for (int i = 0; i < 6; ++i)
                {
                    if (i == 2)
                    {
                        input.grabMouse(1);
                        input.grabKey(SDL_SCANCODE_SPACE);
                        input.registerMouseMove(Point2D{300.f, 200.f}, Point2D{5.f, 5.f});
                        ecs.sendEvent(OnMouseClick{Point2D{300.f, 200.f}, 1});
                    }

                    if (i == 4)
                        input.registerMouseMove(Point2D{320.f, 210.f}, Point2D{20.f, 10.f});

                    ecs.sendEvent(TickEvent{16.0f});
                    ecs.executeOnce();
                    ecs.executeOnce();
                }

                EXPECT_TRUE(errors.lines.empty()) << label << ": " << (errors.lines.empty() ? "" : errors.lines[0]);
            }
        }

        TEST(playground_test, the_cheat_sheet_has_the_six_groups_in_order)
        {
            std::vector<std::string> groups;

            for (const auto& entry : readCheatSheet())
            {
                if (std::find(groups.begin(), groups.end(), entry.group) == groups.end())
                    groups.push_back(entry.group);
            }

            const std::vector<std::string> expected = {"Screen", "Time", "Mouse and keys", "Drawing", "Systems", "Output"};

            EXPECT_EQ(groups, expected);
        }
    }
}
