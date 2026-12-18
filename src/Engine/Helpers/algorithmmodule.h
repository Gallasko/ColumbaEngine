#pragma once

#include "Compiler/native_module.h"
#include "Compiler/componentproxy.h"

#include <cctype>
#include <cmath>
#include <stdexcept>

namespace pg
{
    /**
     * Algorithm Module
     * Provides utility functions for common algorithms and data structure operations
     */
    class AlgorithmModule : public NativeModule
    {
    public:
        // What each function takes, gives and does to its arguments (native_spec.h), in the order of
        // the functions below. A spec is the whole truth: what it does not say, the function does not do

        // A proxy (sysData, a component) is asked for its key, which reads what is behind it: not Pure
        static inline const NativeSpec containTable{"bool", {Param("{any}").named("table"), Param("int|string").named("key")}};
        static inline const NativeSpec containString{"bool", {Param("string").named("text"), Param("string").named("piece")}};
        static inline const NativeSpec lookupSpec{"any", {Param("{any}").named("table"), Param("int|string").named("key"), Param("any").named("fallback")}, NoFlag, fieldOf(0, 1, 2)};
        static inline const NativeSpec pickTable{"any", {Param("{any}").named("table"), Param("int|string").named("key"), Param("any").named("fallback")}, NoFlag, fieldOf(0, 1, 2)};
        static inline const NativeSpec pickList{"any", {Param("[any]").named("list"), Param("int").named("index"), Param("any").named("fallback")}, NoFlag, fieldOf(0, 1, 2)};
        static inline const NativeSpec findBySpec{"<T> T?", {Param("[T]").named("list"), Param("string").named("field"), Param("any").named("value")}, NoFlag, entryOf(0)};
        static inline const NativeSpec indexBySpec{"<T> {T}", {Param("[T]").named("list"), Param("string").named("field")}, NoFlag, holding(0)};
        static inline const NativeSpec copyList{"<T> [T]", {Param("[T]").named("list")}, NoFlag, holding(0)};
        static inline const NativeSpec copyTable{"<T> {T}", {Param("{T}").named("table")}, NoFlag, holding(0)};
        static inline const NativeSpec deepCopySpec{"<T> T", {Param("T").named("value")}};
        // Its second's int keys are written into the first too, not only its fields
        static inline const NativeSpec mergeSpec{
            "{any}",
            {Param("{any}", Reads | AddsFields | WritesFields | WritesElements | Returned).named("into"), Param("{any}", Reads, EntriesStoredIn(0)).named("from")},
        };
        static inline const NativeSpec toIntSpec{"int", {Param("any").named("value")}, Pure | NoRaise};
        static inline const NativeSpec toFloatSpec{"float", {Param("any").named("value")}, Pure | NoRaise};
        static inline const NativeSpec typeOfSpec{"string", {Param("any").named("value")}, Pure | NoRaise};

        // A list's shape first: a list's method (`xs.len()`) is the list one
        static inline const NativeSpec lenList{"int", {Param("[any]").named("list")}, Measures | Pure | NoRaise};
        static inline const NativeSpec lenAny{"int", {Param("any").named("value")}, Measures | Pure | NoRaise};
        static inline const NativeSpec pushSpec{"<T> [T]", {Param("[T]", Reads | WritesElements | Returned).named("list"), Param("any", Reads, StoredIn(0)).named("value")}};
        // pop throws on an empty list
        static inline const NativeSpec popSpec{"<T> T?", {Param("[T]", Reads | WritesElements).named("list")}, NoFlag, entryOf(0)};
        static inline const NativeSpec insertSpec{
            "<T> [T]",
            {Param("[T]", Reads | WritesElements | Returned).named("list"), Param("int").named("index"), Param("any", Reads, StoredIn(0)).named("value")},
        };
        static inline const NativeSpec sortList{
            "<T> [T]",
            {Param("[T]", Reorders | Returned).named("list"), Param("(T,T)->any?", Reads, CalledWith(elementsOf(0), DuringCall)).named("before")},
        };
        // A new list of the table's keys; the table is not changed
        static inline const NativeSpec sortTable{
            "[int|string]",
            {Param("{any}").named("table"), Param("(int|string,int|string)->any?", Reads, CalledWith(keysOf(0), DuringCall)).named("before")},
        };
        // sort's overload for a list proved to hold numbers only, no function to order them by
        static inline const NativeSpec sortNumbers{"[int|float]", {Param("[int|float]", Reorders | Returned).named("list")}};
        static inline const NativeSpec removeAtSpec{"<T> T", {Param("[T]", Reads | WritesElements).named("list"), Param("int").named("index")}, NoFlag, entryOf(0)};

