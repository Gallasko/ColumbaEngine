#include "application.h"

#include "logger.h"
#include "window.h"
#include "ECS/entitysystem.h"

using namespace pg;

namespace {
    static const char *const DOM = "App";
}

GameApp::GameApp(const std::string &appName) : engine(appName) {
    LOG_THIS_MEMBER(DOM);

    // The window and the save file the template always had. On Android the window is the whole
    // screen whatever is asked here, and the engine's files are read from the APK
    auto config = engine.getConfig();
    config.width = 820;
    config.height = 640;
    config.saveSystemFile = "savedata.sz";
    engine.setConfig(config);

    // A game makes its systems and loads its first scene here, before the ECS starts.
    // The engine's own (rendering, input, UI, scenes) are already there
    engine.setSetupFunction([](EntitySystem &, Window &) {
        LOG_INFO(DOM, "Empty app set up");
    });
}

GameApp::~GameApp() {
    LOG_THIS_MEMBER(DOM);
}

// The engine runs the loop: the window, the ECS on its threads, saving on close, and on Android
// the files from the APK, the orientation and the app going to the background
int GameApp::exec() {
    return engine.exec();
}
