#pragma once

#include "entitysystem.h"

#include "Compiler/native_module.h"
#include "Compiler/vm.h"
#include "Compiler/ecsserialization.h"
#include "ECS/functionhook.h"
#include "ECS/scriptregistry.h"

namespace pg
{
    /**
     * @brief ECS Module for compiled scripts (VM-based)
     *
     * Provides native functions for working with the ECS from scripts:
     *
     * - createEntity(name?): Create a new entity with an optional name, returns entity table
     * - removeEntity(entityId or entityInstance): Remove an entity from the ECS
     * - getEntity(entityId): Get entity data as a table
     * - getEntities(componentName): Get all entities with the specified component as a table of entity tables
     * - sendEvent(eventName, key1, value1, key2, value2, ...): Send an event
     * - attachComp(entityId or entityInstance, componentName, prop1, value1, prop2, value2, ...):
     *   Attach a StandardComponent to an entity with properties
     * - createSystem(systemName): Create a new StandardSystem builder (script-based system creation)
     *
     * StandardSystem Builder API (returned by createSystem):
     * - ownComponent(componentName): Declare a component owned by this system (chainable)
     * - onInit(scriptPath): Set initialization script (runs once on system startup) (chainable)
     * - onExecute(scriptPath): Set execute script (runs every frame) (chainable)
     * - onDelta(scriptPath): Set delta script (runs every frame with deltaTime parameter) (chainable)
     * - onEvent(eventName, scriptPath): Set event handler script for specific event (chainable)
     * - build(): Finalize and register the system with ECS (returns success boolean)
     *
     * Example usage:
     * @code
     * // ========== Basic ECS Operations ==========
     * import ecs
     *
     * // Get an entity
     * var player = ecs.getEntity(playerId)
     *
     * // Attach a Health component with initial values
     * ecs.attachComp(player, "Health", "current", 100, "max", 100)
     *
     * // Attach a Position component
     * ecs.attachComp(playerId, "Position", "x", 10.0, "y", 20.0)
     *
     * // Send an event
     * ecs.sendEvent("PlayerDamaged", "entityId", playerId, "damage", 25)
     *
     * // Remove an entity
     * ecs.removeEntity(playerId)
     *
     * // Get all entities with a specific component
     * var allPlayers = ecs.getEntities("Player")
     * for (var player : allPlayers) {
     *     __dprint("Player entity: " + player.__entityId)
     * }
     *
     * // ========== Creating Systems from Scripts ==========
     *
     * // Create a player management system
     * var playerSystem = ecs.createSystem("PlayerSystem")
     *     .ownComponent("Player")          // This system owns the Player component
     *     .ownComponent("Health")          // And the Health component
     *     .onInit("res/scripts/player_init.pg")     // Initialize system (runs once)
     *     .onEvent("KeyPress", "res/scripts/player_input.pg")  // Handle keyboard input
     *     .onEvent("PlayerDamaged", "res/scripts/player_damage.pg")  // Handle damage
     *     .onDelta("res/scripts/player_update.pg")  // Update every frame
     *     .build()  // Finalize and register
     *
     * // Create a bullet system
     * var bulletSystem = ecs.createSystem("BulletSystem")
     *     .ownComponent("Bullet")
     *     .onInit("res/scripts/bullet_init.pg")
     *     .onEvent("SpawnBullet", "res/scripts/spawn_bullet.pg")
     *     .onDelta("res/scripts/update_bullets.pg")
     *     .build()
     *
     * // ========== Inside System Scripts (e.g., player_update.pg) ==========
     * // System scripts have access to 'sys' module
     * import sys
     *
     * // Get all entities with the Player component
     * var players = sys.getEntities("Player")
     *
     * for (var player : players) {
     *     // Access entity ID
     *     __dprint("Updating player: " + player.__entityId)
     *
     *     // Access components on the entity
     *     var health = player["Health"]
     *     var position = player["Position"]
     *
     *     // Modify component properties
     *     position.x = position.x + 1.0
     *     health.current = health.current - 1
     *
     *     // Send events
     *     if (health.current <= 0) {
     *         ecs.sendEvent("PlayerDied", "entityId", player.__entityId)
     *     }
     * }
     *
     * // ========== Complete Example: Game System Setup Script ==========
     * import ecs
     *
     * // Setup all game systems
     * ecs.createSystem("PlayerSystem")
     *     .ownComponent("Player")
     *     .onInit("res/init_player.pg")
     *     .onEvent("OnSDLScanCode", "res/move_player.pg")
     *     .onEvent("PlayerHit", "res/handle_player_hit.pg")
     *     .onDelta("res/update_player.pg")
     *     .build()
     *
     * ecs.createSystem("EnemySystem")
     *     .ownComponent("Enemy")
     *     .onInit("res/init_enemies.pg")
     *     .onEvent("SpawnEnemy", "res/spawn_enemy.pg")
     *     .onDelta("res/update_enemies.pg")
     *     .build()
     *
     * ecs.createSystem("ScoreSystem")
     *     .onInit("res/init_score.pg")
     *     .onEvent("ScoreUpdate", "res/update_score.pg")
     *     .onEvent("ScoreReset", "res/reset_score.pg")
     *     .build()
     * @endcode
     */
    struct EcsCompiledModule : public NativeModule
    {
        EntitySystem *ecsRef = nullptr;

