#pragma once

// ===========================================================================
// What each base op is to the fusion passes, what a fusion is called, and the
// inlining macros every handler header uses. The base of the other fusion_*.h.
//
// Each base op is classified once by its stack effect: a producer (pushes a
// local, a constant, a short int or none), a pure binary or unary op, or a
// consumer (a store, a popping conditional branch). The passes in
// decoded_chunk.cpp match their windows by these classes. The names are what
// the profiler (-p) and --dump-decoded print for a fused instruction.
// ===========================================================================

#include "vm.h"
#include "decoded_chunk.h"
#include "decoded_operands.h"

#include <mutex>
#include <string>
#include <unordered_set>

namespace pg
{
namespace fusion
{
    // ------------------------------------------------------------------
    // Classification (the "stack effect spec" of each base op)
    // ------------------------------------------------------------------

    // NoneLiteral: OP_None, fused as a Const source that is none (kNoneConstIndex)
    enum class Producer : uint8_t { NotAProducer, Local, Const, ShortInt, NoneLiteral };

    // The constIndex of a Const source that is the none of an OP_None, not a chunk constant
    constexpr uint32_t kNoneConstIndex = UINT32_MAX;

    // What a fused Const source that is none points at: never written (sources are only read)
    inline const Value noneConstant = makeNoneValue();

    // BinOp + its classification/trait tables are GENERATED from the kernel
    // spec in /tools/vm_ops_def.pg (see the ops_functors.inc note in fusion_binary.h).
    #include "generated/ops_binop_tables.inc"

    enum class UnOp : uint8_t { None, Not, Negate };

    enum class Sink : uint8_t { Push, StoreAndPop, BranchIfFalse, BranchIfTrue };

    enum class Src : uint8_t { Stack, Local, Const, ShortInt };

    inline Producer classifyProducer(uint8_t opcode)
    {
        switch (static_cast<OpCode>(opcode))
        {
            case OpCode::OP_Get_Local: return Producer::Local;
            case OpCode::OP_Constant:  return Producer::Const;
            case OpCode::OP_Short_Int: return Producer::ShortInt;
            case OpCode::OP_None:      return Producer::NoneLiteral;
            default:                   return Producer::NotAProducer;
        }
    }

    inline UnOp classifyUnary(uint8_t opcode)
    {
        switch (static_cast<OpCode>(opcode))
        {
            case OpCode::OP_Not:    return UnOp::Not;
            case OpCode::OP_Negate: return UnOp::Negate;
            default:                return UnOp::None;
        }
    }

    inline bool isSetLocalPop(uint8_t opcode)
    {
        return static_cast<OpCode>(opcode) == OpCode::OP_Set_Local_Pop;
    }

    // Only the POPPING conditional jumps may absorb the condition: the
    // non-popping variants leave the condition on the stack for later use,
    // so eliding the push would change semantics.
    inline bool isPoppingCondBranch(uint8_t opcode)
    {
        return static_cast<OpCode>(opcode) == OpCode::OP_Jump_If_False_Popping
            or static_cast<OpCode>(opcode) == OpCode::OP_Long_Jump_If_False_Popping;
    }

    // The backward popping branch emitted by the loop-rotation pass. Same
    // condition-absorbing property as the false variants, but branches when the
    // comparison is TRUE (back to the loop body).
    inline bool isPoppingTrueCondBranch(uint8_t opcode)
    {
        return static_cast<OpCode>(opcode) == OpCode::OP_Jump_If_True_Popping
            or static_cast<OpCode>(opcode) == OpCode::OP_Long_Jump_If_True_Popping;
    }

    // OP_AddLL etc. are still read from .pgc files written before decode-time fusion:
    // self-contained binary ops with embedded sources. Shape D of fuseInstructions fuses
    // them again with a following consumer.
    inline bool classifyPrefusedBinary(uint8_t opcode, BinOp& op, Src& a, Src& b)
    {
        switch (static_cast<OpCode>(opcode))
        {
            case OpCode::OP_AddLL:       op = BinOp::Add;       a = Src::Local; b = Src::Local; return true;
            case OpCode::OP_SubtractLL:  op = BinOp::Subtract;  a = Src::Local; b = Src::Local; return true;
            case OpCode::OP_SubtractLC:  op = BinOp::Subtract;  a = Src::Local; b = Src::Const; return true;
            case OpCode::OP_SubtractCL:  op = BinOp::Subtract;  a = Src::Const; b = Src::Local; return true;
            case OpCode::OP_LessLL:      op = BinOp::Less;      a = Src::Local; b = Src::Local; return true;
            case OpCode::OP_LessEqualLL: op = BinOp::LessEqual; a = Src::Local; b = Src::Local; return true;
            default: return false;
        }
    }

    // ------------------------------------------------------------------
    // Inlining
    // ------------------------------------------------------------------

    // The compiler sometimes outlines these small apply() bodies (isra
    // clones), putting the call back on the hot path - force the issue.
    #if defined(__GNUC__) or defined(__clang__)
        #define PG_FUSION_INLINE inline __attribute__((always_inline))
        // A handler made of others: they are inlined into it, down to what is out of line on purpose
        #define PG_FUSION_FLATTEN __attribute__((flatten))
    #else
        #define PG_FUSION_INLINE inline
        #define PG_FUSION_FLATTEN
    #endif

    // ------------------------------------------------------------------
    // Names
    // ------------------------------------------------------------------

    // Display names for the profiler / debugging. The interner keeps the
    // strings alive for the program's lifetime with stable addresses
    // (unordered_set is node-based); built only at decode time.
    inline const std::string* internFusionName(std::string name)
    {
        static std::mutex mutex;
        static std::unordered_set<std::string> names;
        std::lock_guard<std::mutex> lock(mutex);
        return &*names.insert(std::move(name)).first;
    }

    inline char srcLetter(Src s)
    {
        switch (s)
        {
            case Src::Stack:    return 'S';
            case Src::Local:    return 'L';
            case Src::Const:    return 'C';
            case Src::ShortInt: return 'I';
        }
        return '?';
    }

    inline const std::string* fusionName(BinOp op, Src a, Src b, Sink sink)
    {
        static const char* sinkNames[] = { "Push", "Store", "Branch", "BranchT" };

        std::string name = "FUSED_";
        name += binOpName(op);
        name += '(';
        name += srcLetter(a);
        name += ',';
        name += srcLetter(b);
        name += ")->";
        name += sinkNames[static_cast<uint8_t>(sink)];
        return internFusionName(std::move(name));
    }

    // Name for the in-place compound assignment `local = local <op> b`: the
    // 'L=' marks the local that is both left operand and destination.
    inline const std::string* compoundFusionName(BinOp op, Src b)
    {
        std::string name = "FUSED_";
        name += binOpName(op);
        name += "(L=,";
        name += srcLetter(b);
        name += ")->Local";
        return internFusionName(std::move(name));
    }

} // namespace fusion
} // namespace pg
