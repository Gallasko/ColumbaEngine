#pragma once

// ===========================================================================
// What the operand bytes of a fused DecodedInstruction mean.
//
// A fused instruction has no opcode of its own, so its operands.indexed.byte1..byte4,
// operands.byte, operands.dword and the union pointer hold whatever its handler reads. The
// decoder (decoded_chunk.cpp) writes them, the handler reads them. Each use below is named once
// here, by an accessor struct, so the two sides cannot drift.
//
//   Handler (fusion_*.h)                   byte1        byte2       byte3        byte4       other
//   -------------------------------------  -----------  ----------  -----------  ----------  ------------------------
//   fusedBinaryPush<Op,A,B>                A            B           -            -           constantPtr: a Const source
//   fusedBinaryStore<Op,A,B>               A            B           destination  -           constantPtr: a Const source
//   fusedCmpBranch<Op,A,B,..>              A            B           branch low*  branch high* jumpTargetPtr, or constantPtr
//                                                                                            with the relative branch
//   fusedLocalCompound<Op,B>               slot         B           -            -           constantPtr: a Const source
//   fusedLocalCompoundSwapped<Op,A>        slot         A           -            -           constantPtr: a Const source
//   fusedUnaryLocalPush<U>                 slot         -           -            -
//   fusedIncrDecrLocal<Inc>                slot         -           -            -
//   fusedPopIncrDecrLocal<Inc>             slot         pop count   -            -
//   fusedGetIndexLocal<Stack>              target       -           -            -
//   fusedGetIndexLocal<Local>              target       index       -            -
//   fusedGetIndexByLocal                   index        -           -            -
//   fusedSetIndexLocal                     target       -           -            -
//   fusedGetPropertyLocal                  target       -           -            -           propertyCache
//   fusedGetPropertyLocalCmp<Op>           target       -           -            -           propertyCache; the next instruction's jumpTargetPtr
//   fusedSetPropertyLocal                  name index** target      -            -           propertyCache
//   fusedGetIndex2Locals                   target       index       -            -           the next instruction's byte1 is the second index
//   fusedGetIndexLocalsProperty            target       index       -            -           the next instruction's propertyCache
//   fusedGetIndexLocalsCmpConst<Op>        target       index       -            -           the next instruction's constantPtr,
//                                                                                                relative target (byte3, byte4)
//   fusedForInList                         iterator     counter     size         list        the next instruction's jumpTargetPtr
//   fusedLocalJumpIfFalse                  operands.byte = slot of the tested local; the next instruction's jumpTargetPtr
//   fusedTableAtLocals                     operands.byte = list slot; the next instruction's operands.byte = position slot
//   fusedLen<false>                        operands.dword = global slot of the callee; the next instruction's operands.byte = argument slot
//   fusedLen<true>                         operands.dword = global slot of the callee; the next instruction's byte1 = target,
//                                          byte2 = index (IndexOperands)
//   fusedGetIndexGlobal                    operands.dword = global slot of the list; the next instruction's byte1 = index slot
//   fusedListPushLocal                     operands.byte = slot of the value pushed; the next instruction's operands.byte = list slot
//
//   *  the signed 16-bit relative branch target of a branch whose union pointer holds a constant
//      (setRelativeTarget / relativeTarget below); unused otherwise
//   ** read when the instruction was decoded (propertyNamePtr), not by the handler
//
// Where a handler is generic in A and B, a source is a local slot or a short-int literal; a Const
// source has its value in the union pointer instead (see fusion_binary.h, "Encoding contract").
//
// The accessors read the same bytes a handler read before they existed: each is one load.
// ===========================================================================

#include "decoded_chunk.h"

namespace pg
{
    namespace fusion
    {
        // fusedBinaryPush, fusedBinaryStore, fusedCmpBranch
        struct BinaryOperands
        {
            static uint8_t a(const DecodedInstruction& instr)           { return instr.operands.indexed.byte1; }
            static uint8_t b(const DecodedInstruction& instr)           { return instr.operands.indexed.byte2; }
            static uint8_t destination(const DecodedInstruction& instr) { return instr.operands.indexed.byte3; }

            static void setA(DecodedInstruction& instr, uint8_t value)           { instr.operands.indexed.byte1 = value; }
            static void setB(DecodedInstruction& instr, uint8_t value)           { instr.operands.indexed.byte2 = value; }
            static void setDestination(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte3 = value; }
        };

