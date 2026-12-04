# Compiler Readability Cleanup Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the decode, SSA/O3 analysis and AOT code readable for a newcomer chasing a bug:
- one place for each rule
- names that say what things are
- no history comments, dead code or non-ASCII

The behaviour stays the same and every optimization stays.

**Architecture:** Pure restructuring, area by area: decode (Tasks 1-7), then the effects analysis (8-11), then AOT (12-15). Each task is checked against a baseline taken in Task 0:
- the test suites
- byte-identical dumps: the decoded stream, final bytecode, SSA and generated natives
- instruction counts

**Tech Stack:** C++17, PgScript (`/tools/*.pg`), CMake, gtest; `perf stat` for instructions.

**Spec:** `/docs/superpowers/specs/2026-12-05-compiler-readability-audit.md`. Its "user's decisions" section is binding. Finding numbers below refer to the three area reports summarised there.

## Global Constraints

- **No optimization is removed or weakened.** "Even a 0.2% gain is a gain." A fusion, pass or fast path that exists today exists after.
- **The output is identical.** Every guard in Task 0 must pass unchanged after every task. The only exceptions are the lines a task explicitly names as intended differences.
- **The audit's behaviour bugs stay unfixed** (they are the case studies of a later plan). None of the following may change:
  - **`binaryOf` and `xs[i] == 3`:** `binaryOf` strips `?`, so `xs[i] == 3` raises on none (`/tools/gen_natives.pg:520-537`).
  - **Distinctness check:** the generator compares whole specifier texts (`/tools/gen_natives.pg:1395`).
  - **Local key mangling:** `x#2` becomes `l_x_2` (`/tools/gen_natives.pg:92-95`).
  - **The two bytecode-only rules** in `/src/Engine/Compiler/ast/pass/program_view.cpp` (L389 vs L460).
  - **Fallback to instruction 0:** `findInstructionIndex`, `resolveJumpTargets` and the fused-branch fixup fall back to instruction 0.
  - **`gen_vm_ops.pg` exit status and `ERROR_QUIET`:** the generator exits 0 on a bad spec, and `regen_vm_ops_stage0.cmake` runs it with `ERROR_QUIET`.

  These are left alone by default. When a task's cleanup leads to a better fix for one of them (user 2026-12-05: "if there is a better fix don't hesitate"), take it, in its own commit with a test that fails before and passes after. Record it in `/docs/superpowers/specs/2026-12-05-readability-case-studies.md` (create on first use). The record has: the bug, the symptom a user would see, how it was found, the fix, and the files changed. That record is the case study the later plan turns into docs.
- **Idempotence** (`/src/Engine/Compiler/ast/analysis/summaries.cpp:763-931`, `ProgramEffects::idempotent`) is not touched: the user has not decided.
- **Comments are plain ASCII:** `-`, `->`, `x`, `...`, `=>`. They state the present rule: no "legacy", "now", "old", "phase N", "Task N", "(much faster!)", dates or user quotes.
- **Split a function only when the result reads better.** A complicated function may stay long. Each split names the steps it creates, and the commit says why it reads better.
- **The tree is shared with other sessions.**
  - Never `git stash`, and never rewrite a whole file.
  - Before editing a file, run `git diff --quiet -- <file>`. If it has someone else's uncommitted edits (at plan time: `vm.h`, `vm_core.cpp`, `vm_helpers.cpp`, `CMakeLists.txt`, `entitysystem.cpp`), skip the items in that file and list them in the task report.
  - Commit only your own files, by path.
- **Commits:**
  - Style `PgScript: <what changed, lower case>`.
  - No `Co-Authored-By` line.
  - One commit per task, or several when a task has clearly separate parts.
- **House style wins over `/codingstyle.md`** where the engine departs from the guide consistently:
  - `and`/`or` at the start of a line
  - one-line ifs without braces
  - outputs by reference
  - indented `case`
  - project includes first
- **Builds:** run them yourself in `/release`, with `make -j4 <targets>` from `/release` (the user allowed this for this plan). Never use a bare `-j` or more than 4 jobs.

## Review Focus

1. **A helper that merges two near-copies that differ slightly.** Examples: the two `effectOf` whitelists, the two string escapers, `poisonExpr` against `assignedIn`, `holdable` against `isOne`. The merged one must keep each caller's exact behaviour.
   - **Where it is caught:** the byte-identical dumps (Task 0 guards G2-G4).
   - **What the task adds:** a policy parameter, never a silent widening.
2. **A rename that hits a PgScript-visible name or a serialized field.** Examples: the `.sz` node names read by `gen_natives.pg`, `fusedName` strings shown by the profiler (`-p`), the CLI flags.
   - **Rule:** these names are part of the output and do not change, except where Task 13 says so (with an `AotVersion` bump).
3. **"Is this instruction untouched?" (Task 3).** Each of the four existing tests means something slightly different at its site. The guard is G2 (decoded dump identical). The helpers are named for what each site means, not merged into one predicate that changes a site's answer.
4. **Dead code that is reached through a macro, a test, or `-p`.** Before deleting a field or function, grep `src`, `test`, `examples`, `tools`, `benchmark` and the `.inc` generator. The test-only users of the effects dumps (`writtenTexts`, `regionsOf`, `BodyIR::dump`) are not dead.
5. **The decoded struct size.** `DecodedInstruction` stays at 24 bytes (`static_assert` in `/src/Engine/Compiler/decoded_chunk.h`). Operand accessors must compile to the same loads (G5 instruction counts).

---

## Worked example: one rule, one place

