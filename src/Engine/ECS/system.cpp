#include "system.h"

#include "entitysystem.h"
#include "scriptregistry.h"

#include "Compiler/vm.h"
#include "Compiler/ecsserialization.h"
#include "Compiler/componentproxy.h"
#include "ECS/sysmodule.h"

#include <sstream>

#include "Systems/coresystems.h"

namespace pg
{
    // ========================================================================
    // System Data - the system's persistent data storage, seen by its scripts
    // ========================================================================
    // A hook sees the system's data (ElementMap) as the global "sysData", a live
    // proxy: a read or a write goes to the C++ map at once.
    //   sysData.myCounter = sysData.myCounter + 1
    //   var x = sysData.someValue
    //
    // Live, not a copy written back after the run: a hook that sends an event
    // handled by its own system runs that handler nested inside it, and both must
    // see each other's writes (a copy's write-back clobbered the nested ones).
    // ========================================================================
    namespace
    {
        Value getSystemDataEntry(void* data, const std::string& name, VM* vm)
        {
            auto map = static_cast<ElementMap*>(data);
            auto it = map->find(name);

            if (it == map->end())
                return makeNoneValue();

            return vm->elementToValue(it->second);
        }

        // sysData.key = none removes the key
        void setSystemDataEntry(void* data, const std::string& name, VM* vm, Value value)
        {
            auto map = static_cast<ElementMap*>(data);

            if (IS_NONE(value))
                map->erase(name);
            else
                (*map)[name] = vm->valueToElement(value);
        }

        const ComponentProxyMetadata* systemDataMetadata()
        {
            static const ComponentProxyMetadata metadata = [] {
                ComponentProxyMetadata m;
                m.componentTypeName = "sysData";
                m.dynamicGetter = getSystemDataEntry;
                m.dynamicSetter = setSystemDataEntry;
                return m;
            }();

            return &metadata;
        }
    }

    static void pushSysData(StandardSystemHandle* sys, VM& vm)
    {
        if (not sys->_internalSystemPtr)
            return;

        // Overwrites (and releases) any sysData proxy from a previous run.
        // For scripts: sysData, the system's own data, as a table that is read and written in place and saved with
        // the game unless the system was built with noSave(); every hook of a system made by ecs.createSystem
        vm.defineGlobal("sysData", ComponentProxy::createProxy(&vm, systemDataMetadata(), &sys->_internalSystemPtr->getSystemData()));
    }

    // Fallback path (re-entrant runs): deserialize + decode + run + cleanup on a
    // throwaway VM, exactly as before the persistent-VM fast path existed.
    InterpretResult interpretWithSysData(StandardSystemHandle* sys, VM& vm, const std::vector<char>& cachedBytecode, const std::string& scriptName = "")
    {
        pushSysData(sys, vm);
        return vm.interpretFromCachedBytecode(cachedBytecode, 0, scriptName);
    }

    namespace
    {
        // Persistent per-hook VM state. Each system hook (init / execute / delta /
        // event) keeps its OWN long-lived VM so hooks stay isolated from each
        // other's globals, exactly like the previous fresh-VM-per-call model —
        // except the bytecode is deserialized + decoded + constant-frozen ONCE
        // (prepareCachedFunction) and only executed thereafter (runPreparedFunction).
        struct HookVmState
        {
            VM                     vm;
            ObjFunction*           fn = nullptr;
            ScriptHandle::Bytecode boundCode;   // bytecode `fn` was prepared from
            bool                   initialized = false; // setupVm + native module done
            bool                   busy = false;        // re-entrancy guard
        };

        struct BusyGuard
        {
            bool& flag;
            explicit BusyGuard(bool& f) : flag(f) { flag = true; }
            ~BusyGuard() { flag = false; }
        };

