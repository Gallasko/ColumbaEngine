#pragma once

// ===========================================================================
// Fused handlers that reach a container or an instance through its local:
// the indexed reads and writes fuseIndexedAccess makes, the field read of a
// local fuseInstructions makes and the field write fuseLeftOperandsInPlace makes.
// ===========================================================================

#include "fusion_classify.h"

namespace pg
{
namespace fusion
{
    // ------------------------------------------------------------------
    // Indexed-access fusion handlers (see fuseIndexedAccess, decoded_chunk.cpp).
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
    inline const DecodedInstruction* elidedInstruction(VM*, const DecodedInstruction& instr)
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

    // str[index] of a string, a small one or a heap one: the character as the cached single-char
    // string, a negative index counted from the end, none past either end. Nothing is retained
    PG_FUSION_INLINE Value charAt(VM* vm, Value str, int64_t index)
    {
        if (IS_SMALL_STRING(str))
        {
            const int64_t length = AS_SMALL_STRING_LENGTH(str);
            if (index < 0)
                index += length;

            return index >= 0 and index < length ? vm->singleCharCache[static_cast<unsigned char>((str >> (8 * index)) & 0xFF)]
                                                 : makeNoneValue();
        }

        const std::string& chars = *vm->asStringPtr(str);
        if (index < 0)
            index += static_cast<int64_t>(chars.size());

        return index >= 0 and index < static_cast<int64_t>(chars.size()) ? vm->singleCharCache[static_cast<unsigned char>(chars[index])]
                                                                         : makeNoneValue();
    }

    // v[i] read with the vector handle from slot byte1 (borrowed). IndexSrc::Stack: the index popped
    // from the stack. IndexSrc::Local: the index from slot byte2, also borrowed. Int-index vector
    // access is inline; every other shape (string/table target, non-int index, negative/out-of-bounds
    // vector index) delegates to the generic handler with an OWNED handle (and, for a local index,
    // an owned index) pushed - the delegate consumes what it is given, so refcounts balance exactly.
    template <Src IndexSrc>
    inline const DecodedInstruction* fusedGetIndexLocal(VM* vm, const DecodedInstruction& instr)
    {
        static_assert(IndexSrc == Src::Stack or IndexSrc == Src::Local);
        constexpr bool retainIndex = IndexSrc == Src::Local;

        const Value target = vm->currentFrame->slots[IndexOperands::target(instr)];
        Value index;
        if constexpr (IndexSrc == Src::Stack)
            index = vm->pop();
        else
            index = vm->currentFrame->slots[IndexOperands::index(instr)];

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
            vm->push(charAt(vm, target, AS_INT(index)));
            return &instr + 1;
        }

        // t[k], an integer key of a table
        if (IS_INSTANCE(target) and IS_INT(index))
            return getIntKeyOrPushing(vm, instr, target, index, retainIndex);

        return getIndexPushing(vm, instr, target, index, retainIndex);
    }

    // t[i] read on what the stack holds (a row just read: `t[a][i]`), the index from slot byte1
    // (borrowed): the Get_Local of the index is gone. The target is the stack's, released once what
    // it holds is out. A vector, a heap string and a small string are read here, everything else
    // delegates with the index pushed back (owned)
    inline const DecodedInstruction* fusedGetIndexByLocal(VM* vm, const DecodedInstruction& instr)
    {
        const Value index = vm->currentFrame->slots[IndexByLocalOperands::index(instr)];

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
                vm->pop();
                vm->push(charAt(vm, target, idx));
                return &instr + 1;
            }
            else if (IS_LONG_STRING(target))
            {
                // Read the char before letting go of the string, it may be its last owner
                return replaceTarget(vm, instr, charAt(vm, target, idx));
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
        const Value target = vm->currentFrame->slots[IndexOperands::target(instr)];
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
        const Value target = vm->currentFrame->slots[GetPropertyLocalOperands::target(instr)];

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

    // `o.f = x` with o a local: its push taken out (fuseLeftOperandsInPlace), o read in
    // its slot (operand byte2: byte1 is the name's). The value stays on the stack as Set_Property
    // leaves it, for the Pop after (paired with it): a __set this runs resumes at that Pop
    inline const DecodedInstruction* fusedSetPropertyLocal(VM* vm, const DecodedInstruction& instr)
    {
        const Value target = vm->currentFrame->slots[SetPropertyLocalOperands::slot(instr)];

        if (IS_INSTANCE(target))
        {
            ObjInstance* instance = vm->asInstance(target);
            PropertyCache* cache = instr.propertyCache;
            Shape* shape = instance->layout();

            if (shape != nullptr and (shape == cache->shape or shape == cache->addFrom)
                and instance->proxyMeta == nullptr and not instance->klass->hasSetMeta() and not shape->hasSetField())
            {
                const Value value = vm->peek();

                if (shape == cache->shape)
                {
                    Value& field = instance->fieldValueRef(cache->slot);
                    vm->releaseAndDelete(field);
                    field = vm->retainValue(value);
                }
                else
                    instance->appendAlong(cache->addTo, vm->retainValue(value));

                return &instr + 1;
            }
        }

        // The write as Get_Local and Set_Property would have run it
        const Value value = vm->pop();
        vm->push(vm->retainValue(target));
        vm->push(value);
        return setPropertyGeneral(vm, instr);
    }

} // namespace fusion
} // namespace pg
