#pragma once

#include <memory>
#include <map>
#include <unordered_map>
#include <functional>
#include <any>

#include "sparseset.h"
#include "entity.h"

#include "logger.h"
#include "serialization.h"

#include "uniqueid.h"

#include "Memory/elementtype.h"

#include "component.h"
#include "standardevent.h"

#include "Profiler/profiler.h"
#include "Profiler/profilerstats.h"

namespace pg
{
    class InputSystem;

    template <class T>
    class HasStaticName
    {
        template <class U, class = typename std::enable_if<!std::is_member_pointer<decltype(&U::getType)>::value>::type>
            static std::true_type check(int);
        template <class>
            static std::false_type check(...);
    public:
        static constexpr bool value = decltype(check<T>(0))::value;
    };

    template <typename Type>
    struct Own;

    template <typename Type, typename... Types>
    struct Group;


    // Forward of the standard component owner
    template <>
    // Note: serialize specializations for StandardEvent and StandardComponent are in serialization.h
    struct Own<StandardComponent>;

    /**
     * @brief Function pointer plus context, stored in the std::function maps of the registry
     *
     * A lambda is a new type each time, so storing one in a std::function map instantiates a new std::function constructor and map emplace for every component and event.
     * This callable has one type per signature: only the small static trampoline it points to is instantiated per component or event.
     */
    template <typename Signature>
    struct ErasedCallback;

    template <typename Ret, typename... Args>
    struct ErasedCallback<Ret(Args...)>
    {
        Ret operator()(Args... args) const { return call(context, std::forward<Args>(args)...); }

        Ret (*call)(void*, Args...) = nullptr;

        void* context = nullptr;
    };

    class ComponentRegistry
    {
    public:
        ComponentRegistry(EntitySystem *ecs);

        ~ComponentRegistry();

        /**
         * @brief Store an owner in this registry
         *
         * @tparam Type Type of the owner
         * @param owner A pointer to a class that owns a component
         */
        template <typename Type>
        void store(Own<Type>* owner) noexcept;

        /**
         * @brief Unstore an owner from this registry
         *
         * @tparam Type Type of the owner
         * @param owner A pointer to a class that owns a component
         */
        template <typename Type>
        void unstore(Own<Type>* owner) noexcept;

        template <typename Type>
        auto registerFlagComponent();

        template <typename Type>
        Own<Type>* retrieve() const
        {
            LOG_THIS_MEMBER("Component Registry");

            const auto& id = getTypeId<Type>();
            // Todo catch errors when component doesnt exist in storage or no system own the component (so it doesnt exist in storage !)

            // Todo see if there is a performance hit to keep this function or does it get optimized as it should be always false in production code
            // Block to find if a group is already registered in the ecs

            // Todo if we try to attach a component not own by a system
            // We should attach it to a default system (It will mainly be used for things such as flag)
            // But we should warn the user that it is happening during compilation
            // #pragma message ("Warning goes here")
            // as they could try to create a component while the owner system was not initialized yet !
#ifdef PROD
            if (const auto& it = componentStorageMap.find(id); it == componentStorageMap.end())
            {
                LOG_ERROR("Component Registry", "Trying to retrieve a system that doesn't exist, Exiting");

                throw std::runtime_error(Strfy() << "System  [" << typeid(Type).name() << "] is not registered");
            }
#endif

            return static_cast<Own<Type>*>(componentStorageMap.at(id));
        }

        /**
         * @brief Register a StandardComponent type by name
         *
         * @param typeName The string name of the component type
         * @param owner Pointer to the Own<StandardComponent> that manages this type
         */
        void storeStandardComponent(const std::string& typeName, Own<StandardComponent>* owner);

        /**
         * @brief Unregister a StandardComponent type by name
         *
         * @param typeName The string name of the component type
         */
        void unstoreStandardComponent(const std::string& typeName);

        /**
         * @brief Retrieve the owner of a StandardComponent type by name
         *
         * @param typeName The string name of the component type
         * @return Own<StandardComponent>* Pointer to the owner, or nullptr if not found
         */
        Own<StandardComponent>* retrieveStandardComponent(const std::string& typeName) const;

        /**
         * @brief Check if a StandardComponent type is registered
         *
         * @param typeName The string name of the component type
         * @return bool True if registered, false otherwise
         */
        bool hasStandardComponent(const std::string& typeName) const;

        /**
         * @brief Get all registered StandardComponent type names
         *
         * @return std::vector<std::string> List of registered type names
         */
        std::vector<std::string> getStandardComponentTypes() const;

