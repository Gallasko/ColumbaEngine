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
            addNativeFunction("writeFile", nativeWriteFile, {writeFileSpec});
            addNativeFunction("appendFile", nativeAppendFile, {appendFileSpec});
            addNativeFunction("readFileExact", nativeReadFileExact, {readFileExactSpec});
            addNativeFunction("fileExists", nativeFileExists, {fileExistsSpec});
        }

        // A file read is state outside its argument: never dropped nor moved (native_spec.h). So is
        // every other function here: each reads or writes the files and keeps no script value
        static inline const NativeSpec readFileSpec{"string", {Param("string")}, Outside};
        // writeFile and appendFile give true or raise
        static inline const NativeSpec writeFileSpec{"bool", {Param("string"), Param("string")}, Outside};
        static inline const NativeSpec appendFileSpec{"bool", {Param("string"), Param("string")}, Outside};
        static inline const NativeSpec readFileExactSpec{"string", {Param("string")}, Outside};
        static inline const NativeSpec fileExistsSpec{"bool", {Param("string")}, Outside};

    private:
        // The text of a file (a final newline dropped); a missing file gives ""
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

        // Writes text to a file, replacing what it held; gives true, throws when it cannot write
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

            if (not UniversalFileAccessor::writeToFile(TextFile{filename, {}}, content, true))
            {
                throw std::runtime_error("Failed to write file: " + filename);
            }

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
            const auto content = UniversalFileAccessor::readBytes(filename);
            if (not content)
            {
                throw std::runtime_error("Failed to read file: " + filename);
            }

            return vm->createString(*content);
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

            if (not UniversalFileAccessor::appendToFile(filename, content))
            {
                throw std::runtime_error("Failed to append to file: " + filename);
            }

            return makeBoolValue(true);
        }

        // Whether a file exists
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

            return makeBoolValue(UniversalFileAccessor::exists(filename));
        }
    };
}