        AlgorithmModule()
        {
            // Add utility functions
            addNativeFunction("contain", nativeContain, {containTable, containString});
            addNativeFunction("lookup", nativeLookup, {lookupSpec});
            addNativeFunction("pick", nativePick, {pickTable, pickList});
            addNativeFunction("findBy", nativeFindBy, {findBySpec});
            addNativeFunction("indexBy", nativeIndexBy, {indexBySpec});
            addNativeFunction("copy", nativeCopy, {copyList, copyTable});
            addNativeFunction("deepCopy", nativeDeepCopy, {deepCopySpec});
            addNativeFunction("merge", nativeMerge, {mergeSpec});
            addNativeFunction("toInt", nativeToInt, {toIntSpec});
            addNativeFunction("toFloat", nativeToFloat, {toFloatSpec});
            addNativeFunction("typeOf", nativeTypeOf, {typeOfSpec});

            // Array functions
            addNativeFunction("len", nativeLen, {lenList, lenAny});
            addNativeFunction("push", nativePush, {pushSpec});
            addNativeFunction("pop", nativePop, {popSpec});
            addNativeFunction("insert", nativeInsert, {insertSpec});
            addNativeFunction("sort", nativeSort, {sortList, sortTable});
            addOverload("sort", nativeSortNumbers, {sortNumbers});
            addNativeFunction("removeAt", nativeRemoveAt, {removeAtSpec});
        }

        // A function the VM defines as a global of its own, with its specs
        struct Builtin
        {
            const char* name;
            Value (*function)(VM*, int, Value*);
            std::vector<NativeSpec> specs;
        };

        // A list's methods under names of their own, `__` before them (VM::initialize_builtin_classes),
        // declared as their plain names are; the analyses' base table reads the same list
        static const std::vector<Builtin>& listMethodBuiltins()
        {
            static const std::vector<Builtin> builtins = {
                {"__push", nativePush, {pushSpec}},
                {"__pop", nativePop, {popSpec}},
                {"__insert", nativeInsert, {insertSpec}},
                {"__removeAt", nativeRemoveAt, {removeAtSpec}},
                {"__len", nativeLen, {lenList, lenAny}},
            };

            return builtins;
        }

    private:
        // The value a table keeps under a key, nullptr when it has none. An integer key is its own,
        // apart from the fields (t[5] is not t["5"]); `known` is false for a key of another type
        static Value* keyedValue(VM* vm, ObjInstance* instance, const Value& key, bool& known)
        {
            known = true;

            if (IS_INT(key))
                return instance->findInt(AS_INT(key));

            if (IS_STRING(key))
            {
                const size_t slot = instance->findField(vm->asString(key));

                return slot == ObjInstance::npos ? nullptr : &instance->fieldValueRef(slot);
            }

            known = false;
            return nullptr;
        }

        /**
         * Check if a table contains a specific key, or if a string contains a piece of text
         * Usage: contain(table, "keyName") / contain(text, "piece")
         * Returns: true if the key exists in the table (or the piece in the text), false otherwise
         *
         * This is useful for checking if a key exists before accessing it:
         *   if (not contain(sysData, "i")) {
         *       sysData["i"] = 0
         *   }
         *
         * Errors: the first argument is not a table or a string, the key for a table is not a string or an integer, or the piece looked for in a string is not a string
         * See also: lookup, pick, contains, indexOf
         */
        static Value nativeContain(VM* vm, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("contain expects exactly 2 arguments (table, key)");
            }

            // A proxy (sysData, a component) has its keys behind it, not in fields: it has a key it gives a value for
            if (IS_INSTANCE(args[0]) and vm->asInstance(args[0])->proxyMeta != nullptr and IS_STRING(args[1]))
            {
                return makeBoolValue(not IS_NONE(ComponentProxy::getProperty(vm, vm->asInstance(args[0]), vm->asString(args[1]))));
            }

            // First argument must be an instance (table): a string or an integer key
            if (IS_INSTANCE(args[0]))
            {
                bool known = false;
                const bool exists = keyedValue(vm, vm->asInstance(args[0]), args[1], known) != nullptr;

                if (not known)
                    throw std::runtime_error("contain expects a string or integer key for a table");

                return makeBoolValue(exists);
            }
            else if (IS_STRING(args[0]))
            {
                if (not IS_STRING(args[1]))
                    throw std::runtime_error("contain expects a string to look for in a string");

                std::string value = vm->asString(args[0]);
                std::string key = vm->asString(args[1]);

                // Check if the key exists in the instance's fields
                bool exists = value.find(key) != value.npos;

                return makeBoolValue(exists);

            }
            else
            {
                throw std::runtime_error("contain expects first argument to be a table instance or a string");
            }
        }

