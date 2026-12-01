# Typed natives, phase 1 (the language): Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** add type specifiers (`name: type`) and `native fun` to PgScript's AST front-end, with the
specifiers' conversions running in the interpreter. Marked functions still run interpreted in this
phase.

**Architecture:**
- **The type itself.** A `TypeSpec` (parsed once from its canonical text) is attached to
  parameters, return types and `var`/`const` statements.
- **Conversions.** `AstCompiler` emits two new opcodes:
  - `OP_Convert <string>` converts the top of the stack in place;
  - `OP_Check_Distinct <slot> <string>` stops a script when one list or table would be two types
    at once.
  The type travels as its canonical text in the chunk's `constantStrings`, so `.pgc` files need no
  format change. The decoder resolves it to an interned `const TypeSpec*`.
- **AST passes** leave specified code alone where they could drop a conversion.

**Tech Stack:** C++17, GCC 11, gtest (`test_compiler`), CMake (`/release` build tree).

**Spec:** `/docs/superpowers/specs/2026-12-01-pgscript-typed-natives-design.md` (sections 1, 2, and
8 for what must stay identical). Later phases (inference, C++, ECS) get their own plans.

## Global Constraints

**Build and tests:**
- Build from `/release` with `make -j4 <target>`, never a bare `-j`. Check make's own exit code; a
  pipe to `tail` hides a failed build.
- `test_compiler` runs from `/release` (`cd /release && ./test_compiler --gtest_filter=...`). The
  build copies `/test/pgcompiler/scripts` there.
- New script tests go in `/test/pgcompiler/scripts/typed/`. `FrontendDifferential` and
  `AstParserParity` read only the top folder (`directory_iterator`, not recursive), and the legacy
  Pratt front-end can't parse specifiers.

**The shared tree:**
- Other sessions edit `/home/corse/Documents/PgEngine` at the same time. No `git stash`, no
  `git checkout -- <file>`, no reset, no whole-file rewrites of files you did not create. Edit with
  targeted replacements.
- Stage only the files of your task (`git add <paths>`, never `-a`).

**Language rules:**
- The Pratt front-end (`/src/Engine/Compiler/cparser.cpp`) is legacy and is not extended. Lexing
  `native` there may give a parse error; nothing else is done for it.
- Code without specifiers or `native` must compile to exactly the bytecode it compiles to today.
- Types in this phase: `int`, `float`, `bool`, `string`, `any`, `[T]`, `{T}`, `T?`. List and table
  types nest at most two levels (`[[float]]` yes, `[[[float]]]` no). `entity` and component names
  come in phase 4. Today they are the "unknown type" compile error.

**Conversions:**
- int → float is exact.
- float → int truncates like `toInt` (`std::trunc`), and fails past the int range (`doubleFitsInt`).
- Anything converts to `any` unchanged.
- `none` converts only to `T?` and `any`.
- Every other pair is an error. A string never converts to a number, and bool never converts to or
  from a number.

**Error text:** runtime messages use the VM's existing kind words, as in "Operator + between two
incompatible operand: int and string":
- `int`, `float`, `bool`, `string`, `none`, `list`;
- `table` (an instance whose class is `__Table`);
- `object` (any other instance);
- `function` (closure, function, bound method, native);
- `class`;
- `value` (anything else).

## Review Focus

1. **A typed local assigned inside a closure** (through `OP_Set_Upvalue`) must convert like a direct
   assignment: `var t: int = 0; var f = fun() { t = 2.5 }; f(); print(toString(t))` prints `2`.
   Test in Task 4.
2. **Colons that are not specifiers must parse as before:** `for (var j : list)`,
   `for (var i = 0; i < 3; i++)`, the table literal `{x: 1, y: [2]}`, and a one-line `fun f(a) { }`.
   Test in Task 2.
3. **A function with a non-`?` return type that falls off its end** returns none, which is the
   conversion error: `fun f(): int { }` then `f()` stops with `cannot convert none to int`. Test in
   Task 4.
