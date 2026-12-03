# Typed natives: PgScript functions compiled to C++ ahead of time

Date: 2026-12-01
Branch: `Chronicle` (ColumbaEngine repo, local tree `/home/corse/Documents/PgEngine`)

## Why

The interpreter can't go much faster on numeric loops. In the 2026-12-01 experiment, three loops were
hand-written as C++ natives and timed against the O3 interpreter in the same process (pinned, best
of 5–7 runs, results bit-identical):

| Loop | Untyped C++ (boxed values, VM kernels, no dispatch) | Typed C++ (ints and floats unboxed) | Plain C++ |
|---|---|---|---|
| `compute_pi`, 5M iterations | 4.8–5x | 24.5x | 24.5–26x |
| `matmul` 150×150 | 2.3x | 9.5x (18x without overflow checks) | 28x |
| boids neighbour loop, 4000 boids | 1.8x | 5.8x | 9x |

Most of the gain comes from knowing the types, not from removing dispatch. This design covers how
the compiler learns those types, and how a function the author marks becomes generated C++ that is
compiled into the game. The end goal, as the user put it: generate AOT C++ natives so scripts run
faster.

The experiment's code and results are in `/benchmark/aot_experiment/`. Its typed times are the
baseline for goal 5. What it showed about semantics is in "Same behaviour" below.

## Goals

1. **`native fun`.** A top-level function the author marks is compiled to C++ by the build and runs
   as a native in the game, with the same behaviour as when it is interpreted.
2. **Type specifiers.** `name: type` on parameters, `var`s and return types. A specifier converts
   the value where it enters when a conversion exists, and is a runtime error naming the line when
   none does. It means the same in the interpreter and in C++.
3. **A type inference pass.** It types every expression of a marked function from literals,
   operators, specifiers, native signatures and the ECS's C++ types. When something in a marked
   function can't be typed, the build fails and names the line and the value, so the author knows
   where a specifier is needed.
4. **Types from the C++ side.** Component fields and entity components are typed from the C++
   registry (`PropertyType` in `/src/Engine/Compiler/componentproxy.h`), and script-owned components
   (`ownComponent("Boid", "vx", 0.0, …)`) from their constant defaults.
5. **Speed.** The experiment's three loops, written as `native fun` with specifiers, come within 20%
   of the hand-written typed times. The boids sample's `step` marked `native` runs at least 4x faster
   than interpreted.

## Non-goals (this design)

