#include "stdafx.h"

#include "TTFText.generated.h"

#include <sstream>

#include "Compiler/ecsserialization.h"
#include "ECS/entitysystem.h"

namespace pg
{

bool attachTTFText(VM* vm, EntitySystem* ecs, Entity* entity, int argCount, Value* args)
{
    std::string text = "";
    float textWidth = 0.0f;
    float textHeight = 0.0f;
    std::string fontPath = "";
    float scale = 1.0f;
    constant::Vector4D colors = {255.0f, 255.0f, 255.0f, 255.0f};
    TextOverflow overflow = TextOverflow::Grow;
    TextAlign align = TextAlign::Left;
    int maxLines = 0;
    float spacing = 0.0f;
    float letterSpacing = 0.0f;
    bool changed = false;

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

        if (key == "text")
            text = detail::extractStringArg(vm, args, i + 1);
        else if (key == "textWidth")
            textWidth = detail::extractFloatArg(args, i + 1);
        else if (key == "textHeight")
            textHeight = detail::extractFloatArg(args, i + 1);
        else if (key == "fontPath")
            fontPath = detail::extractStringArg(vm, args, i + 1);
        else if (key == "scale")
            scale = detail::extractFloatArg(args, i + 1);
        else if (key == "colors")
            colors = detail::extractVector4DArg(vm, args, i + 1, colors);
        else if (key == "overflow")
        {
            if (IS_STRING(args[i + 1]))
            {
                auto overflowEnumIt = stringToTextOverflow.find(vm->asString(args[i + 1]));
                if (overflowEnumIt != stringToTextOverflow.end())
                    overflow = overflowEnumIt->second;
            }
        }
        else if (key == "align")
        {
            if (IS_STRING(args[i + 1]))
            {
                auto alignEnumIt = stringToTextAlign.find(vm->asString(args[i + 1]));
                if (alignEnumIt != stringToTextAlign.end())
                    align = alignEnumIt->second;
            }
        }
        else if (key == "maxLines")
            maxLines = detail::extractIntArg(args, i + 1);
        else if (key == "spacing")
            spacing = detail::extractFloatArg(args, i + 1);
        else if (key == "letterSpacing")
            letterSpacing = detail::extractFloatArg(args, i + 1);
        else if (key == "changed")
            changed = detail::extractBoolArg(args, i + 1);
    }

    // Build TTFText with the parsed parameters, then attach it
    TTFText comp;

    comp.setText(text);
    comp.textWidth = textWidth;
    comp.textHeight = textHeight;
    comp.setFontPath(fontPath);
    comp.setScale(scale);
    comp.setColors(colors);
    comp.setOverflow(overflow);
    comp.setAlign(align);
    comp.setMaxLines(maxLines);
    comp.setSpacing(spacing);
    comp.setLetterSpacing(letterSpacing);
    comp.changed = changed;

    ecs->_attach<TTFText>(entity, comp);

    LOG_INFO("ECS Serialization", "Attached TTFText to entity " << entity->id);

    return true;
}

// Register the TTFText component attach handler
REGISTER_COMPONENT_ATTACH_HANDLER(TTFText, attachTTFText);

} // namespace pg

// ============================================================================
// Component Proxy Metadata Registration (Zero-Copy System)
// ============================================================================

namespace pg
{

struct TTFTextProxyMetadataRegistrar
{
    TTFTextProxyMetadataRegistrar()
    {
        pg::ComponentProxyMetadata metadata;
        metadata.componentTypeName = "TTFText";

        metadata.retriever = [](EntitySystem* ecs, _unique_id entityId) -> void* {
            return ecs->getComponent<TTFText>(entityId);
        };

        // Property: text
        metadata.addProperty(PropertyMetadata{
            "text",
            pg::PropertyType::String,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                return vm->createString(c->getText());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setText(vm->asString(val));
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return c->getText();
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setText(val);
            }
        });

