# Script Reference Pages Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A PgScript tool, `/tools/gen_script_docs.pg`, that writes `/docs/source/script/components_reference.rst` (what a script can read and write on each `.pgcomp` component) and `/docs/source/script/modules_reference.rst` (each module's functions and prototypes from their `NativeSpec`s), kept current by CI.

**Architecture:** The `.pgcomp` rules move out of `/tools/component_generator.pg` into `/tools/component_lib.pg`, which both the generator and the new tool import, so the page and the proxy cannot disagree. The module page comes from a text scan of the C++ module headers (comments stripped, balanced braces/parens, top-level comma split). The tool's pieces live in `/tools/script_docs/`, tested by a PgScript test runner like the Writer's.

**Tech Stack:** PgScript run by `PgCompilerBootstrap` (natives: `string`, `file`, `algorithm`, `os` for `listDir`/`isDir`), reStructuredText for Sphinx, CMake custom target, GitHub Actions.

**Spec:** `/docs/superpowers/specs/2026-12-10-script-reference-docs-design.md`

## Global Constraints

- Tooling is PgScript, never Python.
- The user runs builds: every `make`/`cmake --build` step is a command for the user (plain `make <target>`, no `-j`). Running `release/PgCompilerBootstrap <script>` is not a build and may be run directly.
- Code comments are ASCII only (no em dashes, arrows, `×`); match the comment style of `/tools/component_generator.pg` and `/tools/gen_natives.pg` (a header comment saying what the file does and how it is run).
- Commits on `dev`, without a `Co-Authored-By` line; stage only the files the task names (other sessions share the tree; no `git stash`, no `git add -A`).
- No `.pgcomp` change may change generated C++: the seeds in `/src/Engine/Components/generated/` stay byte-identical.
- A fact on a page comes from the same source and rule the engine uses; the only hand-kept list is the context table (registering file -> sentence).
- Anything the scan expects but cannot read is a warning on stderr (`log`) and a "not read" line on the page, never dropped; the tool exits non-zero only on a missing input.
- Missing specs print as `name(...)` with "signature not declared" (user decision: ship as is, no spec writing here).
- PgScript traps: a missing key reads `none` (test `typeOf(x) == "none"`); about 120 functions a file; `import` paths are relative to the importing file's folder; a stale `.pgc` next to a `.pg` shadows it (delete any `tools/**/*.pgc` you did not mean to keep).

## Review Focus

1. A spec written over several lines (`mergeSpec`, `insertSpec`, `sortList` in `/src/Engine/Helpers/algorithmmodule.h`) prints like a one-line spec. Test in Task 3 (`multiLineSpec`).
2. A lambda registration whose body holds braces, strings with `{`, `"`, `//` or commas (`ecsnativemodule.h`) is read as one call with the right name, and its spec list (if any) after the body is found. Test in Task 3 (`lambdaWithTrickyBody`).
3. A commented-out `addNativeFunction` (line or block comment) is not listed. Test in Task 3 (`commentedOut`).
4. A `.pgcomp` field with `serialize: false`, an enum type, or a type the proxy maps to `Custom` shows what a script really gets (hidden / name strings / "not read"). Tests in Task 2.
5. A module class registered under two names, or in several files (`input`: `scriptmodules.cpp`, `entitysystem_full.cpp`), is one section listing every context; a registering file missing from the context table prints its path and warns. Test in Task 4 (`twoRegistrations`, `unknownContextFile`).

---

## File Structure

