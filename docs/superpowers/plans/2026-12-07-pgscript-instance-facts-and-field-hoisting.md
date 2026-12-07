# Instance Facts, Field Hoisting and Field-Read Reuse Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The O3 analysis proves which values are surely instances (and of which class), and two AST passes use it: FieldHoisting reads `x.f` once before a loop, FieldReuse reads a repeated `x.f` once.

**Architecture:** The SSA effects analysis (`src/Engine/Compiler/ast/analysis/`, `src/Engine/Compiler/ast/pass/effects.*`) gains none/plain pseudo-locations, site kinds with classes, followed closures, contained unknown code and one range fact. `ProgramConstsPass` writes the facts as marks on AST expressions; FieldHoisting and FieldReuse read the marks after every other rewrite has run. A missing mark always means "nothing known".

**Tech Stack:** C++17, the engine's AST (`src/Engine/Interpreter/expression.h`, `statement.h`), GoogleTest (`test_compiler`), PgScript CLI (`release/PgCompilerBootstrap`), Writer figures (`tools/writer/lib/flow.pg`).

**Spec:** `/docs/superpowers/specs/2026-12-07-pgscript-instance-facts-and-field-hoisting-design.md` (read it first; this plan argues from it).

## Global Constraints

- Code comments ASCII only (no em dash, arrows, multiplication sign); the voice of the neighbouring passes.
- Never `git stash`, `git checkout -- <file>` or reset: another session may edit this tree. Commit only the files a task lists. No `Co-Authored-By` line in commits.
- Build in `/home/corse/Documents/PgEngine/release` with `make -j4 <target>` (never bare `-j`). Run test_chronicle from `/release`.
- O3 may refuse; it may never change what a program computes: same output, same error, same place.
- A program naming a metamethod (`ast::namesMetamethod`) gets no field hoisting and no reuse.
- Field read semantics: `instance.missing` is none; `none.x` or any non-instance stops the script ("Only instances have properties."). A table literal is an instance.
- A hidden local counts against `kMaxLocalSlots`; names start with `@` (`@fieldN`), as `@row`/`@len`.
- Existing analysis decisions must not change: every test in `test/pgcompiler/unit/test_effects.cc` and `test_constexpr.cc` passes unchanged, and Chronicle's rulecheck is byte-identical (Task 9).

## Review Focus

1. **A field write the class split misses.** `y[k] = v` with a computed k, or a native that sets keys, writes every field of y's objects: a hoist past it would read a stale value. Test: Task 7 `KeepsAReadAComputedKeyWrites`.
2. **A closure that writes a captured local.** `var p = a; f = fun() { p = b }` then `p.x` in a loop calling `f`: p is not loop-invariant. Test: Task 3 `ACapturedLocalAssignedInAClosureIsUnknownAfter` and Task 7 `KeepsAReadOfALocalAClosureAssigns`.
3. **The first iteration that skips the read.** `if (i == j) continue` before `p1.x`, on a list holding none: hoisting must not stop the script. Test: Task 7 `KeepsAReadWhenTheListMayHoldNone`.
4. **Inlined copies lose their marks.** FunctionInlining's `copyOf` rebuilds nodes without marks: the copies must be left alone, not crash or hoist. Test: Task 7 `LeavesAnInlinedCopyAlone`.
5. **A module parsed twice.** Marks are copied to a module's own parse by walk order; a module that does not line up gets none. Test: Task 6 `AModuleThatDoesNotLineUpGetsNoMarks`.

---

## Worked example

Carried through every task: a small version of day 3's loop, kept as the string `kPairs` in `test/pgcompiler/unit/test_effects.cc` (Tasks 1-6) and again in `test/pgcompiler/unit/test_field_passes.cc` (Tasks 7-8).

```
class Point
{
    init(x, y)
    {
        this.x = x
        this.y = y
    }
}

fun make(n)
{
    var points = []
    for (var i = 0; i < n; i++)
        points.push(Point(i, i * 2))
    return points
}

class Other
{
    init() { var points = [1] ; sort(points, fun(a, b) { return a < b }) }
}

var res = 0
for (var round : [1, 2])
{
    var points = make(4)
    for (var i = 0; i < len(points); i++)
    {
        for (var j = 0; j < len(points); j++)
        {
            if (i == j)
                continue
            const p1 = points[i]
            const p2 = points[j]
            res += p2.x - p1.x + p2.x * p1.y
        }
    }
}
__dprint(res)
```

What each stage knows about `p1` (the `const p1 = points[i]` value):

