#pragma once

#include "chunk.h"
#include <deque>
#include <ostream>
#include <string>
#include <cstdint>
#include <vector>
#include <unordered_map>

namespace pg
{
    // Forward declarations
    struct VM;
    struct DecodedInstruction;
    struct TypeSpec;
    struct Shape;
    struct Klass;
    struct Closure;

    // What a field read or write learned the last time it ran, for one shape (object.h): the next
    // table of that shape is read or written at the slot, without looking the name up
    struct PropertyCache
    {
        const std::string* name = nullptr;  // The field
        Shape* shape = nullptr;             // A shape it found the field in...
        uint32_t slot = 0;                  // ...at this slot
        Shape* addFrom = nullptr;           // A write that added the field: from this shape...
        Shape* addTo = nullptr;             // ...to this one
    };

    // What a table literal built the last time: the keys it was given (values whose meaning cannot
    // change: constant strings, inline strings, integers) and the shape they made
    struct LiteralCache
    {
        Shape* shape = nullptr;
        std::vector<Value> keys;
        uint32_t epoch = 0;                 // The VM's cacheEpoch when learned: a freed function's
                                            // constants may come back as other strings
    };

    // What a method call learned the last time it ran: an instance of this shape has no field of the
    // name (a field is never removed, so the shape says it), and its class, while its stamp is the
    // same, has this script method. The next call on an instance of that shape and class goes
    // straight to the method, where each looked the name up in the fields and then in the methods
    struct InvokeCache
    {
        const std::string* name = nullptr;  // The method
        const Shape* shape = nullptr;
        const Klass* klass = nullptr;
        uint64_t stamp = 0;                 // Klass::stamp when learned
        Closure* method = nullptr;
    };

    // What a call learned the last time it ran: the shared closure of a function without upvalues
    // (ObjFunction::sharedClosure), which is never freed while the VM runs, so no other closure ever
    // has its value. A call of that value again, with the call's own count of arguments (the arity
    // it was checked against), pushes the frame from here without looking the closure up
    struct CallCache
    {
        Value callee = makeClosureValue(nullptr);  // No closure's (none lives at 0): nothing is learned yet
        Closure* closure = nullptr;
        uint8_t* ip = nullptr;                        // Its function's bytecode, for CallFrame::ip
        const DecodedInstruction* entry = nullptr;    // Its function's first decoded instruction
    };

    // Decoded handlers return the next instruction to execute. The dispatch
    // loop is `while (instr) instr = instr->decodedHandler(vm, *instr);` so
    // the instruction pointer lives in a register, not in VM memory.
    // Fall-through handlers return `&instr + 1` (instructions are
    // contiguous); jumps return the pre-resolved jumpTargetPtr; final
    // returns / runtime errors record the result via vm_return and return
    // nullptr to stop the loop.
    typedef const DecodedInstruction* (*OpDecodedHandler)(VM* vm, const DecodedInstruction& instr);

    // ============================================================================
    // PRE-DECODED INSTRUCTION FORMAT
    // ============================================================================
    // This structure represents a fully decoded instruction ready for execution.
    // All operands are pre-extracted, handler is pre-looked-up.
    // Goal: Eliminate instruction fetch and decode overhead at runtime.
    // ============================================================================

    // Hot half of a decoded instruction: ONLY what handlers read on the
    // dispatch path. 24 bytes - 2.6 instructions per cache line. Everything
    // decode-time or debug-only lives in the parallel DecodedInstructionMeta
    // array.
    struct DecodedInstruction
    {
        OpDecodedHandler decodedHandler = nullptr; // Pre-resolved handler that receives the full instruction

        // Per-opcode pre-resolved pointer. The three uses are mutually
        // exclusive: an op is a jump, a constant load, or a property/invoke
        // op - never two at once.
        union
        {
            // Jump target (control-flow ops). Filled by resolveJumpTargets
            // once the instructions vector is final; jump handlers return
            // it directly.
            const DecodedInstruction* jumpTargetPtr = nullptr;

