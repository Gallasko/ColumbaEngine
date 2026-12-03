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

        namespace
        {
            // The VM's result of an operation its kernel left to it, as the type the typer gave it
            double asDouble(Value result)
            {
                if (IS_DOUBLE(result))
                    return AS_DOUBLE(result);

                if (IS_INT(result))
                    return static_cast<double>(AS_INT(result));

                fail("a float operation gave no number");
            }

            int64_t asInt(Value result)
            {
                if (IS_INT(result))
                    return AS_INT(result);

                fail("an int operation gave no int");
            }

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

        int64_t divISlow(VM* vm, int64_t a, int64_t b)
        {
            return asInt(vm->divideValues(INT_VAL(a), INT_VAL(b)));
        }

        int64_t modISlow(VM* vm, int64_t a, int64_t b)
        {
            return asInt(vm->moduloValues(INT_VAL(a), INT_VAL(b)));
        }

        double divFSlow(VM* vm, double a, double b)
        {
            return asDouble(vm->divideValues(FLOAT_VAL(a), FLOAT_VAL(b)));
        }

        double modFSlow(VM* vm, double a, double b)
        {
            return asDouble(vm->moduloValues(FLOAT_VAL(a), FLOAT_VAL(b)));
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

        int64_t toIntChecked(double value)
        {
            const double whole = std::trunc(value);

            if (not doubleFitsInt(whole))
                fail("cannot convert float to int: past the int range");

            return static_cast<int64_t>(whole);
        }
    }
}
