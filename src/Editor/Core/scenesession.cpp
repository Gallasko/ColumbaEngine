#include "stdafx.h"

#include "Core/scenesession.h"

#include "Scene/scenemanager.h"
#include "Components/generated/ViewportComponent.generated.h"

#include <utility>
#include <vector>

namespace pg
{
    namespace editor
    {
        void saveScene(EntitySystem& ecs, const EditorProject& project, SceneSession& session, const History& history)
        {
            auto scenes = ecs.getSystem<SceneElementSystem>();

            if (not scenes)
                return;

            // The editor draws scene entities through its camera's viewport; the file holds the game's, 0.
            // Set and put back around a save done here and now, without a change event: the view does not move
            std::vector<std::pair<ViewportComponent*, size_t>> editorViewports;

            for (const auto& element : scenes->view<SceneElement>())
            {
                auto entity = ecs.getEntity(element->entity.id);

                if (not entity or not entity->has<ViewportComponent>())
                    continue;

                auto viewport = entity->get<ViewportComponent>();

                if (viewport->viewport != 0)
                {
                    editorViewports.emplace_back(viewport.operator->(), viewport->viewport);
                    viewport->viewport = 0;
                }
            }

            scenes->onEvent(SaveScene{project.path("scenes/" + session.name + ".sz")});

            for (auto& [viewport, value] : editorViewports)
                viewport->viewport = value;

            session.savedRevision = history.revision();
        }

        void loadScene(EntitySystem& ecs, const EditorProject& project, SceneSession& session, const std::string& name)
        {
            session.name = name;

            ecs.sendEvent(LoadScene{project.path("scenes/" + name + ".sz")});
        }
    }
}