4. **All three string representations** convert to `string` unchanged:
   - an inline string of up to 5 characters (`"ab"`);
   - a constant string (`"a longer constant"`);
   - a heap string built at runtime (`"abc" + "defgh"`).
   Test in Task 3.
5. **Compound assignment and `++` on a typed variable.** `var x: int = 1; x += 0.5` stores `1`.
   `x++` on an int stays an int with no conversion emitted (an int plus one is an int). A `float`
   variable stays a float through `x++`. Test in Task 4.

---

### Task 1: `TypeSpec`, parsed from and printed to its canonical text

**Files:**
- Create: `/src/Engine/Interpreter/typespec.h`, `/src/Engine/Interpreter/typespec.cpp`
- Modify: `/CMakeLists.txt`:
  - add `src/Engine/Interpreter/typespec.cpp` beside every `src/Engine/Interpreter/parser.cpp` entry
    (three source lists, around lines 292, 427 and the third);
  - add `test/pgcompiler/unit/test_typespec.cc` to `test_compiler`'s `target_sources` (around
    line 2064).
- Test: `/test/pgcompiler/unit/test_typespec.cc`

**Interfaces:**
- Produces (namespace `pg`):

```cpp
struct TypeSpec
{
    enum class Kind : uint8_t { Int, Float, Bool, String, Any, List, Table };

    Kind kind = Kind::Any;
    bool optional = false;                   // T?
    std::shared_ptr<const TypeSpec> element; // List and Table only

    std::string text() const;                // canonical: "int", "[float]", "{int}?", "[[float]]"
    int depth() const;                       // 0 for a scalar, 1 for [T], 2 for [[T]]
};

using TypeSpecPtr = std::shared_ptr<const TypeSpec>;

// The type a canonical or written text names (spaces ignored), nullptr and `error` set when it names
// none: "unknown type 'flaot'", "types nest at most two levels: [[[int]]]", "a type is expected"
TypeSpecPtr parseTypeText(const std::string& text, std::string* error = nullptr);

// One shared TypeSpec per canonical text for the whole process (a mutex guards it: VMs on ECS
// threads decode at once). Never freed
const TypeSpec* internType(const std::string& canonicalText);
```

Grammar: `type := base '?'?`, `base := '[' type ']' | '{' type '}' | name`, `name ∈ {int, float,
bool, string, any}`. `any?` is just `any` (`text()` prints `any`).

- [ ] **Step 1: Write the failing tests** in `test_typespec.cc` (`TEST(TypeSpec, ...)`):
  - `ParsesScalars`: each of `int float bool string any` parses, and `text()` gives it back.
  - `ParsesNested`: `parseTypeText("[ float ]")->text() == "[float]"`, `"{int}?"` round-trips,
    `"[[float]]"` has `depth() == 2`, `"[float?]"`'s element is optional.
  - `RefusesUnknownAndDeep`: `parseTypeText("flaot", &e) == nullptr` with
    `e == "unknown type 'flaot'"`. `"[[[int]]]"` gives `e == "types nest at most two levels:
    [[[int]]]"`. `""` and `"["` give `e == "a type is expected"`.
  - `AnyOptionalIsAny`: `parseTypeText("any?")->text() == "any"`.
  - `InternSharesOneSpec`: `internType("[float]") == internType("[float]")`, and
    `internType("int") != internType("float")`.

- [ ] **Step 2: Run to see them fail** — `cd /release && make -j4 test_compiler` fails to compile
  (`typespec.h` is missing).

- [ ] **Step 3: Implement** `typespec.h`/`.cpp` as above: a small recursive-descent parse over the
  characters, and the intern map `std::unordered_map<std::string, TypeSpecPtr>` behind a
  `std::mutex`.

- [ ] **Step 4: Run** `cd /release && make -j4 test_compiler && ./test_compiler --gtest_filter='TypeSpec.*'`
  — expect 5 passing.

- [ ] **Step 5: Commit** `git add src/Engine/Interpreter/typespec.h src/Engine/Interpreter/typespec.cpp test/pgcompiler/unit/test_typespec.cc CMakeLists.txt` with message `PgScript: TypeSpec, a type specifier's text and its parse`.

