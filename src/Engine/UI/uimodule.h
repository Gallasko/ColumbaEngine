#pragma once

#include "Compiler/native_module.h"
#include "ECS/entitysystem.h"
#include "Compiler/vm.h"
#include "Compiler/ecsserialization.h"
#include "UI/ttftext.h"
#include "UI/prefab.h"
#include "UI/prefabbuilder.h"
#include "UI/prefabfactory.h"
#include "UI/prefabloader.h"

#include <fstream>

namespace pg
{
    /**
     * UI Module
     * Provides functions for creating UI elements like text, buttons, and panels
     */
    class UIModule : public NativeModule
    {
        // The kinds that draw a text, and the nodes of them (anywhere in the tree) that name no font get "default"
        static void giveDefaultFont(NodeSpec& node)
        {
            if ((node.kind == "Text" or node.kind == "TTFText" or node.kind == "TitleBar" or node.kind == "Button") and node.props.find("font") == node.props.end())
                node.props["font"] = std::string("default");

            for (auto& child : node.children)
                giveDefaultFont(child);
        }

    public:
        // What each function takes and gives (native_spec.h). Each creates entities, changes the text
        // system or gives entity tables, whose components are proxies of the ECS's own (two tables of one
        // entity share their fields): RunsScripts
        // The tree is read into the engine's own nodes, nothing of it is kept
        static inline const NativeSpec buildTreeSpec{"{any}", {Param("{any}").named("table")}, RunsScripts};
        // none when the root has no Prefab or no node has the name
        static inline const NativeSpec findSpec{"{any}?", {Param("{any}").named("root"), Param("string").named("name")}, RunsScripts};
        // The size is an int above 0, a float raises
        static inline const NativeSpec loadFontSpec{"none", {Param("string").named("path"), Param("string").named("name")}, RunsScripts};
        static inline const NativeSpec loadFontSized{"none", {Param("string").named("path"), Param("string").named("name"), Param("int").named("size")}, RunsScripts};
        // fontPath, text, x, y, then the scale, then r, g, b, a; a colour is read only when all four are given
        static inline const NativeSpec createTextSpec{"{any}", {Param("string").named("font"), Param("string").named("text"), Param("int|float").named("x"), Param("int|float").named("y")}, RunsScripts};
        static inline const NativeSpec createTextScaled{"{any}", {Param("string").named("font"), Param("string").named("text"), Param("int|float").named("x"), Param("int|float").named("y"), Param("int|float").named("scale")}, RunsScripts};
        static inline const NativeSpec createTextColoured{"{any}", {Param("string").named("font"), Param("string").named("text"), Param("int|float").named("x"), Param("int|float").named("y"), Param("int|float").named("scale"), Param("int|float").named("r"), Param("int|float").named("g"), Param("int|float").named("b"), Param("int|float").named("a")}, RunsScripts};

        UIModule(EntitySystem* ecsRef)
        {
            auto ecsRefCopy = ecsRef;

            /**
             * buildTree(table)
             * Builds a widget tree from a table, in the same format as a UI .yaml file:
             *   {kind: "Panel", name: "palette", x: 20, y: 30, children: [{kind: "Button", name: "save", text: "Save"}]}
             *
             * @param table - The root node: kind, name, props, children (a list of nodes), anchors, flow...
             * @returns The root's entity table; call ui.find(root, name) to get a named node
             *
             * A malformed tree (a node with no kind or an unknown kind, a child that is not a table...) raises
             * an error that gives the path of each invalid node (such as tree.children[2]); nothing is built.
             *
             * Errors: the argument is not a table, the tree is malformed, the host has no prefab factories, or it is called in onDelta or onExecute (call it in main.pg or an onEvent handler)
             * See also: find
             */
            addNativeFunction("buildTree", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1 or not IS_INSTANCE(args[0]))
                    throw std::runtime_error("buildTree expects 1 argument: the root node, a table");

                auto registry = ecsRefCopy->getSystem<PrefabFactoryRegistry>();

                if (not registry)
                    throw std::runtime_error("ui.buildTree: the host must create the prefab factories");

                // From onDelta or onExecute the entities would only exist from the next pass: find would not see them.
                // main.pg and the onEvent handlers run alone, and what they make exists at once
                if (ecsRefCopy->isRunning())
                    throw std::runtime_error("ui.buildTree builds at once: call it in main.pg or an onEvent handler, not in onDelta or onExecute");

                auto knownKind = [registry](const std::string& kind) {
                    return registry->hasFactory(kind) or kind == "Layout:Horizontal" or kind == "Layout:Vertical";
                };

                NodeSpec spec;
                std::vector<std::string> errors;

                if (not nodeSpecFromTable(vm, args[0], spec, errors, knownKind))
                {
                    std::string message = "ui.buildTree:";

                    for (const auto& error : errors)
                        message += "\n  " + error;

                    throw std::runtime_error(message);
                }

                // A text given no font draws nothing: it gets the host's "default" one when there is one
                if (auto ttf = ecsRefCopy->getSystem<TTFTextSystem>(); ttf and ttf->hasFont("default"))
                    giveDefaultFont(spec);

                EntityRef root = buildTree(ecsRefCopy, spec);

                if (root.id == 0)
                    throw std::runtime_error("ui.buildTree: the tree could not be built");

                return serializeEntityToTable(vm, ecsRefCopy, root.operator->());
            }, {buildTreeSpec});

