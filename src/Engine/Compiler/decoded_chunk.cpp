#include "stdafx.h"
#include "decoded_chunk.h"
#include "vm.h"
#include "logger.h"
#include "compiler_debug.h"
#include "decoded_fusion.h"
#include "Interpreter/typespec.h"

#include <array>
#include <ostream>
#include <map>
#include <optional>
#include <unordered_set>
#include <cstdint>

namespace pg
{
    // Computes the branch-target bytecode offset of a decoded control-flow
    // instruction. Single source of truth shared by resolveJumpTargets and
    // the fusion pass (a jump landing inside a fusion window forbids it).
    // Returns false for non-branching instructions.
    static bool branchTargetOffsetOf(const DecodedInstruction& instr,
                                     const DecodedInstructionMeta& meta,
                                     size_t& outOffset)
    {
        // Jump offsets are stored relative to the end of the instruction:
        // target = bytecodeOffset + instructionSize + signedOffset.
        switch (static_cast<OpCode>(meta.originalOpcode))
        {
            case OpCode::OP_Jump:
            case OpCode::OP_Jump_If_False:
            case OpCode::OP_Jump_If_False_Popping:
                // Regular jumps use 2-byte operands (big-endian, signed)
                outOffset = meta.bytecodeOffset + 1 + meta.operandBytes +
                            static_cast<int16_t>((instr.operands.indexed.byte1 << 8) |
                                                  instr.operands.indexed.byte2);
                return true;

            case OpCode::OP_Loop:
            case OpCode::OP_Jump_If_True_Popping:
                // Backward conditional/unconditional branch: unsigned distance
                // subtracted from the end of the instruction (same as OP_Loop).
                outOffset = meta.bytecodeOffset + 1 + meta.operandBytes -
                            static_cast<uint16_t>((instr.operands.indexed.byte1 << 8) |
                                                   instr.operands.indexed.byte2);
                return true;

            case OpCode::OP_Long_Jump:
            case OpCode::OP_Long_Jump_If_False:
            case OpCode::OP_Long_Jump_If_False_Popping:
                // Long jumps use 4-byte operands (big-endian, signed)
                outOffset = meta.bytecodeOffset + 1 + meta.operandBytes +
                            static_cast<int32_t>((instr.operands.indexed.byte1 << 24) |
                                                 (instr.operands.indexed.byte2 << 16) |
                                                 (instr.operands.indexed.byte3 << 8)  |
                                                  instr.operands.indexed.byte4);
                return true;

            case OpCode::OP_Long_Loop:
            case OpCode::OP_Long_Jump_If_True_Popping:
                outOffset = meta.bytecodeOffset + 1 + meta.operandBytes -
                            static_cast<uint32_t>((instr.operands.indexed.byte1 << 24) |
                                                  (instr.operands.indexed.byte2 << 16) |
                                                  (instr.operands.indexed.byte3 << 8)  |
                                                   instr.operands.indexed.byte4);
                return true;

            case OpCode::OP_Jump_If_False_R:
                // Register-based conditional jump: <slot> <offset_hi> <offset_lo>
                outOffset = meta.bytecodeOffset + 1 + meta.operandBytes +
                            static_cast<int16_t>((instr.operands.indexed.byte2 << 8) |
                                                  instr.operands.indexed.byte3);
                return true;

            default:
                return false;
        }
    }

    // One upvalue of an OP_Closure: a byte telling local from enclosing upvalue, then the index
    constexpr size_t kUpvalueEntryBytes = 2;

    // The upvalue payload after an OP_Closure's constant operand
    static size_t upvalueBytesOf(const ObjFunction& function)
    {
        return kUpvalueEntryBytes * static_cast<size_t>(function.upvalueCount);
    }

    namespace
    {
        std::ostream* decodedDumpStream = nullptr;

        // What an instruction is called: its fused name, else its opcode's
        std::string decodedName(const DecodedInstructionMeta& meta)
        {
            if (meta.fusedName != nullptr)
                return *meta.fusedName;

            return opcodeToString(static_cast<OpCode>(meta.originalOpcode));
        }
    }

    void setDecodedDumpStream(std::ostream* out)
    {
        decodedDumpStream = out;
    }

    void dumpDecodedChunk(const DecodedChunk& decoded, const std::string& name, std::ostream& out)
    {
        const std::vector<DecodedInstruction>&     instructions = decoded.instructions;
        const std::vector<DecodedInstructionMeta>& metas        = decoded.meta;
        static const char* const hex = "0123456789abcdef";

        out << "== decoded " << (name.empty() ? "<script>" : name) << " (" << instructions.size() << " instructions) ==\n";

        for (size_t i = 0; i < instructions.size(); ++i)
        {
            const DecodedInstructionMeta& meta = metas[i];
            const bool paired = meta.fusedName != nullptr and meta.fusedName->compare(0, 5, "PAIR(") == 0;

            out << i << " off=" << meta.bytecodeOffset << " line=" << meta.lineNumber << " " << decodedName(meta)
                << " len=" << static_cast<unsigned>(meta.replacedCount)
                << " pops=" << static_cast<unsigned>(meta.stackPops)
                << " pushes=" << static_cast<unsigned>(meta.stackPushes) << " ops=";

            for (int b = 0; b < 4; ++b)
            {
                if (b > 0)
                    out << ' ';

                out << hex[instructions[i].operands.bytes[b] >> 4] << hex[instructions[i].operands.bytes[b] & 0xF];
            }

            out << " target=";

            const DecodedInstruction* target = instructions[i].jumpTargetPtr;

            if (target >= instructions.data() and target < instructions.data() + instructions.size())
                out << (target - instructions.data());
            else
                out << '-';

            out << " handler=" << (paired ? "paired" : meta.fusedName != nullptr ? *meta.fusedName : std::string("-")) << "\n";
        }
    }

    // Synthetic terminator appended by appendHaltIfNeeded when a chunk's
    // last instruction is not OP_Return (possible for hand-crafted or
    // corrupted bytecode files). The dispatch loop has no bounds check -
    // it relies on every chunk ending in an instruction that never falls
    // through - so this guarantees the invariant for untrusted input.
    static const DecodedInstruction* op_halt_decoded(VM* vm, const DecodedInstruction&)
    {
        vm->runtimeError("Reached end of bytecode without OP_Return.");
        vm->vm_return(InterpretResult::RUNTIME_ERROR);
        return nullptr; // stops the dispatch loop
    }

    // The passes decode() runs, in its order. Each is described where it is defined
    static void decodeInstruction(const Chunk& chunk, size_t offset, VM* vm, DecodedInstruction& instr,
                                  DecodedInstructionMeta& meta, size_t& nextOffset);
    static void attachInlineCaches(DecodedChunk* decoded);
    static void appendHaltIfNeeded(DecodedChunk* decoded, const Chunk& chunk);
    static void fuseInstructions(DecodedChunk* decoded, const Chunk& chunk);
    static void fuseIndexedAccess(DecodedChunk* decoded);
    static void fuseLeftOperandsInPlace(DecodedChunk* decoded, const Chunk& chunk, VM* vm);
    static void compactElided(DecodedChunk* decoded);
    static void resolveConstantPointers(DecodedChunk* decoded, const Chunk& chunk);
    static void resolveJumpTargets(DecodedChunk* decoded);
    static void resolveGlobalSlots(DecodedChunk* decoded, const Chunk& chunk, VM* vm);
    static void fuseLenCalls(DecodedChunk* decoded, VM* vm);
    static void fuseLocalListPushes(DecodedChunk* decoded);
    static void fuseGlobalIndexReads(DecodedChunk* decoded);
    static void fuseForInHeads(DecodedChunk* decoded);
    static void pairInstructions(DecodedChunk* decoded, VM* vm);

    DecodedChunk* ChunkDecoder::decode(const Chunk& chunk, VM* vm, const std::string& name)
    {
        // The passes, in order. Each needs what the ones above it produced:
        //  1. decodeInstruction per bytecode instruction: handler, operands,
        //     meta, and the jumpTargets offset -> index map.
        //  2. attachInlineCaches: a property, invoke, call or table-literal
        //     cache per instruction; needs propertyNamePtr from step 1.
        //  3. appendHaltIfNeeded: a terminator appended when the chunk does
        //     not end in OP_Return. Before any pointer into the instructions
        //     is stored, since push_back can reallocate the vector.
        //  4. fuseInstructions, fuseIndexedAccess, fuseLeftOperandsInPlace,
        //     compactElided (only with enableDecodeFusion): fuse windows,
        //     then drop the elided no-ops and remap jumpTargets. All come
        //     before the resolvers, which store pointers into the final array.
        //  5. resolveConstantPointers: constantPtr of OP_Constant / OP_LongConstant.
        //  6. resolveJumpTargets: jumpTargetPtr for the unfused jumps (the
        //     fused branches got theirs in step 4).
        //  7. resolveGlobalSlots: the global name constant becomes a slot in
        //     operands.dword. Before 8, which reads the slot or the handler it installs.
        //  8. fuseLenCalls, fuseLocalListPushes, fuseGlobalIndexReads,
        //     fuseForInHeads (only with enableDecodeFusion). fuseForInHeads
        //     reads the jumpTargetPtr of step 6.
        //  9. pairInstructions (not while profiling): runs last. Nothing
        //     moves instructions after compactElided, which the handlers
        //     that read their neighbours (see fusion_pairs.h) rely on.
        DecodedChunk* decoded = new DecodedChunk();
        decoded->originalChunk = &chunk;

        if (chunk.code.empty())
        {
            return decoded;
        }

        // Reserve space (avoid reallocations)
        decoded->instructions.reserve(chunk.code.size());
        decoded->meta.reserve(chunk.code.size());

        // Decode all instructions and build jump target map (an entry for every offset, one past the end too)
        decoded->jumpTargets.indexOf.assign(chunk.code.size() + 1, OffsetIndex::none);

        size_t offset = 0;
        size_t instructionIndex = 0;

        while (offset < chunk.code.size())
        {
            // Record jump target mapping (bytecode offset to instruction index)
            // Every offset gets an entry, since any of these can be a branch target:
            // the jumps, conditional jumps and loops, short and long forms
            decoded->jumpTargets.set(offset, instructionIndex);

            size_t nextOffset;
            DecodedInstruction instr;
            DecodedInstructionMeta meta;
            decodeInstruction(chunk, offset, vm, instr, meta, nextOffset);

            decoded->instructions.push_back(instr);
            decoded->meta.push_back(meta);
            offset = nextOffset;
            instructionIndex++;
        }

        attachInlineCaches(decoded);
        appendHaltIfNeeded(decoded, chunk);

        const bool fuse = vm != nullptr and vm->enableDecodeFusion;

        if (fuse)
        {
            fuseInstructions(decoded, chunk);
            fuseIndexedAccess(decoded);
            fuseLeftOperandsInPlace(decoded, chunk, vm);
            compactElided(decoded);
        }

        resolveConstantPointers(decoded, chunk);
        resolveJumpTargets(decoded);
        resolveGlobalSlots(decoded, chunk, vm);

        if (fuse)
        {
            fuseLenCalls(decoded, vm);
            fuseLocalListPushes(decoded);
            fuseGlobalIndexReads(decoded);
            fuseForInHeads(decoded);
        }

        if (fuse and not vm->profiler.isEnabled())
            pairInstructions(decoded, vm);

        if (decodedDumpStream != nullptr)
            dumpDecodedChunk(*decoded, name, *decodedDumpStream);

        LOG_INFO("ChunkDecoder", "Decoded " << decoded->instructions.size() << " instructions");

        return decoded;
    }

