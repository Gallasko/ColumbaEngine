# Typed natives, phase 2 (the inference pass): Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** type every expression of a `native fun`, and of what it calls, from:
- literals and operators;
- specifiers;
- native signatures.

A marked function that can't be fully typed refuses to compile, naming the line, the value and the
fix. `--dump-ssa` shows the types next to the SSA values.

**Architecture:**
- **The walk.** A typer walks a function's AST in order, with a map from each local to its type,
  and with the joins described in the spec: an `if` joins its branches; a loop repeats until its
  header types settle; `break`/`continue` join where they jump.
- **Lists and tables made in the function** are tracked by where they were made, their literal
  (a "site"). Every variable that holds one shares that site's element type, so writes through any
  of them are seen.
- **The pass.** It runs at every level when a file has a `native fun`, after ProgramConstsPass,
  and only reports. The AST is not changed in this phase.

**Tech Stack:** C++17, GCC 11, gtest (`test_compiler`), CMake (`/release`).

**Spec:** `/docs/superpowers/specs/2026-12-01-pgscript-typed-natives-design.md`:
- section 3 (the inference pass);
- section 4 (native signatures);
- section 2's refusal rules;
- section 1's "Phase 1 as built".

Phase 1 is in commits ff77ff74..759ebf22. Section 5 (ECS types) is phase 4. Do not type components
or entities here: they stay `unknown`.

## Global Constraints

**Build and tests:**
- Build from `/release` with `make -j4 <target>`, never a bare `-j`. Check make's exit code; a pipe
  to `tail` hides a failure.
- Run `cd /release && ./test_compiler --gtest_filter=...`.

**The shared tree:**
- Other sessions edit `/home/corse/Documents/PgEngine` at the same time: no `git stash`, no
  checkout or reset to get a baseline, targeted edits only.
- `git add` only your task's files.
- Commit after each task with a message ending `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

**Behaviour that must not change:**
- A program without `native fun` must compile exactly as today: the pass returns at once, and it
  never changes the AST in this phase.
- Typed scripts in `/test/pgcompiler/scripts/typed/` must keep passing at O0, O3 and from `.pgc`.

**What the runtime does, measured 2026-12-01:**
- `none + 1.0` and `none < 1.0` raise `Cannot convert a none value to ElementType`;
- `none == 1.0` is `false`;
- `1 and 2.5` gives `2.5`, `0 or "x"` gives `"x"`.

So a `T?` operand of arithmetic or an ordering yields `T`'s result type (the none case raises).
`a and b` / `a or b` have the join of both sides' types.

**The rules of section 8 apply to inferred result types:**
- int `+ - *` int is int; int `/` int is int (truncating);
- anything with a float is float;
- string `+` string is string;
- comparisons and `!` are bool.

## Review Focus

1. **A loop that widens a type only on its second round:**
   `var a = 0; for (var i = 0; i < 3; i++) { a = a + 0.5 }` makes `a` `int|float`, both inside the
   loop and after it. A single walk would wrongly say `int`. Test in Task 3.
2. **`break` carries its own type out of the loop:**
   `var x = 0; while (k < 3) { if (k == 1) { x = 1.5; break } x = 2 }` makes `x` `int|float` after
   the loop. Test in Task 3.
3. **An inner block's local of the same name** doesn't change the outer one: after
   `var x = 1; { var x = "s" }`, `x` is still `int`. Test in Task 3.
4. **A list stored in a table and pushed to after the store:**
   `grid[k] = cell; cell.push(3)` must make `grid[k]` read `[int]?`, as boids' grid does. Test in
   Task 3.
5. **A callee that is reassigned somewhere in the program** (`fun g(x) {...}` then `g = 5`
   elsewhere) is not compiled along. A `native fun` calling it is refused with
   `'g' is not a function it can compile`. Test in Task 5.

---

### Task 1: The type lattice

**Files:**
- Create: `/src/Engine/Compiler/ast/analysis/types.h`, `/src/Engine/Compiler/ast/analysis/types.cpp`.
  Add `src/Engine/Compiler/ast/analysis/types.cpp` beside every `src/Engine/Compiler/ast/analysis/ssa.cpp`
  entry in `/CMakeLists.txt`.
- Test: `/test/pgcompiler/unit/test_type_inference.cc` (add to `test_compiler`'s `target_sources`)

**Interfaces:**
- Consumes: `pg::TypeSpec` (`/src/Engine/Interpreter/typespec.h`).
- Produces (namespace `pg::ast::analysis`):

```cpp
struct Type
{
    enum Kind : uint16_t { Int = 1, Float = 2, Bool = 4, String = 8, None = 16, List = 32, Table = 64, Function = 128, Unknown = 256 };