        /**
         * Return the value of a key in a table, or a fallback when the table does not have the key
         * Usage: lookup(table, "keyName", fallback)
         *
         * Does what `if (contain(t, k)) return t[k]; return fallback` does, in a single call: the key
         * is looked up only once, and no script function call is needed around the native call.
         *
         * Errors: the first argument is not a table, or the key is not a string or an integer
         * See also: pick, contain
         */
        static Value nativeLookup(VM* vm, int argCount, Value* args)
        {
            if (argCount != 3)
            {
                throw std::runtime_error("lookup expects exactly 3 arguments (table, key, fallback)");
            }

            if (not IS_INSTANCE(args[0]))
            {
                throw std::runtime_error("lookup expects first argument to be a table instance");
            }

            bool known = false;
            const Value* found = keyedValue(vm, vm->asInstance(args[0]), args[1], known);

            if (not known)
                throw std::runtime_error("lookup expects a string or integer key");

            // The arguments are released once the call is over: what is returned is retained
            if (found != nullptr)
                return vm->retainValue(*found);

            return vm->retainValue(args[2]);
        }

        /**
         * Read a field with a default value
         * Usage: pick(table, key, fallback)
         * Returns: table[key], or fallback when the table has no such field or the field holds none
         *
         * Replaces `var found = table[key]; if (typeOf(found) == "none") return fallback`, the most
         * common read in the rules. A list takes an integer index; a negative index counts from the
         * end (-1 is the last entry), and an index out of range in either direction returns the fallback.
         * A table's __get metamethod is not called
         *
         * Errors: the first argument is not a table or a list, a table's key is not a string or an integer, or a list's index is not an integer
         * See also: lookup, contain
         */
        static Value nativePick(VM* vm, int argCount, Value* args)
        {
            if (argCount != 3)
                throw std::runtime_error("pick expects exactly 3 arguments (table, key, fallback)");

            if (IS_INSTANCE(args[0]))
            {
                bool known = false;
                const Value* found = keyedValue(vm, vm->asInstance(args[0]), args[1], known);

                if (not known)
                    throw std::runtime_error("pick expects a string or integer key");

                if (found != nullptr and not IS_NONE(*found))
                    return vm->retainValue(*found);

                return vm->retainValue(args[2]);
            }

            if (IS_VECTOR(args[0]))
            {
                if (not IS_INT(args[1]))
                    throw std::runtime_error("pick expects an integer index for a list");

                const ObjVector* vec = vm->asVector(args[0]);
                int64_t index = AS_INT(args[1]);

                if (index < 0)
                    index += static_cast<int64_t>(vec->fields.size());

                if (index >= 0 and index < static_cast<int64_t>(vec->fields.size()) and not IS_NONE(vec->fields[index]))
                    return vm->retainValue(vec->fields[index]);

                return vm->retainValue(args[2]);
            }

            throw std::runtime_error("pick expects a table or a list");
        }

        /**
         * Find the first entry of a list whose field has a given value
         * Usage: findBy(list, "id", id)
         * Returns: the first table of the list whose field equals the value (compared as == does), or none when no entry matches
         *
         * Replaces a search loop over the list in the script. Entries that are not tables, or that
         * do not have the field, are skipped
         *
         * Errors: the first argument is not a list, or the field name is not a string
         * See also: indexBy
         */
        static Value nativeFindBy(VM* vm, int argCount, Value* args)
        {
            if (argCount != 3)
                throw std::runtime_error("findBy expects exactly 3 arguments (list, field, value)");

            if (not IS_VECTOR(args[0]) or not IS_STRING(args[1]))
                throw std::runtime_error("findBy expects a list and a field name");

            const std::string field = vm->asString(args[1]);

            for (const Value& entry : vm->asVector(args[0])->fields)
            {
                if (not IS_INSTANCE(entry))
                    continue;

                const ObjInstance* instance = vm->asInstance(entry);
                const size_t slot = instance->findField(field);

                if (slot != ObjInstance::npos and AS_BOOL(vm->equalsValues(instance->fieldValue(slot), args[2])))
                    return vm->retainValue(entry);
            }

            return makeNoneValue();
        }