---

### Task 2: The syntax: `native`, specifiers on parameters, return types and `var`

**Files:**
- Modify:
  - `/src/Engine/Interpreter/token.h` (add `TOK_NATIVE` after `TOK_CONTINUE`);
  - `/src/Engine/Interpreter/lexer.cpp:29` (keyword `{"native", TokenType::TOK_NATIVE}`);
  - `/src/Engine/Interpreter/statement.h` (`FunctionStatement` at line 74, `VariableStatement` at
    line 41);
  - `/src/Engine/Interpreter/parser.h`/`parser.cpp`: `declaration()` at line 626, `makeFun` at
    line 675, `varDeclaration` at line 728.
- Modify: `/CMakeLists.txt` (add `test/pgcompiler/unit/test_typed_syntax.cc` to `test_compiler`)
- Test: `/test/pgcompiler/unit/test_typed_syntax.cc`

**Interfaces:**
- Consumes: `parseTypeText`, `TypeSpecPtr` (Task 1).
- Produces:
  - **AST fields.** `FunctionStatement::isNative` (`bool`, false);
    `FunctionStatement::parameterTypes` (`std::vector<TypeSpecPtr>`, one per parameter, nullptr for
    none, always the parameters' size); `FunctionStatement::returnType` (`TypeSpecPtr`);
    `VariableStatement::type` (`TypeSpecPtr`).
  - **`TypeSpecPtr Parser::typeSpec()`.** It reads the type's tokens up to the first token that
    can't continue a type (a matched `]`/`}`, then an optional `?`), joins their texts, and calls
    `parseTypeText`. A refusal is a parse error with that message.
  - **`native`** is accepted only as `native fun` in `declaration()`. Anything else after `native`
    is the parse error `Expected fun after native`.
- Where a specifier goes:
  - after a parameter's name, `( name ':' type )`;
  - after `)` of a `fun` declaration, `')' ':' type`;
  - after a `var` or `const` name, before `=`.

  A `for` header takes no specifier: `for (var j : xs)` stays the for-in. An anonymous `fun` takes
  none in this phase (a `:` there is a parse error).

- [ ] **Step 1: Write the failing tests** (`TEST(TypedSyntax, ...)`). Lex with
  `Lexer::readFromText`, parse with `Parser(lexer.getTokens()).parse()`, and inspect the first
  statement.
  - `ParameterAndReturnTypes`: `"fun f(a: int, b, c: [float]): float { return a }"`.
    - `parameterTypes.size() == 3`;
    - `parameterTypes[0]->text() == "int"`, `parameterTypes[1] == nullptr`,
      `parameterTypes[2]->text() == "[float]"`;
    - `returnType->text() == "float"`;
    - `isNative == false`.
  - `NativeFun`: `"native fun step(dt: float) { }"` has `isNative == true`.
  - `VarAndConstTypes`: `"var pi: float = 0"` gives `type->text() == "float"`. `"const xs: [int] = []"`
    gives `"[int]"`. `"var x = 1"` gives `type == nullptr`.
  - `BadTypeIsAParseError`: `"var x: flaot = 1"` gives `parser.hasError() == true`.
  - `NativeNeedsFun`: `"native var x = 1"` gives `hasError() == true`.
  - `ColonsThatAreNotTypes` (Review Focus 2): each of the following parses with no error, and each
    gives the same statement kinds as before:
    - `for (var j : xs) { }` is a `ForInStatement`;
    - `for (var i = 0; i < 3; i++) { }` is a `ForStatement`;
    - `var t = {x: 1, y: [2]}`;
    - `fun f(a) { return a }`.

- [ ] **Step 2: Run to see them fail** — `cd /release && make -j4 test_compiler` fails (the fields don't exist).

- [ ] **Step 3: Implement** the token, keyword, fields and parse steps above. `makeFun` pushes into
  `parameterTypes` beside each `parameters.push(expression())`, so the two stay the same length.

- [ ] **Step 4: Run** `./test_compiler --gtest_filter='TypedSyntax.*:AstParserParity.*'`. Expect all
  to pass. Parity proves no existing script stopped parsing.

- [ ] **Step 5: Commit** the task's files, message `PgScript: native fun and type specifiers in the AST parser`.

---

### Task 3: `VM::convertValue` and the two opcodes

**Files:**
- Create: `/src/Engine/Compiler/vm_convert.cpp` (add it beside every `src/Engine/Compiler/vm_struct_op.cpp` entry in `/CMakeLists.txt`)
- Modify:
  - `/src/Engine/Compiler/chunk.h`: the enum after `OP_Drop_Under` (line 145), and the instruction
    size switch at line 400;
  - `/src/Engine/Compiler/vm.h`: the handler declarations beside `op_drop_under_decoded` (line 215),
    and the declaration of `convertValue`;
  - `/src/Engine/Compiler/vm_helpers.cpp:468` (`register_operation`, flags `0`);
  - `/src/Engine/Compiler/compiler_debug.cpp`: the disassembly at line 474 and the name at line 696;
  - `/src/Engine/Compiler/decoded_chunk.h`: the union at line 93 gets `const TypeSpec* convertType;`;
  - `/src/Engine/Compiler/decoded_chunk.cpp`: resolve it where `propertyNamePtr` is resolved,
    around line 325.
- Test: `/test/pgcompiler/unit/test_typed_conversions.cc` (add to `test_compiler`)

**Interfaces:**
- Consumes: `TypeSpec`, `internType` (Task 1).
- Produces:

```cpp
// In VM. Converts `v` in place to `type` (a list or table's elements where they stand), true when it
// could; false and `error` set ("cannot convert string to float", "element 2: cannot convert string
// to float", "key \"x\": ...", "key 3: ...", "cannot convert float to int: past the int range")
bool convertValue(Value& v, const TypeSpec& type, std::string& error);

// The kind word of a value for messages: int, float, bool, string, none, list, table, object,
// function, class, value
const char* kindName(Value v);
```

The opcodes:
- **`OP_Convert`** (size 2): the operand is a `constantStrings` index holding the canonical type
  text. It converts the stack top in place. On failure it calls `runtimeError(error)` and stops,
  like `op_get_index_decoded`'s errors.
- **`OP_Check_Distinct`** (size 3): byte 1 is a local slot, byte 2 a `constantStrings` index holding
  the whole message. When the stack top and the slot hold the same list or table (the same `Value`,
  `IS_VECTOR` or `IS_INSTANCE`), it calls `runtimeError(message)`. The stack is unchanged.

Rules for converting each element of a list or table where it stands:
- **Lists:** each element is converted and written back. An old value's reference is released only
  if the converted value replaces a refcounted one, which never happens for numbers.
- **Tables:** a table (an instance of `__Table`) converts each integer key's value (`forEachInt`)
  and each field value (`allFieldValues`) the same way. Any other instance given to `{T}` is
  `cannot convert object to {T}`.
- **Order:** elements in order, stopping at the first failure. The ones before it stay converted.
- **Nesting:** `[[T]]` converts each inner list one level down.

- [ ] **Step 1: Write the failing tests** (`TEST(TypedConversions, ...)`). Each builds values on a
  fresh `VM` (`makeIntValue`, `makeDoubleValue`, `vm.createString`, `vm.createVector` with elements
  pushed into `vm.asVector(v)->fields`) and calls `vm.convertValue(v, *internType("..."), error)`.
  - `IntToFloat`: 3 → `float` gives `true`, `AS_DOUBLE == 3.0`.
  - `FloatToIntTruncates`: -2.7 → `int` gives -2. `1e20` → `int` gives `false`, with error
    `cannot convert float to int: past the int range`.
  - `StringStaysString` (Review Focus 4): `"ab"`, a 17-character string from `vm.createString`, and
    a heap string all convert to `string` with bits unchanged.
  - `Refusals`: `"5"` → `int` gives `cannot convert string to int`. `true` → `int` gives
    `cannot convert bool to int`. none → `float` gives `cannot convert none to float`.
  - `OptionalAndAny`: none → `float?` is unchanged; any value → `any` is unchanged.
  - `ListInPlace`: the vector `[1, 2.5]` → `[float]` gives `true`, with the same vector `Value` and
    `fields[0] == makeDoubleValue(1.0)`.
  - `ListElementError`: `[1.0, "x"]` → `[float]` gives `false`, with error
    `element 1: cannot convert string to float`.
  - `NestedList`: `[[1], [2.5]]` → `[[float]]` makes every element a float.
- Script-level tests of the opcodes come in Task 5, once the compiler emits them.

- [ ] **Step 2: Run to see them fail** (compile error: `convertValue` doesn't exist).

- [ ] **Step 3: Implement** `convertValue` and `kindName` in `vm_convert.cpp`, the two handlers
  `op_convert_decoded` and `op_check_distinct_decoded`, their registration, sizes and disassembly,
  and the decode-time resolution of `convertType` through `internType(chunk.constantStrings[...])`.

- [ ] **Step 4: Run** `./test_compiler --gtest_filter='TypedConversions.*'` — expect all to pass.

- [ ] **Step 5: Commit**, message `PgScript: OP_Convert and OP_Check_Distinct, a value converted to a type in place`.

---

### Task 4: `AstCompiler` emits the conversions

**Files:**
- Modify:
  - `/src/Engine/Compiler/compiler.h:17`: `Local` and `Upvalue` get `TypeSpecPtr type`;
    `addUpvalue` copies the captured local's type.
  - `/src/Engine/Compiler/ast/ast_compiler.h`/`.cpp`:
    - `compileFunction` at line 191 takes
      `const std::vector<TypeSpecPtr>& parameterTypes = {}, TypeSpecPtr returnType = nullptr`;
    - `visit(Assign*)` at line 600;
    - `visitStatement(VariableStatement*)` at line 968;
    - `visitStatement(FunctionStatement*)` at line 1033;
    - `visitStatement(ReturnStatement*)` at line 1260.
- Test: `/test/pgcompiler/scripts/typed/*.pg` and `.expected`, registered in
  `/test/pgcompiler/script_testbench.cc` as `testScript("typed/<name>")`; error cases in
  `test_typed_conversions.cc`.

**Interfaces:**
- Consumes: the AST fields (Task 2); `OP_Convert`, `OP_Check_Distinct` (Task 3);
  `internString(text, token)` (`ast_compiler.cpp:150`) for the operands.
- Produces: the bytecode shapes below. Phases 2 and 3 rely on them being the only places a value
  is converted.

What is emitted, `<t>` being `internString(type->text())`:
1. **Function entry.** After the parameters become locals, for each parameter `i` with a type, in
   order:
   1. `OP_Get_Local i`;
   2. for each earlier parameter `j` whose type is a list or table type and whose `text()` differs
      from `i`'s (and `i`'s is one too): `OP_Check_Distinct j <msg>`, with
      `msg = "the same list is '" + name_j + ": " + text_j + "' and '" + name_i + ": " + text_i + "'"`
      (`table` instead of `list` when both are `{}` types);
   3. `OP_Convert <t>`;
   4. `OP_Set_Local i`;
   5. `OP_Pop`.
2. **`var name: T = expr`**, and an assignment `name = expr` to a local, upvalue or global with a
   type:
   1. `expr`;
   2. the same `OP_Check_Distinct` against every other list/table-typed local of the current
      function in scope with a different `text()`;
   3. `OP_Convert <t>`;
   4. the store as today.

   `+=` and the other compound forms are already `Assign`s (`parser.cpp:208`), so they convert too.
   `++`/`--` emit no conversion.
3. **Globals.** Before compiling a file's top level, the compiler collects the types of its
   top-level `var`/`const` statements. An `Assign` to a global name in that map converts, even
   inside a function defined above the declaration. Assignments in other files do not.
4. **Return.** `return expr` in a function with a return type: `expr`, `OP_Convert <t>`, `OP_Return`.
   A bare `return`, and the end of the body, emit `OP_None`, `OP_Convert <t>`, `OP_Return` in such
   a function.
5. **Compile errors** (via `error(token, msg)`):
   - `native is for a top-level fun: <name>` (scope depth > 0);
   - `parameter '<p>' of native fun '<f>' needs a type`;
   - `a specified var needs a value: <name>` (a typed `var` with no initializer, unless its type is
     `T?` or `any`);
   - `a constexpr takes no type: <name>`.
6. **No specifiers, no new ops.** A function or statement without specifiers emits exactly what it
   does today.

- [ ] **Step 1: Write the failing script tests** in `/test/pgcompiler/scripts/typed/`, each a `.pg`
  and its `.expected`, run with `testScript("typed/<name>")`. That runs O0 and O3 and the compiled
  `.pgc`.

  `print` writes a whole float as an int (`print(2.0)` shows `2`), so it can't show a conversion.
  Every script therefore starts with `import "string"` and prints `toString(value)`, which gives
  `2.000000` for a float and `2` for an int (checked 2026-12-01). In the cases below, "prints"
  means through `toString`.

  - `param_converts`: `fun half(x: float) { return x / 2 }` and `print(half(3))` print `1.500000`.
  - `float_to_int_param`: `fun f(n: int) { return n }` and `print(f(2.9))` print `2`.
  - `return_converts`: `fun f(): int { return 2.5 }` and `print(f())` print `2`.
  - `var_converts`: `var pi: float = 0` then `pi = pi + 1` and `print(pi)` print `1.000000`.
  - `compound_and_increment` (Review Focus 5):
    - `var x: int = 1` then `x += 0.5` then `print(x)` prints `1`;
    - `x++` then `print(x)` prints `2`;
    - `var y: float = 1` then `y++` then `print(y)` prints `2.000000`.
  - `list_param_in_place`: `var xs = [1, 2]`, `fun f(a: [float]) { }`, `f(xs)`, then `print(xs[0])`
    prints `1.000000`.
  - `upvalue_converts` (Review Focus 1): `fun g() { var t: int = 0; var h = fun() { t = 2.5 }; h(); return t }`
    then `print(g())` prints `2`.
  - `global_in_function_above`: `fun set() { total = 2.5 }`, `var total: int = 0`, `set()`,
    `print(total)` prints `2`.

- [ ] **Step 2: Write the failing error tests** in `test_typed_conversions.cc`. Use an `errorOf`
  helper copied from `/test/pgcompiler/unit/test_loop_shapes.cc:73-89`, run at O0 and O3. Each
  asserts `message.find(...) != npos`:
  - `fun f(x: float) { }` and `f("a")` give `cannot convert string to float`.
  - `fun f(): int { }` and `f()` give `cannot convert none to int` (Review Focus 3).
  - `fun f(xs: [float], ys: [int]) { }`, `var l = [1]`, `f(l, l)` give
    `the same list is 'xs: [float]' and 'ys: [int]'`.
  - `fun f(xs: [float]) { }` and `f([1.0, "x"])` give `element 1: cannot convert string to float`.
  - **Compile errors.** Assert `interpretFromText` returns `COMPILE_ERROR`, and that the logged
    message contains the text:
    - `fun g() { native fun f(a: int) { } }` gives `native is for a top-level fun: f`;
    - `native fun f(a) { }` gives `parameter 'a' of native fun 'f' needs a type`;
    - `fun g() { var x: float }` gives `a specified var needs a value: x`;
    - `constexpr t: [int] = []` gives `a constexpr takes no type: t`.
  - `NoSpecifiersNoNewOps`: compile `fun f(a) { var b = a + 1; return b }` and disassemble it
    (`compiler_debug.cpp`'s chunk printer). Neither `OP_Convert` nor `OP_Check_Distinct` appears.

- [ ] **Step 3: Run to see them fail.**

- [ ] **Step 4: Implement** the emission rules 1–6 above.

- [ ] **Step 5: Run** `./test_compiler --gtest_filter='ScriptTestBench.*:TypedConversions.*:FrontendDifferential.*'`.
  Expect all to pass. If an O3 run differs from O0 on a `typed/` script, that is Task 5's work:
  note it and go on.

- [ ] **Step 6: Commit**, message `PgScript: specifiers convert at entry, assignment and return`.

---

### Task 5: The AST passes keep the conversions

**Files:**
- Modify:
  - `/src/Engine/Compiler/ast/pass/function_inlining.cpp`;
  - `/src/Engine/Compiler/ast/pass/static_loop_evaluation.cpp` (the replacement at line 541);
  - `/src/Engine/Compiler/ast/pass/program_consts.cpp` and `settled_conditions.cpp`, wherever a
    `const`'s value is taken from its initializer;
  - `/src/Engine/Compiler/ast/analysis/ssa.cpp`: `buildFunction`/`buildTopLevel`, where parameters
    and `VariableStatement`s become nodes.
- Test: more `typed/` scripts; `/test/pgcompiler/unit/test_effects.cc`

**Interfaces:**
- Consumes: the AST fields (Task 2).
- Produces: `bool ast::hasSpecifier(const FunctionStatement&)` (any parameter or return type), in
  `/src/Engine/Compiler/ast/pass/ast_analysis.h`.

Rules:
- **FunctionInlining** never inlines a function for which `hasSpecifier` is true. A call inside a
  typed function may still be inlined.
- **StaticLoopEvaluation** never evaluates a loop that assigns a variable declared with a
  specifier, whether a local, a parameter or a global of the file.
- **ProgramConstsPass, SettledConditions** and any other pass that reads a `const`'s value from its
  initializer treat a `const` with a specifier as having no known value.
- **The effects analysis.** A `[T]`/`{T}` specifier on a parameter or a `var` records, at the point
  of its conversion, a `Store{base = that value, key = Locations::AnyKey, value = <a Pure node of
  the base>}`. A list converted in place then counts as written, and no `const` is inferred
  unchanged across such a call.

- [ ] **Step 1: Write the failing script tests** (`typed/`, O0 and O3 must print the same, through
  `toString` as in Task 4):
  - `inlined_typed_function`: `fun f(x: int) { return x }` then
    `var s = 0; for (var i = 0; i < 3; i++) { s = s + f(1.5) }` then `print(s)` prints `3`.
  - `static_loop_typed`: `var total: int = 0` then
    `for (var i = 0; i < 3; i++) { total = total + 0.5 }` then `print(total)` prints `0`.
  - `const_typed`: `const k: int = 2.9` and `if (k == 2) { print("two") } else { print("not two") }`
    print `two`.
  - `const_list_converted`: `const xs = [1, 2]`, `fun f(a: [float]) { }`, `f(xs)`, then
    `print(xs[1])` prints `2.000000`.

- [ ] **Step 2: Write the failing effects test** in `test_effects.cc`, following the file's existing
  pattern of building `ProgramEffects` for a source: for `fun f(a: [float]) { }`, `f`'s summary
  writes its parameter 0. That's the same assertion the file makes for `fun f(a) { a.push(1) }`.

- [ ] **Step 3: Run to see them fail**, at least one of them at O3.

- [ ] **Step 4: Implement** the four rules.

- [ ] **Step 5: Run** `./test_compiler` (the whole suite) — expect every test that passed before to pass, plus the new ones.

- [ ] **Step 6: Commit**, message `PgScript: the AST passes keep what specifiers convert`.

---

### Task 6: Whole-suite check

**Files:** none new.

- [ ] **Step 1:** `cd /release && make -j4 test_compiler test_chronicle PgCompilerBootstrap` — exit code 0.
- [ ] **Step 2:** `./test_compiler` — record the pass count. The only failures allowed are ones that
  also fail on the commit before Task 1. Check those by building that commit from `git archive`
  into the scratchpad, never by checking it out here.
- [ ] **Step 3:** `./test_chronicle` from `/release` — all pass (Chronicle has no specifiers, so this
  proves nothing it uses changed).
- [ ] **Step 4:** `/benchmark/comparisons/script/check_semantics.sh` — passes.
- [ ] **Step 5:** Write the phase's results into the design doc's sections 1–2 only where the code
  had to differ from them. Commit that with message
  `Design: typed natives, phase 1 as built`.
