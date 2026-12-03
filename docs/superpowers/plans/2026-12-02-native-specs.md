# Native specs Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Each C++ native declares, in a `NativeSpec` beside its function, what it takes, what it
gives and what it does to its arguments. Every name-keyed native list in the analyses is replaced by
those declarations, and `sort` gets its first specific overload.

**Architecture:**
- **Declarations, VM side.** `NativeSpec` and `NativeDeclaration` are plain data in
  `/src/Engine/Compiler/native_spec.h`. Every registration path stores them, and the VM answers
  `nativeDeclarationOf(name)`.
- **Facts, analysis side.** `NativeFacts` (`/src/Engine/Compiler/ast/analysis/native_facts.h`) parses
  the type strings once. It derives what each analysis used to read from its own list:
  - `kindOf` gives the old `NativeKind`, now computed from the spec rather than the name;
  - it also answers `readOnly`, `listWriter`, `noTable`, `measures` and `arity`.

  Passes run with no VM in the unit tests, so `NativeFacts` falls back to the base modules' specs.
- **Types and overloads.** The typer reads its shapes from `NativeFacts`, with type variables and
  function types. A new O2+ pass, `NativeOverloadsPass`, types functions that call an overloaded
  native and rewrites a proved call to its overload's hidden name (`sort@0`).
- **The test mode.** A test file in `test_compiler` calls every native that has a spec, and checks it
  against that spec.

**Tech Stack:** C++17 (`-pedantic`, GCC/Clang/Emscripten), gtest (`test_compiler`), PgScript.

**Spec:** `/docs/superpowers/specs/2026-12-02-native-specs-design.md` (approved 2026-12-02, 9400c1b4).
The sections this plan relies on:
- "The struct" for the vocabulary;
- "Registration and placement";
- "Overload choice";
- "Specs belong to a VM, and `.pgc` files";
- "The test mode".

**Not in this plan: the spec's "Gain" step.** That is the summaries modelling `Reorders`,
`CalledWith` and `Outside`, plus the "outside" bit in `Summary`. It gets its own plan once this one
has landed, because its list of expected differences can only be written by running this plan's
build.

**Figures:** drawn by `/docs/superpowers/plans/figures/native-specs/figures.pg`. Re-run it after
editing:

```
release/PgCompilerBootstrap docs/superpowers/plans/figures/native-specs/figures.pg
```

![chain: NativeSpec beside its function, registration, NativeDeclaration per VM, NativeFacts, then SSA/summaries/effects, loop ownership/hoisting/list methods, typer, NativeOverloadsPass](figures/native-specs/chain.svg)

## One native, end to end: `sort`

The same native through every task. The values are the ones the tests pin.

**Task 1: declared.** In `/src/Engine/Helpers/algorithmmodule.h`:

```cpp
static const NativeSpec sortList{
    "<T> [T]",
    {Param("[T]", Reorders | Returned), Param("(T,T)->any?", Reads, CalledWith(elementsOf(0), DuringCall))},
};
static const NativeSpec sortTable{
    "[int|string]",
    {Param("{any}"), Param("(int|string,int|string)->any?", Reads, CalledWith(keysOf(0), DuringCall))},
};
static const NativeSpec sortNumbers{"[int|float]", {Param("[int|float]", Reorders | Returned)}};

addNativeFunction("sort", nativeSort, {sortList, sortTable});
addOverload("sort", nativeSortNumbers, {sortNumbers});     // global "sort@0"
```

**Task 2: parsed.** `NativeFacts::shapes("sort")` gives two shapes:
- `sortList`:
  - type variables `{T}`;
  - parameters `[T]` and `(T,T)->any?`, where the second has kinds `Function|None`, two parameter
    types `T` and `T`, and an unknown result;
  - result `[T]`.
- `sortTable`: parameters `{unknown}` and `(int|string, int|string)->unknown?`; result `[int|string]`.

**Task 3: classified.** `kindOf("sort")` is `NativeKind::None`, so it is still an unknown call, as
today. Its effects (`Reorders`, `CalledWith`) are outside the old vocabulary, and the reproduce rule
reads such effects as unknown.
- `kindOf("push")` is `Push`, as the old table said, now derived from `StoredIn(0)` on parameter 1.
- `kindOf("atan2")` becomes `Fresh`. The old table did not list it, and this is one of the listed
  gains.

**Task 5: typed.** In `fun f() { var xs = [3, 1, 2]; xs.push(4); return sort(xs) }`:
- `xs` is `[int]`;
- `sort(xs)` matches `sortList` with `T = int`;
- the result is `[int]`, through `Returned` on parameter 0.

**Task 6: rewritten.** `xs` is proved `[int]`, which fits `[int|float]`, so the call becomes
`sort@0(xs)`. The output is unchanged: `[1, 2, 3, 4]`.

![overload: sort(xs) in a fun, typer (lenient) types xs, fits sortNumbers? proved goes to sort@0 (nativeSortNumbers), not proved stays sort (nativeSort)](figures/native-specs/overload.svg)

**Task 7: checked.** The test mode calls `nativeSort` and `nativeSortNumbers` on the same generated
`[int]`, `[float]` and `[int|float]` lists. Results and effects must be equal, and the list must be
reordered and not otherwise changed. It also passes a recording comparator through a script, and
checks that each argument was an element of the list at entry.

## Global Constraints

- **Build:** in `/release`, with `make -j4 <target>`, never a bare `-j`. Use make's exit code, not a
  piped `tail`. The targets are `test_compiler` and `PgCompilerBootstrap`.
