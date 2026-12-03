#pragma once

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

#include "filemanager.h"
#include <fstream>
#include <iterator>

namespace pg
{
    /**
     * File Module
     * Provides utility functions for file operations
     */
    class FileModule : public NativeModule
    {
    public:
        FileModule()
        {
            // Add utility functions
            addNativeFunction("readFile", nativeReadFile, {readFileSpec});
            addNativeFunction("writeFile", nativeWriteFile);
            addNativeFunction("appendFile", nativeAppendFile);
            addNativeFunction("readFileExact", nativeReadFileExact);
            addNativeFunction("fileExists", nativeFileExists);
        }

        // A file read is state outside its argument: never dropped nor moved (native_spec.h). The
        // other functions declare nothing yet, an unknown call each
        static inline const NativeSpec readFileSpec{"string", {Param("string")}, Outside};

    private:
        static Value nativeReadFile(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("readFile expects exactly 1 argument (filename)");
            }

            if (not IS_STRING(args[0]))
            {
                throw std::runtime_error("filename should be a string");
            }

            auto filename = vm->asString(args[0]);

            auto file = UniversalFileAccessor::openTextFile(filename);

            return vm->createString(file.data);
        }

        static Value nativeWriteFile(VM* vm, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("writeFile expects exactly 2 arguments (filename, content)");
            }

            if (not IS_STRING(args[0]))
            {
                throw std::runtime_error("writeFile expects first argument to be a string (filename)");
            }

            if (not IS_STRING(args[1]))
            {
                throw std::runtime_error("writeFile expects second argument to be a string (content)");
            }

            auto filename = vm->asString(args[0]);
            auto content = vm->asString(args[1]);

            std::ofstream file(filename);
            if (!file)
            {
                throw std::runtime_error("Failed to write file: " + filename);
            }

            file << content;
            file.close();

            return makeBoolValue(true);
        }

        // The file's bytes as they are (readFile drops a final newline)
        static Value nativeReadFileExact(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1 or not IS_STRING(args[0]))
            {
                throw std::runtime_error("readFileExact expects exactly 1 argument (filename)");
            }

            auto filename = vm->asString(args[0]);
            std::ifstream file(filename, std::ios::binary);
            if (!file)
            {
                throw std::runtime_error("Failed to read file: " + filename);
            }

            std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            return vm->createString(content);
        }

        // The text added at the end of the file, the file made when missing
        static Value nativeAppendFile(VM* vm, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("appendFile expects exactly 2 arguments (filename, content)");
            }

            if (not IS_STRING(args[0]) or not IS_STRING(args[1]))
            {
                throw std::runtime_error("appendFile expects two strings (filename, content)");
            }

            auto filename = vm->asString(args[0]);
            auto content = vm->asString(args[1]);

            std::ofstream file(filename, std::ios::app);
            if (!file)
            {
                throw std::runtime_error("Failed to append to file: " + filename);
            }

            file << content;
            file.close();

            return makeBoolValue(true);
        }

        static Value nativeFileExists(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("fileExists expects exactly 1 argument (filename)");
            }

            if (not IS_STRING(args[0]))
            {
                throw std::runtime_error("fileExists expects a string argument (filename)");
            }

            auto filename = vm->asString(args[0]);

            std::ifstream file(filename);
            bool exists = file.good();
            file.close();

            return makeBoolValue(exists);
        }
    };
}