    uint16_t kinds = 0;                    // 0: nothing yet (a loop's first round)
    std::shared_ptr<const Type> element;   // List/Table: an element's type (nullptr: nothing yet)
    std::set<uint32_t> sites;              // List/Table literals of the function it may be (Task 3)

    static Type of(uint16_t kinds);
    static Type listOf(const Type& element);
    static Type tableOf(const Type& element);
    static Type fromSpec(const TypeSpec& spec);   // int, [float], {int}?, any = Unknown

    Type join(const Type& other) const;           // kinds or-ed, elements joined, sites merged
    Type withoutNone() const;
    bool operator==(const Type& other) const;     // kinds, sites and element (deep)
    bool isOne() const;                           // exactly one kind besides None, not Unknown, its element isOne() too
    std::string text() const;
};

// A native's declared types: overloads tried in order
struct NativeSignature
{
    struct Overload { Type result; std::vector<Type> parameters; };
    std::vector<Overload> overloads;
};

// "float(float)", "int(int)|float(float)", "none(any)", "float(float, float)": overloads separated by
// `|`, each `result(parameter, ...)` in TypeSpec text. nullopt for a text that is not one
std::optional<NativeSignature> parseSignature(const std::string& text);
```

**Rules:**
- **`text()`** lists kinds in the order `int|float|bool|string|list|table|function|unknown`,
  without `none`.
  - A list is shown `[elem]`, a table `{elem}`.
  - When `None` is in the set with exactly one other kind, it is the suffix `?` (`float?`).
    Otherwise `none` is listed last (`int|float|none`).
  - Only `None` gives `none`. `kinds == 0` gives `nothing`.
  - An element that is nothing yet is shown `[nothing]`.
- **Joining.** Joining two element types that nest deeper than two levels makes the innermost
  `unknown`.
- **Unknown** is absorbing for `isOne()`: anything with `Unknown` in it is not one type.

- [ ] **Step 1: Write the failing tests** (`TEST(TypeLattice, ...)`):
  - `TextOfScalarsAndUnions`:
    - `Type::of(Type::Int).text() == "int"`;
    - `Type::of(Type::Int | Type::Float).text() == "int|float"`;
    - `Type::of(Type::Float | Type::None).text() == "float?"`;
    - `Type::of(Type::None).text() == "none"`;
    - `Type::of(Type::Int | Type::Float | Type::None).text() == "int|float|none"`.
  - `FromSpec`: the specs parsed from `"[float]"`, `"{int}?"`, `"any"` give `"[float]"`, `"{int}?"`
    and `"unknown"`.
  - `JoinMergesElements`:
    `Type::listOf(Type::of(Type::Int)).join(Type::listOf(Type::of(Type::Float))).text() == "[int|float]"`.
  - `IsOne`: true for `float?` and for `[float]`. False for `int|float`, `unknown` and `[unknown]`.
  - `DepthCap`: a `[[[int]]]` built by `listOf` three times, joined with itself, has the text
    `[[unknown]]`.
  - `Signatures`: `parseSignature("int(int)|float(float)")` has 2 overloads, and the second's
    `result.text() == "float"`. `parseSignature("float(float, float)")->overloads[0].parameters.size() == 2`.
    `parseSignature("float(")` is `nullopt`.

- [ ] **Step 2: Run** `cd /release && make -j4 test_compiler` — fails to compile (`types.h` missing).
- [ ] **Step 3: Implement** `types.h`/`types.cpp` as above.
- [ ] **Step 4: Run** `./test_compiler --gtest_filter='TypeLattice.*'` — all pass.
- [ ] **Step 5: Commit**, message `PgScript: the type lattice of the inference pass, and native signatures as text`.

---

### Task 2: Natives declare their signatures

**Files:**
- Modify:
  - `/src/Engine/Compiler/native_module.h`: `addNativeFunction` takes a third argument, and a new
    map `exportedSignatures`.
  - `/src/Engine/Compiler/vm.h`: `NativeModuleData` at line 805 gets `signatures`; `defineNative`
    at line 1050, `registerNative` at line 998, `addNativeModule` at line 1093.
  - `/src/Engine/Helpers/mathmodule.h`, `/src/Engine/Helpers/algorithmmodule.h`,
    `/src/Engine/Helpers/stringmodule.h`: the signatures below.
  - `/src/Engine/ECS/entitysystem.cpp:930`: `print`.
- Test: `/test/pgcompiler/unit/test_type_inference.cc`

**Interfaces:**
- Consumes: `parseSignature` (Task 1).
- Produces:
  - `void NativeModule::addNativeFunction(const std::string& name, NativeFn function, const std::string& signature = "")`
  - `void VM::defineNative(const std::string& name, NativeFn function, const std::string& signature = "")`
    (the same third argument on `registerNative`)
  - `std::string VM::nativeSignatureOf(const std::string& name) const`: the signature a global
    native was defined with, else the one any registered module exports under that name, else `""`.
- **Signatures, exactly:**

| Name | Signature |
|---|---|
| `sqrt`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan` | `float(float)` |
| `atan2` | `float(float, float)` |
| `abs` | `int(int)\|float(float)` |
| `toFloat` | `float(any)` |
| `toInt` | `int(any)` |
| `len` | `int(any)` |
| `toString` | `string(any)` |
| `print` | `none(any)` |

  Check each against its C++ body before writing it. If one returns something else (for example
  `abs` of an int giving a float), write what the body does and ledger a ruling.

  A parameter typed `float` in a signature accepts an int argument. That is what every math native
  does (`std::sqrt(static_cast<double>(AS_INT(...)))`), and Task 4's matching relies on it.

