#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "Scene/scenemanager.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "2D/texture.h"

namespace pg
{
    namespace editor
    {
        namespace test
        {
            // An ECS with what scene entities need, stepped by hand, and a VM on it
            struct EditorFixture
            {
                EntitySystem ecs;
                MasterRenderer renderer;
                SceneElementSystem* scenes = nullptr;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                EditorFixture()
                {
                    ecs.createSystem<PositionComponentSystem>();
                    ecs.createSystem<Simple2DObjectSystem>(&renderer);
                    ecs.createSystem<Texture2DComponentSystem>(&renderer);
                    scenes = ecs.createSystem<SceneElementSystem>();

                    ecs.setupVm(*vm);
                }

                // A scene square at (x, 0), 20 by 20, coloured (10, 20, 30)
                _unique_id makeSprite(int x)
                {
                    auto result = vm->interpretFromText(
                        "import \"ecs\"\n"
                        "var e = createEntity()\n"
                        "e.attachComp(\"Position\", \"x\", " + std::to_string(x) + ", \"width\", 20, \"height\", 20)\n"
                        "e.attachComp(\"Viewport\")\n"
                        "e.attachComp(\"Simple2DObject\", \"shape\", \"Square\", \"colors\", [10, 20, 30, 255])\n"
                        "var id = e.__entityId\n");

                    EXPECT_EQ(result, InterpretResult::OK);

                    auto id = static_cast<_unique_id>(AS_INT(vm->findGlobal("id")));
                    run();
                    ecs.attach<SceneElement>(ecs.getEntity(id));
                    run();

                    return id;
                }

                void run(int passes = 2)
                {
                    for (int i = 0; i < passes; ++i)
                        ecs.executeOnce();
                }

                float x(_unique_id id)
                {
                    auto entity = ecs.getEntity(id);

                    if (not entity or not entity->has<PositionComponent>())
                    {
                        ADD_FAILURE() << "no entity " << id << " with a position";
                        return -1.0f;
                    }

                    return entity->get<PositionComponent>()->x;
                }

                // The ids of the scene entities, ascending
                std::vector<_unique_id> sceneIds()
                {
                    std::vector<_unique_id> ids;

                    for (const auto& element : scenes->view<SceneElement>())
                        ids.push_back(element->entity.id);

                    std::sort(ids.begin(), ids.end());

                    return ids;
                }
            };
        }
    }
}