        template <typename Event, typename EventListener>
        void addEventListener(EventListener* listener)
        {
            LOG_THIS_MEMBER("Component Registry");

            const auto& id = getTypeId<Event>();

            eventStorageMap[id].emplace((intptr_t)listener, ErasedCallback<void(const std::any&)>{&callEventListener<Event, EventListener>, listener});
        }

        template <typename Event, typename EventListener>
        void removeEventListener(EventListener* listener)
        {
            LOG_THIS_MEMBER("Component Registry");

            const auto& id = getTypeId<Event>();

            if (const auto& it = eventStorageMap[id].find((intptr_t)listener); it != eventStorageMap[id].end())
            {
                eventStorageMap[id].erase(it);
            }
        }

        template <typename EventListener>
        void addStandardEventListener(const std::string& name, EventListener* listener)
        {
            LOG_THIS_MEMBER("Component Registry");

            standardEventStorageMap[name].emplace((intptr_t)listener, ErasedCallback<void(const StandardEvent&)>{&callStandardEventListener<EventListener>, listener});
        }

        template <typename EventListener>
        void removeStandardEventListener(const std::string& name, EventListener* listener)
        {
            LOG_THIS_MEMBER("Component Registry");

            if (const auto& it = standardEventStorageMap[name].find((intptr_t)listener); it != standardEventStorageMap[name].end())
            {
                standardEventStorageMap[name].erase(it);
            }
        }

        /**
         * @brief Whether a system or an entity listens to the standard event of this name
         *
         * Listeners are added and removed while no system runs (at setup, or in the pass's basic task), so a
         * system may ask during its run.
         */
        bool hasStandardEventListener(const std::string& name) const
        {
            auto it = standardEventStorageMap.find(name);

            return it != standardEventStorageMap.end() and not it->second.empty();
        }

        void addStandardEventListener(EntityRef entity, const std::string& name, std::function<void(const StandardEvent&)> callback)
        {
            LOG_THIS_MEMBER("Component Registry");

            standardEventStorageMap[name].emplace(entity.id, callback);
        }

        void removeStandardEventListener(EntityRef entity, const std::string& name)
        {
            LOG_THIS_MEMBER("Component Registry");

            if (const auto& it = standardEventStorageMap[name].find(entity.id); it != standardEventStorageMap[name].end())
            {
                standardEventStorageMap[name].erase(it);
            }
        }

        void addEventListener(EntityRef entity, _unique_id eventId, std::function<void(const std::any&)> callback)
        {
            LOG_THIS_MEMBER("Component Registry");

            eventStorageMap[eventId].emplace(entity.id, callback);
        }

        void removeEventListener(EntityRef entity, _unique_id eventId)
        {
            LOG_THIS_MEMBER("Component Registry");

            if (const auto& it = eventStorageMap[eventId].find(entity.id); it != eventStorageMap[eventId].end())
            {
                eventStorageMap[eventId].erase(it);
            }
        }

        template <typename Event>
        void processEvent(const Event& event)
        {
            LOG_THIS_MEMBER("Component Registry");

            const std::any a = event;

            const auto& id = getTypeId<Event>();

#ifdef PROFILE
            // Count the dispatch and record it as a timeline scope, so every
            // event processed (in the BasicTask drain or inline from a
            // system) shows up nested at its dispatch site.
            ProfileScope _eventScope(ProfilerStats::instance().countEventGetName(id, typeid(Event).name()), "Event");
#endif

            for (auto& eventListener : eventStorageMap[id])
            {
                eventListener.second(a);
            }
        }

        inline bool hasGroup(_unique_id groupId) const
        {
            return groupStorageMap.count(groupId) > 0;
        }

        template <typename Type, typename... Types>
        void storeGroup(Group<Type, Types...>* group) noexcept
        {
            LOG_THIS_MEMBER("Component Registry");

            // Todo see if there is a performance hit to keep this function or does it get optimized as it should be always false in production code
            // Block to find if a group is already registered in the ecs

            const auto& id = getTypeId<Group<Type, Types...>>();

#ifdef PROD
            if (const auto& it = groupStorageMap.find(id); it != groupStorageMap.end())
            {
                LOG_ERROR("Component Registry", "Trying to recreate a group that already existing with id: " << id << "Exiting");
                // Todo see if we need to throw an exception or not
                // throw std::runtime_error("Group already registered");
                return;
            }
#endif

            groupStorageMap.emplace(id, group);
        }