        // Property: fontPath
        metadata.addProperty(PropertyMetadata{
            "fontPath",
            pg::PropertyType::String,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                return vm->createString(c->getFontPath());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setFontPath(vm->asString(val));
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return c->getFontPath();
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setFontPath(val);
            }
        });

        // Property: scale
        metadata.addProperty(PropertyMetadata{
            "scale",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getScale());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setScale(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return std::to_string(c->getScale());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setScale(std::stof(val));
            }
        });

        // Property: colors
        metadata.addProperty(PropertyMetadata{
            "colors",
            pg::PropertyType::Vector4D,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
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
                auto* c = static_cast<TTFText*>(comp);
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
                auto* c = static_cast<TTFText*>(comp);
                auto vec = c->getColors();
                return std::to_string(vec.x) + "," + std::to_string(vec.y) + "," + std::to_string(vec.z) + "," + std::to_string(vec.w);
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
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

        // Property: overflow
        metadata.addProperty(PropertyMetadata{
            "overflow",
            pg::PropertyType::String,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm;
                return vm->createString(textOverflowToString.at(c->getOverflow()));
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                auto enumIt = stringToTextOverflow.find(vm->asString(val));
                if (enumIt != stringToTextOverflow.end())
                    c->setOverflow(enumIt->second);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return textOverflowToString.at(c->getOverflow());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                auto enumIt = stringToTextOverflow.find(val);
                if (enumIt != stringToTextOverflow.end())
                    c->setOverflow(enumIt->second);
            }
        });

        // Property: align
        metadata.addProperty(PropertyMetadata{
            "align",
            pg::PropertyType::String,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm;
                return vm->createString(textAlignToString.at(c->getAlign()));
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                auto enumIt = stringToTextAlign.find(vm->asString(val));
                if (enumIt != stringToTextAlign.end())
                    c->setAlign(enumIt->second);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return textAlignToString.at(c->getAlign());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                auto enumIt = stringToTextAlign.find(val);
                if (enumIt != stringToTextAlign.end())
                    c->setAlign(enumIt->second);
            }
        });

        // Property: maxLines
        metadata.addProperty(PropertyMetadata{
            "maxLines",
            pg::PropertyType::Int,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeIntValue(c->getMaxLines());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                c->setMaxLines(static_cast<int>(AS_INT(val)));
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return std::to_string(c->getMaxLines());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setMaxLines(std::stoi(val));
            }
        });

        // Property: spacing
        metadata.addProperty(PropertyMetadata{
            "spacing",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getSpacing());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setSpacing(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return std::to_string(c->getSpacing());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setSpacing(std::stof(val));
            }
        });

        // Property: letterSpacing
        metadata.addProperty(PropertyMetadata{
            "letterSpacing",
            pg::PropertyType::Float,
            true,
            [](void* comp, VM* vm) -> Value {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                return makeFloatValue(c->getLetterSpacing());
            },
            [](void* comp, VM* vm, Value val) {
                auto* c = static_cast<TTFText*>(comp);
                (void)vm; // Suppress unused parameter warning
                float v = IS_DOUBLE(val) ? static_cast<float>(AS_DOUBLE(val)) : static_cast<float>(AS_INT(val));
                c->setLetterSpacing(v);
            },
            [](void* comp) -> std::string {
                auto* c = static_cast<TTFText*>(comp);
                return std::to_string(c->getLetterSpacing());
            },
            [](void* comp, const std::string& val) {
                auto* c = static_cast<TTFText*>(comp);
                c->setLetterSpacing(std::stof(val));
            }
        });

        pg::ComponentProxyRegistry::instance().registerMetadata(metadata);
        LOG_INFO("ComponentProxy", "Registered proxy metadata for TTFText");
    }
};

static TTFTextProxyMetadataRegistrar s_tTFTextProxyMetadataRegistrar;

} // namespace pg

// Initialization function referenced from .generated.h
// This ensures this .serialization.cpp is linked and static initializers run
extern "C" void __init_TTFText_registration() {
    // Being called is enough to force linking
}