        // Run one hook through its persistent VM. sysModuleCtx == nullptr means
        // "no sys module" (init-script parity). perCallSetup defines the per-run
        // globals (deltaTime / event) and may be empty.
        InterpretResult runHook(StandardSystemHandle* sys,
                                HookVmState& st,
                                StandardSystemImpl* sysModuleCtx,
                                const ScriptHandle::Bytecode& code,
                                const std::string& scriptName,
                                const std::function<void(VM&)>& perCallSetup)
        {
            auto ecsRef = sys->getWorld();

            // Re-entrancy: the persistent VM is already mid-run (e.g. a nested
            // event handled by the same hook). Its stack/globals must not be
            // reused, so fall back to a throwaway VM for this nested run.
            if (st.busy)
            {
                VM vm;
                ecsRef->setupVm(vm);
                if (sysModuleCtx)
                    vm.addNativeModule("sys", SystemModule{sysModuleCtx});
                if (perCallSetup)
                    perCallSetup(vm);
                return interpretWithSysData(sys, vm, *code, scriptName);
            }

            // One-time VM setup: native modules registered once, not per frame.
            if (not st.initialized)
            {
                ecsRef->setupVm(st.vm);
                if (sysModuleCtx)
                    st.vm.addNativeModule("sys", SystemModule{sysModuleCtx});
                st.initialized = true;
            }

            // (Re)prepare on first use or after a hot reload (bytecode swapped).
            if (st.fn == nullptr or st.boundCode != code)
            {
                if (st.fn)
                {
                    st.vm.cleanupFunction(st.fn);
                    st.fn = nullptr;
                }
                st.fn = st.vm.prepareCachedFunction(*code, scriptName);
                st.boundCode = code;
            }

            if (st.fn == nullptr)
                return InterpretResult::COMPILE_ERROR;

            // Per-run globals (deltaTime / event) + sysData table are allocated
            // AFTER prepare's one-time constant freeze, so they stay ref-counted
            // and are reclaimed each run instead of leaking as frozen constants.
            BusyGuard guard(st.busy);
            if (perCallSetup)
                perCallSetup(st.vm);
            pushSysData(sys, st.vm);
            return st.vm.runPreparedFunction(st.fn, 0, scriptName);
        }
    } // namespace