        template <typename Type, typename... Types>
        Group<Type, Types...>* retrieveGroup() const
        {
            LOG_THIS_MEMBER("Component Registry");

            const auto& id = getTypeId<Group<Type, Types...>>();

            // Todo see if there is a performance hit to keep this function or does it get optimized as it should be always false in production code
            // Block to find if a group is already registered in the ecs
#ifdef PROD
            if (const auto& it = groupStorageMap.find(id); it == groupStorageMap.end())
            {
                LOG_ERROR("Component Registry", "Trying to retrieve a group that doesn't exist, Exiting");

                throw std::runtime_error(Strfy() <<  "Group [" << typeid(Type).name() << "] is not registered");
            }
#endif

            return static_cast<Group<Type, Types...>*>(groupStorageMap.at(id));
        }

        template <typename Type>
        bool hasTypeId() const noexcept
        {
            auto globalId = getGlobalGenericId<Type>();

            auto it = idMap.find(globalId);

            return it != idMap.end();
        }

        /**
         * @brief Look up the ECS-local id for @p Type in a single map find.
         *
         * Unlike the hasTypeId + getTypeId pair, this performs exactly one
         * unordered_map::find and reuses the iterator for the value.
         *
         * @return The registered id, or 0 if @p Type has not been registered yet.
         *         (0 is the reserved "invalid" id in UniqueIdGenerator.)
         */
        template <typename Type>
        _unique_id tryGetTypeId() const noexcept
        {
            const auto globalId = getGlobalGenericId<Type>();
            const auto it = idMap.find(globalId);
            return it != idMap.end() ? it->second : _unique_id{0};
        }

        /**
         * @brief Retrieve the owner for @p Type in a single combined lookup.
         *
         * Performs one idMap find and one componentStorageMap find, replacing the
         * hasTypeId (find 1) + retrieve -> getTypeId (find 2) + componentStorageMap.at
         * triple-lookup pattern.
         *
         * @return Pointer to Own<Type>, or nullptr if @p Type is not registered.
         */
        template <typename Type>
        Own<Type>* tryRetrieve() const noexcept
        {
            const auto globalId = getGlobalGenericId<Type>();
            const auto idIt = idMap.find(globalId);
            if (idIt == idMap.end()) return nullptr;
            const auto csIt = componentStorageMap.find(idIt->second);
            return csIt != componentStorageMap.end() ? static_cast<Own<Type>*>(csIt->second) : nullptr;
        }

        template <typename Type>
        _unique_id getTypeId() const noexcept
        {
            auto globalId = getGlobalGenericId<Type>();

            auto it = idMap.find(globalId);

            // Todo add a variable to keep track of the running state of the ECS
            if (it == idMap.end())
            {
                LOG_MILE("ID", "Generating a new id for " << typeid(Type).name());

                return idMap[globalId] = idGenerator.generateId();
            }

            return it->second;

            // This can't work as the static make this id the same through all the different object
            // static const _unique_id id = idGenerator.generateId();
            // return id;
        }

        _unique_id getTypeId(const std::string& name) const noexcept
        {
            auto globalId = getGlobalGenericId(name);

            auto it = idMap.find(globalId);

            // Todo add a variable to keep track of the running state of the ECS
            if (it == idMap.end())
            {
                LOG_MILE("ID", "Generating a new id for " << name);

                return idMap[globalId] = idGenerator.generateId();
            }

            return it->second;
        }

        template <typename Type>
        void removeTypeId()
        {
            auto globalId = getGlobalGenericId<Type>();

            LOG_MILE("ID", "Removing Type: " << typeid(Type).name() << " has global id: " << globalId);

            auto it = idMap.find(globalId);

            if (it == idMap.end())
            {
                idMap.erase(globalId);
            }
        }

        void removeTypeId(_unique_id id);

        inline void detachComponentFromEntity(Entity* entity, _unique_id id) const
        {
            componentDeleteMap.at(id)(entity);
        }

        inline void serializeComponentFromEntity(Archive& archive, const Entity* entity, _unique_id id) const
        {
            componentSerializeMap.at(id)(archive, entity);
        }

        /**
         * @brief Get the component type name from its ID
         * @param id The unique component type ID
         * @return std::string The component type name, or empty string if not found
         */
        inline std::string getComponentTypeName(_unique_id id) const
        {
            auto it = componentTypeNameMap.find(id);
            if (it != componentTypeNameMap.end())
            {
                return it->second;
            }
            return "";
        }