        /**
         * Build a table of a list's entries, keyed by one of their fields
         * Usage: var byId = indexBy(list, "id")
         * Returns: a table that maps the value of each entry's field (a string or an integer) to that entry
         *
         * When several entries have the same key, the first one is kept, as a search would find it.
         * Once the table is built, a findBy over the same list becomes a single field read
         *
         * Errors: the first argument is not a list, or the field name is not a string
         * See also: findBy
         */
        static Value nativeIndexBy(VM* vm, int argCount, Value* args)
        {
            if (argCount != 2)
                throw std::runtime_error("indexBy expects exactly 2 arguments (list, field)");

            if (not IS_VECTOR(args[0]) or not IS_STRING(args[1]))
                throw std::runtime_error("indexBy expects a list and a field name");

            const std::string field = vm->asString(args[1]);

            Value indexValue = vm->createTable();
            ObjInstance* index = vm->asInstance(indexValue);

            for (const Value& entry : vm->asVector(args[0])->fields)
            {
                if (not IS_INSTANCE(entry))
                    continue;

                const ObjInstance* instance = vm->asInstance(entry);
                const size_t slot = instance->findField(field);

                if (slot == ObjInstance::npos)
                    continue;

                const Value key = instance->fieldValue(slot);

                if (IS_INT(key))
                {
                    if (index->findInt(AS_INT(key)) == nullptr)
                        index->addInt(AS_INT(key), vm->retainValue(entry));
                }
                else if (IS_STRING(key))
                {
                    const std::string name = vm->asString(key);

                    if (index->findField(name) == ObjInstance::npos)
                        index->appendNewField(name, vm->retainValue(entry));
                }
            }

            return indexValue;
        }

        /**
         * Make a shallow copy of a table or a list (one level deep)
         * Usage: var after = copy(character)
         * Returns: a new table with the same keys (the fields in the same order, and the integer keys), or a new list
         * with the same entries; the values themselves are shared, not copied
         *
         * Replaces `for (var k : t) { copy[k] = t[k] }`. A copied table keeps the field layout of
         * the original, so it is filled in one step. A copy of a class instance is a plain table
         *
         * Errors: the argument is not a table or a list
         * See also: deepCopy, merge
         */
        static Value nativeCopy(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
                throw std::runtime_error("copy expects exactly 1 argument (a table or a list)");

            if (IS_VECTOR(args[0]))
            {
                Value copyValue = vm->createVector();
                ObjVector* to = vm->asVector(copyValue);
                const ObjVector* from = vm->asVector(args[0]);

                to->fields.reserve(from->fields.size());

                for (const Value& entry : from->fields)
                    to->fields.push_back(vm->retainValue(entry));

                return copyValue;
            }

            if (not IS_INSTANCE(args[0]))
                throw std::runtime_error("copy expects a table or a list");

            ObjInstance* from = vm->asInstance(args[0]);

            Value copyValue = vm->createTable();
            ObjInstance* to = vm->asInstance(copyValue);

            const size_t count = from->fieldCount();

            if (Shape* shape = from->layout())
            {
                to->fillShaped(shape, from->allFieldValues().data(), count, 1);
            }
            else
            {
                to->reserveFields(count);

                for (size_t slot = 0; slot < count; ++slot)
                    to->appendNewField(from->fieldName(slot), from->fieldValue(slot));
            }

            for (Value& value : to->allFieldValues())
                vm->retainValue(value);

            from->forEachInt([vm, to](int64_t key, Value& value) { to->addInt(key, vm->retainValue(value)); });

            return copyValue;
        }

        /**
         * Make a deep copy of a table or a list and everything it contains
         * Usage: deepCopy(value)
         * Returns: a value that shares no table or list with `value`
         *
         * Use it to write to the rows of a `constexpr` table: a `copy` shares everything below its
         * first level, and the compiler rejects writes there
         *
         * Errors: tables and lists nested more than 256 levels deep, or a table that contains itself
         * See also: copy
         */
        static Value nativeDeepCopy(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
                throw std::runtime_error("deepCopy expects exactly 1 argument");

            return deepCopyOf(vm, args[0], 0);
        }

        static Value deepCopyOf(VM* vm, const Value& value, int depth)
        {
            // A table that holds itself would never end
            if (depth > 256)
                throw std::runtime_error("deepCopy: tables nested too deep, or a table that holds itself");

            if (IS_VECTOR(value))
            {
                Value copyValue = vm->createVector();
                ObjVector* to = vm->asVector(copyValue);
                const ObjVector* from = vm->asVector(value);

                to->fields.reserve(from->fields.size());

                for (const Value& entry : from->fields)
                    to->fields.push_back(deepCopyOf(vm, entry, depth + 1));

                return copyValue;
            }

            if (not IS_INSTANCE(value))
                return vm->retainValue(value);

            ObjInstance* from = vm->asInstance(value);

            Value copyValue = vm->createTable();
            ObjInstance* to = vm->asInstance(copyValue);

            const size_t count = from->fieldCount();

            if (Shape* shape = from->layout())
            {
                std::vector<Value> values;
                values.reserve(count);

                for (size_t slot = 0; slot < count; ++slot)
                    values.push_back(deepCopyOf(vm, from->fieldValue(slot), depth + 1));

                to->fillShaped(shape, values.data(), count, 1);
            }
            else
            {
                to->reserveFields(count);

                for (size_t slot = 0; slot < count; ++slot)
                    to->appendNewField(from->fieldName(slot), deepCopyOf(vm, from->fieldValue(slot), depth + 1));
            }

            from->forEachInt([vm, to, depth](int64_t key, Value& entry) { to->addInt(key, deepCopyOf(vm, entry, depth + 1)); });

            return copyValue;
        }

