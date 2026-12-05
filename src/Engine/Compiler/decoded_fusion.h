#pragma once

// ===========================================================================
// Decode-time instruction fusion (superinstructions without opcodes).
//
// Each base op is classified once by its stack effect (producer / pure
// binary / unary / consumer). The fusion pass in decoded_chunk.cpp walks the
// decoded instruction stream with these classifications and collapses
// windows like
//
//      Get_Local a; Get_Local b; Add                  -> fused<Add, L, L, Push>
//      Get_Local a; Constant  c; Add; Set_Local_Pop d -> fused<Add, L, C, Store>
//      Get_Local a; Get_Local b; Less; Jump_If_False_Popping
//                                                     -> fused<Less, L, L, BranchIfFalse>
//
// into ONE DecodedInstruction whose handler is a template instantiation
// below. No bytecode opcode exists for these - they live purely in the
// decoded form (Ertl & Gregg's "dynamic superinstructions").
//
// Encoding contract (DecodedInstruction is 24 bytes, see decoded_chunk.h):
//   operands.indexed.byte1 = source A (local slot / short-int literal)
//   operands.indexed.byte2 = source B (local slot / short-int literal)
//   operands.indexed.byte3 = destination slot (Store sink), or the low byte
//                            of the signed 16-bit relative branch target
//                            (branch sink with a Const source)
//   operands.indexed.byte4 = the high byte of that relative target
//   union pointer          = constantPtr (one Const source max)
//                            OR jumpTargetPtr (branch sink, no Const source)
//   => a fused instruction may use at most ONE Const source. A branch sink
//     with a Const source keeps its target as the relative distance in
//     byte3/byte4 (RelTarget below), since constantPtr owns the pointer.
//
// Neighbour-reading handlers: some fused handlers read the instruction(s)
// after their own through `&instr + 1` (and `+ 2`): the pair handlers
// (fusedThen, fusedThen3) run the next instruction's handler on it, and the
// indexed-access, field-read and for-in handlers read the operands of the
// instruction(s) they absorbed. That only works because nothing moves
// instructions once compactElided has run: pairInstructions is the last pass,
// and the instruction after a fused one in the array is the one it was
// decoded with.
//
// Refcount semantics (ground truth = the base handlers it replaces):
//   Local / Const / ShortInt sources are BORROWED (the retain the original
//   producer did and the release the original consumer did cancel out).
//   A Stack source consumes the value's stack reference, so it is released
//   after use. Results follow the base helpers (addValues etc.) unchanged.
// ===========================================================================

#include "vm.h"
#include "decoded_chunk.h"

#include <mutex>
#include <type_traits>
#include <unordered_set>

namespace pg
{
namespace fusion
{
    // ------------------------------------------------------------------
    // Classification (the "stack effect spec" of each base op)
    // ------------------------------------------------------------------

    // NoneValue: OP_None, fused as a Const source that is none (kNoneConstIndex)
    enum class Producer : uint8_t { None, Local, Const, ShortInt, NoneValue };

    // The constIndex of a Const source that is the none of an OP_None, not a chunk constant
    constexpr uint32_t kNoneConstIndex = UINT32_MAX;

    // What a fused Const source that is none points at: never written (sources are only read)
    inline Value noneConstant = makeNoneValue();

    // BinOp + its classification/trait tables are GENERATED from the kernel
    // spec in /tools/vm_ops_def.pg (see ops_functors.inc note below).
    #include "generated/ops_binop_tables.inc"

    enum class UnOp : uint8_t { None, Not, Negate };

    enum class Sink : uint8_t { Push, Store, BranchIfFalse, BranchIfTrue };

    enum class Src : uint8_t { Stack, Local, Const, ShortInt };

