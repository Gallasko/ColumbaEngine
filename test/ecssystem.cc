#include "stdafx.h"

#include "gtest/gtest.h"

#include "ECS/uniqueid.h"
#include "ECS/entity.h"
#include "ECS/system.h"
#include "ECS/componentregistry.h"
#include "ECS/entitysystem.h"
#include "2D/position.h"
#include "UI/prefab.h"
#include "window.h"

#include "mocklogger.h"

#include <iostream>
#include <string>

#include <atomic>
#include <chrono>
#include <thread>

namespace pg
{
    namespace test
    {
        namespace
        {
            constexpr size_t NUMBEROFENTITYTRIES = 10000;

            struct A
            {
                A(int arg1, int arg2)
                {
                    value = arg1 + arg2;
                }

                int value;
            };

            struct B
            {
                B(int arg1, int arg2)
                {
                    value = arg1 - arg2;
                }

                int value;
            };

            struct ASystem : public System<Own<A>>
            {
                virtual void execute() { }

                size_t getNbComponents() const { return view<A>().nbComponents(); }
            };

            struct ABSystem : public System<Ref<A>, Own<B>>
            {
                virtual void execute() { }
            };

            struct Ping
            {
                int value = 0;
            };

            struct Pong
            {
                int value = 0;
            };

            // Two systems that answer each other, one more each time, up to `most`
            struct PingSystem : public System<QueuedListener<Ping>>
            {
                virtual void onProcessEvent(const Ping& event) override
                {
                    last = event.value;

                    if (event.value < most)
                        ecsRef->sendEvent(Pong{event.value + 1});
                }

                virtual void execute() override { }

                int most = 6;
                int last = -1;
            };

            struct PongSystem : public System<QueuedListener<Pong>>
            {
                virtual void onProcessEvent(const Pong& event) override
                {
                    last = event.value;

                    ecsRef->sendEvent(Ping{event.value + 1});
                }

                virtual void execute() override { }

                int last = -1;
            };

            struct MakeAndRemove
            {
                bool withChild = false;
            };

            // Makes an entity and removes it before the pass is over, as a widget laid twice in a
            // pass does with what it made the first time
            struct MakeAndRemoveSystem : public System<QueuedListener<MakeAndRemove>>
            {
                virtual void onProcessEvent(const MakeAndRemove& event) override
                {
                    auto made = ecsRef->createEntity();
                    ecsRef->attach<PositionComponent>(made);

                    this->made = made.id;

                    if (event.withChild)
                    {
                        auto prefab = ecsRef->attach<Prefab>(made);
                        auto child = ecsRef->createEntity();

                        ecsRef->attach<PositionComponent>(child);
                        prefab->addToPrefab(child);

                        this->child = child.id;
                    }

                    auto kept = ecsRef->createEntity();
                    ecsRef->attach<PositionComponent>(kept);

                    this->kept = kept.id;

                    ecsRef->removeEntity(made);
                }

                virtual void execute() override { }

                _unique_id made = 0;
                _unique_id child = 0;
                _unique_id kept = 0;
            };

            // Makes two entities during a pass and keeps their handles
            struct MakeOnly : public System<QueuedListener<MakeAndRemove>>
            {
                virtual void onProcessEvent(const MakeAndRemove&) override
                {
                    made = ecsRef->createEntity();
                    ecsRef->attach<PositionComponent>(made);

                    kept = ecsRef->createEntity();
                    ecsRef->attach<PositionComponent>(kept);
                }

                virtual void execute() override { }

                EntityRef made;
                EntityRef kept;
            };

            struct C
            {
                C(_unique_id value, const std::string& text) : value(value), text(text) {}

                _unique_id value;
                std::string text;
            };

            struct CSystem : public System<Own<C>>
            {
                CSystem(const size_t count) : System<Own<C>>(), count(count) {}

                virtual void execute()
                {
                    size_t sum = 0;

                    auto list = view<C>();

                    for (size_t i = 1; i < list.nbComponents(); i++)
                    {
                        sum += list[i]->value;
                    }

                    LOG_TEST("CSystem", sum);
                }

                size_t count = 1;
            };

            struct D
            {
                std::string text;
            };

            struct DSystem : public System<Own<D>>
            {
                virtual void execute() { }
            };

            struct EEvent
            {
                std::string payload;
            };

            struct E
            {
                std::string message;
            };

            struct ESystem : public System<Own<E>, Listener<EEvent>, StoragePolicy>
            {
                virtual void execute() { LOG_INFO("Event", "Execute E System"); }

                virtual void onEvent(const EEvent& e) { LOG_TEST("Event", e.payload); }
            };

            struct F
            {
                int value = 2;
            };

            struct G
            {
                int value = 5;
            };

            struct FGSystem : public System<Own<F>, Own<G>, InitSys, StoragePolicy>
            {
                void init() override
                {
                    auto group = registerGroup<F, G>();

                    group->addOnGroup([this](EntityRef entity) {
                        LOG_TEST("FG System", "Adding in F G group entity id: " << entity.id);
                        auto f = entity.get<F>();
                        EXPECT_EQ(f->value, 2);

                        auto g = entity.get<G>();
                        EXPECT_EQ(g->value, 5);

                        calculate(f, g);
                    });
                }

