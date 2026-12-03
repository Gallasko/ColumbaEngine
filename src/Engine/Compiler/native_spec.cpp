#include "native_spec.h"

namespace pg
{
    ResultFrom fresh()
    {
        return ResultFrom();
    }

    ResultFrom entryOf(int arg)
    {
        ResultFrom from;
        from.kind = ResultFrom::EntryOf;
        from.arg = static_cast<int8_t>(arg);
        return from;
    }

    ResultFrom fieldOf(int table, int key, int fallback)
    {
        ResultFrom from;
        from.kind = ResultFrom::FieldOf;
        from.arg = static_cast<int8_t>(table);
        from.key = static_cast<int8_t>(key);
        from.fallback = static_cast<int8_t>(fallback);
        return from;
    }

    ResultFrom holding(int arg)
    {
        ResultFrom from;
        from.kind = ResultFrom::Holding;
        from.arg = static_cast<int8_t>(arg);
        return from;
    }

    Placement StoredIn(int into)
    {
        Placement placement;
        placement.kind = Placement::StoredIn;
        placement.into = static_cast<int8_t>(into);
        return placement;
    }

    Placement EntriesStoredIn(int into)
    {
        Placement placement;
        placement.kind = Placement::EntriesStoredIn;
        placement.into = static_cast<int8_t>(into);
        return placement;
    }

    Source elementsOf(int arg)
    {
        Source source;
        source.kind = Source::ElementsOf;
        source.arg = static_cast<int8_t>(arg);
        return source;
    }

    Source keysOf(int arg)
    {
        Source source;
        source.kind = Source::KeysOf;
        source.arg = static_cast<int8_t>(arg);
        return source;
    }

    Source declaredTypes()
    {
        Source source;
        source.kind = Source::DeclaredTypes;
        return source;
    }

    CallContract CalledWith(Source with, When when)
    {
        CallContract calls;
        calls.with = with;
        calls.when = when;
        return calls;
    }

    Param::Param(const char* type, uint32_t effects) : type(type), effects(effects) {}

    Param::Param(const char* type, uint32_t effects, Placement placement) : type(type), effects(effects), placement(placement) {}

    Param::Param(const char* type, uint32_t effects, CallContract calls) : type(type), effects(effects), calls(calls) {}

    NativeSpec::NativeSpec(const char* result, std::vector<Param> params, uint32_t flags, ResultFrom from)
        : result(result), params(std::move(params)), flags(flags), from(from) {}

    std::string overloadName(const std::string& name, size_t index)
    {
        return name + "@" + std::to_string(index);
    }
}
