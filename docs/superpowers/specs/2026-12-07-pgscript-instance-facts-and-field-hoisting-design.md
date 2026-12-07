# PgScript: instance facts, field hoisting and field-read reuse

Date: 2026-12-07. Status: built on Chronicle (f6c1b7f8..d93d06e9); results and open problems at the end.

## Intent

AoC 2026 day 3 part 2 (`test/pgcompiler/examples/adventofcode2026/day3/part2.pg`) spends its time in a pair loop:

```
for (var i = 0; i < len(points); i++)
{
    for (var j = 0; j < len(points); j++)
    {
        if (i == j)
            continue

        const p1 = points[i]
        const p2 = points[j]
        const dx = p2.x - p1.x
        const dy = p2.y - p1.y
        const x3 = p2.x - dy
        const y3 = p2.y + dx
        const x4 = p1.x - dy
        const y4 = p1.y + dx
        ...
    }
}
```

Rewritten by hand (measured with `perf stat -e instructions` on `full`, 2026-12-07):

| Variant | Instructions | Run |
|---|---|---|
| as written | 2.70 G | 0.17 s |
| each of `p1.x`, `p1.y`, `p2.x`, `p2.y` read once | 2.40 G (-10.8%) | 0.16 s |
| plus `points[i]`, `.x`, `.y` read above the j loop | 1.99 G (-26%) | 0.14 s |

The user wants the compiler to do both rewrites, built on the O3 whole-program analysis, so that:

- unrelated locals that share a name (`points` in `createPoints`, in `Square.init` and in the script) never block an optimization: the passes reason about values, not names;
- the analysis knows what a value can be: which objects, and of which class, plus whether it can be none or a plain value. There is no inheritance, so an object's class is plain type information.

## Goals

1. **Value kinds in the analysis.** Each SSA value carries, beside the objects it may be, whether it may be none, and whether it may be another plain value (number, string, bool, function). Each object made by `ClassName(...)` knows its class.
1b. **Closures followed, unknown code contained.** The analysis follows closures and anonymous functions (and the natives that call them, such as `sort` calling its comparator) instead of marking their body unknown. Code it still cannot follow only taints what that code can reach. A function or closure nothing calls taints nothing. User's rule: a variable that no closure and no global can touch is never left unproved just because a function exists somewhere.
2. **In-range element reads.** `t[i]` in the body of `for (var i = 0; i < len(t); i++)` (the bound possibly hoisted into `@lenN` by LengthHoisting) with i and t not rebound in the body and t's length not changed by it, is known to be an element of t, not the none read past the end.
3. **Field hoisting pass (O3).** In a loop, a read `x.f` where x is the same value on every iteration, x is surely an instance, and nothing in the loop can write field f of any object x may be, is read once before the loop into a hidden local. The element read `t[k]` that x comes from moves too when it holds for the loop (the role RowHoisting plays today, but by value: a same-named local elsewhere does not matter).
4. **Field-read reuse pass (O2 and up).** In a straight-line run of statements, a second read of `x.f` with x not rebound and nothing between the two reads able to write field f of an object x may be, reads a hidden local filled at the first read.
5. day 3 part 2 reaches the hand-rewritten count (about 1.99 G instructions on `full`) with the script left as it is.

## Non-goals

- Moving RowHoisting, LengthHoisting or Ownership onto the analysis. RowHoisting's name bug (any `var points` in the program counts as a second declaration of the script's `points`, `Ownership::ofScript`, `loop_ownership.cpp:747`) stays; the new pass covers the reads it misses.
- Range facts beyond the one counted-loop shape of goal 2 (no `while`, no `j = i + 1` starts, no decrementing loops).
- Type facts for the typer (`analysis/typer.*`, native funs): the typer keeps its own types. Class types there are separate work.
- Method inlining or call caching.
- Parameters learning what their callers pass (top-down propagation). A parameter is unknown unless the user annotated it (section 1); `this` is an instance of its method's class.
- Hoisting chains `x.f.g`: a field may be read before it is set (none), so a field's value is never proved an instance. One level only.

## Future work (user, 2026-12-07; not in this design)