        // What each function takes and gives (native_spec.h). Every one that changes the ECS (an entity,
        // a component, a system, an event that runs handlers) is RunsScripts. So is every one that gives
        // entity tables: their components are proxies of the ECS's own, so two tables of one entity share
        // their fields, which no analysis may take for two separate new tables
        static inline const NativeSpec removeEntityById{"int", {Param("int", Reads | Returned).named("id")}, RunsScripts};
        static inline const NativeSpec removeEntityByTable{"{any}", {Param("{any}", Reads | Returned).named("entity")}, RunsScripts};
        static inline const NativeSpec createEntitySpec{"{any}", {}, RunsScripts};
        static inline const NativeSpec createEntityNamed{"{any}", {Param("string").named("name")}, RunsScripts};
        // An unknown id raises, it never gives none
        static inline const NativeSpec getEntitySpec{"{any}", {Param("int").named("id")}, RunsScripts};
        // Keys and values alternate: the keys are strings, the values ints, floats, strings or bools
        static inline const NativeSpec sendEventSpec{"none", {Param("string").named("name"), Param("int|float|string|bool...").named("pairs")}, RunsScripts};
        // The handler is a script path or a function; the function is compiled again from its source, not kept
        static inline const NativeSpec onCollisionSpec{"none", {Param("string").named("compA"), Param("string").named("compB"), Param("any").named("handler")}, RunsScripts};
        // A component with an attach handler takes lists and tables too: the values are any
        static inline const NativeSpec attachCompSpec{"bool", {Param("int|{any}").named("entity"), Param("string").named("component"), Param("any...").named("pairs")}, RunsScripts};
        // It reads the __StandardSysClass global, which a script may write
        static inline const NativeSpec createSystemSpec{"{any}", {Param("string").named("name")}, RunsScripts};
        static inline const NativeSpec getEntitiesSpec{"[{any}]", {Param("string").named("component")}, RunsScripts};
        // Only the ids, read from the ECS: a new list of ints
        static inline const NativeSpec ecsEntityIdsSpec{"[int]", {Param("string").named("component")}, Outside};
        // An id no entity has gives a table holding only __entityId, never none
        static inline const NativeSpec ecsEntityViewSpec{"{any}", {Param("int").named("id"), Param("string...").named("components")}, RunsScripts};

        // The builder's methods, param 0 the receiver. Those that push into the lists the receiver holds
        // (its components, defaults, event scripts, function hooks) write a script value no param names:
        // RunsScripts. A hook is a script path or a function, read and not kept
        static inline const NativeSpec ownComponentSpec{"{any}", {Param("{any}", Reads | Returned).named("self"), Param("string").named("component"), Param("string|int|float|bool...", Reads | Keeps).named("defaults")}, RunsScripts};
        static inline const NativeSpec setHookSpec{"{any}", {Param("{any}", Reads | WritesFields | AddsFields | Returned).named("self"), Param("any").named("handler")}, RunsScripts};
        static inline const NativeSpec noSaveSpec{"{any}", {Param("{any}", Reads | WritesFields | AddsFields | Returned).named("self")}};
        static inline const NativeSpec onEventSpec{"{any}", {Param("{any}", Reads | Returned).named("self"), Param("string").named("event"), Param("any").named("handler")}, RunsScripts};
        // Registers the system and puts it in the receiver's __systemImpl; gives true or raises
        static inline const NativeSpec buildSpec{"bool", {Param("{any}", Reads | WritesFields | AddsFields).named("self")}, RunsScripts};

