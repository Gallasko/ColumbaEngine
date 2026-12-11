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
        OP_Return = 0,         // Pop the result, drop the frame (callee, args, locals) closing its upvalues, push the result for the caller
        OP_Constant,           // Push constants[<1-byte index>]
        OP_LongConstant,       // Push constants[<3-byte index, high byte first>] (a chunk's constants past the 256th)
        OP_Constant_String,  // Unused: nothing emits it and the VM registers no handler for it (kept so the numbering after it stays)
        OP_Negate,             // Pop a value, push its negation (unary minus)
        OP_Add,                // Pop b then a, push a + b (numbers, or two strings joined)
        OP_Subtract,           // Pop b then a, push a - b
        OP_Multiply,           // Pop b then a, push a * b
        OP_Divide,             // Pop b then a, push a / b (two ints: integer division)
        OP_Modulo,             // Pop b then a, push a % b
        OP_True,               // Push true
        OP_False,              // Push false
        OP_Not,                // Pop a bool or none, push its logical negation (`not`); any other type is a runtime error
        OP_And,                // Not emitted any more (`and` is a Long_Jump_If_False short-circuit); VM: pop b then a, push a and b, both evaluated
        OP_Or,                 // Not emitted any more (`or` is a Long_Jump_If_False + Long_Jump short-circuit); VM: pop b then a, push a or b
        OP_Equal,              // Pop b then a, push a == b
        OP_NotEqual,           // Pop b then a, push a != b
        OP_Greater,            // Pop b then a, push a > b
        OP_GreaterEqual,       // Pop b then a, push a >= b
        OP_Less,               // Pop b then a, push a < b
        OP_LessEqual,          // Pop b then a, push a <= b
        OP_Pop,                // Pop the top value and release it
        OP_Define_Global,      // Pop the global's name (a string constant), then the value under it, and define the global as that value
        OP_Get_Global,         // Replace the global's name on top of the stack with that global's value (runtime error when undefined)
        OP_Set_Global,         // Pop the global's name, assign the value now on top to that existing global; the value stays on the stack
        OP_Get_Local,          // Push local <1-byte slot> of the current frame
        OP_Set_Local,          // Store the top of the stack in local <1-byte slot>; the value stays on the stack
        OP_Jump_If_False,      // If the top of the stack is falsy, jump forward <2-byte offset> from the next instruction; it stays on the stack
        OP_Long_Jump_If_False, // If the top of the stack is falsy, jump forward <4-byte offset>; it stays on the stack (`and`/`or` short-circuit)
        OP_Jump,               // Jump forward <2-byte offset, high byte first> from the next instruction
        OP_Long_Jump,          // Jump forward <4-byte offset, high byte first> from the next instruction
        OP_Loop,               // Jump backward <2-byte offset, high byte first> from the next instruction (a loop's back edge)
        OP_Long_Loop,          // Jump backward <4-byte offset, high byte first> from the next instruction (a loop's back edge)
        OP_Debug_Print,        // Pop a value and append its text and a newline to the VM's testOutput buffer, not stdout (`__dprint(x)`)

        OP_Post_Incr_Global,   // Pop a global's name and add 1 to that global, pushing nothing (`x++`: the old value was pushed before it)
        OP_Incr_Global,        // Pop a global's name, add 1 to that global and push the new value (`++x`)
        OP_Post_Incr_Local,    // Pop a local's slot (an int value) and add 1 to that local, pushing nothing (`i++`: old value pushed before it)
        OP_Incr_Local,         // Pop a local's slot (an int value), add 1 to that local and push the new value (`++i`)
        OP_Post_Decr_Global,   // Pop a global's name and subtract 1 from that global, pushing nothing (`x--`: the old value was pushed before it)
        OP_Decr_Global,        // Pop a global's name, subtract 1 from that global and push the new value (`--x`)
        OP_Post_Decr_Local,    // Pop a local's slot (an int value) and subtract 1 from that local, pushing nothing (`i--`: old value pushed first)
        OP_Decr_Local,         // Pop a local's slot (an int value), subtract 1 from that local and push the new value (`--i`)

        OP_Call,               // Call the value under <1-byte arg count> arguments (closure, native, class, bound method); the result replaces them
        OP_Invoke,             // Call method <constantStrings index> with <arg count> args on the receiver under them; the result replaces them all
        OP_Closure,            // Push a closure of function constants[<1-byte index>], followed by an <isLocal> <index> byte pair per upvalue

        OP_Get_Upvalue,        // Push upvalue <1-byte index> of the running closure
        OP_Set_Upvalue,        // Store the top of the stack in upvalue <1-byte index> of the running closure; the value stays on the stack

        OP_Close_Upvalue,      // Close the upvalues capturing the top stack slot (a captured local leaving scope), then pop it

        OP_Class,              // Push a new class named constants[<1-byte index>]

        OP_Set_Property,       // Pop the value then the instance, set field <constantStrings index> (or call __set), push the value back
        OP_Get_Property,       // Pop an instance, push its field <constantStrings index> (else __get's result, a bound method, or none)

        OP_Method,             // Pop a closure and make it method constants[<1-byte index>] of the class under it, which stays on the stack

        OP_Short_Int,          // Push the int <1-byte operand> (0..255): SimplifyConstantToShort's form of a small OP_Constant

        // Optimized opcodes can be added here

        OP_PopN,               // Pop N values from the stack (operand is number of values to pop)

        OP_Define_Constant_Global,    // Define global variable with constant operand
        OP_Get_Constant_Global,       // Get global variable with constant operand
        OP_Set_Constant_Global,       // Set global variable with constant operand

        OP_Define_Global_Non_Popping, // Pop the global's name, define it as the value under it, which stays (Define_Global + Get_Global fused)

        OP_AddLL,      // ADD optimized for two local variables
        OP_SubtractLL, // SUBTRACT optimized for two local variables

        OP_SubtractLC, // SUBTRACT optimized for local and constant
        OP_SubtractCL, // SUBTRACT optimized for constant and local

        OP_LessEqualLL,// LessEqual optimized for two local variables (peephole)
        OP_LessLL,     // Less       optimized for two local variables (peephole)

        OP_Set_Local_Pop, // Set_Local + Pop fused (assignment statement peephole)

        // Control flow
        OP_Jump_If_False_Popping,      // Jump if false and pop the condition value (used for while loops, if statements)
        OP_Long_Jump_If_False_Popping, // Long jump if false and pop the condition value (for long jumps in loops/ifs)

        // Backward conditional branch used by the loop-rotation pass: pop the
        // condition and, if true, jump BACKWARD to the loop body (like OP_Loop).
        // Replaces the test-at-top guard + unconditional OP_Loop with a single
        // test-at-bottom branch.
        OP_Jump_If_True_Popping,       // Backward jump if true and pop the condition value
        OP_Long_Jump_If_True_Popping,  // Long backward jump if true and pop the condition value

        // Table operations
        OP_Build_Vector,  // Create vector instance from stack key-value pairs
        OP_Build_Table,   // Create table instance from stack key-value pairs
        OP_Get_Index,     // table[index] - get field by computed key
        OP_Set_Index,     // table[index] = val - set field by computed key

        // Iterator operations
        OP_Get_Iterator,  // Get iterator for a table (pushes iterator state)
        OP_Iterator_Next, // Advance iterator and push key (or false if done), updates iterator state
        OP_Table_Size,    // Get the size of a table (number of fields)
        OP_Table_At,      // Pop index then table, push the table's key at that position (a list: its element at that index)

        // Module operations
        OP_Import,        // Not emitted any more (an import compiles to the module's own function); refused at run time: recompile the script

        // Register-based opcodes (direct slot access, no push/pop)
        OP_Load_Constant_R,  // Load constant to register: <dest_slot> <const_index>
        OP_Move_R,           // Move between registers: <dest_slot> <src_slot>
        OP_Add_RRR,          // Add registers: <dest_slot> <src1_slot> <src2_slot>
        OP_Less_RR,          // Compare less: <src1_slot> <src2_slot> (result on stack for jump)
        OP_Incr_R,           // Increment register: <slot>
        OP_Less_RRR,         // Compare less to register: <dest_slot> <src1_slot> <src2_slot> (no push)
        OP_Jump_If_False_R,  // Jump if register is false: <slot> <offset_high> <offset_low>

        // Appended after the existing opcodes so that already compiled .pgc files keep their numbering
        OP_None,             // Push the none value
        OP_Get_Long_Constant_Global, // Get a global whose name is a long constant: <3-byte constant index> (ConstantVarAccess)
        OP_Global_Missing,   // Pop a global's name, push true on the script's first run on this VM, false once kept (`const`, a kept `fun`)
        OP_Has_Iter,         // Pop a value, push true when it is an instance whose class has a __iter method (for-in)
        OP_Has_Next,         // Pop a value, push true when it is an instance whose class has a __next method (for-in)
        OP_Peek,             // Push a copy of what stands <distance> below the top of the stack (`f()[0] += 1`)
        OP_Drop_Under,       // Remove the <count> values below the top of the stack, the top staying (`f()[0]++`)
        OP_Convert,          // Convert the top of the stack in place to a type: <constantStrings index of its text> (a specifier)
        OP_Check_Distinct,   // Stop when the top of the stack and a local are the same list or table: <slot> <constantStrings index of the message>
        OP_Native_Or_Closure, // [closure, name, hash] -> the C++ registered for (name, hash), else the closure: a native fun being defined (aot/registry.h)
        OP_List_Push,        // Pop a value and append it to the list in local <slot> (a `v.push(x)` statement); otherwise call __push(v, x) and drop its result

        OP_Custom = 255, // Custom opcode for extensions (not used by core VM)
    };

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

        // Add constant to array without emitting opcodes (for instructions like OP_Closure)
        uint8_t addConstantIndex(const Value& value)
        {
            // Check if constant already exists
            if (auto existing = findConstant(value); existing >= 0)
            {
                if (existing > 255)
                {
                    throw std::runtime_error("Too many constants for single-byte index");
                }

                return static_cast<uint8_t>(existing);
            }

            // Constant doesn't exist, add it
            constants.push_back(value);
            auto cIndex = constants.size() - 1;

            if (cIndex > 255)
            {
                throw std::runtime_error("Too many constants for single-byte index");
            }

            return static_cast<uint8_t>(cIndex);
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
                return 2; // opcode + 1 byte operand (pair count)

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