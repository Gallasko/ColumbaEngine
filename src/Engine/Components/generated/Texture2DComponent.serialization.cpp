#include "stdafx.h"

#include "Texture2DComponent.generated.h"

#include <sstream>

#include "Compiler/ecsserialization.h"
#include "ECS/entitysystem.h"

namespace pg
{

bool attachTexture2DComponent(VM* vm, EntitySystem* ecs, Entity* entity, int argCount, Value* args)
{
    std::string textureName = "";
    float opacity = 1.0f;
    constant::Vector3D overlappingColor = {0.0f, 0.0f, 0.0f};
    float overlappingColorRatio = 0.0f;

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

        if (key == "textureName")
            textureName = detail::extractStringArg(vm, args, i + 1);
        else if (key == "opacity")
            opacity = detail::extractFloatArg(args, i + 1);
        else if (key == "overlappingColorRatio")
            overlappingColorRatio = detail::extractFloatArg(args, i + 1);
    }

    // Build Texture2DComponent with the parsed parameters, then attach it
    Texture2DComponent comp;

    comp.setTextureName(textureName);
    comp.setOpacity(opacity);
    comp.setOverlappingColor(overlappingColor);
    comp.setOverlappingColorRatio(overlappingColorRatio);

    ecs->_attach<Texture2DComponent>(entity, comp);

    LOG_INFO("ECS Serialization", "Attached Texture2DComponent to entity " << entity->id);

    return true;
}

// Register the Texture2D component attach handler
REGISTER_COMPONENT_ATTACH_HANDLER(Texture2D, attachTexture2DComponent);

} // namespace pg

// ============================================================================
// Component Proxy Metadata Registration (Zero-Copy System)
// ============================================================================

namespace pg
{

struct Texture2DComponentProxyMetadataRegistrar
{
    Texture2DComponentProxyMetadataRegistrar()
    {
        pg::ComponentProxyMetadata metadata;
        metadata.componentTypeName = "Texture2DComponent";

        metadata.retriever = [](EntitySystem* ecs, _unique_id entityId) -> void* {
            return ecs->getComponent<Texture2DComponent>(entityId);
        };

        // Property: textureName
        metadata.addProperty(PropertyMetadata{
            "textureName",
            pg::PropertyType::String,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<Texture2DComponent*>(comp);
                return vm->createString(c->getTextureName());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                c->setTextureName(vm->asString(val));
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<Texture2DComponent*>(comp);
                return c->getTextureName();
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                c->setTextureName(val);
            }
        });

        // Property: opacity
        metadata.addProperty(PropertyMetadata{
            "opacity",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<Texture2DComponent*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getOpacity());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setOpacity(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<Texture2DComponent*>(comp);
                return std::to_string(c->getOpacity());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                c->setOpacity(std::stof(val));
            }
        });

        // Property: overlappingColor
        metadata.addProperty(PropertyMetadata{
            "overlappingColor",
            pg::PropertyType::Vector3D,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<Texture2DComponent*>(comp);
                // Convert Vector3D to table
                Value tableValue = vm->createTable();
                ObjInstance* table = vm->asInstance(tableValue);

                auto vec = c->getOverlappingColor();

                table->setField("x", makeFloatValue(vec.x), vm, true);
                table->setField("y", makeFloatValue(vec.y), vm, true);
                table->setField("z", makeFloatValue(vec.z), vm, true);

                return tableValue;
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                // Convert table or vector to Vector3D
                if (IS_INSTANCE(val))
                {
                    ObjInstance* table = vm->asInstance(val);

                    float x = static_cast<float>(AS_DOUBLE(table->getField("x")));
                    float y = static_cast<float>(AS_DOUBLE(table->getField("y")));
                    float z = static_cast<float>(AS_DOUBLE(table->getField("z")));

                    c->setOverlappingColor(constant::Vector3D(x, y, z));
                }
                else if (IS_VECTOR(val))
                {
                    ObjVector* vec = vm->asVector(val);

                    float x = vec->fields.size() > 0 ? static_cast<float>(AS_DOUBLE(vec->fields[0])) : 0.0f;
                    float y = vec->fields.size() > 1 ? static_cast<float>(AS_DOUBLE(vec->fields[1])) : 0.0f;
                    float z = vec->fields.size() > 2 ? static_cast<float>(AS_DOUBLE(vec->fields[2])) : 0.0f;

                    c->setOverlappingColor(constant::Vector3D(x, y, z));
                }
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<Texture2DComponent*>(comp);
                auto vec = c->getOverlappingColor();
                return std::to_string(vec.x) + "," + std::to_string(vec.y) + "," + std::to_string(vec.z);
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                // Parse comma-separated "x,y,z"
                float x = 0.0f, y = 0.0f, z = 0.0f;

                std::istringstream ss(val);
                std::string tok;
                if (std::getline(ss, tok, ','))
                    x = std::stof(tok);
                if (std::getline(ss, tok, ','))
                    y = std::stof(tok);
                if (std::getline(ss, tok, ','))
                    z = std::stof(tok);

                c->setOverlappingColor(constant::Vector3D(x, y, z));
            }
        });

        // Property: overlappingColorRatio
        metadata.addProperty(PropertyMetadata{
            "overlappingColorRatio",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<Texture2DComponent*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getOverlappingColorRatio());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setOverlappingColorRatio(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<Texture2DComponent*>(comp);
                return std::to_string(c->getOverlappingColorRatio());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<Texture2DComponent*>(comp);
                c->setOverlappingColorRatio(std::stof(val));
            }
        });

        pg::ComponentProxyRegistry::instance().registerMetadata(metadata);
        LOG_INFO("ComponentProxy", "Registered proxy metadata for Texture2DComponent");
    }
};

static Texture2DComponentProxyMetadataRegistrar s_texture2DComponentProxyMetadataRegistrar;

} // namespace pg

// Initialization function referenced from .generated.h
// This ensures this .serialization.cpp is linked and static initializers run
extern "C" void __init_Texture2DComponent_registration() {
    // Being called is enough to force linking
}