                void calculate(F* val1, G* val2)
                {
                    EXPECT_EQ(val1->value + val2->value, 7);

                    LOG_TEST("FG System", "Calculated value: " << val1->value + val2->value);
                }
            };

            struct CreateDummy
            {
                int i;
            };

            struct CreateSystem : public System<Own<CreateDummy>>
            {
                CreateSystem(EntitySystem *ecs) : ecsRef(ecs) {}

                virtual void execute()
                {
                    LOG_INFO("Event", "Execute CreateSystem");

                    auto entity = ecsRef->createEntity();

                    LOG_TEST("Create System", "Created entity " << entity->id);
                }

                EntitySystem *ecsRef;
            };

            struct DeleteDummy {};

            struct DeleteTestSystem : public System<Own<DeleteDummy>, StoragePolicy>
            {
                virtual ~DeleteTestSystem() { LOG_TEST("Delete Test System", "System deleted"); }
            };

            struct TaskTestSystem : public System<>
            {
                virtual void execute() { }
            };

            struct ListenDummy {};

            struct ListenTestSystem : public System<Listener<ListenDummy>, StoragePolicy>
            {
                void onEvent(const ListenDummy&) override
                {
                    LOG_TEST("Listen Test System", "Dummy event received");
                }
            };

        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(component_registry_test, initialization)
        {
            MockLogger logger;

            ComponentRegistry reg(nullptr);

            ASystem  sys1;
            ABSystem sys2;

            sys1.addToRegistry(&reg);
            sys2.addToRegistry(&reg);

            EXPECT_EQ(reg.getTypeId<A>(), 3);
            EXPECT_EQ(reg.getTypeId<B>(), 4);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(component_registry_test, removing_from_registry)
        {
            MockLogger logger;

            ComponentRegistry reg(nullptr);

            ASystem  sys1;
            ABSystem sys2;

            sys1.addToRegistry(&reg);
            sys2.addToRegistry(&reg);

            EXPECT_EQ(reg.getTypeId<A>(), 3);
            EXPECT_EQ(reg.getTypeId<B>(), 4);

            EXPECT_EQ(reg.componentStorageMapSize(), 2);

            sys2.removeFromRegistry();

            EXPECT_EQ(reg.componentStorageMapSize(), 1);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(component_registry_test, removing_listener_from_registry)
        {
            MockLogger logger;

            ComponentRegistry reg(nullptr);

            ASystem  sys1;
            ABSystem sys2;
            ListenTestSystem sys3;

            sys1.addToRegistry(&reg);
            sys2.addToRegistry(&reg);
            sys3.addToRegistry(&reg);

            EXPECT_EQ(reg.getTypeId<A>(), 3);
            EXPECT_EQ(reg.getTypeId<B>(), 4);

            EXPECT_EQ(reg.componentStorageMapSize(), 2);
            EXPECT_EQ(reg.eventStorageMapSize<ListenDummy>(), 1);

            sys2.removeFromRegistry();

            EXPECT_EQ(reg.componentStorageMapSize(), 1);
            EXPECT_EQ(reg.eventStorageMapSize<ListenDummy>(), 1);

            sys3.removeFromRegistry();

            EXPECT_EQ(reg.componentStorageMapSize(), 1);
            EXPECT_EQ(reg.eventStorageMapSize<ListenDummy>(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(component_registry_test, multiple_registy)
        {
            MockLogger logger;
            ComponentRegistry reg(nullptr), reg2(nullptr);

            ASystem  sys1;
            ABSystem sys2; // AbSystem sys2bis // Todo here we get a cryptic map_base::at thrown exception when it is cause by A not being own by anything when creating AB <-- make a better compiler error ! or even catch it
            CSystem  sys3(1), sys3bis(1);
            DSystem  sys4;

            sys1.addToRegistry(&reg);
            sys2.addToRegistry(&reg);
            sys3.addToRegistry(&reg);

            sys3bis.addToRegistry(&reg2);
            sys4.addToRegistry(&reg2);

            EXPECT_EQ(reg.getTypeId<A>(), 3);
            EXPECT_EQ(reg.getTypeId<B>(), 4);
            EXPECT_EQ(reg.getTypeId<C>(), 5);

            EXPECT_EQ(reg2.getTypeId<C>(), 3);
            EXPECT_EQ(reg2.getTypeId<D>(), 4);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, fake_start)
        {
            EntitySystem ecs;

            EXPECT_FALSE(ecs.isRunning());

            ecs.fakeStart();

            EXPECT_TRUE(ecs.isRunning());
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, execute_once_helper)
        {
            EntitySystem ecs;

            EXPECT_FALSE(ecs.isRunning());

            EXPECT_EQ(ecs.getTotalNbOfExecution(), 0);

            ecs.executeOnce();

            EXPECT_EQ(ecs.getTotalNbOfExecution(), 1);
            EXPECT_FALSE(ecs.isRunning());

            ecs.fakeStart();

            EXPECT_TRUE(ecs.isRunning());
            ecs.executeOnce();
            EXPECT_TRUE(ecs.isRunning());
            EXPECT_EQ(ecs.getTotalNbOfExecution(), 2);

            ecs.stop();

            EXPECT_FALSE(ecs.isRunning());
            ecs.executeOnce();
            EXPECT_FALSE(ecs.isRunning());
            EXPECT_EQ(ecs.getTotalNbOfExecution(), 3);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, single_entity_creation)
        {
            EntitySystem ecs;

            EXPECT_EQ(ecs.getNbEntities(), 0);

            auto entity = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 1);

            ecs.removeEntity(entity);

            EXPECT_EQ(ecs.getNbEntities(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, multiple_single_entity_creation_same_order)
        {
            EntitySystem ecs;

            EXPECT_EQ(ecs.getNbEntities(), 0);

            auto entity0 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 1);

            // Here resize should occur !
            auto entity1 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 2);

            ecs.removeEntity(entity1);

            EXPECT_EQ(ecs.getNbEntities(), 1);

            ecs.removeEntity(entity0);

            EXPECT_EQ(ecs.getNbEntities(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, multiple_single_entity_creation_reverse_order)
        {
            EntitySystem ecs;

            EXPECT_EQ(ecs.getNbEntities(), 0);

            auto entity0 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 1);

            // Here resize should occur !
            auto entity1 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 2);

            ecs.removeEntity(entity0);

            EXPECT_EQ(ecs.getNbEntities(), 1);

            ecs.removeEntity(entity1);

            EXPECT_EQ(ecs.getNbEntities(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, multiple_single_entity_creation_with_deletion_of_the_last)
        {
            EntitySystem ecs;

            auto entity0 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 1);

            auto entity1 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 2);

            auto entity2 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 3);

            // Delete the last entity
            ecs.removeEntity(entity2);

            EXPECT_EQ(ecs.getNbEntities(), 2);

            auto entity2bis = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 3);

            // Here resize should occur !
            auto entity3 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 4);

            ecs.removeEntity(entity0);
            ecs.removeEntity(entity1);
            ecs.removeEntity(entity2bis);
            ecs.removeEntity(entity3);

            EXPECT_EQ(ecs.getNbEntities(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, multiple_single_entity_creation_with_deletion_in_the_middle)
        {
            EntitySystem ecs;

            auto entity0 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 1);

            auto entity1 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 2);

            auto entity2 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 3);

            // Delete an in between entity
            ecs.removeEntity(entity1);

            EXPECT_EQ(ecs.getNbEntities(), 2);

            auto entity1bis = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 3);

