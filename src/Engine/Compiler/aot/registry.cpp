#include "stdafx.h"

#include "registry.h"

#include <iostream>

#include "Compiler/vm.h"

#include "logger.h"

namespace pg
{
    namespace aot
    {
        namespace
        {
            std::string keyOf(const std::string& name, const std::string& hash)
            {
                return name + '\0' + hash;
            }
        }

        AotRegistry& AotRegistry::instance()
        {
            static AotRegistry registry;
            return registry;
        }

        void AotRegistry::add(const std::string& name, const std::string& hash, NativeFn fn)
        {
            std::lock_guard<std::mutex> lock(mutex);

            if (natives.emplace(keyOf(name, hash), fn).second)
                ++names[name];
            else
                natives[keyOf(name, hash)] = std::move(fn);
        }

        void AotRegistry::remove(const std::string& name, const std::string& hash)
        {
            std::lock_guard<std::mutex> lock(mutex);

            if (natives.erase(keyOf(name, hash)) > 0 and --names[name] == 0)
                names.erase(name);
        }

        bool AotRegistry::hasName(const std::string& name) const
        {
            std::lock_guard<std::mutex> lock(mutex);
            return enabled_ and names.count(name) > 0;
        }

        const NativeFn* AotRegistry::find(const std::string& name, const std::string& hash) const
        {
            std::lock_guard<std::mutex> lock(mutex);

            if (not enabled_)
                return nullptr;

            const auto it = natives.find(keyOf(name, hash));
            return it == natives.end() ? nullptr : &it->second;
        }

        void AotRegistry::setEnabled(bool isEnabled)
        {
            std::lock_guard<std::mutex> lock(mutex);
            enabled_ = isEnabled;
        }

        bool AotRegistry::enabled() const
        {
            std::lock_guard<std::mutex> lock(mutex);
            return enabled_;
        }

        void AotRegistry::setReport(bool isReporting)
        {
            std::lock_guard<std::mutex> lock(mutex);
            reporting_ = isReporting;
        }

        bool AotRegistry::reporting() const
        {
            std::lock_guard<std::mutex> lock(mutex);
            return reporting_;
        }
    }

    // [closure, name, hash] -> [the registered C++ native, or the closure]: a native fun being defined
    const DecodedInstruction* op_native_or_closure_decoded(VM* vm, const DecodedInstruction& instr)
    {
        const Value hash = vm->pop();
        const Value name = vm->pop();

        const std::string fun = IS_STRING(name) ? vm->asString(name) : std::string();
        const NativeFn* native = IS_STRING(hash) ? aot::AotRegistry::instance().find(fun, vm->asString(hash)) : nullptr;

        std::string fate;

        if (native)
        {
            Value& slot = vm->stack[vm->stack.size() - 1];
            const Value closure = slot;

            slot = vm->createNativeFunction(*native);
            if (requiresRefCount(closure))
                vm->releaseAndDelete(closure);

            fate = "C++";
            LOG_INFO("Typed natives", "native fun '" << fun << "': " << fate);
        }
        else if (aot::AotRegistry::instance().hasName(fun))
        {
            fate = "its C++ was built from another version of the script (or of a file it imports): interpreted until the natives are built again";
            LOG_WARNING("Typed natives", "native fun '" << fun << "': " << fate);
        }
        else
        {
            fate = "interpreted (no C++ for it)";
            LOG_INFO("Typed natives", "native fun '" << fun << "': " << fate);
        }

        if (aot::AotRegistry::instance().reporting())
        {
            std::cout << "native fun '" << fun << "': " << fate << std::endl;
        }

        if (requiresRefCount(hash))
            vm->releaseAndDelete(hash);

        if (requiresRefCount(name))
            vm->releaseAndDelete(name);

        return &instr + 1;
    }
}
