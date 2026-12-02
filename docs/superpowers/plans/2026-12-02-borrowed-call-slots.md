# Borrowed Call Slots (refcount elision, P1–P4 replanned) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** a call stops retaining, and its return stops releasing, the values the caller already
holds: the function or class called through a global, the receiver and the arguments read from the
caller's locals. A `return x` of a local hands the local's reference over.

**Architecture:**
- **Where the counts go today.** A call pushes its callee, receiver and arguments with a retain
  each: `op_get_constant_global_decoded`, `op_get_local_decoded`. Its return releases every slot of
  the frame: `op_return_decoded`, `returnFull`, and `VM::callValue` for natives and classes.
- **What changes.** A new decode-time pass, `fuseBorrowedCalls`, replaces a call whose callee,
  receiver and arguments are all plain pushes with one fused handler. That handler pushes them
  without retaining and records in the new frame which slots it does not own:
  `CallFrame::borrowed`, bit i for the slot at `stackBase + i`.
- **Who skips the borrowed slots.** Return, `returnFull` and `resetStack` skip them.
- **Callee side.** A function that writes, captures or converts one of its parameters
  (`DecodedChunk::ownedSlots`) gets that parameter retained at the call, as today.
- **Fallback.** Any callee the fused handler does not handle (a closure with upvalues, a bound
  method, an arity error…) first gets every borrowed value retained, then goes through the generic
  handler unchanged.
- **No analysis needed.** Everything is decode-time, so the O3 analysis is not needed and every
  level gains.

**Tech Stack:** C++17 (GCC 11, emscripten), gtest (`test_compiler`), CMake in `/release`.

**Spec:** this plan, from the pricing of 2026-12-02 (below); the earlier pricing and P1 design are
in memory `pgscript-refcount-elision-profile` (2026-11-30). It builds on pointer heap values
(da090e92..f1ec6240): a count is the 32-bit word at `(v & INDEX_MASK) - 8`, and an immortal count
is only read.

## What it is worth (measured 2026-12-02 on f1ec6240)

**How it was measured:**
- `perf record -e cycles:u`, pinned to CPU 3, on a snapshot of `/release/PgCompilerBootstrap`.
- A sample counts as count work when it lands on an inlined count sequence: the `and` that masks
  the address, the load of the count, its test, the add or subtract, and the store.
- The tag test before each sequence is left out. The earlier, wider window gave about 1.5× these
  figures. So they are lower bounds.

| Program | All count work | Task 1 (return a local) | Task 2 (callee) | Task 3 (receiver, args) | Not planned |
|---|---|---|---|---|---|
| clox/fib, wren/fib | 8.4, 7.3 | | 8.4, 7.3 | | |
| clox/instantiation | 14.3 | 4.8 | 7.4 | 0.6 | 1.4 (free) |
| clox/invocation | 5.0 | | | 5.0 | |
| wren/for (`list.push(i)`) | 10.8 | | | 6.9 | 3.5 (dropped result) |
| clox/zoo, properties, method_call | 3.0, 2.5, 2.5 | | | ~2.5–3 | |
| clox, wren binary_trees | 7.1, 8.4 | | 0.7 | ~1.8 | 2.0 (field read), 1.0 (free) |
| wren/delta_blue (400) | 7.9 | | | ~2.6 | 2.2 (field, for-in) |
| clox/trees | 5.2 | | | 1.2 | 3.0 (field reads) |
| Chronicle beam (solver binary) | 6.2 | | ≤ 0.8 | ~0.8 | ~2.1 (field, for-in, global index), 1.2 (free) |
| boids, AoC 2025 day 8, fannkuch | 0.0 | | | | |

**Not in this plan** (each would be a plan of its own):
- *Borrowed element reads* (old P2). This is a field or element read used only during a call or a
  `for-in` body, for example `this.left.check()` or `for (var x : list)`.
  - **Worth:** 2–3% on trees, delta_blue, binary_trees and the beam.
  - **Needs:** proof that the holder is not written meanwhile. That is the O3 call summaries'
    "writes no field of that name / no list".
  - **Shape:** an AST hint the decoder reads.
- *A dropped list-method result.* In `list.push(i);` the native retains the list it returns and the
  Pop releases it. Worth 3.5% on wren/for.