Today the meaning of `NativeKind::Push` is written in four switches. To fix or understand `push` you must find all four:

```cpp
// ssa.cpp:989 - what it stores
if (kind == NativeKind::Push and in.size() > 1)
    writeField(in[0], Locations::AnyKey, in[1]);
// summaries.cpp:436 - what it returns
case NativeKind::Push: case NativeKind::Insert: case NativeKind::Merge:
    out = argument(n, 0);
// summaries.cpp:550 - what it writes
case NativeKind::Push: ... case NativeKind::Take:
    for (auto l : argument(n, 0)) write(childOf(l, Locations::AnyKey), Pending::From::Never);
// summaries.cpp:845 - whether it is invariant
fine = n.op == Op::Pure or (natives.kindOf(n.name) == NativeKind::Fresh and not natives.makesTable(n.name));
```

After Task 9, one row in `/src/Engine/Compiler/ast/analysis/native_facts.h` says it all. The three files read the row, and each keeps only the code for its own data structure:

```cpp
//                           returns       writesFirst  stored                 copiesFirst
{ NativeKind::Push,   { Returns::First,  true,        Stored::Argument1,     false } },
```

A newcomer reads one table to learn what `push` means to the analysis. A new native kind is one row plus the compiler error from the `static_assert` on the table's size. Task 9 has the full table and the type.

---

### Task 0: Baseline and the decoded-stream dump

The decode refactor needs proof that it changes nothing, and today nothing prints the decoded stream. This task adds that dump: it is the only debug tool brought forward from the later docs-and-debug step, because the cleanup cannot be verified without it.

![What each guard compares](figures/compiler-readability/guards.svg)

**How it's built:**
- `void setDecodedDumpStream(std::ostream* out)` in `/src/Engine/Compiler/decoded_chunk.h`, backed by a file-static `std::ostream*` in `/src/Engine/Compiler/decoded_chunk.cpp`. This avoids touching `vm.h`, which has someone else's edits.
- At the end of `ChunkDecoder::decode`, when the stream is set, write `dumpDecodedChunk(*decoded, *out)`: a header with the function name and instruction count, then one line per instruction:
  - index
  - `bytecodeOffset`
  - `lineNumber`
  - the `fusedName` or `opcodeToString(originalOpcode)`
  - `fusedLength`
  - `stackPops` and `stackPushes`
  - the four operand bytes in hex
  - the jump target as an index (`jumpTargetPtr - &instructions[0]`), or `-`
  - the handler, by name when it is a fused one (`fusedName`), `paired` when `pairInstructions` replaced it

  No addresses are printed, so the dump is deterministic.
- `pairInstructions` sets `meta[i].fusedName` to an interned `"PAIR(<first>,<next>)"` name when it rewrites `i`. Today it sets none.
- CLI flag `--dump-decoded` in `/examples/PgCompiler/application.cpp`, next to `--dump-bytecode`, with a `--help` line: `Print every function's decoded instructions (fused, paired) when it is first decoded`.
- A unit test `DecodedDump.PrintsFusedWindowAndPair` in a new `/test/pgcompiler/unit/test_decoded_dump.cc`, added to `test_compiler`'s sources. If `CMakeLists.txt` still has someone else's edits, the hunk can't be committed alone (interactive `git add -p` is unavailable). In that case, put the test in the existing `/test/pgcompiler/unit/test_vm_prepared.cc` instead.
  - **Input:** `var s = 0; for (var i = 0; i < 3; i++) { s = s + i; } print(s)`.
  - **Asserts:** the dump contains a `FUSED_` line, contains `PAIR(`, and contains no `0x`.
- **Baseline script** `/tmp/.../scratchpad/baseline.sh` (not committed: verification only). For each script in the set below it writes, into `baseline/`:
  - `--dump-decoded` output (G2)
  - `-c --dump-bytecode` output (G3)
  - `--dump-ssa` output (G3)
  - stdout

  It copies `/release/natives/*.sz` and `*.natives.cpp` (G4), and records `perf stat -e instructions:u` for the six bench scenarios (`/benchmark/comparisons/script/scripts/*.pg`) and every AoC 2025 part (G5). Script set:
  - `/test/pgcompiler/examples/adventofcode2025/day*/part*.pg`
  - `/benchmark/comparisons/script/scripts/semantics/*.pg`
  - the six bench scenarios at a small count
  - `/test/pgcompiler/aot/scripts/*.pg`
- `compare.sh` reruns the same commands into `after/` and diffs them against `baseline/`. It prints PASS, or the first differing file. For instructions, it prints the per-script delta and fails above +0.3%.

**The guards (run after every task):**
| Guard | Command | Pass |
| --- | --- | --- |
| G1 tests | `release/test_compiler`, `release/test_aot`, `release/test_chronicle`, `benchmark/comparisons/script/check_semantics.sh`, `benchmark/comparisons/script/check_vm_ops_fresh.sh` | same pass counts as baseline, exit 0 |
| G2 decoded | `compare.sh decoded` | byte-identical |
| G3 bytecode + SSA | `compare.sh bytecode` | byte-identical |
| G4 natives | `compare.sh natives` | byte-identical `.natives.cpp` and `.sz` |
| G5 instructions | `compare.sh perf` | every script within +0.3% |