- [ ] **Step 1: Write the failing tests** (`TEST(NativeSignatures, ...)`) on a `VM` set up through
  `EntitySystem::setupVm`, as `test_typed_conversions.cc` does:
  - `ModulesDeclareTheirs`: `vm.nativeSignatureOf("sqrt") == "float(float)"`,
    `vm.nativeSignatureOf("abs") == "int(int)|float(float)"`, `vm.nativeSignatureOf("len") == "int(any)"`.
    These come from the registered modules, with no import run.
  - `GlobalsDeclareTheirs`: after `vm.defineNative("twice", fn, "int(int)")`,
    `nativeSignatureOf("twice") == "int(int)"`. `nativeSignatureOf("nope") == ""`.
  - `EverySignatureParses`: each name in the table above gives a signature for which
    `parseSignature` is not `nullopt`.
- [ ] **Step 2: Run** — compile error, then failures.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_compiler --gtest_filter='NativeSignatures.*'` — pass. Then the whole
  `./test_compiler`, since every module changed — the same count as before plus these.
- [ ] **Step 5: Commit**, message `PgScript: natives declare their types (sqrt, abs, len, toString...)`.

---

### Task 3: The typer: one function, its locals, loops and lists

**Files:**
- Create: `/src/Engine/Compiler/ast/analysis/typer.h`, `/src/Engine/Compiler/ast/analysis/typer.cpp`
  (add them to `/CMakeLists.txt` beside `types.cpp`)
- Test: `/test/pgcompiler/unit/test_type_inference.cc`

**Interfaces:**
- Consumes: `Type` (Task 1); `ast::ProgramView` / `ast::readProgram`
  (`/src/Engine/Compiler/ast/pass/program_view.h`).
- Produces (namespace `pg::ast::analysis`):

```cpp
struct FunctionTypes
{
    const FunctionStatement* function = nullptr;
    std::vector<Type> parameters;                                // as typed for this specialization
    Type returns;                                                // join of every return (none for falling off)
    std::unordered_map<const Expression*, Type> expressions;     // every expression, joined over loop rounds
    std::map<std::string, Type> locals;                          // each local name: join of every value it held
    std::vector<Type> sites;                                     // element type of each list/table literal, by site id
    bool recursive = false;                                      // it reached itself with no return type (Task 4)
};

class ProgramTypes
{
public:
    ProgramTypes(VM* vm, const ProgramView& program);

