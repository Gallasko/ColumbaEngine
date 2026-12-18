#pragma once

#include <vector>
#include <cstdint>
#include <cstddef>

#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include "object.h"

#include "Memory/elementtype.h"
#include "Memory/memorypool.h"
#include "counted_pool.h"

namespace pg
{
    enum class OpCode : uint8_t
    {
        OP_Return = 0,         // Pop the return value, close the frame's upvalues, discard the frame (callee, arguments, locals) and push the return value for the caller
        OP_Constant,           // Push constants[<1-byte index>]
        OP_LongConstant,       // Push constants[<3-byte index, high byte first>] (used for the constants at index 256 and above)
        OP_Constant_String,  // Unused. The compiler never emits it and the VM registers no handler for it; it is kept so that the numbers of the following opcodes do not change
        OP_Negate,             // Pop a value and push its negation (unary minus)
        OP_Add,                // Pop b then a, push a + b (adds two numbers or concatenates two strings)
        OP_Subtract,           // Pop b then a, push a - b
        OP_Multiply,           // Pop b then a, push a * b
        OP_Divide,             // Pop b then a, push a / b (integer division when both are ints)
        OP_Modulo,             // Pop b then a, push a % b
        OP_True,               // Push true
        OP_False,              // Push false
        OP_Not,                // Pop a bool or none and push its logical negation (`not`); any other type raises a runtime error
        OP_And,                // No longer emitted (`and` compiles to a Long_Jump_If_False short-circuit). The VM still pops b then a and pushes a and b, with both operands evaluated
        OP_Or,                 // No longer emitted (`or` compiles to a Long_Jump_If_False + Long_Jump short-circuit). The VM still pops b then a and pushes a or b
        OP_Equal,              // Pop b then a, push a == b
        OP_NotEqual,           // Pop b then a, push a != b
        OP_Greater,            // Pop b then a, push a > b
        OP_GreaterEqual,       // Pop b then a, push a >= b
        OP_Less,               // Pop b then a, push a < b
        OP_LessEqual,          // Pop b then a, push a <= b
        OP_Pop,                // Pop the top value and release it
        OP_Define_Global,      // Pop the global's name (a string constant), then pop the value below it, and define the global with that value
        OP_Get_Global,         // Replace the global's name on top of the stack with the global's value (a runtime error when the global is undefined)
        OP_Set_Global,         // Pop the global's name and assign the value now on top of the stack to that existing global; the value stays on the stack
        OP_Get_Local,          // Push local <1-byte slot> of the current frame
        OP_Set_Local,          // Store the top of the stack in local <1-byte slot>; the value stays on the stack
        OP_Jump_If_False,      // If the top of the stack is falsy, jump forward <2-byte offset> from the next instruction; the condition stays on the stack
        OP_Long_Jump_If_False, // If the top of the stack is falsy, jump forward <4-byte offset>; the condition stays on the stack (used for the `and`/`or` short-circuit)
        OP_Jump,               // Jump forward <2-byte offset, high byte first> from the next instruction
        OP_Long_Jump,          // Jump forward <4-byte offset, high byte first> from the next instruction
        OP_Loop,               // Jump backward <2-byte offset, high byte first> from the next instruction (a loop's back edge)
        OP_Long_Loop,          // Jump backward <4-byte offset, high byte first> from the next instruction (a loop's back edge)
        OP_Debug_Print,        // Pop a value and append its text and a newline to the VM's testOutput buffer, not stdout (`__dprint(x)`)

        OP_Post_Incr_Global,   // Pop a global's name and add 1 to that global without pushing a result (`x++`; the old value was pushed by an earlier instruction)
        OP_Incr_Global,        // Pop a global's name, add 1 to that global and push the new value (`++x`)
        OP_Post_Incr_Local,    // Pop a local's slot (an int value) and add 1 to that local without pushing a result (`i++`; the old value was pushed by an earlier instruction)
        OP_Incr_Local,         // Pop a local's slot (an int value), add 1 to that local and push the new value (`++i`)
        OP_Post_Decr_Global,   // Pop a global's name and subtract 1 from that global without pushing a result (`x--`; the old value was pushed by an earlier instruction)
        OP_Decr_Global,        // Pop a global's name, subtract 1 from that global and push the new value (`--x`)
        OP_Post_Decr_Local,    // Pop a local's slot (an int value) and subtract 1 from that local without pushing a result (`i--`; the old value was pushed by an earlier instruction)
        OP_Decr_Local,         // Pop a local's slot (an int value), subtract 1 from that local and push the new value (`--i`)

