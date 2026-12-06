#include "stdafx.h"

#include "vm.h"
#include "decoded_chunk.h"
#include "aot/aot_runtime.h"
#include "Interpreter/typespec.h"

#include <cmath>
#include <string>

// A type specifier's conversion (/docs/superpowers/specs/2026-12-01-pgscript-typed-natives-design.md,
// section 1): int -> float exact, float -> int truncated like toInt, anything -> any, none only to T?
// and any, a list or table converted element by element where it stands. Every other pair is an error.
//
// A conversion only ever replaces a number by a number: a list, a table or a string stays the value it
// was, so no reference is taken or let go here.

namespace pg
{
    const char* VM::kindName(Value v)
    {
        if (IS_INT(v))    return "int";
        if (IS_DOUBLE(v)) return "float";
        if (IS_BOOL(v))   return "bool";
        if (IS_STRING(v)) return "string";
        if (IS_NONE(v))   return "none";
        if (IS_VECTOR(v)) return "list";

        if (IS_INSTANCE(v))
        {
            const ObjInstance* instance = asInstance(v);

            return instance->klass and instance->klass->name == "__Table" ? "table" : "object";
        }

        if (IS_CLOSURE(v) or IS_FUNC(v) or IS_BOUND_METHOD(v) or IS_NAT_FUNC(v))
            return "function";

        if (IS_CLASS(v))
            return "class";

        return "value";
    }

    bool VM::convertValue(Value& v, const TypeSpec& type, std::string& error)
    {
        if (type.kind == TypeSpec::Kind::Any)
            return true;

        if (IS_NONE(v))
        {
            if (type.optional)
                return true;

            error = aot::cannotConvertNone(type.text());
            return false;
        }

        switch (type.kind)
        {
            case TypeSpec::Kind::Int:
                if (IS_INT(v))
                    return true;

                if (IS_DOUBLE(v))
                {
                    const double whole = std::trunc(AS_DOUBLE(v));

                    if (not doubleFitsInt(whole))
                    {
                        error = "cannot convert float to int: past the int range";
                        return false;
                    }

                    v = makeIntValue(static_cast<int64_t>(whole));
                    return true;
                }
                break;

            case TypeSpec::Kind::Float:
                if (IS_DOUBLE(v))
                    return true;

                if (IS_INT(v))
                {
                    v = makeDoubleValue(static_cast<double>(AS_INT(v)));
                    return true;
                }
                break;

            case TypeSpec::Kind::Bool:
                if (IS_BOOL(v))
                    return true;
                break;

            case TypeSpec::Kind::String:
                if (IS_STRING(v))
                    return true;
                break;

            case TypeSpec::Kind::List:
                if (IS_VECTOR(v))
                {
                    // Read through the pool each time: a nested conversion never resizes it, but the
                    // reference stays valid only while nothing else runs, and nothing does here
                    auto& fields = asVector(v)->fields;

                    for (size_t i = 0; i < fields.size(); ++i)
                    {
                        std::string inner;

                        if (not convertValue(fields[i], *type.element, inner))
                        {
                            error = "element " + std::to_string(i) + ": " + inner;
                            return false;
                        }
                    }

                    return true;
                }
                break;

            case TypeSpec::Kind::Table:
                if (IS_INSTANCE(v) and asInstance(v)->klass and asInstance(v)->klass->name == "__Table")
                {
                    ObjInstance* table = asInstance(v);
                    bool converted = true;

                    table->forEachInt([&](int64_t key, Value& value) {
                        std::string inner;

                        if (converted and not convertValue(value, *type.element, inner))
                        {
                            error = "key " + std::to_string(key) + ": " + inner;
                            converted = false;
                        }
                    });

                    if (not converted)
                        return false;

                    auto& values = table->allFieldValues();

                    for (size_t slot = 0; slot < values.size(); ++slot)
                    {
                        std::string inner;

                        if (not convertValue(values[slot], *type.element, inner))
                        {
                            error = "key \"" + table->fieldName(slot) + "\": " + inner;
                            return false;
                        }
                    }

                    return true;
                }
                break;

            case TypeSpec::Kind::Any:
                return true;
        }

        error = std::string("cannot convert ") + kindName(v) + " to " + type.text();
        return false;
    }

    namespace
    {
        // Everything a conversion does past a number already of its type: out of line, its strings
        // would give the handler a frame and a stack guard on the fast path too
        [[gnu::noinline]] const DecodedInstruction* convertSlow(VM* vm, const DecodedInstruction& instr)
        {
            Value& top = vm->stack[vm->stack.size() - 1];

            std::string error;

            if (instr.convertType == nullptr)
                error = "a conversion to a type this VM does not know";
            else if (vm->convertValue(top, *instr.convertType, error))
                return &instr + 1;

            vm->runtimeError(error);
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
    }

    const DecodedInstruction* op_convert_decoded(VM* vm, const DecodedInstruction& instr)
    {
        const TypeSpec* type = instr.convertType;
        const Value top = vm->peek(0);

        // A value already of its type, the common case: nothing to do
        if (type and ((type->kind == TypeSpec::Kind::Float and IS_DOUBLE(top)) or (type->kind == TypeSpec::Kind::Int and IS_INT(top))))
            return &instr + 1;

        return convertSlow(vm, instr);
    }

    const DecodedInstruction* op_check_distinct_decoded(VM* vm, const DecodedInstruction& instr)
    {
        const Value top = vm->peek(0);
        const Value other = vm->currentFrame->slots[instr.operands.indexed.byte1];

        if (top == other and (IS_VECTOR(top) or IS_INSTANCE(top)))
        {
            vm->runtimeError(instr.propertyNamePtr ? *instr.propertyNamePtr : std::string("the same list is two types"));
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }

        return &instr + 1;
    }
}
