#include "stdafx.h"

#include "aot_runtime.h"

namespace pg
{
    namespace aot
    {
        void fail(const std::string& message)
        {
            throw std::runtime_error(message);
        }

        std::string arityMessage(int expected, int given)
        {
            return "Expected " + std::to_string(expected) + " arguments but got: " + std::to_string(given) + ".";
        }

        void arityError(int expected, int given)
        {
            fail(arityMessage(expected, given));
        }

        std::string cannotConvertNone(const std::string& to)
        {
            return "cannot convert none to " + to;
        }

        namespace
        {
            // What the VM does with a boxed operand of `op`, the other operand the int 0
            Value applyOp(VM* vm, Value v, Op op)
            {
                const Value zero = INT_VAL(0);

                switch (op)
                {
                    case Op::Add:          return vm->addValues(v, zero);
                    case Op::Sub:          return vm->subtractValues(v, zero);
                    case Op::Mul:          return vm->multiplyValues(v, zero);
                    case Op::Div:          return vm->divideValues(v, INT_VAL(1));
                    case Op::Mod:          return vm->moduloValues(v, INT_VAL(1));
                    case Op::Less:         return vm->lessValues(v, zero);
                    case Op::LessEqual:    return vm->lessEqualValues(v, zero);
                    case Op::Greater:      return vm->greaterValues(v, zero);
                    case Op::GreaterEqual: return vm->greaterEqualValues(v, zero);
                }

                return makeNoneValue();
            }
        }

        // The slow paths of a 0 divisor and of a value of another kind raise the VM's own error. They
        // never return, so a hot loop holds no float across their call: the callers' locals stay in
        // registers (a path that returns makes GCC keep them in memory for the whole loop)
        namespace
        {
            [[noreturn]] void raised(VM* vm, Value result, const std::string& what)
            {
                vm->releaseAndDelete(result);
                fail(what);
            }
        }

        int64_t divISlow(VM* vm, int64_t a, int64_t b)
        {
            raised(vm, vm->divideValues(INT_VAL(a), INT_VAL(b)), "Division by zero");
        }

        int64_t modISlow(VM* vm, int64_t a, int64_t b)
        {
            raised(vm, vm->moduloValues(INT_VAL(a), INT_VAL(b)), "Invalid types for modulo operation");
        }

        double divFSlow(VM* vm, double a, double b)
        {
            raised(vm, vm->divideValues(FLOAT_VAL(a), FLOAT_VAL(b)), "Division by zero");
        }

        double modFSlow(VM* vm, double a, double b)
        {
            raised(vm, vm->moduloValues(FLOAT_VAL(a), FLOAT_VAL(b)), "Invalid types for modulo operation");
        }

        double divFISlow(VM* vm, double a, int64_t b)
        {
            raised(vm, vm->divideValues(FLOAT_VAL(a), INT_VAL(b)), "Division by zero");
        }

        double modFISlow(VM* vm, double a, int64_t b)
        {
            raised(vm, vm->moduloValues(FLOAT_VAL(a), INT_VAL(b)), "Invalid types for modulo operation");
        }

        double floatOfSlow(VM* vm, Value v, Op op)
        {
            // none raises the VM's own error here; anything that returns is not a number
            const Value result = applyOp(vm, v, op);
            vm->releaseAndDelete(result);
            fail(std::string("a ") + vm->kindName(v) + " where a float is needed");
        }

        int64_t intOfSlow(VM* vm, Value v, Op op)
        {
            const Value result = applyOp(vm, v, op);
            vm->releaseAndDelete(result);
            fail(std::string("a ") + vm->kindName(v) + " where an int is needed");
        }

        bool boolOfSlow(VM* vm, Value v)
        {
            fail(std::string("a ") + vm->kindName(v) + " where a bool is needed");
        }

        void outOfBounds()
        {
            fail("Vector index out of bounds");
        }

        void setElemSlow(VM* vm, Value list, int64_t index, Value value)
        {
            auto& fields = vm->asVector(list)->fields;

            if (index == static_cast<int64_t>(fields.size()))
            {
                fields.push_back(value);
                return;
            }

            vm->releaseAndDelete(value);
            fail("Vector index out of bounds");
        }