        OP_Call,               // Call the value below the <1-byte arg count> arguments (a closure, native, class or bound method); the result replaces the callee and the arguments
        OP_Invoke,             // Call method <constantStrings index> with <arg count> arguments on the receiver below them; the result replaces the receiver and the arguments
        OP_Closure,            // Push a closure of the function constants[<1-byte index>]; the instruction is followed by an <isLocal> <index> byte pair per upvalue

        OP_Get_Upvalue,        // Push upvalue <1-byte index> of the running closure
        OP_Set_Upvalue,        // Store the top of the stack in upvalue <1-byte index> of the running closure; the value stays on the stack

        OP_Close_Upvalue,      // Close the upvalues capturing the top stack slot (a captured local leaving scope), then pop it

        OP_Class,              // Push a new class named constants[<1-byte index>]

        OP_Set_Property,       // Pop the value, then the instance, set field <constantStrings index> (or call __set), and push the value back
        OP_Get_Property,       // Pop an instance and push its field <constantStrings index>; without such a field, push the result of __get, else a bound method, else none

        OP_Method,             // Pop a closure and add it as method constants[<1-byte index>] of the class below it, which stays on the stack

        OP_Short_Int,          // Push the int <1-byte operand> (0..255); SimplifyConstantToShort emits it in place of an OP_Constant of a small int

        // Optimized opcodes can be added here

        OP_PopN,               // Pop N values from the stack (the operand is the number of values to pop)

        OP_Define_Constant_Global,    // Define the global named constants[<byte 2>] with the value constants[<byte 1>] (Constant, Constant and Define_Global fused)
        OP_Get_Constant_Global,       // Push the value of the global named constants[<1-byte index>] (Constant and Get_Global fused)
        OP_Set_Constant_Global,       // Assign constants[<byte 1>] to the existing global named constants[<byte 2>] and push the value (Constant, Constant and Set_Global fused)

        OP_Define_Global_Non_Popping, // Pop the global's name and define the global with the value below it, which stays on the stack (Define_Global and Get_Global fused)

        OP_AddLL,      // Push the sum of two local variables (OP_Add specialized for two locals)
        OP_SubtractLL, // Push the difference of two local variables (OP_Subtract specialized for two locals)

        OP_SubtractLC, // Push a local variable minus a constant (OP_Subtract specialized for a local and a constant)
        OP_SubtractCL, // Push a constant minus a local variable (OP_Subtract specialized for a constant and a local)

        OP_LessEqualLL,// Compare two local variables with <= (OP_LessEqual specialized for two locals by the peephole pass)
        OP_LessLL,     // Compare two local variables with < (OP_Less specialized for two locals by the peephole pass)

        OP_Set_Local_Pop, // Set_Local and Pop fused (a peephole for an assignment statement)

        // Control flow
        OP_Jump_If_False_Popping,      // Pop the condition and jump forward if it is false (used for while loops and if statements)
        OP_Long_Jump_If_False_Popping, // Pop the condition and jump forward if it is false, with a 4-byte offset (for long jumps in loops and ifs)

        // Backward conditional branch used by the loop-rotation pass: pop the
        // condition and, if true, jump BACKWARD to the loop body (like OP_Loop).
        // Replaces the test-at-top guard + unconditional OP_Loop with a single
        // test-at-bottom branch.
        OP_Jump_If_True_Popping,       // Pop the condition and jump backward if it is true
        OP_Long_Jump_If_True_Popping,  // Pop the condition and jump backward if it is true, with a 4-byte offset

