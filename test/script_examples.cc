#include "stdafx.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "gtest/gtest.h"

#include "Init/scriptmodules.h"

#include "Compiler/vm.h"
#include "Compiler/script_errors.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "Helpers/osmodule.h"
#include "Input/input.h"
#include "Systems/coresystems.h"
#include "Systems/windowrequests.h"
#include "2D/texture.h"
#include "Scene/scenemanager.h"
#include "UI/enginefactories.h"
#include "UI/prefab.h"
#include "UI/prefabfactory.h"
#include "UI/sizer.h"
#include "UI/themesystem.h"
#include "UI/ttftext.h"
#include "logger.h"

#include "mocklogger.h"

// The examples of the script reference (docs/script_examples/<module>.pg, read by tools/script_docs/examples.pg
// for the pages): each one runs here, and prints what its `// Output:` block says
namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            struct DocExample
            {
                std::string where;
                std::string code;
                std::vector<std::string> flags;
                bool hasOutput = false;
                std::vector<std::string> output;

                bool flagged(const std::string& flag) const { return std::find(flags.begin(), flags.end(), flag) != flags.end(); }
            };

            std::string trimmed(const std::string& text)
            {
                const auto begin = text.find_first_not_of(" \t\r");

                if (begin == std::string::npos)
                    return "";

                return text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
            }

            // The same reading as tools/script_docs/examples.pg: `//// name | flags`, the code, then `// Output:`
            DocExample closeExample(const std::string& where, const std::vector<std::string>& flags, const std::vector<std::string>& lines)
            {
                DocExample example;
                example.where = where;
                example.flags = flags;

                size_t codeEnd = lines.size();

                for (size_t i = 0; i < lines.size(); ++i)
                {
                    if (trimmed(lines[i]) == "// Output:")
                        codeEnd = i;
                }

                if (codeEnd < lines.size())
                {
                    example.hasOutput = true;

                    for (size_t j = codeEnd + 1; j < lines.size(); ++j)
                    {
                        if (lines[j].rfind("// ", 0) == 0)
                            example.output.push_back(lines[j].substr(3));
                        else if (trimmed(lines[j]) == "//")
                            example.output.push_back("");
                    }

                    while (not example.output.empty() and example.output.back().empty())
                        example.output.pop_back();
                }

                std::ostringstream code;

                for (size_t k = 0; k < codeEnd; ++k)
                    code << lines[k] << "\n";

                example.code = code.str();
                return example;
            }

            std::vector<DocExample> readExamples(const fs::path& file)
            {
                std::ifstream in(file);
                std::vector<DocExample> examples;
                std::vector<std::string> lines;
                std::vector<std::string> flags;
                std::string where;
                std::string line;
                int number = 0;

                while (std::getline(in, line))
                {
                    ++number;

                    if (not line.empty() and line.back() == '\r')
                        line.pop_back();

                    if (line.rfind("////", 0) == 0)
                    {
                        if (not where.empty())
                            examples.push_back(closeExample(where, flags, lines));

                        std::string head = trimmed(line.substr(4));
                        flags.clear();

                        if (const auto bar = head.find('|'); bar != std::string::npos)
                        {
                            std::istringstream words(head.substr(bar + 1));
                            std::string flag;

                            while (words >> flag)
                                flags.push_back(flag);

                            head = trimmed(head.substr(0, bar));
                        }

                        where = file.filename().string() + ":" + std::to_string(number) + " " + head;
                        lines.clear();
                        continue;
                    }

                    if (not where.empty())
                        lines.push_back(line);
                }

                if (not where.empty())
                    examples.push_back(closeExample(where, flags, lines));

                return examples;
            }

            std::vector<DocExample> everyExample()
            {
                std::vector<DocExample> all;
                const fs::path folder = fs::path(PG_SOURCE_DIR) / "docs" / "script_examples";

                if (not fs::is_directory(folder))
                    return all;

                std::vector<fs::path> files;

                for (const auto& entry : fs::directory_iterator(folder))
                {
                    if (entry.path().extension() == ".pg")
                        files.push_back(entry.path());
                }

                std::sort(files.begin(), files.end());

                for (const auto& file : files)
                {
                    for (auto& example : readExamples(file))
                        all.push_back(std::move(example));
                }

                return all;
            }

            // What a script prints and the script errors reported while it lives
            struct Capture
            {
                std::vector<std::string> prints;
                std::vector<std::string> errors;

                Capture()
                {
                    setScriptPrintSink([this](const std::string& text) {
                        std::istringstream lines(text);
                        std::string line;

                        while (std::getline(lines, line))
                            prints.push_back(line);

                        if (text.empty())
                            prints.push_back("");
                    });

                    setScriptErrorSink([this](const std::string& text) { errors.push_back(text); });
                }

                ~Capture()
                {
                    setScriptPrintSink({});
                    setScriptErrorSink({});
                }
            };

            // The current folder for one example: a file it writes stays in its own folder
            struct InFolder
            {
                fs::path before;

                explicit InFolder(const fs::path& folder) : before(fs::current_path()) { fs::current_path(folder); }
                ~InFolder() { fs::current_path(before); }
            };

            std::string joined(const std::vector<std::string>& lines)
            {
                std::string out;

                for (const auto& line : lines)
                    out += line + "\n";

                return out;
            }
        }

        TEST(script_examples_test, every_doc_example_runs)
        {
            const auto examples = everyExample();

            // The build folder's copy of the engine font, found before each example moves to a folder of its own
            const std::string font = (fs::current_path() / "fonts" / "Inter-Regular.ttf").string();

            int index = 0;

            for (const auto& example : examples)
            {
                SCOPED_TRACE(example.where);

#ifdef _WIN32
                // An example running POSIX commands (printf, sort, a /bin/sh line)
                if (example.flagged("unix"))
                    continue;
#endif

                if (example.flagged("needs-files"))
                    continue;

                // An example checks its output unless it says it only runs or stops with an error
                EXPECT_TRUE(example.hasOutput or example.flagged("run") or example.flagged("error")) << "no // Output: block, and no run or error flag";

                MockLogger logger;

                const fs::path folder = fs::temp_directory_path() / ("pg_doc_example_" + std::to_string(index++));
                fs::remove_all(folder);
                fs::create_directories(folder);
                std::ofstream(folder / "main.pg") << example.code;

                InFolder inFolder(folder);
                Capture capture;

                // As a Columba program has them: the engine's modules, the window's, the os module
                EntitySystem ecs;
                MasterRenderer renderer;
                Input input;
                WindowRequests window;
                window.setCurrentSize(960, 540);
                std::shared_ptr<Logger::LogSink> sink = std::make_shared<TerminalSink>();
                auto bootVm = std::make_unique<VM>();

                // As Columba's: the UI kinds and the text system, collisions and scenes
                ecs.createSystem<ThemeSystem>();
                ecs.createSystem<PositionComponentSystem>();
                ecs.createSystem<LayoutSystem>();
                ecs.createSystem<PrefabSystem>();
                ecs.succeed<PositionComponentSystem, LayoutSystem>();
                ecs.succeed<PositionComponentSystem, PrefabSystem>();
                ecs.createSystem<Simple2DObjectSystem>(&renderer);
                ecs.createSystem<RoundedRect2DObjectSystem>(&renderer);
                ecs.createSystem<Texture2DComponentSystem>(&renderer);
                auto ttf = ecs.createSystem<TTFTextSystem>(&renderer);
                ttf->registerFont(font, "default", 16);
                registerEnginePrefabFactories(ecs.createSystem<PrefabFactoryRegistry>());
                ecs.createSystem<SceneElementSystem>();
                ecs.enableCollision();
                ecs.getComponentRegistry()->setSystemSaveFile((folder / "systems.sz").string());
                ecs.setupVm(*bootVm);
                registerScriptModules(&ecs, bootVm.get(), &renderer, &input, sink, &window);
                ecs.addCustomVmModuleRegistrar([](VM& target) { target.addNativeModule("os", OsModule{}); });

                VM vm;
                ecs.setupVm(vm);

                const auto result = vm.interpretFromFile((folder / "main.pg").string());

                // A few frames: a system's hooks print too
                for (int frame = 0; frame < 3 and result == InterpretResult::OK; ++frame)
                {
                    ecs.sendEvent(TickEvent{16.0f});
                    ecs.executeOnce();
                    ecs.executeOnce();
                }

                if (example.flagged("error"))
                    EXPECT_TRUE(result != InterpretResult::OK or not capture.errors.empty()) << "it was to stop with an error";
                else
                {
                    EXPECT_EQ(result, InterpretResult::OK);
                    EXPECT_TRUE(capture.errors.empty()) << (capture.errors.empty() ? "" : capture.errors[0]);
                }

                if (example.hasOutput and not example.flagged("run"))
                    EXPECT_EQ(joined(capture.prints), joined(example.output));
            }
        }
    }
}
