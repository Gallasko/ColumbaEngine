# Typed natives, phase 3 (C++): Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** the build turns each `native fun` into generated C++, compiled into the program, and the VM
runs that C++ instead of the bytecode when the function is defined, with the same results, errors
and lines.

**Architecture:**
- **What the compile writes.** The compile runs TypeInferencePass as today. For every `native fun`,
  the pass serializes the typed AST of it and of what it reaches (phase 2's `FunctionTypes`) into
  JSON. A hash of that JSON goes onto the `FunctionStatement`. The CLI writes the JSON with
  `--typed-natives`.
- **The generator.** A PgScript tool, `/tools/gen_natives.pg`, turns the JSON into
  `<name>.natives.cpp`. That file calls helpers in `/src/Engine/Compiler/aot/aot_runtime.h`, which
  keep the VM's semantics, and registers each native by (name, hash) in a process-wide
  `AotRegistry`.
- **The swap.** `AstCompiler` emits `OP_Native_Or_Closure` between a `native fun`'s closure and its
  define. At run time, that op replaces the closure with the registered native when (name, hash) is
  found.
- **The build.** A CMake function wires the whole chain into a target.

**Tech Stack:** C++17 (GCC 11, emscripten later), PgScript for the generator (run by
`PgCompilerBootstrap`), gtest, CMake (`/release`).

**Spec:** `/docs/superpowers/specs/2026-12-01-pgscript-typed-natives-design.md`:
- sections 6 (emitting C++), 7 (running a native), 8 (same behaviour), 9 (no guesses);
- "Phase 1 as built" and "Phase 2 as built".

ECS types (section 5) are phase 4.

## Global Constraints

**Build and tree:**
- Build in `/release` with `make -j4 <target>`, never a bare `-j`. Use make's exit code, not a
  piped `tail`.
- Other sessions share `/home/corse/Documents/PgEngine`: no `git stash`, no checkout or reset to get
  a baseline, targeted edits only, `git add` your files only.
- Commit after each task. Each message ends with
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- **Generators are PgScript, never Python.** `gen_natives.pg` reads JSON with the `json` module
  and writes files with the `file` module's natives.

**Generated code:**
- It reaches heap objects only through the VM's accessors (`vm->asVector`, `vm->asInstance`,
  `vm->retainValue`, `vm->releaseAndDelete`, `vm->createVector`). A session's plan in progress,
  `/docs/superpowers/plans/2026-12-01-pointer-heap-values.md`, changes what those accessors do
  underneath. Code that goes through them keeps working.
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
- **Float literals** are written from the JSON's bits, never re-read from the source text.
- **No `-ffast-math`,** and operations keep their written order.

**Errors:** a runtime error raised in a native reaches the VM as a native's exception does today
(`vm_core.cpp:714`). Its message is the VM's message, then `\n[line <n>] in native fun '<f>'`.
`<n>` is the line of the statement running, kept in `aot::line`.

**Types:**
- Phase 3 reads only phase 2's per-expression and per-local types (`FunctionTypes::expressions`,
  `locals`), never the typer's per-point envs.
- It reads them in TypeInferencePass's run, before any later pass rewrites the AST (phase 2's
  deferred minors).

## Review Focus

1. **A native that throws in the middle of a loop leaves no dangling reference.** Lists and
   strings held in its locals are released, so the next script run still works. Test in Task 5:
   run a native that fails on its 3rd iteration twice on one VM, then a third time with valid
   input.
2. **A script edited after its natives were built** (a literal changed, a line added above the
   function) runs interpreted, never the stale native. Test in Task 2, through the hash.
3. **Recursion and deep calls between compiled functions** (a compiled-along function called 10 000
   times in a loop) don't grow the C++ stack. Test in Task 4.
4. **A list given twice to a native under two types** gives the phase 1 error, `the same list is
   ...`, as the interpreter does. Test in Task 5.
5. **A `.pgc` compiled before the natives were built** still swaps when the hash matches. Test in
   Task 2.

---

### Task 1: The typed AST as JSON, and its hash

**Files:**
- Create: `/src/Engine/Compiler/aot/typed_json.h`, `/src/Engine/Compiler/aot/typed_json.cpp`
  (add the `.cpp` beside `ast/analysis/typer.cpp` in every list of `/CMakeLists.txt`).
