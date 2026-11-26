#pragma once

#include <memory>

#include "logger.h"

namespace pg
{
    class EntitySystem;
    class MasterRenderer;
    class Input;
    struct VM;
    struct WindowRequests;

    /**
     * @brief Give every script VM the renderer, input, log, theme and window modules.
     *
     * They are registered as custom VM modules, so every VM set up after this call has them
     * (system hooks, script runners, a host's own VM). The boot VM, set up before they existed,
     * gets input and theme here; it already has renderer and log. Theme is shared only when the
     * ECS has a ThemeSystem, window only when there are window requests to send to.
     */
    void registerScriptModules(EntitySystem* ecs, VM* bootVm, MasterRenderer* renderer, Input* input, std::shared_ptr<Logger::LogSink> logSink, WindowRequests* window = nullptr);
}