        void convertSlow(VM* vm, Value& arg, const TypeSpec& type)
        {
            std::string error;

            if (not vm->convertValue(arg, type, error))
                fail(error);
        }

        namespace
        {
            ObjInstance* plainTable(VM* vm, Value table)
            {
                if (not IS_INSTANCE(table))
                    fail(std::string("a ") + vm->kindName(table) + " where a table is needed");

                ObjInstance* t = vm->asInstance(table);

                if (t->proxyMeta != nullptr)
                    fail("a native fun cannot read a component's table");

                return t;
            }

            Value fieldOf(ObjInstance* t, const std::string& name)
            {
                const size_t slot = t->findField(name);

                if (slot == ObjInstance::npos)
                    return makeNoneValue();

                const Value v = t->fieldValue(slot);
                return IS_UNDEFINED(v) ? makeNoneValue() : v;
            }
        }

        Value tableGet(VM* vm, Value table, Value key)
        {
            ObjInstance* t = plainTable(vm, table);

            if (IS_INT(key))
            {
                const Value* at = t->findInt(AS_INT(key));
                return at ? *at : makeNoneValue();
            }

            if (IS_STRING(key))
                return fieldOf(t, vm->asString(key));

            fail("a table key is an int or a string");
        }

        Value tableSet(VM* vm, Value table, Value key, Value value)
        {
            ObjInstance* t = plainTable(vm, table);

            if (IS_INT(key))
                t->setInt(AS_INT(key), vm->retainValue(value), vm);
            else if (IS_STRING(key))
                t->setField(vm->asString(key), vm->retainValue(value), vm, true);
            else
                fail("a table key is an int or a string");

            return value;
        }

        Value fieldGet(VM* vm, Value table, const char* name)
        {
            return fieldOf(plainTable(vm, table), name);
        }

        Value fieldSet(VM* vm, Value table, const char* name, Value value)
        {
            plainTable(vm, table)->setField(name, vm->retainValue(value), vm, true);
            return value;
        }

        Ref newTable(VM* vm, std::initializer_list<Value> keysAndValues)
        {
            Ref table = Ref::owned(vm, vm->createTable());
            const Value* items = keysAndValues.begin();

            for (size_t i = 0; i + 1 < keysAndValues.size(); i += 2)
                tableSet(vm, table.get(), items[i], items[i + 1]);

            return table;
        }

        bool compareV(VM* vm, Value a, Value b, Op op)
        {
            switch (op)
            {
                case Op::Less:         return isValueTrue(vm->lessValues(a, b));
                case Op::LessEqual:    return isValueTrue(vm->lessEqualValues(a, b));
                case Op::Greater:      return isValueTrue(vm->greaterValues(a, b));
                case Op::GreaterEqual: return isValueTrue(vm->greaterEqualValues(a, b));
                default:               fail("compareV: not an ordering");
            }
        }

        Ref applyV(VM* vm, Value a, Value b, Op op)
        {
            switch (op)
            {
                case Op::Add: return Ref::owned(vm, vm->addValues(a, b));
                case Op::Sub: return Ref::owned(vm, vm->subtractValues(a, b));
                case Op::Mul: return Ref::owned(vm, vm->multiplyValues(a, b));
                case Op::Div: return Ref::owned(vm, vm->divideValues(a, b));
                case Op::Mod: return Ref::owned(vm, vm->moduloValues(a, b));
                default:      fail("applyV: not an arithmetic operation");
            }
        }

        Ref callNative(VM* vm, const char* name, std::initializer_list<Value> args)
        {
            const Value fn = vm->findGlobal(name);

            if (not IS_NAT_FUNC(fn))
                fail(std::string("'") + name + "' is not a native function here");

            std::vector<Value> given(args);
            return Ref::owned(vm, vm->asNativeFunc(fn)->function(vm, static_cast<int>(given.size()), given.data()));
        }

        int64_t toIntChecked(double value)
        {
            const double whole = std::trunc(value);

            if (not doubleFitsInt(whole))
                fail("cannot convert float to int: past the int range");

            return static_cast<int64_t>(whole);
        }
    }
}