        inline void deserializeComponentToEntity(const UnserializedObject& serializedString, EntityRef entity) const
        {
            const auto& name = serializedString.getObjectType();

            const auto& it = componentDeserializeMap.find(name);

            LOG_MILE("Component Registry", "Trying to deserialize component: " << name);

            if (it != componentDeserializeMap.end())
            {
                it->second(serializedString, entity);
            }
            else
            {
                LOG_ERROR("Component Registry", "Couldn't deserialize comp: " << name);
            }
        }

        inline void detachComponentFromEntity(const std::string& name, EntityRef entity) const
        {
            const auto& it = componentDetachMap.find(name);

            if (it != componentDetachMap.end())
            {
                it->second(entity);
            }
            else
            {
                LOG_ERROR("Component Registry", "Couldn't detach comp: " << name);
            }
        }

        void registerSystemSaveSystem(const std::string& sysName, std::function<void(Archive&)> f)
        {
            systemSaveCallbacks[sysName] = f;
        }

        void unregisterSystemSave(const std::string& sysName)
        {
            systemSaveCallbacks.erase(sysName);
        }

        void saveSystem(const std::string& sysName)
        {
            const auto& it = systemSaveCallbacks.find(sysName);

            if (it != systemSaveCallbacks.end())
            {
                Serializer::ClassSerializer ar(&systemSerializer, sysName);

                it->second(ar.archive);
            }
            else
            {
                LOG_WARNING("Registry", "Cannot save system: " << sysName << " system is not registered for saving !");
            }
        }

        void saveAllSystems()
        {
            for (const auto& pair : systemSaveCallbacks)
            {
                saveSystem(pair.first);
            }
        }

        /** Clear all serialized system data (e.g. on major version bump).
         *  Clears in-memory map and flushes the empty state to disk. */
        void clearSystemSaveData()
        {
            systemSerializer.clear();
            systemSerializer.save();
        }

        bool loadSystem(std::function<void(const UnserializedObject&)> f, const std::string& objectName)
        {
            const auto& map = systemSerializer.getSerializedMap();

            const auto& it = map.find(objectName);

            if (it != map.end())
            {
                // A system read from the file keeps its "<name>: " prefix, one saved since this run started
                // does not (Serializer::readData's TODO) and would read as null: give it the prefix back
                const std::string prefix = objectName + ": ";

                if (it->second.compare(0, prefix.size(), prefix) == 0)
                    f(UnserializedObject(it->second, objectName));
                else
                    f(UnserializedObject(prefix + it->second, objectName));

                return true;
            }
            else
            {
                LOG_WARNING("Registry", "Cannot load system: " << objectName << " system is not saved (This should happend in first load !)");
            }

            return false;
        }

        inline EntitySystem* world() const noexcept { return ecsRef; }

        // Common singleton system
    public:
        mutable UniqueIdGenerator idGenerator;

#ifdef PROFILE
    public:
        /** Register a callback returning the live instance count of a component type */
        void registerComponentCounter(_unique_id id, const std::string& name, std::function<size_t()> counter)
        {
            componentCountMap[id] = std::make_pair(name, std::move(counter));
        }

        void unregisterComponentCounter(_unique_id id)
        {
            componentCountMap.erase(id);
        }

        /**
         * @brief Live instance count per registered component type.
         *
         * Only safe to call while component pools are not mutating,
         * i.e. from within the BasicTask.
         */
        std::vector<std::pair<std::string, size_t>> getComponentCounts() const
        {
            std::vector<std::pair<std::string, size_t>> counts;
            counts.reserve(componentCountMap.size());

            for (const auto& [id, entry] : componentCountMap)
            {
                counts.emplace_back(entry.first, entry.second());
            }

            return counts;
        }

    private:
        std::unordered_map<_unique_id, std::pair<std::string, std::function<size_t()>>> componentCountMap;

    public:
#endif

    public:
        inline size_t componentStorageMapSize() const noexcept     { return componentStorageMap.size(); }
        inline size_t componentDeleteMapSize() const noexcept      { return componentDeleteMap.size(); }
        inline size_t componentSerializeMapSize() const noexcept   { return componentSerializeMap.size(); }
        inline size_t componentDeserializeMapSize() const noexcept { return componentDeserializeMap.size(); }
        inline size_t groupStorageMapSize() const noexcept         { return groupStorageMap.size(); }

        template <typename Event>
        inline size_t eventStorageMapSize() const noexcept
        {
            const auto& id = getTypeId<Event>();

            if (const auto& it = eventStorageMap.find(id); it != eventStorageMap.end())
            {
                return it->second.size();
            }

            LOG_ERROR("Component Registry", "Could not find event: " << typeid(Event).name());

            return 0;
        }

