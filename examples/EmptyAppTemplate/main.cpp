#include <iostream>

#include <stdio.h>
#include <stdint.h>
#include <assert.h>

#include "application.h"

#include "logger.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include <SDL2/SDL.h>

//[TODO] Variant using operator* dereferencing to recast to the original type
int main(int argc, char *argv[])
{
    // Decouple C++ and C stream for faster runtime
    std::ios_base::sync_with_stdio(false);
    // auto fileSink = pg::Logger::registerSink<pg::FileSink>();
#ifdef __EMSCRIPTEN__
    printf("Starting program...\n");
#endif
    GameApp app("Simple app");

    return app.exec();
}