    // One bytecode instruction at `offset` decoded: its handler, operands and resolved name or type
    // into `instr`, the rest into `meta`. `nextOffset` is where the next instruction starts
    static void decodeInstruction(
        const Chunk& chunk,
        size_t offset,
        VM* vm,
        DecodedInstruction& instr,
        DecodedInstructionMeta& meta,
        size_t& nextOffset)
    {
        uint8_t opcode = chunk.code[offset];
        meta.originalOpcode = opcode;
        meta.bytecodeOffset = offset;

        // Look up handler and metadata
        const OpCodeInfo& info = vm->operations[opcode];
        instr.decodedHandler = info.decodedHandler;

        // Get line number for error reporting
        if (offset < chunk.lines.size())
        {
            meta.lineNumber = chunk.lines[offset];
        }
        else
        {
            meta.lineNumber = -1;
        }

        // The operand bytes follow the opcode; an instruction cut short by the end of the code keeps zeros
        const size_t operandBytes = std::max(getInstructionSize(static_cast<OpCode>(opcode)), 1) - 1;
        meta.operandBytes = operandBytes;
        instr.operands.dword = 0;

        if (offset + operandBytes < chunk.code.size())
            for (size_t i = 0; i < operandBytes; ++i)
                instr.operands.bytes[i] = chunk.code[offset + 1 + i];

        // A long form is decoded as its short opcode with the full index, so the handlers, the inline caches
        // and the fusions see one instruction. operandBytes keeps the real size: jump targets are bytecode offsets
        const OpCode shortOp = shortFormOf(static_cast<OpCode>(opcode));
        const bool longForm = shortOp != static_cast<OpCode>(opcode);

        if (longForm)
        {
            opcode = static_cast<uint8_t>(shortOp);
            meta.originalOpcode = opcode;
            instr.decodedHandler = vm->operations[opcode].decodedHandler;
        }

        // The index or count of the instruction, from its first operand byte or its three bytes, high first
        const uint32_t firstIndex = longForm ? (static_cast<uint32_t>(instr.operands.bytes[0]) << 16) |
                                               (static_cast<uint32_t>(instr.operands.bytes[1]) << 8) |
                                                static_cast<uint32_t>(instr.operands.bytes[2])
                                             : instr.operands.bytes[0];

        switch (shortOp)
        {
            // Their handlers read the index from the whole operand
            case OpCode::OP_Closure:
            case OpCode::OP_Class:
            case OpCode::OP_Method:
            case OpCode::OP_Build_Vector:
            case OpCode::OP_Build_Table:
                instr.operands.dword = firstIndex;
                break;
            default:
                break;
        }

        // Pre-resolve property-name pointer for ops that index into
        // chunk.constantStrings, so handlers can dereference directly
        // instead of doing constantStrings[index] at runtime.
        switch (static_cast<OpCode>(opcode))
        {
            case OpCode::OP_Get_Property:
            case OpCode::OP_Set_Property:
                if (firstIndex < chunk.constantStrings.size())
                    instr.propertyNamePtr = &chunk.constantStrings[firstIndex];
                break;
            case OpCode::OP_Invoke:
                if (firstIndex < chunk.constantStrings.size())
                    instr.propertyNamePtr = &chunk.constantStrings[firstIndex];

                // The argument count goes where the handler and the stack effects read it, after a one-byte name
                if (longForm)
                {
                    const uint8_t argCount = instr.operands.bytes[3];
                    instr.operands.dword = 0;
                    instr.operands.indexed.byte2 = argCount;
                }
                break;
            case OpCode::OP_Convert:
                instr.convertType = firstIndex < chunk.constantStrings.size()
                                        ? internType(chunk.constantStrings[firstIndex])
                                        : nullptr;
                break;
            case OpCode::OP_Check_Distinct:
            {
                // The slot comes first (byte1, read by the handler), then the message's index
                const uint32_t messageIndex = longForm ? (static_cast<uint32_t>(instr.operands.bytes[1]) << 16) |
                                                         (static_cast<uint32_t>(instr.operands.bytes[2]) << 8) |
                                                          static_cast<uint32_t>(instr.operands.bytes[3])
                                                       : instr.operands.indexed.byte2;

                if (messageIndex < chunk.constantStrings.size())
                    instr.propertyNamePtr = &chunk.constantStrings[messageIndex];
                break;
            }
            default:
                break;
        }

        nextOffset = offset + 1 + operandBytes;

        // OP_Closure carries a variable-length upvalue payload (2 bytes per
        // upvalue) after its constant operand. The payload is read by
        // op_closure_decoded through the frame ip, not dispatched - skip it
        // here so its bytes aren't decoded as spurious instructions.
        if (static_cast<OpCode>(opcode) == OpCode::OP_Closure
            and instr.operands.dword < chunk.constants.size())
        {
            const Value& functionValue = chunk.constants[instr.operands.dword];
            if (IS_FUNC(functionValue))
            {
                ObjFunction* function = vm->asFunction(functionValue);
                if (function != nullptr)
                {
                    nextOffset += upvalueBytesOf(*function);
                }
            }
        }
    }

    // Each field access and table literal its own cache, pointed at by the instruction (the name
    // the decoder resolved moves into the field access's)
    static void attachInlineCaches(DecodedChunk* decoded)
    {
        for (size_t i = 0; i < decoded->instructions.size(); ++i)
        {
            const auto op = static_cast<OpCode>(decoded->meta[i].originalOpcode);
            DecodedInstruction& at = decoded->instructions[i];

            if (op == OpCode::OP_Get_Property or op == OpCode::OP_Set_Property)
            {
                decoded->propertyCaches.emplace_back();
                decoded->propertyCaches.back().name = at.propertyNamePtr;
                at.propertyCache = &decoded->propertyCaches.back();
            }
            else if (op == OpCode::OP_Build_Table)
            {
                decoded->literalCaches.emplace_back();
                at.literalCache = &decoded->literalCaches.back();
            }
            else if (op == OpCode::OP_Invoke)
            {
                decoded->invokeCaches.emplace_back();
                decoded->invokeCaches.back().name = at.propertyNamePtr;
                at.invokeCache = &decoded->invokeCaches.back();
            }
            else if (op == OpCode::OP_Call)
            {
                decoded->callCaches.emplace_back();
                at.callCache = &decoded->callCaches.back();
            }
        }
    }

    // Guarantees the no-fall-through terminator the dispatch loop relies on (op_halt_decoded). It
    // is appended before fusion and the resolvers store any pointer into the instructions:
    // push_back can reallocate the vector, which would dangle them.
    static void appendHaltIfNeeded(DecodedChunk* decoded, const Chunk& chunk)
    {
        if (decoded->meta.back().originalOpcode == static_cast<uint8_t>(OpCode::OP_Return))
            return;

        DecodedInstruction halt{};
        halt.decodedHandler = op_halt_decoded;
        decoded->instructions.push_back(halt);

        DecodedInstructionMeta haltMeta{};
        haltMeta.originalOpcode = static_cast<uint8_t>(OpCode::OP_Return); // skipped by resolveConstantPointers
        haltMeta.lineNumber     = chunk.lines.empty() ? -1 : chunk.lines.back();
        haltMeta.bytecodeOffset = chunk.code.size();
        decoded->meta.push_back(haltMeta);

        // A forward jump targeting end-of-code resolves to the halt.
        decoded->jumpTargets.set(chunk.code.size(), decoded->instructions.size() - 1);
    }

    // ======================================================================
    // Decode-time superinstruction fusion.
    //
    // Walks the decoded stream with the stack-effect classifications from
    // fusion_classify.h and collapses producer/op/consumer windows into one
    // fused DecodedInstruction. The bytecode is untouched - fused handlers
    // exist only in the decoded form. See fusion_binary.h for the encoding
    // contract (operand bytes, single union pointer).
    // ======================================================================

    namespace
    {
        // A local's slot is a byte
        constexpr size_t kMaxLocals = 256;

        // How far fuseIndexedAccess looks past the container's Get_Local for the index op: the
        // instructions of the index (a read), or of the index and the value (a write)
        constexpr size_t kIndexedAccessScanLimit = 24;

        // How far fuseLeftOperandsInPlace looks past the operand's push for the op that takes it: the
        // instructions of the right-hand side
        constexpr size_t kLeftOperandScanLimit = 32;

        // The profiler name of an instruction taken out because the fused handler after it does its work
        constexpr const char* kElidedProducerName = "ELIDED_Producer";

        // A fusable input source extracted from a producer instruction (or
        // the stack / an OP_AddLL-style fused op's embedded operand).
        struct SrcDesc
        {
            fusion::Src kind          = fusion::Src::Stack;
            uint8_t     slotOrLiteral = 0;  // slot index or short-int literal
            uint32_t    constIndex    = 0;  // when kind == Const
        };

        bool producerToSrc(const DecodedInstruction& instr, fusion::Producer p, SrcDesc& out)
        {
            switch (p)
            {
                case fusion::Producer::Local:
                    out.kind = fusion::Src::Local;
                    out.slotOrLiteral = instr.operands.byte;
                    return true;
                case fusion::Producer::ShortInt:
                    out.kind = fusion::Src::ShortInt;
                    out.slotOrLiteral = instr.operands.byte;
                    return true;
                case fusion::Producer::Const:
                    out.kind = fusion::Src::Const;
                    out.constIndex = instr.operands.byte;
                    return true;
                case fusion::Producer::NoneLiteral:
                    out.kind = fusion::Src::Const;
                    out.constIndex = fusion::kNoneConstIndex;
                    return true;
                default:
                    return false;
            }
        }

        // The value a Const source reads: the shared none for an OP_None, else the chunk's constant.
        // False when the index is past the chunk's constants
        bool resolveConstSource(const SrcDesc& src, const Chunk& chunk, const Value*& out)
        {
            if (src.constIndex == fusion::kNoneConstIndex)
                out = &fusion::noneConstant;
            else if (src.constIndex >= chunk.constants.size())
                return false;
            else
                out = &chunk.constants[src.constIndex];

            return true;
        }

        // The constant index of OP_LongConstant and OP_Get_Long_Constant_Global: three bytes, high first
        uint32_t readU24(const DecodedInstruction& instr)
        {
            return (static_cast<uint32_t>(instr.operands.indexed.byte1) << 16)
                 | (static_cast<uint32_t>(instr.operands.indexed.byte2) << 8)
                 |  static_cast<uint32_t>(instr.operands.indexed.byte3);
        }

        // Every index some jump lands on, plain or fused. A fusion window entered anywhere but its
        // head would skip what the fusion took out, so the sweeps stop at one. Built once a pass; the
        // fused branches' targets (fusedBranchTargets) are in it once fuseInstructions has recorded them
        class BranchTargets
        {
        public:
            explicit BranchTargets(const DecodedChunk& decoded)
                : decoded(decoded)
                , indices(decoded.fusedBranchTargets.begin(), decoded.fusedBranchTargets.end())
            {
                for (size_t i = 0; i < decoded.instructions.size(); ++i)
                {
                    size_t target = 0;
                    if (branchTargetOffsetOf(decoded.instructions[i], decoded.meta[i], target))
                        offsets.insert(target);
                }
            }

            bool contains(size_t index) const
            {
                return indices.find(index) != indices.end()
                    or offsets.find(decoded.meta[index].bytecodeOffset) != offsets.end();
            }

        private:
            const DecodedChunk& decoded;
            std::unordered_set<size_t> offsets;  // bytecode offsets of the jumps still in their plain form
            std::unordered_set<size_t> indices;  // instruction indices of the fused branches' targets
        };

