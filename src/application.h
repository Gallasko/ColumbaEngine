#ifndef APPLICATION_H
#define APPLICATION_H

#include "engine.h"

class EditorApp
{
public:
    EditorApp(const std::string& appName, const std::string& projectFolder = "");
    ~EditorApp();

    int exec();

private:
    pg::Engine engine;
};

#endif