    // `f` typed with these parameter types (a parameter with a specifier always takes its specifier's);
    // memoized by (f, the parameters' texts)
    const FunctionTypes& typeOf(const FunctionStatement& f, const std::vector<Type>& parameters);

    std::vector<const FunctionTypes*> all() const;   // every specialization typed, in the order typed
};
```

Rules (spec section 3, with the decisions below). Locals map names to types, flow-sensitively. A
block's `var` shadows until the block ends.

- **Values.**
  - An `Atom` is typed by its `ElementType` (`INT`/`SIZE_T` → int, `FLOAT`/`DOUBLE` → float,
    `BOOL` → bool, `STRING` → string). `NoneAtom` is none.
  - A `var` with no value is an int (phase 1 as built).
  - A specified `var`, parameter or assignment has its specifier's type (`Type::fromSpec`),
    whatever the value.
- **Operators:**
  - `+ - * / %` as in Global Constraints. Each operand is first `withoutNone()`. An operand that is
    `unknown`, or a union of int and float, gives the union of the possible results (int|float with
    int → int|float).
  - `== != < <= > >=` and `!` give bool. Unary `-` keeps int or float.
  - `and`/`or` join both sides. `++`/`--` keep the variable's type. A `CompoundAtom` (parentheses)
    is what it holds.
- **Literals make sites.** A `List` literal is a site, with its own id in `FunctionTypes::sites`.
  Its type is `List` with `sites = {id}`, or `Table` when `braceForm` or `hasExplicitKeys`. The
  site's element starts as the join of its entries' values.
- **Reads.**
  - `xs[i]` and `t.f` on a list or table: the joined element of its sites and of its `element`,
    plus none. On a string: `string?`.
  - Anything else: `unknown`.
  - `for (var x : xs)`: `x` is the element without none.
- **Writes into a site** join into that site's element:
  - `xs[i] = v` and `t.f = v` (`IndexSet`/`Set`);
  - `push(xs, v)`, `__push(xs, v)`, and the method form `xs.push(v)` (`CallExpression` whose
    `caller` is a `Get` named `push` on a list);
  - `insert(xs, i, v)` in all three forms.

  A write into a list typed by a specifier (`element` set, `sites` empty) changes nothing here;
  Task 4 checks it.
- **Escape** (decided here, refining the spec). A site's element becomes `unknown` for good when its
  value:
  - is assigned to a global;
  - is stored into a list or table that isn't a site of this function;
  - is an argument of a call Task 4 doesn't type (before Task 4: every call except `push`/`insert`).

  Being held by another local, stored into another site, or returned is not an escape.
- **Narrowing.** In `if (x != none)` / `if (x == none)`, with `x` a local `Var` and a `NoneAtom`
  on either side, `x` is `withoutNone()` in the branch where it can't be none. In the other branch
  it is `none`.
- **Control flow:**
  - `if`: both branches from the same map, then joined.
  - `while`/`for`: the header map is the entry joined with each round's end and `continue`s. Walk
    the body again until the header stops changing, at most 8 rounds; at the 8th, every local the
    loop assigns becomes `unknown`.
  - After the loop: the header joined with every `break`.
  - `return`: joins into `returns`, and the map goes dead until the next join.
  - Falling off the end joins none into `returns`.
- Every expression's type goes into `expressions`, joined over all rounds. Every local's goes into
  `locals`.
- **What isn't followed is `unknown`:** `AnonymousFunction` (a `function` kind), `this`, nested
  `fun`/`class` statements, and calls. Calls are Task 4: until then a call is `unknown`, except
  `push`/`insert`, which are none.

- [ ] **Step 1: Write the failing tests** (`TEST(TypeInference, ...)`) with a helper:
  `typesOf(source, functionName)` parses the source, sets up a VM through `EntitySystem::setupVm`,
  calls `readProgram`, and returns `ProgramTypes::typeOf(f, {})` for the named top-level function.
  An unspecified parameter is `unknown`.
  - `ComputePiTyped`: compute_pi's body with `fun computePi(iterations: int): float` and
    `var pi: float = 0`. `locals`: `pi` is `"float"`, `i` `"int"`, `term` `"float"`, `even`
    `"int"`. `returns.text() == "float"`.
  - `ComputePiUntypedIsAUnion` (Review Focus 1's shape): the same with `var pi = 0` and no
    specifiers. `locals.at("pi").text() == "int|float"`.
  - `ALoopWidensOnItsSecondRound` (Review Focus 1):
    `fun f() { var a = 0\nfor (var i = 0; i < 3; i++) { a = a + 0.5 }\nreturn a }` gives
    `returns.text() == "int|float"`.
  - `BreakCarriesItsType` (Review Focus 2):
    `fun f(k: int) { var x = 0\nwhile (k < 3) { if (k == 1) { x = 1.5\nbreak }\nx = 2\nk++ }\nreturn x }`
    gives `"int|float"`.
  - `InnerBlockShadows` (Review Focus 3): `fun f() { var x = 1\n{ var x = "s" }\nreturn x }` gives
    `"int"`.
  - `MatmulReadsAreOptional`: matmul's `multiply` with `A: [float], B: [float], C: [float], n: int`.
    `locals.at("s").text() == "float"`, `locals.at("k").text() == "int"`. In
    `fun g(A: [float], i: int) { var a = A[i]\nreturn a }`, `a` is `"float?"`.
  - `NarrowingOnNone`:
    `fun f(g: {[int]}, k: int) { var c = 0\nvar cell = g[k]\nif (cell != none) { for (var j : cell) { c = c + j } }\nreturn c }`
    gives `locals.at("j").text() == "int"`, `locals.at("cell").text() == "[int]?"`, and
    `returns.text() == "int"`.
  - `SitesTakeTheirWrites`:
    `fun f(n: int) { var xs = []\nfor (var i = 0; i < n; i++) { xs.push(i * 0.5) }\nvar t = 0.0\nfor (var x : xs) { t = t + x }\nreturn t }`
    gives `locals.at("x").text() == "float"` and `returns.text() == "float"`.
  - `AListInATableSeesLaterPushes` (Review Focus 4):
    `fun f(k: int) { var grid = {}\nvar cell = grid[k]\nif (cell == none) { cell = []\ngrid[k] = cell }\ncell.push(3)\nvar back = grid[k]\nreturn back }`
    gives `returns.text() == "[int]?"`.
  - `AndOrJoin`: `fun f() { var v = 1 and 2.5\nreturn v }` gives `"int|float"`.
  - `AnEscapedListIsUnknown`: `var keep = 0\nfun f() { var xs = [1]\nkeep = xs\nvar y = xs[0]\nreturn y }`
    gives `"unknown"`.
- [ ] **Step 2: Run** — compile error (`typer.h` missing).
- [ ] **Step 3: Implement** `typer.h`/`typer.cpp`.
- [ ] **Step 4: Run** `./test_compiler --gtest_filter='TypeInference.*'` — all pass.
- [ ] **Step 5: Commit**, message `PgScript: the typer: a function's locals, loops, narrowing and the lists it makes`.