        // Which whitelist stackEffect answers from. fuseIndexedAccess and fuseLeftOperandsInPlace each
        // have their own: the first lets through no call and no property read; the second
        // also lets through unary ops, upvalue and global reads, compares and, in its WithCalls form,
        // calls and property reads
        enum class CallPolicy
        {
            IndexExpression,        // fuseIndexedAccess's whitelist
            RightHandSide,          // fuseLeftOperandsInPlace's whitelist, without calls and property reads
            RightHandSideWithCalls  // fuseLeftOperandsInPlace's whitelist, with calls and property reads
        };

        struct StackEffect { uint8_t pops = 0, pushes = 0; bool known = false; };

        // What instruction i takes off the stack and puts on it, `known` false for anything a scan
        // must treat as a barrier
        StackEffect stackEffect(const DecodedChunk& decoded, size_t i, CallPolicy policy)
        {
            using namespace fusion;

            const DecodedInstruction& instr = decoded.instructions[i];
            const DecodedInstructionMeta& meta = decoded.meta[i];
            const OpDecodedHandler handler = instr.decodedHandler;
            const bool rightHandSide = policy != CallPolicy::IndexExpression;
            const bool callsSafe = policy == CallPolicy::RightHandSideWithCalls;

            if (handler == &elidedInstruction)
                return {0, 0, true};
            if (handler == &fusedGetIndexLocal<Src::Stack> or (rightHandSide and handler == &fusedGetIndexByLocal))
                return {1, 1, true};
            if (handler == &fusedGetIndexLocal<Src::Local>)
                return {0, 1, true};
            if (rightHandSide and handler == &fusedGetPropertyLocal)
                return {0, 1, callsSafe};

            if (isWindow(meta))
            {
                if (not rightHandSide)
                {
                    // Whatever effect the fusion recorded
                    if (meta.stackPops == kUnknownStackEffect or meta.stackPushes == kUnknownStackEffect)
                        return {};
                    return {meta.stackPops, meta.stackPushes, true};
                }

                // Reads that push their result: binary ops, unary ops, Len. A store, a step or a
                // branch writes or leaves; they push nothing
                if (meta.stackPops == kUnknownStackEffect or meta.stackPushes != 1)
                    return {};
                return {meta.stackPops, 1, true};
            }

            switch (static_cast<OpCode>(meta.originalOpcode))
            {
                case OpCode::OP_Get_Local:
                case OpCode::OP_Constant:
                case OpCode::OP_Short_Int:
                case OpCode::OP_True:
                case OpCode::OP_False:
                case OpCode::OP_None:
                    return {0, 1, true};
                case OpCode::OP_Get_Upvalue:
                case OpCode::OP_Get_Constant_Global:
                case OpCode::OP_Get_Long_Constant_Global:
                    return {0, 1, rightHandSide};
                case OpCode::OP_Not:
                case OpCode::OP_Negate:
                    return {1, 1, rightHandSide};
                case OpCode::OP_Add:
                case OpCode::OP_Subtract:
                case OpCode::OP_Multiply:
                case OpCode::OP_Divide:
                case OpCode::OP_Modulo:
                case OpCode::OP_Get_Index:
                    return {2, 1, true};
                case OpCode::OP_Get_Property:
                    return {1, 1, callsSafe};
                case OpCode::OP_Call:
                    // The callee and its arguments: they must fit a byte
                    return {static_cast<uint8_t>(instr.operands.byte + 1), 1, callsSafe and instr.operands.byte < 0xFF};
                case OpCode::OP_Invoke:
                    return {static_cast<uint8_t>(instr.operands.indexed.byte2 + 1), 1,
                            callsSafe and instr.operands.indexed.byte2 < 0xFF};
                case OpCode::OP_List_Push:
                    // The value appended, or given to the __push it calls
                    return {1, 0, callsSafe};
                default:
                    if (rightHandSide and classifyBinary(meta.originalOpcode) != BinOp::None)
                        return {2, 1, true};
                    return {};
            }
        }
    }

    namespace
    {
        // What fuseInstructions matches its windows in. `instructions` is the array being fused: a
        // store whose Pop went into a PopN lowers that PopN's count in place, which the matchers
        // read when they reach it (they never write)
        struct FusionInput
        {
            const std::vector<DecodedInstruction>& instructions;
            const std::vector<DecodedInstructionMeta>& metas;
            const OffsetIndex& jumpTargets;
            const BranchTargets& branchTargets;
            const Chunk& chunk;

            size_t count() const { return instructions.size(); }

            uint8_t opcode(size_t index) const { return metas[index].originalOpcode; }

            bool is(size_t index, OpCode op) const { return opcode(index) == static_cast<uint8_t>(op); }

            // Window [head, head + length) may fuse: a jump landing on any member but its head would
            // skip what the fusion took out
            bool windowSafe(size_t head, size_t length) const
            {
                for (size_t k = 1; k < length; ++k)
                    if (branchTargets.contains(head + k))
                        return false;

                return true;
            }
        };

        // A fused conditional branch's target, as a bytecode offset: resolved once the compacted
        // arrays are final (resolveFusedBranches). `relative`: a Const operand holds the union
        // pointer, so the target is kept as a 16-bit instruction offset in the operand bytes
        struct FusedBranchTarget { size_t offset; bool relative; };

        // What a window shape matched: the one instruction its window becomes
        struct FusedWindow
        {
            DecodedInstruction instruction{};
            size_t length = 0;                        // Instructions merged
            const std::string* name = nullptr;        // The profiler's name for it
            uint8_t pops = kUnknownStackEffect;       // Its stack effect, read by the later sweeps
            uint8_t pushes = kUnknownStackEffect;     // (kUnknownStackEffect: a scan barrier)
            size_t reducedPopN = 0;                   // StoreConsumer::popN of the store taken
            std::optional<FusedBranchTarget> branch;  // A fused conditional branch's target
        };

        // The fused instruction for (op, a, b, sink), the result stored in `destination` for a
        // StoreAndPop sink. False when the combination must not fuse (selection rules, a constant
        // index past the chunk's)
        bool buildBinary(fusion::BinOp op, const SrcDesc& a, const SrcDesc& b, fusion::Sink sink, uint8_t destination,
                         const Chunk& chunk, DecodedInstruction& out)
        {
            using namespace fusion;

            OpDecodedHandler handler = selectFusedBinary(op, a.kind, b.kind, sink);
            if (handler == nullptr)
                return false;

            out = DecodedInstruction{};
            out.decodedHandler = handler;
            BinaryOperands::setA(out, a.slotOrLiteral);
            BinaryOperands::setB(out, b.slotOrLiteral);
            BinaryOperands::setDestination(out, destination);

            const SrcDesc* constSrc = (a.kind == Src::Const) ? &a
                                    : (b.kind == Src::Const) ? &b : nullptr;
            if (constSrc != nullptr and not resolveConstSource(*constSrc, chunk, out.constantPtr))
                return false;
            return true;
        }

        // In-place compound assignment: when the store destination is also a Local source
        // (`x = x <op> operand`, or `x = operand <op> x` for a commutative op), a single
        // read-modify-write handler that updates the slot in place. A commutative op with an
        // ordered case (add on strings) takes a swapped handler that keeps the operand on the left
        // for that case only. `outB` reports the operand source used (for the profiler name).
        // False when no in-place form applies
        bool buildCompound(fusion::BinOp op, const SrcDesc& a, const SrcDesc& b, uint8_t destination,
                           const Chunk& chunk, DecodedInstruction& out, fusion::Src& outB)
        {
            using namespace fusion;

            const SrcDesc* other = nullptr; // the operand that is not the destination (byte2 / const)
            bool swapped = false; // other is the left operand in the source
            if (a.kind == Src::Local and a.slotOrLiteral == destination)
                other = &b;
            else if (isCommutative(op) and b.kind == Src::Local and b.slotOrLiteral == destination)
            {
                other = &a;
                swapped = true;
            }
            else
                return false;

            OpDecodedHandler handler = swapped ? selectFusedLocalCompoundSwapped(op, other->kind) : selectFusedLocalCompound(op, other->kind);
            if (handler == nullptr)
                return false;

            out = DecodedInstruction{};
            out.decodedHandler = handler;
            LocalCompoundOperands::setSlot(out, destination);
            LocalCompoundOperands::setOperand(out, other->slotOrLiteral);
            if (other->kind == Src::Const and not resolveConstSource(*other, chunk, out.constantPtr))
                return false;
            outB = other->kind;
            return true;
        }

        // A store consumer is either the fused OP_Set_Local_Pop (still read from .pgc files written
        // before decode-time fusion) or the plain OP_Set_Local + OP_Pop pair the compiler emits.
        // That Pop may have merged with those of the locals a body ends on: the store then takes one
        // off the PopN that stays (`popN`: its index, 0 for none). A jump landing on it comes with
        // all of it to pop, so it is left whole.
        struct StoreConsumer { bool found = false; uint8_t dst = 0; size_t len = 0; size_t popN = 0; };

        StoreConsumer storeConsumerAt(const FusionInput& in, size_t index)
        {
            using namespace fusion;

            if (index >= in.count())
                return {};
            if (isSetLocalPop(in.opcode(index)))
                return {true, in.instructions[index].operands.byte, 1};
            if (index + 1 < in.count()
                and in.is(index, OpCode::OP_Set_Local)
                and in.is(index + 1, OpCode::OP_Pop))
                return {true, in.instructions[index].operands.byte, 2};
            if (index + 1 < in.count()
                and in.is(index, OpCode::OP_Set_Local)
                and in.is(index + 1, OpCode::OP_PopN)
                and in.instructions[index + 1].operands.byte >= 2
                and not in.branchTargets.contains(index + 1))
                return {true, in.instructions[index].operands.byte, 1, index + 1};
            return {};
        }

        uint8_t stackSrcCount(fusion::Src a, fusion::Src b)
        {
            using namespace fusion;

            return static_cast<uint8_t>((a == Src::Stack ? 1 : 0) + (b == Src::Stack ? 1 : 0));
        }

        // The binary op ends the window's head (instructions i to i + headLength - 1) and a store
        // takes its result: `x = a <op> b`, in place when x is an operand
        bool matchStoreSink(const FusionInput& in, size_t i, fusion::BinOp op, const SrcDesc& a, const SrcDesc& b,
                            size_t headLength, FusedWindow& out)
        {
            using namespace fusion;

            const StoreConsumer store = storeConsumerAt(in, i + headLength);
            if (not store.found or not in.windowSafe(i, headLength + store.len))
                return false;

            Src compoundB;
            if (buildCompound(op, a, b, store.dst, in.chunk, out.instruction, compoundB))
            {
                out.name = compoundFusionName(op, compoundB);
                out.pops = (compoundB == Src::Stack) ? 1 : 0;
            }
            else if (buildBinary(op, a, b, Sink::StoreAndPop, store.dst, in.chunk, out.instruction))
            {
                out.name = fusionName(op, a.kind, b.kind, Sink::StoreAndPop);
                out.pops = stackSrcCount(a.kind, b.kind);
            }
            else
                return false;

            out.length = headLength + store.len;
            out.pushes = 0;
            out.reducedPopN = store.popN;
            return true;
        }

