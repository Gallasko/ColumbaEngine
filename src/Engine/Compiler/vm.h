#pragma once

#include "frontend.h"

#include "chunk.h"

#include "decoded_chunk.h"

#include "logger.h"
#include "script_errors.h"

#include "bytecode_pass.h"

#include "value_nanbox.h"  // NaN-boxed value representation
#include "vmpools.h"       // Pool-based memory management
#include "object.h"
#include "native_module.h"
#include "vm_profiler.h"   // Bytecode profiling

#include <stack>
#include <queue>
#include <stdexcept>
#include <memory>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>

#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <cassert>

#include "ECS/uniqueid.h"

#ifdef DEBUG_RUNTIME_MEMORY
#include <iostream>
#endif

namespace pg
{
    class Statement;

    // How deep calls go (about Python's 1000): a frame is a few pointers, and script calls never
    // recurse on the C++ stack
    static constexpr size_t FRAMES_MAX = 1024;

    // What a call needs free on the value stack to be made: a frame's locals (a byte's worth of
    // slots) and the temporaries its expressions push, with room to spare
    static constexpr size_t FRAME_ROOM = 2048;

    // Forward declaration for VM. DecodedInstruction / DecodedChunk and the
    // OpDecodedHandler typedef come from decoded_chunk.h (single source of
    // truth for the handler calling convention).
    struct VM;
    struct TypeSpec;

    // The AST and the lexer are only used inside the VM sources, they stay out of this header
    class AstPass;
    class AstPassManager;
    struct Token;

    // Operation information structure
    struct OpCodeInfo
    {
        OpDecodedHandler decodedHandler = nullptr;

        uint8_t flags = 0;          // Instruction properties

        // Flags for instruction properties
        static constexpr uint8_t PURE         = 0x01;  // No side effects
        static constexpr uint8_t BATCHABLE    = 0x20;  // Safe for batch execution
        static constexpr uint8_t LOCAL_ONLY   = 0x40;  // Only touches locals/stack

        // Common flag combinations
        static constexpr uint8_t PURE_BATCH   = PURE | BATCHABLE;  // Pure and batchable (most common)

        OpCodeInfo() = default;
        OpCodeInfo(OpDecodedHandler dh, uint8_t f = 0) : decodedHandler(dh), flags(f) {}
    };

    // Forward declare VM for helper functions
    struct VM;

    // An error a script ran into, its message followed by where it stopped: the line in each
    // function on the way there, the innermost first
    struct ScriptError : public std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    bool isValueNumber(const Value& val);

    bool isValueTrue(Value val);

    class IndexableStack
    {
    private:
        // 256K values (2 MB), in the VM itself: a VM is made on the C++ stack too. Not tied to
        // FRAMES_MAX: a call checks the room left (VM::call), as push checks nothing in release
        static constexpr size_t MAX_STACK_SIZE = 64 * 4096;
        alignas(uint64_t) uint64_t stack_values[MAX_STACK_SIZE];
        size_t stack_top = 0;

    public:
        static constexpr size_t capacity = MAX_STACK_SIZE;

        // Ultra-fast Value operations - single 64-bit MOV instruction.
        // The bounds/empty checks are debug-only: every hot opcode pushes
        // and pops, so the cost of an unconditional `if` was real. The
        // compiler is told the unlikely path is unreachable in release;
        // VM::call / VM::callBound check the room left at frame entry instead.
        inline void push(Value value)  // Pass by value, not reference (64-bit fits in register)
        {
            assert(stack_top < MAX_STACK_SIZE and "Stack overflow");
            stack_values[stack_top++] = value;
        }

        inline Value pop()
        {
            assert(stack_top > 0 and "Trying to pop on an empty stack");
            return stack_values[--stack_top];
        }

        inline void changeTop(Value value)
        {
            assert(stack_top > 0 and "Trying to change top on an empty stack");
            stack_values[stack_top - 1] = value;
        }

        // Bulk truncate to a given depth. Caller is responsible for
        // releasing any refcounted Values in [newTop, stack_top) BEFORE
        // calling this.
        inline void truncateTo(size_t newTop)
        {
            assert(newTop <= stack_top);
            stack_top = newTop;
        }

        inline Value& operator[](size_t index) { return stack_values[index]; }
        inline const Value& operator[](size_t index) const { return stack_values[index]; }

        inline Value top() const
        {
            assert(stack_top > 0 and "Stack is empty");
            return stack_values[stack_top - 1];
        }

        inline bool empty() const { return stack_top == 0; }
        inline size_t size() const { return stack_top; }

        // Get pointer to stack data for frame slots
        inline Value* data() { return stack_values; }
        inline const Value* data() const { return stack_values; }

        void clear()
        {
            // Clean up any heap-allocated objects
            while (stack_top > 0)
            {
                pop();
            }
        }
    };

