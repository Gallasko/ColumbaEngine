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
//      Get_Local a; Constant  c; Add; Set_Local_Pop d -> fused<Add, L, C, StoreAndPop>
//      Get_Local a; Get_Local b; Less; Jump_If_False_Popping
//                                                     -> fused<Less, L, L, BranchIfFalse>
//
// into ONE DecodedInstruction whose handler is a template instantiation
// in the headers below. No bytecode opcode exists for these - they live
// purely in the decoded form (Ertl & Gregg's "dynamic superinstructions").
//
// The handlers and what the passes need of them, by subject:
//   fusion_classify.h  what each base op is to the passes (Producer, BinOp,
//                      Src, Sink), the fused names, the inlining macros
//   fusion_access.h    indexed reads and writes, field reads through a local
//   fusion_binary.h    binary ops by source and sink, compound assignments,
//                      local steps, unaries, handler selection; the operand
//                      encoding contract and the refcount rules
//   fusion_pairs.h     handlers that read or run the instruction(s) after
//                      their own, and why nothing may move them
// What each fused handler's operand bytes mean is in decoded_operands.h.
// ===========================================================================

#include "fusion_classify.h"
#include "fusion_access.h"
#include "fusion_binary.h"
#include "fusion_pairs.h"