    inline Producer classifyProducer(uint8_t opcode)
    {
        switch (static_cast<OpCode>(opcode))
        {
            case OpCode::OP_Get_Local: return Producer::Local;
            case OpCode::OP_Constant:  return Producer::Const;
            case OpCode::OP_Short_Int: return Producer::ShortInt;
            case OpCode::OP_None:      return Producer::NoneValue;
            default:                   return Producer::None;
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

    inline bool isStoreConsumer(uint8_t opcode)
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
    inline bool classifyLegacyBinary(uint8_t opcode, BinOp& op, Src& a, Src& b)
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
    // Op functors - delegate to the existing value semantics (ground truth)
    //
    // The int/int and double/double cases are duplicated inline: the VM
    // helpers live in vm_binary_op.cpp, so without LTO every fused op would
    // pay a cross-TU call plus the full type-dispatch ladder even for the
    // dominant primitive cases. Anything else falls through to the helper,
    // which remains the single source of truth for mixed/complex types.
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

    // The functor structs are GENERATED from the declarative kernel spec in
    // /tools/vm_ops_def.pg - one entry there renders the fused fast paths,
    // the base stack handlers and the *Values helpers, so fast and slow
    // semantics cannot drift. Regenerate with the GenerateVmOps target.
    #include "generated/ops_functors.inc"

    // applyCond for the branch-sink handlers: comparison functors provide a
    // boxing-free bool; everything else evaluates apply() and truth-tests the
    // result, matching the original `isValueTrue(Op::apply(...))` semantics.
    template <typename Op, typename = void>
    struct HasApplyCond : std::false_type {};

    template <typename Op>
    struct HasApplyCond<Op, std::void_t<decltype(
        Op::applyCond(static_cast<VM*>(nullptr), Value{}, Value{}))>>
        : std::true_type {};

    template <typename Op>
    inline bool applyCondFast(VM* vm, const Value& a, const Value& b)
    {
        if constexpr (HasApplyCond<Op>::value)
            return Op::applyCond(vm, a, b);
        else
            return isValueTrue(Op::apply(vm, a, b));
    }

    // ------------------------------------------------------------------
    // Indexed-access fusion handlers (see ChunkDecoder::fuseIndexedAccess).
    // The container handle comes BORROWED from a local slot: the slot's own
    // reference keeps it alive for the handler's duration, so the original
    // retain (at Get_Local) and release (inside Get/Set_Index) pair - plus
    // the handle's push/pop round-trip - disappear entirely.
    // ------------------------------------------------------------------

    // Marks a producer (or trailing Pop) whose work a downstream
    // fused indexed-access handler does. A no-op so instruction indices/branch
    // targets stay stable during the sweep (the windows here are not
    // contiguous, unlike fuseInstructions' shapes); compactElided then takes
    // the instruction out, so it never actually runs.
    inline const DecodedInstruction* fusedElidedProducer(VM*, const DecodedInstruction& instr)
    {
        return &instr + 1;
    }

    // The fused reads' ways out, out of line: a retain or a release takes its operand's address, and
    // inline that gives every read, the fast ones too, a frame and a stack guard. The shapes a read
    // leaves to the generic handler: what is not on the stack yet is pushed, retained when borrowed
    [[gnu::noinline]] inline const DecodedInstruction* getIndexPushing(VM* vm, const DecodedInstruction& instr,
        Value target, Value index, bool retainIndex)
    {
        vm->push(vm->retainValue(target));
        vm->push(retainIndex ? vm->retainValue(index) : index);
        return op_get_index_decoded(vm, instr);
    }

    // t[k], an integer key a table has: read where it is, as the generic read does (no __get for a
    // key that is there); any other the generic way. Out of line for the same reason: inline, the
    // table's lookup made the list reads beside it slower
    [[gnu::noinline]] inline const DecodedInstruction* getIntKeyOrPushing(VM* vm, const DecodedInstruction& instr,
        Value target, Value index, bool retainIndex)
    {
        if (const Value* found = vm->asInstance(target)->findInt(AS_INT(index)))
        {
            vm->push(vm->retainValue(*found));
            return &instr + 1;
        }

        return getIndexPushing(vm, instr, target, index, retainIndex);
    }

    [[gnu::noinline]] inline const DecodedInstruction* getIndexOnTarget(VM* vm, const DecodedInstruction& instr, Value index)
    {
        vm->push(vm->retainValue(index));
        return op_get_index_decoded(vm, instr);
    }

    // What was read replaces the target on the stack, which it lets go of: read first, the target
    // may be its last owner
    [[gnu::noinline]] inline const DecodedInstruction* replaceTarget(VM* vm, const DecodedInstruction& instr, Value read)
    {
        vm->releaseAndDelete(vm->pop());
        vm->push(read);
        return &instr + 1;
    }

    // v[i] read: vector handle from slot byte1 (borrowed), index popped from
    // the stack. Int-index vector access is inline; every other shape
    // (string/table target, non-int index, negative/out-of-bounds) delegates
    // to the generic handler with an OWNED handle re-pushed underneath the
    // index - the delegate consumes both, so refcounts balance exactly.
    inline const DecodedInstruction* fusedGetIndexLocal(VM* vm, const DecodedInstruction& instr)
    {
        const Value target = vm->currentFrame->slots[instr.operands.indexed.byte1];
        Value index = vm->pop();

        if (IS_VECTOR(target) and IS_INT(index))
        {
            ObjVector* vec = vm->asVector(target);
            const int64_t idx = AS_INT(index);
            if (idx >= 0 and idx < static_cast<int64_t>(vec->fields.size()))
            {
                vm->push(vm->retainValue(vec->fields[idx]));
                return &instr + 1;
            }
        }

        // s[i] read on a heap string: the slot keeps it alive, so no retain and no copy.
        // Single chars are small strings, not refcounted. Reading past either end gives none.
        if (IS_LONG_STRING(target) and IS_INT(index))
        {
            const std::string& str = *vm->asStringPtr(target);
            int64_t idx = AS_INT(index);
            if (idx < 0)
                idx += static_cast<int64_t>(str.size());

            if (idx >= 0 and idx < static_cast<int64_t>(str.size()))
                vm->push(vm->singleCharCache[static_cast<unsigned char>(str[idx])]);
            else
                vm->push(makeNoneValue());

            return &instr + 1;
        }

        // t[k], an integer key of a table (an integer index holds no reference)
        if (IS_INSTANCE(target) and IS_INT(index))
            return getIntKeyOrPushing(vm, instr, target, index, false);

        return getIndexPushing(vm, instr, target, index, false);
    }

    // v[i] read with both in locals: handle from slot byte1, index from slot
    // byte2, both borrowed. Same shapes as fusedGetIndexLocal; the delegate
    // consumes what it is given, so it gets owned copies.
    inline const DecodedInstruction* fusedGetIndexLocals(VM* vm, const DecodedInstruction& instr)
    {
        const Value target = vm->currentFrame->slots[instr.operands.indexed.byte1];
        const Value index = vm->currentFrame->slots[instr.operands.indexed.byte2];

        if (IS_VECTOR(target) and IS_INT(index))
        {
            ObjVector* vec = vm->asVector(target);
            const int64_t idx = AS_INT(index);
            if (idx >= 0 and idx < static_cast<int64_t>(vec->fields.size()))
            {
                vm->push(vm->retainValue(vec->fields[idx]));
                return &instr + 1;
            }
        }

        if (IS_LONG_STRING(target) and IS_INT(index))
        {
            const std::string& str = *vm->asStringPtr(target);
            int64_t idx = AS_INT(index);
            if (idx < 0)
                idx += static_cast<int64_t>(str.size());

            if (idx >= 0 and idx < static_cast<int64_t>(str.size()))
                vm->push(vm->singleCharCache[static_cast<unsigned char>(str[idx])]);
            else
                vm->push(makeNoneValue());

            return &instr + 1;
        }

        // t[k], an integer key of a table
        if (IS_INSTANCE(target) and IS_INT(index))
            return getIntKeyOrPushing(vm, instr, target, index, true);

        return getIndexPushing(vm, instr, target, index, true);
    }

    // t[i] read on what the stack holds (a row just read: `t[a][i]`), the index from slot byte1
    // (borrowed): the Get_Local of the index is gone. The target is the stack's, released once what
    // it holds is out. A vector, a heap string and a small string are read here, everything else
    // delegates with the index pushed back (owned)
    inline const DecodedInstruction* fusedGetIndexByLocal(VM* vm, const DecodedInstruction& instr)
    {
        const Value index = vm->currentFrame->slots[instr.operands.indexed.byte1];

        if (IS_INT(index))
        {
            const Value target = vm->peek(0);
            int64_t idx = AS_INT(index);

            if (IS_VECTOR(target))
            {
                ObjVector* vec = vm->asVector(target);
                if (idx >= 0 and idx < static_cast<int64_t>(vec->fields.size()))
                {
                    // Retain the element before letting go of the vector, it may be its last owner
                    return replaceTarget(vm, instr, vm->retainValue(vec->fields[idx]));
                }
            }
            else if (IS_SMALL_STRING(target))
            {
                const int64_t length = AS_SMALL_STRING_LENGTH(target);
                if (idx < 0)
                    idx += length;

                vm->pop();

                if (idx >= 0 and idx < length)
                    vm->push(vm->singleCharCache[static_cast<unsigned char>((target >> (8 * idx)) & 0xFF)]);
                else
                    vm->push(makeNoneValue());

                return &instr + 1;
            }
            else if (IS_LONG_STRING(target))
            {
                const std::string& str = *vm->asStringPtr(target);
                if (idx < 0)
                    idx += static_cast<int64_t>(str.size());

                // Read the char before letting go of the string, it may be its last owner
                const Value ch = (idx >= 0 and idx < static_cast<int64_t>(str.size()))
                    ? vm->singleCharCache[static_cast<unsigned char>(str[idx])]
                    : makeNoneValue();

                return replaceTarget(vm, instr, ch);
            }
        }

        return getIndexOnTarget(vm, instr, index);
    }

    // v[i] = x: value and index popped from the stack, vector handle from
    // slot byte1 (borrowed). Replaces the Set_Index + trailing Pop pair (the
    // generic Set_Index leaves the target on the stack for that Pop). The
    // in-bounds assign and append-at-end fast paths mirror
    // op_set_index_decoded's vector branch minus the handle traffic.
    // Uncommon shapes delegate; the generic handler leaves the target on
    // the stack (its contract) - drop it here, standing in for the
    // elided Pop. Out of line: op_set_index_decoded inlined would give the
    // fast path its frame and stack guard
    [[gnu::noinline]] inline const DecodedInstruction* setIndexLocalGeneral(VM* vm, const DecodedInstruction& instr,
        Value target, Value index, Value value)
    {
        vm->push(vm->retainValue(target));
        vm->push(index);
        vm->push(value);
        const int framesBefore = vm->frameCount;
        const DecodedInstruction* next = op_set_index_decoded(vm, instr);
        if (next == nullptr)
            return nullptr;
        // A __set began: the target is its receiver, and its result is the elided Pop's
        if (vm->frameCount > framesBefore)
        {
            vm->currentFrame->callerResume = droppingResult(vm->currentFrame->callerResume);
            return next;
        }
        const Value handle = vm->pop();
        if (requiresRefCount(handle))
            vm->releaseAndDelete(handle);
        return next;
    }

    // t[k] = x, an integer key on a table no __set watches (neither its class's nor a field's): the
    // key's value replaced or the key added, as the generic write does, taking the stack's reference
    // to x, the old value let go of once the key holds the new one; any other the generic way. Out
    // of line: inline, it made the list writes beside it save twice the registers
    [[gnu::noinline]] inline const DecodedInstruction* setIntKeyOrGeneral(VM* vm, const DecodedInstruction& instr,
        Value target, Value index, Value value)
    {
        ObjInstance* inst = vm->asInstance(target);

        if ((inst->klass != nullptr and inst->klass->hasSetMeta())
            or (inst->fieldCount() != 0 and inst->hasField("__set")))
            return setIndexLocalGeneral(vm, instr, target, index, value);

        if (Value* found = inst->findInt(AS_INT(index)))
        {
            const Value old = *found;
            *found = value;
            vm->releaseAndDelete(old);
        }
        else
        {
            inst->addInt(AS_INT(index), value);
        }

        return &instr + 1;
    }

    inline const DecodedInstruction* fusedSetIndexLocal(VM* vm, const DecodedInstruction& instr)
    {
        const Value target = vm->currentFrame->slots[instr.operands.indexed.byte1];
        Value value = vm->pop();
        Value index = vm->pop();

        if (IS_VECTOR(target) and IS_INT(index))
        {
            ObjVector* vec = vm->asVector(target);
            int64_t idx = AS_INT(index);
            if (idx < 0)
                idx += static_cast<int64_t>(vec->fields.size());

            if (idx >= 0 and idx < static_cast<int64_t>(vec->fields.size()))
            {
                vm->releaseAndDelete(vec->fields[idx]);
                vec->fields[idx] = vm->retainValue(value);
                vm->releaseAndDelete(value);
                return &instr + 1;
            }
            if (idx == static_cast<int64_t>(vec->fields.size()))
            {
                // Append-at-end (push_back behaviour), as in the generic op.
                vec->fields.push_back(vm->retainValue(value));
                vm->releaseAndDelete(value);
                return &instr + 1;
            }
        }

        if (IS_INSTANCE(target) and IS_INT(index))
            return setIntKeyOrGeneral(vm, instr, target, index, value);

        return setIndexLocalGeneral(vm, instr, target, index, value);
    }

    // r.x with r in a local: the slot keeps the instance alive, so it is neither retained nor
    // released and never goes through the stack. Only a field this read has learned the slot of is
    // done here; any other shape, a proxy, __get, a method or what is no instance delegates to the
    // generic handler with an OWNED handle on the stack, which it consumes (and whose frame, for
    // __get, resumes after this instruction). That may run script code: this read is a barrier
    // for fuseIndexedAccess, as the Get_Property it replaces.
    inline const DecodedInstruction* fusedGetPropertyLocal(VM* vm, const DecodedInstruction& instr)
    {
        const Value target = vm->currentFrame->slots[instr.operands.indexed.byte1];

        if (IS_INSTANCE(target))
        {
            ObjInstance* instance = vm->asInstance(target);
            const PropertyCache* cache = instr.propertyCache;

            if (cache->shape != nullptr and instance->layout() == cache->shape and instance->proxyMeta == nullptr)
            {
                vm->push(vm->retainValue(instance->fieldValue(cache->slot)));
                return &instr + 1;
            }
        }

        vm->push(vm->retainValue(target));
        return op_get_property_decoded(vm, instr);
    }

    // ------------------------------------------------------------------
    // Source readers
    // ------------------------------------------------------------------

    template <Src S>
    inline Value readSrc(VM* vm, const DecodedInstruction& instr, uint8_t byteVal)
    {
        if constexpr (S == Src::Stack)
            return vm->pop();
        else if constexpr (S == Src::Local)
            return vm->currentFrame->slots[byteVal];
        else if constexpr (S == Src::Const)
            return *instr.constantPtr;
        else // Src::ShortInt - the literal lives in the operand byte
            return makeIntValue(byteVal);
    }

    // A Stack source consumes the value's stack reference.
    template <Src S>
    inline void releaseSrc(VM* vm, const Value& v)
    {
        if constexpr (S == Src::Stack)
        {
            if (requiresRefCount(v))
                vm->releaseAndDelete(v);
        }
        else
        {
            (void)vm; (void)v; // borrowed - nothing to do
        }
    }

    // ------------------------------------------------------------------
    // Fused handlers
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

    // NOTE on read order: B is read BEFORE A. When both operands come from
    // the stack, B is the value on top (pushed last) and must be popped
    // first; for all other source kinds the order is irrelevant (reads have
    // no side effects). Both Stack sources consume their stack reference,
    // so both are released after the op (borrowed sources are no-ops).

    // An operand read where it is, nothing consumed: the stack's is peeked, not popped. For a fast
    // path that may still hand the instruction to its slow form, which reads the operands again
    template <Src S>
    PG_FUSION_INLINE Value peekSrc(VM* vm, const DecodedInstruction& instr, uint8_t byteVal, size_t depth = 0)
    {
        if constexpr (S == Src::Stack)
            return vm->peek(depth);
        else
            return readSrc<S>(vm, instr, byteVal);
    }

    // Op has the VM-free kernels (generated tryApply, the arithmetic ops)
    template <typename Op, typename = void>
    struct HasTryApply : std::false_type {};

    template <typename Op>
    struct HasTryApply<Op, std::void_t<decltype(
        Op::tryApply(Value{}, Value{}, std::declval<Value&>()))>>
        : std::true_type {};

    // The arithmetic handlers below are a fast path over their body: numbers done inline, anything
    // else handed, nothing consumed yet, to the body out of line (*Slow) by a tail call. The body
    // inline gave every handler, numbers too, a frame for the call into the VM its helper makes

    template <typename Op, Src A, Src B>
    PG_FUSION_INLINE const DecodedInstruction* binaryPushBody(VM* vm, const DecodedInstruction& instr)
    {
        if constexpr (B == Src::Stack)
        {
            // The right operand is the stack top, the left one inline (a push taken out before the
            // right-hand side, ChunkDecoder::fuseDeferredOperands): the top replaced in place, as
            // changeTop releases it
            static_assert(A != Src::Stack, "Stack/Stack push is the base op");

            Value a = readSrc<A>(vm, instr, instr.operands.indexed.byte1);
            Value r = Op::apply(vm, a, vm->peek());
            vm->changeTop(r);
            return &instr + 1;
        }

        Value b = readSrc<B>(vm, instr, instr.operands.indexed.byte2);

        if constexpr (A == Src::Stack)
        {
            // The deeper operand is the current stack top (B is inline -
            // Stack/Stack push is the base op and never fuses). Replace it
            // in place: changeTop releases the old top, consuming a's stack
            // reference - no pop/push round-trip.
            Value a = vm->peek();
            Value r = Op::apply(vm, a, b);
            releaseSrc<B>(vm, b);
            vm->changeTop(r);
        }
        else
        {
            Value a = readSrc<A>(vm, instr, instr.operands.indexed.byte1);
            Value r = Op::apply(vm, a, b);
            releaseSrc<B>(vm, b);
            vm->push(r);
        }
        return &instr + 1;
    }

    template <typename Op, Src A, Src B>
    [[gnu::noinline]] const DecodedInstruction* binaryPushSlow(VM* vm, const DecodedInstruction& instr)
    {
        return binaryPushBody<Op, A, B>(vm, instr);
    }

    template <typename Op, Src A, Src B>
    const DecodedInstruction* fusedBinaryPush(VM* vm, const DecodedInstruction& instr)
    {
        if constexpr (HasTryApply<Op>::value)
        {
            // At most one operand is on the stack (Stack/Stack is the base op): its place takes the
            // result, as a number it has nothing to release
            const Value a = peekSrc<A>(vm, instr, instr.operands.indexed.byte1);
            const Value b = peekSrc<B>(vm, instr, instr.operands.indexed.byte2);
            Value r;

            if (not Op::tryApply(a, b, r))
                return binaryPushSlow<Op, A, B>(vm, instr);

            if constexpr (A == Src::Stack or B == Src::Stack)
                vm->stack.changeTop(r);
            else
                vm->push(r);

            return &instr + 1;
        }
        else
            return binaryPushBody<Op, A, B>(vm, instr);
    }

    // Mirrors push + op + Set_Local_Pop: the result's reference moves into
    // the slot, the slot's old value is released.
    template <typename Op, Src A, Src B>
    PG_FUSION_INLINE const DecodedInstruction* binaryStoreBody(VM* vm, const DecodedInstruction& instr)
    {
        Value b = readSrc<B>(vm, instr, instr.operands.indexed.byte2);
        Value a = readSrc<A>(vm, instr, instr.operands.indexed.byte1);
        Value r = Op::apply(vm, a, b);
        releaseSrc<A>(vm, a);
        releaseSrc<B>(vm, b);

        const uint8_t dst = instr.operands.indexed.byte3;
        Value oldValue = vm->currentFrame->slots[dst];
        vm->currentFrame->slots[dst] = r;
        if (requiresRefCount(oldValue))
            vm->releaseAndDelete(oldValue);

        return &instr + 1;
    }

    template <typename Op, Src A, Src B>
    [[gnu::noinline]] const DecodedInstruction* binaryStoreSlow(VM* vm, const DecodedInstruction& instr)
    {
        return binaryStoreBody<Op, A, B>(vm, instr);
    }

    template <typename Op, Src A, Src B>
    const DecodedInstruction* fusedBinaryStore(VM* vm, const DecodedInstruction& instr)
    {
        if constexpr (HasTryApply<Op>::value)
        {
            // B is the stack top when both are on the stack (pushed last), A the one under it
            constexpr size_t depthOfA = (A == Src::Stack and B == Src::Stack) ? 1 : 0;

            const Value b = peekSrc<B>(vm, instr, instr.operands.indexed.byte2);
            const Value a = peekSrc<A>(vm, instr, instr.operands.indexed.byte1, depthOfA);
            Value& dst = vm->currentFrame->slots[instr.operands.indexed.byte3];
            Value r;

            // Numbers, and a slot that holds nothing to release: nothing out of line
            if (requiresRefCount(dst) or not Op::tryApply(a, b, r))
                return binaryStoreSlow<Op, A, B>(vm, instr);

            // The stack's operands are numbers: popped, nothing to release
            if constexpr (A == Src::Stack)
                vm->stack.pop();
            if constexpr (B == Src::Stack)
                vm->stack.pop();

            dst = r;
            return &instr + 1;
        }
        else
            return binaryStoreBody<Op, A, B>(vm, instr);
    }

    // In-place compound assignment: slot = slot <op> operand.
    // The destination local is ALSO the left operand, so it is read and written
    // in place - no re-read of the slot as a separate store destination, no
    // extra stack traffic. Generalizes fusedIncrDecrLocal to any binary op and
    // any operand source. Refcount accounting matches fusedBinaryStore for the
    // dst==srcA case: the local's old value is released once, a Stack operand is
    // consumed once, borrowed Local/Const/ShortInt operands are no-ops.
    template <typename Op, Src B>
    PG_FUSION_INLINE const DecodedInstruction* localCompoundBody(VM* vm, const DecodedInstruction& instr)
    {
        const uint8_t slot = instr.operands.indexed.byte1; // local == dst == src A
        Value& val = vm->currentFrame->slots[slot];
        Value b = readSrc<B>(vm, instr, instr.operands.indexed.byte2);
        Value r = Op::apply(vm, val, b); // read val BEFORE releasing it
        releaseSrc<B>(vm, b);
        if (requiresRefCount(val))
            vm->releaseAndDelete(val);
        val = r;
        return &instr + 1;
    }

    template <typename Op, Src B>
    [[gnu::noinline]] const DecodedInstruction* localCompoundSlow(VM* vm, const DecodedInstruction& instr)
    {
        return localCompoundBody<Op, B>(vm, instr);
    }

    template <typename Op, Src B>
    const DecodedInstruction* fusedLocalCompound(VM* vm, const DecodedInstruction& instr)
    {
        if constexpr (HasTryApply<Op>::value)
        {
            Value& val = vm->currentFrame->slots[instr.operands.indexed.byte1];
            const Value b = peekSrc<B>(vm, instr, instr.operands.indexed.byte2);
            Value r;

            // A number in the slot (tryApply took it): nothing to release
            if (not Op::tryApply(val, b, r))
                return localCompoundSlow<Op, B>(vm, instr);

            if constexpr (B == Src::Stack)
                vm->stack.pop();

            val = r;
            return &instr + 1;
        }
        else
            return localCompoundBody<Op, B>(vm, instr);
    }

    // slot = operand <op> slot, for a commutative op that has operand types it
    // does not commute on (Op::isOrdered: add on strings). Those keep the operand
    // on the left; every other type runs swapped, as slot <op> operand.
    template <typename Op, Src A>
    PG_FUSION_INLINE const DecodedInstruction* localCompoundSwappedBody(VM* vm, const DecodedInstruction& instr)
    {
        const uint8_t slot = instr.operands.indexed.byte1; // local == dst == src B
        Value& val = vm->currentFrame->slots[slot];
        Value a = readSrc<A>(vm, instr, instr.operands.indexed.byte2);
        Value r = Op::isOrdered(a, val) ? Op::apply(vm, a, val) : Op::apply(vm, val, a); // read val BEFORE releasing it
        releaseSrc<A>(vm, a);
        if (requiresRefCount(val))
            vm->releaseAndDelete(val);
        val = r;
        return &instr + 1;
    }

    template <typename Op, Src A>
    [[gnu::noinline]] const DecodedInstruction* localCompoundSwappedSlow(VM* vm, const DecodedInstruction& instr)
    {
        return localCompoundSwappedBody<Op, A>(vm, instr);
    }

    template <typename Op, Src A>
    const DecodedInstruction* fusedLocalCompoundSwapped(VM* vm, const DecodedInstruction& instr)
    {
        if constexpr (HasTryApply<Op>::value)
        {
            // Numbers are not of the operand types the op keeps the order of (Op::isOrdered): they
            // run swapped, as slot <op> operand
            Value& val = vm->currentFrame->slots[instr.operands.indexed.byte1];
            const Value a = peekSrc<A>(vm, instr, instr.operands.indexed.byte2);
            Value r;

            if (not Op::tryApply(val, a, r))
                return localCompoundSwappedSlow<Op, A>(vm, instr);

            if constexpr (A == Src::Stack)
                vm->stack.pop();

            val = r;
            return &instr + 1;
        }
        else
            return localCompoundSwappedBody<Op, A>(vm, instr);
    }

    // Comparison + popping conditional jump: the condition value never
    // touches the stack (it's a primitive bool - nothing to release).
    //
    // cmpBranchTo returns where the branch goes: its target when the condition is
    // `Taken`, the next instruction otherwise. RelTarget selects how the
    // target is encoded:
    //   false - the pre-resolved jumpTargetPtr in the union pointer (used
    //           when neither operand is a Const).
    //   true  - one operand is a Const, so the union pointer holds
    //           constantPtr; the target is a signed 16-bit RELATIVE
    //           instruction offset in operand bytes 3/4, written when the
    //           fused branches are fixed up. This lets `local == const`
    //           (etc.) fuse its branch as well.
    template <bool Taken, bool RelTarget>
    PG_FUSION_INLINE const DecodedInstruction* cmpBranchTo(const DecodedInstruction& instr, bool cond)
    {
        if (cond == Taken)
        {
            if constexpr (RelTarget)
            {
                const int16_t rel = static_cast<int16_t>(
                    static_cast<uint16_t>(instr.operands.indexed.byte3)
                    | (static_cast<uint16_t>(instr.operands.indexed.byte4) << 8));
                return &instr + rel;
            }
            else
                return instr.jumpTargetPtr;
        }

        return &instr + 1;
    }

    template <typename Op, typename = void>
    struct HasTryApplyCond : std::false_type {};

    template <typename Op>
    struct HasTryApplyCond<Op, std::void_t<decltype(
        Op::tryApplyCond(Value{}, Value{}, std::declval<bool&>()))>>
        : std::true_type {};

    // What tryApplyCond leaves (a long string, a double), out of line and reached by a tail call:
    // inline, its calls into the VM give every compare a frame, ints too
    template <typename Op, bool Taken, bool RelTarget>
    [[gnu::noinline]] const DecodedInstruction* cmpBranchSlow(VM* vm, const DecodedInstruction& instr, Value a, Value b)
    {
        return cmpBranchTo<Taken, RelTarget>(instr, Op::applyCondSlow(vm, a, b));
    }

    // A compare-and-branch that branches when the condition is `Taken`. Borrowed sources have
    // nothing to release, so what the VM-free kernels decide never leaves the handler
    template <typename Op, Src A, Src B, bool Taken, bool RelTarget>
    PG_FUSION_INLINE const DecodedInstruction* fusedCmpBranch(VM* vm, const DecodedInstruction& instr)
    {
        Value b = readSrc<B>(vm, instr, instr.operands.indexed.byte2);
        Value a = readSrc<A>(vm, instr, instr.operands.indexed.byte1);

        if constexpr (A != Src::Stack and B != Src::Stack and HasTryApplyCond<Op>::value)
        {
            bool cond;
            if (not Op::tryApplyCond(a, b, cond))
                return cmpBranchSlow<Op, Taken, RelTarget>(vm, instr, a, b);

            return cmpBranchTo<Taken, RelTarget>(instr, cond);
        }
        else
        {
            const bool cond = applyCondFast<Op>(vm, a, b);
            releaseSrc<A>(vm, a);
            releaseSrc<B>(vm, b);
            return cmpBranchTo<Taken, RelTarget>(instr, cond);
        }
    }

    template <typename Op, Src A, Src B, bool RelTarget = false>
    const DecodedInstruction* fusedCmpBranchIfFalse(VM* vm, const DecodedInstruction& instr)
    {
        return fusedCmpBranch<Op, A, B, false, RelTarget>(vm, instr);
    }

    // Comparison + backward popping conditional jump (loop-rotation bottom
    // test): identical to fusedCmpBranchIfFalse but branches when the result is
    // TRUE, back to the loop body. The target (pointer or relative offset) is
    // resolved to a BACKWARD destination by branchTargetOffsetOf / the fixup.
    template <typename Op, Src A, Src B, bool RelTarget = false>
    const DecodedInstruction* fusedCmpBranchIfTrue(VM* vm, const DecodedInstruction& instr)
    {
        return fusedCmpBranch<Op, A, B, true, RelTarget>(vm, instr);
    }

    // Everything but an int, out of line: its calls take addresses, which inline give the int path
    // a frame and a stack guard
    template <bool Increment>
    [[gnu::noinline]] const DecodedInstruction* incrDecrNotInt(VM* vm, const DecodedInstruction& instr, Value& val)
    {
        if (not IS_DOUBLE(val))
        {
            vm->runtimeError(Increment ? "Operand after an unary (++) must be a number."
                                       : "Operand after an unary (--) must be a number.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }

        Value newValue = Increment ? vm->addValues(val, INT_VAL(1))
                                   : vm->subtractValues(val, INT_VAL(1));
        vm->releaseAndDelete(val);
        val = newValue;

        return &instr + 1;
    }

    // Statement-form local increment/decrement: fuses the
    // [Short_Int slot][Post_Incr_Local] pair that IncrementOptimization
    // emits for `i += 1` - the slot index goes straight into the operand
    // byte instead of a push/pop round-trip. Mirrors op_post_incr_local's
    // semantics (in-place update, nothing pushed).
    template <bool Increment>
    const DecodedInstruction* fusedIncrDecrLocal(VM* vm, const DecodedInstruction& instr)
    {
        const uint8_t slot = instr.operands.indexed.byte1;
        Value& val = vm->currentFrame->slots[slot];

        // Int fast path first - the type guard is folded into it so the
        // dominant case never leaves this function.
        if (IS_INT(val))
        {
            val = INT_VAL(checkedInt(AS_INT(val) + (Increment ? 1 : -1)));
            return &instr + 1;
        }

        return incrDecrNotInt<Increment>(vm, instr, val);
    }

    // The Pop or PopN that ends a loop's body with its locals (byte2 of them),
    // then the loop's increment: one dispatch for both.
    template <bool Increment>
    const DecodedInstruction* fusedPopIncrDecrLocal(VM* vm, const DecodedInstruction& instr)
    {
        for (uint8_t left = instr.operands.indexed.byte2; left > 0; --left)
        {
            const Value popped = vm->pop();
            if (requiresRefCount(popped))
                vm->releaseAndDelete(popped);
        }

        return fusedIncrDecrLocal<Increment>(vm, instr);
    }

    // Two instructions in one dispatch (ChunkDecoder::pairInstructions): the first, then the second
    // straight on when the first falls through to it. The second stays where it is, run by itself
    // by what jumps to it and by what resumes at it (a call the first made)
    template <OpDecodedHandler First, OpDecodedHandler Next>
    PG_FUSION_FLATTEN const DecodedInstruction* fusedThen(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction* next = First(vm, instr);

        if (next != &instr + 1)
            return next;

        return Next(vm, *next);
    }

    // The same for three: a loop's step, the Pop of the locals its body declared, its test
    template <OpDecodedHandler First, OpDecodedHandler Second, OpDecodedHandler Third>
    PG_FUSION_FLATTEN const DecodedInstruction* fusedThen3(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction* next = First(vm, instr);

        if (next != &instr + 1)
            return next;

        next = Second(vm, *next);

        if (next != &instr + 2)
            return next;

        return Third(vm, *next);
    }

    // t[i] with both in locals, only looked at: a vector's element borrowed, a string's char. False
    // for what the generic read has to do, and a vector read past its end (the generic read says)
    PG_FUSION_INLINE bool peekIndexLocals(VM* vm, const DecodedInstruction& instr, Value& read)
    {
        const Value target = vm->currentFrame->slots[instr.operands.indexed.byte1];
        const Value index = vm->currentFrame->slots[instr.operands.indexed.byte2];

        if (not IS_INT(index))
            return false;

        int64_t idx = AS_INT(index);

        if (IS_VECTOR(target))
        {
            const ObjVector* vec = vm->asVector(target);

            if (idx < 0 or idx >= static_cast<int64_t>(vec->fields.size()))
                return false;

            read = vec->fields[idx];
            return true;
        }

        if (IS_SMALL_STRING(target))
        {
            const int64_t length = AS_SMALL_STRING_LENGTH(target);
            if (idx < 0)
                idx += length;

            read = idx >= 0 and idx < length ? vm->singleCharCache[static_cast<unsigned char>((target >> (8 * idx)) & 0xFF)]
                                             : makeNoneValue();
            return true;
        }

        if (IS_LONG_STRING(target))
        {
            const std::string& str = *vm->asStringPtr(target);
            if (idx < 0)
                idx += static_cast<int64_t>(str.size());

            read = idx >= 0 and idx < static_cast<int64_t>(str.size()) ? vm->singleCharCache[static_cast<unsigned char>(str[idx])]
                                                                       : makeNoneValue();
            return true;
        }

        return false;
    }

    // `t[a][b]` with all three in locals: GetIndex(L,L) here, GetIndex(S,L) after it. The row is only
    // looked at, never pushed nor retained; anything but a vector of vectors read inside runs the two
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedGetIndex2Locals(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& second = *(&instr + 1);
        const Value target = vm->currentFrame->slots[instr.operands.indexed.byte1];
        const Value index = vm->currentFrame->slots[instr.operands.indexed.byte2];
        const Value index2 = vm->currentFrame->slots[second.operands.indexed.byte1];

        if (IS_VECTOR(target) and IS_INT(index) and IS_INT(index2))
        {
            const ObjVector* vec = vm->asVector(target);
            const int64_t idx = AS_INT(index);

            if (idx >= 0 and idx < static_cast<int64_t>(vec->fields.size()) and IS_VECTOR(vec->fields[idx]))
            {
                const ObjVector* row = vm->asVector(vec->fields[idx]);
                const int64_t idx2 = AS_INT(index2);

                if (idx2 >= 0 and idx2 < static_cast<int64_t>(row->fields.size()))
                {
                    vm->push(vm->retainValue(row->fields[idx2]));
                    return &second + 1;
                }
            }
        }

        return fusedThen<&fusedGetIndexLocals, &fusedGetIndexByLocal>(vm, instr);
    }

    // `len(x)`: Get_Constant_Global of `len` here, x read by the instruction after it (a local, or
    // `t[i]` of locals, `Row`), the Call of one argument after that. While the global holds the native
    // `len`, a vector or a string is measured where it stands and the two after are passed over; the
    // instructions are all still there, what is not run as they were
    template <bool Row>
    PG_FUSION_FLATTEN const DecodedInstruction* fusedLen(VM* vm, const DecodedInstruction& instr)
    {
        const Value callee = vm->globalCells[instr.operands.dword];

        if (IS_NAT_FUNC(callee) and vm->asNativeFunc(callee)->measures)
        {
            const DecodedInstruction& arg = *(&instr + 1);
            Value x;

            if constexpr (Row)
            {
                if (not peekIndexLocals(vm, arg, x))
                    return op_get_constant_global_decoded(vm, instr);
            }
            else
                x = vm->currentFrame->slots[arg.operands.byte];

            int64_t length = -1;

            if (IS_VECTOR(x))
                length = static_cast<int64_t>(vm->asVector(x)->fields.size());
            else if (IS_SMALL_STRING(x))
                length = AS_SMALL_STRING_LENGTH(x);
            else if (IS_LONG_STRING(x))
                length = static_cast<int64_t>(vm->asStringPtr(x)->size());

            if (length >= 0)
            {
                vm->push(makeIntValue(length));
                return &instr + 3;
            }
        }

        return op_get_constant_global_decoded(vm, instr);
    }

    // `xs[j]`, xs a global and j a local: Get_Constant_Global here, GetIndex(S,L) after it. A list's
    // element is read where the global holds it, the list neither pushed nor retained; anything else
    // (a table, a string, a position out of the list, a global not defined) runs the two
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedGetIndexGlobal(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& read = *(&instr + 1);
        const Value target = vm->globalCells[instr.operands.dword];
        const Value index = vm->currentFrame->slots[read.operands.indexed.byte1];

        if (IS_VECTOR(target) and IS_INT(index))
        {
            const ObjVector* vec = vm->asVector(target);
            const int64_t at = AS_INT(index);

            if (at >= 0 and static_cast<uint64_t>(at) < vec->fields.size())
            {
                vm->push(vm->retainValue(vec->fields[at]));
                return &read + 1;
            }
        }

        return op_get_constant_global_decoded(vm, instr);
    }

    // `if (line[i] == " ")`: the GetIndex(L,L) here and the compare with a constant after it, the
    // element compared where it stands, never pushed nor retained. What the read leaves runs the two
    template <typename Op>
    PG_FUSION_FLATTEN const DecodedInstruction* fusedGetIndexLocalsCmpConst(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& cmp = *(&instr + 1);
        Value read;

        if (not peekIndexLocals(vm, instr, read))
            return fusedThen<&fusedGetIndexLocals, &fusedCmpBranchIfFalse<Op, Src::Stack, Src::Const, true>>(vm, instr);

        if (Op::applyCond(vm, read, *cmp.constantPtr))
            return &cmp + 1;

        const int16_t rel = static_cast<int16_t>(
            static_cast<uint16_t>(cmp.operands.indexed.byte3)
            | (static_cast<uint16_t>(cmp.operands.indexed.byte4) << 8));
        return &cmp + rel;
    }

    // `while (going)`, a for-in's test: Get_Local and the popping jump after it, the local tested
    // where it stands, never pushed nor popped. What jumps to the jump runs it by itself
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedLocalJumpIfFalse(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& jump = *(&instr + 1);

        return isValueTrue(vm->currentFrame->slots[instr.operands.byte]) ? &jump + 1 : jump.jumpTargetPtr;
    }

    // A for-in's element of a list: Get_Local (the list), Get_Local (the position), Table_At, the
    // element read where it is, the list neither pushed nor retained (its count touched every pass
    // made each wait on the last). Anything else (a table's key, a position out of the list) runs
    // the three
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedTableAtLocals(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& position = *(&instr + 1);
        const Value target = vm->currentFrame->slots[instr.operands.byte];
        const Value index = vm->currentFrame->slots[position.operands.byte];

        if (IS_VECTOR(target) and IS_INT(index))
        {
            const ObjVector* vec = vm->asVector(target);
            const int64_t at = AS_INT(index);

            if (at >= 0 and static_cast<uint64_t>(at) < vec->fields.size())
            {
                vm->push(vm->retainValue(vec->fields[at]));
                return &instr + 3;
            }
        }

        return fusedThen3<&op_get_local_decoded, &op_get_local_decoded, &op_table_at_decoded>(vm, instr);
    }

    // The head of a for-in (CParser::emitForIn): Get_Local of __iter (byte1) here, the popping jump
    // after it to the list's step: `__i < __size`, the element read (Get_Local x2, Table_At), `__i++`,
    // then the body. An iterator goes on to __next as the jump would; a list's element in range is
    // pushed and __i (byte2) moved on here, straight to the body. Anything else (a table's key, a
    // list that shrank, the end) goes to the step, which runs as it was. byte3 is __size, byte4 the list
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedForInList(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& jump = *(&instr + 1);
        Value* slots = vm->currentFrame->slots;

        if (isValueTrue(slots[instr.operands.indexed.byte1]))
            return &jump + 1;

        const DecodedInstruction* step = jump.jumpTargetPtr;
        Value& counter = slots[instr.operands.indexed.byte2];
        const Value size = slots[instr.operands.indexed.byte3];
        const Value target = slots[instr.operands.indexed.byte4];

        if (IS_INT(counter) and IS_INT(size) and IS_VECTOR(target))
        {
            const ObjVector* vec = vm->asVector(target);
            const int64_t at = AS_INT(counter);

            if (at >= 0 and at < AS_INT(size) and static_cast<uint64_t>(at) < vec->fields.size())
            {
                vm->push(vm->retainValue(vec->fields[at]));
                counter = INT_VAL(at + 1);
                return step + 5;
            }
        }

        return step;
    }

    // A field this read has learned the slot of, looked at where it stands: false for every other
    // shape (a proxy, __get, a method, what is no instance), which the generic read does
    PG_FUSION_INLINE bool peekProperty(VM* vm, const PropertyCache* cache, Value target, Value& read)
    {
        if (not IS_INSTANCE(target))
            return false;

        ObjInstance* instance = vm->asInstance(target);

        if (cache->shape == nullptr or instance->layout() != cache->shape or instance->proxyMeta != nullptr)
            return false;

        read = instance->fieldValue(cache->slot);
        return true;
    }

    // `t[i].f`: the GetIndex(L,L) here and the Get_Property after it, the element only looked at,
    // never pushed nor retained. What either read leaves runs the two
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedGetIndexLocalsProperty(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& get = *(&instr + 1);
        Value element, field;

        if (peekIndexLocals(vm, instr, element) and peekProperty(vm, get.propertyCache, element, field))
        {
            vm->push(vm->retainValue(field));
            return &get + 1;
        }

        return fusedThen<&fusedGetIndexLocals, &op_get_property_decoded>(vm, instr);
    }

    // `a > r.f` with r in a local: FUSED_GetProperty(L) here and the compare of the stack's value with
    // it after, the field compared where it stands, never pushed nor retained. What the read leaves
    // runs the two
    template <typename Op>
    PG_FUSION_FLATTEN const DecodedInstruction* fusedGetPropertyLocalCmp(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& cmp = *(&instr + 1);
        Value field;

        if (not peekProperty(vm, instr.propertyCache, vm->currentFrame->slots[instr.operands.indexed.byte1], field))
            return fusedThen<&fusedGetPropertyLocal, &fusedCmpBranchIfFalse<Op, Src::Stack, Src::Stack, false>>(vm, instr);

        const Value a = vm->pop();
        const bool cond = applyCondFast<Op>(vm, a, field);
        releaseSrc<Src::Stack>(vm, a);
        return cmpBranchTo<false, false>(cmp, cond);
    }

    // Unary over a local (Const/ShortInt inputs are constant-folded by the
    // bytecode passes; Stack input is the base op).
    template <UnOp U>
    const DecodedInstruction* fusedUnaryLocalPush(VM* vm, const DecodedInstruction& instr)
    {
        Value a = vm->currentFrame->slots[instr.operands.indexed.byte1];

        if constexpr (U == UnOp::Not)
        {
            if (not IS_BOOL(a) and not IS_NONE(a))
            {
                vm->runtimeError("Operand after an unary (!) must be a boolean or none.");
                vm->vm_return(InterpretResult::RUNTIME_ERROR);
                return nullptr;
            }
            vm->push(BOOL_VAL(not isValueTrue(a)));
        }
        else // UnOp::Negate
        {
            if (not isValueNumber(a))
            {
                vm->runtimeError("Operand after an unary (-) must be a number.");
                vm->vm_return(InterpretResult::RUNTIME_ERROR);
                return nullptr;
            }
            vm->push(vm->negateValue(a));
        }

        return &instr + 1;
    }

    // ------------------------------------------------------------------
    // Handler selection: (BinOp, SrcA, SrcB, Sink) -> template instantiation.
    // Returns nullptr for combinations that must not fuse (two Const
    // sources; Const source with a branch sink; Stack/Stack push = base op).
    // ------------------------------------------------------------------

    template <typename Op, Src A, Src B>
    inline OpDecodedHandler pickSink(Sink sink, bool comparison)
    {
        constexpr int constCount = (A == Src::Const ? 1 : 0) + (B == Src::Const ? 1 : 0);
        if constexpr (constCount > 1)
        {
            (void)sink; (void)comparison;
            return nullptr; // only one union pointer slot
        }
        else
        {
            switch (sink)
            {
                case Sink::Push:
                    if constexpr (A == Src::Stack and B == Src::Stack)
                        return nullptr; // that's just the base op
                    else
                        return &fusedBinaryPush<Op, A, B>;

                case Sink::Store:
                    return &fusedBinaryStore<Op, A, B>;

                case Sink::BranchIfFalse:
                    if (not comparison)
                        return nullptr;
                    // A single Const operand takes the union pointer for its
                    // constantPtr, so the branch target moves to a relative
                    // offset in the operand bytes (RelTarget=true). With no
                    // Const, the fast pre-resolved jumpTargetPtr is used.
                    if constexpr (constCount > 0)
                        return &fusedCmpBranchIfFalse<Op, A, B, true>;
                    else
                        return &fusedCmpBranchIfFalse<Op, A, B, false>;

                case Sink::BranchIfTrue:
                    if (not comparison)
                        return nullptr;
                    // Same Const/pointer split as BranchIfFalse; the target is
                    // backward but the encoding is identical.
                    if constexpr (constCount > 0)
                        return &fusedCmpBranchIfTrue<Op, A, B, true>;
                    else
                        return &fusedCmpBranchIfTrue<Op, A, B, false>;
            }
            return nullptr;
        }
    }

    template <typename Op, Src A>
    inline OpDecodedHandler pickB(Src b, Sink sink, bool comparison)
    {
        switch (b)
        {
            // A Stack right operand under a left one that is not: a local or a constant pushed before
            // the right-hand side was worked out, its push taken out (ChunkDecoder::fuseDeferredOperands)
            case Src::Stack:    return pickSink<Op, A, Src::Stack>(sink, comparison);
            case Src::Local:    return pickSink<Op, A, Src::Local>(sink, comparison);
            case Src::Const:    return pickSink<Op, A, Src::Const>(sink, comparison);
            case Src::ShortInt: return pickSink<Op, A, Src::ShortInt>(sink, comparison);
        }
        return nullptr;
    }

    template <typename Op>
    inline OpDecodedHandler pickA(Src a, Src b, Sink sink, bool comparison)
    {
        switch (a)
        {
            case Src::Stack:    return pickB<Op, Src::Stack>(b, sink, comparison);
            case Src::Local:    return pickB<Op, Src::Local>(b, sink, comparison);
            case Src::Const:    return pickB<Op, Src::Const>(b, sink, comparison);
            case Src::ShortInt: return pickB<Op, Src::ShortInt>(b, sink, comparison);
        }
        return nullptr;
    }

    // In-place compound assignment: only the right operand B varies (the left
    // operand is always the destination local, encoded in byte1).
    template <typename Op>
    inline OpDecodedHandler pickCompoundB(Src b)
    {
        switch (b)
        {
            case Src::Stack:    return &fusedLocalCompound<Op, Src::Stack>;
            case Src::Local:    return &fusedLocalCompound<Op, Src::Local>;
            case Src::Const:    return &fusedLocalCompound<Op, Src::Const>;
            case Src::ShortInt: return &fusedLocalCompound<Op, Src::ShortInt>;
        }
        return nullptr;
    }

    // Same for `x = operand <op> x` when Op has an ordered case: only the left
    // operand A varies.
    template <typename Op>
    inline OpDecodedHandler pickCompoundSwappedA(Src a)
    {
        switch (a)
        {
            case Src::Stack:    return &fusedLocalCompoundSwapped<Op, Src::Stack>;
            case Src::Local:    return &fusedLocalCompoundSwapped<Op, Src::Local>;
            case Src::Const:    return &fusedLocalCompoundSwapped<Op, Src::Const>;
            case Src::ShortInt: return &fusedLocalCompoundSwapped<Op, Src::ShortInt>;
        }
        return nullptr;
    }

    // The selection switches are GENERATED alongside the functors - a new op
    // in the spec flows into the fusion pass with no code edits here.
    #include "generated/ops_select.inc"

    inline OpDecodedHandler selectFusedUnary(UnOp op)
    {
        switch (op)
        {
            case UnOp::Not:    return &fusedUnaryLocalPush<UnOp::Not>;
            case UnOp::Negate: return &fusedUnaryLocalPush<UnOp::Negate>;
            case UnOp::None:   return nullptr;
        }
        return nullptr;
    }

} // namespace fusion
} // namespace pg
