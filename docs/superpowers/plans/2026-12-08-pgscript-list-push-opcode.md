# PgScript list push opcode Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** At O2 and above, a statement `v.push(x)` with `v` a local runs as the value plus one `OP_List_Push`, with no global read, no call frame and no pop.

**Architecture:** `AstCompiler` writes the new opcode for the `__push(v, x)` statements ListMethodsPass already makes. Its decoded handler appends in place when `v` holds a list and `__push` is still the push native, and otherwise makes the call as it was, dropping the result. The decoder then takes a local value into the opcode (`FUSED_ListPush(L)`).

**Tech Stack:** C++17, the PgScript VM (`/src/Engine/Compiler`), gtest (`test_compiler`).

**Spec:** `/docs/superpowers/specs/2026-12-08-pgscript-list-push-opcode-design.md`

## Global Constraints

- O2 and above only; O0 output and bytecode are unchanged.
- Output and errors stay exactly what they are today at the same level: `push expects first argument to be an array`, with the push's line.
- `OP_List_Push` goes at the end of the `OpCode` enum so `.pgc` files written before still read.
- Not covered: `push` used as an expression, a receiver other than a plain local, the other list methods, `push(v, x)` written directly.
- Code comments are ASCII only (no em dashes, arrows or multiplication signs).
- Commits have no `Co-Authored-By` line.
- Build in `/release`: `make test_compiler PgCompilerBootstrap` (the user runs plain `make`; `-j4` when told to build yourself).

## Review Focus

1. **A push inside a loop whose body ends with it.** LoopRotation and the jump passes move bytecode around the statement; the loop must still run every push (test `AListPushAtTheEndOfALoopBody`, Task 1).
2. **A local only ever read by the push.** A bytecode pass that counts reads of a slot by `OP_Get_Local` must count `OP_List_Push`'s slot too, or it may drop the store into it (test `AListOnlyPushedIntoIsStillFilled`, Task 1).
3. **`__push` reassigned by the script.** The handler must call what the global holds now (test `AReassignedPushIsCalled`, Task 1).
4. **The value raises an error.** The error and its line are the value's, as today (test `AValueThatFailsAppendsNothing`, Task 1).
5. **A push into the list being walked.** `for (var x : v) if (...) v.push(x)` must behave as today: the walk reads the size once (test `APushIntoTheWalkedListKeepsTheWalk`, Task 1).

---

## Worked example

`/benchmark/list_push/permutations.pg` (committed with this plan) builds every ordering of a 7-element list 20 times. It prints `100800`. Its inner statement, as `-gb` shows it today (after LoopRotation) for this smaller function:

```
fun fill(n)
{
    var v = []
    for (var k = 0; k < n; k++)
        v.push(k)
    return v
}
```

```
7    6    OP_Get_Constant_Global 1 '<string __push> #0'
9       | OP_Get_Local     '1'
11      | OP_Get_Local     '2'
13      | OP_Call          '2'
15      | OP_Pop
```

After Task 1:

```
7    6    OP_Get_Local     '2'
9       | OP_List_Push     '1'
```

After Task 2, the decoder runs those two as one `FUSED_ListPush(L)`. Baseline: `perf stat -e instructions` gives 3.45 G instructions (0.24 s) on 2026-12-08.

---

### Task 1: `OP_List_Push`, written by AstCompiler

![the opcode](figures/list-push/opcode.svg)

![when it is written](figures/list-push/when-emitted.svg)

**Files:**
- Modify: `/src/Engine/Compiler/chunk.h` (enum, after the last opcode; `getInstructionSize` = 2)
- Modify: `/src/Engine/Compiler/compiler_debug.cpp` (disassembly as a byte instruction, name `OP_List_Push`)
- Modify: `/src/Engine/Compiler/decoded_chunk.cpp` (stack effect: pops 1, pushes 0, around line 578)
- Modify: `/src/Engine/Compiler/vm_struct_op.cpp` (handler, beside `op_peek_decoded`)
- Modify: `/src/Engine/Compiler/vm.h`, `/src/Engine/Compiler/vm_helpers.cpp` (registration; the slot of `__push`)
- Modify: `/src/Engine/Compiler/ast/ast_compiler.h`, `/src/Engine/Compiler/ast/ast_compiler.cpp` (`visitStatement(ExpressionStatement*)`, line 1042)
- Test: `/test/pgcompiler/unit/test_loop_shapes.cc`, `/test/pgcompiler/unit/test_ast_passes.cc`

