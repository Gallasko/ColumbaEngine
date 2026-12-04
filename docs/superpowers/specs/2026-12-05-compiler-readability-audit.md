# Readability audit: SSA / AOT / decode (2026-12-05)

Read-only audit, three readers, nothing changed. Rule from the user: every optimization stays (even 0.2%); only structure, names, comments, style.

## Does it follow the coding style?

Mostly yes, against the code's own house style. The slips are local (a few `&&`, lambdas with `{` on the same line, lines over 150-200 columns, unbraced nested loops, one unindented switch, `class VM;` for a struct, `std::unique_ptr<VM>(new VM())`).

/codingstyle.md is a generic aggregated guide, and the whole engine departs from it the same way everywhere:
- `and`/`or` at the start of a continuation line (the guide says the end)
- one-line ifs without braces (the guide contradicts itself)
- output parameters by reference, not pointer
- project includes before std includes; indented `case`; private data before private methods
- exceptions carry VM errors; `std::endl`; one-letter AST node names (`e`, `s`, `f`)
- non-ASCII in comments (-, ->, x): 62 lines in the decode files alone; the guide asks for ASCII

The real problems are not style: they are structure (below).

## Themes common to all three areas

1. **No map.** None of the three has a doc a bug-hunter could start from.
   - decode: /docs/ADDING_OPCODES.md is wholly stale (void op_x(VM*), BINARY_OP_TEMPLATE, recommends OP_AddLL-style opcodes). /docs/compiler/COMPILER_OVERVIEW.md has no decode stage.
   - SSA: not mentioned anywhere outside the dated design spec.
   - AOT: the .sz node table (the only C++ <-> generator contract) lives in /docs/superpowers/plans/2026-12-01-typed-natives-phase3-cpp.md:269.
2. **Very long functions doing many phases.**

   | Function | Location | Length |
   | --- | --- | --- |
   | `fuseInstructions` | /src/Engine/Compiler/decoded_chunk.cpp:411-925 | 515 |
   | `fuseDeferredOperands` | /src/Engine/Compiler/decoded_chunk.cpp:1161-1428 | 268 |
   | `fuseIndexedAccess` | /src/Engine/Compiler/decoded_chunk.cpp:948-1145 | 200 |
   | `ProgramEffects::analyze` | /src/Engine/Compiler/ast/pass/effects.cpp:1387-1693 | 307 |
   | `settleConsts` | /src/Engine/Compiler/ast/pass/effects.cpp:912-1208 | 297, also runs the constexpr checks |
   | `FunctionTyper::call` | /src/Engine/Compiler/ast/analysis/typer.cpp:1227-1404 | 178 |
   | `applied` | /src/Engine/Compiler/ast/analysis/typer.cpp:1108-1225 | 118 |
   | `isFresh` | /src/Engine/Compiler/aot/typed_sz.cpp:88-237 | 150 |
   | `statement` | /tools/gen_natives.pg:1029-1156 | 128 |
   | `defineEntry` | /tools/gen_natives.pg:1373-1472 | 100 |
   | `exportProgram` | /examples/PgCompiler/export.cpp:355-513 | 158 |
   | Export block | /examples/PgCompiler/application.cpp:470-548 | 80 lines inside `runFile` |
   | `Builder::join` / `loop` / `stmt` / `value` | /src/Engine/Compiler/ast/analysis/ssa.cpp | 100-150 each |

3. **One rule written in several places.** A fix in one place misses the others.
   - What a NativeKind does: 4 switches (ssa.cpp:948, summaries.cpp:406, :547, :845) -> one constexpr table in native_facts.h.
   - "Is this decoded instruction untouched?": 4 different tests (`fusedLength >= 2`, `!= 0`, `< 2`, handler identity), and some passes rewrite without setting fusedLength -> `replacedCount` + `rewritten` + `isPlain(i)`.
   - Decode scaffolding: branch-target set built 3 times; two `effectOf` lambdas with different whitelists; two depth-scan loops; constant-pointer resolution 3 times; relative-branch int16 written/read in 5 places (and `fusedGetIndexLocalsCmpConst` re-implements `cmpBranchTo<false,true>`).
   - Tarjan written twice (summaries.cpp:959, effects.cpp:518). Statement walkers hand-written 4+ times (ssa.cpp:116 `assignedIn`, program_view.cpp:46 `poison*`, typed_sz.cpp, type_inference.cpp) -> `ast::eachStatement`.
   - AOT: the `__` list-native prefix rebuilt in 6 places; "pure" natives listed by hand in gen_natives.pg:336 while C++ reads NativeFacts::readOnly; VM error texts copied into gen_natives.pg and aot_runtime.cpp; .sz version checked against a bare `1`; "reached functions" walk twice; two C++ string escapers with different rules.