        // fusedLocalCompound, fusedLocalCompoundSwapped: the local is read, combined with the
        // operand and written back
        struct LocalCompoundOperands
        {
            static uint8_t slot(const DecodedInstruction& instr)    { return instr.operands.indexed.byte1; }
            static uint8_t operand(const DecodedInstruction& instr) { return instr.operands.indexed.byte2; }

            static void setSlot(DecodedInstruction& instr, uint8_t value)    { instr.operands.indexed.byte1 = value; }
            static void setOperand(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte2 = value; }
        };

        // fusedUnaryLocalPush, fusedIncrDecrLocal
        struct LocalOperands
        {
            static uint8_t slot(const DecodedInstruction& instr) { return instr.operands.indexed.byte1; }

            static void setSlot(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte1 = value; }
        };

        // fusedPopIncrDecrLocal: the pops that end a loop body, then the increment of `slot`
        struct PopIncrDecrOperands
        {
            static uint8_t slot(const DecodedInstruction& instr)     { return instr.operands.indexed.byte1; }
            static uint8_t popCount(const DecodedInstruction& instr) { return instr.operands.indexed.byte2; }

            static void setSlot(DecodedInstruction& instr, uint8_t value)     { instr.operands.indexed.byte1 = value; }
            static void setPopCount(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte2 = value; }
        };

        // fusedGetIndexLocal, fusedSetIndexLocal, fusedGetIndex2Locals and the other fusions that
        // start at a local container: the container's slot, and the index's where it is a local
        struct IndexOperands
        {
            static uint8_t target(const DecodedInstruction& instr) { return instr.operands.indexed.byte1; }
            static uint8_t index(const DecodedInstruction& instr)  { return instr.operands.indexed.byte2; }

            static void setTarget(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte1 = value; }
            static void setIndex(DecodedInstruction& instr, uint8_t value)  { instr.operands.indexed.byte2 = value; }
        };

        // fusedGetIndexByLocal: the container is on the stack, the index is a local
        struct IndexByLocalOperands
        {
            static uint8_t index(const DecodedInstruction& instr) { return instr.operands.indexed.byte1; }

            static void setIndex(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte1 = value; }
        };

        // fusedGetPropertyLocal, fusedGetPropertyLocalCmp
        struct GetPropertyLocalOperands
        {
            static uint8_t target(const DecodedInstruction& instr) { return instr.operands.indexed.byte1; }

            static void setTarget(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte1 = value; }
        };

        // fusedSetPropertyLocal: byte1 holds the property name's constant index, as in OP_Set_Property
        struct SetPropertyLocalOperands
        {
            static uint8_t slot(const DecodedInstruction& instr) { return instr.operands.indexed.byte2; }

            static void setSlot(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte2 = value; }
        };

        // fusedForInList: the four locals of a for-in over a list
        struct ForInListOperands
        {
            static uint8_t iterator(const DecodedInstruction& instr) { return instr.operands.indexed.byte1; }
            static uint8_t counter(const DecodedInstruction& instr)  { return instr.operands.indexed.byte2; }
            static uint8_t size(const DecodedInstruction& instr)     { return instr.operands.indexed.byte3; }
            static uint8_t list(const DecodedInstruction& instr)     { return instr.operands.indexed.byte4; }

            static void setCounter(DecodedInstruction& instr, uint8_t value) { instr.operands.indexed.byte2 = value; }
            static void setSize(DecodedInstruction& instr, uint8_t value)    { instr.operands.indexed.byte3 = value; }
            static void setList(DecodedInstruction& instr, uint8_t value)    { instr.operands.indexed.byte4 = value; }
        };

        // A fused compare's relative branch target: a signed 16-bit instruction offset in the operand
        // bytes 3 (low) and 4 (high), for a fusion whose union pointer holds a constant
        inline void setRelativeTarget(DecodedInstruction& instr, int16_t relative)
        {
            const uint16_t bits = static_cast<uint16_t>(relative);
            instr.operands.indexed.byte3 = static_cast<uint8_t>(bits & 0xFF);
            instr.operands.indexed.byte4 = static_cast<uint8_t>(bits >> 8);
        }

        inline int16_t relativeTarget(const DecodedInstruction& instr)
        {
            return static_cast<int16_t>(
                static_cast<uint16_t>(instr.operands.indexed.byte3)
                | (static_cast<uint16_t>(instr.operands.indexed.byte4) << 8));
        }
    }
}