- **Function specialization:** from a rough analysis of call sites, a copy of a function specialized to the argument types known at those calls, the generic one kept for the rest. Bigger code, faster calls; a flag turns it off.
- **Polyhedral pass:** data dependences over iteration spaces, to prove loop transformations legal and every read defined.
- **Class names as parameter annotations** (`p1: Point`, the user's TODO in day 3's file): the parser refuses an unknown type today. Once accepted and enforced at the call, they become facts here like the other annotations.

## Anti-goals

- A hoisted or reused read must never change what the program does: same output, same error at the same point (O3 may refuse; it may not change meaning, see memory "o3-only-optimizations-fine").
- No runtime guard or duplicated loop (option 1 of the conversation was rejected): the proof is static.
- No optimization that depends on the source name of a local.

## Constraints

- O3 is the default level; the analysis runs in `ProgramConstsPass`, first in the pipeline (`ECS/entitysystem.cpp`, `setOptimizationPasses`), before every rewrite. Its results today reach later passes only as marks on the AST (`VariableStatement::inferredConst`, `keptFills`); a module is compiled from a parse of its own and marks are applied by statement index (`ProgramEffects::fileOf`), a file that does not line up gets nothing.
- Later passes (FunctionInlining, LengthHoisting, LoopInvariantHoisting, RowHoisting...) rewrite and move expressions after the analysis ran.
- Programs naming a metamethod (`ast::namesMetamethod`) are refused: `x.f` may run `__get`. A name built at runtime stays an accepted hole, as for RowHoisting.
- Field read semantics (checked 2026-12-07): `instance.missing` is none, no error; `none.x` and any non-instance stop the script ("Only instances have properties."). So hoisting `x.f` needs only "x is surely an instance"; the class matters for which writes can reach f.
- Hidden locals count against `kMaxLocalSlots`.
- Code comments ASCII only; the codebase's comment voice (see neighbouring passes).

## Approaches considered

1. **Runtime guard (loop versioning).** Check once before the loop that x is an instance; run a loop with hoisted reads, else the original. Sound with no analysis, every level; the loop's code is duplicated. Rejected by the user.
2. **Prove it with the analysis (chosen).** Extend the SSA analysis with value kinds, classes and the counted-loop range fact; passes consume the facts. More work, no runtime cost, no duplicated code, and the facts serve later passes. Chosen by the user, who also asked that this use the SSA values so unrelated same-named locals stop mattering.
3. **Hoist only what the first iteration surely reads.** Simple, but day 3's `if (i == j) continue` precedes every field read, so it would not apply.

## Decisions

User, 2026-12-07:
- Option 2 (static proof), built on the SSA values so unrelated same-named locals never matter.
- The analysis knows instances and their class; no inheritance, so a class is type information.
- Unknown code is contained to what it can reach, and closures and functions are followed rather than given up on; uncalled code counts for nothing.
- Parameters stay unknown except where the user annotated them.

Mine (to check while reading):
- Table literals count as instances; a computed-key write writes every field.
- One level of field hoisting only; a field's own value is never proved an instance.
- `this` is an instance of its method's class.
- Done for goal 5 is measured, a remaining gap reported rather than required closed.
- Class-name parameter annotations are future work, not part of this design.

## Design

### 1. Value kinds (analysis)

Today a value's points-to set (`BodyEvaluation::pts`, `summaries.cpp`) lists objects only; constants and arithmetic give an empty set, so "{@Point}" cannot rule out none.

- Add to each abstract value two flags: `mayBeNone`, `mayBePlain` (number, string, bool, function, handle). Sources: `Op::Const` sets the flag its constant needs; `Op::Pure` sets `mayBePlain`; a native's result follows `NativeFacts` (a native returning a fresh list or table is an object site, anything else plain-or-none unless its facts say otherwise); `Op::Unknown` is top (every object it can reach, both flags).
- Parameters: top, except
  - a parameter with a type annotation: the call converts or stops the script (checked 2026-12-07: `f(none)` for `board: [[int]]` stops with "cannot convert none to [[int]]"), so inside the function it is that kind and never none. Element facts from the annotation only as far as the conversion checks them (the builder confirms how deep it checks);
  - `this` in a method: an instance of that method's class (no inheritance; `x.m()` reaches only methods named m, each its own class's).