---

### Task 4: The typer: calls

**Files:**
- Modify: `/src/Engine/Compiler/ast/analysis/typer.h`, `/src/Engine/Compiler/ast/analysis/typer.cpp`
- Test: `/test/pgcompiler/unit/test_type_inference.cc`

**Interfaces:**
- Consumes: `VM::nativeSignatureOf` (Task 2); `ProgramView::functions`, `defined`, `poisoned`.
- Produces:
  - `FunctionTypes` gains:
    - `std::vector<CallFact> calls`;
    - `std::vector<TypedWrite> typedWrites`.
  - `struct CallFact { const CallExpression* call; enum class What { Script, Native, ListNative, Value, Unknown } what; std::string name; std::string why; };`
    `why` is set only for `Unknown`: `"is not a function it can compile"` or `"has no signature"`.
  - `struct TypedWrite { const Expression* at; Type element; Type written; };` records a write
    into a list or table whose element type comes from a specifier.

Rules:
- **Script functions.** A call `g(args)` where `g` names a top-level function with
  `program.defined[g] == 1`, not in `program.poisoned`, and no local of that name:
  - Type `g` through `typeOf(*program.functions[g], argTypes)`; the result is its `returns`.
  - A list argument from a site is passed in as `Type::listOf(siteElement)`, with no sites.
  - **A call reaching a specialization still being typed:** if `g` has a return specifier, the
    result is that type; otherwise the result is `unknown`, and the callee's `recursive` is set.
  - Any other named call of a script function is `Unknown` with `why = "is not a function it can compile"`.
