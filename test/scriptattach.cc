#include "stdafx.h"

#include <memory>
#include <string>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Renderer/renderer.h"
#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "2D/texture.h"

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
                    ecs.createSystem<Texture2DComponentSystem>(&renderer);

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

        namespace
        {
            // The colours a Simple2DObject gets from `"colors", <colorsSource>`
            constant::Vector4D colorsFrom(const std::string& colorsSource)
            {
                AttachFixture fixture;

                auto result = fixture.vm->interpretFromText(
                    "import \"ecs\"\n"
                    "var e = createEntity()\n"
                    "var ok = e.attachComp(\"Simple2DObject\", \"shape\", \"Square\", \"colors\", " + colorsSource + ")\n"
                    "var id = e.__entityId\n");

                EXPECT_EQ(result, InterpretResult::OK);
                EXPECT_TRUE(AS_BOOL(fixture.vm->findGlobal("ok")));

                auto entity = fixture.entityOf("id");

                if (not entity or not entity->has<Simple2DObject>())
                {
                    ADD_FAILURE() << "no Simple2DObject attached";
                    return {};
                }

                return entity->get<Simple2DObject>()->getColors();
            }

            void expectColors(const constant::Vector4D& colors, float r, float g, float b, float a)
            {
                EXPECT_FLOAT_EQ(colors.x, r);
                EXPECT_FLOAT_EQ(colors.y, g);
                EXPECT_FLOAT_EQ(colors.z, b);
                EXPECT_FLOAT_EQ(colors.w, a);
            }
        }

        TEST(script_attach_test, simple2dobject_takes_rgba_colors)
        {
            MockLogger logger;

            expectColors(colorsFrom("[10, 20, 30, 40]"), 10.0f, 20.0f, 30.0f, 40.0f);
        }

        TEST(script_attach_test, three_colors_get_full_alpha)
        {
            MockLogger logger;

            expectColors(colorsFrom("[10.5, 20, 30]"), 10.5f, 20.0f, 30.0f, 255.0f);
        }

        TEST(script_attach_test, a_table_color_is_read_like_the_proxy)
        {
            MockLogger logger;

            expectColors(colorsFrom("{x: 1, y: 2, z: 3, w: 4}"), 1.0f, 2.0f, 3.0f, 4.0f);
        }

        TEST(script_attach_test, a_bad_color_keeps_the_default)
        {
            MockLogger logger;

            expectColors(colorsFrom("\"red\""), 255.0f, 255.0f, 255.0f, 255.0f);
        }

        TEST(script_attach_test, texture2d_takes_its_texture_name)
        {
            MockLogger logger;

            AttachFixture fixture;

            // Position first, then the texture: the texture is drawn where it belongs from its first frame
            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Position\", \"x\", 40, \"y\", 50, \"width\", 32, \"height\", 32)\n"
                "e.attachComp(\"Viewport\")\n"
                "e.attachComp(\"Texture2D\", \"textureName\", \"pointer\")\n"
                "var id = e.__entityId\n");

            ASSERT_EQ(result, InterpretResult::OK);

            auto entity = fixture.entityOf("id");
            ASSERT_NE(entity, nullptr);
            ASSERT_TRUE(entity->has<Texture2DComponent>());

            EXPECT_EQ(entity->get<Texture2DComponent>()->getTextureName(), "pointer");
        }

        namespace
        {
            // Sees a Simple2DObject the moment its entity joins the group, as a render system builds its draw call then
            struct GroupEntrySpy : public System<InitSys>
            {
                std::string getSystemName() const override { return "Group Entry Spy"; }

                void init() override
                {
                    auto group = registerGroup<PositionComponent, Simple2DObject>();

                    group->addOnGroup([this](EntityRef entity) {
                        colorsAtEntry = entity->get<Simple2DObject>()->getColors();
                        ++entries;
                    });
                }

                constant::Vector4D colorsAtEntry;
                int entries = 0;
            };
        }

        TEST(script_attach_test, a_component_joins_its_group_with_the_script_values)
        {
            MockLogger logger;

            AttachFixture fixture;
            auto spy = fixture.ecs.createSystem<GroupEntrySpy>();

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Position\", \"x\", 40, \"y\", 50)\n"
                "e.attachComp(\"Simple2DObject\", \"shape\", \"Square\", \"colors\", [10, 20, 30, 40])\n");

            ASSERT_EQ(result, InterpretResult::OK);
            ASSERT_EQ(spy->entries, 1);

            // Not the white default the draw call would be built from for a frame
            expectColors(spy->colorsAtEntry, 10.0f, 20.0f, 30.0f, 40.0f);
        }

        TEST(script_attach_test, an_unowned_component_is_an_error)
        {
            MockLogger logger;

            AttachFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Nobody\", \"x\", 1)\n");

            EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(logger.getLastMessage().message.find("no system owns the component 'Nobody'"), std::string::npos) << logger.getLastMessage().message;
        }

        TEST(script_attach_test, an_unowned_component_is_an_error_from_the_module_too)
        {
            MockLogger logger;

            AttachFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "var e = createEntity()\n"
                "attachComp(e, \"Nobody\", \"x\", 1)\n");

            EXPECT_EQ(result, InterpretResult::RUNTIME_ERROR);
        }

        TEST(script_attach_test, an_owned_component_still_attaches)
        {
            MockLogger logger;

            AttachFixture fixture;

            auto result = fixture.vm->interpretFromText(
                "import \"ecs\"\n"
                "createSystem(\"Owner\").ownComponent(\"Somebody\").build()\n"
                "var e = createEntity()\n"
                "e.attachComp(\"Somebody\", \"x\", 1)\n"
                "var id = e.__entityId\n");

            ASSERT_EQ(result, InterpretResult::OK) << logger.getLastMessage().message;

            auto somebody = fixture.ecs.getComponent("Somebody", fixture.entityOf("id")->id);
            ASSERT_NE(somebody, nullptr);
            EXPECT_EQ(somebody->get<int>("x"), 1);
        }
    }
}