        // Table operations
        OP_Build_Vector,  // Pop <pair count> value and index pairs and push a new list built from them
        OP_Build_Table,   // Pop <pair count> value and key pairs and push a new table built from them
        OP_Get_Index,     // Read the entry table[index], whose key is computed at run time
        OP_Set_Index,     // Write val to the entry table[index] (table[index] = val), whose key is computed at run time

        // Iterator operations
        OP_Get_Iterator,  // Push the initial iterator state above the table on top of the stack (a runtime error when it is not a table)
        OP_Iterator_Next, // Advance the iterator state and push the next key, or push false when the iteration is done
        OP_Table_Size,    // Pop a table or a list and push its size (its number of entries)
        OP_Table_At,      // Pop an index, then a table, and push the table's key at that position (for a list, the element at that index)

        // Module operations
        OP_Import,        // No longer emitted (an import compiles to the module's own function); the VM raises a runtime error that asks to recompile the script

        // Register-based opcodes (direct slot access, no push/pop)
        OP_Load_Constant_R,  // Load a constant into a register: <dest_slot> <const_index>
        OP_Move_R,           // Copy a register into another: <dest_slot> <src_slot>
        OP_Add_RRR,          // Add two registers into a third: <dest_slot> <src1_slot> <src2_slot>
        OP_Less_RR,          // Compare two registers with <: <src1_slot> <src2_slot> (the result is pushed for a jump)
        OP_Incr_R,           // Increment a register: <slot>
        OP_Less_RRR,         // Compare two registers with < into a third: <dest_slot> <src1_slot> <src2_slot> (nothing is pushed)
        OP_Jump_If_False_R,  // Jump if a register is false: <slot> <offset_high> <offset_low>

        // Appended after the existing opcodes so that already compiled .pgc files keep their numbering
        OP_None,             // Push the none value
        OP_Get_Long_Constant_Global, // Push the value of a global whose name is a constant at index 256 or above: <3-byte constant index> (ConstantVarAccess)
        OP_Global_Missing,   // Pop a global's name and push true on the script's first run on this VM, or false once the global is kept (used by `const` and a kept `fun`)
        OP_Has_Iter,         // Pop a value and push true when it is an instance whose class has a __iter method (for-in)
        OP_Has_Next,         // Pop a value and push true when it is an instance whose class has a __next method (for-in)
        OP_Peek,             // Push a copy of the value <distance> positions below the top of the stack (`f()[0] += 1`)
        OP_Drop_Under,       // Remove the <count> values below the top of the stack; the top value stays (`f()[0]++`)
        OP_Convert,          // Convert the top of the stack in place to the type given by a type specifier: <constantStrings index of its text>
        OP_Check_Distinct,   // Raise a runtime error when the top of the stack and a local are the same list or table: <slot> <constantStrings index of the message>
        OP_Native_Or_Closure, // Pop the name and hash above a closure and replace the closure with the C++ function registered for (name, hash), if any; used when a native fun is defined (aot/registry.h)
        OP_List_Push,        // Pop a value and append it to the list in local <slot> (a `v.push(x)` statement); when the local is not a list or __push is not the native push, call __push(v, x) instead and discard its result

        // Long forms: the same instruction as the short opcode named, with a 3-byte operand (high byte first) for an
        // index past 255. The decoder records each one as its short opcode
        OP_Long_Closure,        // OP_Closure of the function constants[<3-byte index>]; the instruction is followed by an <isLocal> <index> byte pair per upvalue
        OP_Long_Class,          // OP_Class named constants[<3-byte index>]
        OP_Long_Method,         // OP_Method named constants[<3-byte index>]
        OP_Long_Get_Property,   // OP_Get_Property of field <3-byte constantStrings index>
        OP_Long_Set_Property,   // OP_Set_Property of field <3-byte constantStrings index>
        OP_Long_Invoke,         // OP_Invoke of method <3-byte constantStrings index> with <arg count> arguments
        OP_Long_Convert,        // OP_Convert to the type given by <3-byte constantStrings index of its text>
        OP_Long_Check_Distinct, // OP_Check_Distinct of <slot> with the message <3-byte constantStrings index>

