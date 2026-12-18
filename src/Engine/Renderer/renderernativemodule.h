#pragma once

#include <string>

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

#include "renderer.h"

#include "logger.h"

namespace pg
{
    /**
     * Renderer Module
     * Lets a script register the shaders and the textures of the master renderer
     */
    class RendererNativeModule : public NativeModule
    {
    public:
        RendererNativeModule(MasterRenderer *masterRenderer)
        {
            // Registers a shader under a name, from its vertex and fragment shader files
            //
            // It must be called before the program runs (in main.pg), not from a system.
            // Errors: an argument is not a string, or the function is called while the program runs (from a system's hook)
            // See also: loadTexture
            addNativeFunction("loadShader", [masterRenderer](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 3)
                {
                    throw std::runtime_error("loadShader expects exactly 3 arguments (name, vsPath, fsPath)");
                }

                if (not IS_STRING(args[0]) or not IS_STRING(args[1]) or not IS_STRING(args[2]))
                {
                    throw std::runtime_error("loadShader expects all its arguments to be strings");
                }

                const auto name = vm->asString(args[0]);

                // A shader compiles on the GL thread at once; there is no queue for it
                if (not masterRenderer->canUploadNow())
                {
                    throw std::runtime_error("loadShader compiles at once: call it before the program runs (in main.pg), not from a system");
                }

                LOG_INFO("Renderer Module", "Register Shader: " << name);

                masterRenderer->registerShader(name, vm->asString(args[1]), vm->asString(args[2]));

                return makeBoolValue(true);
            }, {loadShaderSpec});

            // Todo add an argument to specify the type of texture loaded, e.g.: RGBA, RGB, ...
            // Registers a texture under a name from an image file; the next render pass loads it
            // Errors: an argument is not a string
            // See also: loadAtlasTexture, loadGridAtlas, imageSize
            addNativeFunction("loadTexture", [masterRenderer](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 2)
                {
                    throw std::runtime_error("loadTexture expects exactly 2 arguments (name, path)");
                }

                if (not IS_STRING(args[0]) or not IS_STRING(args[1]))
                {
                    throw std::runtime_error("loadTexture expects all its arguments to be strings");
                }

                // Loaded at once during setup, by the next render pass once the ECS runs (a hook runs on an ECS thread)
                masterRenderer->queueRegisterTexture(vm->asString(args[0]), vm->asString(args[1]).c_str());

                return makeBoolValue(true);
            }, {loadTextureSpec});

            // Registers an atlas under a name, from an image and the atlas file that names its frames
            // Errors: an argument is not a string
            // See also: loadGridAtlas, loadTexture
            addNativeFunction("loadAtlasTexture", [masterRenderer](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 3)
                {
                    throw std::runtime_error("loadAtlasTexture expects exactly 3 arguments (name, texturePath, atlasPath)");
                }

                if (not IS_STRING(args[0]) or not IS_STRING(args[1]) or not IS_STRING(args[2]))
                {
                    throw std::runtime_error("loadAtlasTexture expects all its arguments to be strings");
                }

                masterRenderer->queueRegisterAtlasTexture(vm->asString(args[0]), vm->asString(args[1]).c_str(), vm->asString(args[2]).c_str());

                return makeBoolValue(true);
            }, {loadAtlasTextureSpec});

            // imageSize(path): returns the size of an image file as a table {width, height}
            // Errors: the path is not a string, or the file cannot be read as an image
            // See also: loadGridAtlas, loadTexture
            addNativeFunction("imageSize", [](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1 or not IS_STRING(args[0]))
                    throw std::runtime_error("imageSize expects 1 argument: the image's path");

                const std::string path = vm->asString(args[0]);
                int width = 0, height = 0;

                if (not readImageSize(path, width, height))
                    throw std::runtime_error("imageSize: cannot read " + path + " as an image");

                Value table = vm->createTable();
                vm->asInstance(table)->setField("width", makeIntValue(width), vm);
                vm->asInstance(table)->setField("height", makeIntValue(height), vm);

                return table;
            }, {imageSizeSpec});

            // loadGridAtlas(name, path, frameWidth, frameHeight): registers the image as an atlas of frames
            // named "<name>.<i>", cut row by row, and returns {columns, rows, count}
            // Errors: the name or the path is not a string, a frame size is not an int, the file cannot be read as an image, or a frame size is not positive or is larger than the image
            // See also: imageSize, loadAtlasTexture
            addNativeFunction("loadGridAtlas", [masterRenderer](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 4 or not IS_STRING(args[0]) or not IS_STRING(args[1]) or not IS_INT(args[2]) or not IS_INT(args[3]))
                    throw std::runtime_error("loadGridAtlas expects 4 arguments: a name, the image's path, a frame width and height (whole numbers)");

                const std::string name = vm->asString(args[0]);
                const std::string path = vm->asString(args[1]);
                const int64_t frameW = AS_INT(args[2]);
                const int64_t frameH = AS_INT(args[3]);

                int width = 0, height = 0;

                if (not readImageSize(path, width, height))
                    throw std::runtime_error("loadGridAtlas: cannot read " + path + " as an image");

                if (frameW <= 0 or frameH <= 0 or frameW > width or frameH > height)
                    throw std::runtime_error("loadGridAtlas: a " + std::to_string(frameW) + "x" + std::to_string(frameH) + " frame does not fit in " + std::to_string(width) + "x" + std::to_string(height));

                masterRenderer->queueRegisterGridAtlas(name, path, width, height, static_cast<int>(frameW), static_cast<int>(frameH));

                const int64_t columns = width / frameW;
                const int64_t rows = height / frameH;

                Value table = vm->createTable();
                vm->asInstance(table)->setField("columns", makeIntValue(columns), vm);
                vm->asInstance(table)->setField("rows", makeIntValue(rows), vm);
                vm->asInstance(table)->setField("count", makeIntValue(columns * rows), vm);

                return table;
            }, {loadGridAtlasSpec});
        }

        // What each function takes and gives (native_spec.h). All read files or change the renderer's
        // shaders and textures, outside their arguments, so a call is neither dropped nor moved; none keeps
        // or writes a script value. The loads give true or raise; imageSize and loadGridAtlas give a new
        // table of ints
        static inline const NativeSpec loadShaderSpec{"bool", {Param("string").named("name"), Param("string").named("vsPath"), Param("string").named("fsPath")}, Outside};
        static inline const NativeSpec loadTextureSpec{"bool", {Param("string").named("name"), Param("string").named("path")}, Outside};
        static inline const NativeSpec loadAtlasTextureSpec{"bool", {Param("string").named("name"), Param("string").named("texturePath"), Param("string").named("atlasPath")}, Outside};
        static inline const NativeSpec imageSizeSpec{"{any}", {Param("string").named("path")}, Outside};
        static inline const NativeSpec loadGridAtlasSpec{"{any}", {Param("string").named("name"), Param("string").named("path"), Param("int").named("frameWidth"), Param("int").named("frameHeight")}, Outside};
    };
}