- **Shared tree:** other sessions share `/home/corse/Documents/PgEngine` (branch `Chronicle`).
  - No `git stash`, no checkout or reset to get a baseline.
  - Targeted edits only; `git add` named files only.
  - `vm.h`, `vm_core.cpp`, `vm_helpers.cpp`, `algorithmmodule.h`, `entitysystem.cpp` and `CMakeLists.txt`
    hold other sessions' uncommitted edits. Edit around them and never revert them.
  - Before committing, check with `git diff --cached` that the staged hunks are yours.
- **Commits:** one after each task. Subjects start with `PgScript: `. No `Co-Authored-By` line.
- **Comments:** follow the surrounding code: prose saying why, no "we".
- **No checks in a normal compile or run** (spec anti-goal).
  - Nothing validates a spec at registration or at startup.
  - A spec string that fails to parse reads as "no spec" in `NativeFacts`, silently. Only the test mode
    reports it.
- **A spec is the whole truth** (spec, "The struct"). A `Param` with no effect written is `Reads`. A
  native with no spec is unknown. Never write a spec that is only partly true.
- **A string key is a field.** `WritesElements` is for list entries and int keys only; a native that
  puts a string key into a table declares `AddsFields`.
- **C++17 with `-pedantic`:** constructors, no designated initializers.
- **The existing experiment pass stays as it is.**
  `/src/Engine/Compiler/ast/pass/experiment_method_inline.{h,cpp}` is uncommitted, behind
  `PG_EXPERIMENT_METHOD_INLINE`, with its own hard-coded lists. Do not convert it and do not commit it.
- **Test baseline:** before Task 1, in `/release`, run `ctest -L compiler` serially and
  `make -j4 test_aot && ./test_aot`. The typed natives' C++ goes through the typer and
  `aot/typed_sz.cpp`, which Tasks 4 and 5 change. Record the failures of both in the ledger
  (`/docs/superpowers/plans/2026-12-02-native-specs.ledger.md`). Afterwards, only those may fail, and
  Tasks 4 to 6 run both.

## Review Focus

1. **The program owns the name.** `fun sort(x) { ... }`, `var split = 3`, or `sort = myOrder`
   somewhere in the program. Then no fact about the native applies: the call stays an unknown
   `Op::Call`, and no overload rewrite happens. This is the `isNative` / `defined` / `rebinds` rule
   that exists today. Tests in Tasks 4 and 6.
2. **The host defined the name before the module, without a spec.** For example,
   `vm.defineNative("split", custom)` and then `import "string"`. The first definition wins
   (`defineNative` returns early), so the declaration must be the global's, which is none, not the
   module's. `nativeDeclarationOf("split")` returns nullptr. Test in Task 1.
3. **A list proved at one point and changed through an alias.** `var xs = [3, 1]; g(xs);` where `g`
   pushes a string, or `xs` held in a table, or a list from a parameter with no specifier. No overload
   is chosen unless every kind and element is proved. Test in Task 6.
4. **The overload's name at load and at error time.**
   - A `.pgc` compiled with `sort@0` must run in a fresh VM that imports `algorithm`.
   - A script that calls `sort` without `import "algorithm"` must not be rewritten. It still fails
     with `Undefined global variable 'sort'.`, not `'sort@0'`.

   Tests in Task 6.
5. **Equal numbers in the numbers overload.** `[1, 1.0, 2, 1]` must come out in the same order from
   `nativeSortNumbers` and `nativeSort` (a stable sort, ints and floats compared as doubles). So must
   `[]` and a one-element list. Tests in Tasks 6 and 7.

---

### Task 1: The struct, and every registration path stores it

**Files:**
- Create: `/src/Engine/Compiler/native_spec.h`, `/src/Engine/Compiler/native_spec.cpp`
- Modify: `/src/Engine/Compiler/native_module.h` (around `addNativeFunction`, lines 41-47; the private
  maps, lines 62-68)
- Modify: `/src/Engine/Compiler/vm.h`. The pieces, in file order:
  - `NativeModuleData`, lines 810-816;
  - `registerNative`, line 1015;
  - `createNativeFunction`, line 1042;
  - `defineNative`, line 1056;
  - `nativeSignatureOf`, lines 1073-1092 (kept until Task 3);
  - `addNativeMethod`, line 1123;
  - `addNativeModule`, line 1137;
  - `loadNativeModule`, line 1153.
