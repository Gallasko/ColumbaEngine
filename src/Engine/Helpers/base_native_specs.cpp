#include "stdafx.h"

#include "base_native_specs.h"

namespace pg
{
    const NativeDeclaration* NativeSpecTable::lookup(const std::string& name) const
    {
        const auto it = find(name);

        return it == end() ? nullptr : &it->second;
    }

    const NativeSpecTable& baseNativeSpecs()
    {
        static const NativeSpecTable table;

        return table;
    }
}