        // A literal of more than 255 entries is built 255 at a time, so the stack never holds more than one batch
        OP_Extend_Vector,       // Pop <pair count> value and index pairs and add them to the list below them, which stays on the stack
        OP_Extend_Table,        // Pop <pair count> value and key pairs and add them to the table below them, which stays on the stack

        OP_Custom = 255, // Custom opcode for extensions (not used by core VM)
    };

    // The largest index a long operand holds: three bytes
    constexpr size_t kMaxLongOperand = 0xFFFFFF;

    // The entries a literal pushes before they are built (OP_Build_Vector / OP_Build_Table) or added (OP_Extend_Vector /
    // OP_Extend_Table): the count fits a byte, and the stack holds no more than this many pairs for one literal
    constexpr size_t kLiteralBatch = 255;

    // The opcode a long form stands for (OP_Long_Get_Property gives OP_Get_Property); any other opcode is returned as is
    inline OpCode shortFormOf(OpCode op)
    {
        switch (op)
        {
            case OpCode::OP_Long_Closure: return OpCode::OP_Closure;
            case OpCode::OP_Long_Class: return OpCode::OP_Class;
            case OpCode::OP_Long_Method: return OpCode::OP_Method;
            case OpCode::OP_Long_Get_Property: return OpCode::OP_Get_Property;
            case OpCode::OP_Long_Set_Property: return OpCode::OP_Set_Property;
            case OpCode::OP_Long_Invoke: return OpCode::OP_Invoke;
            case OpCode::OP_Long_Convert: return OpCode::OP_Convert;
            case OpCode::OP_Long_Check_Distinct: return OpCode::OP_Check_Distinct;
            default: return op;
        }
    }

    struct Chunk
    {
        std::vector<uint8_t> code;

        std::vector<Value> constants;

        // findConstant's index of `constants`: hash -> position, for the first constantsIndexed of them,
        // hashed with constantIndexPool. A long string's hash is of its text when it was indexed; valuesEqual
        // always confirms a candidate, so a stale hash can only miss a twin, never merge two constants that differ
        std::unordered_multimap<size_t, uint32_t> constantIndex;
        size_t constantsIndexed = 0;
        CountedPool<std::string>* constantIndexPool = nullptr;

        std::vector<int> lines;

        // Track which native modules were imported during compilation
        // These need to be loaded when executing cached bytecode
        // Note: Imports are always global (added to VM globals), even if written in local scopes
        std::vector<std::string> importedModules;

        // Constant strings (for interned string values) - stored per chunk
        // All compile-time string constants are stored here and referenced by index
        std::vector<std::string> constantStrings;

        // Note: With NaN-boxing and pool-based memory, constants don't need cleanup in destructor
        // The VM's pools handle all memory management via reference counting

        // Helper function to compare two values for semantic equality
        // For primitives (int, bool, double), compares bit patterns
        // For strings, compares actual string content (requires stringPool)
        bool valuesEqual(Value a, Value b, CountedPool<std::string>* stringPool = nullptr) const
        {
            // Fast path: if bit patterns match, they're definitely equal
            if (a == b) return true;

            // For non-string types, only bit pattern equality matters
            if (not IS_STRING(a) or not IS_STRING(b))
                return false;

            // Handle different string types properly
            bool aIsSmall = IS_SMALL_STRING(a);
            bool bIsSmall = IS_SMALL_STRING(b);
            bool aIsInterned = IS_INTERNED_STRING(a);
            bool bIsInterned = IS_INTERNED_STRING(b);
            bool aIsLong = IS_LONG_STRING(a);
            bool bIsLong = IS_LONG_STRING(b);

            // Small strings: compare inline data directly
            if (aIsSmall and bIsSmall)
            {
                return AS_SMALL_STRING(a) == AS_SMALL_STRING(b);
            }

            // Interned strings: compare indices (they reference chunk.constantStrings)
            if (aIsInterned and bIsInterned)
            {
                return AS_INTERNED_STRING_INDEX(a) == AS_INTERNED_STRING_INDEX(b);
            }

            // Long strings: compare content from string pool
            if (aIsLong and bIsLong and stringPool)
            {
                const auto* strA = static_cast<const std::string*>(HEAP_PTR(a));
                const auto* strB = static_cast<const std::string*>(HEAP_PTR(b));

                return *strA == *strB;
            }

            // Mixed string types are never equal
            // (We don't compare content across different representations)
            return false;
        }

