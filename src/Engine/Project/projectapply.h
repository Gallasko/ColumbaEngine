#pragma once

#include <string>
#include <vector>

#include "Project/projectfile.h"

namespace pg
{
    class EntitySystem;
    class MasterRenderer;
    struct WindowRequests;

    /**
     * @brief What a host does with a project before its program runs
     *
     * The window's title (the name when the title is empty) and clear colour, the assets (textures and
     * atlases queued on the renderer, fonts on the TTFTextSystem), and one script system, "Project components",
     * owning every data component with its fields as defaults. The window's size is the host's: it goes into
     * EngineConfig before the window opens.
     *
     * Paths are relative to the current directory, the project folder. False when an asset is missing,
     * with one error per asset; the components and the window are set up either way.
     */
    bool applyProjectSetup(EntitySystem& ecs, MasterRenderer& renderer, WindowRequests& window, const ProjectFile& project, std::vector<std::string>& errors);

    /** @brief After the program's scripts ran: loads the project's first scene, if it names one */
    void applyProjectStart(EntitySystem& ecs, const ProjectFile& project);
}