        // The binary op is a compare and a popping conditional jump follows it: the compare branches
        // itself. The true variant (the loop-rotation bottom test) branches backward, which
        // branchTargetOffsetOf already resolved
        bool matchBranchSink(const FusionInput& in, size_t i, fusion::BinOp op, const SrcDesc& a, const SrcDesc& b,
                             size_t headLength, FusedWindow& out)
        {
            using namespace fusion;

            const size_t after = i + headLength;
            if (after >= in.count())
                return false;

            const bool branchIfFalse = isPoppingCondBranch(in.opcode(after));
            const bool branchIfTrue = isPoppingTrueCondBranch(in.opcode(after));
            size_t targetOffset = 0;

            if (not (branchIfFalse or branchIfTrue)
                or not in.windowSafe(i, headLength + 1)
                or not branchTargetOffsetOf(in.instructions[after], in.metas[after], targetOffset))
                return false;

            // A Const operand forces a relative-offset branch target (constantPtr owns the union
            // pointer), so only fuse when the target is within int16 range. The pre-fusion distance
            // (old indices, measured from the window head i) is a safe upper bound on |distance|
            // for both forward and backward branches - fusion only shrinks the gap. Non-Const
            // branches use the pointer (no limit).
            const bool relative = (a.kind == Src::Const or b.kind == Src::Const);
            if (relative)
            {
                const uint32_t target = in.jumpTargets.at(targetOffset);
                const ptrdiff_t distance = (target == OffsetIndex::none)
                    ? PTRDIFF_MAX
                    : static_cast<ptrdiff_t>(target) - static_cast<ptrdiff_t>(i);
                if (distance < INT16_MIN or distance > INT16_MAX)
                    return false;
            }

            const Sink sink = branchIfTrue ? Sink::BranchIfTrue : Sink::BranchIfFalse;
            if (not buildBinary(op, a, b, sink, 0, in.chunk, out.instruction))
                return false;

            out.length = headLength + 1;
            out.name = fusionName(op, a.kind, b.kind, sink);
            out.branch = FusedBranchTarget{targetOffset, relative};
            return true;
        }

        // Nothing takes the binary op's result: it is pushed. A lone op (headLength 1) is its own
        // base handler already
        bool matchPushSink(const FusionInput& in, size_t i, fusion::BinOp op, const SrcDesc& a, const SrcDesc& b,
                           size_t headLength, FusedWindow& out)
        {
            using namespace fusion;

            if (headLength < 2 or not in.windowSafe(i, headLength)
                or not buildBinary(op, a, b, Sink::Push, 0, in.chunk, out.instruction))
                return false;

            out.length = headLength;
            out.name = fusionName(op, a.kind, b.kind, Sink::Push);
            out.pops = stackSrcCount(a.kind, b.kind);
            out.pushes = 1;
            return true;
        }

        // Shared by every binary shape: the op on sources a and b ends the window's head
        // (headLength instructions from i), then what takes its result: a store, else a popping
        // conditional branch, else a plain push
        bool matchBinaryWindow(const FusionInput& in, size_t i, fusion::BinOp op, const SrcDesc& a, const SrcDesc& b,
                               size_t headLength, FusedWindow& out)
        {
            return matchStoreSink(in, i, op, a, b, headLength, out)
                or matchBranchSink(in, i, op, a, b, headLength, out)
                or matchPushSink(in, i, op, a, b, headLength, out);
        }

        // A) producer producer binop [consumer]
        bool matchProducerProducerBinary(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            if (i + 2 >= in.count())
                return false;

            const Producer firstProducer = classifyProducer(in.opcode(i));
            const Producer secondProducer = classifyProducer(in.opcode(i + 1));
            const BinOp op = classifyBinary(in.opcode(i + 2));
            if (firstProducer == Producer::NotAProducer or secondProducer == Producer::NotAProducer or op == BinOp::None)
                return false;

            SrcDesc a, b;
            producerToSrc(in.instructions[i], firstProducer, a);
            producerToSrc(in.instructions[i + 1], secondProducer, b);
            return matchBinaryWindow(in, i, op, a, b, 3, out);
        }

        // B) producer binop [consumer]  (deeper operand stays on the stack)
        bool matchProducerBinary(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            if (i + 1 >= in.count())
                return false;

            const Producer producer = classifyProducer(in.opcode(i));
            const BinOp op = classifyBinary(in.opcode(i + 1));
            if (producer == Producer::NotAProducer or op == BinOp::None)
                return false;

            SrcDesc a; // Src::Stack
            SrcDesc b;
            producerToSrc(in.instructions[i], producer, b);
            return matchBinaryWindow(in, i, op, a, b, 2, out);
        }

        // C) Get_Local unary - `!flag` / `-x` over a local
        bool matchLocalUnary(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            if (i + 1 >= in.count() or not in.is(i, OpCode::OP_Get_Local))
                return false;

            const UnOp op = classifyUnary(in.opcode(i + 1));
            if (op == UnOp::None or not in.windowSafe(i, 2))
                return false;

            out.instruction = DecodedInstruction{};
            out.instruction.decodedHandler = selectFusedUnary(op);
            LocalOperands::setSlot(out.instruction, in.instructions[i].operands.byte);
            out.length = 2;
            out.pops = 0;
            out.pushes = 1;
            out.name = internFusionName(op == UnOp::Not ? "FUSED_Not(L)->Push" : "FUSED_Negate(L)->Push");
            return true;
        }

        // A source a prefused op holds in an operand byte: a constant's index, else a slot or literal
        SrcDesc embeddedSource(fusion::Src kind, uint8_t operand)
        {
            using namespace fusion;

            SrcDesc src;
            src.kind = kind;

            if (kind == Src::Const)
                src.constIndex = operand;
            else
                src.slotOrLiteral = operand;

            return src;
        }

        // D) OP_AddLL / OP_LessLL etc. + consumer: these are still read from .pgc files written
        //    before decode-time fusion; their trailing store or branch is fused again (headLength 1:
        //    alone the op is fused already, a consumer must follow)
        bool matchPrefusedBinary(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            BinOp op;
            Src aKind, bKind;
            if (i + 1 >= in.count() or not classifyPrefusedBinary(in.opcode(i), op, aKind, bKind))
                return false;

            const SrcDesc a = embeddedSource(aKind, in.instructions[i].operands.indexed.byte1);
            const SrcDesc b = embeddedSource(bKind, in.instructions[i].operands.indexed.byte2);
            return matchBinaryWindow(in, i, op, a, b, 1, out);
        }

        // E) binop + consumer (both operands from the stack)
        bool matchStackBinary(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            const BinOp op = classifyBinary(in.opcode(i));
            if (op == BinOp::None)
                return false;

            const SrcDesc a, b; // both Src::Stack
            return matchBinaryWindow(in, i, op, a, b, 1, out);
        }

        // F) Set_Local + Pop -> op_set_local_pop_decoded; the Set_Local alone when its Pop merged
        //    into a PopN
        bool matchSetLocalPop(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            if (not in.is(i, OpCode::OP_Set_Local))
                return false;

            const StoreConsumer store = storeConsumerAt(in, i);
            if (not store.found or not in.windowSafe(i, store.len))
                return false;

            out.instruction = DecodedInstruction{};
            out.instruction.decodedHandler = op_set_local_pop_decoded;
            out.instruction.operands.byte = in.instructions[i].operands.byte;
            out.length = store.len;
            out.pops = 1;
            out.pushes = 0;
            out.reducedPopN = store.popN;
            out.name = internFusionName("FUSED_SetLocalPop");
            return true;
        }

        // G) Short_Int slot + Post_Incr/Decr_Local -> the local stepped in place
        //    (IncrementOptimization's statement form: the slot index goes through the stack)
        bool matchLocalStep(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            if (i + 1 >= in.count() or not in.is(i, OpCode::OP_Short_Int) or not in.windowSafe(i, 2))
                return false;

            const bool increment = in.is(i + 1, OpCode::OP_Post_Incr_Local);
            const bool decrement = in.is(i + 1, OpCode::OP_Post_Decr_Local);
            if (not increment and not decrement)
                return false;

            out.instruction = DecodedInstruction{};
            out.instruction.decodedHandler = increment ? &fusedIncrDecrLocal<true> : &fusedIncrDecrLocal<false>;
            LocalOperands::setSlot(out.instruction, in.instructions[i].operands.byte);
            out.length = 2;
            out.pops = 0;
            out.pushes = 0;
            out.name = internFusionName(increment ? "FUSED_IncrLocal" : "FUSED_DecrLocal");
            return true;
        }

        // H) Pop or PopN + the step G fuses. A `continue` lands on the step, after popping for
        //    itself: windowSafe then keeps them apart. A Pop right after a Set_Index is the one
        //    fuseIndexedAccess absorbs (of a PopN, it takes one off the count). The release can run
        //    anything a Pop can: a barrier for that sweep, as the Pop is (its effect stays unknown).
        bool matchPopThenStep(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            if (i + 2 >= in.count())
                return false;

            const bool plainPop = in.is(i, OpCode::OP_Pop);
            const bool popN = in.is(i, OpCode::OP_PopN);
            if (not (popN or plainPop)
                or (plainPop and i > 0 and in.is(i - 1, OpCode::OP_Set_Index))
                or not in.is(i + 1, OpCode::OP_Short_Int)
                or not in.windowSafe(i, 3))
                return false;

            const bool increment = in.is(i + 2, OpCode::OP_Post_Incr_Local);
            const bool decrement = in.is(i + 2, OpCode::OP_Post_Decr_Local);
            if (not increment and not decrement)
                return false;

            out.instruction = DecodedInstruction{};
            out.instruction.decodedHandler = increment ? &fusedPopIncrDecrLocal<true> : &fusedPopIncrDecrLocal<false>;
            PopIncrDecrOperands::setSlot(out.instruction, in.instructions[i + 1].operands.byte);
            PopIncrDecrOperands::setPopCount(out.instruction, popN ? in.instructions[i].operands.byte : 1);
            out.length = 3;
            out.name = internFusionName(increment ? "FUSED_Pop+IncrLocal" : "FUSED_Pop+DecrLocal");
            return true;
        }

        // I) Get_Local + Get_Property -> a read of the field through the slot. Its effect stays
        //    unknown: __get may run, fuseIndexedAccess must stop here.
        bool matchLocalPropertyRead(const FusionInput& in, size_t i, FusedWindow& out)
        {
            using namespace fusion;

            if (i + 1 >= in.count()
                or not in.is(i, OpCode::OP_Get_Local)
                or not in.is(i + 1, OpCode::OP_Get_Property)
                or not in.windowSafe(i, 2))
                return false;

            out.instruction = DecodedInstruction{};
            out.instruction.decodedHandler = &fusedGetPropertyLocal;
            out.instruction.propertyCache = in.instructions[i + 1].propertyCache;
            GetPropertyLocalOperands::setTarget(out.instruction, in.instructions[i].operands.byte);
            out.length = 2;
            out.name = internFusionName("FUSED_GetProperty(L)");
            return true;
        }

        // The first window shape that matches at i, `out` then holding the instruction the window
        // becomes. The shapes are tried longest head first. One that does not match may leave
        // out.instruction written; the one that matches writes it whole. A shape writes pops, pushes,
        // reducedPopN and branch only when it matches (shapes H and I rely on the kUnknownStackEffect
        // defaults). They are called one after the other, not from a table of pointers, so the
        // compiler inlines them: decoding is part of
        // every script's run
        bool matchWindow(const FusionInput& in, size_t i, FusedWindow& out)
        {
            return matchProducerProducerBinary(in, i, out)  // A
                or matchProducerBinary(in, i, out)          // B
                or matchLocalUnary(in, i, out)              // C
                or matchPrefusedBinary(in, i, out)          // D
                or matchStackBinary(in, i, out)             // E
                or matchSetLocalPop(in, i, out)             // F
                or matchLocalStep(in, i, out)               // G
                or matchPopThenStep(in, i, out)             // H
                or matchLocalPropertyRead(in, i, out);      // I
        }

        // A fused branch at newIndex in the compacted array, and its target
        struct BranchFixup { size_t newIndex; FusedBranchTarget target; };