        CountedPool<std::string>* stringPool = nullptr;  // Set by compiler/VM for string comparison

        /**
         * @brief A hash of what valuesEqual compares: two values it finds equal hash alike
         *
         * Small strings by their characters, interned ones by their index, long ones by their text
         * in the string pool (when valuesEqual could read it there), anything else by its bits.
         */
        size_t constantHash(Value v) const
        {
            if (IS_SMALL_STRING(v))
                return std::hash<std::string>{}(AS_SMALL_STRING(v));

            if (IS_INTERNED_STRING(v))
                return std::hash<uint64_t>{}(0x1000000000ull | AS_INTERNED_STRING_INDEX(v));

            if (IS_LONG_STRING(v) and stringPool)
                return std::hash<std::string_view>{}(*static_cast<const std::string*>(HEAP_PTR(v)));

            return std::hash<uint64_t>{}(v);
        }

        /**
         * @brief The first constant valuesEqual finds equal to value, or -1: what a scan of every
         * constant from the first would find, through a hash index of them
         *
         * The index follows `constants` as it grows, from here or from outside (a .pgc read), and is
         * built again when it shrank or the string pool changed.
         */
        int64_t findConstant(Value value)
        {
            if (constantIndexPool != stringPool or constantsIndexed > constants.size())
            {
                constantIndex.clear();
                constantsIndexed = 0;
                constantIndexPool = stringPool;
            }

            for (; constantsIndexed < constants.size(); ++constantsIndexed)
                constantIndex.emplace(constantHash(constants[constantsIndexed]), static_cast<uint32_t>(constantsIndexed));

            int64_t found = -1;

            auto range = constantIndex.equal_range(constantHash(value));

            for (auto it = range.first; it != range.second; ++it)
            {
                if ((found < 0 or it->second < found) and valuesEqual(constants[it->second], value, stringPool))
                    found = it->second;
            }

            return found;
        }

        size_t addConstant(const Value& value, int line)
        {
            // Check if constant already exists
            if (auto existing = findConstant(value); existing >= 0)
            {
                // Found existing constant, emit code to load it
                size_t cIndex = static_cast<size_t>(existing);
                if (cIndex > 255)
                {
                    addCode(OpCode::OP_LongConstant, line);
                    addCode((cIndex >> 16) & 0xFF, line);
                    addCode((cIndex >> 8) & 0xFF, line);
                    addCode(cIndex & 0xFF, line);
                }
                else
                {
                    addCode(OpCode::OP_Constant, line);
                    addCode(cIndex, line);
                }
                return code.size() - 1;
            }

            // Constant doesn't exist, add it
            constants.push_back(value);
            auto cIndex = constants.size() - 1;

            // If more than 256 constants in one chunk, we can't store the index in one byte
            // So we store it as a 4 bytes instruction (OpLongConstant, byte1, byte2, byte3, with the 3 bytes forming the constant index)
            if (cIndex > 255)
            {
                addCode(OpCode::OP_LongConstant, line);
                addCode((cIndex >> 16) & 0xFF, line);
                addCode((cIndex >> 8) & 0xFF, line);
                addCode(cIndex & 0xFF, line);
            }
            else if (cIndex > 0xFFFFFF)
            {
                // Should never happen
                throw std::runtime_error("Too many constants in one chunk (> 16 millions)");
            }
            else
            {
                addCode(OpCode::OP_Constant, line);
                addCode(cIndex, line);
            }

            return code.size() - 1;
        }