4. **Words that mean different things in different files.**
   - SSA: "followed" (a tracked table in Builder vs a function with a summary), "run" (`class Run` = one body evaluation vs one program execution), "summary" (function summary vs file-parse cache in program_view), "defined", "join" (4 meanings), `use(v)` meaning escape.
   - Decode: `operands.indexed.byte1..4` (nothing indexed, the meaning differs per handler; `fusedSetPropertyLocal` puts its slot in byte2), `fusedElidedProducer` also used for Pops, "deferred", "pair".
   - AOT: typer words with no glossary (site, escaped, tainted, foreign, "a word", own levels, nothing yet); generator kinds `ref`/`val` while `val()` is also a function; placeholder `"Add"` passed 24 times where nothing is added.
5. **No switches to bisect a bug.**
   - decode: only all-or-nothing `enableDecodeFusion`, reachable through -O0, which also turns off the bytecode passes. No dump of the decoded stream. DEBUG_TRACE_EXECUTION shows the original bytecode, not the fused handler. Profiling silently disables pairing.
   - AOT: no user-side way to force the interpreted path (`setEnabled(false)` is C++-only). No `// file.pg:line` in natives.cpp. Generated names like `n0_step__0`.
   - SSA: dump helpers exist (`BodyIR::dump`, `Summary::digest`, `writtenTexts`, `regionsOf`) but only tests call them.
6. **History comments and dead code.**
   - History: "legacy", "now that...", "phase 1", "Task 2's", "(much faster!)", "the old kinds", "user 2026-12-01", benchmark numbers in summaries.h:148.
   - Dead: `analyzePureBatches` (empty) with PureBatch, pureBatches, findBatchAt, hasLoops, hasCalls, hotPathLength, totalInstructions; meta flags isPure, isBatchable, hasControlFlow; operands.word/bytes; OpCodeInfo::operandBytes and stackEffect; NativeKind::IndexBy handling; type_inference.cpp:85 `lineOfLocal`; gen_natives.pg:1498 `CURRENT = f`; commented code in application.cpp.

## Not readability: behaviour found on the way (need the user's call)

1. **AOT, likely bug.** /tools/gen_natives.pg:520-537. `binaryOf` strips `?`, so `xs[i] == 3` (xs: [int]) emits `intOf(vm, elem, Op::Add)`. When i is past the end that raises "+ on none", but the interpreter's `equalsValues(none, 3)` returns false. Same for eqF/neF. No test script covers it. Repro to add as /test/pgcompiler/aot/scripts/maybe_eq.pg:
   ```
   native fun f(xs: [int]) { return xs[5] == 3 }
   print(f([1, 2]))   // interpreter: false
   ```
2. **AOT, likely divergence.** List distinctness: C++ compares whole specifier text at entry only (gen_natives.pg:1395); the VM compares element text and also checks typed vars and assignments (ast_compiler.cpp:267, 684, 1130, 1480). `[float]` vs `[float]?` differ.
3. **AOT, latent name collision.** The local key `x#2` is mangled to `l_x_2`, the same as a local named `x_2` -> C++ redeclaration. Mangle to `l2_x`.
4. **SSA.** program_view.cpp has two module readers whose "bytecode-only module" rules already disagree (L389 vs L460). One rule needs choosing.
5. **SSA.** Idempotence (summaries.cpp:763-931) is computed on every compile but only test_effects reads `ProgramEffects::idempotent`. Keep (planned pass?) or take it off the compile path?
6. **Decode.** `findInstructionIndex` and the jump fixups silently fall back to instruction 0 (restart the function) on an impossible offset -> make it an error.
7. **Tools.** gen_vm_ops.pg exits 0 on a spec validation failure, and regen_vm_ops_stage0.cmake runs it with OUTPUT_QUIET ERROR_QUIET -> stale .inc with no visible error.
8. **AOT.** Natives register by static initializer. If natives.cpp ever lands in a static library, the linker drops it and everything runs interpreted with only an info log. Document it.

## Per-area first three (from the readers)

