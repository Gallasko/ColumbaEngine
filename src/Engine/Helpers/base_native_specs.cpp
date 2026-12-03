#include "stdafx.h"

#include "base_native_specs.h"

#include "Compiler/vm.h"

#include "algorithmmodule.h"
#include "mathmodule.h"
#include "randommodule.h"
#include "stringmodule.h"
#include "Files/filemodule.h"

namespace pg
{
    const NativeDeclaration* NativeSpecTable::lookup(const std::string& name) const
    {
        const auto it = find(name);

        return it == end() ? nullptr : &it->second;
    }

    const NativeSpecTable& baseNativeSpecs()
    {
        // The modules' own declarations and the VM's list builtins: what they are registered with, so
        // no second list of names is kept here
        static const NativeSpecTable table = [] {
            NativeSpecTable out;

            const auto take = [&out](const NativeModule& module) {
                for (const auto& [name, declaration] : module.declarations())
                    out.emplace(name, declaration);
            };

            take(AlgorithmModule());
            take(StringModule());
            take(MathModule());
            take(RandomModule());
            take(FileModule());

            for (const auto& builtin : AlgorithmModule::listMethodBuiltins())
                out[builtin.name].specs = builtin.specs;

            return out;
        }();

        return table;
    }
}