        // The offset -> index table remapped to the compacted array: the offsets of a window's
        // members map to its head, which also keeps findInstructionIndex / the nested-resume path
        // coherent
        void remapJumpTargets(OffsetIndex& jumpTargets, const std::vector<size_t>& oldToNew)
        {
            for (auto& index : jumpTargets.indexOf)
            {
                if (index != OffsetIndex::none)
                    index = static_cast<uint32_t>(oldToNew[index]);
            }
        }

        // Each fused branch pointed at its target, now that the array is final. The branch's opcode
        // and operands are fused away, so later passes cannot recover the target: its index is
        // recorded in fusedBranchTargets
        void resolveFusedBranches(DecodedChunk* decoded, const std::vector<BranchFixup>& fixups)
        {
            using namespace fusion;

            for (const auto& fixup : fixups)
            {
                decoded->fusedBranches.push_back({fixup.newIndex, fixup.target.relative});

                DecodedInstruction& branchInstruction = decoded->instructions[fixup.newIndex];
                const uint32_t target = decoded->jumpTargets.at(fixup.target.offset);
                if (target == OffsetIndex::none)
                {
                    LOG_ERROR("ChunkDecoder", "Unresolved fused branch target (offset "
                              << fixup.target.offset << ") - falling back to "
                              << (fixup.target.relative ? "fall-through" : "instruction 0"));
                    if (fixup.target.relative)
                    {
                        setRelativeTarget(branchInstruction, 1); // &instr + 1 (fall through)
                    }
                    else
                        branchInstruction.jumpTargetPtr = decoded->instructions.data();
                    continue;
                }

                if (fixup.target.relative)
                {
                    // Const operand: constantPtr owns the union pointer, so store the target as a
                    // signed 16-bit relative instruction offset in operand bytes 3/4 (range
                    // guaranteed at fusion time). The separate operand union leaves constantPtr
                    // untouched.
                    const ptrdiff_t rel = static_cast<ptrdiff_t>(target)
                                        - static_cast<ptrdiff_t>(fixup.newIndex);
                    setRelativeTarget(branchInstruction, static_cast<int16_t>(rel));
                }
                else
                {
                    branchInstruction.jumpTargetPtr = decoded->instructions.data() + target;
                }

                decoded->fusedBranchTargets.push_back(target);
            }
        }
    }

    // The first fusion sweep: at each index, the first window shape that matches (matchWindow)
    // becomes one instruction. Then the array is compacted, the offset -> index table remapped and
    // the fused branches pointed at their targets
    static void fuseInstructions(DecodedChunk* decoded, const Chunk& chunk)
    {
        const size_t instructionCount = decoded->instructions.size();
        if (instructionCount < 2)
            return;

        // Not const: a store whose Pop went into a PopN has that PopN's count lowered in place
        std::vector<DecodedInstruction>&           instructions = decoded->instructions;
        const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;

        const BranchTargets branchTargets(*decoded);
        const FusionInput in{instructions, metas, decoded->jumpTargets, branchTargets, chunk};

        std::vector<DecodedInstruction>     newInstructions;
        std::vector<DecodedInstructionMeta> newMetas;
        newInstructions.reserve(instructionCount);
        newMetas.reserve(instructionCount);
        std::vector<size_t> oldToNew(instructionCount, 0);
        std::vector<BranchFixup> branchFixups;

        size_t fusedWindows = 0;
        size_t i = 0;
        while (i < instructionCount)
        {
            FusedWindow window;

            if (not matchWindow(in, i, window))
            {
                oldToNew[i] = newInstructions.size();
                newInstructions.push_back(instructions[i]);
                newMetas.push_back(metas[i]);
                ++i;
                continue;
            }

            // A store whose Pop went into a PopN is a window of one, the Set_Local alone. That PopN
            // is not reached yet: it is read from `instructions` with its count lowered
            if (window.reducedPopN != 0)
                instructions[window.reducedPopN].operands.byte -= 1;

            const size_t newIndex = newInstructions.size();
            for (size_t k = 0; k < window.length; ++k)
                oldToNew[i + k] = newIndex;

            DecodedInstructionMeta meta = metas[i]; // head's offset/line/opcode
            meta.replacedCount = static_cast<uint8_t>(window.length);
            meta.rewritten     = true;
            meta.fusedName     = window.name;
            meta.stackPops     = window.pops;
            meta.stackPushes   = window.pushes;

            if (window.branch)
                branchFixups.push_back({newIndex, *window.branch});

            newInstructions.push_back(window.instruction);
            newMetas.push_back(meta);
            fusedWindows++;
            i += window.length;
        }

        if (fusedWindows == 0)
            return;

        remapJumpTargets(decoded->jumpTargets, oldToNew);

        decoded->instructions = std::move(newInstructions);
        decoded->meta         = std::move(newMetas);

        resolveFusedBranches(decoded, branchFixups);

        LOG_INFO("ChunkDecoder", "Fused " << fusedWindows << " windows ("
                 << instructionCount << " -> " << decoded->instructions.size() << " instructions)");
    }

    namespace
    {
        // Instruction `index` runs `handler`, named `name` by the profiler. Its operands, window and
        // stack effect are the caller's to set
        void rewriteHandler(DecodedChunk* decoded, size_t index, OpDecodedHandler handler, const std::string* name)
        {
            decoded->instructions[index].decodedHandler = handler;
            decoded->meta[index].rewritten = true;
            decoded->meta[index].fusedName = name;
        }

        // Instruction `index` does nothing: a fused handler after it does its work. compactElided
        // takes it out
        void elide(DecodedChunk* decoded, size_t index, const char* name)
        {
            rewriteHandler(decoded, index, &fusion::elidedInstruction, fusion::internFusionName(name));
        }

        // Walks from the value pushed at `producer` towards the op that takes it, following how many
        // values stand above it (`depth`). `visit(j, depth)` is asked first at each instruction and
        // ends the walk by returning true. The walk stops at a branch target (entering there would
        // skip what the producer did), past `limit` instructions, at anything of unknown effect under
        // `policy`, and at anything that would take the value or dig below it
        template <typename Visit>
        void scanAboveOperand(const DecodedChunk& decoded, const BranchTargets& branchTargets, size_t producer,
                              size_t limit, CallPolicy policy, Visit visit)
        {
            int depth = 0;

            for (size_t j = producer + 1; j < decoded.instructions.size() and (j - producer) <= limit; ++j)
            {
                if (branchTargets.contains(j))
                    return;

                if (visit(j, depth))
                    return;

                const StackEffect effect = stackEffect(decoded, j, policy);
                if (not effect.known)
                    return;
                if (depth < static_cast<int>(effect.pops))
                    return; // would take the value (or dig below it)
                depth += static_cast<int>(effect.pushes) - static_cast<int>(effect.pops);
            }
        }

        // `v[...]` read at j, v the local whose Get_Local is at `container`: the index op reads v from
        // its slot. An index that is a local right before the op is read from its slot too
        bool tryFuseGetIndex(DecodedChunk* decoded, size_t container, size_t j, int depth)
        {
            using namespace fusion;

            std::vector<DecodedInstruction>&           instructions = decoded->instructions;
            const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;

            // The container sits just below the index
            if (isWindow(metas[j]) or static_cast<OpCode>(metas[j].originalOpcode) != OpCode::OP_Get_Index
                or depth != 1 or not hasOwnHandler(instructions[j], &op_get_index_decoded))
                return false;

            const size_t index = container + 1;

            if (j == index + 1 and not isWindow(metas[index]) and hasOwnHandler(instructions[index], &op_get_local_decoded))
            {
                // The index is a local right there: neither goes through the stack
                rewriteHandler(decoded, j, &fusedGetIndexLocal<Src::Local>, internFusionName("FUSED_GetIndex(L,L)"));
                IndexOperands::setIndex(instructions[j], instructions[index].operands.byte);
                elide(decoded, index, kElidedProducerName);
            }
            else
                rewriteHandler(decoded, j, &fusedGetIndexLocal<Src::Stack>, internFusionName("FUSED_GetIndex(L,S)"));

            IndexOperands::setTarget(instructions[j], instructions[container].operands.byte);
            elide(decoded, container, kElidedProducerName);
            return true;
        }

        // `v[...] = x;` written at j, v the local whose Get_Local is at `container`: the Set_Index
        // reads v from its slot, and the Pop after it, which dropped v, goes. A Pop merged with those
        // of the locals that follow (a PopN, or one fused with a loop's step) comes off their count
        bool tryFuseSetIndex(DecodedChunk* decoded, const BranchTargets& branchTargets, size_t container, size_t j,
                             int depth)
        {
            using namespace fusion;

            std::vector<DecodedInstruction>&           instructions = decoded->instructions;
            const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;

            // The container sits below the index and the value; the generic Set_Index leaves it on
            // the stack for the Pop after it
            if (isWindow(metas[j]) or static_cast<OpCode>(metas[j].originalOpcode) != OpCode::OP_Set_Index
                or depth != 2 or not hasOwnHandler(instructions[j], &op_set_index_decoded)
                or j + 1 >= instructions.size() or branchTargets.contains(j + 1))
                return false;

            DecodedInstruction& pop = instructions[j + 1];
            const bool lonePop = not isWindow(metas[j + 1])
                and static_cast<OpCode>(metas[j + 1].originalOpcode) == OpCode::OP_Pop;
            const bool popN = hasOwnHandler(pop, &op_pop_n_decoded);
            const bool popThenStep = pop.decodedHandler == &fusedPopIncrDecrLocal<true>
                                  or pop.decodedHandler == &fusedPopIncrDecrLocal<false>;
            const uint8_t popCount = popN ? pop.operands.byte : popThenStep ? PopIncrDecrOperands::popCount(pop) : 0;

            if (not lonePop and popCount < 2)
                return false;

            rewriteHandler(decoded, j, &fusedSetIndexLocal, internFusionName("FUSED_SetIndex(L,S,S)"));
            IndexOperands::setTarget(instructions[j], instructions[container].operands.byte);

            if (lonePop)
                elide(decoded, j + 1, "ELIDED_Pop");
            else if (popN)
                pop.operands.byte -= 1;
            else
                PopIncrDecrOperands::setPopCount(pop, popCount - 1);

            elide(decoded, container, kElidedProducerName);
            return true;
        }

        // Indexed accesses whose container is a plain local:
        //
        //   Get_Local v; <pure index expr>; Get_Index        -> nop; expr; FUSED_GetIndex(L,S)
        //   Get_Local v; Get_Local i; Get_Index              -> nop; nop; FUSED_GetIndex(L,L)
        //   Get_Local v; <pure exprs>; Set_Index; Pop        -> nop; exprs; FUSED_SetIndex(L,S,S); nop
        //
        // The container handle is then read straight from the slot (BORROWED - the slot's reference
        // keeps it alive), eliminating a retain/release pair, the handle's push/pop round-trip and a
        // dispatch per access.
        //
        // Unlike fuseInstructions' contiguous windows, the producer and the index op are separated by
        // the index expression, so matching walks a conservative stack-depth simulation
        // (scanAboveOperand): only instructions with a known effect (whitelisted plain ops, or fused
        // ops that recorded pops/pushes at fusion time) may sit in between, and none of them may dig
        // below the handle's stack position. Anything else - calls, branches, stores, unknown effects,
        // or a branch target landing inside the window - bails.
        size_t fuseLocalTargetIndexing(DecodedChunk* decoded, const BranchTargets& branchTargets)
        {
            const std::vector<DecodedInstruction>&     instructions = decoded->instructions;
            const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;
            size_t rewrites = 0;

            for (size_t i = 0; i + 1 < instructions.size(); ++i)
            {
                // A plain, un-fused Get_Local producer
                if (isWindow(metas[i]) or not hasOwnHandler(instructions[i], &op_get_local_decoded))
                    continue;

                scanAboveOperand(*decoded, branchTargets, i, kIndexedAccessScanLimit, CallPolicy::IndexExpression,
                    [&](size_t j, int depth) {
                        if (not tryFuseGetIndex(decoded, i, j, depth) and not tryFuseSetIndex(decoded, branchTargets, i, j, depth))
                            return false;

                        ++rewrites;
                        return true;
                    });
            }

            return rewrites;
        }