- Modify:
  - `/src/Engine/Interpreter/statement.h`: `FunctionStatement::nativeHash` (`std::string`, empty
    when none);
  - `/src/Engine/Compiler/ast/pass/type_inference.cpp`: after a `native fun` checks clean, set its
    `nativeHash`, and append its JSON to `vm->typedNatives`;
  - `/src/Engine/Compiler/vm.h`: `std::string typedNatives;` (a JSON array's entries, joined with
    `,`);
  - `/examples/PgCompiler/application.cpp` and `main.cpp`: `--typed-natives <file>` writes
    `{"version":1,"natives":[<vm->typedNatives>]}` after the compile, and implies `-c`.
- Test: `/test/pgcompiler/unit/test_aot.cc` (add to `test_compiler`).

**Interfaces:**
- Produces (namespace `pg::aot`):
  - `std::string typedJson(const ast::analysis::ProgramTypes& types, const FunctionStatement& marked, const std::string& file);`
    gives one entry of `natives`.
  - `std::string hashOf(const std::string& json);` is FNV-1a 64-bit of the bytes, as 16 lowercase
    hex digits.
  - `constexpr int AotVersion = 1;` goes into every entry, so a change to the JSON's meaning makes
    every native stale.

- **The JSON schema.** Every field below is required.
  - **Native entry:**
    `{"version":1,"name":"mean","file":"<vm->currentFileName>","entry":"<function id>","functions":[...]}`.
    The hash is taken over this exact text, and the generator receives it beside the text, as
    `"hash"` added by the CLI.
  - **Function:**
    `{"id":"mean__0","name":"mean","line":3,"params":[{"name":"xs","key":"xs","type":"[float]","spec":"[float]"}],"returns":"float","returnSpec":"float","locals":{"total":"float","i":"int"},"body":<stmt>}`.
    - `"spec"` and `"returnSpec"` are null when the source has none.
    - `id` is `name + "__" + <index of the specialization in ProgramTypes::all() order among those
      reached>`.
    - `functions` lists the entry and every specialization reached through `CallFact::callee`,
      each once.
  - **Statements:**
    - `{"k":"block","body":[...]}`
    - `{"k":"var","key":"total","type":"float","spec":"float","value":<e>|null,"line":5}`
    - `{"k":"expr","e":<e>,"line":n}`
    - `{"k":"if","cond":<e>,"then":<s>,"else":<s>|null,"line":n}`
    - `{"k":"while","cond":<e>,"body":<s>,"line":n}`
    - `{"k":"for","init":<s>|null,"cond":<e>|null,"step":<e>|null,"body":<s>,"line":n}`
    - `{"k":"forin","key":"j","type":"int","iter":<e>,"body":<s>,"line":n}`
    - `{"k":"return","value":<e>|null,"line":n}`
    - `{"k":"break","line":n}`, `{"k":"continue","line":n}`
  - **Expressions.** Each has `"t":"<type text>"` and `"line":n`, and one of:
    - literals: `{"k":"int","v":5}`, `{"k":"float","bits":"<16 hex digits of the double>"}`,
      `{"k":"bool","v":true}`, `{"k":"string","v":"..."}`, `{"k":"none"}`;
    - names: `{"k":"local","key":"total"}`, `{"k":"global","name":"PI"}`;
    - `{"k":"assign","key":"total","value":<e>}`, or `{"k":"assignGlobal","name":"G","value":<e>}`;
    - `{"k":"binary","op":"+","l":<e>,"r":<e>}` (op: `+ - * / % == != < <= > >=`);
    - `{"k":"logic","op":"and","l":<e>,"r":<e>}`;
    - `{"k":"unary","op":"-","e":<e>}` (op `-` or `!`);
    - `{"k":"incr","op":"++","post":true,"key":"i"}`;
    - `{"k":"index","obj":<e>,"idx":<e>}`, `{"k":"setIndex","obj":<e>,"idx":<e>,"value":<e>}`;
    - `{"k":"field","obj":<e>,"name":"x"}`, `{"k":"setField","obj":<e>,"name":"x","value":<e>}`;
    - `{"k":"list","table":false,"items":[{"key":<e>|null,"value":<e>}]}`;
    - `{"k":"call","to":"script","fn":"cellKey__1","args":[...]}`;
    - `{"k":"call","to":"native","name":"sqrt","args":[...]}`;
    - `{"k":"call","to":"list","name":"push","args":[<list>, ...]}` (the method form normalized:
      the list first).
  - A local's `key` is the typer's local key (`x`, `x#2`).