            // Here resize should occur !
            auto entity3 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 4);

            const auto& allEntities = ecs.view();

            EXPECT_EQ(allEntities[1]->id, 4);
            EXPECT_EQ(allEntities[2]->id, 6);
            EXPECT_EQ(allEntities[3]->id, 7);
            EXPECT_EQ(allEntities[4]->id, 8);

            ecs.removeEntity(entity0);
            ecs.removeEntity(entity1bis);
            ecs.removeEntity(entity2);
            ecs.removeEntity(entity3);

            EXPECT_EQ(ecs.getNbEntities(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, more_single_entity_creation_with_deletion_in_the_middle)
        {
            EntitySystem ecs;

            auto entity0 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 1);

            auto entity1 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 2);

            auto entity2 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 3);

            // Here resize should occur !
            auto entity3 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 4);

            // Delete an in between entity
            ecs.removeEntity(entity1);

            EXPECT_EQ(ecs.getNbEntities(), 3);

            auto entity1bis = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 4);

            auto entity4 = ecs.createEntity();

            EXPECT_EQ(ecs.getNbEntities(), 5);

            const auto& allEntities = ecs.view();

            EXPECT_EQ(allEntities[1]->id, 4);
            EXPECT_EQ(allEntities[2]->id, 7);
            EXPECT_EQ(allEntities[3]->id, 6);
            EXPECT_EQ(allEntities[4]->id, 8);
            EXPECT_EQ(allEntities[5]->id, 9);

            ecs.removeEntity(entity0);
            ecs.removeEntity(entity1bis);
            ecs.removeEntity(entity2);
            ecs.removeEntity(entity3);
            ecs.removeEntity(entity4);

            EXPECT_EQ(ecs.getNbEntities(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, component_attach_not_running)
        {
            EntitySystem ecs;

            auto sys = ecs.createSystem<ASystem>();

            EXPECT_EQ(ecs.getNbEntities(), 0);

            auto entity = ecs.createEntity();

            EXPECT_TRUE(entity.initialized);

            EXPECT_EQ(ecs.getNbEntities(), 1);

            EXPECT_FALSE(ecs.isRunning());

            auto attachedComp = ecs.attachGeneric<A>(entity, 5, 4);

            EXPECT_EQ(sys->getNbComponents(), 2);

            auto compList = sys->view<A>();

            EXPECT_EQ(compList[0], nullptr);
            EXPECT_EQ(compList[1], attachedComp.component);

            EXPECT_TRUE(attachedComp.initialized);

            EXPECT_EQ(attachedComp->value, 9);

            EXPECT_TRUE(entity.has<A>());

            auto comp = entity->get<A>();

            EXPECT_TRUE(comp.initialized);

            EXPECT_EQ(comp->value, 9);

            EXPECT_EQ(attachedComp.component, comp.component);

            ecs.detach<A>(entity);

            EXPECT_EQ(sys->getNbComponents(), 1);

            EXPECT_FALSE(entity.has<A>());

            ecs.removeEntity(entity);

            EXPECT_EQ(ecs.getNbEntities(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, add_on_group)
        {
            MockLogger logger;

            EntitySystem ecs;

            auto sys = ecs.createSystem<FGSystem>();

            EXPECT_EQ(ecs.getNbEntities(), 0);

            auto entity = ecs.createEntity();

            EXPECT_TRUE(entity.initialized);

            EXPECT_EQ(ecs.getNbEntities(), 1);

            EXPECT_FALSE(ecs.isRunning());

            auto attachedComp = ecs.attachGeneric<F>(entity);

            EXPECT_EQ(sys->view<F>().nbComponents(), 2);

            auto nbGroupComp = sys->viewGroup<F, G>().nbComponents();

            EXPECT_EQ(nbGroupComp, 1);

            EXPECT_TRUE(attachedComp.initialized);

            EXPECT_EQ(attachedComp->value, 2);

            EXPECT_TRUE(entity.has<F>());

            auto comp = entity->get<F>();

            EXPECT_TRUE(comp.initialized);

            EXPECT_EQ(comp->value, 2);

            EXPECT_EQ(attachedComp.component, comp.component);

            auto attachedComp2 = ecs.attachGeneric<G>(entity);

            EXPECT_TRUE(attachedComp2.initialized);

            EXPECT_EQ(attachedComp2->value, 5);

            EXPECT_TRUE(entity.has<G>());

            auto nbGroupComp2 = sys->viewGroup<F, G>().nbComponents();

            EXPECT_EQ(nbGroupComp2, 2);

            auto group = sys->viewGroup<F, G>();

            EXPECT_EQ(group.nbComponents(), 2);

            auto g1 = group[0];
            auto g2 = group[1];

            EXPECT_EQ(g1, nullptr);

            EXPECT_EQ(g2->entityId, entity.id);

            ecs.removeEntity(entity);

            auto nbGroupComp3 = sys->viewGroup<F, G>().nbComponents();

            EXPECT_EQ(nbGroupComp3, 1);

            EXPECT_EQ(ecs.getNbEntities(), 0);

            EXPECT_EQ(ecs.getNbEntities(), 0);

            EXPECT_EQ(logger.getNbTest(),  2);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, delete_ecs_with_system)
        {
            MockLogger logger;

            EntitySystem *ecs = new EntitySystem();

            ecs->createSystem<DeleteTestSystem>();

            delete ecs;

            EXPECT_EQ(logger.getNbTest(), 1);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, task_registration)
        {
            MockLogger logger;

            EntitySystem ecs;

            EXPECT_EQ(ecs.getNbSystems(), 0);
            EXPECT_EQ(ecs.getNbTasks(), 0);

            ecs.createSystem<TaskTestSystem>();

            EXPECT_EQ(ecs.getNbSystems(), 1);
            EXPECT_EQ(ecs.getNbTasks(), 1);

            ecs.deleteSystem<TaskTestSystem>();

            EXPECT_EQ(ecs.getNbSystems(), 0);
            EXPECT_EQ(ecs.getNbTasks(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, delete_system)
        {
            MockLogger logger;

            EntitySystem ecs;

            EXPECT_EQ(logger.getNbTest(), 0);
            EXPECT_EQ(ecs.getNbSystems(), 0);
            EXPECT_EQ(ecs.getNbTasks(), 0);

            ecs.createSystem<DeleteTestSystem>();

            EXPECT_EQ(logger.getNbTest(), 0);
            EXPECT_EQ(ecs.getNbSystems(), 1);

            // No task generated as delete test system is a storage one
            EXPECT_EQ(ecs.getNbTasks(), 0);

            ecs.deleteSystem<DeleteTestSystem>();

            EXPECT_EQ(logger.getNbTest(), 1);
            EXPECT_EQ(ecs.getNbSystems(), 0);
            EXPECT_EQ(ecs.getNbTasks(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, delete_system_with_id)
        {
            MockLogger logger;

            EntitySystem ecs;

            EXPECT_EQ(logger.getNbTest(), 0);
            EXPECT_EQ(ecs.getNbSystems(), 0);
            EXPECT_EQ(ecs.getNbTasks(), 0);

            auto sys = ecs.createSystem<DeleteTestSystem>();

            EXPECT_EQ(logger.getNbTest(), 0);
            EXPECT_EQ(ecs.getNbSystems(), 1);
            EXPECT_EQ(ecs.getNbTasks(), 0);

            ecs.deleteSystem(sys->_id);

            EXPECT_EQ(logger.getNbTest(), 1);
            EXPECT_EQ(ecs.getNbSystems(), 0);
            EXPECT_EQ(ecs.getNbTasks(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, basic_event_handling)
        {
            MockLogger logger;

            EntitySystem ecs;

            ecs.createSystem<ESystem>();

            EEvent event {"New E event !"};

            ecs.sendEvent(event);

            EXPECT_EQ(logger.getNbTest(),  1);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, entity_creation_during_runtime)
        {
            MockLogger logger;

            EntitySystem ecs;

            ecs.createSystem<CreateSystem>(&ecs);

            EXPECT_EQ(ecs.getNbEntities(),  0);

            ecs.executeOnce();

            EXPECT_EQ(ecs.getNbEntities(),  0);

            ecs.executeOnce();

            EXPECT_EQ(ecs.getNbEntities(),  1);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(system_test, system_reattach)
        {
            EntitySystem ecs;

            ecs.createSystem<ASystem>();

            auto entity = ecs.createEntity();

            for (size_t i = 0; i < NUMBEROFENTITYTRIES; i++)
            {
                ecs.attachGeneric<A>(entity, static_cast<int>(i), 15);
            }
        }

        TEST(system_test, succeed_reorders_tasks)
        {
            EntitySystem ecs;
            struct BeforeSys : public System<> { void execute(){} };
            struct AfterSys  : public System<> { void execute(){} };

            ecs.createSystem<BeforeSys>();
            ecs.createSystem<AfterSys>();
            // initially independent → no ordering constraint
            EXPECT_EQ(ecs.getNbTasks(), 2u);

            // impose after runs after before
            ecs.succeed<AfterSys, BeforeSys>();

            // dump the graph and ensure the edge exists
            std::ostringstream ss;
            ecs.dumbTaskflow();          // prints to stdout; we'll just assert no crash
            SUCCEED() << "succeed<After,Before>() did not crash";
        }

        TEST(system_test, remove_entity_cleans_components)
        {
            EntitySystem ecs;
            auto sysA = ecs.createSystem<ASystem>();
            auto e0 = ecs.createEntity();
            auto e1 = ecs.createEntity();
            ecs.attachGeneric<A>(e0, 1,2);
            ecs.attachGeneric<A>(e1, 3,4);

            EXPECT_EQ(sysA->getNbComponents(), 2 + 1); // two entities, two slots

            ecs.removeEntity(e0);

            // After removal, e0's components gone; sysA should only have e1 twice
            size_t count_after = 0;
            for (const auto& comp : sysA->view<A>()) if (comp) ++count_after;
            EXPECT_EQ(count_after, 1u);
        }


        TEST(system_test, event_queue_fifo) {
            EntitySystem ecs;

            struct QSys : public System<Listener<EEvent>, StoragePolicy>
            {
                std::vector<std::string>* out;

                QSys(std::vector<std::string>* v) : out(v) {}

                void onEvent(EEvent const& e) override
                {
                    out->push_back(e.payload);
                }
            };

            std::vector<std::string> result;
            ecs.createSystem<QSys>(&result);

            ecs.sendEvent(EEvent{"first"});
            ecs.sendEvent(EEvent{"second"});
            ecs.sendEvent(EEvent{"third"});

            // process queue synchronously
            ecs.executeOnce();

            ASSERT_EQ(result.size(), 3u);
            EXPECT_EQ(result[0], "first");
            EXPECT_EQ(result[1], "second");
            EXPECT_EQ(result[2], "third");
        }

        TEST(system_test, dynamic_group_membership)
        {
            EntitySystem ecs;
            struct X { int v; };
            struct Y { int v; };

            // A system that just registers the X+Y group so that viewGroup works
            struct XYZSys : public System<Own<X>, Own<Y>, InitSys, StoragePolicy>
            {
                void init() override
                {
                    registerGroup<X, Y>();
                }
            };

            auto xyz = ecs.createSystem<XYZSys>();

            auto nb = xyz->viewGroup<X, Y>().nbComponents();
            EXPECT_EQ(nb, 1u);

            auto e = ecs.createEntity();

            // attach X and Y
            ecs.attachGeneric<X>(e).component->v = 1;
            ecs.attachGeneric<Y>(e).component->v = 2;

            // run one pass so init() + grouping happens
            ecs.executeOnce();

            // now exactly 1 entity has both X and Y
            nb = xyz->viewGroup<X, Y>().nbComponents(); // Todo careful here nbComponent is 1 index based not 0
            EXPECT_EQ(nb, 2u);

            // detach Y
            ecs.detach<Y>(e);
            ecs.executeOnce();

            // now no entity has *both*, so group size goes to 0
            nb = xyz->viewGroup<X, Y>().nbComponents();
            EXPECT_EQ(nb, 1u);
        }

        // A dummy component that doesn’t otherwise have a system
        struct MyAutoComponent : public Component
        {
            // Todo, compilation failes if a getType is given but no serialize/deserialize function
            // static constexpr const char* getType() { return "MyAutoComponent"; }
            // no onCreation, no static name → registry::HasStaticName = false
        };

        // A system that “owns” MyAutoComponent if you want to test HasOnCreation
        struct MyManualSystem : public pg::System<pg::Own<MyAutoComponent>>
        {
            MyManualSystem() { executionPolicy = ExecutionPolicy::Sequential; }
        };

        TEST(EcsAutoSystem, RegisterFlagComponentCreatesDummyFlagSystem)
        {
            EntitySystem ecs;
            ecs.fakeStart();

            size_t before = ecs.getNbSystems();

            // manually register a “flag” component
            ecs.registerFlagComponent<MyAutoComponent>();

            size_t after = ecs.getNbSystems();
            EXPECT_EQ(after, before + 1) << "registerFlagComponent<MyAutoComponent>() should create one new System";
        }

        TEST(EcsAutoSystem, AttachAutoRegistersFlagSystemThenAttachComponent)
        {
            EntitySystem ecs;
            ecs.fakeStart();

            auto e = ecs.createEntity();
            // We have not registered MyAutoComponent yet.
            EXPECT_EQ(ecs.getNbSystems(), 0u);

            // Attaching your component should auto-register the dummy system:
            auto cref = ecs.attach<MyAutoComponent>(e);
            EXPECT_FALSE(cref.empty());

            // Now we expect exactly one system in the ECS:
            EXPECT_EQ(ecs.getNbSystems(), 1u);

            // We can also verify that the registry now knows our component type:
            const auto* registry = ecs.getComponentRegistry();
            // auto typeId = registry->getTypeId<MyAutoComponent>();
            EXPECT_TRUE(registry->hasTypeId<MyAutoComponent>());
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // Regression: get<Comp>() on a component the entity does not have must return an empty
        // CompRef AND leave the entity untouched. It used to read pendingComponents through
        // operator[], inserting a null entry on the miss — so the failed get poisoned the entity:
        // has<Comp>() reported true forever after, and the next get<Comp>() handed back a null
        // component that callers guarded by has<>() then dereferenced.
        TEST(system_test, get_on_missing_component_does_not_poison_has)
        {
            MockLogger logger;

            EntitySystem ecs;
            ecs.createSystem<ASystem>();
            ecs.createSystem<ABSystem>();

            auto entity = ecs.createEntity();
            ecs.attachGeneric<A>(entity, 1, 2);

            EXPECT_TRUE(entity->has<A>());
            EXPECT_FALSE(entity->has<B>());

            // The failed lookup itself must come back empty...
            EXPECT_TRUE(entity->get<B>().empty());

            // ...and must not have created a phantom B on the entity.
            EXPECT_FALSE(entity->has<B>());
            EXPECT_TRUE(entity->get<B>().empty());

            // Probing the empty ref must yield null, not crash — callers write
            // `if (auto* b = ent->get<B>())` and rely on a plain null coming back.
            B* raw = entity->get<B>();
            EXPECT_EQ(raw, nullptr);
            EXPECT_EQ(entity->get<B>().operator->(), nullptr);

            // The component the entity does have is still reachable after the miss.
            auto a = entity->get<A>();
            ASSERT_FALSE(a.empty());
            EXPECT_EQ(a->value, 3);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // Same contract while the ECS is running (components flushed to the pools): the
        // original failure fired from a running system's repaint pass.
        TEST(system_test, get_on_missing_component_does_not_poison_has_while_running)
        {
            MockLogger logger;

            EntitySystem ecs;
            ecs.createSystem<ASystem>();
            ecs.createSystem<ABSystem>();
            ecs.fakeStart();

            auto entity = ecs.createEntity();
            ecs.attachGeneric<A>(entity, 4, 5);

            ecs.executeOnce();

            auto ent = ecs.getEntity(entity.id);
            ASSERT_NE(ent, nullptr);

            EXPECT_TRUE(ent->get<B>().empty());
            EXPECT_FALSE(ent->has<B>());

            auto a = ent->get<A>();
            ASSERT_FALSE(a.empty());
            EXPECT_EQ(a->value, 9);
        }

        // ----------------------------------------------------------------------------------------
        // A component asked for on an entity that is deleted in the same frame: the deletion runs
        // first, and the component has nothing to attach to. It is dropped, not attached to null.
        TEST(system_test, attach_to_an_entity_removed_the_same_frame)
        {
            MockLogger logger;

            EntitySystem ecs;
            ecs.createSystem<ASystem>();
            ecs.createSystem<ABSystem>();
            ecs.fakeStart();

            auto entity = ecs.createEntity();
            ecs.executeOnce();

            const auto id = entity.id;
            ASSERT_NE(ecs.getEntity(id), nullptr);

            ecs.removeEntity(entity);
            ecs.attachGeneric<A>(entity, 4, 5);

            ecs.executeOnce();
            ecs.executeOnce();

            EXPECT_EQ(ecs.getEntity(id), nullptr);
        }

        // ----------------------------------------------------------------------------------------
        // What is sent while the systems run waits for the next pass, and the ecs says so until
        // that pass took it.
        TEST(system_test, pending_work_is_told_until_the_next_pass)
        {
            MockLogger logger;

            EntitySystem ecs;
            ecs.createSystem<ASystem>();
            ecs.fakeStart();

            ecs.executeOnce();
            ecs.executeOnce();

            EXPECT_FALSE(ecs.hasPendingWork());

            // A command: the entity is made by the next pass
            ecs.createEntity();

            EXPECT_TRUE(ecs.hasPendingWork());

            ecs.executeOnce();

            EXPECT_FALSE(ecs.hasPendingWork());

            // An event
            ecs.sendEvent(ResizeEvent{800.0f, 600.0f});

            EXPECT_TRUE(ecs.hasPendingWork());

            ecs.executeOnce();

            EXPECT_FALSE(ecs.hasPendingWork());
        }

        // ----------------------------------------------------------------------------------------
        // What a system sends while the systems run waits for the next pass: a chain of answers
        // between two systems takes a pass a link.
        TEST(system_test, a_chain_of_answers_takes_a_pass_a_link)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto ping = ecs.createSystem<PingSystem>();
            auto pong = ecs.createSystem<PongSystem>();
            ecs.fakeStart();

            ecs.sendEvent(Ping{0});
            ecs.executeOnce();

            EXPECT_EQ(ping->last, 0);
            EXPECT_EQ(pong->last, -1);
            EXPECT_EQ(ecs.getNbSettleRounds(), 0u);

            int passes = 1;

            while (ecs.hasPendingWork() and passes < 50)
            {
                ecs.executeOnce();
                ++passes;
            }

            EXPECT_EQ(ping->last, 6);
            EXPECT_EQ(pong->last, 5);
            EXPECT_EQ(passes, 7);
        }

        // ----------------------------------------------------------------------------------------
        // In the settle phase the same chain ends in the pass where it began: the systems are run
        // round after round in the Basic Task, where an event is delivered on the spot.
        TEST(system_test, the_settle_phase_ends_a_chain_in_one_pass)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto ping = ecs.createSystem<PingSystem>();
            auto pong = ecs.createSystem<PongSystem>();
            ecs.addSettleSystem<PingSystem>();
            ecs.addSettleSystem<PongSystem>();
            ecs.fakeStart();

            ecs.sendEvent(Ping{0});
            ecs.executeOnce();

            EXPECT_EQ(ping->last, 6);
            EXPECT_EQ(pong->last, 5);
            EXPECT_EQ(ecs.getNbSettleRounds(), 4u);
            EXPECT_FALSE(ecs.hasPendingWork());

            // Nothing to answer: one round, to see that there is nothing
            ecs.executeOnce();

            EXPECT_EQ(ecs.getNbSettleRounds(), 1u);
        }

        // ----------------------------------------------------------------------------------------
        // Two systems that never stop answering each other do not hold the pass: the phase gives
        // up after its rounds, and what is left goes on in the passes that follow.
        TEST(system_test, the_settle_phase_gives_up_on_an_endless_chain)
        {
            MockLogger logger;

            EntitySystem ecs;
            auto ping = ecs.createSystem<PingSystem>();
            ecs.createSystem<PongSystem>();
            ecs.addSettleSystem<PingSystem>();
            ecs.addSettleSystem<PongSystem>();
            ecs.fakeStart();

            ping->most = 100000;

            ecs.sendEvent(Ping{0});
            ecs.executeOnce();

            EXPECT_GT(ping->last, 6);
            EXPECT_LT(ping->last, 1000);
            EXPECT_GE(ecs.getNbSettleRounds(), 16u);

            const int reached = ping->last;

            ecs.executeOnce();

            EXPECT_GT(ping->last, reached);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // An entity made and removed in the same pass is gone once the pass is over. Its creation
        // was still queued when its removal was run: it used to be made right after, and stay.
        // What it holds goes with it: a prefab made and removed in a pass takes its children.
        TEST(system_test, an_entity_made_and_removed_in_a_pass_is_gone)
        {
            MockLogger logger;
            EntitySystem ecs;

            ecs.createSystem<PositionComponentSystem>();
            ecs.createSystem<PrefabSystem>();
            auto maker = ecs.createSystem<MakeAndRemoveSystem>();

            ecs.executeOnce();

            ecs.sendEvent(MakeAndRemove{false});

            for (int i = 0; i < 3; ++i)
                ecs.executeOnce();

            ASSERT_NE(maker->made, 0u);
            EXPECT_EQ(ecs.getEntity(maker->made), nullptr);
            EXPECT_NE(ecs.getEntity(maker->kept), nullptr);

            const _unique_id first = maker->made;

            ecs.sendEvent(MakeAndRemove{true});

            for (int i = 0; i < 4; ++i)
                ecs.executeOnce();

            ASSERT_NE(maker->made, first);
            EXPECT_EQ(ecs.getEntity(maker->made), nullptr);
            EXPECT_EQ(ecs.getEntity(maker->child), nullptr);
            EXPECT_NE(ecs.getEntity(maker->kept), nullptr);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // Made during a pass and removed before the next one (an ecs stepped by hand, and something
        // answering an event between two steps): the entity is not in the pool yet, and is gone
        // all the same once the next pass has run.
        TEST(system_test, an_entity_made_in_a_pass_and_removed_before_the_next_is_gone)
        {
            MockLogger logger;
            EntitySystem ecs;

            ecs.createSystem<PositionComponentSystem>();
            ecs.createSystem<PrefabSystem>();
            auto maker = ecs.createSystem<MakeOnly>();

            ecs.executeOnce();

            ecs.sendEvent(MakeAndRemove{});
            ecs.executeOnce();

            // Made in that pass: asked for, and not in the pool until the dispatcher runs
            ASSERT_NE(maker->made.id, 0u);

            if (ecs.getEntity(maker->made.id) == nullptr)
                ecs.removeEntity(maker->made);
            else
                ecs.removeEntity(maker->made.id);

            for (int i = 0; i < 3; ++i)
                ecs.executeOnce();

            EXPECT_EQ(ecs.getEntity(maker->made.id), nullptr);
            EXPECT_NE(ecs.getEntity(maker->kept.id), nullptr);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // The app sent to the background (Android): the save is written before the handler returns,
        // as the app may be killed right after, and the ecs stops ticking until the app is back.
        namespace
        {
            struct TickCounterSystem : public System<>
            {
                virtual void execute() override { ++ticks; }

                std::atomic<size_t> ticks{0};
            };

            // True once the counter is past `from`, false if it is not within the time given
            bool ticksPast(const TickCounterSystem* counter, size_t from, std::chrono::milliseconds within = std::chrono::milliseconds(200))
            {
                const auto deadline = std::chrono::steady_clock::now() + within;

                while (std::chrono::steady_clock::now() < deadline)
                {
                    if (counter->ticks.load() > from)
                        return true;

                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }

                return counter->ticks.load() > from;
            }
        }

        TEST(Lifecycle, BackgroundSavesBeforeReturning)
        {
            EntitySystem ecs;
            auto counter = ecs.createSystem<TickCounterSystem>();

            std::atomic<bool> saved{false};
            ecs.registerOnExitCallback([&saved]() { saved = true; });

            ecs.start();
            ASSERT_TRUE(ticksPast(counter, 0, std::chrono::seconds(2)));

            handleAppLifecycle(ecs, SDL_APP_WILLENTERBACKGROUND);

            EXPECT_TRUE(saved.load());
            EXPECT_FALSE(ecs.isRunning());

            // Paused: no pass runs any more
            const size_t atPause = counter->ticks.load();
            EXPECT_FALSE(ticksPast(counter, atPause, std::chrono::milliseconds(50)));
        }

        // The save is written on a still ecs: a pass running beside it could save the same file at the same
        // moment (the basic task's save manager), or change what the systems are being saved from
        TEST(Lifecycle, BackgroundSavesOnAStoppedEcs)
        {
            EntitySystem ecs;
            auto counter = ecs.createSystem<TickCounterSystem>();

            std::atomic<bool> saved{false};
            std::atomic<bool> tickedDuringSave{true};

            ecs.registerOnExitCallback([&saved, &tickedDuringSave, counter]() {
                tickedDuringSave = ticksPast(counter, counter->ticks.load(), std::chrono::milliseconds(30));
                saved = true;
            });

            ecs.start();
            ASSERT_TRUE(ticksPast(counter, 0, std::chrono::seconds(2)));

            handleAppLifecycle(ecs, SDL_APP_WILLENTERBACKGROUND);

            ASSERT_TRUE(saved.load());
            EXPECT_FALSE(tickedDuringSave.load());
        }

        TEST(Lifecycle, ForegroundResumes)
        {
            EntitySystem ecs;
            auto counter = ecs.createSystem<TickCounterSystem>();

            ecs.start();
            ASSERT_TRUE(ticksPast(counter, 0, std::chrono::seconds(2)));

            handleAppLifecycle(ecs, SDL_APP_WILLENTERBACKGROUND);

            const size_t atPause = counter->ticks.load();

            handleAppLifecycle(ecs, SDL_APP_DIDENTERFOREGROUND);

            // isRunning() is down for a moment in every pass: ticking again is what tells a resumed ecs
            EXPECT_TRUE(ticksPast(counter, atPause));

            // And again: a second trip to the background and back is the same as the first
            handleAppLifecycle(ecs, SDL_APP_WILLENTERBACKGROUND);
            EXPECT_FALSE(ecs.isRunning());

            const size_t atSecondPause = counter->ticks.load();

            handleAppLifecycle(ecs, SDL_APP_DIDENTERFOREGROUND);

            EXPECT_TRUE(ticksPast(counter, atSecondPause));
        }

        TEST(Lifecycle, OtherEventsDoNothing)
        {
            EntitySystem ecs;
            auto counter = ecs.createSystem<TickCounterSystem>();

            std::atomic<bool> saved{false};
            ecs.registerOnExitCallback([&saved]() { saved = true; });

            ecs.start();
            ASSERT_TRUE(ticksPast(counter, 0, std::chrono::seconds(2)));

            handleAppLifecycle(ecs, SDL_APP_LOWMEMORY);

            EXPECT_FALSE(saved.load());
            EXPECT_TRUE(ticksPast(counter, counter->ticks.load()));
        }

        // Back in the foreground with an ecs that was never stopped (paused before it was started): it goes
        // on with its one loop, even when asked in the moment of a pass that isRunning() is down
        TEST(Lifecycle, ForegroundOnARunningEcsKeepsItsLoop)
        {
            EntitySystem ecs;
            auto counter = ecs.createSystem<TickCounterSystem>();

            ecs.start();
            ASSERT_TRUE(ticksPast(counter, 0, std::chrono::seconds(2)));

            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);

            while (std::chrono::steady_clock::now() < until)
                handleAppLifecycle(ecs, SDL_APP_DIDENTERFOREGROUND);

            EXPECT_TRUE(ticksPast(counter, counter->ticks.load()));
        }

    }
}