- [ ] Build `PgCompilerBootstrap test_compiler test_aot test_chronicle pgscript_run` at HEAD with the dump added. **Red:** run the new test before the dump code exists and see it fail. **Green:** it passes.
- [ ] Run `baseline.sh` and keep `baseline/`. Run `compare.sh all` straight away: PASS (this proves the dumps are deterministic; if a run-to-run difference shows up, fix the dump, don't loosen the guard).
- [ ] Commit `PgScript: --dump-decoded prints each function's decoded instructions, fused and paired`.

---

### Task 1: Decode comments say the present rule, in ASCII

**Files:**
- `/src/Engine/Compiler/decoded_chunk.h`
- `/src/Engine/Compiler/decoded_chunk.cpp`
- `/src/Engine/Compiler/decoded_fusion.h`
- `/tools/gen_vm_ops.pg`
- `/tools/vm_ops_def.pg`
- `/tools/README_vm_ops.md`
- `/tools/regen_vm_ops_stage0.cmake`

![decode(): the passes in order, what each needs and produces](figures/compiler-readability/decode-order.svg)

**How it's built:**
- **Replace all 89 non-ASCII comment lines in these files** (`grep -nP '[^\x00-\x7F]'`). For the `.inc` files: change the generator's comment text in `gen_vm_ops.pg` and regenerate (G1's `check_vm_ops_fresh.sh`).
- **History comments become the present rule** (decode finding 16). For example, "legacy fused op" becomes "OP_AddLL etc. are still read from .pgc files written before decode-time fusion; shape D fuses them again".
- **Fix the stale contracts** (findings 9 and 17):
  - Rewrite the encoding contract at the top of `/src/Engine/Compiler/decoded_fusion.h`: a Const source now fuses with branch sinks through the relative target in byte3/byte4, and byte3 is not Store-only.
  - The `L122-124` "ALL control flow" list.
  - The halt comment at `L179-180`.
  - `fusedBranchTargets`'s consumers.
  - The split RelTarget comment at `/src/Engine/Compiler/decoded_fusion.h:837-848`.
  - The "escape analysis" wording in `gen_vm_ops.pg:613`.
- **A numbered pass list at the top of `ChunkDecoder::decode`** (finding 7): one line per pass, saying what it needs and what it produces. It must state these orderings:
  - Caches need `propertyNamePtr`.
  - The halt is appended before any pointer is resolved.
  - fuse -> indexed -> deferred -> compactElided come before the resolvers.
  - `resolveGlobalSlots` comes before `fuseLenCalls`/`fuseGlobalIndexReads` (they read `operands.dword` as a slot).
  - `resolveJumpTargets` comes before `fuseForInHeads` (it reads `jumpTargetPtr`).
  - `pairInstructions` runs last, and nothing moves instructions after `compactElided`. Neighbour-reading handlers rely on this.
- **One "neighbour-reading handlers" paragraph** in `/src/Engine/Compiler/decoded_fusion.h` (finding 8).
- **Fix the stale generator header lists:**
  - The file list in `gen_vm_ops.pg:9-11` and `README_vm_ops.md:5` (five files).
  - The usage name in `gen_vm_ops.pg:674`.
- **Leave out the vm_core history comment** (`vm_core.cpp:751-754`) if the file is still dirty.

- [ ] Edit. `grep -cP '[^\x00-\x7F]'` on the seven files gives 0.
- [ ] Guards G1-G5 pass (G2 and G4 are trivially identical; this checks the regenerated `.inc`).
- [ ] Commit `PgScript: decode comments state the present rule, in ASCII; decode() lists its passes in order`.

---

### Task 2: Decode dead code removed

**Files:** `/src/Engine/Compiler/decoded_chunk.h`, `/src/Engine/Compiler/decoded_chunk.cpp`, `/src/Engine/Compiler/object.cpp`, `/src/Engine/Compiler/vm.h` (only if clean)

