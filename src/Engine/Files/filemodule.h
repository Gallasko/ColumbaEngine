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
        static inline const NativeSpec readFileSpec{"string", {Param("string").named("path")}, Outside};
        // writeFile and appendFile give true or raise
        static inline const NativeSpec writeFileSpec{"bool", {Param("string").named("path"), Param("string").named("text")}, Outside};
        static inline const NativeSpec appendFileSpec{"bool", {Param("string").named("path"), Param("string").named("text")}, Outside};
        static inline const NativeSpec readFileExactSpec{"string", {Param("string").named("path")}, Outside};
        static inline const NativeSpec fileExistsSpec{"bool", {Param("string").named("path")}, Outside};

    private:
        // Return the text of a file without its final newline; a missing file returns ""
        // Errors: the path is not a string (a missing or unreadable file returns "" and is not an error)
        // See also: readFileExact, fileExists, writeFile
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

        // Write text to a file, replacing its contents; returns true, and raises an error when the write fails
        // Errors: an argument is not a string, or the file cannot be written
        // See also: appendFile, readFile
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

        // Return the bytes of a file unchanged (readFile drops a final newline)
        // Errors: the path is not a string, or the file is missing or cannot be read
        // See also: readFile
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

        // Append text to the end of a file, creating the file when it is missing
        // Errors: an argument is not a string, or the file cannot be written
        // See also: writeFile, readFile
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

        // Check whether a file exists
        // Errors: the path is not a string
        // See also: readFile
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