            // Constant pointer (OP_Constant/OP_LongConstant) - eliminates
            // the chunk.constants[index] lookup during execution.
            Value* constantPtr;

            // Property name (OP_Get_Property, OP_Set_Property, OP_Invoke)
            // - eliminates the chunk.constantStrings[index] lookup.
            const std::string* propertyNamePtr;

            // OP_Get_Property / OP_Set_Property: the name and what was learned of it
            PropertyCache* propertyCache;

            // OP_Build_Table
            LiteralCache* literalCache;

            // OP_Invoke: the name and what was learned of it
            InvokeCache* invokeCache;

            // OP_Call: what was learned of the function it called
            CallCache* callCache;

            // OP_Convert: the type its operand's text names (internType)
            const TypeSpec* convertType;
        };

        // Operand storage (union to save space)
        union
        {
            uint8_t bytes[4];        // Generic byte access
            uint32_t dword;          // 32-bit operand
            uint16_t word;           // 16-bit operand
            uint8_t byte;            // 8-bit operand

            struct OperandBytes     // For multi-operand instructions (e.g., OP_AddLL)
            {
                uint8_t byte1;
                uint8_t byte2;
                uint8_t byte3;
                uint8_t byte4;
            } indexed;
        } operands;
    };

    // Dispatch reads this struct once per instruction - keep it lean. If a
    // new field is genuinely hot, it must fit here; anything else belongs
    // in DecodedInstructionMeta. It is 24 bytes with 64-bit pointers and
    // 12 with 32-bit ones (wasm32), hence the upper bound.
    static_assert(sizeof(DecodedInstruction) <= 24,
                  "DecodedInstruction grew past 24 bytes - move cold fields to DecodedInstructionMeta");

    // Cold half: decode-time bookkeeping and debug/profiling metadata,
    // stored in DecodedChunk::meta parallel to the instructions array
    // (same index). Read by the decoder, the profiler/debug-trace loop
    // variants, error reporting, and the rare op_closure handler - never
    // on the per-instruction dispatch path.
    struct DecodedInstructionMeta
    {
        size_t  bytecodeOffset = 0;  // Offset of the instruction in chunk.code
        int     lineNumber = -1;     // For error reporting
        uint8_t originalOpcode = 0;  // For debugging/profiling (head opcode when fused)
        uint8_t flags = 0;           // Instruction properties (see OpCodeInfo flags)
        uint8_t operandBytes = 0;    // Number of operand bytes
        uint8_t fusedLength = 0;     // 0 = plain decode; N = this instruction
                                     // replaces N original instructions (decode-
                                     // time fusion). Resolvers skip fused entries.

        // Stack effect of FUSED instructions, recorded at fusion time and
        // consumed by the indexed-access sweep (fuseIndexedAccess). 0xFF =
        // unknown (acts as a scan barrier). Plain instructions derive their
        // effect from originalOpcode instead.
        uint8_t stackPops = 0xFF;
        uint8_t stackPushes = 0xFF;

        // Display name for fused instructions (profiler / debugging).
        // Points into the fusion name interner (program lifetime); nullptr
        // for plain instructions, which use opcodeToString(originalOpcode).
        const std::string* fusedName = nullptr;

        // Flag checks (matching OpCodeInfo flags)
        bool isPure() const { return (flags & 0x01) != 0; }
        bool isBatchable() const { return (flags & 0x20) != 0; }
        bool hasControlFlow() const { return (flags & 0x08) == 0; }  // NO_BRANCH flag is NOT set
    };

    // ============================================================================
    // DECODED CHUNK - Execution-Optimized Representation
    // ============================================================================
    // This is the "compiled" version of a Chunk, optimized for execution speed.
    // Created once from Chunk, then executed many times without decode overhead.
    // ============================================================================