**How it's built** (finding 10, 25, 26, 29):
- **Delete:**
  - `ChunkDecoder::analyzePureBatches` (its declaration, its definition, the commented call and its TODO).
  - `DecodedChunk::PureBatch`, `pureBatches`, `findBatchAt`, `hasLoops`, `hasCalls`, `hotPathLength`, `totalInstructions`.
  - `DecodedInstructionMeta::flags`, `isPure`, `isBatchable`, `hasControlFlow`, and the meta `operandBytes` if nothing else reads it.
  - `operands.word` (grep first; `operands.bytes` stays if Task 4's operand copy uses it).
- **The operand copy in `decodeInstruction`** (`L273-315`) becomes one loop over `operands.bytes`. Its size comes from `getInstructionSize`, not from `OpCodeInfo::operandBytes`.
- **Only if `vm.h` is clean:** delete `OpCodeInfo::operandBytes` and `stackEffect`.
- **Move `ObjFunction::~ObjFunction`** from `/src/Engine/Compiler/decoded_chunk.cpp:78-85` to `/src/Engine/Compiler/object.cpp`.
- **Drop the unused `VM*` parameter** of `fuseInstructions`.
- **Fix the style slips:**
  - the single `&&` (`/src/Engine/Compiler/decoded_fusion.h:1346`)
  - lambdas with `{` on their own line
  - the 154-column line at `L333`

  Use `fusion::` or `using namespace fusion;` consistently: pick `using namespace fusion;` at the top of each pass function.

Before each deletion: `grep -rn <name> src test examples tools benchmark` shows no user except the declaration.

- [ ] Edit. G1-G5 pass.
- [ ] Commit `PgScript: decode drops the unused batch analysis, flags and operand fields`.

---

### Task 3: One rule for "has this decoded instruction been rewritten?"

**Files:** `/src/Engine/Compiler/decoded_chunk.h` (`DecodedInstructionMeta`), `/src/Engine/Compiler/decoded_chunk.cpp`

![Four tests today, two facts after](figures/compiler-readability/untouched.svg)

**Interfaces (produced):**
```cpp
struct DecodedInstructionMeta
{
    // ...
    uint8_t replacedCount = 0;  // instructions this one stands for: 0 plain, 1 a Set_Local whose Pop went into a PopN, >= 2 a window
    bool rewritten = false;     // the handler is no longer the opcode's own (set by every pass that changes decodedHandler)
};
```
`fusedLength` is renamed to `replacedCount`, and its meaning is unchanged. `rewritten` is new and is set by every pass that assigns `decodedHandler`:
- `fuseInstructions`
- `fuseIndexedAccess`
- `fuseDeferredOperands`
- `fuseLenCalls`
- `fuseGlobalIndexReads`
- `fuseForInHeads`
- `pairInstructions`

Then each of the four existing tests is replaced by a helper named for what that site means:
```cpp
bool isWindow(const DecodedInstructionMeta& m);            // replacedCount >= 2   (today: fusedLength >= 2, < 2)
bool isMerged(const DecodedInstructionMeta& m);            // replacedCount != 0   (today: fusedLength != 0)
bool hasOwnHandler(const DecodedInstruction& i, OpDecodedHandler h);  // today: decodedHandler == &op_x_decoded
```
`fuseDeferredOperands`' `std::max(..., 2)` (`L1407`) currently marks a single rewritten instruction as a window. Keep that exact effect: set `replacedCount = std::max(replacedCount, 2)` and `rewritten = true`, and note why on the line (later passes must skip it).

Whether a later site should use `rewritten` instead of its current test is NOT decided here: that would change which instructions a pass sees. `rewritten` is only recorded. The dump does not print it yet (the debug plan adds it), so G2 stays byte-identical. The audit's point, that `fuseIndexedAccess` results still look plain to `fusedLength` tests, is written as a comment on `isMerged`.

- [ ] Edit. G1-G5 pass.
- [ ] Commit `PgScript: decode records what each instruction replaced and whether it was rewritten; one named test per question`.

---

### Task 4: Decode helpers in one place

**Files:** `/src/Engine/Compiler/decoded_chunk.cpp`, `/src/Engine/Compiler/decoded_chunk.h`, `/src/Engine/Compiler/decoded_fusion.h`

**Interfaces (produced)**, in an anonymous namespace in `/src/Engine/Compiler/decoded_chunk.cpp` unless noted:
```cpp
// Every index some jump lands on, plain or fused; built once per pass
class BranchTargets { public: BranchTargets(const DecodedChunk&); bool contains(size_t index) const; };

// Stack effect of instruction i; policy picks the whitelist each sweep has today
enum class CallPolicy { NoCalls, AllowCalls };        // fuseIndexedAccess: NoCalls, fuseDeferredOperands: AllowCalls
struct StackEffect { uint8_t pops, pushes; bool known; };
StackEffect stackEffect(const DecodedChunk&, size_t i, CallPolicy);

bool resolveConstSource(const fusion::SrcDesc&, const Chunk&, const Value*& out);
uint32_t readU24(const DecodedInstruction&);          // the big-endian constant index
```
In `/src/Engine/Compiler/decoded_fusion.h`:
```cpp
inline void setRelativeTarget(DecodedInstruction&, int16_t);   // byte3/byte4, little-endian
inline int16_t relativeTarget(const DecodedInstruction&);
inline Value charAt(VM*, Value str, int64_t index);             // the 4 long-string + 2 small-string copies
constexpr uint8_t kUnknownStackEffect = 0xFF;
constexpr size_t kForInListStepLength = 5, kLenCallLength = 3;
constexpr size_t kIndexedAccessScanLimit = 24, kDeferredOperandScanLimit = 32;  // say why they differ
```
- **`constantPtr` becomes `const Value*`.** Remove the 6 `const_cast`s, and make `noneConstant` a `const Value`.
- **`fusedGetIndexLocalsCmpConst`'s branch** becomes `cmpBranchTo<false, true>`.
- **`fusedGetIndexLocal` and `fusedGetIndexLocals`** become one `template <Src IndexSrc>`.
- **Name the magic values:** `kMaxLocals` (256), `upvalueBytesOf(const ObjFunction&)`, and a named constant for each repeated fusion name literal (`"ELIDED_Producer"` x5).
- **The two `effectOf` lambdas:** keep each whitelist exactly. `CallPolicy::NoCalls` must give the narrower list, which is the first lambda at `L977-1022`. Diff the two before writing the merged one.

- [ ] Edit. G1-G5 pass (G5 guards the handler templates).
- [ ] Commit `PgScript: decode's branch targets, stack effects, relative targets and constant sources each written once`.

---

### Task 5: Decode names that say what they are

**Files:** `/src/Engine/Compiler/decoded_chunk.*`, `/src/Engine/Compiler/decoded_fusion.h`, `/src/Engine/Compiler/vm_struct_op.cpp` (`fusedSetPropertyLocal` only)

**Renames:**
| Today | After | Why |
| --- | --- | --- |
| `fusion::Producer::None` / `NoneValue` | `NotAProducer` / `NoneLiteral` | not-a-producer vs OP_None |
| `fusedElidedProducer` | `elidedInstruction` (name text `ELIDED`) | also used for Pops. The profiler name changes: check that no test matches on `ELIDED_Producer` first; if one does, keep the text |
| `SrcDesc::byteVal` | `slotOrLiteral` | |
| `Sink::Store` | `Sink::StoreAndPop` | |
| `isStoreConsumer` | `isSetLocalPop` | it only matches that form |
| `fuseDeferredOperands` | `fuseLeftOperandsInPlace` | |
| locals `in`, `im`, `ins`, `outI`, `outM`, `n`, `di`, `fx`, `sc`, `p1`, `winPops` | `instructions`, `meta`, `newInstructions`, `newMeta`, ... spelled out | |
| `in` declared `const&` but written through `decoded->instructions` (`L419`, `L833`) | not const, with a line saying the PopN count is lowered in place | finding 14 |

Profiler-visible `FUSED_*` names do not change (Review Focus 2).

**Operand meanings in one table plus accessors** (finding 5): a new header, `/src/Engine/Compiler/decoded_operands.h`, starts with the table of every fused handler's use of byte1..byte4, dword and the pointer. It defines inline accessor structs that the decoder and the handlers both use:
```cpp
struct BinaryOperands  { static uint8_t a(const DecodedInstruction&); static uint8_t b(...); static uint8_t destination(...); };
struct ForInListOperands { static uint8_t iterator(...), counter(...), size(...), list(...); };
struct SetPropertyLocalOperands { static uint8_t slot(...); };  // byte2: byte1 holds the name index
```
The raw `operands.indexed.byteN` fields stay, so the generated `.inc` handlers and `vm_*.cpp` are untouched. Handlers in `decoded_fusion.h` move to the accessors.

- [ ] Edit. G1-G5 pass (G5: the accessors inline to the same loads).
- [ ] Commit `PgScript: decode names say what they are; one table and accessors for what each fused handler's operands mean`.

---

### Task 6: Decode splits where they read better

**Files:** `/src/Engine/Compiler/decoded_chunk.cpp`, `/src/Engine/Compiler/decoded_fusion.h` (+ new `fusion_*.h`)

**Candidates.** Each is done only if, once written, the result reads better than the current code. If it does not, revert that one and say why in the report:
- **`fuseInstructions` (515 lines)** (finding 1). `tryBinary` writes 8 loop locals by reference, so shape H can only be understood after reading A-G.
  - A `struct FusedWindow { DecodedInstruction instruction; size_t length; const std::string* name; uint8_t pops, pushes; size_t reducedPopN; std::optional<size_t> branch; }`.
  - One `bool matchX(const FusionInput&, size_t i, FusedWindow& out)` per shape family, tried in today's order from a `static constexpr` array. The first match wins, as today.
  - The tail becomes `remapJumpTargets` and `resolveFusedBranches`.
- **`fuseLeftOperandsInPlace` (formerly `fuseDeferredOperands`)** (finding 2):
  - `capturedLocals(...)`
  - `std::optional<Rewrite> rewriteAt(j, source)`: one place applies the 4 near-identical writes
  - a scan helper shared with `fuseIndexedAccess`
- **`fuseIndexedAccess`** (finding 19): `fuseLocalTargetIndexing` and `fuseLocalIndexReads`, plus `tryFuseSetIndex`.
- **`decode()`:** `attachInlineCaches` and `appendHaltIfNeeded`; one `const bool fuse`.
- **The late passes:** a `rewriteHead(i, handler, name)` helper.
- **Split `decoded_fusion.h` by subject** (finding 22): `fusion_classify.h`, `fusion_binary.h`, `fusion_access.h` (`fusedSetPropertyLocal` moves here from `/src/Engine/Compiler/vm_struct_op.cpp` if that file is clean) and `fusion_pairs.h`. `decoded_fusion.h` then only includes them. This is header-only, so inlining is unchanged.

**`ChunkDecoder`'s private pass list** (finding 24) becomes free functions in the `.cpp`'s anonymous namespace, and the header keeps `decode()`. The duplicate `.h`/`.cpp` comments are merged into the `.cpp`.

- [ ] Edit one candidate at a time. Run G1-G2 after each; commit each kept split separately (`PgScript: fuseInstructions tries one matcher per window shape`, ...).
- [ ] G3-G5 pass at the end.

---

### Task 7: The VM-op generator reads by name

**Files:** `/tools/gen_vm_ops.pg`, `/tools/vm_ops_def.pg`

**How it's built** (finding 28, except the exit status and `ERROR_QUIET`, which are case studies):
- Kernel fields are read by accessor functions (`kernelTypeA(k)`, ..., `kernelWhere(k)`) instead of `kernel[0..4]`.
- `needsVm(kernel)` replaces the 3 copies.
- `renderTryApplyCond` is split, with `renderApplyCondSlow` out.

- [ ] Edit. `check_vm_ops_fresh.sh` passes, so the `.inc` output is byte-identical. G1 passes.
- [ ] Commit `PgScript: gen_vm_ops reads kernel fields by name`.

---

### Task 8: Effects analysis comments, magic values and style

**Files:**
- `/src/Engine/Compiler/ast/analysis/{ssa,summaries,locations,native_facts}.{h,cpp}`
- `/src/Engine/Compiler/ast/pass/{effects,program_view}.{h,cpp}`

**How it's built** (SSA findings 11, 16, 23-29, 31):
- **History and stale comments:**
  - "the old kinds"
  - the benchmark numbers at `summaries.h:148-153`: move them to `/docs/superpowers/specs/2026-10-30-pgscript-ssa-effects-design.md` under a "Measured" heading
  - the `edge()` comment that does not match its body
  - `Builder::value`'s `default` lists the kinds it handles and says the rest are unknown
- **Magic values:**
  - `enum class Visit : uint8_t { InProgress, Invariant, Varies }` replaces 1/2/3 in `invariantLeaf`.
  - `constexpr int NoJoin = -1` next to `NoFile`.
  - `MaxSpecNesting = 2`.
  - `storedFrom`/`arity` return `std::optional`. Check the callers first: if that makes a caller harder to read, keep `-1` with a named constant.
- **Bool arguments become enums:**
  - `enum class Methods { Skip, Include }` for `function(f, true)`
  - the same for `holdsStatement` and `parseWhole`/`parseItem`
  - Pick names from what the bool means at the definition.
- **`NativeKind::IndexBy`:** if `NativeFacts::kindOf` never returns it, delete it and its two switch cases.
- **Style slips:**
  - braces on single statements at `effects.cpp:490-493` and `1176-1179`; the second gets the `break` it lacks, since it is a no-result-change early exit (G3 confirms)
  - the unbraced triple loop at `1502-1505`
  - `locations.cpp:203-210` case indent
  - lines over 150 columns
  - `class VM;` -> `struct VM;`
  - `constexpr const char* const DOM`
  - `whyNotFollowed`'s message helper
- **Rename `listWriters`** to `listMethodNatives`.

- [ ] Edit. G1 (`test_compiler` includes `test_effects`), G3 and G5 pass.
- [ ] Commit `PgScript: effects analysis comments say the present rule; magic values and bool arguments named`.

---

### Task 9: Effects analysis rules in one place

**Files:** `/src/Engine/Compiler/ast/analysis/native_facts.h`, `ssa.cpp`, `summaries.cpp`, `/src/Engine/Compiler/ast/pass/effects.cpp`, `program_view.cpp`, `/src/Engine/Compiler/ast/pass/ast_analysis.h`, new `/src/Engine/Compiler/ast/analysis/graph.h`

![What a native call means: four switches today, one table after](figures/compiler-readability/native-kinds.svg)

**Interfaces (produced):**
```cpp
// native_facts.h
enum class Returns : uint8_t { Unknown, Fresh, FieldOrDefault, EntryOfFirst, NewHolding, First };
enum class Stored  : uint8_t { Nothing, Argument1, Argument2, HoldingsOfArgument1 };
struct NativeKindFacts { Returns returns; bool writesFirst; Stored stored; bool copiesFirst; };
constexpr NativeKindFacts factsOf(NativeKind kind);   // a constexpr array indexed by kind, static_assert on its size

// graph.h
std::vector<std::vector<uint32_t>> stronglyConnected(const std::vector<std::vector<uint32_t>>& successors);  // iterative Tarjan, callees-first order

// ssa.h
std::optional<std::string> stringConstKey(const Node& n);   // the one reader of a string constant's text
```
The exact rows are derived from today's four switches (worked example above), not invented. If a kind's behaviour does not fit the four columns, add a column rather than special-casing a switch.

**Small rules written once:**
- `sortUnique` in one header
- `packPair(uint32_t, uint32_t)`
- `isEngineNative`
- `listMethodGlobal` replaces `"__" + m`
- `newSite(origin)` for the duplicated literal nodes (`ssa.cpp:790`, `924`)
- `argumentsOf(args)` in `Builder`

**Locations read by key, not by printed text** (finding 19): `Locations::nameOfRoot`, `isIndexKey`, and `pathOfOrigin` next to `originOf`.

**`assignedIn` becomes an `eachExpr` walk** (finding 10) that also visits `VariableStatement::keptFills`. `program_view.cpp`'s `poisonExpr`/`poisonStmt` move to it only if the cases they handle are the same. Compare case by case and keep `poison*` if not.

**`program_view.cpp` path rules:** shared `modulePath`, `baseDirOf`. The two bytecode-only checks stay as they are, each in its own place (case study).

**`componentsOf` in `effects.cpp`** keeps only its dense ids and condensation, and calls `stronglyConnected`.

- [ ] Edit. G1, G3 and G5 pass. Also run `release/PgCompilerBootstrap -c --dump-bytecode` on the Chronicle rules (`/examples/Chronicle/` entry script), before and after: identical.
- [ ] Commit `PgScript: what a native call means to the effects analysis is one table; one Tarjan, one string key, one AST walk`.

---

### Task 10: Effects analysis names, and members grouped by phase

**Files:** the Task 8 files

**Renames** (finding 5, 15, 20, 30):
| Today | After |
| --- | --- |
| `Builder`'s "followed" table (`ssa.cpp:407, 479`) | `tracked` / `isTracked` |
| `class Run` / `go()` | `BodyEvaluation` / `evaluate()` |
| `program_view.cpp` `summarize` / `summaryOf` (file parse cache) | `parseFile` / `parsedFile` |
| `Builder::use(v)` | `escape(v)` |
| `storeAt` / `stores` (`effects.cpp:661`) | `edgeGroupAt` / `edgeGroups` |
| `isNative` (`effects.cpp:1493`) | `isNotDefined` |
| `write(at, from, store = 0, call = 0, callee = nullptr)` | `writeFromStore(at, i)`, `writeFromCall(at, v, idempotence)`, `writeNeverIdempotent(at)`; `From::Never` -> `NeverIdempotent` |
| `using Objects = ObjectSet` | `ObjectSet` everywhere |
| `evaluate(body, size_t& collapsed) const` | non-const, returns the count |

**`ProgramEffects` members are grouped into named structs** with the same contents (finding 4): `Definitions`, `Bodies`, `Heap`, `Decisions`, `Caches`. The mutable memos go in `Caches`, and `addRound` gets a RAII `Round` scope with an assert that rounds do not nest unexpectedly (finding 21). The assert is only in debug builds, so the release instructions are unchanged.

Do not rename "join" yet: four meanings, and the glossary in the docs plan settles them.

- [ ] Edit. G1, G3 and G5 pass.
- [ ] Commit `PgScript: effects analysis names say what they are; ProgramEffects groups its members by phase`.

---

### Task 11: Effects analysis splits where they read better

**Files:** `/src/Engine/Compiler/ast/pass/effects.cpp`, `/src/Engine/Compiler/ast/analysis/{ssa,summaries}.cpp`

![analyze(): the phases a wrong fact can come from](figures/compiler-readability/effects-phases.svg)

**Candidates** (same rule as Task 6: keep only what reads better):
- **`ProgramEffects::analyze`.** Split into one private method per phase, called in today's order:
  - `collectDefinitions`
  - `refusalBeforeBodies`
  - `findRunOrder`
  - `typedGlobals`
  - `buildBodies` (as a member, not a lambda)
  - `refuseReboundClasses`
  - `chooseFollowed`
  - `summarize`
  - `evaluateStatements`
  - `evaluateFunctions`
  - `resolveEdges`
  - `findRegions`
  - `dropWritesInOwnTables`
  - `settleConsts`

  Add `bool refuse(std::string why)` for the 4 copies. This one is expected to read better: a bug-hunter can stop after each phase.
- **`settleConsts`:** split out `checkConstexprs` (it is not part of settling) and `findUndecidedFiles`. The fixpoint loop stays together if splitting it scatters its locals.
- **`resolveEdges`:** replace the nested ternary at `L741` with if/else; extract `spread(EdgesAt&)` if it reads better.
- **`BodyEvaluation::effects` (formerly `Run::effects`):** state the order in which `written`, `newLeaves` and `decide` run inside `evaluate()`. Split only the store/edge parts.
- **`Builder::join`/`loop`:** `joinLocals`/`joinTrackedTables` and `openHeaderPhis`/`closeHeaderPhis`. `stmt`/`value` cases move to methods only for the long ones (VariableStatement, If, ForIn, Assign).
- **`summarize`:** `followedCallGraph` and `summarizeCycle`.

- [ ] One candidate at a time; G1 + G3 after each; commit each kept split.
- [ ] G5 at the end.

---

### Task 12: AOT comments, dead code, small names

**Files:**
- `/src/Engine/Compiler/aot/*`
- `/src/Engine/Compiler/ast/analysis/{typer,types}.{h,cpp}`
- `/src/Engine/Compiler/ast/pass/type_inference.*`
- `/tools/gen_natives.pg`
- `/examples/PgCompiler/{export,application}.cpp`
- `/src/Engine/Helpers/scripthost.cpp`

**How it's built** (AOT findings 11, 13, 14, 26-28, 31, 34, 36-38):
- **History comments name the thing instead:** "phase 1/2", "Task 2's walkOf", "emitForIn", "user 2026-12-01". Fix the duplicated and misplaced comments.
- **Delete dead code:**
  - `type_inference.cpp:85-146` (`lineOfLocal`)
  - `gen_natives.pg:1498` `CURRENT = f` (only after checking that `localType` does not read it through that path)
  - the commented code in `application.cpp:423, 433, 437`
  - `<optional>` in `types.h`
- **Replace `typed_sz.cpp`'s own `NativeFacts(program.vm())`** with `program.natives()`.
- **Name the constants:**
  - `constexpr int MaxNesting = 2` in `types.h`, and `MaxSiteDepth = MaxNesting + 1` in `typer.cpp` with its reason
  - `var AOT_VERSION = 1` in the generator, with the C++ source of truth named in its comment
  - `var ERROR_AS_PLUS = "Add"` with a comment saying it only picks the VM error a boxed none raises
- **Use `Type::unknown()` and `Type::nothingYet()`** for the 30 `Type::of(Type::Unknown)` and the bare `Type()`.
- **Style:**
  - long conditions become named booleans
  - nested ternaries become if/else
  - lines over 150 columns are split
  - the `aot_runtime` anonymous namespaces are merged
  - `boolOfSlow` moves next to its block
  - the unused `VM*` of `truthy` is explained
- **`scripthost.cpp`:** the `"DOM"` literal becomes `DOM`, and `std::make_unique<VM>()`.

- [ ] Edit. G1, G3 (`--dump-ssa` covers the typer) and G4 (byte-identical natives) pass.
- [ ] Commit `PgScript: AOT comments say the present rule; dead code gone; depth, version and error-op constants named`.

---

### Task 13: AOT contracts in one place

**Files:** Task 12's files plus `/src/Engine/Compiler/ast/analysis/native_facts.h`, `/src/Engine/Compiler/ast/pass/ast_analysis.h`, `/src/Engine/Compiler/aot/typed_sz.h`

![The contracts between the typer, the .sz file, the generator and the runtime](figures/compiler-readability/aot-contracts.svg)

**Interfaces (produced):**
```cpp
// native_facts.h
std::string listNativeName(const std::string& method);   // "push" -> "__push"
std::string methodName(const std::string& listNative);   // "__push" -> "push"

// ast_analysis.h
void eachStatement(const ast::Statement& body, const std::function<void(const ast::Statement&)>& visit);
const ast::Expression& unwrapParens(const ast::Expression&);
struct IncrementParts { const ast::Expression* target; bool increment; bool prefix; };
IncrementParts incrementParts(const ast::Expression&);

// typer.h
const ast::Expression& listOperand(const ast::CallExpression&);  // the list a list-method call acts on
std::vector<const FunctionTypes*> reachedFrom(const ProgramTypes&, const FunctionTypes& entry);
uint32_t widenedKinds(const Type& parameter);                    // kinds | (Float ? Int : 0)

// types.h
bool Type::singleKind() const;   // exactly one kind; holdable's 0-allowed variant stays at its site with a comment
bool Type::isListOrNone() const;

// aot_runtime.h: the VM's messages, built once and shared with the VM
[[noreturn]] void arityError(VM*, const std::string& name, int expected, int given);
std::string cannotConvertNone(const std::string& to);
```

**`.sz` changes** (bump `aot::AotVersion` to 2 and the generator's `AOT_VERSION`):
- A `Call` node carries `native: "__push"` (the full name) and `pure: true|false` from `NativeFacts::readOnly`.
- The generator reads them, and `isPureNative`'s hand list goes. `inlineNative` keeps one `INLINE_MATH` table (name -> C++ function).
- **G4's intended difference:** every `.sz` changes (version, the new fields), and every `.natives.cpp` changes only in its hash constants and in calls to the shared error builders. Diff `.natives.cpp` with hashes masked (`sed 's/0x[0-9a-f]\{16\}/HASH/g'`): only the error-builder lines differ.

**Not unified (case studies):**
- the key mangling
- the whole-specifier-text distinctness check
- `binaryOf`'s stripped `?`

**The two C++ string escapers** (`typed_sz.cpp:33-60`, `export.cpp:38-61`) are unified only if every input gives the same C++ meaning. Both are literals for the C++ compiler, so `\n` and `\012` are equivalent. Keep the octal form for control bytes and the `\n` form for newline, tab and quote, and check G4 plus `--export` of `/test/pgcompiler/aot/scripts/strings.pg`, which prints the same.

**`NativeOutcome`:** `bool compiled() const` plus named factories `NativeOutcome::compiledAs(...)` and `NativeOutcome::interpreted(...)`. The exported natives list becomes `struct ExportedNative { const char* name; const char* hash; }` plus a count, in `scripthost.h` and `export.cpp`.

- [ ] Edit. G1, G3 and G4 (with the intended difference above) pass, and the `--export` round trip of three AOT test scripts prints the same as interpreted.
- [ ] Commit `PgScript: AOT's list-native names, purity, version and VM messages each have one source; .sz carries the full native name`.

---

### Task 14: AOT names and the generator's state

**Files:** `/tools/gen_natives.pg`, `/src/Engine/Compiler/ast/analysis/typer.{h,cpp}`, `/src/Engine/Compiler/aot/typed_sz.cpp`, `/src/Engine/Compiler/aot/registry.cpp`

**Renames:**
| Today | After |
| --- | --- |
| generator kinds `ref` / `val` | `owned` / `borrowed`, with a kind table at the top of the file |
| generator function `val(code, kind)` | `cxx(code, kind)` |
| `FunctionTyper::out` | `facts` (the `out_` locals become `out`) |
| `typed_sz.cpp` `Writer::in` | `current` |
| `Writer::text`, `integer`, `boolean` | `writeText`, `writeInteger`, `writeBoolean` |
| `CallFact::What` / `why` | `Target` / `reason` |
| `readsAWord` | `readsUnfollowedEntries` |
| `ProgramTypes::fits` in `type_inference.cpp:185` | `writeFitsElement` |
| `registry.cpp:113` parameter `enabled` / member `on` | `isEnabled` / `enabled_` per house style (check the file's member convention) |

**The generator's nine globals** go into one `STATE` table, each with a comment saying who sets it. Hand-written comma joins become `join`.

The three typer predicates (`foreign`, `readsUnfollowedEntries`, `ownLevels`) get the three-row comment saying how each treats escaped and tainted sites. The full glossary is in the docs plan.

- [ ] Edit. G1, G3 and G4 pass (generated C++ byte-identical: the kind names are not printed into it; check).
- [ ] Commit `PgScript: AOT names say what they are; gen_natives keeps its state in one table`.

---

### Task 15: AOT splits where they read better

**Candidates** (same rule as Task 6):
- **`FunctionTyper::call`:** `methodCall`, `valueCall`, `scriptCall`, `nativeCall`, and `unknownCall(c, target, name, reason, given)` for the 5 copies.
- **`applied`:** `writeArguments` and `resultOf`.
- **Generator `statement`:** `varStatement`, `whileStatement`, `forStatement`, `returnStatement`.
- **Generator `expression`:** `fieldRead`/`fieldWrite` next to `indexRead`/`indexWrite`.
- **Generator `defineEntry`:** `entryConversions`, `entryArguments`, `entryResult`.
- **`isFresh`:** `holdsOnlyLiterals(key)` and `readOnlyInPlace(key)` on `eachStatement`. `type_inference.cpp`'s `findNested` also moves to `eachStatement`.
- **`exportProgram`:** one function per step: read, payload, natives, compile, stale check, link, install, report.
- **`runFile`'s export block** moves to `CompilerApp::runExport`. `exportRefused` returns a reason string.

- [ ] One candidate at a time; G1 + G4 after each; commit each kept split.
- [ ] G3, G5 at the end.

---

### Task 16: Whole-branch review and hand-off

- [ ] Run all guards against `baseline/` (with Task 13's intended differences).
- [ ] Dispatch one reviewer on the whole range (`git log <Task 0 commit>^..HEAD`). Ask them:
  - whether behaviour moved
  - whether a case-study bug was fixed by accident
  - whether any split reads worse than what it replaced
- [ ] Update `/home/corse/.claude/projects/-home-corse-Documents-PgEngine/memory/compiler-readability-pass.md`: what landed, what was skipped because of dirty files, and which splits were reverted and why.
- [ ] Report to the user, with a list of the calls made that the plan left open.