        /**
         * Write the fields of one table into another
         * Usage: merge(into, from)
         * Returns: into, with each key of from set on it, in from's field order (a key that into already has takes from's value)
         *
         * Replaces `for (var k : from) { into[k] = from[k] }`. A __set metamethod is not called
         *
         * Errors: either argument is not a table
         * See also: copy
         */
        static Value nativeMerge(VM* vm, int argCount, Value* args)
        {
            if (argCount != 2)
                throw std::runtime_error("merge expects exactly 2 arguments (into, from)");

            if (not IS_INSTANCE(args[0]) or not IS_INSTANCE(args[1]))
                throw std::runtime_error("merge expects two tables");

            ObjInstance* into = vm->asInstance(args[0]);
            ObjInstance* from = vm->asInstance(args[1]);

            const size_t count = from->fieldCount();

            for (size_t slot = 0; slot < count; ++slot)
            {
                const std::string& name = from->fieldName(slot);
                const Value value = vm->retainValue(from->fieldValue(slot));
                const size_t at = into->findField(name);

                if (at != ObjInstance::npos)
                {
                    vm->releaseAndDelete(into->fieldValueRef(at));
                    into->fieldValueRef(at) = value;
                }
                else
                {
                    into->appendNewField(name, value);
                }
            }

            from->forEachInt([vm, into](int64_t key, Value& entry)
            {
                const Value value = vm->retainValue(entry);

                if (Value* found = into->findInt(key))
                {
                    vm->releaseAndDelete(*found);
                    *found = value;
                }
                else
                {
                    into->addInt(key, value);
                }
            });

            return vm->retainValue(args[0]);
        }

        /**
         * Convert a value to an integer
         * Usage: toInt("42") / toInt(3.7) / toInt(true)
         * Returns: the value as an int (a float is truncated toward zero, a bool becomes 1 or 0); a string that is not a whole number raises an error
         *
         * Spaces around the number in a string are allowed, but any other trailing character is not: "12abc" and "2.5"
         * raise an error (toInt(toFloat("2.5")) truncates the float instead).
         *
         * Errors: a string that is not a whole number, a string or a float outside the int range, or a value that is not a number, a string or a bool (none, a list, a table)
         * See also: toFloat, floor, toString
         */
        static Value nativeToInt(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("toInt expects exactly 1 arguments (value)");
            }

            // Convert string to int (using 47-bit integer range)
            if (IS_STRING(args[0]))
            {
                auto str = vm->asString(args[0]);

                int64_t res = 0;
                size_t consumed = 0;
                try
                {
                    res = std::stoll(str, &consumed);
                }
                catch (const std::out_of_range&)
                {
                    throw std::runtime_error("toInt: " + str + " is past the int range, use toFloat for larger values");
                }
                catch (const std::exception&)
                {
                    throw std::runtime_error("toInt could not convert the string " + str + " to an integer");
                }

                // stoll skips the spaces before the number and stops at the first character that is
                // not a digit: spaces after it are allowed, anything else is refused, like toFloat
                while (consumed < str.size() and std::isspace(static_cast<unsigned char>(str[consumed])))
                    ++consumed;

                if (consumed != str.size())
                    throw std::runtime_error("toInt could not convert the string " + str + " to an integer");

                if (not fitsIntValue(res))
                    throw std::runtime_error("toInt: " + str + " is past the int range, use toFloat for larger values");

                // Use makeIntValue directly to create a 47-bit integer Value
                // This avoids ElementType conversion which would truncate to 32-bit int
                return makeIntValue(res);
            }

            // Default conversion for numeric types
            if (IS_INT(args[0]))
                return args[0];  // Already an integer

            if (IS_DOUBLE(args[0]))
            {
                const double whole = std::trunc(AS_DOUBLE(args[0]));

                if (not doubleFitsInt(whole))
                    throw std::runtime_error("toInt: the float is past the int range");

                return makeIntValue(static_cast<int64_t>(whole));
            }

            if (IS_BOOL(args[0]))
                return makeIntValue(AS_BOOL(args[0]) ? 1 : 0);