- Modify: `/src/Engine/Compiler/object.h:53-59` (`NativeFunction` gains `uint32_t specIndex = 0`)
- Modify: `/CMakeLists.txt` (add `native_spec.cpp` beside `vm_helpers.cpp` in both source lists; add the
  test file to `test_compiler`'s list, lines 2076-2107)
- Test: `/test/pgcompiler/unit/test_native_specs.cc` (new; suite `NativeSpecRegistration`)

**Interfaces (produces), in `namespace pg`:**

```cpp
enum Effect : uint32_t { Reads = 1, WritesElements = 2, Reorders = 4, WritesFields = 8, AddsFields = 16, Keeps = 32, Returned = 64 };
enum NativeFlag : uint32_t { NoFlag = 0, Pure = 1, Outside = 2, RunsScripts = 4, Measures = 8 };

struct ResultFrom { enum Kind : uint8_t { Fresh, EntryOf, FieldOf, Holding } kind = Fresh; int8_t arg = -1, key = -1, fallback = -1; };
ResultFrom fresh();
ResultFrom entryOf(int arg);
ResultFrom fieldOf(int table, int key, int fallback = -1);
ResultFrom holding(int arg);

struct Placement { enum Kind : uint8_t { Nowhere, StoredIn, EntriesStoredIn } kind = Nowhere; int8_t into = -1; };
Placement StoredIn(int into);
Placement EntriesStoredIn(int into);

struct Source { enum Kind : uint8_t { Unsaid, ElementsOf, KeysOf, DeclaredTypes } kind = Unsaid; int8_t arg = -1; };
Source elementsOf(int arg);
Source keysOf(int arg);
Source declaredTypes();

enum When : uint8_t { AnyTime, DuringCall };
struct CallContract { Source with; When when = AnyTime; };
CallContract CalledWith(Source with, When when);

struct Param {
    Param(const char* type, uint32_t effects = Reads);
    Param(const char* type, uint32_t effects, Placement placement);
    Param(const char* type, uint32_t effects, CallContract calls);
    std::string type; uint32_t effects; Placement placement; CallContract calls;
};

struct NativeSpec {
    NativeSpec(const char* result, std::vector<Param> params, uint32_t flags = NoFlag, ResultFrom from = fresh());
    std::string result; std::vector<Param> params; uint32_t flags; ResultFrom from;
};

struct NativeOverload { std::string hiddenName; NativeFn function; std::vector<NativeSpec> specs; };
struct NativeDeclaration { std::vector<NativeSpec> specs; std::vector<NativeOverload> overloads; };

// "sort" and 0 -> "sort@0"
std::string overloadName(const std::string& name, size_t index);
```

- **The pieces of a spec:**
  - `Returned` on a parameter is how a native says "the result is this argument". `ResultFrom` has no
    `Arg` kind. This settles a point the spec left to the builder.
  - `Measures` means "the result is argument 0's length". It replaces `isLen` and the `strlen` case in
    `/src/Engine/Compiler/ast/pass/length_hoisting.cpp:34,132`. The spec doesn't list this flag; it is
    my call, and the only way to delete `isLen`.
- **`NativeModule`:**
  - `void addNativeFunction(const std::string& name, NativeFn function, std::vector<NativeSpec> specs = {})`;
  - `void addNativeFunction(const std::string& name, NativeFn function, const std::string& signature)`
    stays until Task 3;
  - `void addOverload(const std::string& name, NativeFn function, std::vector<NativeSpec> specs)` puts
    `function` into `exportedFunctions[overloadName(name, i)]` too, so that `loadNativeModule` and a
    `.pgc`'s `replayImport` define it as a global;
  - a new private `std::map<std::string, NativeDeclaration> exportedDeclarations`.
- **`VM`:**
  - `NativeModuleData::declarations` copies `exportedDeclarations`;
  - `void defineNative(const std::string& name, NativeFn function, std::vector<NativeSpec> specs = {})`;
  - `void registerNative(...)`, with the same new parameter; `registeredDeclarations` is kept beside
    `registeredNativeFunctions`, and `reset()` (line 314) passes it again;
  - `Value createNativeFunction(NativeFn function, std::vector<NativeSpec> specs = {})` stores the specs
    in `std::vector<std::vector<NativeSpec>> objectSpecs` (index 0 stays empty) and sets `specIndex`;
  - `void addNativeMethod(Value classValue, const std::string& methodName, NativeFn function, std::vector<NativeSpec> specs = {})`;
  - `const NativeDeclaration* nativeDeclarationOf(const std::string& name) const`;
  - `const std::vector<NativeSpec>* specsOfObject(Value nativeFunction) const`, for the test mode.
- **The lookup rule:**
  - When `name` is a defined global that came through `defineNative`, the answer is that definition's
    declaration, or nullptr if it was defined without one (Review Focus 2). To know this,
    `defineNative` records every name it defines in `std::unordered_map<std::string, NativeDeclaration> globalDeclarations`,
    an empty declaration included. The lookup tells "defined with nothing" apart from "not defined".
  - Otherwise the answer is the first registered module that declares `name`, as `nativeSignatureOf`
    does today, so no import is needed.

- [ ] **Step 1: Write the failing tests** in suite `NativeSpecRegistration`:
  - `AModuleDeclarationIsFoundBeforeImport`: a test module whose constructor does
    `addNativeFunction("twice", fn, {NativeSpec("int", {Param("int")}, Pure)})`. After
    `vm.addNativeModule("t", m)`, `vm.nativeDeclarationOf("twice")->specs[0].result == "int"`, and
    `flags == Pure`.
  - `AnOverloadIsAGlobalAfterImport`: a module with `addOverload("twice", fn2, {...})`. After
    `interpretFromText("import \"t\"\nprint(twice@0(2))")`, the output is `fn2`'s value. The declaration
    has `overloads[0].hiddenName == "twice@0"`.
  - `AHostDefinitionWithoutSpecHidesTheModules` (Review Focus 2): `vm.defineNative("twice", other)`
    before `addNativeModule`. Then `nativeDeclarationOf("twice") == nullptr`.
  - `RegisteredDeclarationsSurviveReset`: `registerNative("r", fn, {spec})`, then `vm.reset()`. The
    declaration is still found.
  - `ANativeObjectKeepsItsSpecs`: `createNativeFunction(fn, {spec})` and `addNativeMethod(klass, "m", fn, {spec})`.
    `specsOfObject` returns the spec for both, and nullptr for a native made without one.
  - `TheSpecHoldsWhatWasWritten`: the `sortList` value from the worked example has two params:
    - `params[0].effects == (Reorders | Returned)`;
    - `params[1].calls.with.kind == Source::ElementsOf` and `params[1].calls.when == DuringCall`.
- [ ] **Step 2: Run them and see them fail.** Run
  `cd release && make -j4 test_compiler && ./test_compiler --gtest_filter='NativeSpecRegistration.*'`.
  Expected: it doesn't compile (`NativeSpec` is unknown).
- [ ] **Step 3: Implement the interfaces above.** `native_spec.cpp` holds the free functions and the
  constructors.
- [ ] **Step 4: Run the tests.** Same command; all 6 pass. Then `ctest -L compiler`: only the ledger's
  failures.
- [ ] **Step 5: Commit.** `PgScript: NativeSpec, a native's declaration, stored by every registration path`

### Task 2: `NativeFacts` parses specs into types

**Files:**
- Create: `/src/Engine/Compiler/ast/analysis/native_facts.h`, `native_facts.cpp`
- Modify: `/src/Engine/Compiler/ast/analysis/types.h` and `types.cpp`:
  - `Type` gains `Kind::Variable = 512`, with a `std::string variable` member;
  - `Function` gains `std::shared_ptr<const FunctionShape> function`;
  - `text()` prints `T`, `(T,T)->any`;
  - `join` keeps function shapes only when they are equal.
- Create: `/src/Engine/Helpers/base_native_specs.cpp` and `.h`: `const NativeSpecTable& baseNativeSpecs()`.
  It is built once, from `AlgorithmModule`, `StringModule`, `MathModule`, `RandomModule`, `FileModule`
  and the `__` builtins of `/src/Engine/Compiler/vm_helpers.cpp:548-552`. It is empty until Task 3
  writes the specs.
- Modify: `/CMakeLists.txt` (both lists)
- Test: `/test/pgcompiler/unit/test_native_specs.cc` (suite `NativeFactsParse`)

**Interfaces:**
- Consumes: Task 1's `NativeSpec`, `NativeDeclaration`, `VM::nativeDeclarationOf`.
- Produces, in `pg::ast::analysis`:

```cpp
struct FunctionShape { std::vector<Type> parameters; Type result; bool variadic = false; };

struct NativeShape {
    std::vector<std::string> variables;   // "<T>" -> {"T"}
    Type result;
    std::vector<Type> parameters;
    bool variadic = false;
    const NativeSpec* spec = nullptr;      // what it was parsed from
};

// Type text for specs: today's specifier grammar plus unions (int|string), none, T (a declared
// variable), (A, B) -> R, T? and a trailing T...; nullopt when it is not one
std::optional<NativeShape> parseSpec(const NativeSpec& spec);

class NativeFacts {
public:
    explicit NativeFacts(const VM* vm);    // vm == nullptr: baseNativeSpecs()
    const NativeDeclaration* declaration(const std::string& name) const;
    const std::vector<NativeShape>& shapes(const std::string& name) const;   // parsed once, cached; specs that fail are dropped
};
```

- **`NativeSpecTable`** (in `base_native_specs.h`) is a
  `std::map<std::string, NativeDeclaration>`, plus a lookup.
  - `NativeFacts` reads `vm->nativeDeclarationOf`, or the table when there is no VM.
  - The parser is a real tokenizer:
    - `|` at depth 0 of a parameter is a union, never an overload separator (an overload is another
      `NativeSpec`);
    - `,` splits only at depth 0;
    - `->` binds a function type.
  - It reuses `parseTypeText` for the plain names, and so keeps its two-level nesting limit.

- [ ] **Step 1: Write the failing tests** in suite `NativeFactsParse`:
  - `ParsesTheSortList`: `parseSpec(sortList)` gives:
    - `variables == {"T"}`;
    - `parameters[0].text() == "[T]"`;
    - `parameters[1].text() == "(T,T)->any?"`;
    - `result.text() == "[T]"`.
  - `UnionsInsideAParameter`: `parseSpec(NativeSpec("[int|string]", {Param("{any}")}))` gives
    `result.text() == "[int|string]"`.
  - `VariadicAndNone`: `NativeSpec("none", {Param("any...")})` gives `variadic == true` and
    `result.text() == "none"`.
  - `AnUndeclaredVariableIsRefused`: `NativeSpec("[U]", {Param("[U]")})` gives nullopt.
  - `AMalformedSpecIsDroppedSilently`: a declaration with one good spec and one `"[int"` spec gives
    `shapes(name).size() == 1`, with no output on stderr.
  - `NoVmReadsTheBaseTable`: `NativeFacts(nullptr).declaration("nope") == nullptr`. This becomes a real
    lookup in Task 3.
- [ ] **Step 2: Run and see them fail.**
  `./test_compiler --gtest_filter='NativeFactsParse.*'` does not compile.
- [ ] **Step 3: Implement the parser and `NativeFacts`.** Each `Type` built from a spec string goes
  through `Type::of` and the existing constructors, so `Unknown` collapses as it does today.
- [ ] **Step 4: Run them.** All 6 pass, and `ctest -L compiler` shows only the ledger's failures.
- [ ] **Step 5: Commit.** `PgScript: NativeFacts, native specs parsed into the typer's types`

### Task 3: Specs for the base natives; the signature strings go

**Files:**
- Modify: `/src/Engine/Helpers/algorithmmodule.h`, `stringmodule.h`, `mathmodule.h`, `randommodule.h`,
  `/src/Engine/Files/filemodule.h`, `/src/Engine/Compiler/vm_helpers.cpp:548-552` (the `__` builtins),
  and `/src/Engine/ECS/entitysystem.cpp:932` (`print`).
- Modify: `/src/Engine/Helpers/base_native_specs.cpp` (fill it)
- Modify: `/src/Engine/Compiler/native_module.h` and `vm.h`: remove the string-signature
  `addNativeFunction`, `exportedSignatures`, `NativeModuleData::signatures`, `nativeSignatures` and
  `nativeSignatureOf`.
- Modify: `/src/Engine/Compiler/ast/analysis/typer.cpp:1229-1240`: `ProgramTypes::signatureOf` becomes a
  `NativeSignature` built from `NativeFacts::shapes`, with variables and function types read as
  `Unknown` and `Function` until Task 5.
- Test: `/test/pgcompiler/unit/test_native_specs.cc` (suite `BaseSpecs`)

**Interfaces:**
- Consumes: Tasks 1 and 2.
- Produces:
  - a spec for every native named in the lists of Task 4, plus `sort`, `print`, `readFile`,
    `formatNumber`, `log10`, `randomSeed` and the other `random*` natives;
  - the specs as `static const NativeSpec` values beside their functions, so that
    `nativeSortNumbers` (Task 6) and the tests can name them;
  - in `NativeFacts`, the derivations every later task reads:

```cpp
NativeKind kindOf(const std::string& name) const;   // the old enum, moved from ssa.h to native_facts.h (ssa.h includes it)
bool makesTable(const std::string& name) const;     // kindOf == Fresh and the result may be a list or table
bool readOnly(const std::string& name) const;       // every param Reads only, no CallContract, no RunsScripts (Outside allowed)
bool listWriter(const std::string& name) const;     // param 0 a list type with WritesElements, no RunsScripts
bool returnsEntry(const std::string& name) const;   // ResultFrom EntryOf(0)
bool noTable(const std::string& name) const;        // result type has no List, Table or Unknown kind, no RunsScripts
bool measures(const std::string& name) const;       // flag Measures
int  storedFrom(const std::string& name) const;     // the param with StoredIn(0), or -1
std::set<std::string> listWriters() const;          // every declared name with listWriter, plus those that measure a list
```

- **`kindOf` rules.** Apply them in order, over all of a name's specs; when the specs disagree, the
  answer is `None`:
  1. `RunsScripts`, `Outside`, `Keeps`, `Reorders`, `WritesFields`, a `CallContract`, or a function
     parameter: `None`. This is the reproduce rule.
  2. Param 1 with `EntriesStoredIn(0)`: `Merge`.
  3. `AddsFields` anywhere: `None`.
  4. Param 0 with `WritesElements`:
     - `StoredIn(0)` on param 1: `Push`;
     - on param 2: `Insert`;
     - else `EntryOf(0)`: `Take`;
     - else `None`.
  5. Every param `Reads` only. Then the result decides:
     - `FieldOf`: `Lookup`;
     - `EntryOf`: `Entry`;
     - `Holding`: `Copy`, which takes `IndexBy`'s place, since every switch handles both alike;
     - a `Returned` param: `None`;
     - otherwise `Fresh`.
- **Specs that need care:**
  - `merge`: `Param("{any}", Reads | AddsFields | WritesFields | Returned)` and
    `Param("{any}", Reads, EntriesStoredIn(0))`.
  - `pop`: `NativeSpec("<T> T?", {Param("[T]", Reads | WritesElements)}, NoFlag, entryOf(0))`.
  - `push`: `NativeSpec("<T> [T]", {Param("[T]", Reads | WritesElements | Returned), Param("any", Reads, StoredIn(0))})`.
  - `print`: `NativeSpec("none", {Param("any...")}, Outside)`.
  - `readFile`: `NativeSpec("string", {Param("string")}, Outside)`.
  - `random*`: `Outside`.
  - `len` and `strlen`: `Measures`, `Pure`.

- [ ] **Step 1: Write the failing golden test.** `DerivedListsMatchTheOldOnes` holds the old lists
  verbatim as constants in the test:
  - `nativeKind`'s table (`ssa.cpp:22-44`);
  - `makesTable`;
  - `readOnlyNatives`, `listNatives` and `noTableNatives` (`loop_ownership.cpp:13-30`);
  - `isLen`.

  It checks that `NativeFacts(nullptr)` derives the same set for each, apart from these expected gains,
  each written as a separate set with a one-line reason:
  - `kindOf`: `atan2`, `log10` and `formatNumber` become `Fresh` (Pure, previously unlisted). `IndexBy`
    is reported as `Copy`.
  - `readOnly`: `copy`, `deepCopy`, `findBy`, `pick`, `indexBy`, `typeOf`, `log10` and `formatNumber`
    are added (they read only).
  - `noTable`: every Pure numeric or string native is added (result never a table).
  - `measures`: `len`, `__len`, `strlen`.

  Any other difference fails the test and names the native.
- [ ] **Step 2: Write the failing tests** `EveryBaseSpecParses` (every spec in `baseNativeSpecs()`
  parses) and `SortHasTwoShapesAndNoKind` (the worked example's Task 3 facts).
- [ ] **Step 3: Run and see them fail.**
  `./test_compiler --gtest_filter='BaseSpecs.*'` fails on empty sets.
- [ ] **Step 4: Write the specs, the derivations, and the string removal.**
  - The 13 string signatures become specs with the same types.
  - The typer still compiles against `signatureOf`.
- [ ] **Step 5: Run.** `BaseSpecs.*` passes. Then `ctest -L compiler`, which must include
  `TypeInference.*` unchanged: only the ledger's failures.
- [ ] **Step 6: Commit.** `PgScript: specs for the base natives; signature strings replaced`

### Task 4: The analyses read `NativeFacts`; the lists are deleted

**Files:**
- Modify:
  - `/src/Engine/Compiler/ast/analysis/ssa.h` and `ssa.cpp`:
    - delete `nativeKind()` and its table (`ssa.cpp:20-48`);
    - `buildFunction`, `buildMethod` and `buildTopLevel` take `const NativeFacts& natives` after
      `isNative`;
    - `namedCall` (`:977`) reads `natives.kindOf`;
    - `:896` reads `natives.isListMethod`.
  - `/src/Engine/Compiler/ast/analysis/summaries.h` and `summaries.cpp`: `summarize` takes
    `const NativeFacts&`; the switches at `:413`, `:552` and `:853` read `kindOf` and `makesTable`;
    `makesTable()` is deleted.
  - `/src/Engine/Compiler/ast/pass/effects.h` and `effects.cpp`: `ProgramEffects::analyze(files, imports, origins, const NativeFacts&)`;
    `:1556` and `:1713` test `natives.declaration(name) != nullptr` instead of `nativeKind != None`.
  - `/src/Engine/Compiler/ast/pass/program_consts.cpp:54`: passes `NativeFacts(vm)`.
  - `/src/Engine/Compiler/ast/pass/loop_ownership.h` and `.cpp`:
    - delete `readOnlyNatives`, `listNatives`, `noTableNatives` and the two inline ten-name lists
      (`.cpp:156`, `.h:190`);
    - `FunctionScope` holds a `const NativeFacts*`;
    - `:574` reads `returnsEntry`;
    - `o.gave(...)` reads `storedFrom`.
  - `/src/Engine/Compiler/ast/pass/length_hoisting.cpp` (`:34`, `:132`) and
    `/src/Engine/Compiler/ast/pass/row_hoisting.cpp:40`: `isLen` and the `strlen` case become
    `natives.measures`.
  - `/src/Engine/Compiler/ast/pass/ast_analysis.h:73-81`: delete `isListMethod` and `isLen`.
    `listMethodGlobal` stays.
  - `/src/Engine/Compiler/ast/pass/list_methods.cpp:23`: `arities` becomes
    `natives.arity("__" + m) - 1`, over the methods `natives.isListMethod` accepts.
  - `/src/Engine/Compiler/ast/pass/entity_loop_lowering.cpp:746`: reads `natives.isListMethod`.
  - `/src/Engine/Compiler/ast/pass/ast_survey.cpp:215-217`: reads `listWriter`.
  - `/src/Engine/Compiler/aot/typed_sz.cpp` (landed with phase 3, 2026-12-02; its TODO points at
    this spec). `isResizing` (`:73`) becomes `listWriter("__" + method)`. `leavesListsAlone` (`:85`)
    becomes `readOnly`, which allows `Outside`, so `print` stays harmless. `typedNative` gets a
    `NativeFacts` from `programTypes.vm()`.
  - Out of scope: `/tools/gen_natives.pg`'s `isPureNative` (`:336`) and its C++ name mapping. That is
    PgScript reading the typed `.sz`, and it would need the facts written into the `.sz`. It is a
    follow-up, noted in the ledger.
  - The typer's unused local `isListMethod` (`typer.cpp:110`) is deleted.
- Modify tests:
  - `/test/pgcompiler/unit/test_effects.cc`: the calls at `:121, 257, 295, 353, 478/485, 790, 902` pass
    `NativeFacts(nullptr)`, and the direct `nativeKind` checks at `:272-273` become `kindOf`;
  - `test_type_inference.cc:610`, the same.
- Test: the existing suites `EffectSsa`, `EffectSummaries`, `ProgramEffects`, `LengthHoisting`,
  `RowHoisting` and `ListMethods`, plus new cases in `NativeFactsUse`.

**Interfaces:**
- Consumes: Task 3's derivations.
- Produces:
  - `bool NativeFacts::isListMethod(const std::string& m) const`: `"__" + m` is declared and its
    param 0 is a list type;
  - `int NativeFacts::arity(const std::string& name) const`: the param count of its first shape, or -1.
  - Each pass constructs `NativeFacts(vm)` once per `runPass`, where its `VM*` already is.

- [ ] **Step 1: Write the failing tests** in `NativeFactsUse`:
  - `ADeclaredNativeIsFollowedByItsSpec`: the SSA dump of `fun f(v) { push(v, 1) }` is the same text
    that `EffectSsa` pins today for `push`.
  - `TheProgramsOwnNameIsNotTheNative` (Review Focus 1): `fun split(s) { return 1 }  fun f(s) { return split(s) }`
    gives an `Op::Call`, not `Op::Native`. With `split = 3` assigned somewhere, `ProgramEffects`
    reports `nativeRebound`.
  - `AnUnspeccedHostNativeIsUnknown`: with a VM whose only `split` was defined without a spec,
    `NativeFacts(&vm).kindOf("split") == NativeKind::None`.
- [ ] **Step 2: Run and see them fail.** They don't compile (the new parameter).
- [ ] **Step 3: Move every reader over, then delete the lists.** At the end, `grep -n "\"push\"\|\"__len\"\|\"sqrt\"" src/Engine/Compiler/ast/`
  finds nothing outside `experiment_method_inline.cpp`, `entity_loop_lowering.cpp`'s ECS names, and
  `decoded_chunk.cpp`'s `len` fusion.
- [ ] **Step 4: Run.** The full `ctest -L compiler` shows only the ledger's failures, and every
  `EffectSsa` and `EffectSummaries` dump is unchanged. Then run the AoC examples and Chronicle's
  rules, at O3, with the old and the new binary, and compare the outputs:
  `release/PgCompilerBootstrap test/pgcompiler/examples/adventofcode2026/day1/part2.pg` and
  `release/test_chronicle`. Record the comparison in the ledger.
- [ ] **Step 5: Commit.** `PgScript: the analyses read native specs; the name lists are gone`

### Task 5: The typer reads shapes: variables, function types, placements

**Files:**
- Modify: `/src/Engine/Compiler/ast/analysis/typer.h` and `typer.cpp`:
  - `call` (`:686-872`) matches against `NativeFacts::shapes`, not `NativeSignature`;
  - `listNative` (`:662-684`) and the `plain == "push" or ...` branch (`:814-831`) are deleted;
  - the method form (`:694-723`) looks up `"__" + method`;
  - `ProgramTypes` keeps a `NativeFacts`, built from its `VM*`.
- Modify: `/src/Engine/Compiler/ast/analysis/types.h`: `NativeSignature` and `parseSignature` are deleted.
- Test: `/test/pgcompiler/unit/test_type_inference.cc` (the existing suites) and `test_native_specs.cc`
  (suite `NativeShapesTyped`).

**Interfaces:**
- Consumes: Task 2's `NativeShape`, and Task 3's specs.
- Produces:
  - `static std::optional<Type> instantiate(const NativeShape&, const std::vector<Type>& given)`:
    - it binds each variable from the first argument whose matching part has known kinds;
    - it returns the result with the variables substituted, or nullopt if an argument doesn't fit;
    - an unbound variable is `Unknown`.
  - `static bool fits(const Type& parameter, const Type& argument)`, which is strict:
    - the argument has no `Unknown` kind, and its kinds are a subset of the parameter's;
    - list and table elements are compared recursively;
    - an element that is "nothing yet" does not fit.

    Task 6 uses it to choose an overload. `accepts` stays as it is for `native fun` checking.
  - Placements and results:
    - after a call, each param with `StoredIn(j)` does `writeInto(argument j, argument i)`;
    - `EntryOf(0)` gives `elementOf(arg0).join(None)`;
    - a `Returned` param gives that argument's type after the writes.

- [ ] **Step 1: Write the failing tests** in `NativeShapesTyped`:
  - `SortOfAnIntListIsAnIntList`: the worked example's function returns `[int]`.
  - `PushWidensTheSite`: `var xs = [1]; xs.push("a"); return xs` gives `[int|string]`, exactly as
    `listNative` gave it before.
  - `PopIsTheElementOrNone`: `var xs = [1.5]; return xs.pop()` gives `float?`.
  - `FitsIsStrictOnElements`: `fits([int|float], [int])` is true; `fits([int|float], [string])` is
    false; `fits([int], [unknown])` is false.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement.** The `native fun` refusals keep their exact `why` texts (`has no signature`,
  `does not take (int, string)`), since the existing `TypeInference.*` tests pin them.
  `CallFact::What::ListNative` stays as a fact kind: `aot/typed_sz.cpp` (`:197`, `:306`, `:926`) and
  `gen_natives.pg` (`to == "list"`) emit list calls from it. A call is `ListNative` when its native
  `isListMethod` (by its plain name) and argument 0 is List|None only, as today. Only where its result
  type and its write come from changes: the spec instead of `listNative`.
- [ ] **Step 4: Run.** `NativeShapesTyped.*` and the whole `ctest -L compiler` pass, apart from the
  ledger's failures.
- [ ] **Step 5: Commit.** `PgScript: the typer types native calls from their specs`

### Task 6: `sort`'s numbers overload and the pass that chooses it

**Files:**
- Modify: `/src/Engine/Helpers/algorithmmodule.h`:
  - `static Value nativeSortNumbers(VM*, int argCount, Value* args)`;
  - `addOverload("sort", nativeSortNumbers, {sortNumbers})`.
- Create: `/src/Engine/Compiler/ast/pass/native_overloads.h` and `.cpp`
- Modify: `/src/Engine/ECS/entitysystem.cpp` (`setOptimizationPasses`): register
  `NativeOverloadsPass` right after `FunctionInliningPass` (`:1188`), O2+ only.
- Modify: `/CMakeLists.txt` (both lists)
- Test: `/test/pgcompiler/unit/test_native_specs.cc` (suite `NativeOverloads`)

**Interfaces:**
- Consumes: Task 5's `fits` and `ProgramTypes`, and Task 1's `overloadName`.
- Produces: `class NativeOverloadsPass : public AstPass`, with `getName() == "NativeOverloads"` and
  `size_t rewrittenCalls() const`.
- **The rules of `runPass`:**
  - It does nothing unless the program calls a native whose declaration has overloads. When there is
    no such call, it builds no `ProgramTypes`.
  - It types only the top-level `fun`s (and their nested lambdas' bodies) that hold such a call,
    through `ProgramTypes::typeOf(f, {})`. Top-level code is not typed, which is a known limit and is
    recorded in the pass's header comment.
  - A call is rewritten only when all of these hold:
    - the callee is a `Var` that is not a local, not in `view.defined` and not in `view.poisoned`
      (Review Focus 1);
    - the name is a global of the VM at compile time, or is exported by a module the program imports
      (Review Focus 4);
    - one overload's shape `fits` every argument type.
  - The rewrite replaces the caller with `Var(overloadName(name, i))`, as
    `/src/Engine/Compiler/ast/pass/list_methods.cpp:153` does.
- **`nativeSortNumbers`:**
  - It does what `sortAscending` does on a numbers-only list: a `std::stable_sort` comparing as
    doubles, in place.
  - It returns `retainValue(args[0])`.
  - It doesn't scan for "all numbers or all strings": its spec promises the caller proved it.

- [ ] **Step 1: Write the failing tests** in `NativeOverloads`. Each runs at O0 and at O3 and compares
  the outputs, with the Ast front end, through `EntitySystem::setupVm`:
  - `AProvedIntListGoesToTheOverload`: the worked example. `rewrittenCalls() == 1`, and the output
    is `[1, 2, 3, 4]`.
  - `EqualNumbersKeepTheirOrder` (Review Focus 5): sorting `[1, 1.0, 2, 1]`, `[]` and `[5]` prints the
    same at O0 and O3.
  - `AnEscapedListIsNotProved` (Review Focus 3): `fun g(v) { v.push("a") } fun f() { var xs = [2, 1]; g(xs); return sort(xs) }`.
    Then `rewrittenCalls() == 0`, and the error text is the same at O0 and O3.
  - `TheProgramsSortIsLeftAlone` (Review Focus 1): `fun sort(x) { return 0 }` gives
    `rewrittenCalls() == 0`.
  - `NoImportNoRewrite` (Review Focus 4): with no `import "algorithm"`, the O3 run fails with
    `Undefined global variable 'sort'.`
  - `APgcWithTheOverloadRunsInAFreshVm` (Review Focus 4):
    - compile the worked example to a `.pgc` at O3 (as `/test/pgcompiler/unit/test_ast_passes.cc`
      does for precompiled files; the CLI's `-o` path);
    - load it in a new VM, after `setupVm`;
    - the output is `[1, 2, 3, 4]`.
  - `NoOverloadedCallTypesNothing`: a program without `sort` builds no `ProgramTypes`. A counter on the
    pass checks this.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement the overload, the pass and its registration.**
- [ ] **Step 4: Run.** `NativeOverloads.*` and the whole `ctest -L compiler` pass, apart from the
  ledger's failures. Then measure the compile time of Chronicle's rules at O3 before and after this
  task (`test_chronicle`'s rules-compile timing; see the memory note on its ~250 ms baseline) and of
  AoC 2026 day 1 part 2. Record both in the ledger. Report it if the difference is over 2%.
- [ ] **Step 5: Commit.** `PgScript: sort's numbers overload, chosen where the compiler proves the list`

### Task 7: The test mode

**Files:**
- Modify: `/test/pgcompiler/unit/test_native_specs.cc` (suite `NativeSpecCheck`)
- Create: `/test/pgcompiler/fixtures/native_spec_check.h` and `.cpp` (the generator, the snapshot, the
  checks). Add them to `test_compiler`'s list. Nothing outside the tests links them.

**Interfaces:**
- Consumes: Task 1's `nativeModules[...].declarations` and `specsOfObject`, and Task 2's `parseSpec`.
- Produces:
  - `std::vector<std::string> checkNative(VM& vm, const std::string& name, NativeFn fn, const NativeDeclaration& d, uint32_t seed)`.
    It returns one line per broken claim, `"<name> spec <i>: <what>"`, or an empty vector when the
    native holds.
  - `std::vector<std::string> checkModules(VM& vm, const std::set<std::string>& skip)` runs
    `checkNative` over every declared native of every module in `vm.nativeModules`. The modules in
    `skip` (those needing an ECS, a window, a renderer or input) get only `parseSpec` run on their
    specs.
- **What a check does,** for each spec:
  - generate 20 argument sets from the seed that fit the types (ints, floats, strings, lists and tables
    of them up to 8 entries, none for `?`);
  - snapshot every argument deeply;
  - call `fn` directly;
  - compare. The rules are those of the spec's "The test mode" section.
- **Function parameters.** A spec with a `CallContract` is run through a generated script instead,
  whose function argument records its arguments into a global list. The check reads that list after
  the call returns.
- **Reference counts** (`Keeps`) are read through the VM's slot-header count accessor (pointer heap
  values).
- **Overloads.** Each overload is called beside the general function on the same arguments, and the
  two results and snapshots must be equal.
- **Untested claims.** `Pure`, `Outside` and `RunsScripts` are listed in the output as "trusted, not
  tested".

- [ ] **Step 1: Write the tests.**
  - `EveryBaseNativeHoldsItsSpec`: `checkModules(vm, {...})` on a `setupVm` VM returns an empty
    vector. On failure it prints the lines.
  - `ALieIsCaught`: a test native that pushes into its argument but is declared `Reads` gives exactly
    one line naming `WritesElements`.
  - `AKeptArgumentIsCaught`: a native that keeps a list in a static but doesn't declare `Keeps` gives
    one line.
  - `ACallAfterReturnIsCaught`: a native that stores its function argument and calls it from a later
    native gives one line naming `DuringCall`.
  - `TheNumbersOverloadEqualsTheGeneral` (Review Focus 5): the worked example's Task 7 step, with no
    lines.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement the fixture.** Any line from `EveryBaseNativeHoldsItsSpec` is a wrong spec
  from Task 3. Fix the spec, not the check, unless the check misreads the spec's own words.
- [ ] **Step 4: Run.** `NativeSpecCheck.*` and the whole `ctest -L compiler` pass, apart from the
  ledger's failures. Note `pop`'s reference count: the recon found a suspected extra retain in
  `nativePop` (`algorithmmodule.h:685`). If the check reports it, record it in the ledger and fix it
  in its own commit.
- [ ] **Step 5: Commit.** `PgScript: a test mode that checks every native against its spec`