- *Hoisting across calls (item 3)*: priced at 1–2% on Chronicle and ~0 elsewhere, dropped.

## Global Constraints

- **Build:** in `/release` with `make -j4 <target>`, never a bare `-j`. Use make's exit code, not a
  piped `tail`.
- **Shared tree:** other sessions share `/home/corse/Documents/PgEngine` (branch `Chronicle`).
  - No `git stash`, no checkout or reset to get a baseline.
  - Targeted edits only; `git add` named files only.
  - The working tree has another session's uncommitted edits in `vm.h`, `vm_core.cpp` and
    `vm_helpers.cpp`. Edit around them; never revert them. Before committing, check with
    `git diff --cached` that the staged hunks are yours.
- **Commits:** one after each task. Subjects start with `PgScript: `. No `Co-Authored-By` line.
- **Comments:** follow the surrounding code: prose saying why, no "we".
- **Same results:** every new fused handler gives the same output, errors and lines as the
  instructions it replaces. Each task's tests run the script with `enableDecodeFusion` on and off,
  and compare.
- **One owner:** a borrowed value never sits on the stack outside a frame whose `borrowed` names it.
  Every path that leaves a fused handler without pushing that frame retains the borrowed values
  first.
- **Test baseline:** run `ctest -L compiler` serially. Record its failures before Task 1 in the
  ledger; afterwards only those may fail. The 2026-11-30 list was fixed since; do not assume it.

## Review Focus

1. **The callee rebinds the global it was called through:** `fun f() { f = 0; return 1 }`, or
   `class Foo { init() { Foo = none } }`. The output is the same with and without fusion, and the
   run ends OK (a shared closure is immortal; a class is held only until `createInstance`, as
   today). Test in Task 2.
2. **A runtime error or a failed call while slots are borrowed**, for example an error three calls
   deep, an arity error, or calling a number. The same message comes out. The VM then prepares and
   runs a second script, and no pool count goes below its live objects. Tests in Tasks 2 and 3.
3. **A callee that assigns, captures (closure) or converts (`p: float`) the parameter it was
   handed.** The caller's object survives and the output matches. Test in Task 3.
4. **A native that calls back into script**, `sort(list, comparator)`, with borrowed arguments,
   while the comparator writes a captured local of the caller. The output matches, with no
   use-after-free. A captured local is never borrowed. Test in Task 3.
5. **Frames pushed from C++** (`callFromNative`, ECS systems calling handlers) have `borrowed == 0`
   and return as today. Test in Task 2: a Columba-style handler call via `EntitySystem`, run twice.

---

### Task 1: A `return` of a local hands its reference over

`Get_Local k; Return` is today the pair `fusedThen<op_get_local_decoded, op_return_decoded>`. It
retains slot k's value, then the return releases slot k: two count writes for nothing.

**Files:**
- Modify: `src/Engine/Compiler/vm_core.cpp` (new `op_return_local_decoded` beside `op_return_decoded` ~:1094)
- Modify: `src/Engine/Compiler/decoded_chunk.{h,cpp}`: a rewrite `fuseReturnLocals`, run beside
  `fuseLenCalls` (it must also run with the profiler on, which `pairInstructions` does not). Drop
  the `pairOf<&op_get_local_decoded, &op_return_decoded>` rule at ~:1551; keep its other rules.
- Modify: `src/Engine/Compiler/vm.h` (declaration beside `op_return_decoded`)
- Test: `test/pgcompiler/unit/test_loop_shapes.cc` (fixture `DecodedPairs`), `test/pgcompiler/unit/test_vm_memory.cc`

