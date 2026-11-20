#include "stdafx.h"

#include "StrokeRect2DObject.generated.h"

#include <sstream>

#include "Compiler/ecsserialization.h"
#include "ECS/entitysystem.h"

namespace pg
{

bool attachStrokeRect2DObject(VM* vm, EntitySystem* ecs, Entity* entity, int argCount, Value* args)
{
    constant::Vector4D colors = {255.0f, 255.0f, 255.0f, 255.0f};
    float strokeWidth = 1.0f;
    float gap = 0.0f;
    bool doubled = false;
    float cornerRadius = 0.0f;

    // Process key-value pairs
    for (int i = 0; i < argCount; i += 2)
    {
        if (i + 1 >= argCount)
            break;

        if (not IS_STRING(args[i]))
        {
            LOG_ERROR("ECS Serialization", "attachComp expects string keys for properties");
            continue;
        }

        auto key = vm->asString(args[i]);

        if (key == "colors")
            colors = detail::extractVector4DArg(vm, args, i + 1, colors);
        else if (key == "strokeWidth")
            strokeWidth = detail::extractFloatArg(args, i + 1);
        else if (key == "gap")
            gap = detail::extractFloatArg(args, i + 1);
        else if (key == "doubled")
            doubled = detail::extractBoolArg(args, i + 1);
        else if (key == "cornerRadius")
            cornerRadius = detail::extractFloatArg(args, i + 1);
    }

    // Build StrokeRect2DObject with the parsed parameters, then attach it
    StrokeRect2DObject comp;

    comp.setColors(colors);
    comp.setStrokeWidth(strokeWidth);
    comp.setGap(gap);
    comp.setDoubled(doubled);
    comp.setCornerRadius(cornerRadius);

    ecs->_attach<StrokeRect2DObject>(entity, comp);

    LOG_INFO("ECS Serialization", "Attached StrokeRect2DObject to entity " << entity->id);

    return true;
}

// Register the StrokeRect2DObject component attach handler
REGISTER_COMPONENT_ATTACH_HANDLER(StrokeRect2DObject, attachStrokeRect2DObject);

} // namespace pg

// ============================================================================
// Component Proxy Metadata Registration (Zero-Copy System)
// ============================================================================

namespace pg
{

struct StrokeRect2DObjectProxyMetadataRegistrar
{
    StrokeRect2DObjectProxyMetadataRegistrar()
    {
        pg::ComponentProxyMetadata metadata;
        metadata.componentTypeName = "StrokeRect2DObject";

        metadata.retriever = [](EntitySystem* ecs, _unique_id entityId) -> void* {
            return ecs->getComponent<StrokeRect2DObject>(entityId);
        };

        // Property: colors
        metadata.addProperty(PropertyMetadata{
            "colors",
            pg::PropertyType::Vector4D,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                // Convert Vector4D to table
                Value tableValue = vm->createTable();
                ObjInstance* table = vm->asInstance(tableValue);

                auto vec = c->getColors();

                table->setField("x", makeFloatValue(vec.x), vm, true);
                table->setField("y", makeFloatValue(vec.y), vm, true);
                table->setField("z", makeFloatValue(vec.z), vm, true);
                table->setField("w", makeFloatValue(vec.w), vm, true);

                return tableValue;
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                // Convert table or vector to Vector4D
                if (IS_INSTANCE(val))
                {
                    ObjInstance* table = vm->asInstance(val);

                    float x = static_cast<float>(AS_DOUBLE(table->getField("x")));
                    float y = static_cast<float>(AS_DOUBLE(table->getField("y")));
                    float z = static_cast<float>(AS_DOUBLE(table->getField("z")));
                    float w = static_cast<float>(AS_DOUBLE(table->getField("w")));

                    c->setColors(constant::Vector4D(x, y, z, w));
                }
                else if (IS_VECTOR(val))
                {
                    ObjVector* vec = vm->asVector(val);

                    float x = vec->fields.size() > 0 ? static_cast<float>(AS_DOUBLE(vec->fields[0])) : 0.0f;
                    float y = vec->fields.size() > 1 ? static_cast<float>(AS_DOUBLE(vec->fields[1])) : 0.0f;
                    float z = vec->fields.size() > 2 ? static_cast<float>(AS_DOUBLE(vec->fields[2])) : 0.0f;
                    float w = vec->fields.size() > 3 ? static_cast<float>(AS_DOUBLE(vec->fields[3])) : 0.0f;

                    c->setColors(constant::Vector4D(x, y, z, w));
                }
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                auto vec = c->getColors();
                return std::to_string(vec.x) + "," + std::to_string(vec.y) + "," + std::to_string(vec.z) + "," + std::to_string(vec.w);
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                // Parse comma-separated "x,y,z,w"
                float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;

                std::istringstream ss(val);
                std::string tok;
                if (std::getline(ss, tok, ','))
                    x = std::stof(tok);
                if (std::getline(ss, tok, ','))
                    y = std::stof(tok);
                if (std::getline(ss, tok, ','))
                    z = std::stof(tok);
                if (std::getline(ss, tok, ','))
                    w = std::stof(tok);

                c->setColors(constant::Vector4D(x, y, z, w));
            }
        });

        // Property: strokeWidth
        metadata.addProperty(PropertyMetadata{
            "strokeWidth",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getStrokeWidth());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setStrokeWidth(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                return std::to_string(c->getStrokeWidth());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                c->setStrokeWidth(std::stof(val));
            }
        });

        // Property: gap
        metadata.addProperty(PropertyMetadata{
            "gap",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getGap());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setGap(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                return std::to_string(c->getGap());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                c->setGap(std::stof(val));
            }
        });

        // Property: doubled
        metadata.addProperty(PropertyMetadata{
            "doubled",
            pg::PropertyType::Bool,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeBoolValue(c->getDoubled());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                c->setDoubled(AS_BOOL(val));
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                return std::to_string(c->getDoubled());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                c->setDoubled(val == "true" or val == "1");
            }
        });

        // Property: cornerRadius
        metadata.addProperty(PropertyMetadata{
            "cornerRadius",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getCornerRadius());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setCornerRadius(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                return std::to_string(c->getCornerRadius());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<StrokeRect2DObject*>(comp);
                c->setCornerRadius(std::stof(val));
            }
        });

        pg::ComponentProxyRegistry::instance().registerMetadata(metadata);
        LOG_INFO("ComponentProxy", "Registered proxy metadata for StrokeRect2DObject");
    }
};

static StrokeRect2DObjectProxyMetadataRegistrar s_strokeRect2DObjectProxyMetadataRegistrar;

} // namespace pg

// Initialization function referenced from .generated.h
// This ensures this .serialization.cpp is linked and static initializers run
extern "C" void __init_StrokeRect2DObject_registration() {
    // Being called is enough to force linking
}