        // What is left: an index that is a local, on a target that is not (the row of `t[a][i]`).
        //   Get_Local i; Get_Index -> nop; FUSED_GetIndex(S,L)
        // A branch landing on the Get_Local lands on the fused read, which does its work too; none
        // may land between the two
        size_t fuseLocalIndexReads(DecodedChunk* decoded, const BranchTargets& branchTargets)
        {
            using namespace fusion;

            std::vector<DecodedInstruction>&           instructions = decoded->instructions;
            const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;
            size_t rewrites = 0;

            for (size_t i = 0; i + 1 < instructions.size(); ++i)
            {
                if (isWindow(metas[i]) or not hasOwnHandler(instructions[i], &op_get_local_decoded))
                    continue;

                const size_t j = i + 1;

                if (isWindow(metas[j]) or not hasOwnHandler(instructions[j], &op_get_index_decoded) or branchTargets.contains(j))
                    continue;

                rewriteHandler(decoded, j, &fusedGetIndexByLocal, internFusionName("FUSED_GetIndex(S,L)"));
                IndexByLocalOperands::setIndex(instructions[j], instructions[i].operands.byte);
                elide(decoded, i, kElidedProducerName);
                ++rewrites;
            }

            return rewrites;
        }
    }

    // Second fusion sweep, over the already-fused stream: indexed accesses whose container
    // (fuseLocalTargetIndexing) or, on what is left, whose index (fuseLocalIndexReads) is a plain
    // local. Elided instructions are only marked here, keeping instruction indices and resolved
    // branch pointers stable for the sweep; compactElided takes them out once it is done.
    static void fuseIndexedAccess(DecodedChunk* decoded)
    {
        if (decoded->instructions.size() < 2)
            return;

        const BranchTargets branchTargets(*decoded);

        size_t rewrites = fuseLocalTargetIndexing(decoded, branchTargets);
        rewrites += fuseLocalIndexReads(decoded, branchTargets);

        if (rewrites > 0)
            LOG_INFO("ChunkDecoder", "Fused " << rewrites << " local indexed accesses");
    }

    namespace
    {
        // The locals a closure of this function takes: read from each OP_Closure's upvalue pairs in
        // the bytecode (op_closure_decoded reads them there too). One unreadable: all are taken
        std::vector<bool> capturedLocals(const DecodedChunk& decoded, const Chunk& chunk, VM* vm)
        {
            std::vector<bool> captured(kMaxLocals, false);

            for (size_t k = 0; k < decoded.instructions.size(); ++k)
            {
                if (isWindow(decoded.meta[k]) or static_cast<OpCode>(decoded.meta[k].originalOpcode) != OpCode::OP_Closure)
                    continue;

                const uint32_t constantIndex = decoded.instructions[k].operands.dword;
                const bool readable = constantIndex < chunk.constants.size() and IS_FUNC(chunk.constants[constantIndex]);
                ObjFunction* function = readable ? vm->asFunction(chunk.constants[constantIndex]) : nullptr;
                // Where the upvalue payload starts: after the opcode and its one or three index bytes
                const size_t offset = decoded.meta[k].bytecodeOffset + 1 + decoded.meta[k].operandBytes;

                if (function == nullptr or offset + upvalueBytesOf(*function) > chunk.code.size())
                {
                    std::fill(captured.begin(), captured.end(), true);
                    break;
                }

                for (int u = 0; u < function->upvalueCount; ++u)
                {
                    const size_t at = offset + kUpvalueEntryBytes * u;
                    if (chunk.code[at] != 0)
                        captured[chunk.code[at + 1]] = true;
                }
            }

            return captured;
        }

        // The operand a plain instruction at i pushes, when it is one the op can read where it is: a
        // local, a short int or one of the chunk's constants
        bool leftOperandAt(const DecodedChunk& decoded, const Chunk& chunk, size_t i, SrcDesc& out)
        {
            using fusion::Src;

            const DecodedInstruction& instr = decoded.instructions[i];
            const OpCode op = static_cast<OpCode>(decoded.meta[i].originalOpcode);

            if (isWindow(decoded.meta[i]))
                return false;

            if (hasOwnHandler(instr, &op_get_local_decoded))
            {
                out.kind = Src::Local;
                out.slotOrLiteral = instr.operands.byte;
            }
            else if (op == OpCode::OP_Short_Int)
            {
                out.kind = Src::ShortInt;
                out.slotOrLiteral = instr.operands.byte;
            }
            else if (op == OpCode::OP_Constant and instr.operands.byte < chunk.constants.size())
            {
                out.kind = Src::Const;
                out.constIndex = instr.operands.byte;
            }
            else
                return false;

            return true;
        }

        // The op at j that takes the operand in place of its left value
        struct Rewrite
        {
            OpDecodedHandler handler;
            const std::string* name;                           // The profiler's name for it
            uint8_t pushes;                                    // 1: its result, or the value a field
                                                               // write leaves for its Pop; 0: stored or branched on
            void (*setOperand)(DecodedInstruction&, uint8_t);  // Where the operand's slot or literal goes
                                                               // (a constant's is constantPtr)
        };

        // How the op at j reads operand `a` where it stands, if it can: a binary op pushing its
        // result, a fused (S,S) store (in place when it stores to `a`), a fused (S,S) compare and
        // branch, or `o.f = expr;`
        std::optional<Rewrite> rewriteAt(const DecodedChunk& decoded, size_t j, const SrcDesc& a)
        {
            using namespace fusion;

            const DecodedInstruction& instr = decoded.instructions[j];
            const DecodedInstructionMeta& meta = decoded.meta[j];
            const bool plain = not isWindow(meta);

            // The base op of a fused (S,S) instruction with this sink, BinOp::None if not one
            auto stackStackOp = [&](Sink sink) -> BinOp {
                const BinOp op = classifyBinary(meta.originalOpcode);
                if (op == BinOp::None or plain)
                    return BinOp::None;
                return instr.decodedHandler == selectFusedBinary(op, Src::Stack, Src::Stack, sink) ? op : BinOp::None;
            };

            if (const BinOp op = plain ? classifyBinary(meta.originalOpcode) : BinOp::None; op != BinOp::None)
            {
                const OpDecodedHandler handler = selectFusedBinary(op, a.kind, Src::Stack, Sink::Push);
                if (handler == nullptr)
                    return std::nullopt;
                return Rewrite{handler, fusionName(op, a.kind, Src::Stack, Sink::Push), 1, &BinaryOperands::setA};
            }

            if (const BinOp op = stackStackOp(Sink::StoreAndPop); op != BinOp::None)
            {
                // `x = x <op> expr`: the slot read and written in place
                if (a.kind == Src::Local and a.slotOrLiteral == BinaryOperands::destination(instr))
                {
                    const OpDecodedHandler handler = selectFusedLocalCompound(op, Src::Stack);
                    if (handler == nullptr)
                        return std::nullopt;
                    return Rewrite{handler, compoundFusionName(op, Src::Stack), 0, &LocalCompoundOperands::setSlot};
                }

                const OpDecodedHandler handler = selectFusedBinary(op, a.kind, Src::Stack, Sink::StoreAndPop);
                if (handler == nullptr)
                    return std::nullopt;
                return Rewrite{handler, fusionName(op, a.kind, Src::Stack, Sink::StoreAndPop), 0, &BinaryOperands::setA};
            }

            if (a.kind == Src::Const)
                return std::nullopt;

            // A compare and branch: its target pointer stays (no constant takes it)
            for (Sink sink : {Sink::BranchIfFalse, Sink::BranchIfTrue})
            {
                if (const BinOp op = stackStackOp(sink); op != BinOp::None)
                {
                    const OpDecodedHandler handler = selectFusedBinary(op, a.kind, Src::Stack, sink);
                    if (handler == nullptr)
                        return std::nullopt;
                    return Rewrite{handler, fusionName(op, a.kind, Src::Stack, sink), 0, &BinaryOperands::setA};
                }
            }

            // `o.f = expr;`: the Pop after stays, the value is still left for it
            if (a.kind == Src::Local and plain and static_cast<OpCode>(meta.originalOpcode) == OpCode::OP_Set_Property
                and j + 1 < decoded.instructions.size() and not isWindow(decoded.meta[j + 1])
                and static_cast<OpCode>(decoded.meta[j + 1].originalOpcode) == OpCode::OP_Pop)
                return Rewrite{&fusedSetPropertyLocal, internFusionName("FUSED_SetProperty(L,S)"), 1, &SetPropertyLocalOperands::setSlot};

            return std::nullopt;
        }
    }

    // Third sweep, after fuseIndexedAccess: a local, a constant or a short int pushed before the
    // right-hand side of the op that takes it, the deeper of its two operands.
    //
    //   Get_Local x; <expr>; Add                    -> nop; expr; FUSED_Add(L,S)->Push
    //   Get_Local x; <expr>; FUSED_Add(S,S)->Store x -> nop; expr; FUSED_Add(L=,S)->Local
    //   Constant k;  <expr>; Divide                 -> nop; expr; FUSED_Divide(C,S)->Push
    //   Get_Local o; <expr>; Set_Property f; Pop    -> nop; expr; FUSED_SetProperty(L,S); Pop
    //
    // The op reads the operand where it is, after the expression has run, which is the same value
    // when nothing in the expression writes it: a constant never changes; a local only by a store
    // (none passes the scan) or by a closure that took it, so a call (or what may run script code:
    // a property read) is let through only for a constant or a local no closure of this function
    // takes. Like fuseIndexedAccess, the scan (scanAboveOperand) follows the stack depth above the
    // operand and stops at anything of unknown effect, anything digging below it and a branch
    // target inside.
    static void fuseLeftOperandsInPlace(DecodedChunk* decoded, const Chunk& chunk, VM* vm)
    {
        using namespace fusion;

        const size_t instructionCount = decoded->instructions.size();
        if (instructionCount < 3)
            return;

        std::vector<DecodedInstruction>&     instructions = decoded->instructions;
        std::vector<DecodedInstructionMeta>& metas        = decoded->meta;

        const std::vector<bool> captured = capturedLocals(*decoded, chunk, vm);
        const BranchTargets branchTargets(*decoded);
        size_t rewrites = 0;

        for (size_t i = 0; i + 2 < instructionCount; ++i)
        {
            SrcDesc a;
            if (not leftOperandAt(*decoded, chunk, i, a))
                continue;

            const bool callsSafe = a.kind != Src::Local or not captured[a.slotOrLiteral];
            const Value* constantPtr = nullptr;
            if (a.kind == Src::Const)
                resolveConstSource(a, chunk, constantPtr); // cannot fail: leftOperandAt bounds-checked the constant index

            // What may stand between the operand and its op
            const CallPolicy policy = callsSafe ? CallPolicy::RightHandSideWithCalls : CallPolicy::RightHandSide;

            scanAboveOperand(*decoded, branchTargets, i, kLeftOperandScanLimit, policy, [&](size_t j, int depth) {
                // The op that takes the operand: the value under the one just made
                if (depth != 1)
                    return false;

                const std::optional<Rewrite> rewrite = rewriteAt(*decoded, j, a);
                if (not rewrite)
                    return false;

                instructions[j].decodedHandler = rewrite->handler;
                rewrite->setOperand(instructions[j], a.slotOrLiteral);
                if (constantPtr != nullptr)
                    instructions[j].constantPtr = constantPtr;

                // A single rewritten instruction counts as a window: later passes must skip it
                metas[j].replacedCount = std::max<uint8_t>(metas[j].replacedCount, 2);
                metas[j].rewritten = true;
                metas[j].fusedName = rewrite->name;
                metas[j].stackPops = 1;
                metas[j].stackPushes = rewrite->pushes;
                elide(decoded, i, kElidedProducerName);
                ++rewrites;
                return true;
            });
        }

        if (rewrites > 0)
            LOG_INFO("ChunkDecoder", "Fused " << rewrites << " deferred operands");
    }

