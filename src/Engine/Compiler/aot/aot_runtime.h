#pragma once

/**
 * @file aot_runtime.h
 * @brief The VM's rules as C++ helpers, for the code tools/gen_natives.pg writes from a native fun.
 *
 * Every helper has one shape: an inline check keeps the common case in plain C++, anything else goes
 * out of line to the VM's own function (divideValues, convertValue...), so a result and an error's text
 * cannot drift from the interpreter's. A VM error reaches the helper as the exception the VM throws
 * today and goes up; the native's entry adds `\n[line <aot::line>] in native fun '<f>'` to it.
 *
 * Generated code reaches heap objects only through these helpers and the VM's accessors.
 */

#include "Compiler/vm.h"
#include "Compiler/vm_messages.h"
#include "Interpreter/typespec.h"
#include "pgconstant.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace pg
{
    namespace aot
    {
        // The line of the last statement of a native that could fail: what an error names
        inline thread_local int line = 0;

        // Throws std::runtime_error(message)
        [[noreturn]] void fail(const std::string& message);

        // ---- The VM's own error messages (vm_messages.h), for the generated code

        // arityMessage raised: a native's entry given another count than its native fun takes
        [[noreturn]] void arityError(int expected, int given);

        // A typed native fun falling off its end: `pg::aot::fail(pg::aot::cannotConvertNone("int"))`
        using pg::cannotConvertNone;

        // How deep the generated functions running now call each other
        inline thread_local int depth = 0;

        // What each generated function holds while it runs:
        // - its depth, which with the VM's frames may not pass FRAMES_MAX: the VM's own "Stack
        //   overflow", where the C++ stack would otherwise run out and the process die;
        // - its caller's line, given back as it returns, so an error after the call names the
        //   caller's statement. Not on an error: the line of the failing statement stays
        class Frame
        {
        public:
            explicit Frame(VM* vm) : savedLine(line), exceptions(std::uncaught_exceptions())
            {
                if (++depth + vm->frameCount >= static_cast<int>(FRAMES_MAX))
                {
                    --depth;
                    fail("Stack overflow");
                }
            }

            Frame(const Frame&) = delete;
            Frame& operator=(const Frame&) = delete;

            ~Frame()
            {
                --depth;

                if (std::uncaught_exceptions() == exceptions)
                    line = savedLine;
            }

        private:
            int savedLine;
            int exceptions;
        };

        // ---- Out of line: the VM's own paths, never taken by a hot loop that does not fail

        [[gnu::noinline, noreturn]] int64_t divISlow(VM* vm, int64_t a, int64_t b);
        [[gnu::noinline, noreturn]] int64_t modISlow(VM* vm, int64_t a, int64_t b);
        [[gnu::noinline, noreturn]] double divFSlow(VM* vm, double a, double b);
        [[gnu::noinline, noreturn]] double modFSlow(VM* vm, double a, double b);
        [[gnu::noinline, noreturn]] double divFISlow(VM* vm, double a, int64_t b);
        [[gnu::noinline, noreturn]] double modFISlow(VM* vm, double a, int64_t b);

        enum class Op : uint8_t { Add, Sub, Mul, Div, Mod, Less, LessEqual, Greater, GreaterEqual };

        [[gnu::noinline, noreturn]] double floatOfSlow(VM* vm, Value v, Op op);
        [[gnu::noinline, noreturn]] int64_t intOfSlow(VM* vm, Value v, Op op);
        [[gnu::noinline, noreturn]] void outOfBounds();
        [[gnu::noinline]] void setElemSlow(VM* vm, Value list, int64_t index, Value value);
        [[gnu::noinline]] void convertSlow(VM* vm, Value& arg, const TypeSpec& type);

        // ---- Ints: 47 bits, the VM's errors

        inline int64_t addI(int64_t a, int64_t b) { return checkedInt(a + b); }
        inline int64_t subI(int64_t a, int64_t b) { return checkedInt(a - b); }
        inline int64_t mulI(int64_t a, int64_t b) { return checkedMultiply(a, b); }
        inline int64_t negI(int64_t a) { return checkedInt(-a); }

        // Truncating; a zero divisor is vm->divideValues's (it raises)
        inline int64_t divI(VM* vm, int64_t a, int64_t b) { return b != 0 ? checkedInt(a / b) : divISlow(vm, a, b); }
        inline int64_t modI(VM* vm, int64_t a, int64_t b) { return b != 0 ? a % b : modISlow(vm, a, b); }

        // ---- Floats

        // What vm->divideValues gives: a divisor almost zero as a float goes on to ElementType's
        // division, which raises at or under the double epsilon and divides above it. So the test is
        // the epsilon's alone (a NaN divisor divides, as there)
        inline double divF(VM* vm, double a, double b)
        {
            return not (std::abs(b) <= std::numeric_limits<double>::epsilon()) ? a / b : divFSlow(vm, a, b);
        }

        // The VM's remainder by an almost-zero float raises (no ElementType path)
        inline double modF(VM* vm, double a, double b)
        {
            return areNotAlmostEqual(static_cast<float>(b), 0.0f) ? std::fmod(a, b) : modFSlow(vm, a, b);
        }

        // An int divisor is tested against 0, as the VM's float-by-int path does
        inline double divFI(VM* vm, double a, int64_t b) { return b != 0 ? a / static_cast<double>(b) : divFISlow(vm, a, b); }
        inline double modFI(VM* vm, double a, int64_t b) { return b != 0 ? std::fmod(a, static_cast<double>(b)) : modFISlow(vm, a, b); }

        // Float == and != are almost equal, as FEqual / FNotEqual
        inline bool eqF(double a, double b) { return areAlmostEqual(static_cast<float>(a), static_cast<float>(b)); }
        inline bool neF(double a, double b) { return areNotAlmostEqual(static_cast<float>(a), static_cast<float>(b)); }

        // ---- A T? value boxed: the number, or the VM's own error for this operation

        inline double floatOf(VM* vm, Value v, Op op)
        {
            if (IS_DOUBLE(v))
                return AS_DOUBLE(v);

            if (IS_INT(v))
                return static_cast<double>(AS_INT(v));

            return floatOfSlow(vm, v, op);
        }

        inline int64_t intOf(VM* vm, Value v, Op op)
        {
            return IS_INT(v) ? AS_INT(v) : intOfSlow(vm, v, op);
        }

        // A bool where one is needed (a for-in's element): the VM's truthiness is not a conversion
        [[gnu::noinline, noreturn]] bool boolOfSlow(VM* vm, Value v);
        inline bool boolOf(VM* vm, Value v) { return IS_BOOL(v) ? AS_BOOL(v) : boolOfSlow(vm, v); }

        inline bool equalV(VM* vm, Value a, Value b) { return isValueTrue(vm->equalsValues(a, b)); }
        // The VM's truthiness of a value (if, and, or, not). The VM* is unused: the generated code passes `vm` to every
        // helper alike, as boolOf and equalV take it
        inline bool truthy(VM*, Value v) { return isValueTrue(v); }

        // ---- Lists, by the VM's rules

        // Borrowed: a negative index counts from the end, past either end gives none (op_get_index)
        inline Value elem(VM* vm, Value list, int64_t index)
        {
            const auto& fields = vm->asVector(list)->fields;
            const int64_t size = static_cast<int64_t>(fields.size());

            if (index < 0)
                index += size;

            return static_cast<uint64_t>(index) < static_cast<uint64_t>(size) ? fields[index] : makeNoneValue();
        }

        [[gnu::noinline, noreturn]] void notIndexable();

        // A string's char, borrowed from the VM's cache: a negative index counts from the end, past
        // either end gives none (getIndexNotVector). A `string?` that is none is the VM's error
        inline Value charAt(VM* vm, Value str, int64_t index)
        {
            if (not IS_STRING(str))
                notIndexable();

            std::string buffer;
            const std::string& text = vm->stringRef(str, buffer);
            const int64_t size = static_cast<int64_t>(text.size());

            if (index < 0)
                index += size;

            if (static_cast<uint64_t>(index) >= static_cast<uint64_t>(size))
                return makeNoneValue();

            return vm->singleCharCache[static_cast<unsigned char>(text[index])];
        }

        // len(s) of a string: its bytes, as AlgorithmModule::nativeLen counts them
        inline int64_t stringLength(VM* vm, Value str)
        {
            if (IS_SMALL_STRING(str))
                return AS_SMALL_STRING_LENGTH(str);

            if (IS_LONG_STRING(str))
                return static_cast<int64_t>(vm->asStringPtr(str)->size());

            return static_cast<int64_t>(vm->asString(str).size());
        }

        // A resized walk's read: past the end is op_table_at's error
        inline Value walkAt(VM* vm, Value list, int64_t index)
        {
            const auto& fields = vm->asVector(list)->fields;

            if (static_cast<uint64_t>(index) >= fields.size())
                outOfBounds();

            return fields[index];
        }

        // Takes value's reference; past the end, what op_set_index_decoded does (append at the end,
        // the VM's error past it)
        inline void setElem(VM* vm, Value list, int64_t index, Value value)
        {
            auto& fields = vm->asVector(list)->fields;
            const int64_t size = static_cast<int64_t>(fields.size());

            if (index < 0)
                index += size;

            if (index >= 0 and index < size)
            {
                vm->releaseAndDelete(fields[index]);
                fields[index] = value;
                return;
            }

            setElemSlow(vm, list, index, value);
        }

        // Takes value's reference
        inline void push(VM* vm, Value list, Value value) { vm->asVector(list)->fields.push_back(value); }

        inline int64_t length(VM* vm, Value list) { return static_cast<int64_t>(vm->asVector(list)->fields.size()); }

        // A stable walk: where the elements are and how many, read once. Holds no reference: valid while
        // the list is held elsewhere and not resized
        struct ListView
        {
            const Value* data;
            int64_t size;

            ListView(VM* vm, Value list)
            {
                const auto& fields = vm->asVector(list)->fields;
                data = fields.data();
                size = static_cast<int64_t>(fields.size());
            }
        };

        // ---- Owning a heap value in a C++ local, as a VM slot owns it

        class Ref
        {
        public:
            Ref() = default;
            Ref(VM* vm, Value borrowed) : vm(vm), value(vm->retainValue(borrowed)) {}

            // Takes a reference already held (a value just made)
            static Ref owned(VM* vm, Value v)
            {
                Ref r;
                r.vm = vm;
                r.value = v;
                return r;
            }

            Ref(const Ref& other) : vm(other.vm), value(other.vm ? other.vm->retainValue(other.value) : other.value) {}
            Ref(Ref&& other) noexcept : vm(other.vm), value(other.value) { other.value = makeNoneValue(); }

            Ref& operator=(const Ref& other)
            {
                if (this != &other)
                {
                    const Value old = value;
                    VM* const oldVm = vm;

                    vm = other.vm;
                    value = vm ? vm->retainValue(other.value) : other.value;

                    if (oldVm)
                        oldVm->releaseAndDelete(old);
                }

                return *this;
            }

            Ref& operator=(Ref&& other) noexcept
            {
                if (this != &other)
                {
                    if (vm)
                        vm->releaseAndDelete(value);

                    vm = other.vm;
                    value = other.value;
                    other.value = makeNoneValue();
                }

                return *this;
            }

            ~Ref()
            {
                if (vm)
                    vm->releaseAndDelete(value);
            }

            Value get() const { return value; }

        private:
            VM* vm = nullptr;
            Value value = makeNoneValue();
        };

        // ---- Conversions (the specifier's): VM::convertValue, its error through fail()

        // In place; the type resolved once by the generated file (internType)
        inline void convertArg(VM* vm, Value& arg, const TypeSpec& type)
        {
            if ((type.kind == TypeSpec::Kind::Float and IS_DOUBLE(arg)) or (type.kind == TypeSpec::Kind::Int and IS_INT(arg)))
                return;

            convertSlow(vm, arg, type);
        }

        // The same list or table entering under two types: OP_Check_Distinct's error
        inline void checkDistinct(Value earlier, Value later, const char* message)
        {
            if (earlier == later and (IS_VECTOR(later) or IS_INSTANCE(later)))
                fail(message);
        }

        // A specifier's float -> int: truncated, the VM's range error
        int64_t toIntChecked(double value);

        // ---- What the generated code writes for literals, ++ and boxed operations

        // A float literal from the typed AST's bits, never re-read from its text
        inline double f64(uint64_t bits)
        {
            double value;
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }

        // A string literal: `size` is sizeof the C++ literal less one, so an escaped \000 stays in
        // A string literal: one of 5 bytes or fewer is packed in its Value, as VM::createString packs
        // it, with no call (`size` is a sizeof, the test folds away)
        inline Ref makeString(VM* vm, const char* text, size_t size)
        {
            if (size <= 5)
                return Ref::owned(vm, makeSmallStringValue(text, static_cast<uint8_t>(size)));

            return Ref::owned(vm, vm->createString(std::string(text, size)));
        }

        // v == "text": VM::equalsValues, where a small string equals only its own bits
        inline bool equalsLiteral(VM* vm, Value v, const char* text, size_t size)
        {
            if (size <= 5)
                return v == makeSmallStringValue(text, static_cast<uint8_t>(size));

            return equalV(vm, v, makeString(vm, text, size).get());
        }

        // x++ and x-- on a local: the old value, the local moved on
        inline int64_t postStep(int64_t& x, int64_t step)
        {
            const int64_t old = x;
            x = addI(x, step);
            return old;
        }

        inline double postStep(double& x, double step)
        {
            const double old = x;
            x = x + step;
            return old;
        }

        // A list literal: each item retained into a new list, owned
        inline Ref newList(VM* vm, std::initializer_list<Value> items)
        {
            Ref list = Ref::owned(vm, vm->createVector());

            for (Value item : items)
                push(vm, list.get(), vm->retainValue(item));

            return list;
        }

        // xs[i] = v as an expression: v stored (its own reference taken), v given back
        inline Value setIndexed(VM* vm, Value list, int64_t index, Value value)
        {
            setElem(vm, list, index, vm->retainValue(value));
            return value;
        }

        // xs.push(v) as an expression: v stored, the list given back
        inline Value pushed(VM* vm, Value list, Value value)
        {
            push(vm, list, vm->retainValue(value));
            return list;
        }

        // ---- Tables: plain ones (TypeInferencePass refuses a native reading a table in a program that
        // names a metamethod), int and string keys, a missing key read as none

        Value tableGet(VM* vm, Value table, Value key);                  // borrowed
        Value tableSet(VM* vm, Value table, Value key, Value value);     // value stored (its own reference taken), given back
        Value fieldGet(VM* vm, Value table, const char* name);           // t.name, borrowed
        Value fieldSet(VM* vm, Value table, const char* name, Value value);

        // A table literal: keys and values in turn, each value retained, owned
        Ref newTable(VM* vm, std::initializer_list<Value> keysAndValues);

        // A global's value, borrowed: read once where a function starts (a const of the file, a native
        // variable: the only globals the pass types)
        inline Value global(VM* vm, const char* name) { return vm->findGlobal(name); }

        // An ordering of two boxed values (strings...): the VM's own
        bool compareV(VM* vm, Value a, Value b, Op op);

        // A binary operation on boxed values the C++ has no kind for (a string's +): the VM's own, owned
        Ref applyV(VM* vm, Value a, Value b, Op op);

        // A native called by its global's name, with borrowed arguments; what it returns, owned
        Ref callNative(VM* vm, const char* name, std::initializer_list<Value> args);
    }
}