| After | p1 may be | Surely an instance |
|---|---|---|
| today | `{@make.points.*}`, none not tracked | not answerable |
| Task 1 | `{@Point, none}` (an absent key reads none) | no |
| Task 2 | `{@Point (class Point), none}` | no |
| Task 3 | same; `Other.init`'s comparator no longer writes `?` | no |
| Task 5 | `{@Point (class Point)}`: `i < len(points)` | yes |
| Task 6 | the `Get` nodes `p1.x`, `p1.y` carry `instanceClasses = {Point}` | yes |
| Task 7 | `@field0 = @row0.x` and `@field1 = @row0.y` before the j loop | |
| Task 8 | `p2.x` read once into `@field2` | |

Output stays `__dprint` of the same number at O0, O2 and O3.

---

### Task 0: Figures and the rules baseline

**Files:** Create `docs/superpowers/plans/figures/instance-facts/figures.pg` (the pattern of `figures/typed-natives-phase3/figures.pg`: `draw(name, flow)` writing `<name>.svg` with `FIGURE_CSS` inline). One figure per task, on what it builds:

| Figure | Shows |
|---|---|
| `value-kinds` | a constant -> `plain`, `none` -> `none`, `t[i]` -> `t.*` plus `none`, a phi joining them, `t.push(none)` -> edge `t.* -> none` |
| `sites` | `Point(i, j)` -> site `@4 (Instance, Point)` -> stored once -> named `g:points.*`, class kept |
| `closures` | `sort(t, fun(a, b) ...)` -> native calls argument 1 with entries of argument 0 -> the closure's summary applied |
| `containment` | objects reached from globals and unknown calls (escaped) vs a local list never handed out (kept) |
| `range` | `for (i = 0; i < len(t); i++)` + no length change -> `t[i]` without `none` |
| `marks` | analysis values -> marks on `Get`, `IndexGet`, `Set`, `IndexSet`, `CallExpression`; a module matched by walk order |
| `hoisting` | the decision for one `x.f`: invariant? instance? any write reaching (class, f)? -> hoist or keep |
| `reuse` | two reads, what closes the pair, `var @fieldN` before the first statement |
| `measure` | the three instruction counts (2.70, 2.40, 1.99 G) as a bar chart (`charts.pg`) beside the measured result |

- [ ] **Step 1: Figures.** Run `release/PgCompilerBootstrap docs/superpowers/plans/figures/instance-facts/figures.pg`: prints `wrote ...` for each. The `measure` chart gets its measured bar in Task 9.
- [ ] **Step 2: Rules baseline, before any code changes.** With `S=/tmp/claude-1000/instance-facts` (any scratch dir):

```bash
mkdir -p $S && cd /home/corse/Documents/PgEngine && make -C release -j4 ChronicleSolver ChronicleRules
rm -rf $S/rules-base && cp -r examples/Chronicle/rules $S/rules-base
CHRONICLE_SOLVER_CACHE=0 release/ChronicleSolver $S/rules-base examples/Chronicle/solver/rulecheck.pg $S/rulecheck-base.txt
CHRONICLE_SOLVER_CACHE=0 release/ChronicleSolver $S/rules-base examples/Chronicle/solver/solver.pg beam width=2 lives=1 threads=0 report=$S/beam-base.txt
```

  Expected: both exit 0. Task 9 runs the same into `-on` files.
- [ ] **Step 3: Commit** the figures: `PgScript: figures for the instance facts plan`

---

### Task 1: None and plain values in the points-to sets

![value kinds](figures/instance-facts/value-kinds.svg)

**How it's built:**
- Two pseudo-roots in `Locations`: `none` and `plain` (number, string, bool, function, handle). They are values, never objects: no child, never written, never reached through.
- `BodyEvaluation::value` gives them to constants, arithmetic and plain native results; a field read and a list read add `none`.
- They flow like objects through phis, edges and summaries, so `t.*` holds none when none is stored.
- Everything that treats a location as an object skips them.

**Files:**
- Modify: `src/Engine/Compiler/ast/analysis/locations.h`, `locations.cpp`
- Modify: `src/Engine/Compiler/ast/analysis/summaries.cpp` (`BodyEvaluation::value`, `childOf`, `normalize`, `effects`, `unknownResult`)
- Modify: `src/Engine/Compiler/ast/pass/effects.cpp` (heap resolution, regions, reachability, `onlyMakes`, `objectsOf`, `writtenTexts`)
- Test: `test/pgcompiler/unit/test_effects.cc`

**Interfaces:**
- Produces:

```cpp
// locations.h
enum class RootKind : uint8_t { Global, Input, Param, Site, Unknown, None, Plain };

class Locations
{
public:
    LocId noneValue();   // "none": a value, no object
    LocId plainValue();  // "plain": a number, string, bool, function or handle; no object
    bool isValueOnly(LocId l) const;  // none or plain: no field, never written, reaches nothing
    // child(noneValue() or plainValue(), key) is not called: callers skip isValueOnly first
};
```

- `ProgramEffects` (effects.h), for tests and Task 6:

```cpp
// The texts of what a value of a top-level statement or function may be, sorted ("none", "plain", "@3",
// "g:t.*"), as the evaluator found them (locations, not resolved objects)
std::vector<std::string> valueTexts(const analysis::BodyIR& body, analysis::ValueId v) const;
```

  `valueTexts` needs each body's per-value sets kept: `Summary` gains `std::vector<std::vector<LocId>> valueLocs;` (by ValueId, filled by `Evaluator::evaluate`, not part of `digest`).

**Rules (values from the spec):**
- `Op::Const`: `noneValue()` when its text is `none`, else `plainValue()`.
- `Op::Pure`: `plainValue()`.
- `Op::Field` (any key): the children as today plus `noneValue()` (a field may be unset, a key absent). Task 5 removes it for an in-range list read.
- `Op::Native` by `Returns`: `Fresh` without `makesTable` gives `plainValue()`; `FieldOrDefault` adds `noneValue()`; `Unknown` stays `unknownResult`.
- `Locations::unknown()` (`?`) stands for anything, none and plain included: a set holding `?` is never surely an instance.
- A store `base[key] = v` skips every base location that `isValueOnly`; an edge's value may be value-only (that is how `t.*` learns it may hold none).

- [ ] **Red:** in `test_effects.cc` add, using `Analyzed` and `ProgramEffects::bodyOf(statement)`:
  - `ValueKinds.AConstantIsPlainOrNone`: `var a = 1` and `var b = none` at top level; `valueTexts` of each defined value is `{"plain"}` and `{"none"}`.
  - `ValueKinds.AListReadMayBeNone`: `var t = [1, 2]\nvar x = t[0]`; `valueTexts(x)` contains `"none"` and `"plain"` (Task 1 keeps `t.*` as a location: the texts are `{"@0.*", "none"}` before resolution; assert `"none"` is in, and that `regionsOf("t")` does not contain `"none"`).
  - `ValueKinds.NoneStoredIsHeld`: `var t = []\nt.push(none)\nvar x = t[0]`; `writtenTexts` of the push statement does not contain `"none"`.
  - `ValueKinds.OnlyNoneAndPlainAreValueOnly`: on a fresh `Locations`, `isValueOnly(noneValue())`, `isValueOnly(plainValue())`, and not `isValueOnly(global("g"))`. (The existing `ProgramEffects` tests, run unchanged, are the check that old decisions hold.)
  Run `make -j4 test_compiler && ./test_compiler --gtest_filter='ValueKinds.*'`: fails to compile (`noneValue` undefined).
- [ ] **Green:** implement; `./test_compiler --gtest_filter='ValueKinds.*:ProgramEffects.*:Constexpr*:Effects*'` all pass, the existing ones unchanged.
- [ ] **Commit:** `PgScript: the analysis tells none and plain values from objects`

---

### Task 2: Site kinds and the class of an instance

![sites](figures/instance-facts/sites.svg)

**How it's built:**
- Every site says what made it: a list literal, a table literal (`List::braceForm`), a class call (`construct`, with its class), a native (`siteOf` in summaries: kind `Native`, a list or table not known).
- The heap keeps the site behind each object, so a site renamed by `holderOf` (`@4` becoming `g:points.*`) keeps its class.

**Files:**
- Modify: `src/Engine/Compiler/ast/analysis/locations.h`, `locations.cpp`
- Modify: `src/Engine/Compiler/ast/analysis/ssa.cpp` (`newSite`, `literal`, `construct`)
- Modify: `src/Engine/Compiler/ast/analysis/summaries.cpp` (`siteOf`)
- Modify: `src/Engine/Compiler/ast/pass/effects.h`, `effects.cpp` (Heap, `findHolders`, `objectNamed`)
- Test: `test/pgcompiler/unit/test_effects.cc`

**Interfaces:**
- Consumes: Task 1's `isValueOnly`.
- Produces:

```cpp
// locations.h
enum class SiteKind : uint8_t { List, Table, Instance, Native, Closure };  // Closure: Task 3

LocId site(const void* node, SiteKind kind, const std::string& className = "");  // the old site(node) stays for callers that do not know: kind Native
SiteKind siteKind(LocId site) const;
const std::string& siteClass(LocId site) const;  // "" unless Instance

// effects.h, ProgramEffects
struct ObjectKinds
{
    bool surelyInstance = false;          // every object an Instance or a Table site, no none, no plain, no ?, no input, no param
    std::set<std::string> classes;        // the classes of the Instance sites; a Table site adds "{}"
};
ObjectKinds kindsOf(const analysis::BodyIR& body, analysis::ValueId v) const;  // resolved through the heap
```

  `"{}"` is the class name a table literal counts as (spec 1c: a write through a value that may be a table reaches that table's fields only, which `"{}"` keeps apart from every class).

- [ ] **Red:** add `SiteKinds.AClassCallIsAnInstanceOfItsClass` (`class P { init() { this.x = 1 } }\nvar p = P()\nvar q = p`: `kindsOf(q).classes == {"P"}` and `surelyInstance`), `SiteKinds.ATableLiteralIsAnInstance` (`var t = {a: 1}`: classes `{"{}"}`, surely), `SiteKinds.AListIsNoInstance` (`var l = [1]`: surely false), `SiteKinds.AnElementKeepsItsClassThroughAFunction` (the worked example's `make`, `var points = make(4)\nvar p = points[0]`: classes `{"Point"}`, surely false: may be none), `SiteKinds.AParameterIsNotKnown` (`fun f(a) { var b = a }`: `kindsOf` on the function's body for b: surely false, classes empty). Run: fails to compile.
- [ ] **Green:** implement; `--gtest_filter='SiteKinds.*:ValueKinds.*:ProgramEffects.*'` pass.
- [ ] **Commit:** `PgScript: the analysis knows what made each object and of which class`

---

### Task 3: Closures followed

![closures](figures/instance-facts/closures.svg)

**How it's built:**
- An `AnonymousFunction` (and a nested `FunctionStatement`) is a body of its own, built by a new `buildClosure`, summed up like a function. Its value is a `SiteKind::Closure` site; `ProgramEffects` maps that site to the closure's summary.
- What it captures: each outer local it reads is a parameter after its own (`#n`, n = arity + capture index); at the site, the captured values are the join of every value the outer body gives that local (flow-insensitive). An outer local the closure assigns becomes `Op::Unknown` in the outer body after the closure is made (its value may change at any call).
- A call of a value (`Op::Call` with no callee name, or a local holding closures): the summaries of every closure site its callee value may be, arguments substituted; if the callee may be anything else too, also the contained unknown call of Task 4.
- A native that calls an argument (`native_spec.h` `Param::calls`, `CallContract`): a new `NativeFacts::callsArgument(name, index)` and `NativeFacts::callArgumentsOf(name, index)` say which argument is called and with what (elements of argument 0 for `sort`'s comparator). The call applies the closure's summary with those arguments, then the native's own effects.
- `markUnknown` stays for `DPrintStatement` and `This` outside a method only. A `ClassStatement` below the top level stays refused (`classBelow`).

**Files:**
- Modify: `src/Engine/Compiler/ast/analysis/ssa.h`, `ssa.cpp` (AnonymousFunction and nested FunctionStatement cases at the `markUnknown` call sites, a `Capture` list per closure, `buildClosure`)
- Modify: `src/Engine/Compiler/ast/analysis/native_facts.h`, `native_facts.cpp` (`callsArgument`, `callArgumentsOf`; `kindOfShape` keeps returning `None` for them, the call is handled by the new path)
- Modify: `src/Engine/Compiler/ast/analysis/summaries.cpp` (`value` and `effects` for value calls and argument-calling natives)
- Modify: `src/Engine/Compiler/ast/pass/effects.h`, `effects.cpp` (`buildBodies` collects closure bodies; `summarize` orders them with functions; `whyNotFollowed` no longer refuses an anonymous function handed to a call: a named function or class used as a value still refuses)
- Test: `test/pgcompiler/unit/test_effects.cc`

**Interfaces:**
- Consumes: Task 2's `SiteKind::Closure`.
- Produces:

```cpp
// ssa.h
struct Capture { std::string name; ValueId outer; };  // an outer local the closure reads, its value where the closure is made
BodyIR buildClosure(const AnonymousFunction& f, const std::vector<std::string>& captured, Locations& locs,
                    const std::function<bool(const std::string&)>& isNotDefined, const NativeFacts& natives,
                    const ClassModel* classes, const TypedNames* typedGlobals = nullptr);
// BodyIR gains: std::vector<std::pair<LocId, const AnonymousFunction*>> closures;  // the closure sites it makes
// BodyIR::unknown keeps its meaning, without closures and nested funs in it

// native_facts.h
bool callsArgument(const std::string& name, size_t argument) const;
// What the called argument is given, as argument indexes of the native's own call and whether each is
// an entry of it ("elements of argument 0" for sort); empty when callsArgument is false
std::vector<std::pair<size_t, bool>> callArgumentsOf(const std::string& name, size_t argument) const;
```

- [ ] **Red:** add
  - `Closures.ASortComparatorThatOnlyReadsKeepsConsts`: `var t = [3, 1]\nconst k = {a: 1}\nfun f() { sort(t, fun(a, b) { return a < b }) }\nvar u = k`: `p.inferred("u")` stays true (today the closure in `f` makes every var unproved).
  - `Closures.AClosureWritingAFieldIsSeen`: `var t = {a: 1}\nfun f() { var g = fun() { t.a = 2 }\ng() }\nf()`: `writtenTexts` of `f()` contains `"g:t.a"`.
  - `Closures.ACapturedLocalAssignedInAClosureIsUnknownAfter`: `fun f(x) { var p = {a: 1}\nvar g = fun() { p = x }\ng()\nvar q = p }`: `kindsOf(q).surelyInstance` false.
  - `Closures.AComparatorWritingAnElementTaintsIt`: `var t = [{a: 1}]\nsort(t, fun(a, b) { a.a = 2\nreturn true })`: `writtenTexts` of the sort statement contains a location ending `.a` under `g:t`.
  - `Closures.WorkedExampleIsUsable`: the worked example source: `p.usable` true.
  Run: fail.
- [ ] **Green:** implement; `--gtest_filter='Closures.*:SiteKinds.*:ValueKinds.*:ProgramEffects.*:Constexpr*'` pass. Then the whole `./test_compiler`.
- [ ] **Commit:** `PgScript: the analysis follows closures and natives that call them`

---

### Task 4: Unknown code reaches only what escaped

![containment](figures/instance-facts/containment.svg)

**How it's built:**
- `?` keeps standing for "any object", but the heap resolves it to the **escaped** objects only: what a global may reach (`heap.regions`), what was handed to an unknown call (its operands' `.*`, already written by `unknownCall`), what is stored in `?` (`heap.anywhere`), inputs, and the objects reachable from those. A site that never escapes is not in it.
- A closure that escapes (stored in a global, handed to an unknown call, returned to the host) makes its captured objects escaped.
- Every function stays a writer (a host may call it by name), but what it writes is resolved the same way: through its parameters only what a call hands it, through `?` only escaped objects.
- Spec 1b's user rule: a local no closure captures and no unknown code can reach keeps its facts.

**Files:**
- Modify: `src/Engine/Compiler/ast/pass/effects.h`, `effects.cpp` (a `heap.escaped` ObjectSet computed after `resolveEdges` and `findRegions`, used by `objectsOf`, `written`, `settleConsts`' `writeAnything`, `onlyMakes`)
- Test: `test/pgcompiler/unit/test_effects.cc`

**Interfaces:**
- Consumes: Task 3's closure sites and summaries.
- Produces: `ObjectSet ProgramEffects::Heap::escaped;` and the rule used by Task 6: an object in `escaped` is written by any `?` write.

- [ ] **Red:** add
  - `Containment.ALocalListNoUnknownReachesKeepsItsFacts`: `fun g(f) { f() }\nvar t = 0\nfor (var r : [1]) { var l = [{a: 1}]\nvar e = l[0]\ng(t) }`: inside the for body, `kindsOf(e).classes == {"{}"}` and a `?` write from `g` does not reach `l` (assert `writtenTexts` of the for statement has no location under the site of `l`).
  - `Containment.AListHandedToUnknownCodeIsReached`: same with `g(l)`: the for statement writes under `l`'s site.
  - `Containment.AGlobalIsReached`: `var t = [{a: 1}]\nfun h(f) { f() }\nh(0)`: `writtenTexts` of `h(0)` contains a location under `g:t`.
  - `Containment.ExistingRefusalsUnchanged`: `var x = {a: 1}\nvar f = none\nf()` keeps `inferred("x")` false (x is a global: escaped).
  Run: fail.
- [ ] **Green:** implement; whole `./test_compiler` passes.
- [ ] **Commit:** `PgScript: code the analysis cannot follow reaches only what escaped`

---

### Task 5: The counted-loop range fact

![range](figures/instance-facts/range.svg)

**How it's built:**
- In `Builder::loop` for a `ForStatement` only: the initializer declares i to the constant 0; the condition is `i < B` with B either `len(t)` (an `Op::Native` named `len` or `__len` of one argument) or a local whose value is such a node; the increment is `i++`, `++i` or `i += 1`; the body never assigns i or t (`assignedIn`), and no call or native in the body may change t's length (`push`, `insert`, `pop`, `removeAt`, a listWriter native, a call whose summary writes `t.*` or `?` where t escaped).
- The length check needs summaries, so the builder only records the candidate: `Node::inRangeOf = t's ValueId` on each `Op::Field` node with key `AnyKey` whose base is t and whose index operand is i (the read `t[i]` inside the body). The evaluator (summaries.cpp) drops the candidate when a write in the loop reaches `t.*`, and else leaves `noneValue()` out of that read.

**Files:**
- Modify: `src/Engine/Compiler/ast/analysis/ssa.h` (`Node` gains `ValueId inRangeOf = NoValue; uint32_t loopId = 0;`, `constexpr ValueId NoValue = 0xFFFFFFFFu;`), `ssa.cpp` (`loop`, the IndexGet case)
- Modify: `src/Engine/Compiler/ast/analysis/summaries.cpp` (`value` for `Op::Field`)
- Test: `test/pgcompiler/unit/test_effects.cc`

**Interfaces:**
- Consumes: Task 1's none rule.
- Produces: `kindsOf` on such a read is surely an instance when its elements are (used by Task 6 for `IndexGet::inRange`).

- [ ] **Red:** add `RangeFact.ACountedLoopReadIsAnElement` (worked example: `kindsOf(p1)` surely, classes `{"Point"}`), `RangeFact.TheHoistedLengthCounts` (the bound as `var n = len(points)` before the loop: same), and refusals, each surely false: `RangeFact.APushInTheBodyDrops` (`points.push(Point(0, 0))` in the body), `RangeFact.APushInACalledFunctionDrops` (`fun add(l) { l.push(Point(0, 0)) }` called with points), `RangeFact.AnIndexAssignedInTheBodyDrops` (`i += 1` in the body), `RangeFact.AWhileLoopHasNone`, `RangeFact.AStartOtherThanZeroHasNone` (`var i = 1`: none is still impossible but the plan keeps one shape: assert surely false). Run: fail.
- [ ] **Green:** implement; whole `./test_compiler` passes.
- [ ] **Commit:** `PgScript: a counted loop's t[i] is an element of t`

---

### Task 6: The facts marked on the AST

![marks](figures/instance-facts/marks.svg)

**How it's built:**
- `ProgramConstsPass::runPass`, after the joins, walks each analyzed body's expressions (`BodyIR::valueOf`) and marks the nodes below. For a module's own parse it walks the analyzed file and the module's statements in step (`eachExpr`, same order, kinds compared node by node); one mismatch drops every mark of that file.
- Marks (all default to "nothing known"):

| Node | Mark | Set when |
|---|---|---|
| `Get` (`x.f`) | `instanceClasses` | `kindsOf(x)` is surely an instance: its classes |
| `IndexGet` (`t[i]`) | `inRange` | Task 5's fact held for this read |
| `Set` (`x.f = v`) | `targetClasses` | the classes of x's objects (surely or not; `nullptr` when x may be `?`, an input or a param) |
| `IndexSet` (`y[k] = v`) | `targetClasses` | same; k not a constant string means every field |
| `CallExpression` | `fieldWrites` | the (class, field) pairs its summary writes, `"*"` field for any; `nullptr` = may write anything |

- Field write pairs come from a call's `Summary::writes` resolved to objects (`objectsOf`), each object's class (`kindsOf` on the site) and the last key of the written location (`AnyKey` gives `"*"`).

**Files:**
- Modify: `src/Engine/Interpreter/expression.h` (the mark fields)
- Modify: `src/Engine/Compiler/ast/pass/program_consts.h`, `program_consts.cpp` (marking, module matching)
- Modify: `src/Engine/Compiler/ast/pass/effects.h`, `effects.cpp` (`fieldWritesOf(const analysis::BodyIR&, ValueId call)`)
- Test: `test/pgcompiler/unit/test_effects.cc` (marks through `ProgramConstsPass` with `runPass(nullptr, statements)`)

**Interfaces:**
- Consumes: `kindsOf` (Task 2), the range fact (Task 5).
- Produces (read by Tasks 7 and 8):

```cpp
// expression.h
using ClassSet = std::shared_ptr<const std::set<std::string>>;  // nullptr: not known

struct FieldWrite { std::string className; std::string field; };  // field "*": every field
using FieldWrites = std::shared_ptr<const std::vector<FieldWrite>>;  // nullptr: may write anything

// Get:            ClassSet instanceClasses;   // set: the object read is surely an instance of these
// IndexGet:       bool inRange = false;
// Set, IndexSet:  ClassSet targetClasses;     // nullptr: may be any object
// CallExpression: FieldWrites fieldWrites;    // nullptr: may write anything
```

- [ ] **Red:** add `Marks.AFieldReadOfAnElementIsMarked` (worked example through ProgramConstsPass: the `Get` nodes for `p1.x`, `p1.y`, `p2.x` carry `{"Point"}`), `Marks.ACallMarksItsFieldWrites` (`class P { init() { this.x = 0 } }\nfun bump(p) { p.x = 1 }\nvar a = P()\nbump(a)`: the call's `fieldWrites` is `{("P", "x")}`), `Marks.AnUnknownCallIsNull` (`var f = none\nf()`: `fieldWrites == nullptr`), `Marks.NothingBelowO3` (`ProgramConstsPass(false)`: no `Get` marked), `Marks.AModuleThatDoesNotLineUpGetsNoMarks` (a module text analyzed, then a different parse with one extra statement given to the pass as the module: no marks). Run: fail to compile.
- [ ] **Green:** implement; whole `./test_compiler` passes.
- [ ] **Commit:** `PgScript: the analysis marks instance facts on the AST`

---

### Task 7: FieldHoisting pass

![hoisting](figures/instance-facts/hoisting.svg)

**How it's built:**
- New pass after `RowHoistingPass`, O3 only (it does nothing without marks), one loop at a time, outermost first, as RowHoisting walks.
- In a loop L:
  1. A `const` declared in L's body (any depth that runs each iteration, not under a nested loop) whose expression is `t[k]` with t and k not assigned in L, and the `IndexGet` marked `inRange` or k an int-only local on a list (RowHoisting's `ownership.isInt` rule): it is invariant in L. Record it as `name -> hidden @rowN`.
  2. A `Get` `x.f` in L marked `instanceClasses`, with x either a local not assigned in L, or a name recorded in step 1 (read through its `@rowN`).
  3. No write in L reaches (c, f) for c in `instanceClasses`: each `Set` / `IndexSet` in L whose `targetClasses` is `nullptr` or meets the classes (an `IndexSet` with a non-constant-string key counts for every field), each `CallExpression` whose `fieldWrites` is `nullptr` or holds (c, f) or (c, "*") or a class `"*"`; a local x captured and assigned by a closure in L counts as assigned.
  4. Hoist: `var @rowN = t[k]` (once per recorded const), then `var @fieldN = <x or @rowN>.f`, in a block before L (RowHoisting's block shape). Inside L, the const's expression becomes `@rowN` and each such `x.f` becomes `@fieldN`.
- Logs `Hoisted N field reads` (`LOG_INFO`, DOM "FieldHoisting"); `hoistedReads()` for tests; `factsAbout` as RowHoisting's.

**Files:**
- Create: `src/Engine/Compiler/ast/pass/field_hoisting.h`, `field_hoisting.cpp`
- Modify: `src/Engine/ECS/entitysystem.cpp` (`setOptimizationPasses`: `vm.addAstPass(std::make_unique<FieldHoistingPass>())` right after `RowHoistingPass`, inside the O2-and-up block; it is inert below O3)
- Modify: `CMakeLists.txt` (the new sources where `row_hoisting.cpp` is listed; `test_field_passes.cc` in `test_compiler`)
- Test: Create `test/pgcompiler/unit/test_field_passes.cc`

**Interfaces:**
- Consumes: Task 6's marks.
- Produces:

```cpp
class FieldHoistingPass : public AstPass
{
public:
    std::string getName() const override { return "FieldHoisting"; }
    bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;
    std::string factsAbout(const std::set<std::string>& names, std::vector<std::shared_ptr<const void>>& keep) const override;
    long hoistedReads() const { return hoisted; }
};
```

  Tests run the pipeline: a helper `long fieldsHoisted(const std::string& source)` compiles at O3 with ProgramConsts, LengthHoisting, LoopInvariantHoisting, RowHoisting and FieldHoisting (the passes' own order) on a parse and returns `hoistedReads()`; `expectSameEnd(source)` compares output across O0/O2/O3 as `RowHoisting` tests do in `test_ast_passes.cc`.

- [ ] **Red:** in `test_field_passes.cc`:
  - `FieldHoisting.HoistsTheWorkedExample`: `fieldsHoisted(kPairs) == 2` (`p1.x`, `p1.y`); `expectSameEnd(kPairs)`.
  - `FieldHoisting.HoistsDespiteSameNamedLocals`: kPairs already has `Other.init`'s `var points`: covered; add `fun other() { var points = 3 }` too: still 2.
  - `FieldHoisting.KeepsAReadAFieldWriteReaches`: kPairs with `p1.x = 0` in the j body: 0 hoisted... `p1.y` still hoists: `== 1`.
  - `FieldHoisting.AWriteOfAnotherClassDoesNotStopIt`: an `Other` instance's `x` written in the body: 2.
  - `FieldHoisting.KeepsAReadAComputedKeyWrites`: kPairs with `var k = "x"` before the loops. With `q[k] = 2` in the j body, q a `{x: 1}` table made before the loops: 2 (a table's fields are not a Point's). With `p1[k] = 2` instead: 0.
  - `FieldHoisting.KeepsAReadACallMayWrite`: `fun bump(p) { p.x = 1 }` called with p1 in the body: `p1.y` hoists, `p1.x` does not: 1.
  - `FieldHoisting.KeepsAReadWhenTheListMayHoldNone`: `points.push(none)` after `make(4)`: 0, and with `points` of length 1 the run prints the same at O0 and O3 (no error).
  - `FieldHoisting.KeepsAReadOfALocalAClosureAssigns`: `var swap = fun() { p0 = points[0] }` capturing an outer `p0`, called in the body, `p0.x` read: not hoisted.
  - `FieldHoisting.LeavesAnInlinedCopyAlone`: the read inside a small function FunctionInlining inlines into the loop: compiles, same output, no crash (count not asserted).
  - `FieldHoisting.NothingWithAMetamethod`: kPairs plus a class with `__get`: 0.
  Run `make -j4 test_compiler && ./test_compiler --gtest_filter='FieldHoisting.*'`: fails to compile.
- [ ] **Green:** implement; `FieldHoisting.*`, `RowHoisting.*`, `LengthHoisting.*` and the whole `./test_compiler` pass.
- [ ] **Commit:** `PgScript: FieldHoisting reads an instance's field once before a loop`

---

### Task 8: FieldReuse pass

![reuse](figures/instance-facts/reuse.svg)

**How it's built:**
- New pass after FieldHoisting, O2 and up. Walks each block statement by statement, keeping the open reads: `(local x, field f) -> first statement index, count`.
- A read is closed by: x assigned (or captured and assigned by a closure, or by any call when x is captured at all), or a write that may reach f of x: with marks, as Task 7 step 3 against the `Get`'s `instanceClasses` (a `Get` without the mark is checked as class `"*"`); without marks (O2), any call of script code (`ctx.isNative` false), any `Set` named f, any `IndexSet` with a non-constant-string key, any `x.f` compound assignment.
- The first read must be the first thing its statement evaluates, or come after reads of names, numbers and arithmetic of those only (RowHoisting's `firstRead` walk).
- Two or more reads of an open pair: `var @fieldN = x.f` right before the first statement, and every read of the pair reads `@fieldN`. A single read is left alone.
- Logs `Reused N field reads`; `reusedReads()` for tests.

**Files:**
- Create: `src/Engine/Compiler/ast/pass/field_reuse.h`, `field_reuse.cpp`
- Modify: `src/Engine/ECS/entitysystem.cpp` (right after FieldHoisting), `CMakeLists.txt`
- Test: `test/pgcompiler/unit/test_field_passes.cc`

**Interfaces:**
- Consumes: Task 6's marks (optional); RowHoisting's helpers `firstRead`, `pathOf` (move `firstRead` to `ast_analysis.h` if FieldReuse needs it, with its comment).
- Produces: `class FieldReusePass : public AstPass` with `long reusedReads() const;`, getName `"FieldReuse"`.

- [ ] **Red:**
  - `FieldReuse.ReadsTheWorkedExampleOnce`: `reused(kPairs) == 1` (`p2.x`, read twice), `expectSameEnd(kPairs)`.
  - `FieldReuse.ASingleReadStays`: one `p2.y` read: 0.
  - `FieldReuse.AFieldWriteBetweenCloses`: `p2.x = 5` between the two reads: 0, output unchanged.
  - `FieldReuse.ACallBetweenClosesAtO2`: `foo()` (a script function writing nothing) between, at O2: 0; at O3 with marks: 1.
  - `FieldReuse.AReadAfterACallStays`: `const a = f() + p2.x` then `p2.x`: the first read is not first in its statement: 0.
  - `FieldReuse.NoneStopsAtTheSamePlace`: `p2` none, the first read stops the script: same error line at O0 and O2.
  Run: fail to compile.
- [ ] **Green:** implement; whole `./test_compiler` passes.
- [ ] **Commit:** `PgScript: FieldReuse reads a repeated field once`

---

### Task 9: Day 3, the suites and the rules

![measure](figures/instance-facts/measure.svg)

**How it's built:** measurement and checks only; a gap is investigated and reported (spec: closing it is not required).

**Files:**
- Modify: the spec's end (a `## Results` section), `docs/superpowers/plans/figures/instance-facts/figures.pg` (the measured bar of `measure`)

- [ ] **Step 1: Day 3.** `perf stat -e instructions -x, release/PgCompilerBootstrap <copy of day3/part2.pg with only "full">` at O3: expected near 1.99 G (before: 2.70 G); same printed answer at `-O0`, `-O2`, `-O3`; `-i` shows `Hoisted 2 field reads` and `Reused` at least 2.
- [ ] **Step 2: Suites.** `make -j4 test_compiler test_aot test_chronicle && ./test_compiler && ./test_aot && ./test_chronicle` (from `/release`): all pass.
- [ ] **Step 3: Rules unchanged.** Rebuild `ChronicleSolver ChronicleRules`, run the rulecheck and the beam as Task 0 Step 2 did, into `$S/rulecheck-on.txt` and `$S/beam-on.txt`: `cmp $S/rulecheck-base.txt $S/rulecheck-on.txt && echo identical` and `diff <(sed 1d $S/beam-base.txt) <(sed 1d $S/beam-on.txt) && echo same`.
- [ ] **Step 4: Record.** Results in the spec (instructions before/after, pass counts, rulecheck), any remaining gap with its cause. Commit: `PgScript: instance facts and field passes, results`