| File | Responsibility |
|---|---|
| `/tools/component_lib.pg` (new) | `ComponentSchema` and the rules: exposed, writable, property type, write event, attach name. No `main`. |
| `/tools/component_generator.pg` (modify) | Imports `component_lib`; its own copies of the moved code are deleted. |
| `/cmake/ColumbaComponents.cmake` (modify) | `component_lib.pg` added to the generator's `DEPENDS`. |
| `/tools/script_docs/rst.pg` (new) | rst text helpers. |
| `/tools/script_docs/cpp_scan.pg` (new) | Text scan of C++: comments, balanced spans, top-level split, string literals. |
| `/tools/script_docs/components_page.pg` (new) | `.pgcomp` schemas -> the components page. |
| `/tools/script_docs/modules_page.pg` (new) | C++ sources -> modules, registrations, globals -> the modules page; the context table. |
| `/tools/script_docs/test/run.pg` (new) | Test runner: `check`/`checkEq` as in `/tools/writer/test/harness.pg`, groups by name. |
| `/tools/gen_script_docs.pg` (new) | Main: walks the inputs, writes both pages. |
| `/src/Engine/Components/*.pgcomp` (modify) | Optional `doc:` on each component and field. |
| `/docs/COMPONENT_SCHEMA_REFERENCE.md` (modify) | Documents the `doc:` keys. |
| `/docs/source/index.rst`, `/docs/source/script/api.rst` (modify) | Toctree entries; "Native Modules" section replaced by a link. |
| `/CMakeLists.txt` (modify) | `GenerateScriptDocs` target. |
| `/.github/workflows/regen_generated.yml` (modify) | Runs the target, adds the pages to drift check and commit, grows `paths:`. |

---

### Task 1: `component_lib.pg`, the generator's rules in one place

**Files:**
- Create: `/tools/component_lib.pg`
- Modify: `/tools/component_generator.pg` (lines 9-118: schema and helpers; `mapTypeToPropertyType` at 622; the writable test at 556-561; the event choice at 1286-1297 and 1310-1318; the short name at 1144-1159)
- Modify: `/cmake/ColumbaComponents.cmake:57-63`