        void saveRegistry() const { systemSerializer.save(); }

        /** @brief Read and write the systems' saved data in `path` instead of save/systems.sz (what was read before is dropped) */
        void setSystemSaveFile(const std::string& path) { systemSerializer.setFile(path); }

    private:
        // Trampolines stored through ErasedCallback, the context is the listener, the owner or the registry itself
        template <typename Event, typename EventListener>
        static void callEventListener(void* listener, const std::any& event)
        {
            static_cast<EventListener*>(listener)->onEvent(std::any_cast<const Event&>(event));
        }

        template <typename EventListener>
        static void callStandardEventListener(void* listener, const StandardEvent& event)
        {
            static_cast<EventListener*>(listener)->onEvent(event);
        }

        template <typename Type>
        static void callComponentDelete(void* owner, Entity* entity);

        template <typename Type>
        static void callComponentSerialize(void* owner, Archive& archive, const Entity* entity);

        template <typename Type>
        static void callComponentDeserialize(void* registry, const UnserializedObject& serializedStr, EntityRef entity);

        template <typename Type>
        static void callComponentDetach(void* registry, EntityRef entity);

#ifdef PROFILE
        template <typename Type>
        static size_t callComponentCount(void* owner);
#endif

        template <typename Type>
        _unique_id getGlobalGenericId() const noexcept
        {
            static const _unique_id id = globalIdGenerator.generateId();
            return id;
        }

        _unique_id getGlobalGenericId(const std::string& name) const noexcept
        {
            auto it = globalStringIdGenerator.find(name);

            // Todo add a variable to keep track of the running state of the ECS
            if (it == globalStringIdGenerator.end())
            {
                LOG_MILE("ID", "Generating a new global id for " << name);

                return globalStringIdGenerator[name] = globalIdGenerator.generateId();
            }

            return it->second;
        }

        static UniqueIdGenerator globalIdGenerator;
        static std::unordered_map<std::string, _unique_id> globalStringIdGenerator;

        mutable std::unordered_map<_unique_id, _unique_id> idMap;

    private:
        EntitySystem* const ecsRef;

        std::unordered_map<_unique_id, void*> componentStorageMap;
        std::unordered_map<_unique_id, std::function<void(Entity*)>> componentDeleteMap;
        std::unordered_map<_unique_id, std::function<void(Archive&, const Entity*)>> componentSerializeMap;
        std::unordered_map<_unique_id, std::string> componentTypeNameMap;  // Maps component ID to type name
        std::unordered_map<std::string, std::function<void(const UnserializedObject&, EntityRef)>> componentDeserializeMap;
        std::unordered_map<std::string, std::function<void(EntityRef)>> componentDetachMap;
        std::unordered_map<_unique_id, void*> groupStorageMap;
        std::unordered_map<_unique_id, std::unordered_map<intptr_t, std::function<void(const std::any&)>>> eventStorageMap;
        std::unordered_map<std::string, std::unordered_map<intptr_t, std::function<void(const StandardEvent&)>>> standardEventStorageMap;

        // StandardComponent storage: typeName -> owner mapping
        mutable std::unordered_map<std::string, Own<StandardComponent>*> standardComponentStorageMap;

        Serializer systemSerializer;

        std::unordered_map<std::string, std::function<void(Archive&)>> systemSaveCallbacks;
    };

    template<>
    void ComponentRegistry::processEvent(const StandardEvent& event);

    // Todo setting a ref to a component that is not own by another system raises an exception std::map ::at: out of range
    // Todo add a function to check if the component is already in the registry and log an error if it is not
    template <class Type>
    struct Ref
    {
        // Take an unique id only to have the same signature as Own object
        Ref() { LOG_THIS_MEMBER("Ref"); }

        Ref(Own<Type> *ref) : ref(ref) { LOG_THIS_MEMBER("Ref"); }

        // Todo maybe remove the virtual destructor as the only thing that inherit Ref is Own
        // And it only inherits it to be stored in the registry.
        virtual ~Ref() { LOG_THIS_MEMBER("Ref"); }

