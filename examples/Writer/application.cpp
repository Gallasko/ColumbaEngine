#include "application.h"

#include "window.h"
#include "UI/ttftext.h"
#include "UI/texteditor/texteditor.h"

#include "ui/script.h"
#include "ui/writerview.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <system_error>

using namespace pg;
namespace fs = std::filesystem;

namespace
{
    // The repository: the first folder holding tools/writer/article.pg, from the current folder
    // up, else from the program's folder up (release/Writer run from anywhere)
    std::string findEngine()
    {
        std::error_code error;
        std::vector<fs::path> starts = {fs::current_path(error)};
        const fs::path self = fs::read_symlink("/proc/self/exe", error);
        if (not error)
            starts.push_back(self.parent_path());
        for (fs::path dir : starts)
        {
            while (not dir.empty())
            {
                if (fs::exists(dir / "tools" / "writer" / "article.pg", error))
                    return dir.string();
                if (dir == dir.root_path())
                    break;
                dir = dir.parent_path();
            }
        }
        return fs::current_path(error).string();
    }

    writer::WriterPaths findPaths()
    {
        writer::WriterPaths paths;
        paths.engine = findEngine();
        const char* site = std::getenv("ARTICLE_SITE");
        paths.site = site and *site ? site : "/home/corse/Documents/AstroTest";
        paths.writer = paths.site + "/writer";
        return paths;
    }

    EngineConfig makeConfig()
    {
        EngineConfig config;
        config.width = 1280;
        config.height = 800;
        config.resizable = true;
        return config;
    }
}

GameApp::GameApp(const std::string &appName) : engine(appName, makeConfig())
{
    engine.setSetupFunction([this](EntitySystem& ecs, Window& window)
    {
        auto ttfSys = ecs.createSystem<TTFTextSystem>(window.masterRenderer);
        ttfSys->registerFont("res/font/Inter/static/Inter_24pt-Regular.ttf", "editor");
        ttfSys->registerFont("res/font/Inter/static/Inter_24pt-Regular.ttf", "ui");
        ttfSys->registerFont("res/font/Inter/static/Inter_24pt-SemiBold.ttf", "ui-bold");

        ecs.createSystem<TextEditorSystem>();
        ecs.createSystem<writer::WriterSystem>(findPaths(), static_cast<float>(engine.getConfig().width), static_cast<float>(engine.getConfig().height));

        // WRITER_SCRIPT: timed clicks and keys, to check the window by screenshots
        if (const char* script = std::getenv("WRITER_SCRIPT"))
            ecs.createSystem<writer::ScriptSystem>(std::string(script));
    });
}

GameApp::~GameApp()
{
}

int GameApp::exec()
{
    return engine.exec();
}
