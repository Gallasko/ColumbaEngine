#include "stdafx.h"

#include <memory>
#include <string>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            // An ECS with the systems the registered attach handlers need, and a VM set up on it
            struct AttachFixture
            {
                EntitySystem ecs;
                MasterRenderer renderer;
                std::unique_ptr<VM> vm = std::make_unique<VM>();

                AttachFixture()
                {
                    ecs.createSystem<PositionComponentSystem>();
                    ecs.createSystem<Simple2DObjectSystem>(&renderer);

                    ecs.setupVm(*vm);
                }

                Entity* entityOf(const std::string& global)
                {
                    return ecs.getEntity(static_cast<_unique_id>(AS_INT(vm->findGlobal(global))));
                }
            };
        }

        TEST(script_attach_test, module_attach_comp_builds_registered_components)
        {
            MockLogger logger;

            AttachFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "createSystem(\"HealthSys\").ownComponent(\"Health\").build()\n"
                "var e = createEntity()\n"
                "attachComp(e, \"Position\", \"x\", 12, \"y\", 34)\n"
                "attachComp(e, \"Health\", \"hp\", 10)\n"
                "var id = e.__entityId\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto entity = fixture.entityOf("id");
            ASSERT_NE(entity, nullptr);

            ASSERT_TRUE(entity->has<PositionComponent>());
            auto pos = entity->get<PositionComponent>();
            EXPECT_FLOAT_EQ(pos->x, 12.0f);
            EXPECT_FLOAT_EQ(pos->y, 34.0f);

            // A name with no registered handler is still a StandardComponent
            EXPECT_TRUE(entity->has("Health"));
        }
    }
}