### Decode
1. Make it traceable without reading it:
   - /docs/compiler/DECODE.md with the pass map, an operand-layout table and the pass-ordering constraints (only 2 of ~8 are stated in `decode()`)
   - `--dump-decoded`
   - per-pass enable bits
   - rewrite ADDING_OPCODES.md
2. One answer to "untouched?", plus the shared helpers (BranchTargets, stackEffect(policy), relative-target, const-source, readU24).
3. Split `fuseInstructions` into a `FusedWindow` result and one matcher per shape family tried from a table; split `fuseDeferredOperands`; delete the dead batch fields.

### SSA
1. Split `analyze` and `settleConsts` into named phase methods; group ProgramEffects' ~45 members by phase (Definitions, Bodies, Heap, Decisions, Caches).
2. NativeKind table; glossary in effects.h plus renames for the clashing words.
3. One Tarjan, one string-constant key helper (string constants are recognised by re-parsing quotes, with different checks in two files), one module-path rule.

### AOT
1. /docs/compiler/AOT.md: map, typer glossary, generator kinds, .sz node table moved out of the plan, debugging recipe.
2. Split the long functions (`call` + `unknownCall`, the generator's statement/expression/defineEntry, `isFresh`, `exportProgram`).
3. One source per cross-file contract (purity, `__` prefix, version, error texts, key mangling). Add `PG_AOT=0` and a generator switch writing `aot::line` and source comments per statement.

## Maps (for the docs)

### Decode
1. `decodeInstruction` (handler from `vm->operations`, raw operands, meta, `jumpTargets`).
2. Attach inline caches, then append a halt.
3. `fuseInstructions` (contiguous windows).
4. `fuseIndexedAccess` (non-contiguous Get_Local ... Get/Set_Index).
5. `fuseDeferredOperands` (left operand read in place).
6. `compactElided`.
7. `resolveConstantPointers`, then `resolveJumpTargets`, then `resolveGlobalSlots`.
8. `fuseLenCalls`, `fuseGlobalIndexReads`, `fuseForInHeads` (heads that read their neighbours in place).
9. `pairInstructions` (off while profiling).
10. Run: `while (instr) instr = instr->decodedHandler(vm, *instr);`

### SSA
1. `readProgramFiles`
2. `ProgramConstsPass` calls `ProgramEffects::analyze`
3. Definitions and refusals
4. `findRunOrder`
5. `ssa.cpp` builds a `BodyIR` per body
6. `NativeFacts::kindOf`
7. `summarize` (Tarjan, callees first, fixpoint per cycle)
8. Evaluate statements and unfollowed functions
9. `resolveEdges`, then `findRegions`
10. `settleConsts`: inferred consts, fileJoins, constexpr problems; `ProgramConstsPass` applies them.

Only consumer in production: ProgramConstsPass (row hoisting and loop ownership use NativeFacts and ProgramView only).

### AOT
1. The parser reads `native fun` and specifiers; `AstCompiler` emits `OP_Convert` and `OP_Check_Distinct`.
2. `TypeInferencePass` builds `ProgramTypes` / `FunctionTypes` with the typer.
3. `check()` turns anything C++ can't hold into errors.
4. `aot::typedNative` writes `.sz` and an FNV hash, into `vm->typedNatives` and `nativeOutcomes`.
5. `emitNativeSwap` emits `[closure, name, hash]` + `OP_Native_Or_Closure`.
6. The CLI `--typed-natives` writes the file.
7. gen_natives.pg writes `*.natives.cpp`, which calls aot_runtime.h.
8. `pg_typed_natives` (cmake), or export.cpp for `--export`.
9. A static `AotRegistry::add`; at define time `op_native_or_closure_decoded` swaps the native in.
10. The entry converts arguments, calls the typed C++ functions and boxes the result.

## The user's decisions (2026-12-05)

- Order of the work:
  1. One place for each rule, renames and cleanup: old artifacts, history comments, dead code and non-ASCII comments ("Claude artefacts, should not happen").
  2. Then docs and debug switches.
  3. Then fix the behaviour bugs above, recording each fix path and the files changed as a case study for the docs and tutorials ("simulate a newcomer trying to fix").
- The behaviour bugs stay unfixed until step 3. Cleanup must not fix them by accident.
- Every optimization stays: "even a 0.2% gain is a gain".
- Split a long function only when the result reads better. "Sometimes a function may be really complicated and it is fine."
- Still open: idempotence (keep on the compile path, or not) and which program_view bytecode-only rule is right. Neither is touched until the user answers.