**Interfaces:**
- Produces (all top-level `fun`s and the class, in `/tools/component_lib.pg`):
  - `class ComponentSchema` (moved unchanged; also keeps `this.doc = data["doc"]`, `none` when absent)
  - `getFieldType(field)`, `isEnumType(schema, typeName)`, `getEnumFirstField(schema, typeName)`, `serializationEnabled(schema)` (moved unchanged)
  - `propertyTypeOf(schema, cppType) -> string`: the body of `mapTypeToPropertyType` ("Float", "Vector4D", "String" for an enum, "Custom"...)
  - `isExposed(field) -> bool`: false when `serialize` is `false` (the proxy's skip test, line 547)
  - `isWritable(field) -> bool`: `setter` present and not `"none"`
  - `writeEvent(schema, field) -> string`: the event the setter sends: for `event`, `events[0]` or `<name>Changed`; for `custom_event`, `event_type` or `Capitalized(field)Changed`; else `""`
  - `attachName(schema) -> string`: `shortname`, else the name cut before `Component`

- [ ] **Step 1: Prove the committed seeds match today's generator**

Run, from an empty scratch folder outside the repo (the generator writes into its working folder), for each `/src/Engine/Components/*.pgcomp`:
`/home/corse/Documents/PgEngine/release/PgCompilerBootstrap /home/corse/Documents/PgEngine/tools/component_generator.pg <abs path of .pgcomp>`
then `diff -r . /home/corse/Documents/PgEngine/src/Engine/Components/generated`.
Expected: no difference. If there is one, stop and report it (the seed is stale: not this plan's to fix silently).

- [ ] **Step 2: Create `component_lib.pg` with the interfaces above, and make the generator import it**

Move the code; the generator's call sites call the new functions (`this.mapTypeToPropertyType(t)` becomes `propertyTypeOf(this.schema, t)`, the inline tests become `isExposed`, `isWritable`, `writeEvent`, `attachName`). Add `${COLUMBA_TOOLS_DIR}/component_lib.pg` to `DEPENDS` in `ColumbaComponents.cmake`.

- [ ] **Step 3: Regenerate and diff again**

Same command as Step 1, into an emptied scratch folder. Expected: `diff -r` prints nothing.

- [ ] **Step 4: Commit**

```bash
git add tools/component_lib.pg tools/component_generator.pg cmake/ColumbaComponents.cmake
git commit -m "tools: the .pgcomp rules in component_lib.pg, shared by the generator"
```

---

### Task 2: rst helpers and the components page

**Files:**
- Create: `/tools/script_docs/rst.pg`, `/tools/script_docs/components_page.pg`, `/tools/script_docs/test/run.pg`
- Modify: the 11 `/src/Engine/Components/*.pgcomp` (add `doc:`), `/docs/COMPONENT_SCHEMA_REFERENCE.md`

**Interfaces:**
- Consumes: Task 1's `component_lib.pg` functions; `YamlParser` from `/tools/yaml_parser.pg` (`YamlParser().parse(text)` -> table).
- Produces:
  - `rst.pg`: `heading(text, underlineChar) -> string` (title, line of the char as long as the title, blank line); `literal(text) -> string` (` ``text`` `); `listTable(headers, rows) -> string` (a `.. list-table::` with `:header-rows: 1`; `rows` a list of lists of strings); `anchor(name) -> string` (`.. _name:` and a blank line).
  - `components_page.pg`: `scriptType(schema, field) -> string`; `fieldRows(schema) -> [[name, type, access, onWrite, doc]]`; `componentSection(schema) -> string`; `componentsPage(schemas) -> string` (schemas sorted by name).
  - `test/run.pg`: `check(name, cond)`, `checkEq(name, got, want)`, `wants(group)`; prints `passed N failed M` and exits non-zero (`os.exit(1)`) when `failed > 0`. Run: `release/PgCompilerBootstrap tools/script_docs/test/run.pg [group]`.

`scriptType` by `propertyTypeOf`: Float/Double -> `float`, Int/UnsignedInt/UniqueId -> `int`, Bool -> `bool`, String -> `string` (an enum: `string`, one of its values), Vector3D -> `table {x, y, z}`, Vector4D -> `table {x, y, z, w}`, Custom -> `not read`. Access: `read / write` or `read only`. On write: `sends <Event>` or empty.

- [ ] **Step 1: Write the failing tests (group `components`)**

Fixture `.pgcomp` texts inline in `run.pg`, parsed with `YamlParser`:

```
checkEq("rows: float event", fieldRows(s1)[0], ["x", "float", "read / write", "sends PositionComponentChangedEvent", ""])
checkEq("rows: setter none", fieldRows(s2)[0][2], "read only")
checkEq("rows: serialize false hidden", len(fieldRows(s3)), 1)        // fixture: 2 fields, one serialize: false
checkEq("rows: enum", fieldRows(s4)[0][1], "string")                  // Simple2DObject-like shape: Shape2D
check("section: enum values listed", contains(componentSection(s4), "Triangle"))
checkEq("rows: vector4", fieldRows(s4)[1][1], "table {x, y, z, w}")
checkEq("rows: custom type", fieldRows(s5)[0][1], "not read")
checkEq("rows: custom_event", fieldRows(s6)[0][3], "sends SizeChanged")  // event_type: SizeChanged
check("section: attach names", contains(componentSection(s1), "attachComp(\"Position\"") and contains(componentSection(s1), "e[\"PositionComponent\"]"))
checkEq("rows: field doc", fieldRows(s7)[0][4], "Left edge, in pixels.")
check("page sorted", indexOf(componentsPage([sB, sA]), "A") < indexOf(componentsPage([sB, sA]), "B"))
```

- [ ] **Step 2: Run, expect FAIL** (`release/PgCompilerBootstrap tools/script_docs/test/run.pg components`: undefined `fieldRows`)

- [ ] **Step 3: Implement `rst.pg` and `components_page.pg` with the interfaces above**

Section layout per component: `anchor(lowerized name)`, `heading(name, "~")`, the `doc` paragraph if any, a line "From a script: `e["<Name>"]` on an entity table; attached with `attachComp("<attachName>", "field", value, ...)`" (attach line only when `serializationEnabled`), the `listTable` (Doc column only when some field has a doc), then each enum's values as "`<Enum>`: `A`, `B`, ...".

- [ ] **Step 4: Run, expect `failed 0`**

- [ ] **Step 5: Add `doc:` to the 11 `.pgcomp` files and document the key**

One plain sentence on the component, one short sentence per field a script sees. `COMPONENT_SCHEMA_REFERENCE.md` gets `doc` (string, optional) at top level and on a field: "read by `tools/gen_script_docs.pg` only; changes no generated code". Then re-run Task 1 Step 3's check: `diff -r` prints nothing.

- [ ] **Step 6: Commit**

```bash
git add tools/script_docs/rst.pg tools/script_docs/components_page.pg tools/script_docs/test/run.pg src/Engine/Components/*.pgcomp docs/COMPONENT_SCHEMA_REFERENCE.md
git commit -m "tools: script_docs, the components reference page; .pgcomp doc keys"
```

---

### Task 3: the C++ scan

**Files:**
- Create: `/tools/script_docs/cpp_scan.pg`
- Modify: `/tools/script_docs/test/run.pg` (group `scan`)

**Interfaces:**
- Produces (in `cpp_scan.pg`):
  - `stripComments(text) -> string`: `//` and `/* */` replaced by spaces of the same length (newlines kept, so offsets and line numbers hold); string and char literals left alone.
  - `docCommentBefore(text, index) -> string`: the `/** ... */` block ending right before `index` (only whitespace between), its `*` margins removed; `""` if none. Works on the original text.
  - `matching(text, openIndex) -> int`: index of the bracket that closes the one at `openIndex` (`(`, `{`, `[`), skipping string/char literals; `-1` if unbalanced.
  - `splitTopLevel(text) -> [string]`: split at commas outside any bracket and literal, each trimmed.
  - `firstString(text) -> string`: the first string literal's content, unescaped; `none` if none.
  - `lineOf(text, index) -> int`: 1-based.

- [ ] **Step 1: Write the failing tests**

```
checkEq("strip keeps length", len(stripComments(src)), len(src))
check("strip line comment", not contains(stripComments("a // b\nc"), "b"))
check("strip keeps string", contains(stripComments("x(\"//not\")"), "//not"))
checkEq("matching lambda", matching(lam, indexOf(lam, "(")), len(lam) - 2)   // lam ends ");"
checkEq("split top level", splitTopLevel("\"a\", f(x, y), {p, q}"), ["\"a\"", "f(x, y)", "{p, q}"])
checkEq("split string comma", len(splitTopLevel("\"a,b\", c")), 2)
checkEq("first string", firstString("Param(\"int|float\", Reads)"), "int|float")
checkEq("doc comment", docCommentBefore(cls, indexOf(cls, "class")), "Random Number Generation Module\nProvides random number generation functions for scripts")
checkEq("line of", lineOf("a\nb\nc", 4), 3)
```

`lam` is a lambda registration copied from `/src/Engine/ECS/ecsnativemodule.h:519` with a `"}"`, a `'{'` and a `// ,` comment added inside its body (`lambdaWithTrickyBody`).

- [ ] **Step 2: Run, expect FAIL** (group `scan`)
- [ ] **Step 3: Implement `cpp_scan.pg`**
- [ ] **Step 4: Run, expect `failed 0`**
- [ ] **Step 5: Commit** (`git add tools/script_docs/cpp_scan.pg tools/script_docs/test/run.pg`, message `tools: script_docs, a text scan of C++ sources`)

---

### Task 4: the modules page

**Files:**
- Create: `/tools/script_docs/modules_page.pg`
- Modify: `/tools/script_docs/test/run.pg` (group `modules`)

**Interfaces:**
- Consumes: Task 3's `cpp_scan.pg`, Task 2's `rst.pg`.
- Produces (in `modules_page.pg`):
  - `parseSpec(body) -> {result, params}` or `none`: `body` is the text inside a `NativeSpec{...}`; `result` its first string, `params` the `firstString` of each `Param(...)` of its second top-level element.
  - `scanSpecs(text) -> {name: spec}`: every `NativeSpec <name>{...}` (any qualifiers before, body may span lines).
  - `scanModules(text, path) -> [{className, doc, functions: [{name, specs, line}], variables: [{name, value}], problems: [string]}]`: each `class|struct <X> : public NativeModule`; an `addNativeFunction(` belongs to the module whose body (`matching` of its `{`) contains it. Its third top-level argument, if any, is `{a, b}`: each entry a spec name (resolved by `scanSpecs` of the same file) or an in-place `NativeSpec{...}`; an unresolved name is a problem, kept as a "not read" line. `addOverload` calls are skipped. `addNativeVariable("n", v)`: `v` as written.
  - `scanRegistrations(text, path) -> [{importName, className, path, line}]`: `addNativeModule("n", X{` and `registerCustomVmModule("n", X{` (receiver any: `vm.`, `vm->`, `ecs->`, `bootVm->`...).
  - `scanGlobals(text, path) -> [string]`: names of `registerNative("n"` and `defineNative("n"`.
  - `CONTEXTS`: table, repo-relative path -> sentence (below).
  - `prototype(name, spec) -> string`: `name(t1, t2) -> result`; `name(...)` when `spec` is `none`.
  - `modulesPage(modules, registrations, globals) -> string`.

`CONTEXTS` initial wording (the implementer reads each site and corrects a sentence that is wrong, saying so in the commit):

| Path | Sentence |
|---|---|
| `src/Engine/ECS/entitysystem.cpp` | every script of the engine |
| `src/Engine/ECS/entitysystem_full.cpp` | scripts of the full engine (`input`: when the app has an input handler) |
| `src/Engine/ECS/system.cpp`, `src/Engine/ECS/functionhook.cpp`, `src/Engine/ECS/scriptregistry.cpp` | system scripts |
| `src/Engine/Helpers/scripthost.cpp` | command-line tools (`PgCompilerBootstrap`) |
| `src/Engine/Init/scriptmodules.cpp` | games with a window (`window`, `theme`: only when there is one) |
| `src/Engine/Init/rendersystems.cpp` | games with a renderer |
| `src/Engine/window.cpp` | the window's boot script |
| `src/application.cpp` | the engine's application |
| `examples/Columba/application.cpp` | Columba programs, desktop only |
| `examples/Columba/programexport.cpp` | exported Columba programs |

Page layout: a short intro; "Type notation" (from `/src/Engine/Compiler/native_spec.h`: `int|float` either, `[T]` a list, `{T}` a table, `T?` may be none, `<T>` a type the call fixes, `any`, `none`); "Globals" (names, "signature not declared"); then per import name, sorted: `anchor`, `heading`, "Import: `import "<name>"`", "Available in: ..." (one sentence per registering file, deduplicated), the class doc, then each function as a `.. code-block:: text` of its prototypes, functions without spec collected under "Signature not declared"; variables; problems as "not read: ...". A module class no registration names is listed in a last section "Not registered" with its path.

- [ ] **Step 1: Write the failing tests**

```
checkEq("parse spec", parseSpec("\"float\", {Param(\"int|float\"), Param(\"int|float\")}, Outside"), {result: "float", params: ["int|float", "int|float"]})
checkEq("multiLineSpec", prototype("merge", scanSpecs(algoText)["mergeSpec"]), <the line built from algorithmmodule.h:34-37 by hand>)
checkEq("named specs", len(scanModules(stringText, "s.h")[0].functions[findIndex("substring")].specs), 2)
checkEq("no spec", prototype("writeFile", none), "writeFile(...)")
check("commentedOut", not hasFunction(scanModules(commented, "c.h")[0], "gone"))   // `// addNativeFunction("gone", f);` and a /* */ one
checkEq("lambdaWithTrickyBody", scanModules(ecsLike, "e.h")[0].functions[0].name, "removeEntity")
checkEq("spec after lambda", len(scanModules(lambdaSpec, "l.h")[0].functions[0].specs), 1)
check("unresolved spec is a problem", len(scanModules(badName, "b.h")[0].problems) == 1)
checkEq("registrations", scanRegistrations("vm.addNativeModule(\"math\", MathModule{});", "x.cpp")[0].className, "MathModule")
check("twoRegistrations", contains(page2, "system scripts") and contains(page2, "every script of the engine"))
check("unknownContextFile", contains(page3, "src/Other/place.cpp"))
check("overload skipped", not contains(pageAlgo, "sortNumbers"))
checkEq("globals", scanGlobals("vm.registerNative(\"print\", f);", "x.cpp"), ["print"])
```

`hasFunction(module, name)` and `findIndex(name)` are small helpers local to `run.pg`. `algoText`, `stringText` are read from the real headers (`readFile`) so a change there shows in the tests; the others are inline fixtures. The `multiLineSpec` expected line is written by hand from `algorithmmodule.h:34-37` when the test is written.

- [ ] **Step 2: Run, expect FAIL** (group `modules`)
- [ ] **Step 3: Implement `modules_page.pg`**
- [ ] **Step 4: Run all groups, expect `failed 0`**
- [ ] **Step 5: Commit** (`git add tools/script_docs/modules_page.pg tools/script_docs/test/run.pg`, message `tools: script_docs, the modules reference page`)

---

### Task 5: the tool, the pages, the docs index

**Files:**
- Create: `/tools/gen_script_docs.pg`, `/docs/source/script/components_reference.rst`, `/docs/source/script/modules_reference.rst` (generated)
- Modify: `/docs/source/index.rst`, `/docs/source/script/api.rst`

**Interfaces:**
- Consumes: `componentsPage`, `modulesPage`, `scanModules`, `scanRegistrations`, `scanGlobals`, `ComponentSchema`, `YamlParser`.
- Produces: the command `PgCompilerBootstrap tools/gen_script_docs.pg <repo root> <out dir>`; writes `<out dir>/components_reference.rst` and `<out dir>/modules_reference.rst`; logs each warning; exits 1 (`os.exit(1)`) only when the repo root or out dir is missing.

Walk (with `os.listDir`/`os.isDir`): `.pgcomp` files of `src/Engine/Components/`; `.h`/`.cpp` files under `src/Engine/`, plus `src/application.cpp` and `examples/Columba/*.cpp|*.h`. Skip `generated/` folders. Paths on the page are repo-relative.

- [ ] **Step 1: Write the tool**
- [ ] **Step 2: Run on the real tree**

`release/PgCompilerBootstrap tools/gen_script_docs.pg /home/corse/Documents/PgEngine docs/source/script`
Expected: both files written; the warnings printed are each a real gap (read them). Check by eye: `math`, `string`, `algorithm`, `random` fully typed; `substring` has two lines; `ecs` lists its 10 functions as "signature not declared"; `os` says "command-line tools" and "Columba programs, desktop only"; `PositionComponent` has 8 read/write float/bool rows sending `PositionComponentChangedEvent`.

- [ ] **Step 3: Run twice, expect identical output** (`md5sum` both files before and after a second run: same sums; the page must be deterministic for CI drift checks)

- [ ] **Step 4: Index and `api.rst`**

Add `script/components_reference` and `script/modules_reference` after `script/api` in the "Script Language" toctree. In `api.rst`, the "Native Modules" section (Math, File, String, Algorithm) becomes one paragraph linking `:doc:`modules_reference``; the "Built-in Functions" section stays.

- [ ] **Step 5: Sphinx check, if available** (`cd docs && make html`, a command for the user; expected: no new warning naming the two pages). If Sphinx is not installed, say so in the hand-off.

- [ ] **Step 6: Commit**

```bash
git add tools/gen_script_docs.pg docs/source/script/components_reference.rst docs/source/script/modules_reference.rst docs/source/index.rst docs/source/script/api.rst
git commit -m "docs: generated components and modules reference pages for script writers"
```

---

### Task 6: CMake target and CI

**Files:**
- Modify: `/CMakeLists.txt` (after `GenerateVmOps`, ~line 771), `/.github/workflows/regen_generated.yml`

**Interfaces:**
- Produces: target `GenerateScriptDocs`: `$<TARGET_FILE:PgCompilerBootstrap> gen_script_docs.pg ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/docs/source/script`, `WORKING_DIRECTORY tools`, `DEPENDS PgCompilerBootstrap`, in the same `if` block as `GenerateVmOps`.

- [ ] **Step 1: Add the target**
- [ ] **Step 2: Workflow**

In `regen_generated.yml`: a step "Regenerate script reference pages" running `cmake --build . --target GenerateScriptDocs` after "Regenerate VM ops"; the two `.rst` paths added to the drift check's `git add -N`/`git diff` and to the commit step's `git add`; `paths:` grows by `tools/gen_script_docs.pg`, `tools/script_docs/**`, `tools/component_lib.pg`, `src/Engine/**/*module*.h`, `src/Engine/ECS/entitysystem*.cpp`, `src/Engine/ECS/system.cpp`, `src/Engine/ECS/functionhook.cpp`, `src/Engine/ECS/scriptregistry.cpp`, `src/Engine/Helpers/scripthost.cpp`, `src/Engine/Init/*.cpp`, `src/Engine/window.cpp`, `src/application.cpp`, `examples/Columba/*.cpp`. The header comment of the workflow lists the new output.

- [ ] **Step 3: Check the target** (for the user: `cd release && make GenerateScriptDocs`; expected: runs, `git status` shows no change to the two pages)
- [ ] **Step 4: Commit**

```bash
git add CMakeLists.txt .github/workflows/regen_generated.yml
git commit -m "CI: regenerate the script reference pages with the component seeds"
```
