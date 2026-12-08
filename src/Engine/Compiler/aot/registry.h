#pragma once

/**
 * @file registry.h
 * @brief The C++ of each native fun the build compiled in, found by its name and the hash of its typed AST.
 *
 * A generated .natives.cpp adds its natives when the program starts. When a native fun is defined,
 * OP_Native_Or_Closure asks for (name, hash): found, the C++ takes the closure's place; not found (no
 * C++ built, or the script changed since), the bytecode runs.
 */

#include "Compiler/object.h"

#include <mutex>
#include <string>
#include <unordered_map>

namespace pg
{
    namespace aot
    {
        class AotRegistry
        {
        public:
            // A function-local static: a generated file's registration may run before main
            static AotRegistry& instance();

            // A second add of the pair replaces it
            void add(const std::string& name, const std::string& hash, NativeFn fn);

            // Removes the pair, when there (the tests' own registrations)
            void remove(const std::string& name, const std::string& hash);

            // Some C++ is registered under this name, whatever its hash (a stale build)
            bool hasName(const std::string& name) const;

            // nullptr when the pair is not registered, or the registry is off
            const NativeFn* find(const std::string& name, const std::string& hash) const;

            // Off: find gives nullptr (the differential tests' interpreted run)
            void setEnabled(bool isEnabled);
            bool enabled() const;

            // On: what becomes of each native fun defined is also printed on stdout, whatever the build's logs
            // (they compile to nothing in a web Release build; an exported page's ?info turns this on)
            void setReport(bool isReporting);
            bool reporting() const;

        private:
            mutable std::mutex mutex;
            std::unordered_map<std::string, NativeFn> natives;  // name + '\0' + hash
            std::unordered_map<std::string, int> names;        // how many hashes a name is registered under
            bool enabled_ = true;
            bool reporting_ = false;
        };
    }
}