    namespace
    {
        using HandlerPair = std::pair<OpDecodedHandler, OpDecodedHandler>;
        using PairRules = std::map<HandlerPair, OpDecodedHandler>;

        template <OpDecodedHandler First, OpDecodedHandler Next>
        void pairOf(PairRules& rules)
        {
            rules[{First, Next}] = &fusion::fusedThen<First, Next>;
        }

        // A loop's step, then its test at the bottom of the loop (LoopRotation): `i++` and `i < n`
        template <OpDecodedHandler Step, typename Op>
        void pairStepWithTests(PairRules& rules)
        {
            using fusion::Src;

            pairOf<Step, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::Local, false>>(rules);
            pairOf<Step, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::ShortInt, false>>(rules);
            pairOf<Step, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::Const, true>>(rules);
        }

        template <OpDecodedHandler Step>
        void pairStep(PairRules& rules)
        {
            pairStepWithTests<Step, fusion::FLess>(rules);
            pairStepWithTests<Step, fusion::FLessEqual>(rules);
            pairStepWithTests<Step, fusion::FGreater>(rules);
            pairStepWithTests<Step, fusion::FGreaterEqual>(rules);
            pairStepWithTests<Step, fusion::FNotEqual>(rules);
        }

        template <typename Op>
        void pairPropertyCmp(PairRules& rules)
        {
            using fusion::Src;

            rules[{&fusion::fusedGetPropertyLocal, &fusion::fusedCmpBranchIfFalse<Op, Src::Stack, Src::Stack, false>}]
                = &fusion::fusedGetPropertyLocalCmp<Op>;
        }

        // Three that follow each other: a loop's step, the Pop of the locals its body declared (they
        // are popped after the step, which is in the body), its test
        using HandlerTriple = std::array<OpDecodedHandler, 3>;
        using TripleRules = std::map<HandlerTriple, OpDecodedHandler>;

        template <OpDecodedHandler Step, OpDecodedHandler Pop, typename Op>
        void tripleStepPopWithTests(TripleRules& rules)
        {
            using fusion::Src;

            rules[{Step, Pop, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::Local, false>}]
                = &fusion::fusedThen3<Step, Pop, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::Local, false>>;
            rules[{Step, Pop, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::ShortInt, false>}]
                = &fusion::fusedThen3<Step, Pop, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::ShortInt, false>>;
            rules[{Step, Pop, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::Const, true>}]
                = &fusion::fusedThen3<Step, Pop, &fusion::fusedCmpBranchIfTrue<Op, Src::Local, Src::Const, true>>;
        }

        template <OpDecodedHandler Step, OpDecodedHandler Pop>
        void tripleStepPop(TripleRules& rules)
        {
            tripleStepPopWithTests<Step, Pop, fusion::FLess>(rules);
            tripleStepPopWithTests<Step, Pop, fusion::FLessEqual>(rules);
            tripleStepPopWithTests<Step, Pop, fusion::FGreater>(rules);
            tripleStepPopWithTests<Step, Pop, fusion::FGreaterEqual>(rules);
            tripleStepPopWithTests<Step, Pop, fusion::FNotEqual>(rules);
        }

        const TripleRules& tripleRules()
        {
            using namespace fusion;

            static const TripleRules rules = [] {
                TripleRules r;

                tripleStepPop<&fusedIncrDecrLocal<true>, &op_pop_n_decoded>(r);
                tripleStepPop<&fusedIncrDecrLocal<false>, &op_pop_n_decoded>(r);
                tripleStepPop<&fusedIncrDecrLocal<true>, &op_pop_decoded>(r);
                tripleStepPop<&fusedIncrDecrLocal<false>, &op_pop_decoded>(r);

                // A for-in's element of a list, read where it is
                r[{&op_get_local_decoded, &op_get_local_decoded, &op_table_at_decoded}] = &fusedTableAtLocals;

                return r;
            }();

            return rules;
        }

        const PairRules& pairRules()
        {
            using namespace fusion;

            static const PairRules rules = [] {
                PairRules r;

                pairStep<&fusedIncrDecrLocal<true>>(r);
                pairStep<&fusedIncrDecrLocal<false>>(r);
                pairStep<&fusedPopIncrDecrLocal<true>>(r);
                pairStep<&fusedPopIncrDecrLocal<false>>(r);

                // `t[a][b]`: the row is read where it stands
                r[{&fusedGetIndexLocal<Src::Local>, &fusedGetIndexByLocal}] = &fusedGetIndex2Locals;

                // `line[i] == " "`: the element is compared where it stands
                r[{&fusedGetIndexLocal<Src::Local>, &fusedCmpBranchIfFalse<FEqual, Src::Stack, Src::Const, true>}]
                    = &fusedGetIndexLocalsCmpConst<FEqual>;
                r[{&fusedGetIndexLocal<Src::Local>, &fusedCmpBranchIfFalse<FNotEqual, Src::Stack, Src::Const, true>}]
                    = &fusedGetIndexLocalsCmpConst<FNotEqual>;

                // `t[i].f`: the field of the element read where it stands
                r[{&fusedGetIndexLocal<Src::Local>, &op_get_property_decoded}] = &fusedGetIndexLocalsProperty;

                // `a.f > b.f`, `x < r.f`: the field on the right compared where it stands
                pairPropertyCmp<FLess>(r);
                pairPropertyCmp<FLessEqual>(r);
                pairPropertyCmp<FGreater>(r);
                pairPropertyCmp<FGreaterEqual>(r);
                pairPropertyCmp<FEqual>(r);
                pairPropertyCmp<FNotEqual>(r);

                // `return x`, `return 1`, `return a + b`, the none a function ends on
                pairOf<&op_get_local_decoded, &op_return_decoded>(r);
                pairOf<&op_short_int_decoded, &op_return_decoded>(r);
                pairOf<&op_constant_decoded, &op_return_decoded>(r);
                pairOf<&op_true_decoded, &op_return_decoded>(r);
                pairOf<&op_false_decoded, &op_return_decoded>(r);
                pairOf<&op_none_decoded, &op_return_decoded>(r);
                pairOf<&op_add_decoded, &op_return_decoded>(r);
                pairOf<&op_subtract_decoded, &op_return_decoded>(r);
                pairOf<&op_multiply_decoded, &op_return_decoded>(r);
                pairOf<&fusedGetPropertyLocal, &op_return_decoded>(r);

                // `o.f = x;`: the write and its Pop (a __set it runs resumes at the Pop)
                pairOf<&fusedSetPropertyLocal, &op_pop_decoded>(r);

                // `while (going)`, a for-in's test: the local tested where it stands
                r[{&op_get_local_decoded, &op_jump_if_false_popping_decoded}] = &fusedLocalJumpIfFalse;

                // The end of a loop's body: its locals popped, then back to its test
                pairOf<&op_pop_n_decoded, &op_loop_decoded>(r);
                pairOf<&op_pop_decoded, &op_loop_decoded>(r);

                return r;
            }();

            return rules;
        }
    }

    // Two instructions that follow each other run in one dispatch (fusion::fusedThen): the first
    // takes a handler that runs both, the second stays as it is. Not while profiling, which counts
    // each instruction
    static void pairInstructions(DecodedChunk* decoded, VM* vm)
    {
        using namespace fusion;

        const std::vector<DecodedInstruction>&     instructions = decoded->instructions;
        const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;
        const PairRules& rules = pairRules();
        const TripleRules& triples = tripleRules();

        // The second is looked at as it was decoded: one paired before it changed only its first
        for (size_t i = 0; i + 1 < instructions.size(); ++i)
        {
            if (i + 2 < instructions.size())
            {
                auto triple = triples.find({instructions[i].decodedHandler, instructions[i + 1].decodedHandler, instructions[i + 2].decodedHandler});

                if (triple != triples.end())
                {
                    rewriteHandler(decoded, i, triple->second,
                                   internFusionName("PAIR(" + decodedName(metas[i]) + "," + decodedName(metas[i + 1])
                                                    + "," + decodedName(metas[i + 2]) + ")"));
                    ++vm->pairedInstructions;
                    continue;
                }
            }

            auto it = rules.find({instructions[i].decodedHandler, instructions[i + 1].decodedHandler});

            if (it != rules.end())
            {
                rewriteHandler(decoded, i, it->second,
                               internFusionName("PAIR(" + decodedName(metas[i]) + "," + decodedName(metas[i + 1]) + ")"));
                ++vm->pairedInstructions;
            }
        }
    }

    // `len(x)`, x a local or `t[i]` of locals: the Get_Constant_Global of `len` measures x itself
    // while the global is the native (fusion::fusedLen). Needs the global slots resolved
    static void fuseLenCalls(DecodedChunk* decoded, VM* vm)
    {
        using namespace fusion;

        const std::vector<DecodedInstruction>&     instructions = decoded->instructions;
        const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;
        size_t rewrites = 0;

        // The argument and the call stay behind it: what jumps or falls to them runs them as they were
        for (size_t i = 0; i + kLenCallLength <= instructions.size(); ++i)
        {
            if (isMerged(metas[i]) or not hasOwnHandler(instructions[i], &op_get_constant_global_decoded))
                continue;

            if (not hasOwnHandler(instructions[i + 2], &op_call_decoded) or instructions[i + 2].operands.byte != 1)
                continue;

            const std::string name = vm->globalNameForSlot(instructions[i].operands.dword);

            if (name != "len" and name != "__len")
                continue;

            if (hasOwnHandler(instructions[i + 1], &op_get_local_decoded))
                rewriteHandler(decoded, i, &fusedLen<false>, internFusionName("FUSED_Len(L)"));
            else if (instructions[i + 1].decodedHandler == &fusedGetIndexLocal<Src::Local>)
                rewriteHandler(decoded, i, &fusedLen<true>, internFusionName("FUSED_Len(L[L])"));
            else
                continue;

            ++rewrites;
        }

        if (rewrites > 0)
            LOG_INFO("ChunkDecoder", "Fused " << rewrites << " len calls");
    }

    // `v.push(k)`, k a local: the Get_Local of k appends it itself while v holds a list and `__push`
    // is the native push (fusion::fusedListPushLocal)
    static void fuseLocalListPushes(DecodedChunk* decoded)
    {
        using namespace fusion;

        const std::vector<DecodedInstruction>&     instructions = decoded->instructions;
        const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;
        size_t rewrites = 0;

        // The push stays behind the read: what jumps or falls to it runs it as it was
        for (size_t i = 0; i + 1 < instructions.size(); ++i)
        {
            if (isMerged(metas[i]) or not hasOwnHandler(instructions[i], &op_get_local_decoded))
                continue;

            if (isMerged(metas[i + 1]) or not hasOwnHandler(instructions[i + 1], &op_list_push_decoded))
                continue;

            rewriteHandler(decoded, i, &fusedListPushLocal, internFusionName("FUSED_ListPush(L)"));
            ++rewrites;
        }

        if (rewrites > 0)
            LOG_INFO("ChunkDecoder", "Fused " << rewrites << " pushes of a local into a list");
    }

