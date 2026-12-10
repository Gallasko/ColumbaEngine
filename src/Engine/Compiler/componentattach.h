#pragma once

#include <string>
#include <unordered_map>

#include "ECS/entitysystem_fwd.h"

#include "logger.h"
#include "script_errors.h"
#include "pgconstant.h"

#include "vm.h"

namespace pg
{
    /**
     * @brief Handler that attaches one component type to an entity from script arguments
     *
     * argCount and args hold what the script passed to attachComp() after the component name, as key / value pairs.
     *
     * @return true if the component was attached
     */
    using ComponentAttachFunc = bool (*)(VM* vm, EntitySystem* ecs, Entity* entity, int argCount, Value* args);

    /**
     * @brief Registry of the components that attachComp() can build with their real C++ type
     *
     * A component name without a handler is attached as a StandardComponent.
     */
    class ComponentAttachRegistry
    {
    public:
        static ComponentAttachRegistry& instance()
        {
            static ComponentAttachRegistry registry;

            return registry;
        }

        void registerHandler(const std::string& componentName, ComponentAttachFunc handler)
        {
            handlers[componentName] = handler;
        }

        /** @return The handler of the component, or nullptr if it has none */
        ComponentAttachFunc findHandler(const std::string& componentName) const
        {
            auto it = handlers.find(componentName);

            if (it == handlers.end())
                return nullptr;

            return it->second;
        }

    private:
        std::unordered_map<std::string, ComponentAttachFunc> handlers;
    };

    namespace detail
    {
        /** @brief Throws when no system owns the script component `name`: attaching it would have no storage */
        void requireOwnedComponent(EntitySystem* ecs, const std::string& name);

        // Argument readers for the attach handlers. The caller checks that index is within the arguments
        inline float extractFloatArg(Value* args, int index = 0)
        {
            if (IS_DOUBLE(args[index]))
                return static_cast<float>(AS_DOUBLE(args[index]));

            if (IS_INT(args[index]))
                return static_cast<float>(AS_INT(args[index]));

            LOG_SCRIPT_ERROR("Component Attach", "Expected float argument at index " << index);

            return 0.0f;
        }

        inline bool extractBoolArg(Value* args, int index = 0)
        {
            if (IS_BOOL(args[index]))
                return AS_BOOL(args[index]);

            LOG_SCRIPT_ERROR("Component Attach", "Expected bool argument at index " << index);

            return false;
        }

        inline int extractIntArg(Value* args, int index = 0)
        {
            if (IS_INT(args[index]))
                return static_cast<int>(AS_INT(args[index]));

            LOG_SCRIPT_ERROR("Component Attach", "Expected int argument at index " << index);

            return 0;
        }

        inline std::string extractStringArg(VM *vm, Value* args, int index = 0)
        {
            if (IS_STRING(args[index]))
                return vm->asString(args[index]);

            LOG_SCRIPT_ERROR("Component Attach", "Expected string argument at index " << index);

            return "";
        }

        /**
         * @brief Read a 3D vector: a vector [x, y, z] or a table {x, y, z}, ints or floats.
         * Anything else logs an error and gives fallback.
         */
        inline constant::Vector3D extractVector3DArg(VM *vm, Value* args, int index, const constant::Vector3D& fallback)
        {
            auto number = [](const Value& value, float& out) {
                if (IS_DOUBLE(value))
                    out = static_cast<float>(AS_DOUBLE(value));
                else if (IS_INT(value))
                    out = static_cast<float>(AS_INT(value));
                else
                    return false;

                return true;
            };

            constant::Vector3D result = fallback;

            bool read = false;

            if (IS_VECTOR(args[index]))
            {
                const auto& fields = vm->asVector(args[index])->fields;

                read = fields.size() == 3 and number(fields[0], result.x) and number(fields[1], result.y) and number(fields[2], result.z);
            }
            else if (IS_INSTANCE(args[index]))
            {
                auto table = vm->asInstance(args[index]);

                read = table->hasField("x") and table->hasField("y") and table->hasField("z") and number(table->getField("x"), result.x) and number(table->getField("y"), result.y) and number(table->getField("z"), result.z);
            }

            if (read)
                return result;

            LOG_SCRIPT_ERROR("Component Attach", "Expected a vector ([x, y, z] or {x, y, z}) at index " << index);

            return fallback;
        }

        /**
         * @brief Read a colour: a vector [r, g, b] or [r, g, b, a], or a table {x, y, z, w} as the proxy setters take.
         * A missing alpha is 255; anything else logs an error and gives fallback.
         */
        inline constant::Vector4D extractVector4DArg(VM *vm, Value* args, int index, const constant::Vector4D& fallback)
        {
            auto number = [](const Value& value, float& out) {
                if (IS_DOUBLE(value))
                    out = static_cast<float>(AS_DOUBLE(value));
                else if (IS_INT(value))
                    out = static_cast<float>(AS_INT(value));
                else
                    return false;

                return true;
            };

            constant::Vector4D result = fallback;
            result.w = 255.0f;

            bool read = false;

            if (IS_VECTOR(args[index]))
            {
                const auto& fields = vm->asVector(args[index])->fields;

                read = (fields.size() == 3 or fields.size() == 4) and number(fields[0], result.x) and number(fields[1], result.y) and number(fields[2], result.z) and (fields.size() == 3 or number(fields[3], result.w));
            }
            else if (IS_INSTANCE(args[index]))
            {
                auto table = vm->asInstance(args[index]);

                read = table->hasField("x") and table->hasField("y") and table->hasField("z") and number(table->getField("x"), result.x) and number(table->getField("y"), result.y) and number(table->getField("z"), result.z) and (not table->hasField("w") or number(table->getField("w"), result.w));
            }

            if (read)
                return result;

            LOG_SCRIPT_ERROR("Component Attach", "Expected a colour ([r, g, b], [r, g, b, a] or {x, y, z, w}) at index " << index);

            return fallback;
        }

        /**
         * @brief Create the attachComp(name, key, value, ...) native bound to one entity
         *
         * @param entity Entity the components get attached to
         * @param ecsRef Entity system owning the entity
         */
        NativeFn createAttachCompFunction(Entity* entity, EntitySystem* ecsRef);
    }

    /**
     * @brief Register the attach handler of a component
     *
     * The handler is called when a script runs attachComp("ComponentName", ...).
     *
     * @code
     * bool attachPositionComponent(VM* vm, EntitySystem* ecs, Entity* entity, int argCount, Value* args)
     * {
     *     float x = 0.0f;
     *
     *     for (int i = 0; i + 1 < argCount; i += 2)
     *     {
     *         if (vm->asString(args[i]) == "x")
     *             x = detail::extractFloatArg(args, i + 1);
     *     }
     *
     *     ecs->_attach<PositionComponent>(entity)->setX(x);
     *
     *     return true;
     * }
     *
     * REGISTER_COMPONENT_ATTACH_HANDLER(Position, attachPositionComponent);
     * @endcode
     */
    #define REGISTER_COMPONENT_ATTACH_HANDLER(ComponentName, HandlerFunc) \
        namespace { \
            struct ComponentName##AttachRegistrar { \
                ComponentName##AttachRegistrar() { \
                    pg::ComponentAttachRegistry::instance() \
                        .registerHandler(#ComponentName, HandlerFunc); \
                } \
            }; \
            static ComponentName##AttachRegistrar ComponentName##_attach_registrar_instance; \
        }
}
