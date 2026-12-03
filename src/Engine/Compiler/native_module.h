#pragma once

#include "object.h"
#include "native_spec.h"
#include <map>
#include <string>
#include <vector>

namespace pg
{
    // Forward declaration
    struct VM;

    /**
     * Base class for native modules
     *
     * Usage:
     *   class MyModule : public NativeModule {
     *   public:
     *       MyModule() {
     *           addNativeFunction("myFunc", myNativeFunc);
     *           addNativeVariable("myVar", 42);
     *       }
     *   };
     */
    class NativeModule
    {
    friend struct VM;
    public:
        virtual ~NativeModule() {}

    protected:
        NativeModule() {}

        virtual void init(VM*) const {}

        /**
         * Register a native function to be exported by this module
         * @param name The name of the function as it will appear in the script
         * @param function The C++ function pointer
         * @param signature Its types, for the inference pass ("float(float)"): empty when it has none
         */
        void addNativeFunction(const std::string& name, NativeFn function, const std::string& signature)
        {
            exportedFunctions[name] = function;

            if (not signature.empty())
                exportedSignatures[name] = signature;
        }

        /**
         * Register a native function with the specs it is declared by: the shapes it accepts, tried in order
         */
        void addNativeFunction(const std::string& name, NativeFn function, std::vector<NativeSpec> specs = {})
        {
            exportedFunctions[name] = function;

            if (not specs.empty())
                exportedDeclarations[name].specs = std::move(specs);
        }

        /**
         * Register a specific function for a name that has an addNativeFunction: it is also defined as a
         * global under its hidden name ("sort@0"), so that an import and a .pgc replay find it
         */
        void addOverload(const std::string& name, NativeFn function, std::vector<NativeSpec> specs)
        {
            NativeDeclaration& declaration = exportedDeclarations[name];
            const std::string hiddenName = overloadName(name, declaration.overloads.size());

            exportedFunctions[hiddenName] = function;
            declaration.overloads.push_back(NativeOverload{hiddenName, function, std::move(specs)});
        }

        /**
         * Register a native variable (as a constant value)
         * @param name The name of the variable
         * @param value The value (int, double, bool, or string)
         */
        template<typename T>
        void addNativeVariable(const std::string& name, const T& value)
        {
            // Store as lambda that returns the value when called
            exportedVariables[name] = value;
        }

    private:
        std::map<std::string, NativeFn> exportedFunctions;

        // The types each function takes and gives, for the inference pass: "float(float)", "int(int)|float(float)"
        // (/src/Engine/Compiler/ast/analysis/types.h, parseSignature). A function without one cannot be
        // called from a native fun
        std::map<std::string, std::string> exportedSignatures;
        std::map<std::string, NativeDeclaration> exportedDeclarations;
        std::map<std::string, ElementType> exportedVariables;
    };
}