**Interfaces:**
- Produces:

```cpp
// chunk.h, the last entry of OpCode
OP_List_Push,   // Pop a value and append it to the list in local <slot> (a `v.push(x)` statement); otherwise call __push(v, x) and drop its result

// vm.h, set where the list-method builtins are defined (vm_helpers.cpp, after defineNative)
uint32_t listPushSlot;   // globalSlot("__push")

// vm_struct_op.cpp
const DecodedInstruction* op_list_push_decoded(VM* vm, const DecodedInstruction& instr);   // operands.byte = local slot

// ast_compiler.h
// True when `stmt` is `__push(v, x)` with v a local of the function being compiled that neither x
// assigns nor any closure inside the function names; slot is v's
bool listPushTarget(const ExpressionStatement* stmt, int& slot);
```

**How it's built:**
- **Handler, fast path:** `v = slots[operands.byte]`. If `IS_VECTOR(v)` and `globalCells[vm->listPushSlot]` is the push native (`nativePush` of `AlgorithmModule::listMethodBuiltins()`), the popped value goes into `fields` with the stack's reference (no retain/release), and the handler returns `&instr + 1`.
- **Handler, otherwise:** a cold `[[gnu::noinline]]` path. Pop the value, push the global's value, `retainValue(v)` and the value, then run the call as `op_call_decoded` would with 2 arguments. If a frame began, tag its `callerResume` with `droppingResult` (the precedent is `setIndexLocalGeneral` in `/src/Engine/Compiler/fusion_access.h:187`). If not, pop and release the result. The error then comes from the native itself, so the message and line are today's.
- **Emission:** in `visitStatement(ExpressionStatement*)`, when `listPushTarget` holds, compile the second argument, `setLine` at the call, write `OP_List_Push` and the slot, and no `OP_Pop`. Otherwise compile as today.
- **`listPushTarget`:** the callee is a `VariableExpr` named `__push` with no local or upvalue of that name. The first argument is a `VariableExpr` that `Compiler::current->resolveLocal` finds. The second argument has no `AssignExpr` (or compound assignment, `++`/`--`) to that name. No function or lambda inside the function being compiled names it. `isCaptured` alone is not enough, because a closure written after the push sets it too late. The scan is one walk over the function's body, cached per function.
- **Bytecode passes:** check each pass under `/src/Engine/Compiler/pass/` that reads slots from `OP_Get_Local` (`constant_var_access.h`, `increment_optimization_pass.h`, `basic_operator_local_indexing`, `comparison_local_indexing.h`, `set_local_pop_fusion.h`) for whether it can drop or change a store into a slot that only `OP_List_Push` reads. Teach any that can. Review Focus 2 pins it.

**Tests** (`LoopShapes` fixture, O3, profiler on; outputs checked at O0/O2/O3 with `ListMethods::expectPrintsAlone`):

| test | source (in a `fun`) | expected |
|---|---|---|
| `AListPushIsNoCall` | `v.push(k)` 10 times in a loop, then `__dprint(v.len())` | prints `10`; `runs(counts, "OP_Call")` counts only the calls outside the loop; `runs(counts, "OP_List_Push")` is 10 |
| `AListPushTakesAnyValue` | `res.push([])`, `newArr.push(arr[j])`, `w.push(v.pop())` | same output at O0/O2/O3; no `__push` call left in the loop (`OP_Call` count) |
| `APushIntoANonListFailsAsToday` | `var v = 5` then `v.push(1)` on line 4 | `errorOf` contains `push expects first argument to be an array`; the log has `[line 4] in f` |
| `AReassignedPushIsCalled` | `fun mine(a, b) { __dprint("mine") }`, `__push = mine` at top level, then `v.push(1)` in a fun | prints `mine` |
| `APushIntoACapturedLocalKeepsTheCall` | `v.push(1)`, then a closure that reads `v` written after it | output as at O0; `OP_List_Push` count 0 |
| `AValueThatAssignsTheListKeepsTheCall` | `v.push(v = [9])` | output as at O0 (`v` is `[9]`, the old list got `[9]`); `OP_List_Push` count 0 |
| `PushAsAnExpressionKeepsTheCall` | `var w = v.push(1)`, then `__dprint(w.len())` | prints `1`; `OP_List_Push` count 0 |
| `AListPushAtTheEndOfALoopBody` | `for (...) { ...; v.push(i) }` with the push last | every push runs: length = iterations |
| `AListOnlyPushedIntoIsStillFilled` | `var v = []`, pushes, `return v` | returned list holds every element |
| `AValueThatFailsAppendsNothing` | `v.push(undefinedName)` on line 5 | `errorOf` contains `Undefined global variable 'undefinedName'`, the log has `[line 5] in f`, as without the opcode |
| `APushIntoTheWalkedListKeepsTheWalk` | `for (var x : v) if (x < 3) v.push(x + 10)` | output as at O0 |

