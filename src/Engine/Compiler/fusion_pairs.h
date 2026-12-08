#pragma once

// ===========================================================================
// Fused handlers that read the instruction(s) after their own through
// `&instr + 1` (and `+ 2`): the pair handlers (fusedThen, fusedThen3) run the
// next instruction's handler on it, and the indexed-access, field-read, len
// and for-in handlers read the operands of the instruction(s) they absorbed.
// That only works because nothing moves instructions once compactElided has
// run: pairInstructions is the last pass, and the instruction after a fused
// one in the array is the one it was decoded with.
// ===========================================================================

#include "fusion_access.h"
#include "fusion_binary.h"

namespace pg
{
namespace fusion
{
    // Instructions a fused handler passes over: from a for-in list's step (the test) to its body
    // (the test, the element read of three, `__i++`: see fusedForInList), and the three of `len(x)`
    // (Get_Constant_Global, the argument, the Call: see fusedLen)
    constexpr size_t kForInListStepLength = 5;
    constexpr size_t kLenCallLength = 3;

    // Two instructions in one dispatch (pairInstructions): the first, then the second straight on
    // when the first falls through to it. The second stays where it is, run by itself by what jumps
    // to it and by what resumes at it (a call the first made)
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
        const Value target = vm->currentFrame->slots[IndexOperands::target(instr)];
        const Value index = vm->currentFrame->slots[IndexOperands::index(instr)];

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
            read = charAt(vm, target, idx);
            return true;
        }

        if (IS_LONG_STRING(target))
        {
            read = charAt(vm, target, idx);
            return true;
        }

        return false;
    }

    // `t[a][b]` with all three in locals: GetIndex(L,L) here, GetIndex(S,L) after it. The row is only
    // looked at, never pushed nor retained; anything but a vector of vectors read inside runs the two
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedGetIndex2Locals(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& second = *(&instr + 1);
        const Value target = vm->currentFrame->slots[IndexOperands::target(instr)];
        const Value index = vm->currentFrame->slots[IndexOperands::index(instr)];
        const Value index2 = vm->currentFrame->slots[IndexByLocalOperands::index(second)];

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

        return fusedThen<&fusedGetIndexLocal<Src::Local>, &fusedGetIndexByLocal>(vm, instr);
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
                return &instr + kLenCallLength;
            }
        }

        return op_get_constant_global_decoded(vm, instr);
    }

    // `v.push(k)`, k a local: Get_Local of k here, OP_List_Push of v after it. While v holds a list
    // and `__push` the native push, k goes into the list where it stands, retained (the slot and the
    // list both hold it), and the push is passed over. Anything else pushes k and goes on to the
    // OP_List_Push, which stays where it is for what jumps to it. It is dispatched, not called from
    // here: an error it raises is then on the push's line, not k's
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedListPushLocal(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& push = *(&instr + 1);
        const Value list = vm->currentFrame->slots[push.operands.byte];
        const Value callee = vm->globalCells[vm->listPushSlot];
        const Value value = vm->currentFrame->slots[instr.operands.byte];

        if (IS_VECTOR(list) and IS_NAT_FUNC(callee) and vm->asNativeFunc(callee)->appends)
        {
            vm->asVector(list)->fields.push_back(vm->retainValue(value));
            return &push + 1;
        }

        vm->push(vm->retainValue(value));
        return &push;
    }

    // `xs[j]`, xs a global and j a local: Get_Constant_Global here, GetIndex(S,L) after it. A list's
    // element is read where the global holds it, the list neither pushed nor retained; anything else
    // (a table, a string, a position out of the list, a global not defined) runs the two
    PG_FUSION_FLATTEN inline const DecodedInstruction* fusedGetIndexGlobal(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& read = *(&instr + 1);
        const Value target = vm->globalCells[instr.operands.dword];
        const Value index = vm->currentFrame->slots[IndexByLocalOperands::index(read)];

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
            return fusedThen<&fusedGetIndexLocal<Src::Local>, &fusedCmpBranchIfFalse<Op, Src::Stack, Src::Const, true>>(vm, instr);

        return cmpBranchTo<false, true>(cmp, Op::applyCond(vm, read, *cmp.constantPtr));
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

        if (isValueTrue(slots[ForInListOperands::iterator(instr)]))
            return &jump + 1;

        const DecodedInstruction* step = jump.jumpTargetPtr;
        Value& counter = slots[ForInListOperands::counter(instr)];
        const Value size = slots[ForInListOperands::size(instr)];
        const Value target = slots[ForInListOperands::list(instr)];

        if (IS_INT(counter) and IS_INT(size) and IS_VECTOR(target))
        {
            const ObjVector* vec = vm->asVector(target);
            const int64_t at = AS_INT(counter);

            if (at >= 0 and at < AS_INT(size) and static_cast<uint64_t>(at) < vec->fields.size())
            {
                vm->push(vm->retainValue(vec->fields[at]));
                counter = INT_VAL(at + 1);
                return step + kForInListStepLength;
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

        return fusedThen<&fusedGetIndexLocal<Src::Local>, &op_get_property_decoded>(vm, instr);
    }

    // `a > r.f` with r in a local: FUSED_GetProperty(L) here and the compare of the stack's value with
    // it after, the field compared where it stands, never pushed nor retained. What the read leaves
    // runs the two
    template <typename Op>
    PG_FUSION_FLATTEN const DecodedInstruction* fusedGetPropertyLocalCmp(VM* vm, const DecodedInstruction& instr)
    {
        const DecodedInstruction& cmp = *(&instr + 1);
        Value field;

        if (not peekProperty(vm, instr.propertyCache, vm->currentFrame->slots[GetPropertyLocalOperands::target(instr)], field))
            return fusedThen<&fusedGetPropertyLocal, &fusedCmpBranchIfFalse<Op, Src::Stack, Src::Stack, false>>(vm, instr);

        const Value a = vm->pop();
        const bool cond = applyCondFast<Op>(vm, a, field);
        releaseSrc<Src::Stack>(vm, a);
        return cmpBranchTo<false, false>(cmp, cond);
    }
} // namespace fusion
} // namespace pg
