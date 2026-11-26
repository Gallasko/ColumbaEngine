/**
 * @file entitysystem_minimal.cpp
 * @brief Minimal build implementation of EntitySystem
 *
 * This file contains stub implementations for minimal builds (bootstrap compiler).
 * This avoids recompiling entitysystem.cpp with different flags.
 */

#include "stdafx.h"
#include "entitysystem.h"

namespace pg
{
    void EntitySystem::setupVmFullModules(VM&)
    {
        // No additional modules in minimal build
    }

    void EntitySystem::enableCollision()
    {
        LOG_ERROR("ECS", "enableCollision is not available in minimal builds");
    }

    bool EntitySystem::registerScriptCollision(const std::string&, const std::string&, const std::string&, std::string& error)
    {
        error = "collisions are not available in this build";
        return false;
    }
}
