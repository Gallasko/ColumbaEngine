#pragma once

// ===========================================================================
// Fused binary ops: a handler per (op, source A, source B, sink), the in-place
// compound assignments, the local steps (`i++` as a statement) and the unaries
// over a local, and the selection of a handler for a window.
//
// Encoding contract (DecodedInstruction is 24 bytes, see decoded_chunk.h):
//   operands.indexed.byte1 = source A (local slot / short-int literal)
//   operands.indexed.byte2 = source B (local slot / short-int literal)
//   operands.indexed.byte3 = destination slot (StoreAndPop sink), or the low
//                            byte of the signed 16-bit relative branch target
//                            (branch sink with a Const source)
//   operands.indexed.byte4 = the high byte of that relative target
//   union pointer          = constantPtr (one Const source max)
//                            OR jumpTargetPtr (branch sink, no Const source)
//   => a fused instruction may use at most ONE Const source. A branch sink
//     with a Const source keeps its target as the relative distance in
//     byte3/byte4 (RelTarget below), since constantPtr owns the pointer.
//
// Refcount semantics (ground truth = the base handlers it replaces):
//   Local / Const / ShortInt sources are BORROWED (the retain the original
//   producer did and the release the original consumer did cancel out).
//   A Stack source consumes the value's stack reference, so it is released
//   after use. Results follow the base helpers (addValues etc.) unchanged.
// ===========================================================================

#include "fusion_classify.h"

#include <type_traits>

namespace pg
{
namespace fusion
{
    // ------------------------------------------------------------------
    // Op functors - delegate to the existing value semantics (ground truth)
    //
    // The int/int and double/double cases are duplicated inline: the VM
    // helpers live in vm_binary_op.cpp, so without LTO every fused op would
    // pay a cross-TU call plus the full type-dispatch ladder even for the
    // dominant primitive cases. Anything else falls through to the helper,
    // which remains the single source of truth for mixed/complex types.
    // ------------------------------------------------------------------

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
    // Source readers
    // ------------------------------------------------------------------

    template <Src S>
    inline Value readSrc(VM* vm, const DecodedInstruction& instr, uint8_t slotOrLiteral)
    {
        if constexpr (S == Src::Stack)
            return vm->pop();
        else if constexpr (S == Src::Local)
            return vm->currentFrame->slots[slotOrLiteral];
        else if constexpr (S == Src::Const)
            return *instr.constantPtr;
        else // Src::ShortInt - the literal lives in the operand byte
            return makeIntValue(slotOrLiteral);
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

    // NOTE on read order: B is read BEFORE A. When both operands come from
    // the stack, B is the value on top (pushed last) and must be popped
    // first; for all other source kinds the order is irrelevant (reads have
    // no side effects). Both Stack sources consume their stack reference,
    // so both are released after the op (borrowed sources are no-ops).

    // An operand read where it is, nothing consumed: the stack's is peeked, not popped. For a fast
    // path that may still hand the instruction to its slow form, which reads the operands again
    template <Src S>
    PG_FUSION_INLINE Value peekSrc(VM* vm, const DecodedInstruction& instr, uint8_t slotOrLiteral, size_t depth = 0)
    {
        if constexpr (S == Src::Stack)
            return vm->peek(depth);
        else
            return readSrc<S>(vm, instr, slotOrLiteral);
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
            // right-hand side, ChunkDecoder::fuseLeftOperandsInPlace): the top replaced in place, as
            // changeTop releases it
            static_assert(A != Src::Stack, "Stack/Stack push is the base op");

            Value a = readSrc<A>(vm, instr, BinaryOperands::a(instr));
            Value r = Op::apply(vm, a, vm->peek());
            vm->changeTop(r);
            return &instr + 1;
        }

        Value b = readSrc<B>(vm, instr, BinaryOperands::b(instr));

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
            Value a = readSrc<A>(vm, instr, BinaryOperands::a(instr));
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
            const Value a = peekSrc<A>(vm, instr, BinaryOperands::a(instr));
            const Value b = peekSrc<B>(vm, instr, BinaryOperands::b(instr));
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
        Value b = readSrc<B>(vm, instr, BinaryOperands::b(instr));
        Value a = readSrc<A>(vm, instr, BinaryOperands::a(instr));
        Value r = Op::apply(vm, a, b);
        releaseSrc<A>(vm, a);
        releaseSrc<B>(vm, b);

        const uint8_t dst = BinaryOperands::destination(instr);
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

            const Value b = peekSrc<B>(vm, instr, BinaryOperands::b(instr));
            const Value a = peekSrc<A>(vm, instr, BinaryOperands::a(instr), depthOfA);
            Value& dst = vm->currentFrame->slots[BinaryOperands::destination(instr)];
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
        const uint8_t slot = LocalCompoundOperands::slot(instr); // local == dst == src A
        Value& val = vm->currentFrame->slots[slot];
        Value b = readSrc<B>(vm, instr, LocalCompoundOperands::operand(instr));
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
            Value& val = vm->currentFrame->slots[LocalCompoundOperands::slot(instr)];
            const Value b = peekSrc<B>(vm, instr, LocalCompoundOperands::operand(instr));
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
        const uint8_t slot = LocalCompoundOperands::slot(instr); // local == dst == src B
        Value& val = vm->currentFrame->slots[slot];
        Value a = readSrc<A>(vm, instr, LocalCompoundOperands::operand(instr));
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
            Value& val = vm->currentFrame->slots[LocalCompoundOperands::slot(instr)];
            const Value a = peekSrc<A>(vm, instr, LocalCompoundOperands::operand(instr));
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
                return &instr + relativeTarget(instr);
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
        Value b = readSrc<B>(vm, instr, BinaryOperands::b(instr));
        Value a = readSrc<A>(vm, instr, BinaryOperands::a(instr));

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
        const uint8_t slot = LocalOperands::slot(instr);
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
        for (uint8_t left = PopIncrDecrOperands::popCount(instr); left > 0; --left)
        {
            const Value popped = vm->pop();
            if (requiresRefCount(popped))
                vm->releaseAndDelete(popped);
        }

        return fusedIncrDecrLocal<Increment>(vm, instr);
    }

    // Unary over a local (Const/ShortInt inputs are constant-folded by the
    // bytecode passes; Stack input is the base op).
    template <UnOp U>
    const DecodedInstruction* fusedUnaryLocalPush(VM* vm, const DecodedInstruction& instr)
    {
        Value a = vm->currentFrame->slots[LocalOperands::slot(instr)];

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

                case Sink::StoreAndPop:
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
            // the right-hand side was worked out, its push taken out (ChunkDecoder::fuseLeftOperandsInPlace)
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