    // Forward declarations for the decoded operation handlers. Defined in
    // vm_core.cpp, vm_binary_op.cpp, and vm_struct_op.cpp.
    const DecodedInstruction* op_return_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_constant_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_long_constant_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_add_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_subtract_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_multiply_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_divide_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_modulo_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_equal_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_not_equal_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_greater_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_greater_equal_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_less_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_less_equal_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_get_local_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_set_local_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_jump_if_false_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_jump_if_false_popping_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_long_jump_if_false_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_long_jump_if_false_popping_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_jump_if_true_popping_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_long_jump_if_true_popping_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_jump_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_loop_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_call_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_invoke_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_get_property_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_set_property_decoded(VM* vm, const DecodedInstruction& instr);
    // The field writes op_set_property_decoded and fusion::fusedSetPropertyLocal leave, out of line
    const DecodedInstruction* setPropertyGeneral(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_short_int_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_define_constant_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_add_ll_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_less_equal_ll_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_less_ll_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_set_local_pop_decoded(VM* vm, const DecodedInstruction& instr);

    // Table operations
    const DecodedInstruction* op_get_index_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_peek_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_drop_under_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_list_push_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_convert_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_check_distinct_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_native_or_closure_decoded(VM* vm, const DecodedInstruction& instr);  // aot/registry.cpp
    const DecodedInstruction* op_set_index_decoded(VM* vm, const DecodedInstruction& instr);

    const DecodedInstruction* op_negate_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_not_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_and_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_or_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_true_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_false_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_none_decoded(VM* vm, const DecodedInstruction& instr);

    const DecodedInstruction* op_post_incr_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_incr_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_post_decr_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_decr_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_post_incr_local_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_incr_local_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_post_decr_local_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_decr_local_decoded(VM* vm, const DecodedInstruction& instr);

    const DecodedInstruction* op_subtract_ll_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_subtract_lc_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_subtract_cl_decoded(VM* vm, const DecodedInstruction& instr);

    const DecodedInstruction* op_load_constant_r_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_move_r_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_add_rrr_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_less_rr_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_incr_r_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_less_rrr_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_jump_if_false_r_decoded(VM* vm, const DecodedInstruction& instr);

    const DecodedInstruction* op_closure_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_class_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_method_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_build_vector_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_build_table_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_extend_vector_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_extend_table_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_get_iterator_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_iterator_next_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_table_size_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_table_at_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_has_iter_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_has_next_decoded(VM* vm, const DecodedInstruction& instr);

    const DecodedInstruction* op_pop_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_pop_n_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_get_upvalue_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_set_upvalue_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_close_upvalue_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_get_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_set_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_define_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_global_missing_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_define_global_non_popping_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_get_constant_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_set_constant_global_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_debug_print_decoded(VM* vm, const DecodedInstruction& instr);
    const DecodedInstruction* op_import_decoded(VM* vm, const DecodedInstruction& instr);

    // What became of a native fun that typed clean (TypeInferencePass): compiled (hash set) or left
    // interpreted (hash empty, the reason and its line in file, the script or the module it is in)
    struct NativeOutcome
    {
        std::string name;
        std::string hash;
        std::string reason;
        int line = 0;
        std::string file;

        // Its C++ was generated, found by (name, hash)
        bool compiled() const { return not hash.empty(); }

        static NativeOutcome compiledAs(const std::string& name, const std::string& hash, int line, const std::string& file)
        {
            return {name, hash, "", line, file};
        }

        static NativeOutcome interpreted(const std::string& name, const std::string& reason, int line, const std::string& file)
        {
            return {name, "", reason, line, file};
        }
    };

    struct VM
    {
        VM();

        // Destructor to properly clean up globals map and stack
        ~VM();

        void reset()
        {
            // Free all Values stored in globals before destruction
            for (auto& cell : globalCells)
            {
                releaseAndDelete(cell);
            }

            globalCells.clear();
            globalSlots.clear();
            globalDeclarations.clear();
            installedNatives.clear();
            tableClassSlot = UINT32_MAX;

            // Their slots are gone with the globals: a script run again makes its consts anew
            keptConstSlots.clear();
            keptConstOwner.clear();

            // Clean up any remaining Values on the stack
            while (not stack.empty())
            {
                auto value = stack.pop();
                releaseAndDelete(value);
            }

            // Clear call frames to avoid dangling pointers to freed chunks
            frameCount = 0;
            currentFrame = nullptr;
            pendingCallResume = nullptr;

            // Initialize function pointer dispatch table
            register_builtin_operations();

            // Initialize built-in classes (like Table)
            initialize_builtin_classes();

            for (auto [name, fun] : registeredNativeFunctions)
            {
                const auto declaration = registeredDeclarations.find(name);

                defineNative(name, fun, declaration != registeredDeclarations.end() ? declaration->second.specs : std::vector<NativeSpec>());
            }

            // Note: Native modules are registered but not auto-loaded into global scope
            // They will be loaded when explicitly imported via: import moduleName
        }

        InterpretResult interpretFromText(const std::string& source, bool compileOnly = false, const std::string& dumpByteCode = "");

        InterpretResult interpretFromFile(const std::string& filename, bool compileOnly = false, const std::string& dumpByteCode = "");

        InterpretResult interpret(const std::queue<Token>& tokens, bool compileOnly = false, const std::string& dumpByteCode = "");

        /** @brief Compile like interpret(tokens, true, path), the passes included, the bytecode into `out` instead of a file */
        bool compileToBytecode(const std::queue<Token>& tokens, std::vector<char>& out);

        InterpretResult interpretFromBytecodeFile(const std::string& filename);

        /** scriptName is only used to label profiler scopes ([deserialize]/[decode]/[exec]) */
        InterpretResult interpretFromCachedBytecode(const std::vector<char>& cachedBytecode, int argCount = 0, const std::string& scriptName = "");

        // Deserialize cached bytecode into a function WITHOUT running it. The
        // returned ObjFunction* is owned by this VM's function pool; release it
        // with cleanupFunction(). Returns nullptr on empty/invalid bytecode.
        ObjFunction* deserializeCachedBytecode(const std::vector<char>& cachedBytecode, const std::string& scriptName = "");

        // Persistent-VM fast path (see vm_core.cpp for the rationale):
        //  - prepareCachedFunction() -> deserialize + decode + freeze constants ONCE.
        //  - runPreparedFunction()   -> execute a prepared function again, cheaply,
        //                               with no re-deserialize / re-decode / re-freeze.
        // The prepared function must be run only on the VM that prepared it, and
        // released with cleanupFunction() (which frees its decoded chunk).
        ObjFunction* prepareCachedFunction(const std::vector<char>& cachedBytecode, const std::string& scriptName = "");
        InterpretResult runPreparedFunction(ObjFunction* funcObj, int argCount = 0, const std::string& scriptName = "");

        InterpretResult run();
        InterpretResult runDecoded(DecodedChunk *decoded);  // Execute from pre-decoded chunks (faster)

        template <bool ProfileEnabled>
        InterpretResult runDecodedImpl(DecodedChunk *decoded);

        // "\n[line N] in f" for each frame, the innermost first, `at` being the instruction that stopped
        std::string whereStopped(const DecodedInstruction* at) const;

        // Core Value operations for performance
        inline void push(Value value)  // Pass by value (64-bit in register)
        {
            stack.push(value);
        }

        inline void push(const ElementType& value)
        {
            Value val = elementToValue(value);
            // Track if it's a heap object
            if (requiresRefCount(val)) {
                val = trackNewValue(val);
            }
            stack.push(val);
        }

        inline void changeTop(Value value)
        {
            Value val = stack.top();

            if (requiresRefCount(val))
            {
                // Release old top value
                releaseAndDelete(val);
            }

            stack.changeTop(value);
        }

        inline Value pop()
        {
            return stack.pop();
        }

        inline const Value& peek(size_t distance = 0) const
        {
#ifdef DEBUG_CHECK_STACK
            if (distance >= stack.size())
                throw std::runtime_error("Trying to peek too far in the stack");
#endif
            return stack[stack.size() - 1 - distance];
        }

        inline void resetStack()
        {
            // Use VM's reference counting instead of IndexableStack's clear()
            while (not stack.empty())
            {
                auto value = stack.pop();
                releaseAndDelete(value);
            }
        }

        // A message written in place, out of line: the std::string it would make at the call site
        // gives the handler a frame and a stack guard, on its fast path too
        [[gnu::cold, gnu::noinline]] void runtimeError(const char* message)
        {
            runtimeError(std::string(message));
        }

        [[gnu::cold, gnu::noinline]] void runtimeError(const std::string& message)
        {
            LOG_SCRIPT_ERROR("VM", message);

            // Where it stopped is told by the dispatch loop as the handler gives up, which knows the
            // instruction: a frame's ip is not kept as the decoded chunks run. The stack goes after,
            // as it holds the frames' closures
            if (dispatchDepth > 0)
                errorTraceDue = true;
            else
                resetStack();
        }

        bool checkBooleanBinaryOp()
        {
#ifdef DEBUG_CHECK_STACK
            if (stack.size() < 2)
            {
                runtimeError("Stack underflow on binary operation.");
                return false;
            }
#endif
            return true;
        }

        ObjUpvalue* captureUpvalue(Value* local);

        void closeUpvalues(Value* last);

        bool callValue(const Value& callee, int argCount);

        // A function called from a native, its result returned (the caller's to release): its frame
        // runs in a dispatch loop of its own, which stops as it returns. A runtime error in it throws
        // ScriptError, the stack reset: what the native read off the stack is gone
        Value callFromNative(const Value& callee, int argCount, const Value* args);

        // If a new frame was pushed since frameCountBefore (closure /
        // bound-method / class-init invocation), return the callee's first
        // decoded instruction; native calls (no frame change) return the
        // caller-supplied fall-through instruction. Handlers return the
        // result straight to the dispatch loop.
        const DecodedInstruction* completeDecodedFrameSwitch(int frameCountBefore, const DecodedInstruction* fallThrough);

        bool callMethod(Klass* receiver, const std::string& methodName, int argCount);

        bool call(Closure* closure, int argCount);
        bool callBound(Closure* closure, int argCount);

        // Reference counting methods
        inline Value retainValue(Value value);   // Returns the value after retaining
        inline bool releaseValue(Value value);   // Returns true if should delete
        void deleteValue(Value value);    // Actually delete the object
        inline Value trackNewValue(const Value& value); // Track newly created object with refcount=1

        size_t getTotalTrackedObjects() const
        {
            return pools.stringPool.getNbElements() +
                   pools.closurePool.getNbElements() +
                   pools.functionPool.getNbElements() +
                   pools.upvaluePool.getNbElements() +
                   pools.classPool.getNbElements() +
                   pools.nativeFuncPool.getNbElements() +
                   pools.instancePool.getNbElements() +
                   pools.boundMethodPool.getNbElements();
        }

        // Convenience method for release + delete. Inline: the call sites are
        // hot (op_set_local, BINARY_OP_TEMPLATE, etc.) and the primitive path
        // costs one releaseValue check (which itself early-returns on
        // !requiresRefCount). deleteValue is the only non-inline body and
        // only fires when refcount drops to zero, so leaving it out-of-line
        // keeps the cold path from bloating the dispatcher.
        inline void releaseAndDelete(Value value)
        {
            if (releaseValue(value))
                deleteValue(value);
        }

        // ====================================================================
        // Pool Access Helpers - Convenient wrappers for vm->pools.getXXX()
        // ====================================================================

        // Get heap objects from pools (returns pointer to actual object)
        inline std::string* asStringPtr(Value v)      { return pools.getString(v); }
        inline Closure* asClosure(Value v)            { return pools.getClosure(v); }
        inline ObjFunction* asFunction(Value v)       { return pools.getFunction(v); }
        inline ObjUpvalue* asUpvalue(Value v)         { return pools.getUpvalue(v); }
        inline Klass* asClass(Value v)                { return pools.getClass(v); }
        inline NativeFunction* asNativeFunc(Value v)  { return pools.getNativeFunc(v); }
        inline ObjInstance* asInstance(Value v)       { return pools.getInstance(v); }
        inline ObjBoundMethod* asBoundMethod(Value v) { return pools.getBoundMethod(v); }
        inline ObjVector* asVector(Value v)           { return pools.getVector(v); }

        template <typename Type>
        inline Type* asCustomPtr(Value v)
        {
            return static_cast<Type*>(pools.getCustomPointer(v));
        }

        // Two long strings of the same text (equalsValues): only constants are interned, so a string
        // made while running can hold the text of another. Out of line and by value: the fused
        // compares call it, and inline (or an operand's address) gives each of them, on ints too,
        // a bigger frame (a stack guard)
        inline bool sameLongString(Value a, Value b)
        {
            return IS_LONG_STRING(a) and IS_LONG_STRING(b) and *asStringPtr(a) == *asStringPtr(b);
        }

        // Helper to get string content from long, small, or interned strings
        inline std::string asString(Value v)
        {
            if (IS_SMALL_STRING(v))
                return AS_SMALL_STRING(v);
            else if (IS_INTERNED_STRING(v))
            {
                uint32_t index = AS_INTERNED_STRING_INDEX(v);
                return currentFrame->closure->function->chunk.constantStrings[index];
            }
            else
                return *asStringPtr(v);
        }

        // The text of a string, a long or interned one read where it lives: asString copies it, as long
        // as it is. A small string is unpacked into `buffer`
        inline const std::string& stringRef(Value v, std::string& buffer)
        {
            if (IS_LONG_STRING(v))
                return *asStringPtr(v);

            if (IS_INTERNED_STRING(v))
                return currentFrame->closure->function->chunk.constantStrings[AS_INTERNED_STRING_INDEX(v)];

            buffer = AS_SMALL_STRING(v);
            return buffer;
        }

        // Overload for explicit chunk specification
        inline std::string asString(Value v, const Chunk& chunk)
        {
            if (IS_SMALL_STRING(v))
                return AS_SMALL_STRING(v);
            else if (IS_INTERNED_STRING(v))
            {
                // Get the string from the specified chunk's constantStrings
                uint32_t index = AS_INTERNED_STRING_INDEX(v);
                return chunk.constantStrings[index];
            }
            else
                return *asStringPtr(v);
        }

        // Create new heap objects and return tracked Values
        Value createString(const ElementType& element);
        Value createString(const std::string& stringContent);
        Value createString(std::string&& stringContent);   // Its buffer moved into the pool
        Value createString(const char* cstr) { return createString(std::string(cstr)); }
        Value createClosure(ObjFunction* function);
        Value createFunction();
        Value createUpvalue(Value* slot);
        Value createClass(const std::string& name);
        Value createInstance(Klass* klass);
        Value createBoundMethod(const Value& receiver, Closure* method);
        Value createVector();

        // `v` converted in place to `type` (vm_convert.cpp), a list or table's elements where they stand:
        // true when it could, else false and `error` set ("cannot convert string to float", "element 2: ...")
        bool convertValue(Value& v, const TypeSpec& type, std::string& error);

        // A value's kind for messages: int, float, bool, string, none, list, table, object, function, class, value
        const char* kindName(Value v);

        // Create an empty instance of the built-in __Table class. Throws if the class is missing.
        Value createTable();

        template <typename Type>
        Value createCustomPtr(Type* ptr)
        {
            const auto& id = getTypeId<Type>();

            auto& pool = pools.customPointerPool[id];
            pool.push_back(static_cast<void*>(ptr));

            uint32_t index = static_cast<uint32_t>(pool.size() - 1);

            Value val = makeCustomPtrValue(id, index);

            return val;
        }

        // Convert between Value and ElementType
        Value elementToValue(const ElementType& element);
        ElementType valueToElement(const Value& value);

        // Value utilities
        Value copyValue(const Value& value);
        int getValueAsInt(const Value& value);

        // Arithmetic operations with proper reference tracking.
        // Bodies are GENERATED from /tools/vm_ops_def.pg (the typed kernel
        // ladder); the *Tail functions hold the handwritten fallbacks
        // (string concat, ElementType conversion, error throws).
        Value addValues(Value a, Value b);
        Value subtractValues(Value a, Value b);
        Value multiplyValues(Value a, Value b);
        Value divideValues(Value a, Value b);
        Value moduloValues(Value a, Value b);
        Value negateValue(const Value& val);

        Value addValuesTail(Value a, Value b);
        Value subtractValuesTail(Value a, Value b);
        Value multiplyValuesTail(Value a, Value b);
        Value divideValuesTail(Value a, Value b);
        Value moduloValuesTail(Value a, Value b);

        // Comparison operations with proper reference tracking
        Value equalsValues(Value a, Value b);
        Value notEqualsValues(Value a, Value b);
        Value greaterValues(Value a, Value b);
        Value greaterEqualValues(Value a, Value b);
        Value lessValues(Value a, Value b);
        Value lessEqualValues(Value a, Value b);

        Value greaterValuesTail(Value a, Value b);
        Value greaterEqualValuesTail(Value a, Value b);
        Value lessValuesTail(Value a, Value b);
        Value lessEqualValuesTail(Value a, Value b);

        CallFrame frames[FRAMES_MAX];

        CallFrame *currentFrame = nullptr;

        int frameCount = 0;

        // Resume point for the next frame push. Written once by each frame-
        // pushing decoded handler (op_call / op_invoke / metamethod ops)
        // right before invoking call()/callBound(), which capture it into
        // CallFrame::callerResume. Per-instruction sequencing lives in the
        // dispatch loop's registers, not here. Note: a native function that
        // pushes a frame directly (without going through a decoded handler)
        // sees a stale value — same hazard as the old nextInstructionIndex.
        const DecodedInstruction* pendingCallResume = nullptr;

        // Class of the component proxies, cached by ComponentProxy::registerWithVM so that creating a proxy needs no global lookup
        Klass* componentProxyClass = nullptr;

        /* The stack of the VM */
        IndexableStack stack;

        // Global variables are stored as dense, slot-indexed cells. The hot
        // path (constant-global ops) indexes `globalCells` directly with a slot
        // resolved once at decode time — no string work, no hashing. The cold
        // `globalSlots` registry maps a name (by CONTENT) to its slot and is
        // touched only at decode time and registration. A declared-but-unset
        // slot holds UndefinedValue, which no script value can be (a global
        // set to none is a defined global).
        std::vector<Value>                        globalCells;
        std::unordered_map<std::string, uint32_t> globalSlots;

        // The slot of the built-in __Table class, found once: every table built asks for it
        uint32_t tableClassSlot = UINT32_MAX;

        // The slot of `__push`, set with the list methods (initialize_builtin_classes): what OP_List_Push
        // appends with while it holds the native, and calls otherwise
        uint32_t listPushSlot = 0;

        // The __Table class's cell (UndefinedValue before the built-in classes are set up)
        inline Value tableClassValue()
        {
            if (tableClassSlot == UINT32_MAX)
                tableClassSlot = globalSlot("__Table");

            return globalCells[tableClassSlot];
        }

        // Get-or-create the slot for `name`. Slots are append-only, so a
        // returned index is stable for the VM's lifetime.
        inline uint32_t globalSlot(const std::string& name)
        {
            auto it = globalSlots.find(name);
            if (it != globalSlots.end())
                return it->second;

            const uint32_t slot = static_cast<uint32_t>(globalCells.size());
            globalCells.push_back(UndefinedValue);
            globalSlots.emplace(name, slot);

            return slot;
        }

        // Define (or redefine) a global by name. The public, string-based entry
        // point used by native/module registration — callers never see slots.
        // Ownership: defineGlobal TAKES the caller's reference to `v` (it does
        // not retain). Pass a freshly created value, or retainValue(...) a
        // borrowed one. Any previously defined occupant is released.
        inline void defineGlobal(const std::string& name, const Value& v)
        {
            Value& cell = globalCells[globalSlot(name)];

            // Releasing an undefined cell is a no-op, it is not refcounted
            releaseAndDelete(cell);

            cell = v;
        }

        // The globals made by a `const` or a kept `fun` at the top of a script (OP_Global_Missing):
        // marked as kept, so that the script's later runs keep them. A mark belongs to the script that
        // set it (runningScript: the script's own and those of the modules it imports, a module
        // imported twice keeping its const as one script): another script defines its own over it, as
        // it would at O0. The marks end with an interpreted script, which never runs again, and with a
        // prepared one's failed run or cleanup (cleanupFunction), so that the script reloaded makes
        // them anew. `keptConstOwner` holds, by slot, the script whose mark it is (nullptr: none): the
        // guard asks it on every run
        std::vector<uint32_t> keptConstSlots;
        std::vector<const ObjFunction*> keptConstOwner;

        inline bool isKeptConst(uint32_t slot, const ObjFunction* script) const
        {
            return slot < keptConstOwner.size() and keptConstOwner[slot] == script;
        }

        inline void keepConst(uint32_t slot, const ObjFunction* script)
        {
            if (slot >= keptConstOwner.size())
                keptConstOwner.resize(globalCells.size(), nullptr);

            // Taken over from another script, the slot is listed already
            if (keptConstOwner[slot] == nullptr)
                keptConstSlots.push_back(slot);

            keptConstOwner[slot] = script;
        }

        // The marks whose script `owns` says, and only the marks: the globals keep their values, as a
        // plain definition's would at O0, and the next run defines over them
        template <typename Owns>
        inline void forgetKeptConstsWhere(const Owns& owns)
        {
            size_t kept = 0;

            for (uint32_t slot : keptConstSlots)
            {
                if (owns(keptConstOwner[slot]))
                    keptConstOwner[slot] = nullptr;
                else
                    keptConstSlots[kept++] = slot;
            }

            keptConstSlots.resize(kept);
        }

        // The marks a script set, or a function freed left: none is left to an address another
        // function may take
        inline void forgetKeptConsts(const ObjFunction* script)
        {
            if (not keptConstSlots.empty())
                forgetKeptConstsWhere([script](const ObjFunction* owner) { return owner == script; });
        }

        // The script the run going on runs (interpret, executeChunk, runPreparedFunction): the marks
        // set in it, in the modules it imports too, are its own
        const ObjFunction* runningScript = nullptr;

        // A run that failed stopped where it stood: what its `const`s made may be half made (what
        // is joined to them did not all run), so nothing is kept and the next run makes them anew;
        // its frames are dropped. `framesBefore`: those that stood before the run
        inline void forgetFailedRun(int framesBefore, const ObjFunction* script)
        {
            frameCount = framesBefore;
            forgetKeptConsts(script);
        }

        // Value of a global, UndefinedValue if it was never declared or not assigned yet.
        // The value is borrowed: retainValue(...) it to keep it past the next write of that global.
        // To write a global in place, index globalCells with globalSlot(name) instead.
        inline Value findGlobal(const std::string& name) const
        {
            auto it = globalSlots.find(name);

            if (it == globalSlots.end())
                return UndefinedValue;

            return globalCells[it->second];
        }

        // Look up a class stored in a global (nullptr if missing or not a class).
        inline Klass* findGlobalClass(const std::string& name)
        {
            const Value value = findGlobal(name);

            if (not IS_CLASS(value))
                return nullptr;

            return asClass(value);
        }

        // Reverse map slot -> name. Cold path only (error messages); O(n).
        inline std::string globalNameForSlot(uint32_t slot) const
        {
            for (const auto& [name, s] : globalSlots)
                if (s == slot)
                    return name;

            return "<unknown>";
        }

        // Emit a runtime error, stop the VM, and return the nullptr "next
        // instruction" that breaks the dispatch loop. Lets a handler write
        // `return vm->raiseError("...");` instead of repeating the
        // runtimeError + vm_return + return-nullptr triple.
        [[gnu::cold, gnu::noinline]] const DecodedInstruction* raiseError(const char* message)
        {
            return raiseError(std::string(message));
        }

        [[gnu::cold, gnu::noinline]] const DecodedInstruction* raiseError(const std::string& message)
        {
            runtimeError(message);
            vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }

        // A function called with another count of arguments than it takes (VM::call, callBound, a class
        // with no initializer): arityMessage (vm_messages.h)
        [[gnu::cold, gnu::noinline]] void arityError(int arity, int argCount);

        // The global of a slot read or written before it is defined. Its message is built here, so
        // the handler that raises it keeps no string of its own (no frame, no stack guard)
        [[gnu::cold, gnu::noinline]] const DecodedInstruction* raiseUndefinedGlobal(uint32_t slot)
        {
            return raiseError("Undefined global variable '" + globalNameForSlot(slot) + "'.");
        }

        // Native module registry (per VM instance)
        struct NativeModuleData
        {
            std::map<std::string, NativeFn> functions;
            std::map<std::string, NativeDeclaration> declarations;
            std::map<std::string, ElementType> variables;
            std::function<void(VM*)> init;
        };

        std::unordered_map<std::string, NativeModuleData> nativeModules;

        // Function pointer dispatch system
        static OpCodeInfo operations[256];

        // Result recorded by vm_return; the dispatch loop exits when a
        // handler returns nullptr and runDecoded returns this value.
        InterpretResult exit_result = InterpretResult::OK;

        // A runtimeError said what, the dispatch loop is to say where (whereStopped) and empty the stack
        bool errorTraceDue = false;

        // The dispatch loops running, nested ones (a native running script) included
        int dispatchDepth = 0;

        // Pool-based memory management (replaces old pointer-based refCounts)
        VMPools pools;

        // The shapes of this VM's tables (object.h): declared after the pools, so freed before them
        // (an instance being destroyed never looks at its shape)
        ShapeTree shapeTree;

        // What field accesses have learned, shared by all of them: (shape, name) -> slot, and
        // (shape, name) -> the shape a write adding that name leads to. An instruction that sees
        // tables of many shapes (rows of a table each with its own fields) finds its slot here
        // without hashing a string. The name is the instruction's, by address: forgotten whenever
        // a function is freed (its names may come back at the same address as others)
        struct FieldStub
        {
            const Shape* shape = nullptr;
            const std::string* name = nullptr;
            uint32_t slot = 0;
            Shape* next = nullptr;
        };

        static constexpr size_t fieldStubCount = 32768;

        std::vector<FieldStub> slotStubs = std::vector<FieldStub>(fieldStubCount);
        std::vector<FieldStub> addStubs = std::vector<FieldStub>(fieldStubCount);

        // Bumped when a function is freed: what a table literal learned before is not trusted
        uint32_t cacheEpoch = 1;

        inline FieldStub& slotStub(const Shape* shape, const std::string* name)
        {
            return slotStubs[stubIndex(shape, name)];
        }

        inline FieldStub& addStub(const Shape* shape, const std::string* name)
        {
            return addStubs[stubIndex(shape, name)];
        }

        inline void forgetFieldCaches()
        {
            std::fill(slotStubs.begin(), slotStubs.end(), FieldStub{});
            std::fill(addStubs.begin(), addStubs.end(), FieldStub{});
            ++cacheEpoch;
        }

        static inline size_t stubIndex(const void* shape, const void* name)
        {
            uintptr_t h = (reinterpret_cast<uintptr_t>(shape) >> 4) * 0x9E3779B1u;
            h ^= reinterpret_cast<uintptr_t>(name) >> 3;
            h ^= h >> 15;

            return h & (fieldStubCount - 1);
        }

        // Test output buffer for __dprint (used in tests)
        std::string testOutput;

        // Compiler front-end selection (see frontend.h)
        using FrontEnd = ScriptFrontEnd;

        FrontEnd frontEnd = FrontEnd::Ast;

        inline void setFrontEnd(FrontEnd fe) { frontEnd = fe; }

        // Bytecode optimization
        PassManager passManager;
        bool enableOptimizations = true;

        // Disassemble every function once its passes ran: the compilers own the functions, and
        // they are gone once interpret() returns
        bool printFinalBytecode = false;

        // AST-level optimization (runs only on the AST front-end path,
        // between parsing and emission; see ast/ast_pass.h)
        std::unique_ptr<AstPassManager> astPassManager;

        // How many AstCompiler::compile calls are running: 1 for a script, more for the modules it
        // imports (compiled while it is). A pass that reads the whole program reads it at depth 1
        int astCompileDepth = 0;

        // Set by a host to change the program the AST front end parsed before it is compiled (a hook program
        // made from one function, for example). Only the top-level program, not the modules it imports.
        // A false return is a compile error, logged with the error message. Empty for every ordinary compile.
        std::function<bool(std::queue<std::shared_ptr<Statement>>& statements, std::string& error)> astTransform;

        // The same for every module the program imports (compiled from source then, not taken from the module
        // cache, and not kept in it). Empty for every ordinary compile.
        std::function<bool(std::queue<std::shared_ptr<Statement>>& statements, std::string& error)> astModuleTransform;

        // Where interpret writes the script's bytecode when set (compileToBytecode)
        std::ostream* bytecodeSink = nullptr;

        // Decode-time superinstruction fusion (see decoded_fusion.h). On by
        // default — part of decoding, applies to compiled AND deserialized
        // bytecode. Cleared together with optimizations for O0 / --no-opt.
        bool enableDecodeFusion = true;

        // Instructions decoded to run with the one after them in one dispatch (pairInstructions)
        size_t pairedInstructions = 0;

        // Bytecode profiling
        VMProfiler profiler;

        // Single-character string cache (optimization for string indexing)
        Value singleCharCache[256];

        ObjUpvalue* openUpvalues = nullptr;

        // Optimization control methods
        inline void enableBytecodeOptimization()
        {
            enableOptimizations = true;
        }

        inline void disableBytecodeOptimization()
        {
            enableOptimizations = false;
        }

        inline void enableOptimizationDebugging()
        {
            passManager.setDebugOutput(true);
        }

        inline void disableOptimizationDebugging()
        {
            passManager.setDebugOutput(false);
        }

        // Profiler control methods
        inline void enableProfiling()
        {
            profiler.setEnabled(true);
            profiler.reset();
            LOG_INFO("VM", "Bytecode profiling enabled");
        }

        inline void disableProfiling()
        {
            profiler.setEnabled(false);
            LOG_INFO("VM", "Bytecode profiling disabled");
        }

        inline void resetProfiling()
        {
            profiler.reset();
        }

        inline void printProfilingReport(bool sortByTime = true)
        {
            profiler.printReport(sortByTime);
        }

        inline void printProfilingBytecodeReport()
        {
            profiler.printBytecodeReport();
        }

        inline void printProfilingSourceReport(double minPercent = 0.1)
        {
            profiler.printSourceReport(minPercent);
        }

        inline void printBytecodeWithPerformance(const std::string& functionName) const
        {
            profiler.printBytecodeWithPerformance(functionName);
        }

        void printAllFunctionsBytecodeWithPerformance();

        inline void listOptimizationPasses() const
        {
            passManager.listPasses();
        }

        inline void addOptimizationPass(std::unique_ptr<BytecodePass> pass)
        {
            passManager.addPass(std::move(pass));
        }

        void addAstPass(std::unique_ptr<AstPass> pass);

        inline void registerNative(const std::string& name, NativeFn function, std::vector<NativeSpec> specs = {})
        {
            registeredNativeFunctions[name] = function;

            if (not specs.empty())
                registeredDeclarations[name].specs = specs;

            defineNative(name, function, std::move(specs));
        }

        /**
         * @brief Create a native function Value from a lambda without registering it globally
         *
         * This is a helper function that encapsulates the boilerplate of:
         * 1. Allocating from the native function pool with correct index
         * 2. Setting the function pointer
         * 3. Creating the NaN-boxed Value
         * 4. Tracking the value for reference counting
         *
         * Use this when you want to add native functions directly to table fields
         * without polluting the global namespace.
         *
         * @param function The native function lambda
         * @return Value The tracked native function Value ready to be added to a table
         *
         * @example
         * NativeFn myLambda = [component](VM*, int argCount, Value* args) -> Value { ... };
         * Value funcValue = vm->createNativeFunction(myLambda);
         * table->fields["myMethod"] = funcValue;
         */
        Value createNativeFunction(NativeFn function, std::vector<NativeSpec> specs = {})
        {
            auto [nativeFunc, index] = pools.nativeFuncPool.allocateWithIndex();
            nativeFunc->function = function;
            nativeFunc->measures = isLenNative(function);
            nativeFunc->appends = isPushNative(function);
            nativeFunc->specIndex = 0;

            if (not specs.empty())
            {
                if (objectSpecs.empty())
                    objectSpecs.emplace_back();

                nativeFunc->specIndex = static_cast<uint32_t>(objectSpecs.size());
                objectSpecs.push_back(std::move(specs));
            }

            Value val = makeNativeFuncValue(static_cast<uint32_t>(index));

            return trackNewValue(val);
        }

        // The specs a native object was made with, nullptr when with none (the test mode reads them)
        const std::vector<NativeSpec>* specsOfObject(Value nativeFunction) const
        {
            const NativeFunction* native = pools.nativeFuncPool.getElement(AS_NATIVE_INDEX(nativeFunction));

            if (native == nullptr or native->specIndex == 0)
                return nullptr;

            return &objectSpecs[native->specIndex];
        }

        // The specs of the natives made with them; index 0 stays empty, a NativeFunction's specIndex of 0 is none
        std::vector<std::vector<NativeSpec>> objectSpecs;

        // Whether it is the native `len` (AlgorithmModule::nativeLen)
        static bool isLenNative(const NativeFn& function);

        // Whether it is the native `push` (AlgorithmModule::nativePush)
        static bool isPushNative(const NativeFn& function);

        // False when the name was already a global: it is left as it is
        bool defineNative(const std::string& name, NativeFn function, std::vector<NativeSpec> specs = {})
        {
            // Skip if already defined in globals
            if (not IS_UNDEFINED(findGlobal(name)))
            {
                return false;
            }

            // Recorded even with no specs: a name defined with nothing hides a module's declaration of it
            globalDeclarations[name].specs = specs;

            const Value native = createNativeFunction(function, std::move(specs));
            installedNatives[name] = InstalledNative{native, pools.nativeFuncPool.getElement(AS_NATIVE_INDEX(native))->specIndex};

            defineGlobal(name, native);
            return true;
        }

        // Whether the global still holds the native defineNative put there. A script may write it since
        // (`sort = len`, in the program compiled or in one run before on this VM): its declaration is then
        // no longer what a call of the name runs. The spec index tells a new native in the pool slot of
        // the one let go (a native with no spec has none to tell it by)
        bool holdsInstalledNative(const std::string& name) const
        {
            const auto installed = installedNatives.find(name);

            if (installed == installedNatives.end())
                return false;

            const Value current = findGlobal(name);

            return current == installed->second.value and IS_NAT_FUNC(current) and pools.nativeFuncPool.getElement(AS_NATIVE_INDEX(current))->specIndex == installed->second.specIndex;
        }

        // What a native name is declared by: its definition's when it is a global defineNative put there
        // and still holds (nullptr if defined with none), nullptr for any other global (a script's value,
        // a native written over it), else the first registered module that declares it (an import need
        // not have run yet), else nullptr
        const NativeDeclaration* nativeDeclarationOf(const std::string& name) const
        {
            if (not IS_UNDEFINED(findGlobal(name)))
            {
                const auto global = globalDeclarations.find(name);

                if (global == globalDeclarations.end() or not holdsInstalledNative(name))
                    return nullptr;

                return global->second.specs.empty() and global->second.overloads.empty() ? nullptr : &global->second;
            }

            // The first module that exports it answers, with its declaration or none: one exporting it
            // with no spec is not passed over for another's (NativeOverloadsPass reads imports alike)
            for (const auto& [module, data] : nativeModules)
            {
                if (not data.functions.count(name))
                    continue;

                const auto it = data.declarations.find(name);

                return it != data.declarations.end() ? &it->second : nullptr;
            }

            return nullptr;
        }

        // The declarations of the natives defined as globals, an empty one for those defined with none
        std::unordered_map<std::string, NativeDeclaration> globalDeclarations;

        // The native object defineNative put in each global, and its spec index
        struct InstalledNative
        {
            Value value;
            uint32_t specIndex;
        };

        std::unordered_map<std::string, InstalledNative> installedNatives;

        // The declarations of the natives registered on this VM, defined again by reset()
        std::unordered_map<std::string, NativeDeclaration> registeredDeclarations;

        /**
         * @brief Add a native method to a class
         *
         * This helper function adds a C++ native function as a method to a class.
         * The native function receives the receiver instance as args[0].
         *
         * @param classValue The class Value to add the method to
         * @param methodName The name of the method
         * @param function The native function implementation
         *
         * @example
         * Value myClass = vm->createClass("MyClass");
         * vm->addNativeMethod(myClass, "greet", [](VM* vm, int argCount, Value* args) -> Value {
         *     // args[0] is the receiver (instance)
         *     // args[1..n] are the method arguments
         *     ObjInstance* instance = vm->asInstance(args[0]);
         *
         *     if (argCount > 1) {
         *         std::string name = vm->asString(args[1]);
         *         std::cout << "Hello, " << name << "!" << std::endl;
         *     }
         *
         *     return makeIntValue(-1); // Return value
         * });
         *
         * // Usage in script:
         * // var obj = MyClass();
         * // obj.greet("World");  // argCount=2: args[0]=obj, args[1]="World"
         */
        void addNativeMethod(Value classValue, const std::string& methodName, NativeFn function, std::vector<NativeSpec> specs = {})
        {
            if (not IS_CLASS(classValue))
            {
                throw std::runtime_error("addNativeMethod: first argument must be a class");
            }

            Klass* klass = asClass(classValue);
            Value nativeFunc = createNativeFunction(function, std::move(specs));
            klass->setMethod(methodName, nativeFunc);
        }

        // Native module system - per VM instance
        template<typename T>
        void addNativeModule(const std::string& moduleName, const T& moduleData)
        {
            static_assert(std::is_base_of<NativeModule, T>::value, "Module must derive from NativeModule");

            NativeModuleData data;
            data.functions = moduleData.exportedFunctions;
            data.declarations = moduleData.exportedDeclarations;
            data.variables = moduleData.exportedVariables;
            // Capture the full derived type, not just the base class
            data.init = [moduleData](VM* vm) { moduleData.init(vm); };
            nativeModules[moduleName] = data;

            // Note: Module is registered but not loaded into global scope
            // It will be loaded when explicitly imported via: import moduleName
        }

        bool loadNativeModule(const std::string& moduleName)
        {
            auto it = nativeModules.find(moduleName);
            if (it == nativeModules.end())
            {
                LOG_WARNING("VM", "Native module '" << moduleName << "' not found");
                return false;
            }

            // Define all native functions from the module into this VM's globals
            std::set<std::string> hiddenNames;

            for (const auto& [owner, owned] : it->second.declarations)
                for (const auto& overload : owned.overloads)
                    hiddenNames.insert(overload.hiddenName);

            // The names this load defined: a name already a global (the host's own, a script's value,
            // this module imported before) keeps its declaration
            std::set<std::string> installed;

            for (const auto& [name, func] : it->second.functions)
            {
                if (hiddenNames.count(name))
                    continue;

                // Its declaration goes with it: the global now answers for the name
                const auto declaration = it->second.declarations.find(name);

                if (declaration == it->second.declarations.end())
                {
                    defineNative(name, func);
                    continue;
                }

                if (defineNative(name, func, declaration->second.specs))
                {
                    globalDeclarations[name].overloads = declaration->second.overloads;
                    installed.insert(name);
                }
            }

            // An overload's hidden name, with the specs of that overload, only beside the function this
            // load defined: an overload of a name that is not the module's function would be called for it
            for (const auto& [owner, owned] : it->second.declarations)
            {
                if (not installed.count(owner))
                    continue;

                for (const auto& overload : owned.overloads)
                    defineNative(overload.hiddenName, overload.function, overload.specs);
            }

            // Define all native variables from the module into this VM's globals
            for (const auto& [name, value] : it->second.variables)
            {
                // Skip if already defined in globals
                if (IS_UNDEFINED(findGlobal(name)))
                {
                    defineGlobal(name, elementToValue(value));
                }
            }

            it->second.init(this);

            return true;
        }

        bool hasNativeModule(const std::string& moduleName) const
        {
            return nativeModules.find(moduleName) != nativeModules.end();
        }

        // `import "module" as alias`: the module's functions and variables in a table bound to the
        // global `alias` (replacing what it held), no flat names
        bool loadNativeModuleAs(const std::string& moduleName, const std::string& alias)
        {
            auto it = nativeModules.find(moduleName);
            if (it == nativeModules.end())
            {
                LOG_WARNING("VM", "Native module '" << moduleName << "' not found");
                return false;
            }

            Value table = createTable();
            ObjInstance* instance = asInstance(table);

            for (const auto& [name, func] : it->second.functions)
                instance->setField(name, createNativeFunction(func), this);

            for (const auto& [name, value] : it->second.variables)
                instance->setField(name, elementToValue(value), this);

            // Takes the table's reference and releases what the global held
            defineGlobal(alias, table);

            it->second.init(this);

            return true;
        }

        // How a native import is kept in Chunk::importedModules: the module's name for a plain
        // import, "module as alias" for an `as` import. A record made before `as` existed is a
        // plain name, so it still loads flat
        static std::string importRecord(const std::string& moduleName, const std::string& alias)
        {
            return alias.empty() ? moduleName : moduleName + " as " + alias;
        }

        // The import a record of Chunk::importedModules stands for, done again
        bool replayImport(const std::string& record)
        {
            const auto at = record.find(" as ");
            if (at == std::string::npos)
                return loadNativeModule(record);

            return loadNativeModuleAs(record.substr(0, at), record.substr(at + 4));
        }

        template <typename Type>
        _unique_id getGlobalGenericId() const noexcept
        {
            static const _unique_id id = globalIdGenerator.generateId();
            return id;
        }

        template <typename Type>
        _unique_id getTypeId() const noexcept
        {
            auto globalId = getGlobalGenericId<Type>();

            auto it = idMap.find(globalId);

            // Todo add a variable to keep track of the running state of the ECS
            if (it == idMap.end())
            {
                LOG_MILE("ID", "Generating a new id (in compiler) for " << typeid(Type).name());

                return idMap[globalId] = idGenerator.generateId();
            }

            return it->second;

            // This can't work as the static make this id the same through all the different object
            // static const _unique_id id = idGenerator.generateId();
            // return id;
        }

        static UniqueIdGenerator globalIdGenerator;
        mutable UniqueIdGenerator idGenerator;
        mutable std::unordered_map<_unique_id, _unique_id> idMap;

        // Test helper: Set up VM with a specific chunk for testing
        void setupTestChunk(const Chunk& chunk)
        {
            // Create a temporary function object for testing: in the pool, as its closure counts a
            // reference to it in its slot (createClosure)
            auto* testFunction = asFunction(createFunction());
            testFunction->chunk = chunk;
            testFunction->name = "test";
            testFunction->arity = 0;

            // Create a closure for the function
            Value closureValue = createClosure(testFunction);
            Closure* closure = asClosure(closureValue);

            // Push the closure onto the stack (this is what the VM normally does)
            push(closureValue);

            // Set up the first frame
            frameCount = 1;
            frames[0].closure = closure;
            frames[0].ip = testFunction->chunk.code.data();
            // slots should point PAST the closure (where local variables start)
            frames[0].slots = stack.data() + 1;  // Skip the closure at stack[0]
            frames[0].stackBase = stack.data();
            currentFrame = &frames[0];
        }

        // Helper methods for interpreting bytecode
        InterpretResult executeChunk(ObjFunction* funcObj, int argCount, const std::string& scriptName = "");
        void cleanupFunction(ObjFunction* funcObj);

        // A script's function called as the run's first frame (interpret, executeChunk), before the freeze
        void callScript(ObjFunction* funcObj, int argCount);

        // Function pointer dispatch methods
        void vm_return(InterpretResult result);
        static void register_builtin_operations();
        static void register_operation(uint8_t opcode, OpDecodedHandler decodedHandler, uint8_t flags = 0);
        void initialize_builtin_classes();

        std::string currentFileName;

        // Each native fun that checked clean, its typed AST as a Native object in .sz text, hash written in
        // (TypeInferencePass): the CLI writes them with --typed-natives (aot/typed_sz.h)
        std::vector<std::string> typedNatives;

        // What became of each of them, in the same order: compiled (hash set) or left interpreted
        std::vector<NativeOutcome> nativeOutcomes;

        // Each module an import read from its .pgc, not compiled: its name and the file. Its native funs
        // have no typed AST, they run as bytecode (an export says so)
        std::vector<std::pair<std::string, std::string>> modulesFromBytecode;

        // The module file being compiled from source while the script imports it; empty for the script itself
        std::string compilingModule;

        std::unordered_map<std::string, NativeFn> registeredNativeFunctions;

        // Track all compiled functions for profiling
        std::vector<ObjFunction*> compiledFunctions;
    };

    // Inline implementations for critical performance functions
    inline Value VM::retainValue(Value v)
    {
        // Fast path: primitives and doubles don't need refcounting
        if (not requiresRefCount(v))
            return v;

        // Every heap value has its count (trackNewValue): no bounds to test. A constant's is immortal
        // (freezeConstantIndices) and only read: written, a constant shared by every pass of a loop
        // chained each retain to the store of the one before
        uint32_t& count = pools.countOf(v);

        if (count < VMPools::immortalCount)
            ++count;

#ifdef DEBUG_RUNTIME_MEMORY
        std::cout << "Retained " << valueTypeName(v) << "[" << pools.indexOf(v) << "], count: " << count << std::endl;
#endif

        return v;
    }

    inline bool VM::releaseValue(Value v)
    {
        // Fast path: primitives and doubles don't need cleanup
        if (not requiresRefCount(v))
            return false;

        // A constant's count is immortal and only read. One already at 0 (released once too often)
        // stays there and is not deleted twice. Both in one test: 0 - 1 wraps past every immortal count
        uint32_t& count = pools.countOf(v);

        if (count - 1u >= VMPools::immortalCount - 1u)
            return false;

        if (--count == 0)
        {
#ifdef DEBUG_RUNTIME_MEMORY
            std::cout << "Releasing " << valueTypeName(v) << "[" << pools.indexOf(v) << "]" << std::endl;
#endif
            return true; // Should delete - refcount reached zero
        }

        return false; // Don't delete - still has references
    }

    inline Value VM::trackNewValue(const Value& v)
    {
        // Fast path: primitives and doubles don't need tracking
        if (not requiresRefCount(v))
            return v;

        // For newly created objects, start with refcount=1: the count is in the slot's header
        pools.countOf(v) = 1;

#ifdef DEBUG_RUNTIME_MEMORY
        std::cout << "Tracking new " << valueTypeName(v) << "[" << pools.indexOf(v) << "]" << std::endl;
#endif

        return v;
    }
}