- Flags flow wherever objects flow: through phis, stores into fields and list entries (`t.*` holds the join of everything stored into it, including none), field reads, returns and call summaries.
- A list or table read of a key that may be absent adds `mayBeNone`, except under goal 2's fact. A field read always may be none (the field may not be set yet).

### 1b. Closures and unknown code

Today a closure, a nested fun, `this` or a call not followed marks a body unknown (`ssa.cpp` markUnknown, `summaries.cpp` unknownCall) and its summary writes `?`: anything at all. Day 3 shows the cost: `Square.init` hands a comparator to `sort`, and nothing ever calls `Square.init`, yet `?` would stop every fact.

- **Reachability.** Only functions and closures reachable from the script's top level (and the imported modules' top levels) through calls, methods and natives that call their arguments contribute effects. Uncalled code contributes nothing.
- **Closures as functions.** An anonymous function is a body of its own with a summary. Its captured variables are parameters of a kind (what it reads and writes through them is in its summary, the enclosing body binds them). A native that calls a function argument (`sort`'s comparator, the list-method natives that take one; from `NativeFacts`) runs that function's summary at the call. A closure stored somewhere and called later is called wherever a call can reach it (calls of an unknown callee go to every closure that escapes into a value, as methods by name do today).
- **Containment.** What still cannot be followed (a runtime-built name, a native with no facts that calls back) taints only what it can reach: the objects handed to it, the globals it can read, and everything reachable from those through fields. A local that no closure captures and nothing unknown can reach keeps its facts.

### 1c. Tables are instances

In the VM a table literal and a class instance are the same object (`ObjInstance`), and `x["f"] = v` writes the field `x.f` reads. So:

- A table-literal site counts as an instance (class: none, kind table). A list site does not.
- A write with a key not known at compile time (`y[k] = v`, k not a constant string) writes every field of every object y may be. So does a native that sets keys, per its facts. At O2 (no analysis), FieldReuse counts any such write as a write of f.

### 2. Classes of sites

`construct()` (`ssa.cpp`) already makes one site per `ClassName(...)` call expression. Record the class name with the site, carried into `ProgramEffects::Heap` (sites renamed by `holderOf` keep their class). A site of a literal list or table has no class (kind list or table). A value whose objects are all class or table sites and whose flags are both clear is *surely an instance*; its classes are the classes of its sites (a table site counts as its own class: a field write through a value that may be a table reaches that table's fields only).

### 3. Counted-loop range fact

For `for (var i = 0; i < B; i++)` where B is `len(t)` or a hidden `@lenN` LengthHoisting declared as `len(t)` right before the loop (in the analysis, before rewrites: the source `len(t)`), and in the body i is never assigned and t is the same value with no push, insert, pop, removeAt or other length change reachable (effects summaries of calls included): inside the body, `t[i]` reads an element. Its value is the join of what is stored into `t.*`, without the "absent key" none. This is a fact about that read expression, not about i in general.

### 4. Facts on the AST

The analysis marks the facts on the expressions they are about, so they survive later rewrites (a moved expression keeps its marks; a new expression has none, so no fact):

- on a field read `Get` (`x.f`): `objectSurelyInstance` and the set of classes of x;
- on an element read `IndexGet`: `elementInRange` (goal 2);
- what each loop and each statement may write, as (class or `*`, field) pairs: enough for both passes to check "nothing here writes f of a class x may be". Calls contribute their summaries' writes, mapped to classes through the sites.

Marks for a module go through the same index matching as `inferredConst` (by top-level statement index, then by a fixed walk order of expressions inside it); a module that does not line up gets no marks. When the analysis is refused or off (below O3), nothing is marked and the field hoisting pass does nothing.

### 5. FieldHoisting pass (O3)

Runs after RowHoisting (so `@lenN` and existing `@row` locals are in place). For each loop, outermost first:

- Candidate: a `Get` `x.f` in the loop, x a name whose value is the same on every iteration of the loop. Either x is not assigned in the loop, or x is a `const` declared in the loop body from an expression that is itself loop-invariant (`const p1 = points[i]` in the j loop: `points` and `i` are not assigned in it). The second case also hoists that declaration's expression (`points[i]`) as a hidden local, when the element read is safe to move: `elementInRange`, or the read cannot fail anyway (int key on a list, as RowHoisting's rule).
- The `Get` is marked `objectSurelyInstance`.
- No write in the loop (marks of section 4, calls included) can reach field f of any class x may be. A field write through an object whose class is unknown counts as writing f of every class.
- Then `var @fieldN = x.f` goes right before the loop (in the block that already holds hidden declarations, as RowHoisting does), and every such `x.f` in the loop reads `@fieldN`.
- Order of failure: none can fail (instance proven, no metamethods), so moving the read changes nothing observable.

Worked example (day 3, j loop, after LengthHoisting and this pass):

```
{
    var @len1 = len(points)
    var @row0 = points[i]
    var @field0 = @row0.x
    var @field1 = @row0.y
    for (var j = 0; j < @len1; j++)
    {
        if (i == j)
            continue

        const p1 = @row0
        const p2 = points[j]
        const dx = p2.x - @field0
        ...
        const x4 = @field0 - dy
        const y4 = @field1 + dx
    }
}
```

### 6. FieldReuse pass (O2 and up)

Within one block, statement by statement:

- A read `x.f` (x a local name) seen while walking, then a later read of `x.f` with x not assigned between, and nothing between that can write field f of a class x may be.
- Without the analysis's marks (O2), "nothing between" means no call to script code, no field write named f, no `x.f` compound assignment; with marks (O3), writes are judged by class.
- The first read must be the first thing its statement evaluates, or follow only reads that cannot fail or run code (names, numbers, arithmetic of those). Then `var @fieldN = x.f` goes right before that statement and both reads use `@fieldN`. Otherwise the pass leaves the pair alone.
- Only when it saves something: two or more reads (the memory note from 2026-11-02 found a single repeat inside `a and b` gains nothing; the measured day 3 case has two reads per field across statements).

Example: `const dx = p2.x - p1.x` ... `const x3 = p2.x - dy` becomes `var @field2 = p2.x`, `const dx = @field2 - p1.x`, ..., `const x3 = @field2 - dy`.

## Testing (what must hold)

- Unit tests per fact: value kinds (none from a const, from a past-the-end read, through a phi and a list store), class of site, counted-loop fact accepted and refused (i assigned in the body, push in the body, push in a called function, `while` loop).
- Pass tests in the style of `test/pgcompiler/unit/test_ast_passes.cc` (`expectPrints`): hoisted and not hoisted cases, including the refusals that keep meaning: a field written in the loop, a field written by a called function, a list that may hold none, a read under a branch the first iteration skips, a metamethod in the program, same-named unrelated locals (must hoist).
- Closures: a comparator passed to `sort` that writes nothing keeps the facts; one that writes a field of the list's elements removes them; an uncalled function with a closure changes nothing; a closure capturing the list and stored in a global taints it.
- day 3 part 2: same output at O0, O2 and O3; instruction count close to 1.99 G on `full`. The plan ends with this measurement: a gap that remains is investigated and reported (cause, size), closing it is not required for done.
- test_compiler, test_aot and test_chronicle pass; Chronicle rules output unchanged (rulecheck byte-identical as in earlier passes).

## Left to the builder

- Exact data structures for the flags and the class of a site; how marks are stored on AST nodes.
- The fixed walk order used to match expression marks in modules.
- Names of the passes and their files (proposed: `field_hoisting.{h,cpp}`, `field_reuse.{h,cpp}` in `ast/pass/`).
- Whether FieldReuse shares code with RowHoisting's `readOnce` / `readOnceIf`.
- Logging (`Hoisted N field reads`) and the `factsAbout` cache keys, as the neighbouring passes do.

## Results

### Open problems

- **ChronicleRules compile +14%**: 0.71 s (base, 0.68-0.76) -> 0.81 s (0.78-0.82), 5.86 -> 6.70 G instructions (it was 0.86 s, 6.78 G, before the final fixes). Out of the 0.84 G: the analysis grown by Tasks 1-4 about 0.33 G, the marks about 0.37 G (findMarks and markParse about 0.17 G; the marks are in the module cache's key, so `lib` is compiled 6 times instead of 5, its marks differing between programs), the field passes 0.135 G. The +10% hoped for is not reached; what is left is the analysis itself and the cache key.
- **ChronicleSolver start-up +12%**: 1.95 s (base) -> 2.2 s (compiling solver.pg at O3, before the beam's first line); it was 9.4 s before the held-values worklist. The beam run whole: 27.5 s (base 26-27 s).
- **Goal 5 reached up to compile time**: day 3 `full` 1.996 G against the hand version's 1.992 G (base compiler) / 1.997 G (head compiler). The 0.004 G left is the analysis's compile of this file (55.1 M instructions with `-c`, base 50.2 M).

Measured 2026-12-07 at d93d06e9 against the plan's base f6c1b7f8 (Release builds, same CMake options); the first measures at d9ed121a.

### Day 3 part 2 (`full` only, O3, `perf stat -e instructions`)

| Stage | Instructions |
|---|---|
| as written, base compiler | 2.696 G |
| after FieldHoisting (Task 7) | 2.234 G |
| after FieldReuse (Task 8) | 2.1145 G |
| measured again at d9ed121a | 2.115 G (same, rounded) |
| the dead declaration dropped (d93d06e9) | 1.996 G (-26.0%) |
| hand version (fields hoisted above the j loop, `p2.x`/`p2.y` read once), base / head | 1.992 / 1.997 G |

- `-i`: `Hoisted 4 len() reads`, `Hoisted 1 row reads`, `Hoisted 2 field reads`, `Dropped 1 declarations no longer read`, `Reused 3 field reads`. At `-O2`: 0 hoisted, 0 reused (ruling 10).
- Same output at `-O0`, `-O2`, `-O3` (the `full` copy, which prints 1968, and the whole part2.pg).

### The gap to the hand version (was 0.123 G, now 0.004 G)

- At d9ed121a the inner loop after the passes was the hand version's, decoded instruction for instruction, plus one: the declaration `const p1 = @row0` that RowHoisting leaves and that nothing reads once FieldHoisting has taken `p1.x` and `p1.y`. An unfused `OP_Get_Local` copying an instance (count up) and one more slot in each `PopN` (count down), on each of the 2.34 M pair iterations (1529 points): about 0.117 G (the hand version plus `const q1 = p1` cost 2.117 G; with a number, `const q1 = ax`, 2.082 G).
- FieldHoisting now drops it: a declaration of a base given a hidden local, which nothing after it in its block reads or assigns (a function it defines included), declared once in the loop, no closure assigning it, with no type to convert to. Reading a local cannot fail.
- The rest is compile: the analysis costs 55.1 M instructions on this file instead of 50.2 M (`-c`); the hand version's loop code is the same under both compilers.

### Chronicle

- Rules unchanged: rulecheck byte-identical (`cmp`), beam the same (`diff` without the first line: 102 of 266 tasks, 25 s of beam) between the base build and head, on the same rules (unchanged between f6c1b7f8 and head). The base outputs were rebuilt from a `git archive f6c1b7f8` build (ruling 9); they match the Task 0 files that remained.
- ChronicleRules compile and ChronicleSolver start-up: see Open problems. The start-up's 9.4 s were the copy fixpoint of `findHeldValues` (64% `heldInSlot`: every round walked every copy, 213 436 of them for 1 665 values copied, each read scanning every field of each parent object). It is a worklist now: each copy once by what it copies, indexed by the slots it reads, only what a slot grew by handed on; the same result (compared with the old loop on the suites, the rules and the solver while it was built).
- Fields on the rules (each program compiled by PgCompilerBootstrap with `-i`, without the host's natives): 0 hoisted, 1 reused (town).

### Suites (release)

test_compiler 1095 passed, test_aot 29 passed, test_chronicle 764 passed (2 min 15 s).

### Rulings that changed the design

- Ruling 9: the Task 0 rules baseline was lost; rebuilt from the base commit, built apart.
- Ruling 10: FieldReuse needs the analysis's instance mark on the first read, so it is O3-only in effect (not "O2 and up"): at O2 nothing tells a script instance from a component's proxy, whose getter may make a new table at each read and whose setter may send events.
- Rulings 12-14: a write into an object the analysis does not know (a possible proxy) may run listeners: both passes take an unmarked Set/IndexSet, or a native's write into a table of unknown class, as a write of anything; for the new facts (held kinds, in-range reads) such a write counts like unknown code on escaped objects. The older decisions keep their assumption that natives see only what they are handed (a wider gap, left to the user).