    void StandardSystemImpl::addToRegistry(ComponentRegistry *registry)
    {
        LOG_THIS_MEMBER("StandardSystemImpl");

        this->registry = registry;

        // Create and register Own<StandardComponent> for each component type
        for (const auto& componentName : ownedComponents)
        {
            auto* owner = new Own<StandardComponent>(componentName);
            owner->setRegistry(registry);

            // Trying to push the default values of the component
            auto it = defaultComponentValues.find(componentName);
            if (it != defaultComponentValues.end())
                owner->setDefaultValue(it->second);

            componentOwners[componentName] = owner;

            LOG_INFO("StandardSystemImpl", "Registered component owner for: " << componentName);
        }

        for (auto [eventName, scriptName] : eventScriptCallbackList)
        {
            auto script = ecsRef->scripts().load(scriptName, this);

            if (not script)
                continue;

            // Create a copy of scriptName for lambda capture (structured bindings can't be captured)
            std::string capturedScriptName = scriptName;

            // Register the event handler with the shared script handle (hot reloadable)
            auto state = std::make_shared<HookVmState>();
            eventCompiledScriptCallbackList.emplace(eventName, [this, script, capturedScriptName, state](StandardSystemHandle* sys, const StandardEvent& event) {
                // Pin this run's version of the bytecode
                auto code = script->bytecode();

                if (not code)
                    return;

                PROFILE_SCOPE(capturedScriptName, "Script");

                auto result = runHook(sys, *state, this, code, capturedScriptName,
                    [&event](VM& vm) {
                        // For scripts: event, the event being handled, with its name in event.name and its values in
                        // event.values (a copy, so writing to it has no effect); the onEvent hooks
                        vm.defineGlobal("event", serializeToTable(&vm, event));
                    });

                if (result != InterpretResult::OK)
                {
                    LOG_ERROR("StandardSystemImpl", "Event script handler error for: " << capturedScriptName);
                    ecsRef->notifyHookError(capturedScriptName);
                    LOG_ERROR("StandardSystemImpl", "Interpret result: " << (result == InterpretResult::COMPILE_ERROR ? "COMPILE_ERROR" : "RUNTIME_ERROR"));
                    LOG_ERROR("StandardSystemImpl", "Check VM error messages above for details");
                }
            });
        }

        // Compile and cache init script if provided
        if (not initScript.empty())
        {
            auto script = ecsRef->scripts().load(initScript);

            if (not script)
            {
                LOG_ERROR("StandardSystemImpl", "Cannot compile or open the init script: " << initScript);
            }
            else
            {
                // Register the init handler with the shared script handle.
                // Init scripts get no "sys" module (nullptr ctx), matching prior behavior.
                auto state = std::make_shared<HookVmState>();
                compiledInitScriptCallback = [script, scriptName = initScript, state](StandardSystemHandle* sys) {
                    // Pin this run's version of the bytecode
                    auto code = script->bytecode();

                    if (not code)
                        return;

                    PROFILE_SCOPE(scriptName, "Script");

                    auto result = runHook(sys, *state, nullptr, code, scriptName, {});

                    if (result != InterpretResult::OK)
                    {
                        LOG_ERROR("StandardSystemImpl", "Init script handler error for: " << scriptName);
                        sys->getWorld()->notifyHookError(scriptName);
                        LOG_ERROR("StandardSystemImpl", "Interpret result: " << (result == InterpretResult::COMPILE_ERROR ? "COMPILE_ERROR" : "RUNTIME_ERROR"));
                        LOG_ERROR("StandardSystemImpl", "Check VM error messages above for details");
                    }
                };
            }
        }

        // Compile and cache the load script: it runs after the init when saved data was loaded
        if (not loadScript.empty())
        {
            auto script = ecsRef->scripts().load(loadScript, this);

            if (not script)
            {
                LOG_ERROR("StandardSystemImpl", "Cannot compile or open the load script: " << loadScript);
            }
            else
            {
                auto state = std::make_shared<HookVmState>();
                compiledLoadScriptCallback = [this, script, scriptName = loadScript, state](StandardSystemHandle* sys) {
                    // Pin this run's version of the bytecode
                    auto code = script->bytecode();

                    if (not code)
                        return;

                    PROFILE_SCOPE(scriptName, "Script");

                    auto result = runHook(sys, *state, this, code, scriptName, {});

                    if (result != InterpretResult::OK)
                    {
                        LOG_ERROR("StandardSystemImpl", "Load script handler error for: " << scriptName);
                        ecsRef->notifyHookError(scriptName);
                    }
                };
            }
        }

        // Compile and cache execute script if provided
        if (not executeScript.empty())
        {
            auto script = ecsRef->scripts().load(executeScript, this);

            if (not script)
            {
                LOG_ERROR("StandardSystemImpl", "Cannot compile or open the execute script: " << executeScript);
            }
            else
            {
                // Register the execute handler with the shared script handle (hot reloadable)
                auto state = std::make_shared<HookVmState>();
                compiledExecuteScriptCallback = [this, script, scriptName = executeScript, state](StandardSystemHandle* sys) {
                    // Pin this run's version of the bytecode
                    auto code = script->bytecode();

                    if (not code)
                        return;

                    PROFILE_SCOPE(scriptName, "Script");

                    auto result = runHook(sys, *state, this, code, scriptName, {});

                    if (result != InterpretResult::OK)
                    {
                        LOG_ERROR("StandardSystemImpl", "Execute script handler error for: " << scriptName);
                        ecsRef->notifyHookError(scriptName);
                        LOG_ERROR("StandardSystemImpl", "Interpret result: " << (result == InterpretResult::COMPILE_ERROR ? "COMPILE_ERROR" : "RUNTIME_ERROR"));
                        LOG_ERROR("StandardSystemImpl", "Check VM error messages above for details");
                    }
                };
            }
        }

        if (not deltaScript.empty())
        {
            auto script = ecsRef->scripts().load(deltaScript, this);

            if (not script)
            {
                LOG_ERROR("StandardSystemImpl", "Cannot compile or open the execute script: " << deltaScript);
            }
            else
            {
                // Register the deltaTime handler with the shared script handle (hot reloadable)
                auto state = std::make_shared<HookVmState>();
                compiledDeltaScriptCallback = [this, script, scriptName = deltaScript, state](StandardSystemHandle* sys, float deltaTime) {
                    // Pin this run's version of the bytecode
                    auto code = script->bytecode();

                    if (not code)
                        return;

                    PROFILE_SCOPE(scriptName, "Script");

                    auto result = runHook(sys, *state, this, code, scriptName,
                        [deltaTime](VM& vm) {
                            // For scripts: deltaTime, the time in seconds since the last run, as a float; the onDelta hooks
                            vm.defineGlobal("deltaTime", vm.elementToValue(deltaTime));
                        });

                    if (result != InterpretResult::OK)
                    {
                        LOG_ERROR("StandardSystemImpl", "Delta script handler error for: " << scriptName);
                        ecsRef->notifyHookError(scriptName);
                        LOG_ERROR("StandardSystemImpl", "Interpret result: " << (result == InterpretResult::COMPILE_ERROR ? "COMPILE_ERROR" : "RUNTIME_ERROR"));
                        LOG_ERROR("StandardSystemImpl", "Check VM error messages above for details");
                    }
                };
            }
        }

        if (needDelta)
        {
            registry->addEventListener<TickEvent>(this);
        }

        for (auto [eventName, scriptName] : deferredEventScriptCallbackList)
        {
            auto script = ecsRef->scripts().load(scriptName, this);

            if (not script)
                continue;

            std::string capturedScriptName = scriptName;

            auto state = std::make_shared<HookVmState>();
            deferredEventCompiledScriptCallbackList.emplace(eventName, [this, script, capturedScriptName, state](StandardSystemHandle* sys, const StandardEvent& event) {
                // Pin this run's version of the bytecode
                auto code = script->bytecode();

                if (not code)
                    return;

                PROFILE_SCOPE(capturedScriptName, "Script");

                auto result = runHook(sys, *state, this, code, capturedScriptName,
                    [&event](VM& vm) {
                        // For scripts: event, the event being handled, with its name in event.name and its values in
                        // event.values (a copy, so writing to it has no effect); the onProcessEvent hooks
                        vm.defineGlobal("event", serializeToTable(&vm, event));
                    });

                if (result != InterpretResult::OK)
                {
                    LOG_ERROR("StandardSystemImpl", "Deferred event script handler error for: " << capturedScriptName);
                    ecsRef->notifyHookError(capturedScriptName);
                    LOG_ERROR("StandardSystemImpl", "Interpret result: " << (result == InterpretResult::COMPILE_ERROR ? "COMPILE_ERROR" : "RUNTIME_ERROR"));
                    LOG_ERROR("StandardSystemImpl", "Check VM error messages above for details");
                }
            });
        }

        // Register immediate event listeners
        for (const auto& eventName : listenedEvents)
        {
            registry->addStandardEventListener(eventName, this);
        }

        // Register deferred event listeners via the same standard path.
        // onEvent() will push them onto _deferredEventQueue instead of processing immediately.
        for (const auto& eventName : listenedDeferredEvents)
        {
            registry->addStandardEventListener(eventName, this);
        }

        // Drain the deferred queue during _execute(), after cmdDispatcher has committed entity changes.
        if (not listenedDeferredEvents.empty())
        {
            _executionQueue.emplace_back([this]()
            {
                while (not _deferredEventQueue.empty())
                {
                    auto event = _deferredEventQueue.front();
                    _deferredEventQueue.pop();
                    onProcessEvent(event);
                }
            });
        }

        LOG_INFO("StandardSystemImpl", "System fully registered with " << componentOwners.size() << " components and " << listenedEvents.size() << " events");

        // Call onRegisterFinished to trigger init callbacks and scripts
        onRegisterFinished();
    }

