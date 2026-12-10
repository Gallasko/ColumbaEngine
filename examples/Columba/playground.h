#pragma once

#include <ostream>
#include <string>

#include "ECS/entitysystem.h"

namespace pg
{
    /**
     * @brief The O0 bytecode of every function of `script`, as PgCompilerBootstrap --dump-bytecode prints it.
     *
     * Only compiles: nothing of the script runs. `compiled` is false on a compile error.
     */
    std::string bytecodeListing(EntitySystem& ecs, const std::string& script, bool& compiled);

    /** @brief One `@pg:<tag> <line>` line per line of `text`, for the playground page to read */
    void writePlaygroundLine(std::ostream& out, const std::string& tag, const std::string& text);

    /** @brief `@pg:stopped` on `out`, once for the flag whatever number of times it is called */
    void writePlaygroundStopped(std::ostream& out, bool& stopped);
}