    // Bytecode offset -> decoded instruction index, for the offset of every instruction (and the end
    // of the code): a vector indexed by offset, `none` where no instruction starts. A hash map of
    // every instruction cost an allocation each, a third of decoding
    struct OffsetIndex
    {
        static constexpr uint32_t none = UINT32_MAX;

        std::vector<uint32_t> indexOf;

        void set(size_t offset, size_t index)
        {
            if (offset >= indexOf.size())
                indexOf.resize(offset + 1, none);

            indexOf[offset] = static_cast<uint32_t>(index);
        }

        // The index of the instruction at `offset`, `none` when no instruction starts there
        uint32_t at(size_t offset) const
        {
            return offset < indexOf.size() ? indexOf[offset] : none;
        }
    };

    struct DecodedChunk
    {
        // Array of pre-decoded instructions (the "executable code")
        std::vector<DecodedInstruction> instructions;

        // Cold metadata, parallel to `instructions` (same index). Look up
        // an instruction's metadata via `meta[instr - instructions.data()]`.
        std::vector<DecodedInstructionMeta> meta;

        // Batch metadata: groups of consecutive pure instructions
        struct PureBatch
        {
            size_t startIndex;       // First instruction in batch
            size_t count;            // Number of instructions in batch
            int8_t netStackEffect;   // Total stack effect of batch
        };
        std::vector<PureBatch> pureBatches;

        // Jump target mapping: bytecode offset -> decoded instruction index
        // Needed for control flow instructions
        OffsetIndex jumpTargets;

        // Instruction INDICES targeted by fused conditional branches (their
        // original opcode/operands are gone after fusion, so
        // branchTargetOffsetOf cannot decode them). Recorded by
        // fuseInstructions' fixup step; read by fuseIndexedAccess and
        // fuseDeferredOperands for their jump-into-window checks, and
        // remapped by compactElided.
        std::vector<size_t> fusedBranchTargets;

        // The fused conditional branches themselves: `relative` ones keep their target as a distance
        // in the operand bytes, the others as a pointer. compactElided moves both.
        struct FusedBranch { size_t index; bool relative; };
        std::vector<FusedBranch> fusedBranches;

        // What the field accesses and the table literals learn as they run (a deque: the instructions
        // point at its elements, which never move)
        std::deque<PropertyCache> propertyCaches;
        std::deque<LiteralCache> literalCaches;
        std::deque<InvokeCache> invokeCaches;
        std::deque<CallCache> callCaches;

        // Back-reference to original bytecode chunk
        const Chunk* originalChunk;

        // Performance hints
        bool hasLoops;               // Contains OP_Loop
        bool hasCalls;               // Contains OP_Call
        size_t hotPathLength;        // Longest pure batch (for statistics)
        size_t totalInstructions;    // Total number of instructions

        DecodedChunk() : originalChunk(nullptr), hasLoops(false), hasCalls(false),
                        hotPathLength(0), totalInstructions(0) {}

        // Find decoded instruction index from bytecode offset
        size_t findInstructionIndex(size_t bytecodeOffset) const
        {
            const uint32_t index = jumpTargets.at(bytecodeOffset);
            if (index != OffsetIndex::none)
            {
                return index;
            }
            // Fallback: linear search (shouldn't happen if jumpTargets is built correctly)
            for (size_t i = 0; i < meta.size(); ++i)
            {
                if (meta[i].bytecodeOffset == bytecodeOffset)
                {
                    return i;
                }
            }
            return 0;  // Last resort
        }

        // Check if instruction index is at the start of a pure batch
        const PureBatch* findBatchAt(size_t instructionIndex) const
        {
            for (const auto& batch : pureBatches)
            {
                if (batch.startIndex == instructionIndex)
                {
                    return &batch;
                }
            }
            return nullptr;
        }
    };

    // ============================================================================
    // CHUNK DECODER - Converts Bytecode to Decoded Format
    // ============================================================================

    class ChunkDecoder
    {
    public:
        // Main API: decode a bytecode chunk into execution-optimized format
        // `name` is the function's, for the decoded dump's header
        DecodedChunk* decode(const Chunk& chunk, VM* vm, const std::string& name = std::string());