        virtual void init(VM* vm) const override
        {
            LOG_MILE("EcsCompiledModule", "Initializing ECS module - creating __StandardSysClass");

            auto klass = vm->createClass("__StandardSysClass");

            // Capture ecsRef for use in methods
            auto ecsRefCopy = ecsRef;

            // A hook given to the builder: a script path as it is, or a function, checked now (while the script
            // runs, its functions exist) and given as the key of its hook program, compiled at build()
            static auto hookArgument = [](VM* vm, ObjInstance* self, Value value, const std::string& method) -> std::string {
                if (IS_STRING(value))
                    return vm->asString(value);

                std::string error;
                auto ref = functionHookRef(vm, value, error);

                if (not ref)
                    throw std::runtime_error(method + ": " + error);

                // [key, file, line, column, name, program]
                Value entry = vm->createVector();
                ObjVector* fields = vm->asVector(entry);
                fields->fields.push_back(vm->createString(functionHookKey(*ref)));
                fields->fields.push_back(vm->createString(ref->file));
                fields->fields.push_back(makeIntValue(ref->line));
                fields->fields.push_back(makeIntValue(ref->column));
                fields->fields.push_back(vm->createString(ref->name));
                fields->fields.push_back(vm->createString(ref->program));
                vm->asVector(self->getField("__functionHooks"))->fields.push_back(entry);

                return functionHookKey(*ref);
            };

            // Add methods to the StandardSysClass for building systems

            // ownComponent(componentName) - adds a component to the system
            vm->addNativeMethod(klass, "ownComponent", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2)
                {
                    throw std::runtime_error("ownComponent expects at least 1 argument (componentName)");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                if (!IS_STRING(args[1]))
                {
                    throw std::runtime_error("ownComponent expects component name to be a string");
                }

                auto componentName = vm->asString(args[1]);

                // Get or create the components vector
                Value componentsVec = self->getField("__components");
                ObjVector* components = vm->asVector(componentsVec);

                // Add component name to the list
                components->fields.push_back(vm->createString(componentName));

                // ownComponent(name, key, value, ...): the values a component gets for the keys it is not given
                if ((argCount - 2) % 2 != 0)
                {
                    throw std::runtime_error("ownComponent expects its defaults as key, value pairs");
                }

                ObjVector* defaults = vm->asVector(self->getField("__defaults"));

                for (int i = 2; i < argCount; i += 2)
                {
                    if (not IS_STRING(args[i]))
                    {
                        throw std::runtime_error("ownComponent expects the keys of its defaults to be strings");
                    }

                    if (not (IS_INT(args[i + 1]) or IS_DOUBLE(args[i + 1]) or IS_STRING(args[i + 1]) or IS_BOOL(args[i + 1])))
                    {
                        throw std::runtime_error("ownComponent: the default of '" + vm->asString(args[i]) + "' must be a number, a string or a bool");
                    }

                    // [componentName, key, value]
                    Value triple = vm->createVector();
                    ObjVector* tripleVec = vm->asVector(triple);
                    tripleVec->fields.push_back(vm->createString(componentName));
                    tripleVec->fields.push_back(vm->retainValue(args[i]));
                    tripleVec->fields.push_back(vm->retainValue(args[i + 1]));
                    defaults->fields.push_back(triple);
                }

                LOG_MILE("StandardSysClass", "Added component '" << componentName << "' to system");

                // Return self for chaining
                return vm->retainValue(args[0]);
            }, {ownComponentSpec});

            // onInit(scriptPath) - runs once, when the system is built; it can use sysData but not the sys module
            vm->addNativeMethod(klass, "onInit", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2)
                {
                    throw std::runtime_error("onInit expects 1 argument (scriptPath string)");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                const auto hook = hookArgument(vm, self, args[1], "onInit");

                // Store the script path
                self->setField("__initScript", vm->createString(hook));

                LOG_MILE("StandardSysClass", "Set init script: " << hook);

                // Return self for chaining
                return vm->retainValue(args[0]);
            }, {setHookSpec});