    void StandardSystemImpl::removeFromRegistry()
    {
        LOG_THIS_MEMBER("StandardSystemImpl");

        // A saved system writes its data as it goes
        if (saveable and registry)
        {
            registry->saveSystem(systemName);
            registry->unregisterSystemSave(systemName);
        }

        // The script registry keeps this system as a compile context for hot
        // reloads; clear it so a reload after our destruction can't use a
        // dangling pointer
        if (ecsRef)
        {
            ecsRef->scripts().onSystemRemoved(this);
        }

        // Unregister all components
        if (registry)
        {
            for (auto& [typeName, owner] : componentOwners)
            {
                owner->unsetRegistry(registry);
                delete owner;
            }

            componentOwners.clear();

            // Unregister event listeners
            for (const auto& eventName : listenedEvents)
            {
                registry->removeStandardEventListener(eventName, this);
            }

            if (needDelta)
            {
                registry->removeEventListener<TickEvent>(this);
            }

            // Done once, as System<>::removeFromRegistry does: the ECS's destructor calls this and then deletes
            // the system, whose destructor calls it again. A second save found the save callback gone and
            // warned "Cannot save system: <name> system is not registered for saving" on every clean quit.
            registry = nullptr;
        }
    }

    void StandardSystemImpl::onEvent(const TickEvent& event)
    {
        deltaTime += event.tick;
    }
}