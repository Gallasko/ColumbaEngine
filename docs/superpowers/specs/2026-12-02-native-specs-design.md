# Native specs: what a C++ native takes, gives and does

Date: 2026-12-02
Branch: `Chronicle` (ColumbaEngine repo, local tree `/home/corse/Documents/PgEngine`)

## Why

On 2026-12-02 an experiment proved, with no guard, that the comparator in AoC 2026 day 1 part 2,
`sort(pairs, fun(a, b) { return a.lesser(b) })`, only ever receives `Pair` instances, and inlined
`lesser`. A comparison got 35% cheaper. The experiment is the throwaway pass
`/src/Engine/Compiler/ast/pass/experiment_method_inline.cpp`.

The proof leaned on facts about natives, and nothing in the engine could give them. The experiment
hard-coded them:

- `sort` calls its function only with the elements of the list it is handed, only while it runs, and
  returns that list;
- `push` puts its second argument into its first;
- `readFile`, `splitLines`, `toInt`, `print`, `sort`, `push` and `len` add no field to anything they are
  handed.

Today the engine has two partial sources for such facts:

1. **Signature strings at registration.** `addNativeFunction("sqrt", nativeSqrt, "float(float)")`. Only
   13 natives have one, and they hold types only. The typer (`/src/Engine/Compiler/ast/analysis/typer.cpp`)
   reads them, through `VM::nativeSignatureOf`, only for a `native fun`.
2. **A table keyed by name.** `nativeKind` in `/src/Engine/Compiler/ast/analysis/ssa.cpp:20` maps about 50
   names to one of ten `NativeKind`s (Fresh, Lookup, Entry, IndexBy, Copy, Push, Insert, Take, Merge),
   plus `makesTable` in `/src/Engine/Compiler/ast/analysis/summaries.cpp:45`. The effects analysis reads
   it (`ssa.cpp:977`, `summaries.cpp:413` and `:552`). The user's verdict on this table: "this is dumb".

The user wants each native to say for itself, precisely, what it takes, what it gives and what it does
to its arguments. The declaration should live where the native is registered in its module, or next to
its C++ function. A native may have several C++ versions: a general one for any case, and specific ones
the compiler calls when it can prove the types.

## Goals

1. **A `NativeSpec` struct** that holds a native's parameter types, result type and effects, declared
   next to the native. Types are short strings; effects are C++ values, so a misspelled effect fails to
   build.
2. **The analyses read specs and nothing else.** Every name-keyed native list in the AST analyses and
   passes is deleted. The analyses, the passes, and later the method-inline proof all read the spec of
   the native a call names. These lists go:
   - `NativeKind`, `nativeKind()` and `makesTable` (`ssa.cpp`, `summaries.cpp`), including their uses for
     `invariant()` in `/src/Engine/Compiler/ast/pass/effects.cpp:1556` and `:1713`;
   - `readOnlyNatives`, `listNatives` and `noTableNatives` in `/src/Engine/Compiler/ast/pass/loop_ownership.cpp`,
     and the `nativesTrusted` facts built from them;
   - `isListNative` and `isLen` in `/src/Engine/Compiler/ast/pass/ast_analysis.h`;
   - the typer's own `push` and `len` cases (`typer.cpp:680`, `:817`), now `StoredIn(0)` and an `int`
     result read from the spec;
   - the arities in `list_methods.cpp`.

   It is my call to take all of them, not only `NativeKind`, because the anti-goal "no second list" would
   be false otherwise. It roughly doubles the specs to write, since `readOnlyNatives` adds `random`,
   `randomRange`, `randomInt` and `atan2`. It also spreads the "same results" check across five passes.
   One list stays: the `len` fusion in `/src/Engine/Compiler/decoded_chunk.cpp:1627`. It sits in the
   decoder, not an analysis, and it re-implements `len` rather than reading a fact about it.
