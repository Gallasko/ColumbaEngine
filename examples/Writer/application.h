#ifndef WRITER_APPLICATION_H
#define WRITER_APPLICATION_H

#include "engine.h"

// The Writer: a window over the `article` tool (tools/writer/), to take an idea to a published article
class GameApp
{
public:
    GameApp(const std::string& appName);
    ~GameApp();

    int exec();

private:
    pg::Engine engine;
};

#endif