    // `xs[j]`, xs a global and j a local: the Get_Constant_Global reads the element itself while
    // the global holds a list (fusion::fusedGetIndexGlobal). Needs the global slots resolved
    static void fuseGlobalIndexReads(DecodedChunk* decoded)
    {
        using namespace fusion;

        const std::vector<DecodedInstruction>&     instructions = decoded->instructions;
        const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;
        size_t rewrites = 0;

        // The read stays behind the global: what jumps or falls to it runs it as it was
        for (size_t i = 0; i + 1 < instructions.size(); ++i)
        {
            if (isMerged(metas[i]) or not hasOwnHandler(instructions[i], &op_get_constant_global_decoded))
                continue;

            if (instructions[i + 1].decodedHandler != &fusedGetIndexByLocal)
                continue;

            rewriteHandler(decoded, i, &fusedGetIndexGlobal, internFusionName("FUSED_GetIndex(G,L)"));
            ++rewrites;
        }

        if (rewrites > 0)
            LOG_INFO("ChunkDecoder", "Fused " << rewrites << " reads of a global's element");
    }

    // A for-in's head (CParser::emitForIn) followed by its list step: the head's Get_Local of __iter
    // reads a list's element itself and goes straight to the body (fusion::fusedForInList). Needs
    // the jump targets resolved
    static void fuseForInHeads(DecodedChunk* decoded)
    {
        using namespace fusion;

        std::vector<DecodedInstruction>&           instructions = decoded->instructions;
        const std::vector<DecodedInstructionMeta>& metas        = decoded->meta;
        size_t rewrites = 0;

        const OpDecodedHandler counterTest = &fusedCmpBranchIfFalse<FLess, Src::Local, Src::Local, false>;

        // Only the head changes: the step and what jumps to it run as they were
        for (size_t k = 0; k + 1 < instructions.size(); ++k)
        {
            if (isMerged(metas[k]) or not hasOwnHandler(instructions[k], &op_get_local_decoded))
                continue;

            if (isMerged(metas[k + 1]) or not hasOwnHandler(instructions[k + 1], &op_jump_if_false_popping_decoded))
                continue;

            const DecodedInstruction* stepPtr = instructions[k + 1].jumpTargetPtr;

            if (stepPtr < instructions.data() or stepPtr >= instructions.data() + instructions.size())
                continue;

            const size_t step = static_cast<size_t>(stepPtr - instructions.data());

            if (step + kForInListStepLength >= instructions.size())
                continue;

            if (instructions[step].decodedHandler != counterTest
                or not hasOwnHandler(instructions[step + 1], &op_get_local_decoded)
                or not hasOwnHandler(instructions[step + 2], &op_get_local_decoded)
                or not hasOwnHandler(instructions[step + 3], &op_table_at_decoded)
                or instructions[step + 4].decodedHandler != &fusedIncrDecrLocal<true>)
                continue;

            // __i < __size, __table[__i], __i++: the same __i throughout
            const uint8_t counter = BinaryOperands::a(instructions[step]);

            if (instructions[step + 2].operands.byte != counter or LocalOperands::slot(instructions[step + 4]) != counter)
                continue;

            ForInListOperands::setCounter(instructions[k], counter);
            ForInListOperands::setSize(instructions[k], BinaryOperands::b(instructions[step]));
            ForInListOperands::setList(instructions[k], instructions[step + 1].operands.byte);
            rewriteHandler(decoded, k, &fusedForInList, internFusionName("FUSED_ForInList"));
            ++rewrites;
        }

        if (rewrites > 0)
            LOG_INFO("ChunkDecoder", "Fused " << rewrites << " for-in heads");
    }

    // Takes out what fuseIndexedAccess and fuseLeftOperandsInPlace elided, so it costs no dispatch:
    // moves the instructions down and everything that points at them
    static void compactElided(DecodedChunk* decoded)
    {
        using namespace fusion;

        std::vector<DecodedInstruction>&     instructions = decoded->instructions;
        std::vector<DecodedInstructionMeta>& metas        = decoded->meta;

        const size_t instructionCount = instructions.size();

        // Where each instruction ends up. An elided one maps to the instruction after it, which is
        // where a branch to it was going to fall through to anyway (the last one always stays: it
        // is the terminator, never elided)
        std::vector<uint32_t> oldToNew(instructionCount, 0);
        uint32_t kept = 0;

        for (size_t i = 0; i < instructionCount; ++i)
        {
            oldToNew[i] = kept;

            if (instructions[i].decodedHandler != &elidedInstruction)
                ++kept;
        }

        if (kept == instructionCount)
            return;

        // Branches first, while they still sit at their old index. Instructions only move down
        // inside the same array, so its pointers stay valid.
        for (auto& branch : decoded->fusedBranches)
        {
            DecodedInstruction& branchInstruction = instructions[branch.index];
            const uint32_t newIndex = oldToNew[branch.index];

            if (branch.relative)
            {
                const int16_t distance = relativeTarget(branchInstruction);
                const uint32_t target = oldToNew[static_cast<ptrdiff_t>(branch.index) + distance];

                // Only ever shorter than the distance it replaces: it fits
                const ptrdiff_t moved = static_cast<ptrdiff_t>(target) - static_cast<ptrdiff_t>(newIndex);
                setRelativeTarget(branchInstruction, static_cast<int16_t>(moved));
            }
            else
            {
                branchInstruction.jumpTargetPtr = instructions.data() + oldToNew[branchInstruction.jumpTargetPtr - instructions.data()];
            }

            branch.index = newIndex;
        }

        for (auto& target : decoded->fusedBranchTargets)
            target = oldToNew[target];

        for (auto& index : decoded->jumpTargets.indexOf)
        {
            if (index != OffsetIndex::none)
                index = oldToNew[index];
        }

        for (size_t i = 0; i < instructionCount; ++i)
        {
            if (instructions[i].decodedHandler == &elidedInstruction)
                continue;

            instructions[oldToNew[i]] = instructions[i];
            metas[oldToNew[i]]  = metas[i];
        }

        instructions.resize(kept);
        metas.resize(kept);

        LOG_INFO("ChunkDecoder", "Compacted " << (instructionCount - kept) << " elided instructions");
    }

    static void resolveConstantPointers(DecodedChunk* decoded, const Chunk& chunk)
    {
        // For OP_Constant instructions, pre-compute pointer to constant value
        // This eliminates chunk.constants[index] lookup during execution
        // Turning it from: Value constant = chunk.constants[*ip++]
        // Into: Value constant = *instr.constantPtr

        for (size_t i = 0; i < decoded->instructions.size(); ++i)
        {
            DecodedInstruction& instr = decoded->instructions[i];

            // Fused instructions resolved their constant pointers (if any)
            // during fusion; their head opcode no longer describes them.
            if (isMerged(decoded->meta[i]))
                continue;

            const uint8_t opcode = decoded->meta[i].originalOpcode;

            if (opcode == static_cast<uint8_t>(OpCode::OP_Constant))
            {
                uint8_t constantIndex = instr.operands.byte;
                if (constantIndex < chunk.constants.size())
                {
                    instr.constantPtr = &chunk.constants[constantIndex];
                }
            }
            else if (opcode == static_cast<uint8_t>(OpCode::OP_LongConstant))
            {
                const uint32_t constantIndex = readU24(instr);
                if (constantIndex < chunk.constants.size())
                {
                    instr.constantPtr = &chunk.constants[constantIndex];
                }
            }
        }
    }

    static void resolveGlobalSlots(DecodedChunk* decoded, const Chunk& chunk, VM* vm)
    {
        // The constant-global ops embed the name's constant index. Resolve it
        // once here to a dense VM global slot (stored in operands.dword) so the
        // handler is a single globalCells[] index instead of a string hash. For
        // set/define, also pre-resolve the value constant pointer (the value is
        // a constant; the chunk's constant storage is stable).
        if (vm == nullptr)
            return;

        for (size_t i = 0; i < decoded->instructions.size(); ++i)
        {
            // Constant-global ops are never part of a fusion window.
            if (isMerged(decoded->meta[i]))
                continue;

            DecodedInstruction& instr  = decoded->instructions[i];
            const uint8_t       opcode = decoded->meta[i].originalOpcode;

            if (opcode == static_cast<uint8_t>(OpCode::OP_Get_Constant_Global))
            {
                const uint8_t nameIdx = instr.operands.byte;
                if (nameIdx >= chunk.constants.size())
                    continue;
                const std::string name = vm->asString(chunk.constants[nameIdx], chunk);
                instr.operands.dword = vm->globalSlot(name); // overwrites nameIdx
            }
            else if (opcode == static_cast<uint8_t>(OpCode::OP_Get_Long_Constant_Global))
            {
                // Three index bytes, high first (OP_LongConstant's): read before the slot overwrites them
                const uint32_t nameIdx = readU24(instr);
                if (nameIdx >= chunk.constants.size())
                    continue;
                const std::string name = vm->asString(chunk.constants[nameIdx], chunk);
                instr.operands.dword = vm->globalSlot(name);
            }
            else if (opcode == static_cast<uint8_t>(OpCode::OP_Set_Constant_Global)
                  or opcode == static_cast<uint8_t>(OpCode::OP_Define_Constant_Global))
            {
                // byte1 = value const idx, byte2 = name const idx. Read both
                // before overwriting operands.dword (which aliases them).
                const uint8_t valueIdx = instr.operands.indexed.byte1;
                const uint8_t nameIdx  = instr.operands.indexed.byte2;
                if (valueIdx >= chunk.constants.size() or nameIdx >= chunk.constants.size())
                    continue;
                const std::string name = vm->asString(chunk.constants[nameIdx], chunk);
                const uint32_t slot = vm->globalSlot(name);
                instr.constantPtr    = &chunk.constants[valueIdx];
                instr.operands.dword = slot;
            }
        }
    }

    static void resolveJumpTargets(DecodedChunk* decoded)
    {
        // For control flow instructions (jumps and loops), resolve the
        // target instruction POINTER. Jump handlers return it straight to
        // the dispatch loop - no offset mapping or indexing at runtime.
        // The instructions vector is final at this point (decode() appends
        // nothing after the synthetic-halt step), so the pointers are stable.

        for (size_t i = 0; i < decoded->instructions.size(); ++i)
        {
            DecodedInstruction&           instr = decoded->instructions[i];
            const DecodedInstructionMeta& meta  = decoded->meta[i];

            // Fused instructions resolved their branch targets (if any)
            // during fusion.
            if (isMerged(meta))
                continue;

            size_t targetBytecodeOffset = 0;
            if (not branchTargetOffsetOf(instr, meta, targetBytecodeOffset))
                continue;  // Not a control flow instruction

            // Resolve to an instruction pointer in the decoded array.
            const uint32_t target = decoded->jumpTargets.at(targetBytecodeOffset);
            if (target != OffsetIndex::none)
            {
                instr.jumpTargetPtr = decoded->instructions.data() + target;
            }
            else
            {
                // Fall back to instruction 0: a registered
                // control-flow op must never carry a null target.
                LOG_ERROR("ChunkDecoder", "Unresolved jump target at bytecode offset "
                          << meta.bytecodeOffset << " (target " << targetBytecodeOffset << ")");
                instr.jumpTargetPtr = decoded->instructions.data();
            }
        }
    }

} // namespace pg