        void setRegistry(ComponentRegistry* registry)
        {
            LOG_THIS_MEMBER("Ref");

            if (not registry)
            {
                LOG_ERROR("ECS", "Cannot set a null registry");
                return;
            }

            // Single combined lookup: avoids hasTypeId (find 1) + retrieve→getTypeId (find 2)
            ref = registry->tryRetrieve<Type>();
            if (not ref)
            {
                LOG_WARNING("ECS", "Component [" << typeid(Type).name() << "] is not registered in the ECS, attaching it to the default flag system instead");
                LOG_WARNING("ECS", "This is a costly operation to do during runtime, you should register the component in the ECS using registerFlagComponent<Type>()");

                registry->registerFlagComponent<Type>();
                ref = registry->retrieve<Type>();
            }
        }

        template <typename... Args>
        inline Type* internalCreateComponent(Entity* entity, Args&&... args)
        {
            LOG_THIS_MEMBER("Ref");

            return ref->internalCreateComponent(entity, std::forward<Args>(args)...);
        }

        inline void internalRemoveComponent(Entity* entity)
        {
            LOG_THIS_MEMBER("Ref");

            ref->internalRemoveComponent(entity);
        }

        inline typename ComponentSet<Type>::ComponentSetList view() const
        {
            LOG_THIS_MEMBER("Ref");

            return ref->view();
        }

        inline _unique_id getId() const
        {
            return ref->getId();
        }

        Own<Type> *ref;
    };

    template <class Type>
    struct Own : public Ref<Type>
    {
        Own() : Ref<Type>(this)
        {
            LOG_THIS_MEMBER("Own");
        }

        virtual ~Own() { LOG_THIS_MEMBER("Own"); }

        /**
         * @brief Add this owner object to the registry.
         *
         * @param registry The registry where to add the owner object.
         */
        void setRegistry(ComponentRegistry* registry)
        {
            LOG_THIS_MEMBER("Own");

            LOG_INFO("Own", "Type: " << typeid(Type).name() << " get the id: " << registry->getTypeId<Type>());

            // Store a pointer to this owner object in the registry
            registry->store<Type>(this);
        }

        /**
         * @brief Remove this owner object of the registry.
         *
         * @param registry The registry where to delete the owner object.
         */
        void unsetRegistry(ComponentRegistry* registry)
        {
            LOG_THIS_MEMBER("Own");

            LOG_INFO("Own", "Type: " << typeid(Type).name() << " as the id: " << registry->getTypeId<Type>());

            // Store a pointer to this owner object in the registry
            registry->unstore<Type>(this);
        }

        /**
         * @brief Create a new component of this type in the underlaying sparse set.
         *
         * @tparam Args Types of the arguments to pass to the constructor of the component.
         *
         * @param entity The entity to attach the new component to.
         * @param args Arguments to pass to the constructor of the component.
         *
         * @return Type* A pointer to the newly created component.
         */
        template <typename... Args>
        inline Type* internalCreateComponent(Entity* entity, Args&&... args)
        {
            LOG_THIS_MEMBER("Own");

            // Todo check if the entity already posses the component and just remplace it instead of creating a whole new component (rn attaching an already existing comp twice crashes, it appeares twice in the comp list)

            // Create a new component and store it in a sparse set along with the entity id using it
            auto comp = components.addComponent(entity, std::forward<Args>(args)...);

            entity->componentList.insert(_componentId);
            entity->pendingComponents[_componentId] = comp;

            // Call the on component creation callbacks to register the component in potential groups
            for (const auto& callback : onComponentCreation)
                callback.second(entity);

            return comp;
        }

        /**
         * @brief Remove a component of this type from the underlaying sparse set.
         *
         * @param entity The entity to remove the component from.
         */
        inline void internalRemoveComponent(Entity* entity)
        {
            LOG_THIS_MEMBER("Own");

            // Call the on component deletion callbacks to remove the component from potential groups
            for (const auto& callback : onComponentDeletion)
                callback.second(entity);

            // Erase the component from the entity
            auto it = std::find(entity->componentList.begin(), entity->componentList.end(), _componentId);

            if (it != entity->componentList.end())
                entity->componentList.erase(it);

            entity->pendingComponents.erase(_componentId);

            // Remove the component from the sparse set
            if (components.has(entity->id))
                components.removeComponent(entity);
        }

        /**
         * @brief Get the component of an entity from the underlaying sparse set.
         *
         * @param id The id of the entity that has the component.
         *
         * @return A pointer to the component.
         */
        inline Type* getComponent(_unique_id id) const
        {
            return components.atEntity(id);
        }

        inline typename ComponentSet<Type>::ComponentSetList view() const
        {
            LOG_THIS_MEMBER("Own");

            return components.viewComponents();
        }

        /**
         * @brief Get the id of the component.
         *
         * @return _unique_id the id of the component.
         */
        inline _unique_id getId() const
        {
            return _componentId;
        }

