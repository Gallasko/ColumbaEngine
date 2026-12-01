#include "stdafx.h"

#include "Core/scenesession.h"

#include "Scene/scenemanager.h"

namespace pg
{
    namespace editor
    {
        void saveScene(EntitySystem& ecs, const EditorProject& project, SceneSession& session, const History& history)
        {
            ecs.sendEvent(SaveScene{project.path("scenes/" + session.name + ".sz")});

            session.savedRevision = history.revision();
        }

        void loadScene(EntitySystem& ecs, const EditorProject& project, SceneSession& session, const std::string& name)
        {
            session.name = name;

            ecs.sendEvent(LoadScene{project.path("scenes/" + name + ".sz")});
        }
    }
}