            throw std::runtime_error("toInt expects a number, a string or a bool");
        }

        /**
         * Convert a value to a double
         * Usage: toFloat("12.5") / toFloat(3)
         * Returns: the value as a double; a string that is not a number raises an error
         * Errors: a string that is not a number, or a value that is not a number, a string or a bool
         * See also: toInt, toString
         */
        static Value nativeToFloat(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("toFloat expects exactly 1 arguments (value)");
            }

            if (IS_STRING(args[0]))
            {
                auto str = vm->asString(args[0]);

                double res = 0.0;
                size_t consumed = 0;
                try
                {
                    res = std::stod(str, &consumed);
                }
                catch (const std::exception&)
                {
                    throw std::runtime_error("toFloat could not convert the string " + str + " to a number");
                }

                // stod skips the spaces before the number; the ones after it are allowed too, like toInt
                while (consumed < str.size() and std::isspace(static_cast<unsigned char>(str[consumed])))
                    ++consumed;

                if (consumed != str.size())
                    throw std::runtime_error("toFloat could not convert the string " + str + " to a number");

                return makeDoubleValue(res);
            }

            if (IS_DOUBLE(args[0]))
                return args[0];

            if (IS_INT(args[0]))
                return makeDoubleValue(static_cast<double>(AS_INT(args[0])));

            if (IS_BOOL(args[0]))
                return makeDoubleValue(AS_BOOL(args[0]) ? 1.0 : 0.0);

            throw std::runtime_error("toFloat expects a number or a string");
        }

        /**
         * Get the type of a value as a string
         * Usage: typeOf(value)
         * Returns: "int", "double" (a float), "bool", "string", "array" (a list), "table" (a table or a class's instance), "class", "closure" (a script function or a lambda), "native_function" (a native such as print), "bound_method" (a method read off an instance, `a.m`) or "none"
         *
         * The VM's internal values, which a script never holds, return "function" (a function not yet
         * wrapped in a closure), "upvalue" and "unknown".
         */
        static Value nativeTypeOf(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("typeOf expects exactly 1 argument");
            }

            Value v = args[0];
            std::string typeName;

            if (IS_INT(v))
                typeName = "int";
            else if (IS_DOUBLE(v))
                typeName = "double";
            else if (IS_BOOL(v))
                typeName = "bool";
            else if (IS_STRING(v))
                typeName = "string";
            else if (IS_VECTOR(v))
                typeName = "array";
            else if (IS_INSTANCE(v))
                typeName = "table";
            else if (IS_CLASS(v))
                typeName = "class";
            else if (IS_FUNC(v))
                typeName = "function";
            else if (IS_CLOSURE(v))
                typeName = "closure";
            else if (IS_NAT_FUNC(v))
                typeName = "native_function";
            else if (IS_BOUND_METHOD(v))
                typeName = "bound_method";
            else if (IS_UPVALUE(v))
                typeName = "upvalue";
            else if (IS_NONE(v))
                typeName = "none";
            else
                typeName = "unknown";

            return vm->createString(typeName);
        }

    public:
        // The list functions are a list's methods too (`v.push(x)`): the VM calls them for it

        /**
         * Get the length of an array or string, or how many entries a table holds
         * Usage: len(array), len(string) or len(table)
         * Returns: integer length
         * Errors: the value is not a list, a string or a table (an instance of a class is not a table)
         * See also: strlen
         */
        static Value nativeLen(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("len expects exactly 1 argument (array, table or string)");
            }

            if (IS_VECTOR(args[0]))
            {
                ObjVector* vec = vm->asVector(args[0]);
                return makeIntValue(vec->fields.size());
            }
            else if (IS_STRING(args[0]))
            {
                // A long string is measured where it lives, a copy would be as long as it is
                if (IS_LONG_STRING(args[0]))
                    return makeIntValue(vm->asStringPtr(args[0])->size());

                auto str = vm->asString(args[0]);
                return makeIntValue(str.size());
            }
            else if (IS_INSTANCE(args[0]) and vm->asInstance(args[0])->klass and vm->asInstance(args[0])->klass->name == "__Table")
            {
                return makeIntValue(vm->asInstance(args[0])->entryCount());
            }
            else
            {
                throw std::runtime_error("len expects an array, a table or a string, got " + std::string(valueTypeName(args[0])));
            }

            return makeIntValue(0); // Unreachable, but silences compiler warning
        }

        /**
         * Push an element to the end of an array
         * Usage: push(array, value)
         * Returns: the array (for chaining)
         * Errors: the first argument is not a list
         * See also: pop, insert
         */
        static Value nativePush(VM* vm, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("push expects exactly 2 arguments (array, value)");
            }

            if (not IS_VECTOR(args[0]))
            {
                throw std::runtime_error("push expects first argument to be an array");
            }

            ObjVector* vec = vm->asVector(args[0]);
            vec->fields.push_back(vm->retainValue(args[1]));

            // Retain before returning because VM will release all arguments
            return vm->retainValue(args[0]);
        }

        /**
         * Pop an element from the end of an array
         * Usage: pop(array)
         * Returns: the popped value
         * Errors: the list is empty, or the argument is not a list
         * See also: push, removeAt
         */
        static Value nativePop(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("pop expects exactly 1 argument (array)");
            }

            if (not IS_VECTOR(args[0]))
            {
                throw std::runtime_error("pop expects an array");
            }

            ObjVector* vec = vm->asVector(args[0]);
            if (vec->fields.empty())
            {
                throw std::runtime_error("pop called on empty array");
            }

            Value value = vec->fields.back();
            vec->fields.pop_back();

            // The list's reference is the result's now: it no longer holds the value
            return value;
        }

        // Values ascending, in place: numbers before strings, a number by its value, a string by its text
        static void sortAscending(VM* vm, std::vector<Value>& values)
        {
            auto valueOf = [](const Value& v) { return IS_INT(v) ? static_cast<double>(AS_INT(v)) : AS_DOUBLE(v); };

            std::stable_sort(values.begin(), values.end(), [&](const Value& a, const Value& b) {
                if (IS_STRING(a) != IS_STRING(b))
                    return IS_STRING(b);

                if (IS_STRING(a))
                    return std::string(vm->asString(a)) < std::string(vm->asString(b));

                return valueOf(a) < valueOf(b);
            });
        }

        // Values in the order `before` gives (before(a, b) true when a goes first), stable: a merge
        // sort of our own, as the function may answer anything (std::stable_sort trusts its compare)
        static void sortBy(VM* vm, std::vector<Value>& values, const Value& before)
        {
            std::vector<Value> merged(values.size());

            for (size_t width = 1; width < values.size(); width *= 2)
            {
                for (size_t lo = 0; lo < values.size(); lo += 2 * width)
                {
                    const size_t mid = std::min(lo + width, values.size());
                    const size_t hi = std::min(lo + 2 * width, values.size());
                    size_t i = lo, j = mid, k = lo;

                    while (i < mid and j < hi)
                    {
                        const Value pair[2] = {values[j], values[i]};
                        const Value answer = vm->callFromNative(before, 2, pair);
                        const bool first = isValueTrue(answer);

                        vm->releaseAndDelete(answer);

                        merged[k++] = first ? values[j++] : values[i++];
                    }

                    while (i < mid)
                        merged[k++] = values[i++];

                    while (j < hi)
                        merged[k++] = values[j++];
                }

                // Each pass a whole permutation: what an error leaves in `values` is all there
                values.swap(merged);
            }
        }

        /**
         * Sort a list, or the keys of a table
         * Usage: sort(list), sort(list, before), sort(table), sort(table, before)
         * Returns: the list, sorted in place; for a table, a new list of its keys (the table is not changed)
         *
         * Without `before`, the order is ascending, with numbers before strings. With it, before(a, b)
         * returns true when a goes before b; the sort is stable, so equal values keep their order:
         *   sort(words, fun(a, b) { return strlen(a) < strlen(b) })
         *   var names = sort(counts, fun(a, b) { return counts[a] > counts[b] })
         *
         * Errors: the first argument is not a list or a table, the second is not a function, a list sorted without a function does not hold only numbers or only strings, the function raises an error, or the function changes the list's length
         */
        static Value nativeSort(VM* vm, int argCount, Value* args)
        {
            if ((argCount != 1 and argCount != 2) or not (IS_VECTOR(args[0]) or IS_INSTANCE(args[0])))
                throw std::runtime_error("sort expects a list or a table, and a function to order them by if any");

            if (argCount == 2 and not (IS_CLOSURE(args[1]) or IS_NAT_FUNC(args[1]) or IS_BOUND_METHOD(args[1])))
                throw std::runtime_error("sort expects a function as its second argument");

            // What is sorted, each a reference of its own: the function may change the list meanwhile
            std::vector<Value> values;

            if (IS_VECTOR(args[0]))
            {
                const ObjVector* vec = vm->asVector(args[0]);

                if (argCount == 1)
                {
                    bool numbers = true, strings = true;

                    for (const Value& v : vec->fields)
                    {
                        numbers = numbers and (IS_INT(v) or IS_DOUBLE(v));
                        strings = strings and IS_STRING(v);
                    }

                    if (not numbers and not strings)
                        throw std::runtime_error("sort expects all numbers or all strings, or a function to order them by");
                }

                values.reserve(vec->fields.size());

                for (const Value& v : vec->fields)
                    values.push_back(vm->retainValue(v));
            }
            else
            {
                ObjInstance* table = vm->asInstance(args[0]);

                values.reserve(table->entryCount());

                table->forEachInt([&values](int64_t key, Value&) { values.push_back(makeIntValue(key)); });

                for (size_t slot = 0; slot < table->fieldCount(); ++slot)
                    values.push_back(vm->createString(table->fieldName(slot)));
            }

            if (argCount == 1)
                sortAscending(vm, values);
            else
            {
                try
                {
                    sortBy(vm, values, args[1]);
                }
                catch (...)
                {
                    // The stack may be gone (ScriptError): only what is ours is let go
                    for (const Value& v : values)
                        vm->releaseAndDelete(v);

                    throw;
                }
            }

            if (IS_INSTANCE(args[0]))
            {
                Value keys = vm->createVector();
                vm->asVector(keys)->fields = std::move(values);

                return keys;
            }

            ObjVector* vec = vm->asVector(args[0]);

            if (vec->fields.size() != values.size())
            {
                for (const Value& v : values)
                    vm->releaseAndDelete(v);

                throw std::runtime_error("sort: the list was changed by the function ordering it");
            }

            for (const Value& v : vec->fields)
                vm->releaseAndDelete(v);

            vec->fields = std::move(values);

            return vm->retainValue(args[0]);
        }

        // sort(list) where the compiler proved the list holds numbers only (NativeOverloadsPass): ordered
        // as sort orders numbers, stable, by their values as doubles, with no scan of what it holds. A
        // script may call it by its hidden name: what it is given is checked, what the list holds is not
        static Value nativeSortNumbers(VM* vm, int argCount, Value* args)
        {
            if (argCount != 1 or not IS_VECTOR(args[0]))
                throw std::runtime_error("sort@0 expects exactly 1 list of numbers");

            ObjVector* vec = vm->asVector(args[0]);
            auto valueOf = [](const Value& v) { return IS_INT(v) ? static_cast<double>(AS_INT(v)) : AS_DOUBLE(v); };

            std::stable_sort(vec->fields.begin(), vec->fields.end(), [&](const Value& a, const Value& b) { return valueOf(a) < valueOf(b); });

            return vm->retainValue(args[0]);
        }

        /**
         * Insert a value into a list at an index, shifting the following entries up by one
         * Usage: insert(list, index, value)
         * Returns: the list; an index past its length raises an error
         * Errors: the first argument is not a list, the index is not an integer, or the index is below 0 or greater than the list's length
         * See also: push, removeAt
         */
        static Value nativeInsert(VM* vm, int argCount, Value* args)
        {
            if (argCount != 3)
            {
                throw std::runtime_error("insert expects exactly 3 arguments (array, index, value)");
            }

            if (not IS_VECTOR(args[0]))
            {
                throw std::runtime_error("insert expects first argument to be an array");
            }

            if (not IS_INT(args[1]))
            {
                throw std::runtime_error("insert expects second argument to be an integer index");
            }

            ObjVector* vec = vm->asVector(args[0]);
            int64_t index = AS_INT(args[1]);

            if (index < 0 or index > static_cast<int64_t>(vec->fields.size()))
            {
                throw std::runtime_error("insert index out of bounds");
            }

            vec->fields.insert(vec->fields.begin() + index, vm->retainValue(args[2]));

            // Retain before returning because VM will release all arguments
            return vm->retainValue(args[0]);
        }

        /**
         * Remove an element at a specific index from an array
         * Usage: removeAt(array, index)
         * Returns: the removed value
         * Errors: the first argument is not a list, the index is not an integer, or the index is below 0 or not less than the list's length
         * See also: pop, insert
         */
        static Value nativeRemoveAt(VM* vm, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("removeAt expects exactly 2 arguments (array, index)");
            }

            if (not IS_VECTOR(args[0]))
            {
                throw std::runtime_error("removeAt expects first argument to be an array");
            }

            if (not IS_INT(args[1]))
            {
                throw std::runtime_error("removeAt expects second argument to be an integer index");
            }

            ObjVector* vec = vm->asVector(args[0]);
            int64_t index = AS_INT(args[1]);

            if (index < 0 or index >= static_cast<int64_t>(vec->fields.size()))
            {
                throw std::runtime_error("removeAt index out of bounds");
            }

            Value value = vec->fields[index];
            vec->fields.erase(vec->fields.begin() + index);

            return value;
        }
    };
}