        ComponentSet<Type> components;

        std::map<_unique_id, void(*)(EntityRef)> onComponentCreation;
        std::map<_unique_id, void(*)(EntityRef)> onComponentDeletion;

        _unique_id _componentId = 0;
    };

    template <typename Comp>
    struct CompRef
    {
        CompRef() : initialized(false), component(nullptr), entityId(0), ecsRef(nullptr) {}

        CompRef(Comp* component, _unique_id id, const EntitySystem* ecs, bool initialized = true) : initialized(initialized), component(component), entityId(id), ecsRef(ecs) {}

        CompRef(const CompRef& rhs)
        {
            (*this) = rhs;
        }

        void operator=(const CompRef& rhs);

        // Todo always check if the component was not initialized in between calls to make sure to update the correct one
        Comp* operator->();

        Comp* operator->() const;

        operator Comp*();

        inline bool empty() const { return component == nullptr; }

        Entity* getEntity() const;

        bool initialized;
        Comp* component;
        _unique_id entityId;
        const EntitySystem* ecsRef;
    };

    template <>
    struct CompRef<StandardComponent>
    {
        CompRef() : compName(""), initialized(false), component(nullptr), entityId(0), ecsRef(nullptr) {}

        CompRef(StandardComponent* component, _unique_id id, const EntitySystem* ecs, bool initialized = true, const std::string& compName = "") :
            compName(compName), initialized(initialized), component(component), entityId(id), ecsRef(ecs) {}

        CompRef(const CompRef& rhs)
        {
            (*this) = rhs;
        }

        void operator=(const CompRef& rhs);

        // Todo always check if the component was not initialized in between calls to make sure to update the correct one
        StandardComponent* operator->();

        operator StandardComponent*();

        inline bool empty() const { return component == nullptr; }

        Entity* getEntity() const;

        std::string compName;
        bool initialized;
        StandardComponent* component;
        _unique_id entityId;
        const EntitySystem* ecsRef;
    };

    // ============================================================================
    // Template Specializations for StandardComponent
    // ============================================================================

    /**
     * @brief Specialization of Ref for StandardComponent
     *
     * This specialization can reference StandardComponents by typeName
     */
    template <>
    struct Ref<StandardComponent>
    {
        Ref() : ref(nullptr)
        {
            LOG_THIS_MEMBER("Ref<StandardComponent>");
        }

        Ref(Own<StandardComponent>* ref) : ref(ref)
        {
            LOG_THIS_MEMBER("Ref<StandardComponent>");
        }

        Ref(const std::string& typeName) : ref(nullptr), typeName(typeName)
        {
            LOG_THIS_MEMBER("Ref<StandardComponent>");
        }

        Ref(Own<StandardComponent>* ref, const std::string& typeName) : ref(ref), typeName(typeName)
        {
            LOG_THIS_MEMBER("Ref<StandardComponent>");
        }

        virtual ~Ref()
        {
            LOG_THIS_MEMBER("Ref<StandardComponent>");
        }

        void setTypeName(const std::string& name)
        {
            typeName = name;
        }

        void setRegistry(ComponentRegistry* registry)
        {
            LOG_THIS_MEMBER("Ref<StandardComponent>");

            if (not registry)
            {
                LOG_ERROR("ECS", "Cannot set a null registry");
                return;
            }

            if (typeName.empty())
            {
                LOG_ERROR("ECS", "Cannot retrieve an empty type name in registry");
                return;
            }
            else
            {
                ref = registry->retrieveStandardComponent(typeName);

                if (!ref)
                {
                    LOG_ERROR("ECS", "StandardComponent with typeName '" << typeName << "' not registered");
                }
            }
        }

        template <typename... Args>
        inline StandardComponent* internalCreateComponent(Entity* entity, Args&&... args);

        inline void internalRemoveComponent(Entity* entity);

        inline typename ComponentSet<StandardComponent>::ComponentSetList view() const;

        inline _unique_id getId() const;

        const std::string& getTypeName() const
        {
            return typeName;
        }

        Own<StandardComponent>* ref;

    private:
        std::string typeName;
    };

    /**
     * @brief Specialization of Own for StandardComponent
     *
     * This specialization stores StandardComponents by their typeName string
     * instead of using the C++ template type system.
     */
    template <>
    struct Own<StandardComponent> : public Ref<StandardComponent>
    {
        // Own() : Ref<StandardComponent>(this)
        // {
        //     LOG_THIS_MEMBER("Own<StandardComponent>");
        // }