- **Natives.** A name no script defines, with `nativeSignatureOf(name) != ""`: the first overload
  whose parameters accept the arguments gives the result type.
  - What a parameter accepts: an argument's kinds without `None` must fit the parameter's;
    `float` also accepts `Int`, and `any` accepts everything.
  - No overload fits: the result is `unknown`, `what = Native`.
  - A native without a signature: `Unknown` with `why = "has no signature"`.
- **List natives** (`ListNative`), named `push`, `insert`, `pop`, `removeAt`, `len` (also with `__`,
  and the method form on a list):
  - `pop`/`removeAt` give the element type with none;
  - `len` gives int;
  - `push`/`insert` give none.
  - Their list argument does not escape.
- **Calls of values:** a call whose `caller` isn't a `Var`, or names a local, is `Value`.
- **Globals read** (a `Var` that names no local):
  - a top-level `const` of the program whose initializer is an `Atom`, and which is never
    assigned (`program.poisoned` tells), has that atom's type;
  - a native variable (a registered module's `variables`, or a global already defined as a
    number, bool or string) has its value's type;
  - anything else is `unknown`, which Task 5 turns into "give it a specifier" (spec section 2).
- **Escape.** A site passed to an `Unknown`, `Value` or signed native call escapes (Task 3's
  rule). A site passed to a script function doesn't, because the callee sees it as a fixed
  `[element]`.
- **Typed writes.** Every write (Task 3's list) into a value with `element` set and no sites records
  a `TypedWrite`.

- [ ] **Step 1: Write the failing tests** (`TEST(TypeInference, ...)`, same helper):
  - `NativeResults`: `fun f(x: float, n: int) { var a = sqrt(x)\nvar b = abs(n)\nvar c = abs(x)\nvar d = len([1])\nreturn a }`
    gives `a` `"float"`, `b` `"int"`, `c` `"float"`, `d` `"int"`.
  - `ScriptCalleesAreSpecialized`: `fun key(a, b) { return a * 10000 + b }`, then
    `fun f(x: int, y: float) { var k = key(x, x)\nvar m = key(x, y)\nreturn k }`.
    `k` is `"int"`, `m` `"float"`, and `all()` holds 3 specializations (`f`, `key` with two ints,
    `key` with int and float).
  - `RecursionNeedsAReturnType`: `fun r(n: int) { if (n < 1) { return 0 }\nreturn r(n - 1) }` gives
    `recursive == true`. With `): int` added it gives `returns.text() == "int"` and
    `recursive == false`.
  - `CallFacts`: `var h = 5\nfun g(x) { return x }\ng = 7\nfun f(p) { var a = g(1)\nvar b = nope(1)\nvar c = p(1)\nreturn a }`
    records three `CallFact`s:
    - `g`: `Unknown`, `"is not a function it can compile"`;
    - `nope`: `Unknown`, `"has no signature"`;
    - `p`: `Value`.
  - `PopAndPush`: `fun f() { var xs = [1.5]\nvar a = pop(xs)\nxs.push(2.5)\nreturn a }` gives
    `"float?"`.
  - `GlobalsRead`: `import "math"\nconst R = 40.0\nvar w = 3\nfun f() { var a = R * 2\nvar b = PI\nvar c = w\nreturn a }`
    gives `a` `"float"`, `b` `"float"`, `c` `"unknown"`.
  - `TypedWritesAreRecorded`: `fun f(xs: [float]) { xs.push(1)\nxs[0] = 2.5 }` records 2
    `TypedWrite`s. The first has `written.text() == "int"` and `element.text() == "float"`.
- [ ] **Step 2: Run** — the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `./test_compiler --gtest_filter='TypeInference.*'` — all pass (Task 3's too).
- [ ] **Step 5: Commit**, message `PgScript: the typer follows calls: script functions specialized, natives by signature`.

---

### Task 5: TypeInferencePass: a `native fun` types fully or refuses to compile

**Files:**
- Create: `/src/Engine/Compiler/ast/pass/type_inference.h`, `/src/Engine/Compiler/ast/pass/type_inference.cpp`
  (add it to `/CMakeLists.txt` beside the other `ast/pass` files)
- Modify: `/src/Engine/ECS/entitysystem.cpp:1130`. Add the pass right after
  `ProgramConstsPass`, outside the `O2` block, so it runs at every level.
- Test: `/test/pgcompiler/unit/test_type_inference.cc`

**Interfaces:**
- Consumes: `ProgramTypes`, `FunctionTypes`, `CallFact`, `TypedWrite` (Tasks 3–4).
- Produces: `class TypeInferencePass : public AstPass`:
  - `getName() == "TypeInference"`;
  - `required() == true`;
  - `runPass` changes nothing and returns false;
  - `takeErrors()` returns the problems;
  - `const ProgramTypes* types() const` gives the last run's types (nullptr when the file had no
    `native fun`). Phase 3 reads it.

When it runs:
- It does nothing unless one of this file's top-level statements is a `FunctionStatement` with
  `isNative`. A module is compiled with its own run of the passes, so its own `native fun`s are
  checked there.
- For each such function, it types it with its parameter specifiers (`Type::fromSpec`; phase 1
  already refuses one without). Then it checks that function and every specialization reached
  from it.

**The errors.** Each is a string
`"<file>:<line>: native fun '<f>': <what>"`:
- `<file>` is `vm->currentFileName`, or `<script>` when it is empty;
- `<line>` is `ast::lineOf` of the expression or statement;
- `<f>` is the marked function's name, even when the problem is in a callee.

The problems, in this order of checking:

| Problem | `<what>` |
|---|---|
| an `AnonymousFunction`, nested `fun` or `class` in a body | `a closure or nested fun cannot be compiled` |
| `this` | `this cannot be compiled` |
| a `Value` call | `a call of a value cannot be compiled` |
| an `Unknown` call | `'<name>' <why>` |
| a recursive specialization | `'<name>' calls itself: give it a return type` |
| a `TypedWrite` whose `written` (without none) does not fit `element` exactly (an int into a `[float]` does not) | `'<expr>' is <written> but the list holds <element>: convert it first` |
| an expression whose value is used, and whose type isn't `isOne()` (and isn't `none`) | `'<expr>' is <type>: give it a specifier` (`<expr>` is `prettyPrint()`) |