        // Add constant to array without emitting opcodes (for instructions like OP_Closure). An index past 255 is
        // written with the long form of the instruction (CParser::writeIndexed)
        size_t addConstantIndex(const Value& value)
        {
            // Check if constant already exists
            if (auto existing = findConstant(value); existing >= 0)
                return static_cast<size_t>(existing);

            if (constants.size() > kMaxLongOperand)
                throw std::runtime_error("Too many constants in one chunk (> 16 millions)");

            // Constant doesn't exist, add it
            constants.push_back(value);

            return constants.size() - 1;
        }

        size_t addCode(const OpCode& op, int line)
        {
            code.push_back(static_cast<uint8_t>(op));
            lines.push_back(line);

            return code.size() - 1;
        }

        size_t addCode(uint8_t byte, int line)
        {
            code.push_back(byte);
            lines.push_back(line);

            return code.size() - 1;
        }

        void clear()
        {
            code.clear();
            constants.clear();
            lines.clear();

            constantIndex.clear();
            constantsIndexed = 0;
        }
    };

    // Utility function to get the size of an instruction in bytes
    inline int getInstructionSize(OpCode opcode)
    {
        switch (opcode)
        {
            case OpCode::OP_Constant:
            case OpCode::OP_Get_Local:
            case OpCode::OP_Set_Local:
            case OpCode::OP_Get_Upvalue:
            case OpCode::OP_Set_Upvalue:
            case OpCode::OP_Get_Property:
            case OpCode::OP_Set_Property:
            case OpCode::OP_Call:
            case OpCode::OP_Short_Int:
            case OpCode::OP_Peek:
            case OpCode::OP_Drop_Under:
            case OpCode::OP_Convert:
            case OpCode::OP_List_Push:
                return 2; // opcode + 1 byte operand

            case OpCode::OP_Define_Global:
            case OpCode::OP_Define_Global_Non_Popping:
            case OpCode::OP_Get_Global:
            case OpCode::OP_Set_Global:
            case OpCode::OP_Return:
            case OpCode::OP_Negate:
            case OpCode::OP_Add:
            case OpCode::OP_Subtract:
            case OpCode::OP_Multiply:
            case OpCode::OP_Divide:
            case OpCode::OP_Modulo:
            case OpCode::OP_True:
            case OpCode::OP_False:
            case OpCode::OP_None:
            case OpCode::OP_Global_Missing:
            case OpCode::OP_Has_Iter:
            case OpCode::OP_Has_Next:
            case OpCode::OP_Not:
            case OpCode::OP_And:
            case OpCode::OP_Or:
            case OpCode::OP_Equal:
            case OpCode::OP_NotEqual:
            case OpCode::OP_Greater:
            case OpCode::OP_GreaterEqual:
            case OpCode::OP_Less:
            case OpCode::OP_LessEqual:
            case OpCode::OP_Pop:
            case OpCode::OP_Debug_Print:
            case OpCode::OP_Post_Incr_Global:
            case OpCode::OP_Incr_Global:
            case OpCode::OP_Post_Incr_Local:
            case OpCode::OP_Incr_Local:
            case OpCode::OP_Post_Decr_Global:
            case OpCode::OP_Decr_Global:
            case OpCode::OP_Post_Decr_Local:
            case OpCode::OP_Decr_Local:
            case OpCode::OP_Close_Upvalue:
                return 1; // opcode only, no operand

            case OpCode::OP_LongConstant:
                return 4; // opcode + 3 byte operand

            case OpCode::OP_Jump_If_False:
            case OpCode::OP_Jump_If_False_Popping:
            case OpCode::OP_Jump_If_True_Popping:
            case OpCode::OP_Jump:
            case OpCode::OP_Loop:
                return 3; // opcode + 2 byte operand

            case OpCode::OP_Long_Jump_If_False:
            case OpCode::OP_Long_Jump_If_False_Popping:
            case OpCode::OP_Long_Jump_If_True_Popping:
            case OpCode::OP_Long_Jump:
            case OpCode::OP_Long_Loop:
                return 5; // opcode + 4 byte operand

            case OpCode::OP_Closure:
            case OpCode::OP_Method:
                return 2; // opcode + 1 byte operand (constant index), plus upvalue bytes handled separately

            case OpCode::OP_Invoke:
                return 3;

            case OpCode::OP_PopN:
                return 2; // opcode + 1 byte operand (number of values to pop)

            case OpCode::OP_AddLL:
            case OpCode::OP_SubtractLL:
            case OpCode::OP_SubtractLC:
            case OpCode::OP_SubtractCL:
            case OpCode::OP_LessEqualLL:
            case OpCode::OP_LessLL:
            case OpCode::OP_Check_Distinct:
                return 3; // opcode + 2 byte operands (local variable indices)

            case OpCode::OP_Set_Local_Pop:
                return 2; // opcode + 1 byte (slot)

            case OpCode::OP_Define_Constant_Global:
            case OpCode::OP_Set_Constant_Global:
                return 3; // opcode + 2 byte operand (constant index)

            case OpCode::OP_Get_Constant_Global:
                return 2; // opcode + 1 byte operand (constant index)

            case OpCode::OP_Get_Long_Constant_Global:
                return 4; // opcode + 3 byte operand (constant index, as OP_LongConstant's)

            case OpCode::OP_Class:
                return 2; // opcode + 1 byte operand (constant index for class name)

            case OpCode::OP_Build_Vector:
            case OpCode::OP_Build_Table:
            case OpCode::OP_Extend_Vector:
            case OpCode::OP_Extend_Table:
                return 2; // opcode + 1 byte operand (pair count)

            case OpCode::OP_Long_Closure:
            case OpCode::OP_Long_Class:
            case OpCode::OP_Long_Method:
            case OpCode::OP_Long_Get_Property:
            case OpCode::OP_Long_Set_Property:
            case OpCode::OP_Long_Convert:
                return 4; // opcode + 3 byte operand (OP_Long_Closure's upvalue bytes are handled separately)

            case OpCode::OP_Long_Invoke:
                return 5; // opcode + 3 byte name index + arg count

            case OpCode::OP_Long_Check_Distinct:
                return 5; // opcode + slot + 3 byte message index

            case OpCode::OP_Get_Index:
            case OpCode::OP_Set_Index:
                return 1; // opcode only

            case OpCode::OP_Get_Iterator:
            case OpCode::OP_Iterator_Next:
            case OpCode::OP_Table_Size:
            case OpCode::OP_Table_At:
                return 1; // opcode only

            case OpCode::OP_Import:
                return 1; // opcode only (module name is on stack)

            // Register-based opcodes
            case OpCode::OP_Load_Constant_R:
                return 3; // opcode + dest_slot + const_index
            case OpCode::OP_Move_R:
                return 3; // opcode + dest_slot + src_slot
            case OpCode::OP_Add_RRR:
                return 4; // opcode + dest_slot + src1_slot + src2_slot
            case OpCode::OP_Less_RR:
                return 3; // opcode + src1_slot + src2_slot
            case OpCode::OP_Incr_R:
                return 2; // opcode + slot
            case OpCode::OP_Less_RRR:
                return 4; // opcode + dest_slot + src1_slot + src2_slot
            case OpCode::OP_Jump_If_False_R:
                return 4; // opcode + slot + offset_high + offset_low

            default:
                return 1; // default to single byte for unknown opcodes
        }
    }

    // Forward declaration
    struct DecodedChunk;

    struct ObjFunction
    {
        Chunk chunk;
        int arity; // Number of parameters
        std::string name;
        int upvalueCount = 0;

        // Without upvalues, every closure of it is the same: the one its first OP_Closure made
        // (op_closure_decoded), immortal, so a call of it retains and releases nothing. 0 until then
        Value sharedClosure = 0;

        // Pre-decoded chunk for faster execution (lazily created)
        DecodedChunk* decodedChunk = nullptr;

        // Loaded from a .pgc: its bytecode went through the passes when it was compiled
        bool precompiled = false;

        // The file its source was compiled from, for the profile by source; empty when made from bytecode
        std::string sourceFile;

        // Where it starts in that file: the `fun` keyword of an anonymous function, the name of a declared one.
        // 0 when unknown (the Pratt front end, or bytecode); not serialized
        int sourceLine = 0;
        int sourceColumn = 0;

        ~ObjFunction();
    };
}