- [ ] **Step 1: Write the failing tests** (`TEST(TypedJson, ...)`), compiling with a VM set up
  through `EntitySystem::setupVm` and reading `vm.typedNatives`:
  - `MeanIsSerialized`: `typed_specifiers.pg`'s `mean` gives one entry with `"name":"mean"` and a
    function whose `params[0].spec` is `"[float]"`. The body contains a `forin`-free `for`, and
    `"k":"index"` with `"t":"float?"`.
  - `FloatLiteralsAreBits`: `native fun f(): float { return 0.1 }` contains `"bits":"3fb999999999999a"`.
  - `HashIsStableAndSensitive`:
    - the same source compiled twice gives the same `nativeHash`;
    - changing `0.1` to `0.2` changes it;
    - adding a blank line above the function changes it (lines are in the JSON);
    - the same source compiled at O0 and at O3 gives the same hash when no inferred const is read.
  - `ReachedFunctionsAreIncluded`: a `native fun` calling `fun key(a: int, b: int): int` lists 2
    functions, and the call's `"fn"` names the second's `id`.
  - `CliWritesTheFile`: running `PgCompilerBootstrap --typed-natives <tmp>/n.json <script>` (through
    `process.h`'s run, as `test_process.cc` does) writes a file that parses with the `json` module,
    with `version` 1.
- [ ] **Step 2: Run** `cd /release && make -j4 test_compiler PgCompilerBootstrap` — fails to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_compiler --gtest_filter='TypedJson.*'` — pass. Then all of `./test_compiler`.
- [ ] **Step 5: Commit**, message `PgScript: a native fun's typed AST as JSON, and its hash`.

---

### Task 2: AotRegistry and `OP_Native_Or_Closure`

**Files:**
- Create: `/src/Engine/Compiler/aot/registry.h`, `/src/Engine/Compiler/aot/registry.cpp`.
- Modify:
  - `/src/Engine/Compiler/chunk.h`: `OP_Native_Or_Closure` after `OP_Check_Distinct`, size 1,
    with no operands;
  - `vm.h` (handler declaration), `vm_helpers.cpp` (registration), `compiler_debug.cpp` (the name);
  - `/src/Engine/Compiler/ast/ast_compiler.cpp`, `visitStatement(FunctionStatement*)`: both
    `compileFunction` paths.
- Test: `/test/pgcompiler/unit/test_aot.cc`

**Interfaces:**
- Produces:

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

- **What the compiler emits** for a `native fun` whose `nativeHash` isn't empty, right after its
  closure is compiled and before its define: the name constant (`writeConstant(name)`), the hash
  constant (`writeConstant(hash)`), then `OP_Native_Or_Closure`.
- **What the op does,** on the stack `[closure, name, hash]`:
  1. Pop the hash.
  2. If `AotRegistry::instance().find(name, hash)` gives a function, release the closure, put
     `vm->createNativeFunction(fn)` in its place, and log at info level
     `native fun '<name>': C++`.
  3. Otherwise log `native fun '<name>': interpreted (no C++ for it)`.
  4. Pop the name. The define that follows is unchanged.

  The same applies in the `keptOnce` path.

- [ ] **Step 1: Write the failing tests** (`TEST(AotSwap, ...)`). Each uses a script with
  `native fun f(n: int): int { return n + 1 }` and `__dprint(toString(f(1)))`, and computes the
  hash by compiling once and reading `nativeHash` from `vm.typedNatives`' entry.
  - `RegisteredRuns`: register `("f", hash)` → a function returning `makeIntValue(100)`. The script
    prints `100` at O0, at O3, and from a `.pgc` written with `-o` and run back.
  - `StaleRunsInterpreted` (Review Focus 2): register under the hash of the script with `n + 2`.
    The `n + 1` script prints `2`.
  - `DisabledRunsInterpreted`: with `setEnabled(false)` it prints `2`.
  - `PgcBuiltBeforeTheNativeSwaps` (Review Focus 5): compile to `.pgc` first, then register, then
    run the `.pgc`. It prints `100`.
- [ ] **Step 2: Run** — fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_compiler --gtest_filter='AotSwap.*'`, then all of `./test_compiler` — pass.
- [ ] **Step 5: Commit**, message `PgScript: a native fun swaps to its registered C++ when defined`.

---

### Task 3: `aot_runtime.h`, the semantics the generated code calls

**Files:**
- Create: `/src/Engine/Compiler/aot/aot_runtime.h`, header-only. Its functions are `inline`, and
  the cold paths are `[[gnu::noinline]]` in `aot_runtime.cpp`. Start from
  `/benchmark/aot_experiment/aot_bench.cpp`'s helpers.
- Test: `/test/pgcompiler/unit/test_aot.cc`

**Interfaces** (namespace `pg::aot`). These names are what the generator writes.

```cpp
inline thread_local int line = 0;                       // the line of the statement running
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
void setElem(VM*, Value list, int64_t index, Value value);  // takes value's reference; past the end: what op_set_index_decoded does
void push(VM*, Value list, Value value);                    // takes value's reference
int64_t length(VM*, Value v);                               // len()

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
void convertArg(VM*, Value& arg, const char* canonicalType);  // internType + vm->convertValue in place
void checkDistinct(Value earlier, Value later, const char* message);
int64_t toIntChecked(double);   // a specifier's float -> int: trunc, the range error of phase 1
```

**The error message** of `fail` and of a rethrown VM error is completed by the native's entry
(Task 4) with `\n[line <aot::line>] in native fun '<f>'`.

- [ ] **Step 1: Write the failing differential tests** (`TEST(AotRuntime, ...)`). Each compares a
  helper with the VM's own operation on a grid of operands:
  `{0, 1, -1, 7, 2^46-1, -2^46}` for ints, and `{0.0, 1e-7, -2.5, 3.0, 1e300}` for floats.
  - `IntsMatchTheKernels`: for every pair, `addI`/`subI`/`mulI`/`divI`/`modI` give the same value
    as `FAdd::apply` and the others, or both throw. (The VM side is wrapped in try/catch; an
    overflow throws through `throwIntOverflow`.)
  - `FloatsMatchTheKernels`: `divF` and `modF` against `FDivide`/`FModulo`, including `1.0 / 1e-7`
    (almost zero: the slow path). `eqF` against `FEqual::applyCond`.
  - `NoneRaisesTheVmsError`: `floatOf(vm, NoneValue, Op::Add)` throws a `std::runtime_error` whose
    `what()` is the same text `vm.addValues(NoneValue, INT_VAL(0))` throws.
  - `ElemFollowsTheVm`: on `[1, 2, 3]`, `elem` at `-1` is 3, and at 3 and at -4 it is none.
  - `RefCounts`: a `Ref` built from a list adds 1 to its count (read through
    `vm.pools.countOf`); copying adds 1; destroying both brings it back.
- [ ] **Step 2: Run** — fails.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_compiler --gtest_filter='AotRuntime.*'` — pass.
- [ ] **Step 5: Commit**, message `PgScript: aot_runtime.h, the VM's rules for generated C++`.

---

### Task 4: `gen_natives.pg` for scalars, control flow and calls; the build step; `test_aot`

**Files:**
- Create: `/tools/gen_natives.pg`.
- Create: `/cmake/typed_natives.cmake`, included from `/CMakeLists.txt` near `PgCompilerBootstrap`.
- Create: `/test/pgcompiler/aot/test_aot_natives.cc`, and test scripts
  `/test/pgcompiler/aot/scripts/*.pg`.
- Modify: `/CMakeLists.txt`, a new target `test_aot`.

**Interfaces:**
- **Run as** `PgCompilerBootstrap /tools/gen_natives.pg <in.json> <out.cpp> <stem>`. It reads the
  file the CLI wrote. It writes one `.cpp` with:
  - `#include "Compiler/aot/aot_runtime.h"` and `#include "Compiler/aot/registry.h"`;
  - one C++ function per JSON function, `static <ret> <id>(pg::VM* vm, <params>)`, in an anonymous
    namespace, declared first and defined after (so calls between them compile);
  - one entry per native. The entry converts `args` by the specifiers in order, with
    `checkDistinct` before each list or table conversion, and the phase 1 message text (from the
    JSON's names and types). It calls the function, boxes the result, and catches
    `std::exception` to rethrow it with the line suffix.
  - a static registration,
    `static const bool registered_<stem> = (pg::aot::AotRegistry::instance().add("<name>", "<hash>", &entry_<id>), true);`.
- **C++ types by type text:**
  - `int` → `int64_t`; `float` → `double`; `bool` → `bool`; `none` (a statement value) → nothing;
  - `string`, `[T]`, `{T}`, and any `T?` → `pg::aot::Ref` for a local or parameter, and `pg::Value`
    for a temporary read borrowed;
  - a type the pass would have refused never reaches the generator. Meeting one is a generator
    error naming the function and line.
- **Expressions,** by node and types:
  - **int and float mixed:** the int side gets a `static_cast<double>`;
  - **`+ - *` on ints:** `addI`/`subI`/`mulI`; on floats, the C++ operator;
  - **`/`, `%`:** `divI`/`modI`/`divF`/`modF`;
  - **comparisons:** C++ for ints and for float orderings; `eqF`/`neF` for float equality;
    `equalV` for anything boxed;
  - **an operand typed `T?`** (a boxed `Value`): `floatOf`/`intOf` with the operation's `Op`;
  - **`and`/`or`:** C++ `&&`/`||` on bools; boxed operands through `truthy`, keeping the value
    chosen;
  - **`incr`:** `addI(x, 1)` or `x + 1.0`;
  - **calls:**
    - `to:script`: the C++ function by `fn`;
    - `to:native`: the inline forms table in the generator. For
      `sqrt sin cos tan asin acos atan atan2 abs toFloat toInt`, it's the `std::` function or a
      cast, exactly as the C++ body computes it. Any other native goes through
      `vm->findGlobal(name)`'s `NativeFunction` with boxed arguments.
    - `to:list`: `push`/`length`/the element reads.
- **Statements:** they map one to one. Each statement sets `pg::aot::line = <line>;` first.
- **The build step:**
  `pg_typed_natives(<target> <name> <entry.pg> [DEPENDS <other .pg>...])` adds a custom command.
  1. It runs `PgCompilerBootstrap -O3 --typed-natives ${CMAKE_BINARY_DIR}/natives/<name>.json <entry.pg>`.
  2. It runs the generator into `${CMAKE_BINARY_DIR}/natives/<name>.natives.cpp`.
  3. It adds that file to the target's sources.

  The DEPENDS are the scripts, `/tools/gen_natives.pg` and `PgCompilerBootstrap`.
- **`test_aot`** links `ColumbaEngineMinimal` and gtest, and calls `pg_typed_natives` for each
  script in `/test/pgcompiler/aot/scripts/`. For each script, `test_aot_natives.cc` checks that
  output and error are the same with the natives and without:
  - it runs the script with `AotRegistry::instance().setEnabled(false)`, then `true`, through an
    `EntitySystem::setupVm` VM at O3;
  - `testOutput` must be byte-identical;
  - for a failing script, the first line of the error message and the result must be equal;
  - it also checks the natives actually ran: the info log
    `native fun '<f>': C++` was seen when enabled.

- [ ] **Step 1: Write the failing test scripts** in `/test/pgcompiler/aot/scripts/`, each printing
  through `__dprint(toString(...))`:
  - `pi.pg`: `computePi` from phase 2's test, `native`, called with 1000, 0, 1.
  - `ints.pg`: `native fun collatz(n: int): int` counting steps; `native fun big(): int`
    multiplying until overflow. The second fails, and its error must match.
  - `calls.pg` (Review Focus 3): `fun key(a: int, b: int): int { return a * 10000 + b }` and a
    `native fun` summing `key(i, i)` for 10 000 i; plus a `native fun fact(n: int): int` calling
    itself to depth 2000.
  - `floats.pg`: a float division by `1e-7` (slow path), a `0.1 + 0.2 == 0.3` (almost equal:
    true), and a float division by `0.0` (its VM result, whatever it is).
  - `test_aot_natives.cc` with the differential runner above. Then `cd /release && make -j4 test_aot`
    — fails (no generator).
- [ ] **Step 2: Implement** `gen_natives.pg`, the CMake function and the target, for scalars,
  control flow and calls.
- [ ] **Step 3: Run** `./test_aot` — all four scripts identical with the natives, and the `C++` log
  seen for each `native fun`.
- [ ] **Step 4: Commit**, message `PgScript: gen_natives.pg writes C++ for native funs; test_aot runs them against the interpreter`.

---

### Task 5: Lists, typed parameters and failure clean-up

**Files:**
- Modify: `/tools/gen_natives.pg`.
- Add: `/test/pgcompiler/aot/scripts/lists.pg`, `matmul.pg`, `mean.pg`, `failing_loop.pg`,
  `same_list_twice.pg`.

What the generator adds:
- a list literal (`vm->createVector()` into a `Ref::owned`);
- `index`/`setIndex` on lists (`elem`/`setElem`), `push`, `len`;
- `forin` over a list: index from 0, re-reading the length each pass, as the VM's for-in does;
- list parameters converted in place at entry, with their distinct checks;
- `[float]` writes boxing with `FLOAT_VAL`.

- [ ] **Step 1: Write the failing scripts:**
  - `mean.pg`: `typed_specifiers.pg`'s `mean`, plus a print of `data[0]` after the call (converted
    in place: `1.000000`).
  - `matmul.pg`: phase 2's `multiply`, `native`, on 12×12, printing the sum of `C`.
  - `lists.pg`: build a list with `push` in a native, read it back with `for-in`, print it, and
    read past the end (none, printed).
  - `failing_loop.pg` (Review Focus 1): a native building a list, then failing at iteration 3 on
    `none + 1.0`. The script calls it in a `while` with a `__dprint` before each call, and the test
    runs it 3 times on one VM. The error must match at each run, and `vm.getTotalTrackedObjects()`
    must be the same after runs 2 and 3.
  - `same_list_twice.pg` (Review Focus 4):
    `native fun f(xs: [float], ys: [int]) { }` with `var l = [1]` and `f(l, l)`. The error must be
    `the same list is 'xs: [float]' and 'ys: [int]'`.
- [ ] **Step 2: Run** `make -j4 test_aot && ./test_aot` — the new scripts fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_aot` — all pass.
- [ ] **Step 5: Commit**, message `PgScript: native funs on lists: reads, writes, push, for-in, conversions at entry`.

---

### Task 6: Tables, globals and the boids loop; speed against the experiment

**Files:**
- Modify:
  - `/tools/gen_natives.pg`;
  - `/src/Engine/Compiler/ast/pass/type_inference.cpp`: a `native fun` reading or writing a table
    (`IndexGet`/`IndexSet`/`Get`/`Set` on a `{T}` or table value) in a program for which
    `ProgramView::namesMetamethod` is true is refused with
    `a table cannot be read in a native fun when the program names a metamethod`. The generated
    code doesn't run `__get`/`__set`, so this keeps "same behaviour".
- Add:
  - `/test/pgcompiler/aot/scripts/boids.pg`, the neighbour loop from phase 2's
    `TypeInferencePass.TypedCodeCompiles`, on 300 boids;
  - `/benchmark/aot_experiment/natives/{pi,matmul,boids}.pg`, the three bench scripts with their
    hot functions marked `native` and specified, and a target `aot_natives_bench` built with
    `pg_typed_natives`. It runs each of the three interpreted (`setEnabled(false)`) and natively,
    and prints both times the way the experiment's scripts do.

What the generator adds:
- `tableGet`/`tableSet` for `{T}` and for literal tables, with int and string keys;
- global reads: a const of a literal is written as its value from the JSON. A native variable
  (`PI`) is read once at entry through `vm->findGlobal`, and the types say it's a float.
- `print` and other signed natives through the boxed call.

- [ ] **Step 1: Write the failing tests:**
  - `boids.pg` in `test_aot`: the outputs (positions and velocities after one step) must be
    bit-identical between the two runs.
  - `TEST(TypeInferencePass, ATableWithMetamethodsIsRefused)` in `test_type_inference.cc`.
- [ ] **Step 2: Run** — they fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_aot` (all), `./test_compiler` (all), then `./aot_natives_bench`
  pinned (`taskset -c 3`). The goal (design goal 5) is that each of pi 5M, matmul 150, boids 4000
  is within 20% of the hand-written typed times in `/benchmark/aot_experiment/README.md`:
  - pi 24.5x;
  - matmul 9.5x;
  - boids 5.8x over the interpreter.

  Record the numbers in that README. If one misses by more than 20%, profile it (`perf record`)
  and say why in the README. Don't tune the generator in this task.
- [ ] **Step 5: Commit**, message `PgScript: native funs on tables and globals; the experiment's three loops generated`.

---

### Task 7: Whole-suite check and as-built notes

- [ ] **Step 1:** `cd /release && make -j4 test_compiler test_aot test_chronicle PgCompilerBootstrap pgscript_run` — exit 0.
- [ ] **Step 2:** `./test_compiler`, `./test_aot`, `./test_chronicle` — all pass. From the repo root,
  `bash benchmark/comparisons/script/check_semantics.sh` passes.
- [ ] **Step 3:** In `/em-nothreads`, `make ChronicleWeb` still builds. Chronicle has no `native fun`,
  so this only proves the build step stays out of targets that don't ask for it.
- [ ] **Step 4:** Add a "Phase 3 as built" note under the design's sections 6–7: the schema version,
  the helper names, the measured speeds, and what differed from the text. Commit with message
  `Design: typed natives, phase 3 as built`.