Report each expression only once. Report a union only where it is first made, not again for every
expression made from it. In practice that means checking `locals` and the expressions that are
not `Var`/`Assign`.

- [ ] **Step 1: Write the failing tests** (`TEST(TypeInferencePass, ...)`). Compile with the
  `errorAt` helper of `test_typed_conversions.cc` (copy it), expecting `COMPILE_ERROR` and the
  message, at O0 and at O3:
  - `AUnionIsRefused`: `native fun f(n: int) { var pi = 0\nfor (var i = 0; i < n; i++) { pi = pi + 0.5 }\nreturn pi }`
    gives `native fun 'f': 'pi' is int|float: give it a specifier`.
  - `AClosureIsRefused`: `native fun f(n: int) { var g = fun() { return 1 }\nreturn n }`.
  - `AValueCallIsRefused`: `native fun f(n: int) { var p = n\nreturn p(1) }`.
  - `AReassignedCalleeIsRefused` (Review Focus 5): `fun g(x) { return x }\ng = 5\nnative fun f(n: int) { return g(n) }`
    gives `'g' is not a function it can compile`.
  - `ANativeWithoutSignatureIsRefused`: a test native `nosig` defined with no signature;
    `native fun f(n: int) { return nosig(n) }` gives `'nosig' has no signature`.
  - `AWrongWriteIsRefused`: `native fun f(xs: [float]) { xs.push(1) }` gives
    `'1' is int but the list holds float: convert it first`. The `<expr>` text is what
    `prettyPrint()` gives for the literal; adjust the assertion to it if it prints differently,
    and ledger that.
  - `RecursionIsRefused`: `native fun f(n: int) { if (n < 1) { return 0 }\nreturn f(n - 1) }` gives
    `'f' calls itself: give it a return type`.
  - `TypedCodeCompiles`: each of these compiles and runs (`InterpretResult::OK`) at O0 and O3:
    - `/examples/PgCompiler/typed_specifiers.pg`'s `mean`;
    - compute_pi with `native fun computePi(iterations: int): float` and `var pi: float = 0`;
    - matmul's `multiply` marked with `A: [float], B: [float], C: [float], n: int`;
    - the neighbour loop of `/benchmark/aot_experiment/bench_boids.pg`'s `flockStep`, with its
      parameters specified:
      - `xs, ys, vxs, vys: [float]`, `cxs, cys: [int]`, `grid: {[int]}`, `n: int`,
        `dt, width, height: float`, `outX, outY, outVx, outVy: [float]`;
      - `cellKey` given `(cx: int, cy: int): int`.

      If it doesn't type, the message says what's missing. Add that specifier to the test script,
      and ledger it as a finding about what boids needs.
  - `NoNativeFunNoWork`: a 2000-line program without `native fun` (generate it in the test:
    `fun fN(a) { return a + N }` 2000 times) leaves `types()` null after `runPass`.