        Own(const std::string& typeName) : Ref<StandardComponent>(this, typeName), typeName(typeName)
        {
            LOG_THIS_MEMBER("Own<StandardComponent>");
        }

        virtual ~Own()
        {
            LOG_THIS_MEMBER("Own<StandardComponent>");
        }

        /**
         * @brief Set the type name for this StandardComponent owner
         */
        inline void setTypeName(const std::string& name) { typeName = name; }

        inline void setDefaultValue(const ElementMap& map) { defaultValues = map; }

        /**
         * @brief Register this owner in the registry with string-based storage
         */
        void setRegistry(ComponentRegistry* registry)
        {
            LOG_THIS_MEMBER("Own<StandardComponent>");

            if (typeName.empty())
            {
                LOG_ERROR("Own<StandardComponent>", "No typeName set, cannot store an unnamed standard component owner");
            }
            else
            {
                LOG_INFO("Own<StandardComponent>", "Registering StandardComponent with typeName: " << typeName);
                registry->storeStandardComponent(typeName, this);
            }
        }

        /**
         * @brief Unregister this owner from the registry
         */
        void unsetRegistry(ComponentRegistry* registry)
        {
            LOG_THIS_MEMBER("Own<StandardComponent>");

            if (typeName.empty())
            {
                LOG_ERROR("Own<StandardComponent>", "No typeName set, cannot unstore an unnamed standard component owner");
            }
            else
            {
                LOG_INFO("Own<StandardComponent>", "Unregistering StandardComponent with typeName: " << typeName);
                registry->unstoreStandardComponent(typeName);
            }
        }

        template <typename... Args>
        StandardComponent* internalCreateComponent(Entity* entity, Args&&... args)
        {
            LOG_THIS_MEMBER("Own<StandardComponent>");

            auto comp = components.addComponent(entity, typeName, std::forward<Args>(args)...);

            // A default fills a key the component was not given: a value passed at the attach wins
            for (const auto& [key, value] : defaultValues)
            {
                if (not comp->has(key))
                    comp->set(key, value);
            }

            entity->componentList.insert(_componentId);
            entity->pendingComponents[_componentId] = comp;

            for (const auto& callback : onComponentCreation)
                callback.second(entity);

            return comp;
        }

        inline void internalRemoveComponent(Entity* entity)
        {
            LOG_THIS_MEMBER("Own<StandardComponent>");

            for (const auto& callback : onComponentDeletion)
                callback.second(entity);

            auto it = std::find(entity->componentList.begin(), entity->componentList.end(), _componentId);

            if (it != entity->componentList.end())
                entity->componentList.erase(it);

            entity->pendingComponents.erase(_componentId);

            if (components.has(entity->id))
                components.removeComponent(entity);
        }

        inline StandardComponent* getComponent(_unique_id id) const
        {
            return components.atEntity(id);
        }

        inline typename ComponentSet<StandardComponent>::ComponentSetList view() const
        {
            LOG_THIS_MEMBER("Own<StandardComponent>");
            return components.viewComponents();
        }

        inline _unique_id getId() const
        {
            return _componentId;
        }

        const std::string& getTypeName() const
        {
            return typeName;
        }

        ComponentSet<StandardComponent> components;

        ElementMap defaultValues;

        std::map<_unique_id, void(*)(EntityRef)> onComponentCreation;
        std::map<_unique_id, void(*)(EntityRef)> onComponentDeletion;

        _unique_id _componentId = 0;

    private:
        std::string typeName;
    };

    // ============================================================================
    // Ref<StandardComponent> method implementations (defined after Own<StandardComponent>)
    // ============================================================================

    template <typename... Args>
    inline StandardComponent* Ref<StandardComponent>::internalCreateComponent(Entity* entity, Args&&... args)
    {
        LOG_THIS_MEMBER("Ref<StandardComponent>");
        return ref->internalCreateComponent(entity, std::forward<Args>(args)...);
    }

    inline void Ref<StandardComponent>::internalRemoveComponent(Entity* entity)
    {
        LOG_THIS_MEMBER("Ref<StandardComponent>");
        ref->internalRemoveComponent(entity);
    }

    inline typename ComponentSet<StandardComponent>::ComponentSetList Ref<StandardComponent>::view() const
    {
        LOG_THIS_MEMBER("Ref<StandardComponent>");
        return ref->view();
    }

    inline _unique_id Ref<StandardComponent>::getId() const
    {
        return ref->getId();
    }
}