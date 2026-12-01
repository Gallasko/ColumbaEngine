#pragma once

#include <cstdint>
#include <string>

#include "Core/editorproject.h"
#include "Core/history.h"

namespace pg
{
    namespace editor
    {
        /** @brief The scene open in the editor */
        struct SceneSession
        {
            /** @brief "main": scenes/main.sz of the project */
            std::string name;

            /** @brief The history's revision when the scene was last saved or loaded */
            uint64_t savedRevision = 0;

            bool dirty(const History& history) const { return history.revision() != savedRevision; }
        };

        /** @brief Writes the scene entities to scenes/<name>.sz of the project; the session is clean after */
        void saveScene(EntitySystem& ecs, const EditorProject& project, SceneSession& session, const History& history);

        /** @brief Replaces the scene entities with scenes/<name>.sz of the project (over the next passes) */
        void loadScene(EntitySystem& ecs, const EditorProject& project, SceneSession& session, const std::string& name);
    }
}
