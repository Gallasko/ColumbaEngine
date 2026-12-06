# Typed natives, phase 3 (C++): Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** the build turns each `native fun` into generated C++, compiled into the program, and the VM
runs that C++ instead of the bytecode when the function is defined, with the same results, errors
and lines.

**Architecture:**
- **What the compile writes.** The compile runs TypeInferencePass as today. For every `native fun`,
  the pass writes the typed AST of it and of what it reaches (phase 2's `FunctionTypes`) in the
  engine's `.sz` format. A hash of that text goes onto the `FunctionStatement`. The CLI writes the
  file with `--typed-natives`.
- **The generator.** A PgScript tool, `/tools/gen_natives.pg`, reads the file with a new `sz`
  module (Task 1) and writes `<name>.natives.cpp`. That file calls helpers in
  `/src/Engine/Compiler/aot/aot_runtime.h`, which keep the VM's semantics, and registers each native
  by (name, hash) in a process-wide `AotRegistry`.
- **The swap.** `AstCompiler` emits `OP_Native_Or_Closure` between a `native fun`'s closure and its
  define. At run time, that op replaces the closure with the registered native when (name, hash) is
  found.
- **The build.** A CMake function wires the whole chain into a target.

**Tech Stack:** C++17 (GCC 11, emscripten later), PgScript for the generator (run by
`PgCompilerBootstrap`), gtest, CMake (`/release`).

**Spec:** `/docs/superpowers/specs/2026-12-01-pgscript-typed-natives-design.md`:
- sections 6 (emitting C++), 7 (running a native), 8 (same behaviour), 9 (no guesses);
- "Phase 1 as built" and "Phase 2 as built".

ECS types (section 5) are phase 4. The typed AST is written in `.sz`, not the JSON the design
named: the user's rule, engine data in the engine's format (2026-12-02).

**Figures** are drawn by `figures/typed-natives-phase3/figures.pg` with the Writer's flow diagrams
(`/tools/writer/lib/flow.pg`). Each task has its own, by the part it builds. To change one, edit its
description there and rerun from the repo root:
`release/PgCompilerBootstrap docs/superpowers/plans/figures/typed-natives-phase3/figures.pg`.

---

## The chain, and which task makes each part

| Part | Made in | What it is |
|---|---|---|
| `game.pg` | the author | the script, with `native fun` and specifiers (phases 1 and 2) |
| `sz` module | Task 1 | `.sz` text to PgScript values and back |
| `PgCompilerBootstrap --typed-natives` | Task 2 | the compile as today, plus the typed AST of each native written out |
| `natives/game.sz` | Task 2 | the typed AST in the engine's format, one hash per native |
| `OP_Native_Or_Closure`, `AotRegistry` | Task 3 | the define picks the C++ when (name, hash) is registered |
| `aot_runtime.h` | Task 4 | the VM's rules as C++ helpers |
| `tools/gen_natives.pg` | Tasks 5–7 | the generator, in PgScript, reading the file through `sz.parse` |
| `natives/game.natives.cpp` | Tasks 5–7 | the C++, never committed |
| `pg_typed_natives(...)` | Task 5 | the CMake step that compiles it into a target |

The hash covers the whole typed AST, lines included. A script edited after the build no longer
matches, and runs as bytecode. Nothing in between ever runs stale C++.

---

## One function, end to end

Each step below is what one task makes. A reviewer can check each task against its step; the tests
use this function too.

**1. The script** (the author writes it; phases 1 and 2 already accept it):

```js
import "string"

native fun sumSquares(xs: [float]): float
{
    var total = 0.0
    for (var x : xs)
        total = total + x * x
    return total
}

var data = [1, 2, 3]
print(sumSquares(data))      // 14
print(toString(data[0]))     // 1.000000: the list was converted in place at the call
```

Interpreted today (O0 and O3 alike), it prints `14`, then `1.000000`. With its C++ it must print
the same.

**2. What the type pass knows** (`release/PgCompilerBootstrap --dump-ssa`, today; the two lines
without a type left out):

```text
== native fun sumSquares ==
%0 = param 0   : [float]
%2 = const 0.000000   : float
%3 = field %0 *   : [float]
%4 = phi %2 %6
%5 = pure %3 %3   : float
%6 = pure %4 %5   : float
return %4
```

Every value has one type, so the native compiles.

**3. The typed AST it writes** (Task 2), in `natives/game.sz`. This is shortened: a `...` and a
one-line `{ ... }` stand for the full objects; the hash is the one `sum_squares.pg` gets.

```text
1.0.0
typednatives: TypedNatives {
	version: __PGSA int {1},
	natives: Vector {
		Native {
			hash: __PGSA string {0e1f0667e4a7573c},
			name: __PGSA string {sumSquares},
			entry: __PGSA string {sumSquares__0},
			functions: Vector {
				Function {
					id: __PGSA string {sumSquares__0},
					name: __PGSA string {sumSquares},
					line: __PGSA int {3},
					params: Vector {
						Param {
							key: __PGSA string {xs},
							type: __PGSA string {[float]},
							spec: __PGSA string {[float]}
						}
					},
					returns: __PGSA string {float},
					returnSpec: __PGSA string {float},
					body: Block {
						body: Vector {
							Var {
								line: __PGSA int {5},
								key: __PGSA string {total},
								type: __PGSA string {float},
								value: Float {
									t: __PGSA string {float},
									bits: __PGSA string {0000000000000000}
								}
							},
							ForIn {
								line: __PGSA int {6},
								key: __PGSA string {x},
								type: __PGSA string {float},
								walk: __PGSA string {stable},
								iter: Local { t: ..., key: __PGSA string {xs} },
								body: Expr { ... Assign total = Binary + (Local total, Binary * (Local x, Local x)) ... }
							},
							Return { line: __PGSA int {8}, value: Local { ... key: __PGSA string {total} } }
	...
```

**4. What `sz.parse` gives the generator** (Task 1). It's the same tree as PgScript values: a class
is a table whose `__className` names it, a `Vector` is a list, an attribute is its int, float, bool
or string.

```js
import "sz" as sz
import "file"

var file = sz.parse(readFile("natives/game.sz"))
var native = file.typednatives.natives[0]
print(native.name)                                       // sumSquares
print(native.functions[0].body.body[1].__className)      // ForIn
print(native.functions[0].body.body[1].walk)             // stable
print(native.functions[0].params[0].type)                // [float]
```

**5. The C++ the generator writes** (Tasks 5 and 6), in `natives/game.natives.cpp`. This is the file
`test_aot` built from `/test/pgcompiler/aot/scripts/sum_squares.pg` (2026-12-03), comments added:

```cpp
// Generated by tools/gen_natives.pg from natives/game.sz: never edit, never commit
#include "Compiler/aot/aot_runtime.h"
#include "Compiler/aot/registry.h"

namespace
{
    // Each specifier's type, looked up once when the program starts, not at every call
    const pg::TypeSpec* const type_0 = pg::internType("[float]");

    // native fun 'sumSquares' (0e1f0667e4a7573c): n0_, the first native of the file
    double n0_sumSquares__0(pg::VM* vm, const pg::aot::Ref& l_xs);

    double n0_sumSquares__0(pg::VM* vm, const pg::aot::Ref& l_xs)
    {
        double l_total = pg::aot::f64(0x0000000000000000ull);   // 0.0, from the typed AST's bits
        {
            // walk "stable": nothing in the body resizes xs, so its size and where its elements are
            // are read once. The body never assigns xs: the loop needs no reference of its own
            const pg::aot::ListView view0(vm, l_xs.get());
            for (int64_t i0 = 0; i0 < view0.size; ++i0)
            {
                double l_x = pg::AS_DOUBLE(view0.data[i0]);   // a bit cast: every element is a float since the entry
                {
                    (void)((l_total = (l_total + (l_x * l_x))));
                }
            }
        }
        return l_total;
        pg::aot::fail("cannot convert none to float");   // falling off the end, never reached here
    }

    // What the VM calls: the specifiers' conversions, the call, the result boxed, the line on an error
    pg::Value entry_n0_native(pg::VM* vm, int argCount, pg::Value* args)
    {
        try
        {
            if (argCount != 1)
                pg::aot::fail("Expected 1 arguments but got: " + std::to_string(argCount) + ".");

            pg::aot::line = 4;
            pg::aot::convertArg(vm, args[0], *type_0);   // as OP_Convert: each element made a float in place
            return pg::makeDoubleValue(n0_sumSquares__0(vm, pg::aot::Ref(vm, args[0])));
        }
        catch (const std::exception& e)
        {
            pg::aot::fail(std::string(e.what()) + "\n[line " + std::to_string(pg::aot::line) + "] in native fun 'sumSquares'");
        }
    }

    const bool registered_sum_squares[] = {
        (pg::aot::AotRegistry::instance().add("sumSquares", "0e1f0667e4a7573c", &entry_n0_native), true),
        true
    };
}
```

No statement in `n0_sumSquares__0` writes `aot::line`: nothing in it can fail (float `+` and `*`
never raise). A statement writes its line only when it holds something that can raise (Task 5).
The C++ names carry the native's index in the file (`n0_`), so a function two natives reach is
written once for each.

**6. What the VM does** (Task 3). The define runs `OP_Native_Or_Closure` on `[closure, "sumSquares",
"0e1f0667e4a7573c"]`. The registry has the pair, so the closure is replaced by the native, and the
log says:

```text
[Info] native fun 'sumSquares': C++
```

`sumSquares(data)` then calls `entry_sumSquares__0`.

**7. How it is checked** (Task 5's `test_aot`). The same script runs twice through an
`EntitySystem::setupVm` VM at O3, once with `AotRegistry::instance().setEnabled(false)` and once
with `true`. `testOutput` must be byte-identical (`14\n1.000000\n`), and the `C++` log line must
show in the second run.

---

## What the generated code costs, and what it does not

What each part of the worked example's C++ costs, against the interpreter:

| Part | Cost | Why it stays, or how it went |
|---|---|---|
| The list's size in a for-in | read once, before the loop | The VM does the same: `emitForIn` (`cparser.cpp:1923`) reads `__size` once. Its `FUSED_ForInList` also checks `i < fields.size()` each pass, against a list that shrank. A walk Task 2 proves "stable" needs neither check. |
| `AS_DOUBLE(walked.data[i])` | one 8-byte load | `AS_DOUBLE` is a bit cast (`value_nanbox.h:565`): a NaN-boxed float *is* its double. In a stable walk, `data` is read once, so this is the load the experiment's hand-written C++ does. |
| `elem(vm, list, i)` | 2 compares and a branch | The general `xs[i]` read (`Index` node): a negative index counts from the end, past either end gives none. For-in doesn't use it. An index loop (`for (var i = 0; i < n; i++) xs[i]`) still does. Task 7 measures matmul, which reads this way. |
| `convertArg(vm, args[0], *type_0)` | a scan of the list per call | The specifier's in-place conversion (design, "List and table specifiers convert in place"), the same scan the interpreter's `OP_Convert` does. Only the type's lookup went: it's resolved once at startup (`internType`), not from its text at each call. Removing the scan would need the list to remember it was checked as `[float]`, cleared by any write outside compiled code. That's a VM change, out of this plan. |
| `Ref xs(vm, args[0])` | 2 count writes per call | A retain and a release, nothing per pass. |
| `aot::line = n` | 1 store per statement that can fail | Only before a statement that holds something that can raise: an int operation, a division, a boxed operand, a conversion, a call. The worked example writes it once per call. |

**A walk whose list shrinks under it.** Compiled code can `pop` the list it walks. The VM's for-in
keeps its pass count, and the read of an element that's gone raises `Vector index out of bounds`
(`op_table_at`, `vm_struct_op.cpp:1417`), at O0 and O3 alike (checked 2026-12-02). So the typer is
right to give the key the element's type (`typer.cpp:1058`): the body never sees none. A walk Task
2 can't prove stable reads each element with that same check (Task 6).

---

## The `.sz` typed AST

Every node is a class named by its kind. A node's children and values are attributes and objects
named as below. An optional part that is absent is simply not written: `else` of an `If`, `value`
of a `Return`, `init`/`cond`/`step` of a `For`. A list is a `Vector`.

| Node | Its attributes and children |
|---|---|
| `TypedNatives` (the one top-level object, `typednatives:`) | `version` (int, `AotVersion`), `natives` (Vector of `Native`) |
| `Native` | `hash`, `name`, `entry` (a function `id`), `functions` (Vector of `Function`). No file name: the hash must not depend on the path the script was reached by |
| `Function` | `id`, `name`, `line`, `params` (Vector of `Param`), `returns`, `returnSpec`?, `locals` (Vector of `Local` {`key`, `type`}), `body` |
| `Param` | `key`, `type`, `spec`? |
| **Statements** | each has `line` |
| `Block` | `body` (Vector) |
| `Var` | `key`, `type`, `spec`?, `value`? |
| `Expr` | `e` |
| `If` | `cond`, `then`, `else`? |
| `While` | `cond`, `body` |
| `For` | `init`?, `cond`?, `step`?, `body` |
| `ForIn` | `key`, `type`, `walk` (`stable` or `resized`, for a list; absent for a table or a string), `iter`, `body` |
| `Return` | `value`? |
| `Break`, `Continue` | nothing more |
| **Expressions** | each has `line` and `t` (its type text) |
| `Int` | `v` (int) |
| `Float` | `bits` (16 lowercase hex digits of the double) |
| `Bool` | `v` (bool) |
| `String` | `c`: the text as the body of a C++ string literal, written by Task 2's writer (`\\`, `\"`, `\n`, `\t`, `\r`, and any other byte below 0x20 or from 0x7f as three-digit octal `\ooo`). The generator pastes it between quotes. |
| `None` | nothing more |
| `Local` | `key` (the typer's local key: `x`, `x#2`) |
| `Global` | `name` |
| `Assign` / `AssignGlobal` | `key` / `name`, `value` |
| `Binary` | `op` (`+ - * / % == != < <= > >=`), `l`, `r` |
| `Logic` | `op` (`and`, `or`), `l`, `r` |
| `Unary` | `op` (`-`, `!`), `e` |
| `Incr` | `op` (`++`, `--`), `post` (bool), `key` (a local) or `name` (a global) |
| `Index` / `SetIndex` | `obj`, `idx` / and `value`, `compound` and `postfix` (bool, written only when true: `xs[i] += v`, `xs[i]++`; `value` is then `xs[i] op v`) |
| `Field` / `SetField` | `obj`, `name` / and `value`, `compound` and `postfix` as `SetIndex` |
| `List` | `table` (bool), `items` (Vector of `Item` {`key`?, `value`}) |
| `Call` | `to` (`script`, `native`, `list`), then `fn` (a function `id`, for script) or `name`, and `args` (Vector); for `list`, the method form normalized: the list first. A `native` or `list` call also has `native` (the native run, in full: `__push` for a list's `push`) and `pure` (bool, NativeFacts::reorderable: it reads its arguments only, changes nothing outside the program and does not raise once typed, so it may run in any order with the other operands) |

- `id` is `name + "__" + <index of the specialization in ProgramTypes::all() order among those
  reached>`.
- `functions` lists the entry and every specialization reached through `CallFact::callee`, each
  once.
- **A statement the typer never walked** (past a `return`) is not written. **A node the typed AST has no form for** (`__dprint`, which the typer leaves untyped) leaves the native interpreted, with a warning: the compile does not fail on it.
- A `Var` without `value` starts as the int 0, converted by its `spec` (phase 1).
- **The hash** is taken over the text of the `Native` object without its `hash` attribute, serialized
  alone in a fresh `Archive` (so its indentation never depends on where it lands in the file).

---

## Global Constraints

**Build and tree:**
- Build in `/release` with `make -j4 <target>`, never a bare `-j`. Use make's exit code, not a
  piped `tail`.
- Other sessions share `/home/corse/Documents/PgEngine`: no `git stash`, no checkout or reset to get
  a baseline, targeted edits only, `git add` your files only.
- **Every task** writes its tests first and watches them fail, then builds what "How it's built"
  says, then runs its tests and the whole `./test_compiler`, then commits. A task's steps give only
  the commands and the commit message. No `Co-Authored-By` line.
- **Generators are PgScript, never Python.** `gen_natives.pg` reads `.sz` with the `sz` module
  (Task 1) and writes files with the `file` module's natives.
- **Engine data is `.sz`.** The typed AST is not JSON.

**Generated code:**
- It reaches heap objects only through the VM's accessors (`vm->asVector`, `vm->asInstance`,
  `vm->retainValue`, `vm->releaseAndDelete`, `vm->createVector`). Since pointer heap values
  (da090e92..f1ec6240), those accessors are a mask and a cast, and a count is one read at
  `(v & INDEX_MASK) - 8`. Code that goes through them needs no change.
- It's plain C++17, with no GCC extensions beyond what `/src/Engine/Compiler` already uses, so
  emscripten compiles it.
- It's written to `${CMAKE_BINARY_DIR}/natives/` and never committed. There's no bootstrap cycle:
  only targets that ask for natives compile it.

**Same behaviour (spec section 8):**
- **47-bit int overflow** raises the VM's error: `checkedInt`, `checkedMultiply`.
- **Int division:** truncating; a zero divisor goes to `vm->divideValues`.
- **Float division** by an almost-zero divisor
  (`areNotAlmostEqual((float)b, 0.0f)` false) goes to `vm->divideValues`.
- **Float `==`/`!=`** use the almost-equal kernels (`FEqual`/`FNotEqual` `applyCond`).
- **A none operand of arithmetic or an ordering** raises the VM's own error. The helper calls the
  VM's `*Values` function for that operation with the boxed operands.
- **List reads:** a negative index counts from the end; past either end gives none.
- **For-in over a list** runs as many passes as the list had elements when it began, as `emitForIn`
  does. An element gone when its pass comes raises `Vector index out of bounds`, as `op_table_at`
  does.
- **Float literals** are written from the typed AST's bits, never re-read from the source text.
- **No `-ffast-math`,** and operations keep their written order.

**Errors:** a runtime error raised in a native reaches the VM as a native's exception does today
(`vm_core.cpp:714`). Its message is the VM's message, then `\n[line <n>] in native fun '<f>'`.
`<n>` is the line of the last statement that could fail, kept in `aot::line`.

**Types:**
- Phase 3 reads only phase 2's per-expression and per-local types (`FunctionTypes::expressions`,
  `locals`), never the typer's per-point envs.
- It reads them in TypeInferencePass's run, before any later pass rewrites the AST (phase 2's
  deferred minors).

## Review Focus

1. **A native that throws in the middle of a loop leaves no dangling reference.** Lists and
   strings held in its locals are released, so the next script run still works. Test in Task 6:
   run a native that fails on its 3rd iteration twice on one VM, then a third time with valid
   input.
2. **A script edited after its natives were built** (a literal changed, a line added above the
   function) runs interpreted, never the stale native. Test in Task 3, through the hash.
3. **Recursion and deep calls between compiled functions** (a compiled-along function called 10 000
   times in a loop) don't grow the C++ stack. Test in Task 5.
4. **A list given twice to a native under two types** gives the phase 1 error, `the same list is
   ...`, as the interpreter does. Test in Task 6.
5. **A string the `.sz` format cannot carry** (a newline, a tab at the start of a line, a `}` at the
   end): `sz.stringify` either writes it so `sz.parse` gives it back exactly, or refuses. It never
   writes a file that reads back different. Test in Task 1.
6. **A for-in whose body reassigns, grows or empties the list it walks** keeps the VM's pass count
   and error, and never reads freed memory. Tests in Task 6.

---

### Task 1: The `sz` module: `.sz` text to PgScript values and back

The generator needs to read `.sz` from PgScript. Nothing does that today. This module works like
`json` (`/src/Engine/Helpers/jsonmodule.h`), and is useful beyond phase 3 (Columba, the Writer).

**How it works.** Reading goes through the engine's own reader, so the module and the engine never
disagree on a file. One recursive walk turns its tree into values:

![parse: .sz text, the engine's reader, one walk, a class / a Vector / an attribute, the file table](figures/typed-natives-phase3/sz-parse.svg)

Writing is the same walk, the other way. It refuses what the format can't carry back before
anything reaches the `Archive`:

![stringify: the file table, one walk, refused with its path or written through Archive, .sz text](figures/typed-natives-phase3/sz-stringify.svg)

The two sides, on one object of the Columba sample scene:

<table><tr><td>

```text
entity0: Entity {
	id: __PGSA int {42},
	Texture2DComponent {
		opacity: __PGSA float {1.000000},
		...
	}
}
```

</td><td>

```js
file.scenedata.entity0 == {
    __className: "Entity",
    id: 42,
    __items: [
        {__className: "Texture2DComponent",
         opacity: 1.0, ...}
    ]
}
```

</td></tr></table>

**How it's built:**
1. **The class key is `__className`.** This is the key `tableserialization.h` already uses for
   ECS tables (`archiveToTable`), so a table read from `.sz` and a component's table look alike.
   Build tables as that file does: `vm->findGlobalClass("__Table")`, `createInstance`, `setField`.
2. **`parse(text)`.**
   - The first line is `__version`.
   - The rest goes to `UnserializedObject(rest, "", true)` (`/src/Engine/serialization.h:328`).
   - Each top-level child becomes a field of the file table, by its object name.
   - Text that isn't `.sz` (no version line, or the reader finds no object) gives none.
3. **`toValue(vm, node, path, depth)`,** one call per node:
   - **A class whose type is `Vector`:** a list of its children's values, in order. A null child
     is skipped, as `deserializeVector` does.
   - **Any other class:** a table. `__className` is its type. A named child is a field; an unnamed
     one is appended to `__items`, made on first use.
   - **An attribute** (`isClassObject()` false): `getAsAttribute()` gives its type text and value.
     - `int`, `size_t`, `long` and the other integer types: an int. Outside 47 bits is an error.
     - `float`, `double`: a float, through `std::strtod`.
     - `bool`: `true` or `false`.
     - Anything else: a string.
   - **`depth > MAX_DEPTH`:** an error.
4. **`stringify(file)`** walks the same shapes with an `Archive`:
   - A table with `__className` is `startSerialization(type)`, its fields, its `__items`, then
     `endSerialization`.
   - A list is a `Vector`.
   - An int is written `int`, a bool `bool`, a string `string`.
   - A float is written `double` with `%.17g`, as `addTableEntry` does, so it reads back the same
     bits.
   - Before writing a string, a probe: serialize it alone and parse it back. If it doesn't come
     back equal, refuse it. This is what makes Review Focus 5 hold without guessing the reader's
     rules.
5. **Errors name the path**, as
   `sz.stringify: typednatives.natives[0].functions: a function cannot be written`. The error
   cases:
   - a function value;
   - a table without `__className` where an object is needed;
   - a key that isn't a string;
   - a string that doesn't come back from the probe;
   - nesting past `MAX_DEPTH`.
6. **`check(text)`:** the reason `parse` would give none, or none.

**Files:**
- Create: `/src/Engine/Helpers/szmodule.h`, `/src/Engine/Helpers/szmodule.cpp`
- Modify: `/CMakeLists.txt` (add `szmodule.cpp` beside `jsonmodule.cpp` at :322 and :428),
  `/src/Engine/ECS/entitysystem.cpp:919` (`vm.addNativeModule("sz", SzModule{})`, beside `json`)
- Test: `/test/pgcompiler/unit/test_sz_module.cc` (add to `test_compiler`)

**Interfaces:**

```cpp
namespace pg {
class SzModule : public NativeModule {
public:
    static constexpr int MAX_DEPTH = 512;   // as json: deeper nesting is refused both ways
    SzModule();                              // parse, stringify, check
    static Value nativeParse(VM*, int, Value*);       // parse(text): the file table, none for no .sz
    static Value nativeCheck(VM*, int, Value*);       // check(text): why it is not .sz, none when it is
    static Value nativeStringify(VM*, int, Value*);   // stringify(file): the text parse reads back
};
}
```

**Tests** (`TEST(SzModule, ...)`), running scripts through an `EntitySystem::setupVm` VM and
reading `testOutput`:
- `ReadsASceneFile`: `sz.parse(readFile("examples/Columba/samples/project/scenes/main.sz"))`
  gives `__version` `"1.0.0"` and `scenedata.__className` `"SaveData"`.
  - `scenedata.nbEntities` is the int 5.
  - `scenedata.entity0.id` is 42.
  - `scenedata.entity0.__items[0].__className` is `"Texture2DComponent"`, with `opacity` the
    float 1.0.
- `RoundTrips`: a table with an int, a float `0.1`, a bool, a string, a list of two objects and a
  nested object. `stringify` then `parse` gives it back: same keys, same values, and
  `0.1 == back.x` exactly.
- `TheEngineReadsWhatItWrites`: the C++ side `deserialize<double>` on the `stringify` of
  `{x: 0.1}` gives the double `0.1` bit for bit.
- `AwkwardStrings` (Review Focus 5): for each of `"a\nb"`, `"\tlead"`, `"end}"`, `"{"`, `"a, b"`
  and `""`, `stringify` then `parse` gives it back exactly, or `stringify` raises an error naming
  the key. The test asserts one of the two for each, never a different string.
- `RefusesWhatItCannotWrite`: a function value and a 600-deep nesting each raise an error naming
  the path.
- `CheckSaysWhy`: `sz.check("not sz at all")` is a string, and `sz.check` of a real file is none.

**Steps:**
- [ ] Red: `cd /release && make -j4 test_compiler` fails to compile (no `szmodule.h`).
- [ ] Green: `./test_compiler --gtest_filter='SzModule.*'`, then all of `./test_compiler`. A string
  the probe refuses is listed in Task 8's notes. Don't change the engine's serializer here.
- [ ] Commit: `PgScript: the sz module, the engine's .sz text as PgScript values`.

---

### Task 2: The typed AST in `.sz`, its hash, and how each for-in walks

**How it works.** TypeInferencePass already checks each `native fun`. For one that checks clean,
it now also writes the typed AST, hashes it, and keeps both:

![TypeInferencePass, what the native reaches, write each node with its type, walkOf for a for-in, the Native text, hashOf, nativeHash and vm->typedNatives, --typed-natives](figures/typed-natives-phase3/typed-ast.svg)

**How it's built:**
1. **`reached(types, entry)`.**
   - Start from the native's `FunctionTypes`, then follow each `CallFact` whose `what` is `Script`
     to its `callee`, depth first. Each specialization comes once.
   - Give each one its `id`: `name + "__" + k`, where `k` is its index among the reached ones in
     `ProgramTypes::all()` order. Calls are written with that `id` in `fn`.
2. **`writeFunction`, `writeStatement`, `writeExpression`,** one per table row of "The `.sz` typed
   AST", using the `Archive` API as Task 1 does.
   - An expression's `t` is `FunctionTypes::expressions[e].text()`, a local's `type` is
     `locals[key]`.
   - An expression missing from `expressions` is a bug, not a guess: fail the write with its line.
3. **`walkOf(forIn)`** says whether the body of a for-in over a list may resize the list it walks.
   Only a `stable` walk may keep where the elements are across passes (Task 6).
   - **What resizes a list:** `push`, `insert`, `pop`, `removeAt`, and `SetIndex` (`xs[len] = v`
     appends, `vm_struct_op.cpp:1021`). Calls are followed into each reached `callee`'s body.
   - **Which lists can be the walked one:** any list value, except a local whose every assignment
     in its function is a list literal, when the walked list isn't that same local. That local is
     fresh: it can't be the walked list. So `var out = []` then `out.push(x)` doesn't count.
   - **A call through `vm->findGlobal`** (a native other than the math ones of Task 5, `len`,
     `print`, `toString` and `typeOf`) may resize any list.
   - **The result:** `stable` when nothing in the body resizes a list that can be the walked one,
     `resized` otherwise.
4. **The hash.** `typedNative(...)` gives the `Native` object's text, serialized alone in a fresh
   `Archive`, without `hash`. `hashOf` is FNV-1a 64-bit over those bytes.
   - The pass sets `FunctionStatement::nativeHash`.
   - It pushes the text, with `hash` now written in, onto `vm->typedNatives`.
5. **The CLI.** `--typed-natives <file>` implies `-c`. After the compile, it writes
   `typedNativesFile(vm->typedNatives)` to the file.

**Files:**
- Create: `/src/Engine/Compiler/aot/typed_sz.h`, `/src/Engine/Compiler/aot/typed_sz.cpp`
  (add the `.cpp` beside `ast/analysis/typer.cpp` in every list of `/CMakeLists.txt`).
- Modify:
  - `/src/Engine/Interpreter/statement.h`: `FunctionStatement::nativeHash` (`std::string`, empty
    when none);
  - `/src/Engine/Compiler/ast/pass/type_inference.cpp`: the hash and the list;
  - `/src/Engine/Compiler/vm.h`: `std::vector<std::string> typedNatives;`;
  - `/examples/PgCompiler/application.cpp` and `main.cpp`: `--typed-natives <file>`.
- Test: `/test/pgcompiler/unit/test_aot.cc` (add to `test_compiler`).

**Interfaces** (namespace `pg::aot`):

```cpp
constexpr int AotVersion = 1;   // written into the file: a change of the typed AST's meaning makes every native stale

enum class Walk { Stable, Resized };
Walk walkOf(const ast::analysis::ProgramTypes& types, const ast::analysis::FunctionTypes& in, const ForInStatement& loop);

// The Native object of one native fun (without its hash): its text serialized alone in a fresh Archive
std::string typedNative(const ast::analysis::ProgramTypes& types, const FunctionStatement& marked, const std::string& file);

// FNV-1a 64-bit of the bytes, as 16 lowercase hex digits
std::string hashOf(const std::string& text);

// The whole file: "1.0.0", then typednatives: TypedNatives { version, natives: Vector { ... } }
std::string typedNativesFile(const std::vector<std::string>& natives);
```

**Tests** (`TEST(TypedSz, ...)`). Compile with a VM set up through `EntitySystem::setupVm`, read
`vm.typedNatives`, and parse each entry back with `UnserializedObject`:
- `SumSquaresIsWritten`: the worked example gives one `Native` with `name` `sumSquares`.
  - Its function's `params[0].spec` is `[float]`.
  - The body is `Block` → `Var`, `ForIn`, `Return`.
  - The `ForIn`'s `type` is `float` and its `walk` is `stable`.
- `ForInWalks`, each a `native fun f(xs: [float])` with this body:
  - `var out = []; for (var x : xs) out.push(x)`: `stable` (`out` is fresh);
  - `for (var x : xs) xs[0] = x`: `resized` (a `SetIndex` may append);
  - `var ys = xs; for (var x : xs) ys.push(x)`: `resized` (`ys` isn't fresh);
  - `for (var x : xs) drop(xs)` with `fun drop(l) { l.pop() }`: `resized` (followed into the
    callee);
  - `for (var x : xs) print(x)`: `stable` (`print` is one of the known natives).
- `FloatLiteralsAreBits`: `native fun f(): float { return 0.1 }` has a `Float` with `bits`
  `3fb999999999999a`.
- `StringLiteralsAreCxx`: `native fun s(): string { return "a\"b\n" }` has a `String` whose `c`
  is the 7 characters `a\"b\n` (backslash, quote, backslash, n).
- `HashIsStableAndSensitive`:
  - the same source compiled twice gives the same `nativeHash`;
  - changing `0.1` to `0.2` changes it;
  - adding a blank line above the function changes it (lines are in the typed AST);
  - the same source compiled at O0 and at O3 gives the same hash when no inferred const is read.
- `ReachedFunctionsAreIncluded`: a `native fun` calling `fun key(a: int, b: int): int` lists 2
  functions, and the `Call`'s `fn` names the second's `id`.
- `CliWritesTheFile`: running `PgCompilerBootstrap --typed-natives <tmp>/n.sz <script>` (through
  `process.h`'s run, as `test_process.cc` does) writes a file that `sz.parse` reads, with
  `typednatives.version` 1.

**Steps:**
- [ ] Red: `cd /release && make -j4 test_compiler PgCompilerBootstrap` fails to compile.
- [ ] Green: `./test_compiler --gtest_filter='TypedSz.*'`, then all of `./test_compiler`.
- [ ] Commit: `PgScript: a native fun's typed AST in .sz, its hash, and how its for-ins walk`.

---

### Task 3: AotRegistry and `OP_Native_Or_Closure`

**How it works.** The define asks the registry. A match puts the C++ in the closure's place;
anything else keeps the bytecode:

![At run time: fun sumSquares defined, AotRegistry.find, C++ native or bytecode closure, sumSquares(data)](figures/typed-natives-phase3/run.svg)

What the compiler emits for a `native fun` whose `nativeHash` isn't empty, right after its closure
and before its define, with the stack after each:

```text
OP_Closure       sumSquares            [closure]
OP_Constant      "sumSquares"          [closure, name]
OP_Constant      "0e1f0667e4a7573c"    [closure, name, hash]
OP_Native_Or_Closure                   [closure or native]
OP_Define_...    sumSquares            (unchanged)
```

**How it's built:**
1. **`AotRegistry`:** a `std::unordered_map<std::string, NativeFn>` keyed by `name + '\0' + hash`,
   and an `enabled` flag, true by default. `instance()` is a function-local static, so a generated
   file's static registration can run before `main`.
2. **The op:**
   1. Pop the hash.
   2. If `find(name, hash)` gives a function, release the closure, put
      `vm->createNativeFunction(fn)` in its place, and log at info level
      `native fun '<name>': C++`.
   3. Otherwise log `native fun '<name>': interpreted (no C++ for it)`.
   4. Pop the name.
3. **`AstCompiler::visitStatement(FunctionStatement*)`** emits the two constants and the op in
   both `compileFunction` paths, `keptOnce` included. A `.pgc` carries them as any constant, so a
   `.pgc` built before the C++ was linked swaps too.
4. **The op's name** goes in `compiler_debug.cpp`, its size (1, no operands) in `chunk.h`, after
   `OP_Check_Distinct`, and its handler is registered in `vm_helpers.cpp`.

**Files:**
- Create: `/src/Engine/Compiler/aot/registry.h`, `/src/Engine/Compiler/aot/registry.cpp`.
- Modify: `/src/Engine/Compiler/chunk.h`, `vm.h`, `vm_helpers.cpp`, `compiler_debug.cpp`,
  `/src/Engine/Compiler/ast/ast_compiler.cpp`.
- Test: `/test/pgcompiler/unit/test_aot.cc`

**Interfaces:**

```cpp
namespace pg::aot {
class AotRegistry {
public:
    static AotRegistry& instance();
    void add(const std::string& name, const std::string& hash, NativeFn fn);   // a second add of the pair replaces it
    const NativeFn* find(const std::string& name, const std::string& hash) const;
    void setEnabled(bool on);   // off: find gives nullptr (the differential tests' interpreted run)
    bool enabled() const;
};
}
```

**Tests** (`TEST(AotSwap, ...)`). Each uses a script with
`native fun f(n: int): int { return n + 1 }` and `__dprint(toString(f(1)))`. Each computes the hash
by compiling once and reading `nativeHash` from `vm.typedNatives`' entry.
- `RegisteredRuns`: register `("f", hash)` → a function returning `makeIntValue(100)`. The script
  prints `100` at O0, at O3, and from a `.pgc` written with `-o` and run back.
- `StaleRunsInterpreted` (Review Focus 2): register under the hash of the script with `n + 2`. The
  `n + 1` script prints `2`.
- `DisabledRunsInterpreted`: with `setEnabled(false)` it prints `2`.
- `PgcBuiltBeforeTheNativeSwaps`: compile to `.pgc` first, then register, then run the `.pgc`. It
  prints `100`.

**Steps:**
- [ ] Red: `cd /release && make -j4 test_compiler`, then `./test_compiler --gtest_filter='AotSwap.*'` fails.
- [ ] Green: the same filter, then all of `./test_compiler`.
- [ ] Commit: `PgScript: a native fun swaps to its registered C++ when defined`.

---

### Task 4: `aot_runtime.h`, the semantics the generated code calls

**How it works.** Every helper has the same shape. An inline check keeps the common case in plain
C++. Anything else goes, out of line, to the VM's own function, so the result and the error text
can't drift from the interpreter's:

![divI: an inline check, the C++ division, or the VM's divideValues out of line, its value or its error](figures/typed-natives-phase3/helper.svg)

| Helper | Fast path (inline) | Slow path (the VM's own) |
|---|---|---|
| `addI`, `subI`, `mulI`, `negI` | `checkedInt` / `checkedMultiply` fit | `throwIntOverflow` |
| `divI`, `modI` | `b != 0`: truncating `/`, `%` | `vm->divideValues` / `moduloValues` on `INT_VAL`s |
| `divF`, `modF` | `areNotAlmostEqual((float)b, 0.0f)` | `vm->divideValues` / `moduloValues` on the boxed pair |
| `eqF`, `neF` | the `FEqual`/`FNotEqual` `applyCond` kernel, inline | none |
| `floatOf`, `intOf` | `IS_DOUBLE` / `IS_INT` | `vm-><op>Values(v, INT_VAL(0))`: its error, or `fail` if it returned |
| `elem` | `0 <= i < size`, or `-size <= i < 0` | none past either end |
| `walkAt` | `index < size` | `fail("Vector index out of bounds")`, `op_table_at`'s text |
| `ListView` | `data` and `size` of the vector, read once | none |
| `convertArg` | each element already of its type | `vm->convertValue`'s error through `fail` |

**How it's built:**
1. **Start from `/benchmark/aot_experiment/aot_bench.cpp`'s helpers.** They're the measured
   versions.
2. **Inline and out of line.** The fast paths are `inline` in the header. Every slow path is
   `[[gnu::noinline]]` in `aot_runtime.cpp`, so the hot loop keeps no frame or string for an error
   it never meets (as `convertSlow` in `vm_convert.cpp`).
3. **The VM's errors.** A VM `*Values` function raising an error reaches the helper as the
   exception it throws today. The helper lets it go up. The entry (Task 5) completes it with the
   line.
4. **`ListView` holds no reference.** It's valid only while the list is held elsewhere and
   isn't resized. The generator uses it only for a `stable` walk (Task 6).

**Files:**
- Create: `/src/Engine/Compiler/aot/aot_runtime.h`, `/src/Engine/Compiler/aot/aot_runtime.cpp`.
- Test: `/test/pgcompiler/unit/test_aot.cc`

**Interfaces** (namespace `pg::aot`). These names are what the generator writes:

```cpp
inline thread_local int line = 0;                       // the line of the last statement that could fail
[[noreturn]] void fail(const std::string& message);     // throws std::runtime_error(message)

// Ints (47-bit, the VM's errors)
int64_t addI(int64_t, int64_t); int64_t subI(int64_t, int64_t); int64_t mulI(int64_t, int64_t);
int64_t divI(VM*, int64_t, int64_t);   // b == 0: vm->divideValues(INT_VAL(a), INT_VAL(b)) raises or gives
int64_t modI(VM*, int64_t, int64_t);
int64_t negI(int64_t);

// Floats
double divF(VM*, double, double);       // almost-zero divisor: vm->divideValues on the boxed pair, unboxed
double modF(VM*, double, double);
bool eqF(double, double); bool neF(double, double);   // FEqual / FNotEqual applyCond

// A T? value boxed: the number, or the VM's own error for this operation
enum class Op : uint8_t { Add, Sub, Mul, Div, Mod, Less, LessEqual, Greater, GreaterEqual };
double floatOf(VM*, Value v, Op op);    // IS_DOUBLE: it; IS_INT: converted; none: vm-><op>Values(v, INT_VAL(0)) and fail if it returned
int64_t intOf(VM*, Value v, Op op);
bool equalV(VM*, Value a, Value b);     // FEqual::applyCond
bool truthy(VM*, Value v);              // isValueTrue

// Lists, by the VM's rules
Value elem(VM*, Value list, int64_t index);                 // borrowed: negative from the end, none past either end
Value walkAt(VM*, Value list, int64_t index);               // borrowed; a resized walk's read: past the end, op_table_at's "Vector index out of bounds"
void setElem(VM*, Value list, int64_t index, Value value);  // takes value's reference; past the end: what op_set_index_decoded does
void push(VM*, Value list, Value value);                    // takes value's reference
int64_t length(VM*, Value v);                               // len()
struct ListView { const Value* data; int64_t size; ListView(VM*, Value list); };   // a stable walk: read once

// Tables (plain __Table, no metamethod: the pass refuses one otherwise)
Value tableGet(VM*, Value table, Value key);                // borrowed; int and string keys; none when missing
void tableSet(VM*, Value table, Value key, Value value);    // takes value's reference

// Owning a heap value in a C++ local, as a VM slot owns it
class Ref {   // retains on copy and construct-from-borrowed, releases on destroy and reassign
public:
    Ref(); Ref(VM*, Value borrowed); static Ref owned(VM*, Value); Ref(const Ref&); Ref& operator=(const Ref&); ~Ref();
    Value get() const;
};

// Conversions (the specifier's): phase 1's VM::convertValue, its error through fail()
void convertArg(VM*, Value& arg, const TypeSpec& type);   // in place; the type resolved once by the generated file (internType)
void checkDistinct(Value earlier, Value later, const char* message);
int64_t toIntChecked(double);   // a specifier's float -> int: trunc, the range error of phase 1
```

**Tests** (`TEST(AotRuntime, ...)`). Each compares a helper with the VM's own operation on a grid
of operands: `{0, 1, -1, 7, 2^46-1, -2^46}` for ints, and `{0.0, 1e-7, -2.5, 3.0, 1e300}` for
floats.
- `IntsMatchTheKernels`: for every pair, `addI`/`subI`/`mulI`/`divI`/`modI` give the same value as
  `FAdd::apply` and the others, or both throw. (The VM side is wrapped in try/catch; an overflow
  throws through `throwIntOverflow`.)
- `FloatsMatchTheKernels`: `divF` and `modF` against `FDivide`/`FModulo`, including `1.0 / 1e-7`
  (almost zero: the slow path). `eqF` against `FEqual::applyCond`.
- `NoneRaisesTheVmsError`: `floatOf(vm, NoneValue, Op::Add)` throws a `std::runtime_error` whose
  `what()` is the same text `vm.addValues(NoneValue, INT_VAL(0))` throws.
- `ElemFollowsTheVm`: on `[1, 2, 3]`, `elem` at `-1` is 3, and at 3 and at -4 it is none.
  `walkAt` at 2 is 3, and at 3 throws `Vector index out of bounds`.
- `ListViewSeesTheElements`: on `[1.5, 2.5]`, `size` is 2 and `AS_DOUBLE(data[1])` is 2.5.
- `ConvertArgInPlace`: `[1, 2]` through `convertArg` with `*internType("[float]")` holds `1.0` and
  `2.0`. `[1, "a"]` fails with `convertValue`'s message.
- `RefCounts`: a `Ref` built from a list adds 1 to its count (read through `vm.pools.countOf`);
  copying adds 1; destroying both brings it back.

**Steps:**
- [ ] Red: `cd /release && make -j4 test_compiler` fails to compile (no `aot_runtime.h`).
- [ ] Green: `./test_compiler --gtest_filter='AotRuntime.*'`, then all of `./test_compiler`.
- [ ] Commit: `PgScript: aot_runtime.h, the VM's rules for generated C++`.

---

### Task 5: `gen_natives.pg` for scalars, control flow and calls; the build step; `test_aot`

**How it works.** The build runs the compile, then the generator, then compiles what it wrote into
the target:

![At build time: game.pg, PgCompilerBootstrap --typed-natives, natives/game.sz, tools/gen_natives.pg, natives/game.natives.cpp, the game's binary](figures/typed-natives-phase3/build.svg)

Inside the generator, the file is written in this order, so that functions calling each other in
any order compile:

![gen_natives.pg: sz.parse, each Native, declare every Function, define each, statements, expressions, the entry, the registration, the .cpp](figures/typed-natives-phase3/generator.svg)

**How it's built:**
1. **The tool's shape.** `gen_natives.pg` is one PgScript file: `main` reads the arguments, then
   `emitFile`, `emitFunction`, `emitStatement`, `emitExpression`, `emitEntry`. Each returns
   strings joined by the caller. It writes the file once, at the end, with `writeFile`.
2. **C++ types by type text:**

   | Type text | A local or parameter | A temporary |
   |---|---|---|
   | `int` | `int64_t` | `int64_t` |
   | `float` | `double` | `double` |
   | `bool` | `bool` | `bool` |
   | `none` (a statement's value) | nothing | nothing |
   | `string`, `[T]`, `{T}`, any `T?` | `pg::aot::Ref` | `pg::Value`, read borrowed |

   A type the pass would have refused never reaches the generator. Meeting one is a generator
   error naming the function and line.
3. **Expressions,** by node and types:

   | Node | Generated |
   |---|---|
   | int and float mixed | the int side `static_cast<double>` |
   | `+ - *` on ints / on floats | `addI`/`subI`/`mulI` / the C++ operator |
   | `/`, `%` | `divI`/`modI`/`divF`/`modF` |
   | comparisons | C++ for ints and float orderings; `eqF`/`neF` for float equality; `equalV` for anything boxed |
   | an operand typed `T?` (boxed) | `floatOf`/`intOf` with the operation's `Op` |
   | `and`/`or` | `&&`/`||` on bools; boxed operands through `truthy`, keeping the value chosen |
   | `Incr` | `addI(x, 1)` or `x + 1.0` |
   | `Call` to `script` | the C++ function by `fn` |
   | `Call` to `native` | `sqrt sin cos tan asin acos atan atan2 abs toFloat toInt`: the `std::` function or a cast, exactly as the C++ body computes it; any other native through `vm->findGlobal(name)`'s `NativeFunction` with boxed arguments |
   | `Call` to `list` | `push`/`length`/the element reads |

4. **Statements** map one to one.
   - **`aot::line`.** A statement writes `pg::aot::line = <line>;` first only when it can fail:
     when it holds an int operation, a division, a boxed operand, a conversion, a list or table
     write, or a call. `canFail(node)` is one recursive walk over the node.
   - **The entry** always writes the function's line before its conversions.
5. **The entry, per native:**
   1. Convert `args` by the specifiers, in order: `checkDistinct` before each list or table
      conversion, with the phase 1 message text (from the typed AST's names and types).
   2. Build the parameters' `Ref`s and call the function.
   3. Box the result.
   4. Catch `std::exception` and rethrow it with the line suffix.

   Each specifier's type is a namespace-scope `const pg::TypeSpec* const type_<k> =
   pg::internType("<text>")`, one per distinct text.
6. **The registration,** last in the file:
   `const bool registered_<stem> = (pg::aot::AotRegistry::instance().add("<name>", "<hash>", &entry_<id>), true);`.
7. **The build step.** `pg_typed_natives(<target> <name> <entry.pg> [DEPENDS <other .pg>...])`
   adds a custom command that:
   1. runs `PgCompilerBootstrap -O3 --typed-natives ${CMAKE_BINARY_DIR}/natives/<name>.sz <entry.pg>`;
   2. runs the generator into `${CMAKE_BINARY_DIR}/natives/<name>.natives.cpp`;
   3. adds that file to the target's sources.

   Its DEPENDS are the scripts, `/tools/gen_natives.pg` and `PgCompilerBootstrap`.
8. **`test_aot`** links `ColumbaEngineMinimal` and gtest, and calls `pg_typed_natives` for each
   script in `/test/pgcompiler/aot/scripts/`. For each script, `test_aot_natives.cc` checks
   that output and errors match with the natives and without (the worked example's step 7):
   - It runs the script with `AotRegistry::instance().setEnabled(false)`, then `true`, through an
     `EntitySystem::setupVm` VM at O3.
   - `testOutput` must be byte-identical.
   - For a failing script, the first line of the error message and the result must be equal.
   - With the natives enabled, it checks they actually ran: the info log `native fun '<f>': C++`
     must show.

**Files:**
- Create: `/tools/gen_natives.pg`, `/cmake/typed_natives.cmake` (included from `/CMakeLists.txt`
  near `PgCompilerBootstrap`), `/test/pgcompiler/aot/test_aot_natives.cc`,
  `/test/pgcompiler/aot/scripts/*.pg`.
- Modify: `/CMakeLists.txt`, a new target `test_aot`.

**Interfaces:**
- **Run as** `PgCompilerBootstrap /tools/gen_natives.pg <in.sz> <out.cpp> <stem>`.
- It writes one `.cpp` shaped as the worked example's step 5:
  - the two includes;
  - the `type_<k>` constants;
  - one C++ function per typed-AST `Function`, `<ret> <id>(pg::VM* vm, <params>)`, in an anonymous
    namespace, declared first and defined after;
  - one entry per native;
  - the registration.

**Tests:** test scripts in `/test/pgcompiler/aot/scripts/`, each printing through
`__dprint(toString(...))`:
- `pi.pg`: `computePi` from phase 2's test, `native`, called with 1000, 0, 1.
- `ints.pg`: `native fun collatz(n: int): int` counting steps; `native fun big(): int` multiplying
  until overflow. The second fails, and its error must match.
- `calls.pg` (Review Focus 3): `fun key(a: int, b: int): int { return a * 10000 + b }` and a
  `native fun` summing `key(i, i)` for 10 000 i; plus a `native fun fact(n: int): int` calling
  itself to depth 2000.
- `floats.pg`: a float division by `1e-7` (slow path), a `0.1 + 0.2 == 0.3` (almost equal: true),
  and a float division by `0.0` (its VM result, whatever it is).
- `strings.pg`: a `native fun` returning `"tab\there \"quoted\"\n"`, printed: the `String` node's
  `c` pasted between quotes.
- `lines.pg`: a native whose third statement divides an int by zero. The error's `[line n]` is
  that statement's line. A statement without anything that can fail in front of it doesn't move
  it.

**Steps:**
- [ ] Red: write the scripts and `test_aot_natives.cc`; `cd /release && make -j4 test_aot` fails
  (no generator).
- [ ] Green: `./test_aot` passes: all six scripts identical with the natives, and the `C++` log
  seen for each `native fun`. Then all of `./test_compiler`.
- [ ] Commit: `PgScript: gen_natives.pg writes C++ for native funs; test_aot runs them against the interpreter`.

---

### Task 6: Lists, typed parameters and failure clean-up

**How it works.** A for-in over a list is written by its `walk` (Task 2). Both walks read the size
once, as the VM does. Only a stable one may also keep where the elements are:

![for (var x : xs): ForIn.walk, stable: ListView once and data[i]; resized: the size once, walkAt(i) checked each pass](figures/typed-natives-phase3/for-in.svg)

The two side by side:

<table><tr><th><code>stable</code></th><th><code>resized</code></th></tr><tr><td>

```cpp
const pg::aot::ListView walked(vm, xs.get());
for (int64_t i = 0; i < walked.size; ++i)
{
    const double x = pg::AS_DOUBLE(walked.data[i]);
    ...
}
```

</td><td>

```cpp
const pg::aot::Ref walkedRef(vm, xs.get());   // only if the body assigns xs
const int64_t size = pg::aot::length(vm, walkedRef.get());
for (int64_t i = 0; i < size; ++i)
{
    pg::aot::line = 6;   // the for-in's line: a read past the end is its error
    const double x = pg::AS_DOUBLE(pg::aot::walkAt(vm, walkedRef.get(), i));
    ...
}
```

</td></tr></table>

**How it's built:**
1. **For-in over a list.**
   - **`stable`:** a `ListView` before the loop, and `data[i]` in it. No check: nothing in the
     body changes the list's length.
   - **`resized`:** the size read once, then each pass sets the for-in's line and reads through
     `walkAt`. A list that shrank under the walk raises the VM's error at the VM's line. A list
     that grew is read where it now stands.
   - **Who holds the list.** When the body assigns the walked local, or the iterable isn't a local
     at all, the loop holds its own `Ref` first, as `emitForIn`'s hidden `__table` does. Otherwise
     the local's own `Ref` keeps the list alive.
   - **The element** is read as the key's type: `AS_DOUBLE` for float, `AS_INT` for int, a `Ref`
     for a heap value.
2. **The rest of the lists:**
   - a list literal is `vm->createVector()` into a `Ref::owned`;
   - `Index`/`SetIndex` on a list are `elem`/`setElem`, plus `push` and `len`;
   - a write into a `[float]` boxes with `makeFloatValue`.
3. **List parameters** are converted in place at the entry, each after its `checkDistinct`s
   (Task 5, point 5).

**Files:**
- Modify: `/tools/gen_natives.pg`.
- Add: `/test/pgcompiler/aot/scripts/lists.pg`, `matmul.pg`, `sum_squares.pg`, `mean.pg`,
  `failing_loop.pg`, `same_list_twice.pg`, `walks.pg`.

**Tests:**
- `sum_squares.pg`: the worked example, as it stands above. Output `14`, then `1.000000`.
- `mean.pg`: `typed_specifiers.pg`'s `mean`, plus a print of `data[0]` after the call (converted in
  place: `1.000000`).
- `matmul.pg`: phase 2's `multiply`, `native`, on 12×12, printing the sum of `C`.
- `lists.pg`: build a list with `push` in a native, read it back with `for-in`, print it, and read
  past the end (none, printed).
- `walks.pg` (Review Focus 6):
  - `for (var x : xs) xs.push(x * 2.0)` on `[1.0, 2.0]`, printing `len(xs)` after: 4. The walk ran
    2 passes, as the VM's.
  - `for (var x : xs) { xs = [9.0]; total = total + x }` on `[1.0, 2.0]`: 3.0. The loop's own
    `Ref` kept the first list.
  - `for (var x : xs) { total = total + x; xs.pop() }` on `[1.0, 2.0, 3.0]`: the error
    `Vector index out of bounds` on the third pass, at the for-in's line, as the interpreter's.
- `failing_loop.pg` (Review Focus 1): a native building a list, then failing at iteration 3 on
  `none + 1.0`. The script calls it in a `while` with a `__dprint` before each call, and the test
  runs it 3 times on one VM. The error must match at each run, and `vm.getTotalTrackedObjects()`
  must be the same after runs 2 and 3.
- `same_list_twice.pg` (Review Focus 4): `native fun f(xs: [float], ys: [int]) { }` with
  `var l = [1]` and `f(l, l)`. The error must be `the same list is 'xs: [float]' and 'ys: [int]'`.

**Steps:**
- [ ] Red: `make -j4 test_aot && ./test_aot`: the new scripts fail.
- [ ] Green: `./test_aot` passes, then all of `./test_compiler`. Compare
  `natives/sum_squares.natives.cpp` with the worked example's step 5. It must have the same shape
  (names may differ). Where it differs in substance, update the worked example in this plan so it
  stays true.
- [ ] Commit: `PgScript: native funs on lists: reads, writes, push, for-in by its walk, conversions at entry`.

---

### Task 7: Tables, globals and the boids loop; speed against the experiment

**How it's built:**
1. **Tables:** `tableGet`/`tableSet` for `{T}` and for literal tables, with int and string keys.
2. **A program that names a metamethod.** `type_inference.cpp` refuses a `native fun` that reads or
   writes a table (`Index`/`SetIndex`/`Field`/`SetField` on a `{T}` or table value) when
   `ProgramView::namesMetamethod` is true. The message is
   `a table cannot be read in a native fun when the program names a metamethod`. The generated
   code doesn't run `__get`/`__set`, so this keeps "same behaviour".
3. **Globals.** A const of a literal is written as its value, from the typed AST. A native variable
   (`PI`) is read once at the entry through `vm->findGlobal`; the types say it's a float.
4. **`print` and other signed natives** go through the boxed call.

**Files:**
- Modify: `/tools/gen_natives.pg`, `/src/Engine/Compiler/ast/pass/type_inference.cpp`.
- Add:
  - `/test/pgcompiler/aot/scripts/boids.pg`, the neighbour loop from phase 2's
    `TypeInferencePass.TypedCodeCompiles`, on 300 boids;
  - `/benchmark/aot_experiment/natives/{pi,matmul,boids}.pg`, the three bench scripts with their
    hot functions marked `native` and specified, and a target `aot_natives_bench` built with
    `pg_typed_natives`. It runs each of the three interpreted (`setEnabled(false)`) and natively,
    and prints both times the way the experiment's scripts do.

**Tests:**
- `boids.pg` in `test_aot`: the outputs (positions and velocities after one step) must be
  bit-identical between the two runs.
- `TEST(TypeInferencePass, ATableWithMetamethodsIsRefused)` in `test_type_inference.cc`.

**The speed goal** (design goal 5): each of pi 5M, matmul 150 and boids 4000 within 20% of the
hand-written typed times in `/benchmark/aot_experiment/README.md`.

| Loop | Hand-written typed, over the interpreter | Generated must reach |
|---|---|---|
| pi 5M | 24.5x | ≥ 19.6x |
| matmul 150 | 9.5x | ≥ 7.6x |
| boids 4000 | 5.8x | ≥ 4.6x |

**Steps:**
- [ ] Red: `make -j4 test_aot test_compiler`: `boids.pg` and the refusal test fail.
- [ ] Green: `./test_aot` and `./test_compiler` pass.
- [ ] Measure: `taskset -c 3 ./aot_natives_bench`.
  - Record the numbers in the README.
  - Add a bar figure of the three loops (interpreted, generated, hand-written) to
    `figures/typed-natives-phase3/figures.pg`, with the Writer's `charts.pg`.
  - A loop that misses by more than 20%: profile it (`perf record`) and say why in the README.
    matmul's `elem` checks (see "What the generated code costs") are the first suspect. Don't tune
    the generator in this task.
**As measured (2026-12-03):** pi 13.2x, matmul 7.6x, boids 4.0x; why, in
`/benchmark/aot_experiment/README.md`.

![Speedup over the O3 interpreter: generated 13.2x, 7.6x, 4.0x against hand-written 24.5x, 9.5x, 5.8x](figures/typed-natives-phase3/speed.svg)

- [ ] Commit: `PgScript: native funs on tables and globals; the experiment's three loops generated`.

---

### Task 8: Whole-suite check and as-built notes

- [ ] `cd /release && make -j4 test_compiler test_aot test_chronicle PgCompilerBootstrap pgscript_run`: exit 0.
- [ ] `./test_compiler`, `./test_aot` and `./test_chronicle` pass. From the repo root,
  `bash benchmark/comparisons/script/check_semantics.sh` passes.
- [ ] In `/em-nothreads`, `make ChronicleWeb` still builds. Chronicle has no `native fun`, so this
  only proves the build step stays out of targets that don't ask for it.
- [ ] Add a "Phase 3 as built" note under the design's sections 6–7. It covers:
  - the typed AST's version;
  - the helper names;
  - the walks, and how many for-ins the tests and benches found stable;
  - the measured speeds;
  - any string Task 1's probe refused;
  - what differed from the text.

  Commit: `Design: typed natives, phase 3 as built`.