3. **No lost facts, then the gains.** Every native named in the lists above, and the 13 signature
   strings, are rewritten as specs. The work goes in two steps (my call):
   - **Reproduce.** Each analysis reads from the spec exactly what it read from its list. An effect
     outside its old vocabulary (`CalledWith`, `Reorders`, `Keeps`, `Outside`, `RunsScripts`) is read as
     an unknown call. So `sort`, `print` and `readFile` stay unknown calls, and the summary dumps and the
     passes' output match the old ones exactly.
   - **Gain.** Only afterwards do the summaries model `Reorders`, `CalledWith` (the closure's summary
     applied to `elementsOf(i)`) and `Outside`. `Summary` gets an "outside" bit, so that
     `ProgramEffects::onlyMakes` and `idempotent` (`effects.cpp:1721`, `:1763`), which refuse `print`
     today only because it is unknown, keep refusing it once it is known. The dump differences this step
     brings are listed one by one in its plan, each with why it is sound.
4. **Overloads.** Under one name, a native has one general C++ function that the name calls at runtime,
   and any number of specific ones. When the compiler proves at a call that the arguments fit a specific
   overload's types, it calls that function directly. Anything it cannot prove goes to the general one.
5. **A test mode that checks specs.** A separate test binary calls each declared native with arguments
   generated from its types, and checks the result against the declared result and effects. It also
   checks that each specific overload gives the same answer as the general one.
6. **Zero cost in a normal program.** A normal compile and a normal run do no checks of any kind. A spec
   is trusted, just as the table is trusted today.

## Non-goals (this design)