**Interfaces:**
- Produces: `const DecodedInstruction* op_return_local_decoded(VM* vm, const DecodedInstruction& instr)`.
  - It reads the local slot from `instr.operands.byte` (the `Get_Local`'s operand), runs at the
    `Get_Local`'s place, and never dispatches the `Return` behind it.
  - Its profiler name is `FUSED_Return(L)`.
  - It falls back to retain + `returnFull` in two cases:
    - when `op_return_decoded` would: open upvalues, the last frame, or a dropped result;
    - in Task 3, when slot k is borrowed.

- [ ] **Step 1: Write the failing tests** (`DecodedPairs`; each compares `runScript(src, true)` and
  `runScript(src, false)` output):
  - `AReturnOfALocalIsOneInstruction`: `fun mk(n) { var s = "a long string " + toString(n); return s }`
    called 3 times in a loop that prints; `runs(counts, "FUSED_Return(L)") >= 3`.
  - `AnInitializerReturnsItsInstanceOnce` (guard): `class Foo { init() {} }`, 1000 `Foo()` in a
    loop. Afterwards the instance pool's `getNbElements()` is what it was after the first. Add a
    fixture helper that runs a script and keeps its VM for reading the pools.
  - `AReturnOfACapturedLocalStillCloses`: `fun mk() { var s = "long string value here"; var g = fun() { return s }; return s }`
    prints the string; the open-upvalue fallback runs.
  - `AReturnOfALocalAtTheTopFrame`: `return` of a local in a function called from the top level,
    and one where the script itself returns. Same output on and off.
  - `VMMemoryTest`-level, or a script: after 1000 calls of `mk`, the string pool's
    `getNbElements()` is the same as after 1.

- [ ] **Step 2: Run them to verify they fail**
  Run: `cd /home/corse/Documents/PgEngine/release && make -j4 test_compiler && ./test_compiler --gtest_filter='DecodedPairs.AReturn*:DecodedPairs.AnInitializer*'`
  Expected: `AReturnOfALocalIsOneInstruction` FAILS (no `FUSED_Return(L)`); the others pass, as
  guards.

- [ ] **Step 3: Implement.**
  - The fast path follows `op_return_decoded`'s loop: release each slot from the top down to
    `stackBase`, skip slot k, and put slot k's value at `*base`.
  - A slot that would be freed (count 1) still hands over to `returnFull`: first retain slot k's
    value onto the top, so `returnFull` sees today's stack.

- [ ] **Step 4: Run the tests to verify they pass**
  Run: `make -j4 test_compiler && ./test_compiler --gtest_filter='DecodedPairs.*:LoopShapes.*:VMMemoryTest.*'`
  Expected: all PASS.

- [ ] **Step 5: Run the compiler suite**
  Run: `ctest -L compiler` (serial). Expected: only the baseline's failures.

- [ ] **Step 6: Commit** `PgScript: a return of a local hands its reference over`

---

### Task 2: A function or class called through a global is borrowed (P1)

**Files:**
- Modify: `src/Engine/Compiler/object.h:88` (`CallFrame::borrowed`)
- Modify: `src/Engine/Compiler/vm_helpers.cpp:248,283`, `vm_core.cpp:1192,1218` (every frame push sets `borrowed`)
- Modify: `src/Engine/Compiler/vm_core.cpp` (`op_return_decoded`, `returnFull`, Task 1's handler: skip borrowed slots; new `fusedCallGlobal`)
- Modify: `src/Engine/Compiler/vm.h:403` (`resetStack`)
- Modify: `src/Engine/Compiler/vm_helpers.cpp:62` (`callValue`'s class path: a borrowed class is not released)
- Modify: `src/Engine/Compiler/decoded_chunk.{h,cpp}` (new pass `fuseBorrowedCalls`, run after `fuseGlobalIndexReads`, before `pairInstructions`, also when the profiler is on)
- Test: `test/pgcompiler/unit/test_loop_shapes.cc` (new fixture `BorrowedCalls : LoopShapes`)

**Interfaces:**
- Produces:
  - `uint32_t CallFrame::borrowed = 0;`: bit i set when the slot at `stackBase + i` holds a value
    the frame does not own.
    - A plain call's bit 0 is its callee.
    - A method's bit 0 is `this`.
    - Bits past 31 are never borrowed.
  - `void ChunkDecoder::fuseBorrowedCalls(DecodedChunk*, const Chunk&, VM*)`: rewrites
    `Get_Constant_Global g; P1..Pn; Call n`, where each Pi is a push that runs no script
    (`Short_Int`, `Constant`, `True`, `False`, `None`), n ≤ 4, none of them already fused
    (`im[i].fusedLength == 0`, plain handlers). The `Get_Constant_Global` gets the handler
    `fusedCallGlobal`; the instructions behind it stay, for whatever jumps to them.
    - Profiler name: `FUSED_Call(G)`.
    - Task 3 widens what Pi may be.
  - `const DecodedInstruction* fusedCallGlobal(VM*, const DecodedInstruction&)`: reads the global
    without retaining it, pushes P1..Pn, and then:
    - **The call's `CallCache` learned this value (a shared closure, immortal):** pushes the frame
      as `op_call_decoded` does, `borrowed = 1`, and returns the cache's entry.
    - **A class:** `callValue`'s class path with the class borrowed. The instance takes the class's
      slot without the class being released, then `callBound` runs the initializer (bit 0 clear:
      the instance is owned).
    - **Any other value:** `retainValue` the callee, then `return op_call_decoded(vm, callInstr)`.
      The call is learned there; the next run hits the first case.
- Consumes: Task 1's `op_return_local_decoded` (it skips borrowed slots too).

- [ ] **Step 1: Write the failing tests** (`BorrowedCalls`; each compares the output with fusion on
  and off):
  - `ACallThroughAGlobalIsOneInstruction`: `fun f(a) { return a + 1 }` called in a loop of 10
    with short-int arguments. Assert `runs(counts, "FUSED_Call(G)") >= 10`.
  - `AClassCalledThroughAGlobal`: `class Foo { init() { this.v = 1 } }`, with 1000 `Foo()` in a
    loop. The instance pool's `getNbElements()` after the run is the same as after 1 (nothing kept).
  - `ACalleeThatRebindsItsGlobal` (Review Focus 1): `fun f() { f = 0; return 1 }`, then
    `print(f())`, then `print(f)`; and the class form `class Foo { init() { Foo = none } }`. Both end
    OK, with the same output on and off.
  - `AClosureWithUpvaluesThroughAGlobal`: a global assigned a closure that captures a local of the
    function making it, called 3 times. Same output; the fallback retains.
  - `AFailedCallLeavesTheVMWhole` (Review Focus 2): `f(1, 2)` on a one-parameter `f`, and
    `var n = 3; n()`. The same message comes out (`errorOf(src, true) == errorOf(src, false)`).
    Then the same VM runs a second script that prints a long string global twice.
  - `AnErrorDeepInBorrowedFrames` (Review Focus 2): `f` → `g` → `h` through globals, and `h` runs
    `1 + "x"`. Same message on and off; a second script on the same VM runs OK.
  - `AFrameFromCppOwnsItsSlots` (Review Focus 5): through `EntitySystem`, call a script function
    from C++ (`callFromNative` or the ECS handler path) twice, passing a long string. The string's
    count after each call is the same as before.

- [ ] **Step 2: Run them to verify they fail**
  Run: `make -j4 test_compiler && ./test_compiler --gtest_filter='BorrowedCalls.*'`
  Expected: `ACallThroughAGlobalIsOneInstruction` FAILS (no `FUSED_Call(G)`); the rest pass as
  guards.

- [ ] **Step 3: Implement**
  - `CallFrame::borrowed`. Every frame push writes it: 0 in `call`, `callBound` and the two pushes
    in `vm_core.cpp`.
  - `op_return_decoded`:
    - `borrowed == 0` keeps today's loop as is.
    - Otherwise the loop tests bit `slot - base` before each release. This costs one test per slot.
    - The count-1 hand-over to `returnFull` passes the mask on, with the slots already done.
  - `returnFull`: skips borrowed slots in its truncation loop.
  - `resetStack`: first, for every frame in `frames[0..frameCount)`, set each borrowed slot to
    `makeNoneValue()`. Then pop and release as today. The frames are still intact when it runs
    (`runtimeError` and `executeChunk`'s catch both call it before `forgetFailedRun`).
  - `fuseBorrowedCalls` and `fusedCallGlobal` as in Interfaces. Take the call instruction from
    `&instr + n + 1`, as `fusedLen` reads its argument at `&instr + 1`.

- [ ] **Step 4: Run the tests to verify they pass**
  Run: `make -j4 test_compiler && ./test_compiler --gtest_filter='BorrowedCalls.*:DecodedPairs.*:LoopShapes.*:VMMemoryTest.*:VMPrepared*'`
  Expected: all PASS.

- [ ] **Step 5: Run the compiler and Chronicle suites**
  Run: `ctest -L compiler`, then `make -j4 test_chronicle && ./test_chronicle`.
  Expected: only the baseline's compiler failures; Chronicle all PASS (one `activityrow_test`
  segfault in several runs is a known race, rerun once).

- [ ] **Step 6: Commit** `PgScript: a function or class called through a global is borrowed, not counted`

---

### Task 3: The receiver and arguments read from the caller's locals are borrowed (P4)

**Files:**
- Modify: `src/Engine/Compiler/decoded_chunk.{h,cpp}` (`DecodedChunk::ownedSlots`, computed in `decode`; `fuseBorrowedCalls` widened; new `fusedInvokeLocals` rewrite)
- Modify: `src/Engine/Compiler/vm_core.cpp` (`fusedCallGlobal`: arguments; native callees)
- Modify: `src/Engine/Compiler/vm_struct_op.cpp:120` (new `fusedInvokeLocals` beside `op_invoke_decoded`, sharing its `InvokeCache`)
- Test: `test/pgcompiler/unit/test_loop_shapes.cc` (`BorrowedCalls`)

**Interfaces:**
- Consumes: Task 2's `CallFrame::borrowed`, `fuseBorrowedCalls`, `fusedCallGlobal`, and the
  return paths that skip borrowed slots.
- Produces:
  - `uint32_t DecodedChunk::ownedSlots`: bit k set when the function's local slot k (0-based from
    `CallFrame::slots`), among its parameters (and `this`), is written, captured or past bit 31.
    The decoder sets it from the raw bytecode of the chunk:
    - **written:** the slot operand of `OP_Set_Local`, `OP_Set_Local_Pop`, `OP_Incr_Local`,
      `OP_Post_Incr_Local`, `OP_Decr_Local`, `OP_Post_Decr_Local`, and the destination of
      `OP_Load_Constant_R`, `OP_Move_R`, `OP_Add_RRR`, `OP_Incr_R`, `OP_Less_RRR`;
    - **captured:** an `OP_Closure` upvalue with `isLocal` naming it (the scan `fuseDeferredOperands`
      already does into `captured`).
    - A parameter with a specifier converts at entry through `Set_Local`, so it counts as written.
    - Write the classification as a `switch` over every `OpCode` with no `default`, so `-Wswitch`
      names a new opcode that is not classified.
  - `fuseBorrowedCalls` widened: a Pi may also be `Get_Local s` with `captured[s]` false, which
    makes that push borrowed.
  - New rewrite: `Get_Local r; P1..Pn; Invoke name n`, r and every local Pi not captured, n ≤ 4.
    `Get_Local r` gets `fusedInvokeLocals`, profiler name `FUSED_Invoke(L)`. A method's `this`
    (slot 0 of a method) is never captured-and-written, but it is in `captured` when a closure takes
    it, and then it is not borrowed.
  - `fusedCallGlobal` and `fusedInvokeLocals` compute `borrowed = pushedBorrowed & ~(ownedSlots << shift)`:
    - `shift` is 1 for a plain call (bit 0 is the callee) and 0 for a method;
    - the values of `pushedBorrowed & (ownedSlots << shift)` are retained before the frame is
      pushed.
  - **Native callee** (`IS_NAT_FUNC`): call it on the stack's arguments as `callValue` does, then
    pop, releasing only the slots not borrowed.
  - **Invoke on the `InvokeCache`'s hit:** push the frame as `callBound` does, with the mask. On a
    miss or anything else: retain every borrowed value, then `return op_invoke_decoded(vm, invokeInstr)`.
  - **Task 1's `op_return_local_decoded`:** when slot k is borrowed, it retains the result instead
    of handing it over.

- [ ] **Step 1: Write the failing tests** (`BorrowedCalls`, on/off output compared):
  - `AMethodCallOnALocalIsOneInstruction`: the `AFieldOfALocalIsOneInstruction` script with
    `p.sum()` in the loop. Assert `runs(counts, "FUSED_Invoke(L)") >= 3`.
  - `ACallWithLocalArgumentsIsOneInstruction`: `fun keep(a, b) { return a }` called 10 times
    through its global with two long-string locals. Assert `runs(counts, "FUSED_Call(G)") >= 10`;
    Task 2 refused `Get_Local` pushes.
  - `ArgumentsFromLocalsStayBalanced` (guard): the same call 1000 times. The string pool's
    `getNbElements()` after the loop is what it was after the first call, and both locals print.
  - `ACalleeThatWritesItsParameter` (Review Focus 3): `fun f(s) { s = "other long string value"; return s }`
    called with a long string local, then the local printed. The same with `s` captured by a closure
    the callee returns and the caller calls, and with `fun f(s: float)` given an int local.
  - `ANativeThatCallsBack` (Review Focus 4): `var keep = [...]; var xs = [3, 1, 2]`, then
    `sort(xs, fun(a, b) { keep = []; return a < b })`, with `keep` captured. It prints sorted `xs`.
    Use whatever comparator form `nativeSort` takes (`algorithmmodule.h:39`); if it takes none, use
    another native that calls back (`callFromNative`), named in a comment.
  - `ANativeGivenBorrowedArguments`: `list.push(x)` (rewritten to `__push`) in a loop of 1000 with
    `list` a local. `len(list)` is 1000, and the list's count after the loop is 1.
  - `AnInvokeThatMisses`: one call site seeing two classes in turn, one with a field of the
    method's name holding a closure. Same output on and off.
  - `AnErrorInAMethodWithBorrowedSlots` (Review Focus 2): a method on a borrowed receiver whose
    argument is borrowed, raising a runtime error two frames deeper. Same message on and off, and a
    second script on the same VM runs OK.

- [ ] **Step 2: Run them to verify they fail**
  Run: `make -j4 test_compiler && ./test_compiler --gtest_filter='BorrowedCalls.*'`
  Expected: `AMethodCallOnALocalIsOneInstruction` and `ACallWithLocalArgumentsIsOneInstruction`
  FAIL (no `FUSED_Invoke(L)`, and no `FUSED_Call(G)` with local arguments); the rest pass as guards.

- [ ] **Step 3: Implement** as in Interfaces.

- [ ] **Step 4: Run the tests to verify they pass**
  Run: `make -j4 test_compiler && ./test_compiler`
  Expected: all PASS.

- [ ] **Step 5: Run the compiler and Chronicle suites**
  Run: `ctest -L compiler`, then `make -j4 test_chronicle && ./test_chronicle`.
  Expected: only the baseline's compiler failures; Chronicle all PASS.

- [ ] **Step 6: Commit** `PgScript: a receiver or argument read from the caller's locals is borrowed for the call`

---

### Task 4: Measure, and the web build

**Files:** none in the repo; scripts and binaries in the scratchpad.

- [ ] **Step 1: Same-session A/B.**
  - **Baseline:** build `PgCompilerBootstrap` from `git archive f1ec6240` (the whole tree, into
    `base/src`, `tar -m`) in the scratchpad.
  - **New:** copy HEAD's `/release/PgCompilerBootstrap` to the scratchpad; a parallel session may
    rebuild `/release`.
  - **Programs:**
    - the wren and clox suites from `/benchmark/comparisons/script/scripts/`, each with
      `var count = N; fun now() { return 0 }` prepended, at the counts in this plan's table
      (delta_blue at 400);
    - AoC 2025 day 8 part 1;
    - `/benchmark/aot_experiment/bench_boids.pg`.
  - **Runs:** alternate the two binaries, pinned (`taskset -c 3`), best of 3×3. Record instructions
    and cycles per program and the geomean.
  - **Expected:**
    - fewer instructions on fib, instantiation, invocation, zoo, wren/for and binary_trees;
    - boids and day 8 unchanged (±1%);
    - cycles judged against ±5% layout noise.
- [ ] **Step 2: Re-profile.** Run the scratchpad's `prof.sh` + `seq.pl` (perf sample classifier) on
  the new binary. Expected: the sequences this plan names (`op_get_constant_global_decoded`, and
  `op_get_local_decoded` and `op_return_decoded` in call-heavy programs) are gone or shrunk.
- [ ] **Step 3: Chronicle beam.** `CHRONICLE_SOLVER_CACHE=0 ChronicleSolver examples/Chronicle/rules examples/Chronicle/solver/solver.pg beam width=2 lives=1 threads=0`,
  old vs new solver binary, run from the scratchpad (it writes `chronicle-solver.txt*` in the
  working directory). Expected: same report, a 0.5–2% shorter run.
- [ ] **Step 4: Web build.** `cd /home/corse/Documents/PgEngine/em-nothreads && make ChronicleWeb`,
  then the headless playtest (Begin, a walk). Expected: builds; a life starts and a walk runs with no
  console error.
- [ ] **Step 5: Report** the A/B table, the beam timing and the web result to the user. No commit.