            // onLoad(scriptPath) - runs after onInit, only when the system's saved sysData has been loaded
            vm->addNativeMethod(klass, "onLoad", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2)
                {
                    throw std::runtime_error("onLoad expects 1 argument (scriptPath string)");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                const auto hook = hookArgument(vm, self, args[1], "onLoad");

                self->setField("__loadScript", vm->createString(hook));

                return vm->retainValue(args[0]);
            }, {setHookSpec});

            // noSave() - the system's sysData is not saved nor loaded
            vm->addNativeMethod(klass, "noSave", [](VM* vm, int, Value* args) -> Value {
                ObjInstance* self = vm->asInstance(args[0]);

                self->setField("__noSave", makeBoolValue(true));

                return vm->retainValue(args[0]);
            }, {noSaveSpec});

            // onExecute(scriptPath) - runs every frame
            vm->addNativeMethod(klass, "onExecute", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2)
                {
                    throw std::runtime_error("onExecute expects 1 argument (scriptPath string)");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                const auto hook = hookArgument(vm, self, args[1], "onExecute");

                // Store the script path
                self->setField("__executeScript", vm->createString(hook));

                LOG_MILE("StandardSysClass", "Set execute script: " << hook);

                // Return self for chaining
                return vm->retainValue(args[0]);
            }, {setHookSpec});

            // onDelta(scriptPath) - runs every frame in which time has passed, with deltaTime set
            vm->addNativeMethod(klass, "onDelta", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2)
                {
                    throw std::runtime_error("onDelta expects 1 argument (scriptPath string)");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                const auto hook = hookArgument(vm, self, args[1], "onDelta");

                // Store the script path
                self->setField("__deltaScript", vm->createString(hook));

                LOG_MILE("StandardSysClass", "Set delta script: " << hook);

                // Return self for chaining
                return vm->retainValue(args[0]);
            }, {setHookSpec});

            // onEvent(eventName, scriptPath) - runs for each event of that name when the event is processed, with
            // the event in the event global
            vm->addNativeMethod(klass, "onEvent", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 3)
                {
                    throw std::runtime_error("onEvent expects 2 arguments (eventName, scriptPath)");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                if (not IS_STRING(args[1]))
                {
                    throw std::runtime_error("onEvent expects event name to be a string");
                }

                auto eventName = vm->asString(args[1]);
                auto scriptPath = hookArgument(vm, self, args[2], "onEvent");

                // Get or create the event scripts vector
                Value eventScriptsVec = self->getField("__eventScripts");
                ObjVector* eventScripts = vm->asVector(eventScriptsVec);

                // Store as a pair: [eventName, scriptPath]
                Value pair = vm->createVector();
                ObjVector* pairVec = vm->asVector(pair);
                pairVec->fields.push_back(vm->createString(eventName));
                pairVec->fields.push_back(vm->createString(scriptPath));

                eventScripts->fields.push_back(pair);

                LOG_MILE("StandardSysClass", "Set event script for '" << eventName << "': " << scriptPath);

                // Return self for chaining
                return vm->retainValue(args[0]);
            }, {onEventSpec});

            // onProcessEvent(eventName, scriptPath) - runs for each event of that name at the system's next execute,
            // after the frame's entity changes have been applied, with the event in the event global
            vm->addNativeMethod(klass, "onProcessEvent", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 3)
                {
                    throw std::runtime_error("onEvent expects 2 arguments (eventName, scriptPath)");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                if (not IS_STRING(args[1]))
                {
                    throw std::runtime_error("onEvent expects event name to be a string");
                }

                auto eventName = vm->asString(args[1]);
                auto scriptPath = hookArgument(vm, self, args[2], "onProcessEvent");

                // Get or create the event scripts vector
                Value eventScriptsVec = self->getField("__eventDeferedScripts");
                ObjVector* eventScripts = vm->asVector(eventScriptsVec);

                // Store as a pair: [eventName, scriptPath]
                Value pair = vm->createVector();
                ObjVector* pairVec = vm->asVector(pair);
                pairVec->fields.push_back(vm->createString(eventName));
                pairVec->fields.push_back(vm->createString(scriptPath));

                eventScripts->fields.push_back(pair);

                LOG_MILE("StandardSysClass", "Set event script for '" << eventName << "': " << scriptPath);

                // Return self for chaining
                return vm->retainValue(args[0]);
            }, {onEventSpec});

            // build() - finalizes and registers the system with the ECS
            vm->addNativeMethod(klass, "build", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 1)
                {
                    throw std::runtime_error("build expects to be called on a system instance");
                }

                ObjInstance* self = vm->asInstance(args[0]);

                // Extract system configuration from the instance fields
                std::string systemName = vm->asString(self->getField("__systemName"));

                ObjVector* componentsVec = vm->asVector(self->getField("__components"));
                // ObjVector* eventsVec = vm->asVector(self->fields["__events"]);

                // Convert component names to vector
                std::vector<std::string> componentNames;
                for (Value compNameVal : componentsVec->fields)
                {
                    componentNames.push_back(vm->asString(compNameVal));
                }

                // The default values of the owned components
                std::unordered_map<std::string, ElementMap> defaultComponentValues;

                for (Value tripleVal : vm->asVector(self->getField("__defaults"))->fields)
                {
                    ObjVector* triple = vm->asVector(tripleVal);
                    defaultComponentValues[vm->asString(triple->fields[0])][vm->asString(triple->fields[1])] = vm->valueToElement(triple->fields[2]);
                }

                // Get script paths
                std::string initScript = vm->asString(self->getField("__initScript"));
                std::string executeScript = vm->asString(self->getField("__executeScript"));
                std::string deltaScript = vm->asString(self->getField("__deltaScript"));
                std::string loadScript = vm->asString(self->getField("__loadScript"));

                // A script system saves and loads its sysData unless told not to
                const bool saveLoadEnabled = not AS_BOOL(self->getField("__noSave"));

                // Build event script map
                _S_EventScriptMap eventScriptMap;
                ObjVector* eventScripts = vm->asVector(self->getField("__eventScripts"));

                for (Value pairVal : eventScripts->fields)
                {
                    ObjVector* pair = vm->asVector(pairVal);
                    std::string eventName = vm->asString(pair->fields[0]);
                    std::string scriptPath = vm->asString(pair->fields[1]);

                    eventScriptMap[eventName] = scriptPath;
                }

                // Build event script map
                _S_EventScriptMap eventDeferedScriptMap;
                ObjVector* eventDeferedScripts = vm->asVector(self->getField("__eventDeferedScripts"));

                for (Value pairVal : eventDeferedScripts->fields)
                {
                    ObjVector* pair = vm->asVector(pairVal);
                    std::string eventName = vm->asString(pair->fields[0]);
                    std::string scriptPath = vm->asString(pair->fields[1]);

                    eventDeferedScriptMap[eventName] = scriptPath;
                }

                // Create the StandardSystemImpl
                auto* systemImpl = new StandardSystemImpl(
                    systemName,
                    componentNames,
                    defaultComponentValues,
                    saveLoadEnabled,
                    nullptr, // initCallback
                    initScript, // initScriptPath
                    {}, // eventCallbackMap - empty, using scripts instead
                    eventScriptMap, // eventScriptMap
                    eventDeferedScriptMap, // deferredEventScriptMap
                    nullptr, // executeCallback
                    executeScript, // executeScriptPath
                    nullptr, // saveCallback
                    nullptr, // loadCallback
                    nullptr, // firstLoadCallback
                    nullptr, // deltaCallback
                    deltaScript // deltaScriptPath
                );

                systemImpl->setLoadScript(loadScript);

                // The hook programs of the functions given as handlers, under the keys the system names them by
                for (Value entryVal : vm->asVector(self->getField("__functionHooks"))->fields)
                {
                    ObjVector* entry = vm->asVector(entryVal);

                    FunctionHookRef ref;
                    ref.file = vm->asString(entry->fields[1]);
                    ref.line = static_cast<int>(AS_INT(entry->fields[2]));
                    ref.column = static_cast<int>(AS_INT(entry->fields[3]));
                    ref.name = vm->asString(entry->fields[4]);
                    ref.program = vm->asString(entry->fields[5]);

                    std::string error;

                    if (not ecsRefCopy->scripts().loadFunction(ref, systemImpl, error))
                    {
                        delete systemImpl;
                        throw std::runtime_error("build of system '" + systemName + "': " + error);
                    }
                }

                // Register the system with the ECS
                ecsRefCopy->registerSystem(systemImpl);

                // Store the system impl pointer in the instance using custom ptr
                Value systemImplPtr = vm->createCustomPtr(systemImpl);
                self->setField("__systemImpl", systemImplPtr);

                LOG_INFO("StandardSysClass", "Built and registered system '" << systemName << "' with "
                         << componentNames.size() << " components");

                return makeBoolValue(true);
            }, {buildSpec});

            vm->defineGlobal("__StandardSysClass", vm->retainValue(klass));

            LOG_MILE("EcsCompiledModule", "__StandardSysClass registered in VM globals");
        }

        EcsCompiledModule(EntitySystem *ecsRef) : ecsRef(ecsRef)
        {
            LOG_THIS_MEMBER("Ecs Compiled Module");

            // Capture ecsRef by value instead of capturing 'this' to avoid dangling pointer
            auto ecsRefCopy = ecsRef;
            // Removes an entity, given by its id or its entity table, and returns its argument
            // Errors: the argument is neither an int nor an entity table, or the table has no int __entityId (an id that belongs to no entity is ignored)
            // See also: createEntity, getEntity
            addNativeFunction("removeEntity", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1)
                {
                    throw std::runtime_error("removeEntity expects exactly 1 argument");
                }

                if (IS_INT(args[0]))
                {
                    ecsRefCopy->removeEntity(AS_INT(args[0]));
                    return args[0];
                }
                else if (IS_INSTANCE(args[0]))
                {
                    auto instance = vm->asInstance(args[0]);

                    if (!instance->hasField("__entityId"))
                    {
                        throw std::runtime_error("removeEntity expects an entity with an __entityId field");
                    }

                    auto idValue = instance->getField("__entityId");

                    if (not IS_INT(idValue))
                    {
                        throw std::runtime_error("removeEntity expects an entity with an integer __entityId field");
                    }

                    auto entityId = AS_INT(idValue);

                    LOG_MILE("Ecs Compiled Module", "Removing entity with id " << entityId);

                    ecsRefCopy->removeEntity(entityId);

                    // The table goes back to the script: a result is owned by the caller, the argument was not
                    return vm->retainValue(args[0]);
                }

                throw std::runtime_error("removeEntity expects an integer id or an entity instance");
            }, {removeEntityById, removeEntityByTable});

            // Creates an entity, with a name when one is given, and returns its entity table
            //
            // The table lists the components the entity has when it is created; a component attached later is not in it
            // (call getEntity to read the entity again). A component from the components reference (a .pgcomp) or a
            // script's own component is live in the table, so writing a field changes the entity; any other component is
            // a copy
            // Errors: the name is not a string
            // See also: attachComp, getEntity, removeEntity
            addNativeFunction("createEntity", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount > 1)
                {
                    throw std::runtime_error("createEntity expects 0 or 1 arguments (optional entity name)");
                }

                EntityRef entityRef;

                if (argCount == 1)
                {
                    if (not IS_STRING(args[0]))
                    {
                        throw std::runtime_error("createEntity expects entity name to be a string");
                    }

                    auto entityName = vm->asString(args[0]);
                    entityRef = ecsRefCopy->createEntity(entityName);

                    LOG_MILE("Ecs Compiled Module", "Created entity with name '" << entityName << "' and id " << entityRef->id);
                }
                else
                {
                    entityRef = ecsRefCopy->createEntity();
                    LOG_MILE("Ecs Compiled Module", "Created entity with id " << entityRef->id);
                }

                // Return the serialized entity table (similar to getEntity)
                return serializeEntityToTable(vm, ecsRefCopy, entityRef.entity);
            }, {createEntitySpec, createEntityNamed});

            // Returns the entity table of an entity id (its components by name); an unknown id raises an error
            //
            // The table lists the components the entity has now. A component from the components reference (a .pgcomp) or
            // a script's own component is live in the table, so writing a field changes the entity; any other component is
            // a copy
            // Errors: the id is not an int, or no entity has it (it was never created, or it was removed)
            // See also: getEntities, createEntity
            addNativeFunction("getEntity", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1)
                {
                    throw std::runtime_error("getEntity expects exactly 1 argument");
                }

                if (!IS_INT(args[0]))
                {
                    throw std::runtime_error("getEntity expects an integer id");
                }

                auto entityId = AS_INT(args[0]);
                auto entity = ecsRefCopy->getEntity(entityId);

                if (not entity)
                {
                    throw std::runtime_error("Entity with id " + std::to_string(entityId) + " not found");
                }

                return serializeEntityToTable(vm, ecsRefCopy, entity);
            }, {getEntitySpec});

            // Sends an event by name, followed by its values as key, value pairs (int, float, string or bool); the
            // event is queued while the ECS is running
            // Errors: the name or a key is not a string, the last key has no value, or a value is not an int, a float, a string or a bool
            // See also: createSystem
            addNativeFunction("sendEvent", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 1)
                {
                    throw std::runtime_error("sendEvent expects at least 1 argument (event name)");
                }

                if (!IS_STRING(args[0]))
                {
                    throw std::runtime_error("sendEvent expects first argument to be a string (event name)");
                }

                auto eventName = vm->asString(args[0]);
                StandardEvent event(eventName);

                // Process remaining arguments as key-value pairs
                for (int i = 1; i < argCount; i += 2)
                {
                    if (i + 1 >= argCount)
                    {
                        throw std::runtime_error("sendEvent expects key-value pairs after event name");
                    }

                    if (!IS_STRING(args[i]))
                    {
                        throw std::runtime_error("sendEvent expects string keys");
                    }

                    auto key = vm->asString(args[i]);
                    auto value = args[i + 1];

                    // Convert Value to ElementType
                    if (IS_INT(value))
                    {
                        event.values[key] = ElementType{static_cast<int>(AS_INT(value))};
                    }
                    else if (IS_DOUBLE(value))
                    {
                        event.values[key] = ElementType{AS_DOUBLE(value)};
                    }
                    else if (IS_STRING(value))
                    {
                        event.values[key] = ElementType{vm->asString(value)};
                    }
                    else if (IS_BOOL(value))
                    {
                        event.values[key] = ElementType{AS_BOOL(value)};
                    }
                    else
                    {
                        throw std::runtime_error("sendEvent: unsupported value type for key " + key);
                    }
                }

                LOG_MILE("Ecs Compiled Module", "Sending event: " << eventName);
                ecsRefCopy->sendEvent(event);

                return makeNoneValue();
            }, {sendEventSpec});

            // onCollision(compA, compB, handler): runs the handler (a script path or a function) on each contact
            // between an entity holding compA (ent1) and an entity holding compB (ent2)
            // Errors: compA or compB is not a string, the host has not enabled collisions, no system owns compA or compB (ownComponent), or the handler is neither a script path nor a function, or is a function that captures a local of its enclosing function or uses a variable of its file
            // See also: createSystem, attachComp
            addNativeFunction("onCollision", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 3 or not IS_STRING(args[0]) or not IS_STRING(args[1]))
                {
                    throw std::runtime_error("onCollision expects 3 arguments (componentA, componentB, handler)");
                }

                std::string key;
                std::string error;

                if (IS_STRING(args[2]))
                {
                    key = vm->asString(args[2]);
                }
                else
                {
                    auto ref = functionHookRef(vm, args[2], error);

                    if (not ref)
                        throw std::runtime_error("onCollision: " + error);

                    if (not ecsRefCopy->scripts().loadFunction(*ref, nullptr, error))
                        throw std::runtime_error("onCollision: " + error);

                    key = functionHookKey(*ref);
                }

                if (not ecsRefCopy->registerScriptCollision(vm->asString(args[0]), vm->asString(args[1]), key, error))
                    throw std::runtime_error("onCollision: " + error);

                return makeNoneValue();
            }, {onCollisionSpec});

            // Attaches a component by name to an entity (an id or an entity table), with its fields as key, value
            // pairs, and returns true
            // Errors: the entity is neither an id nor an entity table, or no entity has the id; for a script component, no system owns it (ownComponent), a key is not a string, the last key has no value, or a value is not an int, a float, a string or a bool
            // See also: createEntity, createSystem
            addNativeFunction("attachComp", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2)
                {
                    throw std::runtime_error("attachComp expects at least 2 arguments (entityId, componentName)");
                }

                // Get entity ID (can be either int or entity table)
                _unique_id entityId;

                if (IS_INT(args[0]))
                {
                    entityId = AS_INT(args[0]);
                }
                else if (IS_INSTANCE(args[0]))
                {
                    auto instance = vm->asInstance(args[0]);

                    if (!instance->hasField("__entityId"))
                    {
                        throw std::runtime_error("attachComp: entity instance must have __entityId field");
                    }

                    auto idValue = instance->getField("__entityId");

                    if (not IS_INT(idValue))
                    {
                        throw std::runtime_error("attachComp: __entityId must be an integer");
                    }

                    entityId = AS_INT(idValue);
                }
                else
                {
                    throw std::runtime_error("attachComp expects first argument to be entity ID (int) or entity instance");
                }

                // Get component name
                if (not IS_STRING(args[1]))
                {
                    throw std::runtime_error("attachComp expects second argument to be component name (string)");
                }

                auto componentName = vm->asString(args[1]);

                // Get the entity
                auto entity = ecsRefCopy->getEntity(entityId);

                if (not entity)
                {
                    throw std::runtime_error("attachComp: entity with ID " + std::to_string(entityId) + " not found");
                }

                // A component with a registered handler is built with its real C++ type, as entity.attachComp does
                if (auto handler = ComponentAttachRegistry::instance().findHandler(componentName))
                    return makeBoolValue(handler(vm, ecsRefCopy, entity, argCount - 2, args + 2));

                detail::requireOwnedComponent(ecsRefCopy, componentName);

                // Build the properties for the StandardComponent from key-value pairs
                std::vector<std::pair<std::string, ElementType>> properties;

                // Process remaining arguments as key-value pairs for component properties
                for (int i = 2; i < argCount; i += 2)
                {
                    if (i + 1 >= argCount)
                    {
                        throw std::runtime_error("attachComp expects key-value pairs for component properties");
                    }

                    if (not IS_STRING(args[i]))
                    {
                        throw std::runtime_error("attachComp expects string keys for properties");
                    }

                    auto key = vm->asString(args[i]);
                    auto value = args[i + 1];

                    // Convert Value to ElementType
                    ElementType elementValue;
                    if (IS_INT(value))
                    {
                        elementValue = ElementType{static_cast<int>(AS_INT(value))};
                    }
                    else if (IS_DOUBLE(value))
                    {
                        elementValue = ElementType{AS_DOUBLE(value)};
                    }
                    else if (IS_STRING(value))
                    {
                        elementValue = ElementType{vm->asString(value)};
                    }
                    else if (IS_BOOL(value))
                    {
                        elementValue = ElementType{AS_BOOL(value)};
                    }
                    else
                    {
                        throw std::runtime_error("attachComp: unsupported value type for property '" + key + "'");
                    }

                    properties.push_back({key, elementValue});
                }

                // Attach the StandardComponent with properties
                try
                {
                    // Create the component with the first property if it exists
                    CompRef<StandardComponent> component;
                    if (properties.empty())
                    {
                        component = ecsRefCopy->attach(entity, componentName);
                    }
                    else
                    {
                        component = ecsRefCopy->attach(entity, componentName,
                            properties[0].first, properties[0].second);

                        // Add remaining properties
                        for (size_t i = 1; i < properties.size(); i++)
                        {
                            component->properties[properties[i].first] = properties[i].second;
                        }
                    }

                    LOG_MILE("Ecs Compiled Module", "Attached StandardComponent '" << componentName
                             << "' to entity " << entityId << " with " << properties.size() << " properties");

                    return makeBoolValue(true);
                }
                catch (const std::exception& e)
                {
                    throw std::runtime_error("attachComp: failed to attach component '" + componentName + "': " + e.what());
                }
            }, {attachCompSpec});

            // Returns a builder for a system run by scripts, configured with ownComponent, onInit, onExecute,
            // onEvent... and registered by build()
            // Errors: the name is not a string
            // See also: getEntities, sendEvent
            addNativeFunction("createSystem", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 1)
                {
                    throw std::runtime_error("createSystem expects at least 1 argument (systemName)");
                }

                if (!IS_STRING(args[0]))
                {
                    throw std::runtime_error("createSystem expects first argument to be system name (string)");
                }

                auto systemName = vm->asString(args[0]);

                // Get the StandardSysClass
                Klass* standardSysKlass = vm->findGlobalClass("__StandardSysClass");
                if (standardSysKlass == nullptr)
                {
                    throw std::runtime_error("Standard sys class not found in VM globals");
                }

                // Create instance of __StandardSysClass
                auto inst = vm->createInstance(standardSysKlass);
                ObjInstance* systemInstance = vm->asInstance(inst);

                // Store system name
                systemInstance->setField("__systemName", vm->createString(systemName));

                // Create lists to store component names and event names
                Value componentsVector = vm->createVector();
                Value eventsVector = vm->createVector();

                systemInstance->setField("__components", componentsVector);
                systemInstance->setField("__defaults", vm->createVector()); // Vector of [componentName, key, value]
                systemInstance->setField("__events", eventsVector);

                // Create fields for script paths (stored as strings)
                systemInstance->setField("__initScript", vm->createString(""));
                systemInstance->setField("__loadScript", vm->createString(""));
                systemInstance->setField("__functionHooks", vm->createVector()); // Vector of [key, file, line, column, name, program]
                systemInstance->setField("__noSave", makeBoolValue(false));
                systemInstance->setField("__executeScript", vm->createString(""));
                systemInstance->setField("__deltaScript", vm->createString(""));
                systemInstance->setField("__eventScripts", vm->createVector()); // Vector of [eventName, scriptPath] pairs
                systemInstance->setField("__eventDeferedScripts", vm->createVector()); // Vector of [eventName, scriptPath] pairs

                LOG_MILE("Ecs Compiled Module", "Created system builder for '" << systemName << "'");

                return inst;
            }, {createSystemSpec});

            // Returns the entity tables of every entity that has a component, as a list
            // Errors: the name is not a string, or no system owns the component (ownComponent), so an engine component such as PositionComponent raises an error
            // See also: getEntity, createSystem
            addNativeFunction("getEntities", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1)
                {
                    throw std::runtime_error("getEntities expects exactly 1 argument (componentName)");
                }

                if (!IS_STRING(args[0]))
                {
                    throw std::runtime_error("getEntities expects a string component name");
                }

                auto componentName = vm->asString(args[0]);

                // Create a vector to hold all entity tables
                Value vectorValue = vm->createVector();
                ObjVector* vector = vm->asVector(vectorValue);

                // Get the component owner from the registry
                auto* owner = ecsRefCopy->getComponentRegistry()->retrieveStandardComponent(componentName);

                if (!owner)
                {
                    throw std::runtime_error("getEntities: Standard Component '" + componentName + "' not found in ECS");
                }

                // Get all components of this type from the owner
                auto componentView = owner->view();

                for (auto* component : componentView)
                {
                    // Get the full entity with ALL components, not just the requested one
                    auto* entity = ecsRefCopy->getEntity(component->entityId);
                    if (entity)
                    {
                        // Serialize the complete entity with all its components
                        Value entityTable = serializeEntityToTable(vm, ecsRefCopy, entity);
                        vector->fields.push_back(vm->retainValue(entityTable));
                    }
                }

                LOG_MILE("Ecs Compiled Module", "getEntities(\"" << componentName << "\") returned "
                         << vector->fields.size() << " entities");

                return vectorValue;
            }, {getEntitiesSpec});

            // Lazy entity iteration support (AST front-end entity-loop
            // lowering): __ecsEntityIds snapshots entity ids for a component,
            // __ecsEntityView builds a filtered per-entity table on demand.
            // Registered beside getEntities so lowered code can only run
            // where getEntities itself would have resolved.
            addNativeFunction("__ecsEntityIds", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1)
                {
                    throw std::runtime_error("getEntities expects exactly 1 argument (componentName)");
                }

                if (!IS_STRING(args[0]))
                {
                    throw std::runtime_error("getEntities expects a string component name");
                }

                auto componentName = vm->asString(args[0]);

                auto* owner = ecsRefCopy->getComponentRegistry()->retrieveStandardComponent(componentName);

                if (!owner)
                {
                    throw std::runtime_error("getEntities: Standard Component '" + componentName + "' not found in ECS");
                }

                Value vectorValue = vm->createVector();
                ObjVector* vector = vm->asVector(vectorValue);

                auto componentView = owner->view();

                for (auto* component : componentView)
                {
                    // Mirror getEntities' filtering: only entities that resolve are iterated, as sys's does
                    if (ecsRefCopy->getEntity(component->entityId))
                    {
                        vector->fields.push_back(makeIntValue(static_cast<int64_t>(component->entityId)));
                    }
                }

                return vectorValue;
            }, {ecsEntityIdsSpec});

            addNativeFunction("__ecsEntityView", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 1 or !IS_INT(args[0]))
                {
                    throw std::runtime_error("__ecsEntityView expects an entity id followed by component names");
                }

                auto entityId = static_cast<_unique_id>(AS_INT(args[0]));

                std::vector<std::string> componentNames;
                componentNames.reserve(argCount - 1);

                for (int i = 1; i < argCount; i++)
                {
                    if (!IS_STRING(args[i]))
                    {
                        throw std::runtime_error("__ecsEntityView expects string component names");
                    }

                    componentNames.push_back(vm->asString(args[i]));
                }

                return serializeEntityViewToTable(vm, ecsRefCopy, entityId, componentNames);
            }, {ecsEntityViewSpec});
        }
    };
}