    private:
        // Decode a single instruction at given offset, filling the hot
        // instruction and its cold metadata.
        void decodeInstruction(
            const Chunk& chunk,
            size_t offset,
            VM* vm,
            DecodedInstruction& instr,
            DecodedInstructionMeta& meta,
            size_t& nextOffset  // Output: where next instruction starts
        );

        // Analyze and group pure instruction sequences
        void analyzePureBatches(DecodedChunk* decoded);

        // Decode-time superinstruction fusion: collapses windows of pure
        // producer/op/consumer instructions into single fused
        // DecodedInstructions (specialized handlers, NO new opcodes - the
        // bytecode is untouched). Gated by vm->enableDecodeFusion.
        void fuseInstructions(DecodedChunk* decoded, const Chunk& chunk, VM* vm);

        // Second fusion sweep: indexed accesses whose target is a plain
        // local (`v[expr]` read/write) are rewritten so the container handle
        // is read straight from the slot (borrowed) instead of being pushed,
        // retained and released around the index expression.
        void fuseIndexedAccess(DecodedChunk* decoded);

        // Third sweep: a local or a constant pushed before the right-hand side of the op that takes
        // it (`s + v[i]`, `1.0 / (2 * i + 1)`, `o.f = x`): the push taken out, the op reading it where
        // it is. Calls may stand between for a constant, or a local no closure of the function takes
        void fuseDeferredOperands(DecodedChunk* decoded, const Chunk& chunk, VM* vm);

        // Takes out what fuseIndexedAccess elided, so it costs no dispatch: moves the instructions
        // down and everything that points at them.
        void compactElided(DecodedChunk* decoded);

        // Two instructions that follow each other run in one dispatch (fusion::fusedThen): the first
        // takes a handler that runs both, the second stays as it is. Not while profiling, which
        // counts each instruction
        void pairInstructions(DecodedChunk* decoded, VM* vm);

        // `len(x)`, x a local or `t[i]` of locals: the Get_Constant_Global of `len` measures x itself
        // while the global is the native (fusion::fusedLen). Needs the global slots resolved
        void fuseLenCalls(DecodedChunk* decoded, VM* vm);

        // `xs[j]`, xs a global and j a local: the Get_Constant_Global reads the element itself while
        // the global holds a list (fusion::fusedGetIndexGlobal). Needs the global slots resolved
        void fuseGlobalIndexReads(DecodedChunk* decoded);

        // A for-in's head (CParser::emitForIn) followed by its list step: the head's Get_Local of __iter
        // reads a list's element itself and goes straight to the body (fusion::fusedForInList). Needs
        // the jump targets resolved
        void fuseForInHeads(DecodedChunk* decoded);

        // Build jump target map for control flow
        void buildJumpTargets(const Chunk& chunk, DecodedChunk* decoded);

        // Optimize: pre-resolve constant pointers
        void resolveConstantPointers(DecodedChunk* decoded, const Chunk& chunk);

        void resolveJumpTargets(DecodedChunk* decoded);

        // Optimize: pre-resolve constant-global ops to a dense VM global slot
        // (and the value's constant pointer for set/define). Eliminates the
        // per-access string copy + hash. Needs the VM for the slot registry.
        void resolveGlobalSlots(DecodedChunk* decoded, const Chunk& chunk, VM* vm);
    };

    // Where each decoded chunk is dumped when its decoding ends (null: nowhere). Debug output: the
    // text has no addresses, so two runs of a script print the same
    void setDecodedDumpStream(std::ostream* out);

    // One header line (name, instruction count), then a line per instruction: index, bytecode offset,
    // source line, name, fused length, stack pops and pushes, the four operand bytes in hex, the
    // jump target as an index, the handler (a fused name, `paired`, or `-`)
    void dumpDecodedChunk(const DecodedChunk& decoded, const std::string& name, std::ostream& out);
} // namespace pg