- **Compiling unmarked code.** Everything the pass can type will be compiled automatically later
  (the user's plan: "grow it afterward"). This design only keeps the machinery able to do that.
- **Range facts that drop 47-bit overflow checks.** A later phase on the same walk. It was worth 2x on
  matmul.
- **Typed handlers in the decoder.** The interpreter applies specifiers' conversions, but picking typed
  fused handlers from the types comes later.
- **Lambdas, closures, classes, `this` and metamethods inside a marked function.** Lambdas, and so
  event handlers, come in a later phase: an event's typed values matter there.
- **Hot reload of natives.** Not a requirement (user, 2026-12-01).
- **Speculation with deoptimization.** Nothing in this design guesses a type and recovers when wrong.
  Every type is either proved or converted at a point the author chose (see "No guesses").

## Anti-goals

- **A native that behaves differently from the interpreted function.** Any difference in a result, an
  error or an error's line is a bug: the same script must mean the same thing whether its C++ ran or
  not.
- **A stale native running.** A native compiled from an older version of its function must never run
  for the new one.
- **Silent slow paths.** A marked function either compiles fully typed or the build says why. No
  marked function quietly falls back to boxed values.
- **Cost for code that uses none of this.** A script without `native` or specifiers compiles to the
  same bytecode as today.

## The user's decisions

- **Target:** game scripts like boids (numbers, lists, components) come first.
- **Writing C++ is acceptable for users,** but here it is generated automatically.
- **Opaque values get type specifiers** written by the author.
- **ECS values are typed** because they come from strongly typed C++: event parameters and component
  fields.
- **A specifier converts when a conversion exists** (int → float, float → int…), and is an error
  otherwise.
- **Only marked functions become natives at first;** this grows later to everything that is typed.
- **Approach B** (below).
- **Hot reload is not required.**
- **Linking:** a build links the generated natives when they are present. A Columba-only build (the
  runner) stays fully interpreted. An export build per project comes later, as its own design.
- **Script-owned component fields are typed by their default.** `move.vx = 1` on a field whose
  default is `0.0` stores `1.0`, in the interpreter too.
- **A list specifier converts the list in place.** The caller's list then holds `1.0`. Inside compiled
  code, a write into a typed list must already have the list's element type, or the build fails, so
  both engines agree without a VM change. One list entering as both `[float]` and `[int]` is a
  conversion error.

## Approaches

**A. Extend the O3 effects analysis** (`/src/Engine/Compiler/ast/analysis/ssa.cpp`) with operators
and a type per node.
- For: it reuses an SSA form with loop phis and whole-program call summaries.
- Against: the form holds values and stores, not statement order or branches, so it can't produce
  C++, and the emitter would need a second structure. It also runs over the whole program for
  effects.

**B. Type the AST in place, then emit C++ from the same AST (picked by the user).**
- For: PgScript's control flow is structured, so `while`/`for`/`if`/`break`/`continue` map one to
  one to C++. The C++ reads like the script and the C++ compiler does the optimizing. The set of types
  is small, so a walk that repeats each loop until its types settle is simple and fast.

**C. A new typed form for marked functions:** basic blocks of typed operations, inference on them,
and C++ written from the blocks.
- For: it's the best base for later optimizations.
- Against: it's the largest build, and the C++ comes out as unreadable `goto`s.

B was chosen: the emitter needs the structure anyway, and the range facts of the later phase fit the
same walk. C can be built later, from a working pipeline, if a pass ever needs it.

## How it works

### 1. Type specifiers in the language

**Syntax.** A specifier goes on parameters, `var` (and `const`) declarations and return types:

```
native fun step(dt: float, xs: [float], n: int): float { ... }
fun cellKey(cx: int, cy: int): int { return cx * 10000 + cy }
var pi: float = 0
```

The colon is already a token (`DPOINT`), used by table literals and `for (var j : list)`. A for-in
variable takes no specifier in this design; its type comes from the list.

**Types:**
- `int`, `float` (the VM's 64-bit float), `bool`, `string`, `any`;
- `[T]`, a list whose elements are `T`;
- `{T}`, a table whose values are `T`;
- `entity`;
- a component name such as `PositionComponent` or `Boid`;
- `T?`, which is `T` or `none`.

A C++ component's 32-bit `Float` field is a `float` to the script: it converts at the proxy, as the
proxy getters and setters already do.

**Conversions (my call on the exact table):**
- int → float: exact (ints are 47-bit).
- float → int: truncates and fails past the int range, exactly as `toInt` does
  (`/src/Engine/Helpers/algorithmmodule.h`).
- Anything to `any`: the value as it is.
- Everything else is an error naming the line and both types: a string to a number, none to a
  non-`?` type, a list to a number, bool to and from numbers. A string that happens to read as a
  number does not convert silently.

**Where conversions happen.** At a function's entry for each specified parameter, at each
assignment to a specified `var`, and at `return` for a specified return type. In the interpreter
this is a new opcode, `OP_Convert <type id>`, emitted by `AstCompiler`. Code without specifiers
emits no `OP_Convert`.

**List and table specifiers convert in place** (user's decision).
- **Entering.** `OP_Convert` with a `[T]` (or `{T}`) type scans the list and converts each element
  where it stands: `[1, 2.5]` entering as `[float]` becomes `[1.0, 2.5]` in the caller's list too. An
  element with no conversion is the conversion error, naming the line and the element's index. An
  element that is itself a list, under `[[T]]`, is converted the same way, one level down (two
  levels at most, as the types nest).
- **Writing.** Inside compiled code (a marked function and what's compiled along with it), a write
  into a typed list (`push`, `xs[i] = v`, `insert`) must already have its element type, or the build
  fails, naming the line and suggesting the conversion (`toFloat(…)`, or a float literal). This is
  what makes the two engines agree: the interpreter converts only at the specifier, the native
  assumes the type from there, and no compiled write can break it.
- **The same list twice.** One list entering twice with different element types (`xs: [float]` and
  `ys: [int]` given the same list) is a conversion error at the second entry. A list entering twice
  with the same type is scanned once.
- **Outside compiled code** nothing changes. A plain function may still write anything into the list
  between two calls; the next entry scans it again.
- **Between entry and return,** nothing else runs while a native runs, so the scan holds for the
  whole call.

**The Pratt front-end** (`CParser`) is legacy (user, 2026-12-01) and is not extended: a script using
`native` or specifiers fails to parse there, with no work done for it. The AST front-end is the
default.

**Phase 1 as built (2026-12-01).** Where the code says more than the text above:
- **`native` is a keyword** (`TOK_NATIVE`). No script used it as a name.
- **A typed `var` with no value.** A `var` without a value starts as the int `0`, not none, so
  `var x: float` gives `0.0`. Only `int`, `float` and `any` may go without a value. Any other type
  without one is the compile error `a specified var needs a value: <name>`.
- **A typed top-level `var` or `const`** converts at its declaration and at every assignment in the
  same file, including in functions written above it. Assignments from other files don't convert.
  The inference must never trust a global's type.
- **`entity` and component names** are phase 4's. Today they are the "unknown type" error.
- **The two opcodes.**
  - `OP_Convert <constantStrings index>` converts the top of the stack. The decoder resolves the
    text to an interned `TypeSpec`.
  - `OP_Check_Distinct <slot> <message index>` runs before a list or table conversion, against
    every typed local of the function with a different element type. For parameters, it checks only
    the parameters before it.
  - A parameter's conversion is `Get_Local`, the checks, `OP_Convert`, `Set_Local`, `Pop`.
- **Passes.**
  - FunctionInlining skips a function with a specifier.
  - StaticLoopEvaluation never tracks a typed `var`.
  - The effects analysis records a `[T]`/`{T}` specifier on a parameter or a `var` as a store of
    `AnyKey`.
  - The bytecode const passes stop at `OP_Convert` on their own.
- Tests: `/test/pgcompiler/scripts/typed/`, `test_typespec.cc`, `test_typed_syntax.cc`,
  `test_typed_conversions.cc`.

### 2. `native fun`

- Only a top-level `fun` can be marked `native`. `native` is a new keyword, valid only in front of a
  top-level `fun`.
- Every parameter of a marked function needs a specifier, because a marked function can be called
  from anywhere: a handler, the ECS, another native.
- Inside a marked function, the build refuses (each with file:line and the reason):
  - a closure or lambda, a nested `fun`, a class, `this`;
  - a call of a value;
  - a call of a script function that does not compile as well (below);
  - a native without a signature (section 4);
  - any value the pass can't type (section 3).
- **Functions it calls.** A top-level function the marked function calls, defined once and never
  rebound (as `RunOncePass`'s `keptOnce` already proves), is compiled along with it. It's typed
  with the argument types of each call, and becomes a private C++ function, specialized per set of
  argument types. If it doesn't type, the build fails.
  - Why there's no fallback: a native can't call back into a script function today, because the VM
    has no way for a native to run a closure and wait for its result. This differs from what I
    first proposed in the conversation ("the call goes back through the VM"); see "Calls made
    differently from the conversation" below.
- **Globals.** A `const` the compiler knows (folded today) is a constant. A native variable
  (`addNativeVariable`, such as `PI`) has the type of its value. Any other global is read and written
  through the VM by name, and a read needs a specifier (`var w: float = width`).
- **`print` and other natives** with a signature are allowed.
- **`any` is explicit boxing.** A value specified `any` (`var c: any = …`) stays a boxed `Value`.
  Operations on it go through the VM's own helpers, as the experiment's untyped version did. That is
  allowed because the author wrote it, so it's not a silent slow path.
- **Writes into fields the pass can't type** are allowed: writing a value into a component field
  whose type is `unknown` (Vector4D `colors`, for example) boxes the value and calls the property's
  setter, which takes a `Value` anyway. Only reads of such a field need a specifier.
- **What the boids sample needs** (my call: specifiers and `any` may be added to `step`, but its
  logic must not be rewritten):
  - `size()` is signed as returning `{int}`, so `bounds.width` is an int;
  - `PI` is a native variable;
  - `headingColour` is compiled along with `step` (a `[float]`);
  - `shape.colors = …` is a write into an untyped field.

### 3. The inference pass

**Where:** a new AST pass, `/src/Engine/Compiler/ast/pass/type_inference.{h,cpp}`. It runs on the
AST front-end at every optimization level whenever the program has a `native fun`, because meaning
must not depend on the level. It runs before `FunctionInlining` and the hoisting passes, so it sees
the code as written. Its results are kept by expression in a side table (`TypeFacts`, keyed by
`const Expression*` as `BodyIR::valueOf` is), and survive to the emitter step.

**A type** is a set of kinds: `int`, `float`, `bool`, `string`, `none`, `list(T)`, `table(T)`,
`entity`, `component(Name)`, `function(name)`, `unknown`. List and table element types nest at most
two levels deep; deeper is `unknown`. Joining two types is the union of their sets.

**The walk:**
- **Straight code:** it walks each marked function's statements in order, with a map from each local
  to its type at that point.
- **`if`/`else`:** both branches are walked from the same map and the results joined.
- **`and`/`or`:** treated as branches.
- **A loop** (`while`, `for`, `for-in`): the body is walked repeatedly from the header's map joined
  with the body's end and each `continue`, until the header map stops changing. The set of types is
  finite and the depth capped, so this stops (two or three rounds in practice). The map after the
  loop joins the header (the condition false) with every `break`.
- **Narrowing:** `x != none` and `x == none` in an `if` condition narrow `x` in the branch where
  they hold. That is how `var cell = grid[key]; if (cell != none) { for (var j : cell) ... }` types
  `cell` as `[int]` inside. No other narrowing in this design.
- **Expressions:**
  - Literals have their type.
  - Operators follow the kernels in `/tools/vm_ops_def.pg`: int + int is int (checked), anything
    with a float is float, int / int is int, comparisons are bool, `and`/`or` take the join of the
    two sides.
  - A specified `var`'s type is its specifier from its declaration on.
  - A read `xs[i]` is the list's element type joined with `none` (reading past the end gives none),
    unless the index is proved inside the list. In this design, nothing proves that, so element
    reads are `T?` (written `float?` for a `[float]`).
  - A `T?` is accepted wherever it's used as an operand: arithmetic, comparisons, an index, an
    argument of a signed native. The native tests for none (one compare). In the none case, it boxes
    the operands and calls the VM's own helper for that operation (`vm->addValues`,
    `vm->lessValues`…), so whatever the interpreter does with none (an error, or a result), the native
    does exactly the same. The result type is then the operation's type for `T`; a none case that
    returns instead of raising makes the result's type a join and gets the same treatment
    downstream. Assigning a `T?` to a specified `var` converts it (none to a non-`?` type is the
    conversion error).
- **A local list or table made in the function** (`var xs = []`, `var grid = {}`): its element type is
  the join of everything the function writes into it (`push`, `xs[i] = v`, `insert`). This holds as
  long as it isn't handed to something that could write it: a call the O3 effects analysis
  (`ProgramEffects`) doesn't clear, a store into another table, a global. Otherwise it's `unknown`
  and needs a specifier.
- **What counts as "fully typed".** Every expression whose value is used must have exactly one kind,
  or `T?` where the code first narrows it or converts it. A union like int|float is refused, with a
  message suggesting the specifier (`var pi: float = 0`).

**Diagnostics:** one error per untyped value, with file:line, the name or the expression's text, the
kinds found, and a suggested specifier when there is one.

**Tests** read a dump of `TypeFacts` (type per expression and per local at each point), the way the
effects analysis has `BodyIR::dump()`.

**Phase 2 as built (2026-12-01).** Where the code says more than the text above.

**Where it lives.**
- The lattice: `/src/Engine/Compiler/ast/analysis/types.h`.
- The typer: `typer.h` beside it, with `ProgramTypes` and `FunctionTypes`. `FunctionTypes` holds
  this section's `TypeFacts`.
- The pass: `/src/Engine/Compiler/ast/pass/type_inference.h`, registered right after
  ProgramConstsPass at every level.

**The lattice.**
- `unknown` absorbs every other kind: `unknown?` is just `unknown`.
- Elements nest two levels; deeper is unknown.

**Sites.**
- Each list or table literal of a function is a site. Every variable holding it shares the site's
  element type, which is how `grid[k] = cell; cell.push(i)` types `grid[k]` as `[int]?`.
- A site escapes, and its elements become `unknown`, when it is assigned to a global, stored into a
  list or table not made in the function, or given to any call but a list native.
  - Given to a script function, it escapes too, because the callee may keep it or convert it in
    place. The callee sees it as a fixed `[element]`.
  - A specifier's conversion writes the specifier's element into the site, at a `var` and at an
    assignment to a typed local.
- A list or table is one type whatever its elements: C++ holds it boxed. A read of an unknown element
  is told where it's read.
- **Loop variables.** `for (var x : list)` gives the elements as they are, none included. Over a table
  it gives the keys (`int|string`); over a string, strings.

**Rounds.**
- A loop is walked until its header stops changing, at most 8 rounds; what still changes after
  that is unknown.
- The whole body is walked again until its sites and returns settle, also at most 8 rounds. At the
  cap, every site escapes and the returns are unknown.
- **Locals are kept by declaration:** a second `var x` is `x#2`, so a shadowed or reused name is
  typed on its own.
- **Assigning a typed local** gives it its specifier's type again, which ends any narrowing.

**Calls.**
- A script function defined once and never written is typed once for each set of argument types,
  keyed by its effective parameter types (specifier, else given).
- Recursion needs a return type.
- A native is typed by its signature, declared where it is registered (`"float(float)"`,
  `"int(int)|float(float)"`, `print`'s `"none(any...)"`).
  - A `float` parameter takes an int.
  - Arguments no overload takes are told (`'sqrt' does not take (float, float)`).
  - A name the program rebinds (`var len = ...`) is not that native.
- `push`/`insert` give the list back.
- Only the specializations the last round calls are checked, through `CallFact::callee`.

**Globals.**
- A top-level `const NAME = <literal>` of the file has the literal's type, but only when the file
  declares it once and assigns it nowhere.
- A `var` that ProgramConstsPass proves a const counts too (O3 only). So at O3 a `native fun` reading
  it compiles, while O0 asks for a specifier. That's the user's call (2026-12-01): an optimization
  only O3 has is fine as long as it is sound and keeps the program's meaning.
- A native variable (`PI`) has its value's type. Anything else is unknown, including a global the
  host defined. A read of an unknown global is told.

**The pass.**
- It changes nothing, and returns at once for a file with no `native fun`.
- A `native fun` with an unspecified parameter is left to the compiler's own phase 1 message.
- A `native fun` without a return type must return one type (`'f' returns int|float: give it a
  return type`).
- **Messages** read `<file>:<line>: native fun '<f>': <what>`, with expressions written as in the
  source. A union is told on the local first, and again only where it was made, not on every
  expression made from it.

**Boids** needed only its parameter specifiers and `cellKey(cx: int, cy: int): int` to type fully;
`TypeInferencePass.TypedCodeCompiles` checks it.

**`--dump-ssa`** writes each value's type after it (`%8 = field %0 *   : float?`).

### 4. Natives' signatures

A native can be called from a marked function only if it declares a signature where it is
registered:

```
addNativeFunction("sqrt", nativeSqrt, "float(float)")
```

That means a new optional argument to `NativeModule::addNativeFunction` and `VM::defineNative`. The
signature grammar is left to the builder; it needs to cover lists, `T?` and a few overloads (`abs`
of int is int, of float is float).

The first set covers what the three bench loops and boids' `step` call:
- `sqrt`, `cos`, `sin`, `atan2`, `abs`;
- `toFloat`, `toInt`, `len`, `size`;
- `getEntities`;
- the list methods `push`, `pop`, `insert`, `removeAt`;
- `print`.

For a signed native, the emitter can also be given an inline C++ form (`std::sqrt(a)`), so the call
skips the boxed call path. That table lives with the emitter (section 6).

### 5. ECS types

- **C++ components.** `entity["PositionComponent"]` with a constant string has type
  `component(PositionComponent)`. Its fields' types come from the registry's `PropertyMetadata::type`
  (Float/Double → `float`, Int/UnsignedInt → `int`, Bool → `bool`, String → `string`). Vector3D,
  Vector4D, UniqueId, Enum and Custom are `unknown` in this design.
  - The registry has to exist at compile time. So the build compiles a game's scripts in a process
    where the game's components are registered, the way `ChronicleRules` does
    (`/examples/Chronicle/precompile.cpp`).
- **Script-owned components.** An `ownComponent("Boid", "vx", 0.0, …)` call with constant arguments
  gives each field the type of its default. That covers the call on a `createSystem(...)` chain and
  on any variable holding a system (boids writes `flock.ownComponent(...)`). A non-constant default
  makes that field `unknown`.
  - **Typed by its default** (user's decision). Today `setStandardComponentProperty`
    (`/src/Engine/Compiler/componentproxy.cpp`) stores whatever was last written. From now on, a
    field whose default is an int, a float, a bool or a string keeps that type: every write
    converts by the specifier rules (section 1), and a value with no conversion is a runtime error
    naming the component and the field. That covers `move.vx = 1`, which stores `1.0`, and
    `attachComp("Boid", "vx", 5)`. It holds in the interpreter as much as in natives, so a typed read
    needs no check.
  - A field whose default is none, a list or a table keeps today's behaviour, and is `unknown` to the
    pass.
  - This changes what existing scripts see. A script that relied on storing an int in a float field
    now gets a float, and one that stored a string there gets an error. Phase 4 runs the Columba
    samples, the editor's projects and Chronicle's tests to find any.
  - "Anywhere in the program" means the game's whole program as seen from its entry script, which
    imports the rest. In boids, `step` is in `flock.pg` but `ownComponent` is in `main.pg`. So the
    `--typed-natives` step compiles from the entry script (section 6).
  - The registry entry of a native records the component field types it was compiled against. When
    the native is defined (section 7), it compares them once with the types the ECS declares at that
    point. On a mismatch, it is not used: the function is interpreted, and a warning names the field.
- `getEntities("Boid")` is `[entity]`.
- **Reads and writes** of a typed component field compile to the property's getter/setter function
  pointers. The value is unboxed with no check, because its type is known. The setter still fires
  change events.

### 6. Emitting C++

- **The compiler step.** The compiler (CLI flag `--typed-natives <out.json>`), run on a game's entry
  script with the game's components registered, writes, for each marked function anywhere in the
  program and each function compiled along with it:
  - its typed AST as JSON (the `json` module exists);
  - its file, its line numbers;
  - its hash (section 7).
- **The generator.** A PgScript tool, `/tools/gen_natives.pg`, run by `PgCompilerBootstrap`, turns
  that JSON into one `<script>.natives.cpp` per script file. This follows the user's rule that
  code generators and build tools are written in PgScript (my reading: it applies to this generator
  as it did to `gen_vm_ops.pg`).
- **The runtime header.** The generated code calls helpers in a header,
  `/src/Engine/Compiler/aot/aot_runtime.h`: checked int ops, the list read and write rules,
  conversions with their errors, float division with the almost-zero rule. Those helpers use the
  same kernels as the VM (`checkedInt`, `checkedMultiply`, `areNotAlmostEqual`), so the two can't
  drift. The experiment's helpers are a starting point.
- **What the generated code looks like.** Locals typed `int` or `float` are `int64_t` or `double`,
  and lists are `ObjVector*`. Entering the native, a parameter is converted by its specifier.
  Leaving, the result is boxed. A runtime error is thrown with the file:line of the expression that
  failed.
- **The build** (CMake): the game's scripts → JSON → `.natives.cpp` → compiled into the game, natively
  and with emscripten for the web build. A game without `native fun` skips the step.
- **Linking** (user's decision). A build links the generated natives when they are present. The
  Columba runner links none and stays fully interpreted; a per-project export build that would give
  a Columba project its natives is a later design.
- **Where goal 5's boids number is measured.** Since the runner stays interpreted, boids' `step` is
  measured in a host that links its natives: a headless test or bench executable that registers the
  sample's components, runs `flock.pg`'s `step` interpreted and native on the same flock, and checks
  the results match (my call).

### 7. Running a native

- **The registry.** The generated file registers each native in a process-wide registry: (script
  path, function name, hash) → `NativeFn`.
- **The hash** covers:
  - the source text of the marked function and of each function compiled along with it;
  - the component and native signatures it used;
  - the generator's version.
- **The swap happens when the function is defined, in the VM, not in the compiler.**
  - `AstCompiler` compiles a `native fun`'s body to bytecode as usual, with its conversions. It
    defines it with a new op (or an operand of the define) that carries the (script path, name,
    hash) reference as constants.
  - When that define runs, the VM looks the reference up in the registry. If it's found and the
    component check above passes, it defines the global as the native. Otherwise it defines the
    closure, and logs at info level that the native is missing or stale.
  - This works the same for a script compiled from source, for a `.pgc` (imports prefer a `.pgc`
    beside the `.pg`, `/src/Engine/Compiler/cparser.cpp:1530`; Chronicle's web build ships them),
    and for the ECS's cached bytecode (`prepareCachedFunction`).
  - A host without the native just runs the bytecode.
  - A stale native never runs (anti-goal).
  - The Columba runner, with no generated C++, simply interprets marked functions.
- **Errors.** A runtime error raised in a native reaches the VM as a native's error does today, with
  the file:line of the failing expression in its message.

**Phase 3 as built (2026-12-03).** Plan: `/docs/superpowers/plans/2026-12-01-typed-natives-phase3-cpp.md`
(commits 4fcd259d..8efa9b30). Where the code says more than, or other than, sections 6–7:
- **The typed AST is `.sz`, not JSON** (the user's rule), `AotVersion` 1, written by
  `/src/Engine/Compiler/aot/typed_sz.{h,cpp}` and read by the `sz` PgScript module
  (`/src/Engine/Helpers/szmodule.{h,cpp}`: `parse`, `stringify`, `check`; a class in `__className`).
  `PgCompilerBootstrap --typed-natives <file>` writes it.
- **The registry key is (name, hash), not (script path, name, hash).** The `Native` holds no file
  name: the path a script was reached by (the build's, the game's, `<script>`) changed the hash, and
  nothing swapped. The hash is FNV-1a 64 of the `Native` text without its `hash`. It covers lines
  and every reached function; native signatures and the generator's version are not in it
  (`AotVersion` stands for a change of the typed AST's meaning).
- **The op** is `OP_Native_Or_Closure` (`[closure, name, hash]` → the native or the closure),
  emitted by `AstCompiler::emitNativeSwap` after the closure, before the define, in both define
  paths. It logs `native fun '<f>': C++` or `... interpreted (no C++ for it)` at info level. Its
  handler is in `aot/registry.cpp`; `AotRegistry::setEnabled(false)` is the tests' interpreted run.
- **The helpers** are `/src/Engine/Compiler/aot/aot_runtime.h`: ints (`addI` `subI` `mulI` `divI`
  `modI` `negI`), floats (`divF` `modF` `eqF` `neF`), boxed operands (`floatOf` `intOf` `equalV`
  `truthy` `compareV` `applyV`), lists (`elem` `walkAt` `setElem` `setIndexed` `push` `pushed`
  `length` `newList` `ListView`), tables (`tableGet` `tableSet` `fieldGet` `fieldSet` `newTable`),
  `global`, `Ref`, `convertArg` `checkDistinct` `toIntChecked`, `f64` `makeString` `postStep`
  `callNative`, `line` and `fail`. A slow path calls the VM's own `*Values` function.
- **The generator** is `/tools/gen_natives.pg`; the build step `pg_typed_natives` is
  `/cmake/typed_natives.cmake`; `test_aot` runs each script of `/test/pgcompiler/aot/scripts`
  with its C++ and without (17 tests).
- **For-in walks.** The typed AST marks a for-in over a list `stable` (nothing in its body, or the
  functions it calls, resizes a list that may be the walked one) or `resized`. A stable walk reads
  the size and where the elements are once (`ListView`); a resized one reads the size once and each
  element through `walkAt`, whose past-the-end is `op_table_at`'s `Vector index out of bounds` (what
  the VM raises when the body pops the list it walks). A local counts as fresh (a list of its own,
  not the walked one) only when every value it holds is a list literal and it is never read as a
  bare value (`var zs = ys`, `t.l = ys`, `g(ys)`). Elements are read checked (`floatOf`, `intOf`,
  `boolOf`): a list can enter both at the top and nested in a table under another type, which phase
  1's distinctness check does not see; the interpreter then goes on with the other type, the C++
  raises `a float where an int is needed` (a divergence kept, never a misread).
- **Order.** Where one operand or argument has an effect another could see, the generated code
  binds them in order in a braced `std::tuple` (left to right, as the VM). **Depth and lines.**
  Each generated function holds a `pg::aot::Frame`: past the VM's FRAMES_MAX with the VM's frames it
  raises `Stack overflow`, and on return it gives the caller its line back. **A stale build** (C++
  under the name, another hash) is a warning, not only an info line.
- **Lines.** `aot::line` is written only before a statement that can raise; a native's error is the
  VM's message, then `[line <n>] in native fun '<f>'`.
- **What leaves a native interpreted, with a warning, rather than refusing the compile:** a node the
  typed AST has no form for (`__dprint`, which the typer does not type). New refusal: a native
  reading or writing a table when the program names a metamethod.
- **Not written yet (a generator error):** `++`/`--` on a global, an index or field of something
  that is not a list or a table, a for-in over a table or a string, a compound write into an element
  whose list or index is not a local or a literal, a list argument of another type than a
  compiled-along function's list specifier.
- **Speed** (`aot_natives_bench`, `/benchmark/aot_experiment/README.md`): pi 13.0x, matmul 7.6x,
  boids 3.8x (after the final review's fixes) over the O3 interpreter, against the hand-written 24.5x, 9.5x, 5.8x. The goal (within
  20%) is missed on pi and boids. pi's causes, measured: an int divisor taken through `divF`'s
  almost-zero test, and `pi` kept on the stack inside the entry's `try`.
- **The `.sz` format** carries every string the tests tried but one with a newline, which
  `sz.stringify` refuses. The engine's reader gives a class name with extra characters
  (`parseString` takes `substr(pos, endPos - 1)`, not `endPos - pos`): `"SaveData {"`, and one
  character short at indent 0. The module and the tests cut it; the reader is unchanged.
- **Found on the way, not fixed:** the interpreter keeps a few objects for each run that ends in a
  runtime error (5 for `failing_loop.pg`); the C++ adds none to it.

### 8. Same behaviour

The experiment found every rule that must hold for results to be bit-identical. The emitter and
`aot_runtime.h` must keep all of them:
- **47-bit ints:** int add, subtract and multiply check the range and raise the overflow error.
- **Int division** truncates, and is an error for a zero divisor, as `divideValues` does.
- **Float division** by an almost-zero divisor (`areNotAlmostEqual((float)b, 0.0f)` false) goes to the
  VM's slow path, not straight to `a / b`.
- **Float equality** is almost-equal (`areAlmostEqual` on the values cast to float), not `==`.
- **List indexing:** a negative index counts from the end; reading past either end gives none;
  writing past the end is what the VM does for that case.
- **Float literals:** the emitter writes a literal exactly as the parser produced it (its bits, in
  the JSON), never re-reading the source text. The experiment ran while both parsers read literals
  with `std::stof` (`0.8` was `0.8f` widened). Both now use `std::stod` (b4de905c). Writing the
  parser's bits keeps the two engines identical either way.
- **Operation order** of float arithmetic is kept exactly as written, so no `-ffast-math`.

**The differential test** proves this on every test script with a `native fun`: it runs once
interpreted (registry empty) and once with the natives, both at the same optimization level, and
what the script prints must be byte-identical.

For a runtime error, the comparison is the error's message and the line of the expression that
failed. It does not compare the frame trace below it or the stack dump. Those already differ between
O0 and O3 (inlining removes frames), and a native has no frames of its own (my call: the native
needs no shadow call stack).

### 9. No guesses

The experiment's typed code used a guard on each list element read and a stub "bail" for when the
guess was wrong. This design needs neither:
- a type is proved by the pass;
- or the author converts it with a specifier, and both engines run the same conversion with the same
  error.

So no native ever has to recover from a wrong guess. A list read whose element type is known but may
be none (`T?`) either flows into a none check, into a conversion, or into an operation whose none case
is handed to the VM's own helper (section 3). All three mean the same thing interpreted.

## Phases

1. **The language.** Specifiers, `native`, `OP_Convert`, conversions in the interpreter.
   Tests of each conversion and error.
2. **The inference pass.** `TypeFacts`, the walk, narrowing, local list/table element types, native
   signatures, the build errors and the dump. Tests on the three bench loops written with
   specifiers.
3. **C++.** The JSON step, `gen_natives.pg`, `aot_runtime.h`, the registry and the swap, the CMake
   step, the differential test. Measure the three loops against the goal.
4. **ECS.**
   - Component types from the registry and from `ownComponent`; script-owned fields typed by their
     default (the interpreter change, with the sweep of existing scripts); entity indexing;
     `getEntities`.
   - Mark the boids sample's `step` `native` and measure it against the goal in the headless host.
5. **Later, separate designs:** range facts, typed decoder handlers, lambdas and event types,
   classes, "everything typed".

## Constraints

- **Builds** use `make -j4`, never a bare `-j`.
- **Other sessions share the tree:** no `git stash`, no checkout or reset to get a baseline, no
  whole-file rewrites of files you did not write.
- **Commit only when the user asks.**
- **Build and test directory:** `/release` is the current build tree. Run `test_chronicle` from
  `/release`.
- **Compilers:** GCC 11 natively, emscripten for the web. The generated C++ must compile with both,
  with no extensions beyond what the engine already uses.
- **Generators** are written in PgScript, never Python.
- **The O3 effects analysis may be reused,** but this pass must not make O3 compiles slower for
  programs without `native fun`.

## Calls made differently from the conversation

- **A call from a marked function to a script function that doesn't compile** fails the build,
  instead of going back through the VM as first proposed. The reason: there is no way today for a
  native to call a closure and get its result.
- **"Fully typed" refuses unions** like int|float, instead of the experiment's two-state
  int-then-float local. The specifier makes it a one-word fix (`var pi: float = 0`).

## Left to the builder

- The JSON schema of the typed AST.
- The signature grammar.
- `OP_Convert`'s type ids, and how a `[T]`/`{T}` type is encoded in the operand.
- The hash function.
- File names inside `/src/Engine/Compiler/aot/`, and the registry's API.
- How the CMake step finds a game's scripts.
- The exact text of the diagnostics.
- Where the inline C++ forms of natives live within the generator.