- [ ] **Red/Green/Commit:** write the tests above (they fail: `OP_List_Push` is never counted), build `test_compiler` in `/release`, run `./release/test_compiler --gtest_filter='LoopShapes.*Push*:ListMethods.*'` and see them fail. Implement, run the same filter green, then all of `./release/test_compiler` and `./release/test_chronicle`. Commit `PgScript: v.push(x) as one opcode`.

---

### Task 2: a local value read inside the opcode

![fused](figures/list-push/fused.svg)

**Files:**
- Modify: `/src/Engine/Compiler/decoded_chunk.cpp` (a fusion beside `fuseLenCalls`, line 1857), `/src/Engine/Compiler/fusion_access.h` (the handler), `/src/Engine/Compiler/decoded_operands.h` (the operand line)
- Test: `/test/pgcompiler/unit/test_loop_shapes.cc`

**Interfaces:**
- Consumes: `op_list_push_decoded`, `VM::listPushSlot` (Task 1).
- Produces:

```cpp
// fusion_access.h: Get_Local k; OP_List_Push v as one dispatch. operands.byte = v's slot,
// the Get_Local's operand byte = k's slot (read the way fusedLen reads its argument)
const DecodedInstruction* fusedListPushLocal(VM* vm, const DecodedInstruction& instr);   // name "FUSED_ListPush(L)"
```

**How it's built:**
- The decoder rewrites the `Get_Local` of a `Get_Local; OP_List_Push` pair. It doesn't rewrite when the pair is merged or a jump lands on the `OP_List_Push`. It uses the same guard `fuseLenCalls` uses (`isMerged`, `hasOwnHandler`), and the instruction after it stays for whatever jumps to it.
- Fast path: `retainValue` of the slot's value (it now has two owners), then appended. Otherwise it pushes the local and falls to `op_list_push_decoded` on the next instruction.
- If `enableDecodeFusion` is off, nothing is rewritten.

**Tests:**

| test | source | expected |
|---|---|---|
| `AListPushOfALocalIsOneInstruction` | `v.push(k)` 10 times | `runs(counts, "FUSED_ListPush(L)")` is 10, `OP_List_Push` 0 |
| `AListPushOfAnIndexIsNotFused` | `v.push(arr[j])` | `FUSED_ListPush(L)` 0, `OP_List_Push` > 0 |
| `AListPushFusedOrNotPrintsTheSame` | the permutations function of the worked example on `[1, 2, 3, 4]` | `runScript(..., true)` and `runScript(..., false)` print the same, `24` |

- [ ] **Red/Green/Commit:** the tests fail (no `FUSED_ListPush(L)`). Implement, then run `./release/test_compiler --gtest_filter='LoopShapes.*'` green and the full `test_compiler`. Commit `PgScript: a local pushed into a list in one dispatch`.

---

### Task 3: measure and record

![measure](figures/list-push/measure.svg)

**Files:**
- Modify: `/docs/superpowers/plans/figures/list-push/figures.pg` (the measure chart's categories and values)
- Modify: `/docs/superpowers/specs/2026-12-08-pgscript-list-push-opcode-design.md` (a "Results" section)

**How it's built:**
- `perf stat -e instructions release/PgCompilerBootstrap benchmark/list_push/permutations.pg`, three runs, the median. It must still print `100800`.
- Add bars `after Task 1` and `after Task 2` to `measure` and redraw: `release/PgCompilerBootstrap docs/superpowers/plans/figures/list-push/figures.pg`.
- Results section: the three numbers, the change against 3.45 G, the suites run.
- AoC outputs unchanged: run `test/pgcompiler/examples/adventofcode2025/*/part*.pg` that have an `.expected` and diff them, as the earlier optimization rounds did.

- [ ] **Commit:** `PgScript: list push opcode results`.