- [ ] **Step 2: Run** — fails (the pass doesn't exist).
- [ ] **Step 3: Implement** the pass and register it.
- [ ] **Step 4: Run** `./test_compiler` (whole). Expect every earlier test, `typed/` scripts included,
  to pass, plus the new ones.
- [ ] **Step 5: Commit**, message `PgScript: TypeInferencePass, a native fun types fully or says what to specify`.

---

### Task 6: `--dump-ssa` shows the types

**Files:**
- Modify:
  - `/src/Engine/Compiler/ast/analysis/ssa.h`, `/src/Engine/Compiler/ast/analysis/ssa.cpp`
    (`BodyIR::dump`);
  - `/examples/PgCompiler/application.cpp` (`dumpSsa`).
- Test: `/test/pgcompiler/unit/test_type_inference.cc`

**Interfaces:**
- Consumes: `ProgramTypes`, `FunctionTypes::expressions` (Task 3).
- Produces: `std::string BodyIR::dump(const std::function<std::string(const void* origin)>& note = {}) const`.
  Each node line whose `origin` the function answers non-empty gets `"   : " + note(origin)`
  appended. With no function, the output is byte-identical to today.

In the CLI, `dumpSsa` types each top-level function:
- through one `ProgramTypes` (a VM set up as the run's, `readProgram` on the parsed statements);
- with parameters from their specifiers, `unknown` for one without;
- the note being `expressions[origin].text()`.

A parameter node's origin is its `Var` expression: it is noted with its parameter's type.

- [ ] **Step 1: Write the failing tests:**
  - `TEST(TypeInference, DumpNotesTypes)`: for `fun f(x: float) { var y = x * 2\nreturn y }`, the
    dump with a note from `typeOf(f, {})`'s `expressions` contains `"   : float"`.
  - The dump with no note equals `dump()` as it was. Compare with the old one-argument call on the
    same IR.
- [ ] **Step 2: Run** — compile error.
- [ ] **Step 3: Implement**, including the CLI.
- [ ] **Step 4: Run** the tests. Then
  `./PgCompilerBootstrap --dump-ssa ../examples/PgCompiler/typed_specifiers.pg` from `/release`.
  In the `mean` block, `%9 = pure %6 %8` must read `   : float` and `%8 = field %0 *` must read
  `   : float?`.
- [ ] **Step 5: Commit**, message `CLI: --dump-ssa shows each value's type`.

---

### Task 7: Whole-suite check and as-built notes

- [ ] **Step 1:** `cd /release && make -j4 test_compiler test_chronicle PgCompilerBootstrap pgscript_run` — exit 0.
- [ ] **Step 2:** `./test_compiler` (all pass), `./test_chronicle` (all pass), and from the repo
  root `bash benchmark/comparisons/script/check_semantics.sh` (`all semantics checks passed`).
- [ ] **Step 3:** Time a compile of a program without `native fun` before and after. Use
  `/release/test/pgcompiler/scripts/*` through `test_compiler`'s total time, which was 13 s in
  phase 1 (`[==========] ... (13019 ms total)`). It must stay within noise (±10%).
- [ ] **Step 4:** Add a "Phase 2 as built" note under the design's section 3 with:
  - what the code decided beyond the text: sites, escape, the 8-round cap, the error texts;
  - what boids needed (Task 5's finding).

  Commit with message `Design: typed natives, phase 2 as built`.