- **The method-inline pass itself.** It will consume specs, but it needs class-instance types in the
  typer, and that is its own design. This design gives it what it needs from natives (see "Worked
  example").
- **Specs for every native in the engine.** About 135 functions are registered across 20 modules. The
  ones the analyses know today, plus `sort`, `print`, `readFile` and `splitLines` from the experiment, get
  specs. ECS, UI, renderer and window natives keep no spec, which means "unknown", until someone adds
  one.
- **Type variables or function types in script specifiers.** `<T>` and `(T,T)->any` exist only in spec
  strings. A script's `x: type` keeps today's grammar.
- **Deducing types from the C++ function's own parameter types** (approach C below). It may come later
  for phase 3 typed natives.

## Anti-goals

- **A check in a normal compile or a normal run.** That includes validating spec strings at startup. A
  malformed spec is the test mode's to report. In a normal compile the compiler reads it as no spec.
- **A spec that claims more than the native does.** A native with no spec stays unknown ("may do
  anything"), exactly as today. A spec that would only be partly true is not written.
- **Guards.** Overload choice and the analyses act only on proved facts. Nothing checks a type at
  runtime to choose a version.
- **A second list somewhere else.** A spec lives with its native. No name-keyed table remains in the
  analyses.

## Approaches

Three ways to write the declaration were weighed. All are shown on `sort`.

**A. Extend the signature string.**

```cpp
addNativeFunction("sort", nativeSort, "<T> [T]([T], (T,T)->any?) : returns 0, reorders 0, calls 1 on elements of 0");
```

It reuses today's plumbing. But the effects become a second small language inside a string, and a typo
shows up only when the string is parsed.

**B. Types as strings, effects as C++.** This is the one picked (user, 2026-12-02). The user asked for it
to be held by a struct rather than a builder chain, so the analyses, the test mode and phase 3 all read
plain data.

**C. Types deduced from the C++ function** (`Value nativeSqrt(double)`). The types could never disagree
with the code. But a generic native such as `sort` takes `Value*` and reveals nothing, so it would still
need B, and its effects still have to be written. It was left for later.

## The decided parts

### The struct

```cpp
// What a native does to one of its arguments. Several or-ed together
enum Effect : uint32_t {
    Reads          = 1,    // reads it, and what it holds
    WritesElements = 2,    // writes a list's entries or a table's int keys: sets, removes, inserts (push, pop)
    Reorders       = 4,    // moves a list's entries; the same entries stay (sort)
    WritesFields   = 8,    // writes string-keyed fields that already exist
    AddsFields     = 16,   // adds string-keyed fields (merge into a table)
    Keeps          = 32,   // holds a reference to it after it returns
    Returned       = 64,   // the result is this argument itself
};

struct Param {
    Param(const char* type, uint32_t effects = Reads, ...);   // one form for each placement below
    // ...
};

struct NativeSpec {
    NativeSpec(const char* result, std::vector<Param> params, uint32_t flags = 0, ResultFrom from = Fresh());
    // ...
};
```

- **A string key is a field, everywhere.** A table and a class instance are the same object
  (`ObjInstance`). Its string-keyed entries are its named fields, and a field can shadow a method. So any
  native that puts a string key into a table declares `AddsFields`: `merge` is
  `Param("{any}", Reads | AddsFields | WritesFields | Returned)`, not `WritesElements`. `WritesElements`
  covers only list entries and int keys. That keeps "no `AddsFields` on the path" sound for the
  method-inline proof. (My call, from the reviewer's question; `nativeMerge` calls `appendNewField`.)
- **A spec is the whole truth about its native.** What it does not list, the native does not do. A
  `Param` with no effect written is `Reads`. An argument written into must say so.
- **Native-level flags:**
  - `Pure`: no effect at all beyond reading its arguments, and the result depends only on them (`sqrt`,
    `abs`). It is shorthand, and the analyses may treat a pure call as `Op::Pure`.
  - `Outside`: it reads or writes state outside its arguments (I/O, a file, a clock, a random seed:
    `print`, `readFile`, `random`). The analyses must not drop or reorder it, but its arguments are
    affected only as declared.
  - `RunsScripts`: it may run script code other than through a function parameter whose call it declares
    (an event that runs handlers, a metamethod). The analyses treat a call to it like an unknown call.
- **Where the result comes from (`ResultFrom`).** This expresses what `NativeKind` expresses today:
  - `Fresh()`: a value of its own. If the result type is a list or a table, it is a new one the caller
    may write. This replaces `makesTable`.
  - `Arg(i)`: argument i itself (the same as `Returned` on that param; one form is kept, the builder's
    choice).
  - `EntryOf(i)`: one of argument i's entries (`findBy`, `pop`, `removeAt`).
  - `FieldOf(i, keyArg, defaultArg)`: argument i's field named by argument keyArg, or argument
    defaultArg (`lookup`, `pick`).
  - `Holding(i)`: a new list or table holding argument i's entries (`copy`, `indexBy`).
- **Where an argument goes (`Param` placement).**
  - `StoredIn(j)`: this argument is put into argument j (`push`'s value, `insert`'s value).
  - `EntriesStoredIn(j)`: this argument's entries are put into argument j (`merge`'s second).
- **How a function argument is called (`CallContract`).** `CalledWith(source, DuringCall)`, where source is:
  - `elementsOf(i)`: each argument it is called with is one of argument i's elements, as they were when
    the native started (`sort` on a list);
  - `keysOf(i)`: each argument is one of argument i's keys (`sort` on a table);
  - `types()`: only values of its declared parameter types.

  `DuringCall` means it is never called after the native returns, and it is not kept. A function
  parameter with no contract makes the call unknown, as today.
- **Constructors, not designated initializers.** The project builds as C++17 with `-pedantic`
  (`/CMakeLists.txt:72`, `:171`), and `{.result = ...}` warns there.

### Type strings

They use today's specifier text (`int`, `float?`, `[T]`, `{int}`, `any`), extended for specs only:

- `<T>` before the result introduces a type variable, bound at a call by the first argument whose type
  is known. `[T]` and `T` then mean the same type at each place they appear.
- `(A, B) -> R` is a function type, with `?` for optional and `...` for variadic, as today.

Strings are parsed lazily, the first time a pass asks for the spec, and cached, as
`ProgramTypes::signatureOf` caches signatures today. A program that runs no pass needing a spec never
parses one.

### Registration and placement

```cpp
// Next to the C++ function, at namespace or class scope
static const NativeSpec sortList{
    "<T> [T]",
    {Param("[T]", Reorders | Returned), Param("(T,T)->any?", Reads, CalledWith(elementsOf(0), DuringCall))},
};
static const NativeSpec sortTable{
    "[int|string]",
    {Param("{any}"), Param("(int|string,int|string)->any?", Reads, CalledWith(keysOf(0), DuringCall))},
};

static const NativeSpec sortNumbers{"[int|float]", {Param("[int|float]", Reorders | Returned)}};

// In the module's constructor
addNative("sort", nativeSort, {sortList, sortTable});      // one C++ function, two shapes
addOverload("sort", nativeSortNumbers, sortNumbers);       // a specific function, called only when proved
```

- **The spec sits beside its function, not inside it.** A function-local static is built only on the
  function's first call, which comes after registration needs it. "At the start of the function" is
  therefore met by the spec written just above the function, or in the module constructor.
- **`addNative(name, fn, specs)`** binds the name to the general function. Its specs are the shapes it
  accepts, tried in order, the way `|` overloads work today. `abs` is one function with two specs,
  `int(int)` and `float(float)`.
- **`addOverload(name, fn, spec)`** adds a specific function. It is not bound to the name at runtime. A
  name needs its `addNative` before an `addOverload` will be used.
- **The same form reaches every registration path:**
  - `NativeModule::addNativeFunction` (a module's exports);
  - `VM::defineNative` and `VM::registerNative` (globals such as `__push`);
  - `VM::addNativeMethod` (a C++ class's method; param 0 is the receiver);
  - `VM::createNativeFunction` (a native put in a table field; the spec is kept on the native object,
    for the test mode now and the analyses later).
- **The old string form goes away.** The 13 calls passing a signature string become specs.
  `nativeSignatureOf` and `NativeModuleData::signatures` give way to a spec lookup by name. A spec reached
  through a module is found before the module is imported, as signatures are today.

### Overload choice

- **One real overload ships with this design** (user, 2026-12-02): `sort` on a list proved `[int]`,
  `[float]` or `[int|float]`, with no comparator. `nativeSortNumbers` skips `nativeSort`'s scan for "all
  numbers or all strings" and compares the numbers directly. It exercises the whole path: the typer's
  lenient mode, the rewrite, the `.pgc` hidden name, and the test mode's "overload equals general" check.
  It is also the case that gives a compile-time cost to measure.
- **The rewrite runs at O2 and above,** after FunctionInlining, like the other AST passes that act on
  proofs. At O0 and O1 every call goes to the general function. (My call.)
- **A pass rewrites the call.** At a call to a native that has overloads, it runs the typer, in the mode
  described below, on the function holding the call. If the argument types are proved to fit an
  overload's spec, the call is rewritten to that overload. A hidden name that scripts cannot write is
  enough; how is the builder's call.
- **The call is left alone** when the name is defined by the program (the `isNative` rule the analyses
  use today), or when the types are not proved.
- **The typer gets a mode that runs on any code.** Where it cannot type something, it answers "unknown"
  instead of reporting an error. `native fun` keeps its strict mode. The method-inline pass will use the
  same mode.
- **Compile time is the cost to watch.** The typer only runs on functions that call a native with
  overloads. A file with no such call pays nothing.

### Specs belong to a VM, and `.pgc` files

- **Specs are per VM, as registrations are.** One script may be optimised differently in two hosts.
  That is right when the hosts register different natives: the Chronicle solver's own `print`
  (`/examples/Chronicle/solver/main.cpp:1326`) is a different function from the one in
  `/src/Engine/ECS/entitysystem.cpp:932`, and it gets its own spec or none. It is already true today,
  because `isNative` depends on what the program defines. (My call.)
- **An overload travels with its general function.** `addOverload` is only allowed in the same module, or
  the same registration path, as its `addNative`. So a VM that has the general function also has every
  overload of it.
- **A `.pgc` compiled with an overload call** names the overload by a hidden name derived from the
  general one's name and the overload's index. It resolves at load like any global. Loaded in a VM that
  has the general function, it finds the overload. Loaded in a VM without it, it fails the same way a
  missing native fails today.

### The test mode

A test binary (such as `/test/pgcompiler/unit/test_native_specs.cc`) that is never linked into the game
or the CLI. For every native registered with a spec, across every module it can instantiate:

- **It parses every spec string** and reports the malformed ones.
- **It generates arguments** that fit the types: ints, floats, strings, lists and tables of them,
  instances, none for optional ones. For a function parameter it passes a native that records each call.
- **It snapshots every argument deeply** before the call, then checks:
  - unchanged unless an effect says otherwise;
  - `Reorders`: the same entries;
  - no new field without `AddsFields`;
  - `Returned` and `Arg(i)`: the result is that very object;
  - `Fresh()`: the result is none of the arguments;
  - `Keeps`: each argument's reference count is back to where it started unless `Keeps` or `StoredIn`
    allows otherwise;
  - the result fits the declared result type;
  - `CalledWith`: each recorded call's arguments come from the declared source, and none comes after
    the native returned.
- **For each overload,** it calls the specific function and the general one on the same arguments, and
  checks that the results and the effects are equal.
- **Natives that need an engine context** (ECS, window, renderer, files) are not called blindly. They are
  either marked to skip, with only their strings parsed, or given hand-written cases. Which of the two is
  the builder's call.
- **Some claims cannot be tested.** `Outside`, `RunsScripts` and `Pure` are trusted, not tested. The test
  mode says so in its output.

## Worked example: `sort` from declaration to proof

1. `algorithmmodule.h` declares `sortList` and `sortTable` as above.
2. Day 1 part 2 does `pairs.push(Pair(a, b))`, and ListMethods rewrites that to `__push(pairs, ...)`.
   `__push`'s spec says param 1 is `StoredIn(0)` and param 0 is `WritesElements`. The effects analysis
   now gets this from the spec instead of `NativeKind::Push`. No `AddsFields` appears anywhere on the
   path.
3. At `sort(pairs, fun(a, b) { return a.lesser(b) })`, `pairs` is typed `[Pair]` (class-instance types
   are the method-inline design's part). `sortList` matches with `T = Pair`. Its second param carries
   `CalledWith(elementsOf(0), DuringCall)`, so `a` and `b` are `Pair`, and the function is not kept past
   the call.
4. `sortList`'s `Reorders | Returned` tells the analyses that the result is `pairs` itself and that no
   element changed. So the facts proved about `pairs` still hold after the sort.
5. With those facts, the method-inline pass can do what the experiment did, with no table of its own.

## Constraints

- **Same results, no lost optimizations.** The effects analysis gives what it gave with `NativeKind` on
  the existing suites. It can be checked by comparing summary dumps before and after on the compiler
  tests and the AoC examples.
- **Build and run without the test mode stay as they are,** apart from parsing a spec the first time a
  pass asks for it.
- **C++17, `-pedantic`, GCC and Clang, including Emscripten.**
- **Parallel sessions share the tree,** and the files touched (`vm.h`, `algorithmmodule.h`) may have other
  sessions' uncommitted edits. Edits are made in place, never by rewriting a whole file.

## Left to the builder

- The field layout inside `Param`, `NativeSpec`, `ResultFrom` and `CallContract`, and whether `Returned`
  and `Arg(i)` both stay.
- How the analyses reach specs. The SSA builder takes an `isNative` function today; it could take a spec
  lookup instead.
- The hidden name or constant an overload's call is rewritten to.
- Whether specs gathered from modules are kept per module or merged into one map.
- The test mode's argument generator: sizes, seeds, and how instances are made.
- The order of the work. A natural one: specs replace `NativeKind` with no change in behaviour; then
  type variables and function types; then overloads and the typer's lenient mode; then the test mode.
