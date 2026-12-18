
#pragma once

#include "Compiler/native_module.h"

#include "ECS/entitysystem.h"

#include "Compiler/vm.h"

#include "texture.h"

#include "Compiler/ecsserialization.h"

namespace pg
{
    /**
     * Texture Module
     * Creates entities that show an image
     */
    class TextureModule : public NativeModule
    {
    public:
        TextureModule(EntitySystem* ecsRef)
        {
            auto ecsRefCopy = ecsRef;

            // createTexture(texture) / createTexture(texture, width) / createTexture(texture, width, height)
            // Creates an entity that shows a texture registered with renderer.loadTexture (or an atlas frame, such as "atlas.3") and returns its entity table
            //
            // The entity's size is 0 x 0 unless it is given, so pass the width and the height to make it visible.
            // Errors: the first argument is not a string, or the width or the height is not an int (a float also raises an error)
            // See also: renderer.loadTexture
            addNativeFunction("createTexture", [ecsRefCopy](VM* vm, int argCount, Value* args) -> Value {
                if (argCount < 1)
                {
                    throw std::runtime_error("createTexture expects at least 1 argument");
                }

                if (argCount > 3)
                {
                    throw std::runtime_error("createTexture expects at most 3 arguments");
                }

                if (!IS_STRING(args[0]))
                {
                    throw std::runtime_error("createTexture expects the first argument to be a string (a texture name)");
                }

                std::string filePath = vm->asString(args[0]);

                int width = 0;
                int height = 0;

                if (argCount >= 2)
                {
                    if (!IS_INT(args[1]))
                    {
                        throw std::runtime_error("createTexture expects the second argument to be an integer (width)");
                    }

                    width = static_cast<int>(AS_INT(args[1]));
                }

                if (argCount == 3)
                {
                    if (!IS_INT(args[2]))
                    {
                        throw std::runtime_error("createTexture expects the third argument to be an integer (height)");
                    }

                    height = static_cast<int>(AS_INT(args[2]));
                }

                auto tex = make2DTexture(ecsRefCopy, width, height, filePath);

                return serializeEntityToTable(vm, ecsRefCopy, tex);
            }, {createTextureSpec, createTextureWide, createTextureSized});
        }

        // It creates an entity and gives its entity table, whose components are proxies of the ECS's own:
        // RunsScripts (native_spec.h). The width and height are ints, a float raises
        static inline const NativeSpec createTextureSpec{"{any}", {Param("string").named("texture")}, RunsScripts};
        static inline const NativeSpec createTextureWide{"{any}", {Param("string").named("texture"), Param("int").named("width")}, RunsScripts};
        static inline const NativeSpec createTextureSized{"{any}", {Param("string").named("texture"), Param("int").named("width"), Param("int").named("height")}, RunsScripts};
    };
}