            /**
             * find(root, name)
             * Returns the node with the given name anywhere in a tree built by buildTree, or none when no node has that name
             *
             * The entity returned for a node is its innermost one: the text entity of a Text, the prefab
             * entity of a Button.
             *
             * Errors: the root is not a table with an int __entityId field, or the name is not a string
             * See also: buildTree
             */
            addNativeFunction("find", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 2 or not IS_INSTANCE(args[0]) or not IS_STRING(args[1]))
                    throw std::runtime_error("find expects 2 arguments: a tree's root (an entity table) and a name");

                const Value idValue = vm->asInstance(args[0])->getField("__entityId");

                if (not IS_INT(idValue))
                    throw std::runtime_error("find: the root must be an entity table (what buildTree gives)");

                auto root = ecsRefCopy->getEntity(static_cast<_unique_id>(AS_INT(idValue)));

                if (not root or not root->has<Prefab>())
                    return makeNoneValue();

                EntityRef found = root->get<Prefab>()->findEntity(vm->asString(args[1]));

                if (found.id == 0)
                    return makeNoneValue();

                return serializeEntityToTable(vm, ecsRefCopy, found.operator->());
            }, {findSpec});

            /**
             * loadFont(path, name, [size])
             * Registers a font with the text system under a name, so that createText(name, ...) and a TTFText whose fontPath is that name draw with it
             *
             * Building the font prepares a texture while the text system may be reading its fonts, so load it in main.pg or an onEvent handler, not in onDelta or onExecute.
             *
             * @param path - Path to the TTF font file
             * @param name - The name that texts use to refer to the font
             * @param size - (optional) The pixel size at which the glyphs are rasterised, default 48
             *
             * Errors: the path or the name is not a string, the size is not an int above 0, the host has no text system, it is called in onDelta or onExecute, or the file does not exist or is not a font
             * See also: createText
             */
            addNativeFunction("loadFont", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 2 or argCount > 3)
                    throw std::runtime_error("loadFont expects 2 or 3 arguments: path, name, [size]");

                if (not IS_STRING(args[0]) or not IS_STRING(args[1]))
                    throw std::runtime_error("loadFont: path and name must be strings");

                int size = 48;

                if (argCount == 3)
                {
                    if (not IS_INT(args[2]) or AS_INT(args[2]) <= 0)
                        throw std::runtime_error("loadFont: size must be a positive integer");

                    size = static_cast<int>(AS_INT(args[2]));
                }

                auto ttf = ecsRefCopy->getSystem<TTFTextSystem>();

                if (not ttf)
                    throw std::runtime_error("ui.loadFont: no text system: the host must create a TTFTextSystem");

                // Systems run side by side in onDelta and onExecute: the text system may be reading its fonts.
                // main.pg and the onEvent handlers run alone
                if (ecsRefCopy->isRunning())
                    throw std::runtime_error("ui.loadFont loads at once: call it in main.pg or an onEvent handler, not in onDelta or onExecute");

                const std::string path = vm->asString(args[0]);
                const std::string name = vm->asString(args[1]);

                if (not UniversalFileAccessor::exists(path))
                    throw std::runtime_error("ui.loadFont: cannot open " + path);

                ttf->registerFont(path, name, size);

                if (not ttf->hasFont(name))
                    throw std::runtime_error("ui.loadFont: " + path + " is not a font");

                return makeNoneValue();
            }, {loadFontSpec, loadFontSized});

            /**
             * createText(font, text, x, y, [scale], [r, g, b, a])
             * Creates a TTF text element
             *
             * @param font - A font's name: "default", or a name given to loadFont
             * @param text - Text content to display
             * @param x - X position
             * @param y - Y position
             * @param scale - (optional) Text scale, default 1.0
             * @param r,g,b,a - (optional) Color components 0-255, default white (255,255,255,255)
             * @returns The entity table of the new text, with its text component
             *
             * Errors: fewer than 4, 6 to 8, or more than 9 arguments (the colour must be given as all four of r, g, b, a, or not at all), the font or the text is not a string, or x, y, the scale or a colour component is not a number
             * See also: loadFont, buildTree
             */
            addNativeFunction("createText", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 4)
                {
                    throw std::runtime_error("createText expects at least 4 arguments: font, text, x, y");
                }

                // A colour is all of r, g, b, a: a part of one was dropped without a word before
                if (argCount > 5 and argCount != 9)
                {
                    throw std::runtime_error("createText takes 4, 5 or 9 arguments: font, text, x, y, then a scale, then r, g, b, a (" + std::to_string(argCount) + " given)");
                }

                if (!IS_STRING(args[0]))
                {
                    throw std::runtime_error("createText: font must be a string (a font's name)");
                }

                if (!IS_STRING(args[1]))
                {
                    throw std::runtime_error("createText: text must be a string");
                }

                std::string fontPath = vm->asString(args[0]);
                std::string text = vm->asString(args[1]);

                // Get position
                float x = 0.0f, y = 0.0f;

                if (IS_INT(args[2]))
                    x = static_cast<float>(AS_INT(args[2]));
                else if (IS_DOUBLE(args[2]))
                    x = static_cast<float>(AS_DOUBLE(args[2]));
                else
                    throw std::runtime_error("createText: x must be a number");

                if (IS_INT(args[3]))
                    y = static_cast<float>(AS_INT(args[3]));
                else if (IS_DOUBLE(args[3]))
                    y = static_cast<float>(AS_DOUBLE(args[3]));
                else
                    throw std::runtime_error("createText: y must be a number");

                // Optional: scale (default 1.0)
                float scale = 1.0f;
                if (argCount >= 5)
                {
                    if (IS_INT(args[4]))
                        scale = static_cast<float>(AS_INT(args[4]));
                    else if (IS_DOUBLE(args[4]))
                        scale = static_cast<float>(AS_DOUBLE(args[4]));
                    else
                        throw std::runtime_error("createText: scale must be a number");
                }

                // Optional: colors (default white)
                constant::Vector4D colors = {255.0f, 255.0f, 255.0f, 255.0f};

                if (argCount >= 9)
                {
                    // r, g, b, a provided
                    for (int i = 0; i < 4; i++)
                    {
                        float component = 255.0f;
                        if (IS_INT(args[5 + i]))
                            component = static_cast<float>(AS_INT(args[5 + i]));
                        else if (IS_DOUBLE(args[5 + i]))
                            component = static_cast<float>(AS_DOUBLE(args[5 + i]));
                        else
                            throw std::runtime_error("createText: color components must be numbers");

                        colors[i] = component;
                    }
                }

                // Create TTF text entity
                float z = 0.0f; // Default z-order
                auto textEntity = makeTTFText(ecsRefCopy, x, y, z, fontPath, text, scale, colors);

                return serializeEntityToTable(vm, ecsRefCopy, textEntity);
            }, {createTextSpec, createTextScaled, createTextColoured});

            /**
             * updateText(textEntity, newText)
             * Updates the text content of a text entity
             *
             * @param textEntity - Entity table returned from createText
             * @param newText - New text content
             */
            // addNativeFunction("updateText", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
            //     if (argCount != 2)
            //     {
            //         throw std::runtime_error("updateText expects 2 arguments: textEntity, newText");
            //     }

            //     if (!IS_INSTANCE(args[0]))
            //     {
            //         throw std::runtime_error("updateText: first argument must be an entity table");
            //     }

            //     if (!IS_STRING(args[1]))
            //     {
            //         throw std::runtime_error("updateText: newText must be a string");
            //     }

            //     auto instance = vm->asInstance(args[0]);
            //     std::string newText = vm->asString(args[1])->toString();

            //     // Get entity ID from the table
            //     auto idField = instance->fields.find(vm->newString("__entityId"));
            //     if (idField == instance->fields.end() || !IS_INT(idField->second))
            //     {
            //         throw std::runtime_error("updateText: entity table missing __entityId field");
            //     }

            //     _unique_id entityId = static_cast<_unique_id>(AS_INT(idField->second));

            //     // Get the entity
            //     auto entity = ecsRefCopy->getEntity(entityId);
            //     if (!entity)
            //     {
            //         throw std::runtime_error("updateText: entity not found");
            //     }

            //     // Update the text
            //     auto textComp = entity->get<TTFText>();
            //     if (textComp)
            //     {
            //         textComp->setText(newText);
            //     }
            //     else
            //     {
            //         throw std::runtime_error("updateText: entity does not have a TTFText component");
            //     }

            //     return makeIntValue(0);
            // });

            // /**
            //  * setTextColor(textEntity, r, g, b, [a])
            //  * Sets the color of a text entity
            //  *
            //  * @param textEntity - Entity table returned from createText
            //  * @param r,g,b,a - Color components 0-255, alpha optional (default 255)
            //  */
            // addNativeFunction("setTextColor", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
            //     if (argCount < 4)
            //     {
            //         throw std::runtime_error("setTextColor expects at least 4 arguments: textEntity, r, g, b, [a]");
            //     }

            //     if (!IS_INSTANCE(args[0]))
            //     {
            //         throw std::runtime_error("setTextColor: first argument must be an entity table");
            //     }

            //     auto instance = vm->asInstance(args[0]);

            //     // Get color components
            //     constant::Vector4D colors;
            //     for (int i = 0; i < 3; i++)
            //     {
            //         if (IS_INT(args[1 + i]))
            //             colors[i] = static_cast<float>(AS_INT(args[1 + i]));
            //         else if (IS_DOUBLE(args[1 + i]))
            //             colors[i] = static_cast<float>(AS_DOUBLE(args[1 + i]));
            //         else
            //             throw std::runtime_error("setTextColor: color components must be numbers");
            //     }

            //     // Alpha (optional, default 255)
            //     colors[3] = 255.0f;
            //     if (argCount >= 5)
            //     {
            //         if (IS_INT(args[4]))
            //             colors[3] = static_cast<float>(AS_INT(args[4]));
            //         else if (IS_DOUBLE(args[4]))
            //             colors[3] = static_cast<float>(AS_DOUBLE(args[4]));
            //     }

            //     // Get entity ID
            //     auto idField = instance->fields.find(vm->newString("__entityId"));
            //     if (idField == instance->fields.end() || !IS_INT(idField->second))
            //     {
            //         throw std::runtime_error("setTextColor: entity table missing __entityId field");
            //     }

            //     _unique_id entityId = static_cast<_unique_id>(AS_INT(idField->second));

            //     // Get the entity
            //     auto entity = ecsRefCopy->getEntity(entityId);
            //     if (!entity)
            //     {
            //         throw std::runtime_error("setTextColor: entity not found");
            //     }

            //     // Update the color
            //     auto textComp = entity->get<TTFText>();
            //     if (textComp)
            //     {
            //         textComp->setColor(colors);
            //     }
            //     else
            //     {
            //         throw std::runtime_error("setTextColor: entity does not have a TTFText component");
            //     }

            //     return makeIntValue(0);
            // });

            /**
             * setTextPosition(textEntity, x, y)
             * Updates the position of a text entity
             *
             * @param textEntity - Entity table returned from createText
             * @param x - New X position
             * @param y - New Y position
             */
            // addNativeFunction("setTextPosition", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
            //     if (argCount != 3)
            //     {
            //         throw std::runtime_error("setTextPosition expects 3 arguments: textEntity, x, y");
            //     }

            //     if (!IS_INSTANCE(args[0]))
            //     {
            //         throw std::runtime_error("setTextPosition: first argument must be an entity table");
            //     }

            //     auto instance = vm->asInstance(args[0]);

            //     // Get position
            //     float x = 0.0f, y = 0.0f;

            //     if (IS_INT(args[1]))
            //         x = static_cast<float>(AS_INT(args[1]));
            //     else if (IS_DOUBLE(args[1]))
            //         x = static_cast<float>(AS_DOUBLE(args[1]));
            //     else
            //         throw std::runtime_error("setTextPosition: x must be a number");

            //     if (IS_INT(args[2]))
            //         y = static_cast<float>(AS_INT(args[2]));
            //     else if (IS_DOUBLE(args[2]))
            //         y = static_cast<float>(AS_DOUBLE(args[2]));
            //     else
            //         throw std::runtime_error("setTextPosition: y must be a number");

            //     // Get entity ID
            //     auto idField = instance->fields.find(vm->newString("__entityId"));
            //     if (idField == instance->fields.end() || !IS_INT(idField->second))
            //     {
            //         throw std::runtime_error("setTextPosition: entity table missing __entityId field");
            //     }

            //     _unique_id entityId = static_cast<_unique_id>(AS_INT(idField->second));

            //     // Get the entity
            //     auto entity = ecsRefCopy->getEntity(entityId);
            //     if (!entity)
            //     {
            //         throw std::runtime_error("setTextPosition: entity not found");
            //     }

            //     // Update position
            //     auto posComp = entity->get<PositionComponent>();
            //     if (posComp)
            //     {
            //         posComp->setX(x);
            //         posComp->setY(y);
            //     }
            //     else
            //     {
            //         throw std::runtime_error("setTextPosition: entity does not have a PositionComponent");
            //     }

            //     return makeIntValue(0);
            // });
        }
    };
}
