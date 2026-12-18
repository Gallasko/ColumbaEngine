# PgScript Long Operands Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A PgScript file can hold any number of functions, classes, field names and literal entries (up to 2^24 per chunk), and a function with too many locals is refused instead of miscompiled.

**Architecture:** Ten new opcodes with 3-byte operands are appended to `OpCode`. The compiler writes the short form while an index fits in one byte and the long form after it. The decoder records a long form under its short opcode with the full index, so handlers, inline caches and decode-time fusion see one instruction either way.

**Tech Stack:** C++17, the PgScript compiler and VM in /src/Engine/Compiler, GoogleTest (`test_compiler`).

**Spec:** /docs/superpowers/specs/2026-12-18-pgscript-long-operands-design.md

## Global Constraints

- New opcodes go after `OP_List_Push` and before `OP_Custom = 255`, in this order: `OP_Long_Closure`, `OP_Long_Class`, `OP_Long_Method`, `OP_Long_Get_Property`, `OP_Long_Set_Property`, `OP_Long_Invoke`, `OP_Long_Convert`, `OP_Long_Check_Distinct`, `OP_Long_Build_Vector`, `OP_Long_Build_Table`. No existing opcode number changes.
- Every long index or count is 3 bytes, high byte first, like `OP_LongConstant`. The upper bound is `kMaxLongOperand = 0xFFFFFF`.
- The short form is written whenever the index is 255 or less, so code under today's limits compiles to the same bytes.
- Both front-ends (AST and Pratt) get every change; the front-end differential test must keep passing.
- Each new enum entry has a one-line comment in the style of its neighbours (the opcode documentation page is generated from them).
- Code comments are ASCII only and written as full sentences in standard technical English.
- The user runs builds: hand over `!` commands, plain `make test_compiler` in /release, never `-j`.
- Commit messages carry no `Co-Authored-By` line.

## Review Focus

- A long `OP_Closure` with upvalues: the upvalue bytes start 3 bytes later. Pinned in Task 1 (`ClosureWithUpvaluesPastTheLimit`).
- A long-form instruction inside a loop at O3: the jump passes must size it right or the jumps land mid-instruction. Pinned in Task 2 (`LongPropertyInsideALoop`).
- A script with long forms saved as `.pgc` and run from the file. Pinned in Task 1 (`PgcRoundTrip`).
- An `import` after the importer's 255th constant: the module's closure is emitted in the importer's chunk. Pinned in Task 1 (`ImportAfterTheConstantLimit`).
- A method call through `OP_Long_Invoke` keeps its argument count. Pinned in Task 2 (`LongInvokeKeepsItsArguments`).

## Worked example

This script is carried through Task 1 and its test. With 120 `var` lines it compiles today, and the disassembler (`release/PgCompilerBootstrap ex.pg --dump-bytecode`) prints:

```
1086    | OP_Closure       241 '<late> #1'
1091 122  OP_Class         242 '<string Box>'
1096 123  OP_Closure       243 '<init> #2'
1098    | OP_Method        244 '<string init>'
1100 124  OP_Closure       245 '<get> #3'
1102    | OP_Method        246 '<string get>'
```

With 126 `var` lines (each adds two constants: its name and its text), the same script fails today with `Exception during bytecode emission: Too many constants for single-byte index`. After Task 1 it prints `8`, and its bytecode mixes both forms:

```
OP_Closure       253 '<late> #1'
OP_Class         254 '<string Box>'
OP_Closure       255 '<init> #2'
OP_Long_Method   256 '<string init>'
OP_Long_Closure  257 '<get> #3'
OP_Long_Method   258 '<string get>'
```

```
var s1 = "text1"
...
var s126 = "text126"
fun late() { return 7 }
class Box {
  init() { this.n = 1 }
  get() { return this.n }
}
__dprint(late() + Box().get())
```

## The test file

All tasks add tests to a new /test/pgcompiler/unit/test_long_operands.cc, registered in /CMakeLists.txt in the `test_compiler` source list beside `test/pgcompiler/unit/test_closure.cc`. Its helpers, written in Task 1:

```cpp
// `pattern` once per i in [from, to], with every '#' replaced by i
std::string numbered(const std::string& pattern, int from, int to);

// What the script printed through __dprint at one level and front-end (EntitySystem::setupVm,
// as errorAt in test_typed_conversions.cc does)
std::string runAt(const std::string& source, ScriptFrontEnd frontEnd, VmOptimizationLevel level, InterpretResult& result);

// OK and `expected` printed, at O0 and O3, through each front-end given
void expectPrints(const std::string& source, const std::string& expected,
                  std::initializer_list<ScriptFrontEnd> frontEnds = {ScriptFrontEnd::Ast, ScriptFrontEnd::Pratt});

// COMPILE_ERROR with `message` logged, at O0 and O3, through each front-end given
void expectCompileError(const std::string& source, const std::string& message,
                        std::initializer_list<ScriptFrontEnd> frontEnds = {ScriptFrontEnd::Ast, ScriptFrontEnd::Pratt});

// The disassembly of every function (vm.printFinalBytecode, as bytecodeOf in test_typed_conversions.cc)
std::string bytecodeOf(const std::string& source);
```

Build and run for every task:

```
! cd /home/corse/Documents/PgEngine/release && make test_compiler && ./test_compiler --gtest_filter='LongOperands*'
```

---

### Task 1: Functions, classes and methods past 255 constants

![One function, two encodings, one decoded instruction](figures/long-operands/closure-forms.svg)

**How it's built**

| Piece | Where | What changes |
|---|---|---|
| Opcodes | /src/Engine/Compiler/chunk.h (enum, after `OP_List_Push`) | All ten long forms added now, so the numbering is fixed once |
| Sizes | `getInstructionSize` in chunk.h | 4 for every long form, 5 for `OP_Long_Invoke` and `OP_Long_Check_Distinct` (the closure payload stays handled apart) |
| Short form lookup | chunk.h | `shortFormOf` |
| Constant index | `Chunk::addConstantIndex` | Returns `size_t`; throws only past `kMaxLongOperand` |
| Emit helper | /src/Engine/Compiler/cparser.h / cparser.cpp | `CParser::writeIndexed` |
| AST emitters | /src/Engine/Compiler/ast/ast_compiler.cpp: closure (~331), class (~1363), method (~1398) | Through `writeIndexed` |
| Pratt emitters | /src/Engine/Compiler/cparser.cpp: class (~1007), method (~1497), closures (~1612, ~1729, ~1780, ~1848) | Through `writeIndexed` |
| Pratt for-in | cparser.cpp `pushInt` (~1980) | `addConstant` (it emits `OP_Constant` or `OP_LongConstant`), no longer `addConstantIndex` |
| Decoder | /src/Engine/Compiler/decoded_chunk.cpp (operand read ~303, closure payload skip ~344) | A long form is recorded under `shortFormOf(op)`; `operands.dword` = full index for both forms of `OP_Closure`, `OP_Class`, `OP_Method`; `meta.operandBytes` stays the real 1 or 3 |
| Handlers | /src/Engine/Compiler/vm_struct_op.cpp: `op_closure_decoded`, `op_class_decoded`, `op_method_decoded` | Read `instr.operands.dword`; the closure handler sets `ip` to `bytecodeOffset + 1 + meta.operandBytes` (today `+ 2`) |
| Bytecode walkers | /src/Engine/Compiler/bytecode_rewriter.cpp (`getActualInstructionSize`, ~148), /src/Engine/Compiler/pass/popping_jump_pass.cpp (~123), /src/Engine/Compiler/pass/long_jump_optimization_pass.cpp (~139) | `OP_Long_Closure` skips 3 index bytes, then its upvalue payload |
| Disassembler | /src/Engine/Compiler/compiler_debug.cpp | Prints and names all ten long forms, as in the worked example |
| Constant folding | /src/Engine/Compiler/pass/constant_folding.cpp | Unchanged: its `constants.size() < 254` guard keeps the folded index in one byte; cast the `size_t` back explicitly |
| Old test | /test/pgcompiler/unit/test_chunk_constants.cc | `addChecked` returns `size_t` |

**Interfaces**

- Consumes: nothing new.
- Produces (Tasks 2 and 3 rely on these):

```cpp
// chunk.h
// The largest index or count a long operand holds: three bytes
constexpr size_t kMaxLongOperand = 0xFFFFFF;

// The opcode a long form stands for (OP_Long_Get_Property -> OP_Get_Property); any other opcode is returned as is
OpCode shortFormOf(OpCode op);

// Chunk: the index of `value` among the constants, added when missing.
// Throws "Too many constants in one chunk (> 16 millions)" past kMaxLongOperand
size_t addConstantIndex(const Value& value);

// cparser.h, CParser
// Writes `shortOp` and the index in one byte when it is 255 or less, else `longOp` and the index in three bytes,
// high byte first. Operands that follow (an upvalue payload, an argument count) are written by the caller
void writeIndexed(OpCode shortOp, OpCode longOp, size_t index);
```

**Tests** (in `LongOperands`)

| Test | Source | Expect |
|---|---|---|
| `FunctionsPastTheConstantLimit` | `numbered("fun f#() { return # }\n", 1, 300) + "__dprint(f1() + f300())\n"` | prints `301\n` |
| `ClassAndMethodsPastTheConstantLimit` | the worked example (126 `var` lines) | prints `8\n`; `bytecodeOf` contains `OP_Long_Closure` and `OP_Long_Method` |
| `ClosureWithUpvaluesPastTheLimit` | `fun outer() { var a = 5` / `var t = {}` / `numbered("  t.k = \"t#\"\n", 1, 260)` / `fun inner() { return a + 1 }` / `return inner }` / `__dprint(outer()())` | prints `6\n` |
| `ShortFormsUnchanged` | the worked example with 120 `var` lines | `bytecodeOf` contains no `OP_Long_` |
| `PgcRoundTrip` | the worked example, compiled with `interpretFromText(source, true, path)` into a temp folder, then run by a fresh VM with `interpretFromBytecodeFile(path)` (pattern: script_testbench.cc ~1070) | `OK`, prints `8` |
| `ImportAfterTheConstantLimit` | a temp folder with `mod.pg` = `fun modValue() { return 42 }` and `main.pg` = `numbered("var s# = \"t#\"\n", 1, 130) + "import \"mod\"\n__dprint(modValue())\n"`, run with `interpretFromFile(main)`, both front-ends | `OK`, prints `42\n` |

- [ ] Red: write the helpers and the six tests; build. Expect the first, second, third, fifth and sixth to fail with "Too many constants for single-byte index", and `ShortFormsUnchanged` to fail to compile (no `OP_Long_` names yet) or pass trivially.
- [ ] Green: build the pieces above; run `LongOperands*`, then the whole `./test_compiler` (the front-end differential and the bytecode rewriter tests must still pass).
- [ ] Commit: `compiler: long forms of OP_Closure, OP_Class and OP_Method (a function after the 256th constant compiles)`

---

### Task 2: Field and method names past 255 in one function

![A field name past 255 reaches the same cache](figures/long-operands/name-forms.svg)

**How it's built**

| Piece | Where | What changes |
|---|---|---|
| Name cap | `AstCompiler::internString` (ast_compiler.cpp ~183); Pratt property path (cparser.cpp ~572) and `internName` (~1958) | Cap at `kMaxLongOperand + 1` names, same message `Too many constant strings in chunk.`; Pratt indices become `size_t` |
| Field read and write | AST and Pratt emitters of `OP_Get_Property` / `OP_Set_Property` | `writeIndexed(OP_Get_Property, OP_Long_Get_Property, index)` and the same for set |
| Method call | AST ~762, Pratt ~592, ~1994, ~2040 | `writeIndexed(OP_Invoke, OP_Long_Invoke, name)`, then the argument count byte |
| Typed conversion | AST ~1595 | `writeIndexed(OP_Convert, OP_Long_Convert, text)` |
| Distinct check | AST ~1624 | Short: `OP_Check_Distinct <slot> <text>`. Long: `OP_Long_Check_Distinct <slot> <3-byte text>` |
| Decoder | decoded_chunk.cpp (pointer resolution ~316) | Long forms resolve `propertyNamePtr` / `convertType` from the full index and are recorded under the short opcode; for `OP_Long_Invoke` the argument count is moved to `operands.indexed.byte2`, where `op_invoke_decoded` and the stack-effect table read it; for `OP_Long_Check_Distinct` the slot stays in `byte1` |

Handlers do not change: they read the pointers the decoder resolved, and `attachInlineCaches` and decode-time fusion match on the short opcode.

**Interfaces**

- Consumes: `kMaxLongOperand`, `shortFormOf`, `CParser::writeIndexed` (Task 1).
- Produces: nothing new.

**Tests** (in `LongOperands`)

| Test | Source | Expect |
|---|---|---|
| `FieldNamesPastTheLimit` | `fun g() { var t = {}` / `numbered("  t.k# = #\n", 1, 300)` / `return t.k1 + t.k300 }` / `__dprint(g())` | prints `301\n` |
| `LongInvokeKeepsItsArguments` | a class `Calc` with `numbered("  m#() { return # }\n", 1, 260)` and `add(a, b) { return a + b }`; a function `numbered("  t.f# = #\n", 1, 260)` on a table `t`, then `var c = Calc()` and `__dprint(c.add(2, 3) + c.m260())` | prints `265\n` |
| `LongPropertyInsideALoop` | in a function: 260 field writes as above, then `var s = 0` / `var i = 0` / `while (i < 10) { s = s + t.k260` / `i = i + 1 }` / `return s` | prints `2600\n` |
| `TypedConversionPastTheNameLimit` (AST only) | a function with 300 field writes, then `var x: float = 3` and `__dprint(x)` | prints the same text as `__dprint(3.0)` does today; `bytecodeOf` contains `OP_Long_Convert` |
| `DistinctCheckPastTheNameLimit` (AST only) | `fun h(a: [int], ys) {` 300 field writes `var b: [float] = ys` `return 1 }` / `var v = [1]` / `__dprint(h(v, v))` | `RUNTIME_ERROR`, and the logged message contains `the same list is 'a: [int]' and 'b: [float]'` |

The typed syntax of the last two follows /test/pgcompiler/unit/test_typed_syntax.cc; adjust the source to it if a form above is not accepted.

- [ ] Red: write the five tests; build; expect `Too many constant strings in chunk.` from each.
- [ ] Green: build the pieces above; run `LongOperands*`, then the whole `./test_compiler`.
- [ ] Commit: `compiler: long forms of the field, method call, conversion and distinct check opcodes (2^24 names per function)`

---

### Task 3: List and table literals past 255 entries

> **Changed after the final review (2026-12-18):** the long build opcodes below became `OP_Extend_Vector` / `OP_Extend_Table`, and a literal is built 255 entries at a time, because a literal of about 131,000 entries overflowed the VM's value stack. See the spec's Design section.

![A list literal of 300 entries](figures/long-operands/literal-forms.svg)

**How it's built**

| Piece | Where | What changes |
|---|---|---|
| AST literal | `AstCompiler::visit(List*)` (ast_compiler.cpp ~606, ~650) | The 255 check goes; past `kMaxLongOperand` entries the error is `Too many entries in a literal.`; the count is a `size_t` written with `writeIndexed(OP_Build_Vector, OP_Long_Build_Vector, n)` or the table pair |
| Pratt literals | `createTable` / `createTableBrace` (cparser.cpp ~640-720) | `autoIndex` becomes a `size_t` (today a `uint8_t` that wraps silently past 255); emitted through `writeIndexed` |
| Decoder | decoded_chunk.cpp | `operands.dword` = the full count for both forms of `OP_Build_Vector` and `OP_Build_Table`; long forms recorded under the short opcode, so `OP_Build_Table` still gets its `LiteralCache` |
| Handlers | vm_struct_op.cpp: `op_build_vector_decoded`, `op_build_table_decoded` | Read the count from `instr.operands.dword` |

**Interfaces**

- Consumes: `kMaxLongOperand`, `CParser::writeIndexed` (Task 1).
- Produces: nothing new.

**Tests** (in `LongOperands`)

| Test | Source | Expect |
|---|---|---|
| `ListLiteralPastTheLimit` | `"var v = [" + numbered("#, ", 1, 300) + "301]\n__dprint(len(v))\n__dprint(v[0] + v[299])\n"` | prints `301\n301\n` |
| `TableLiteralPastTheLimit` | `"var t = {" + numbered("k#: #, ", 1, 300) + "z: 0}\n__dprint(t.k1 + t.k300)\n"` | prints `301\n` |
| `TableLiteralPastTheLimitTwice` | the table literal inside a function called twice, summing `t.k300` | prints `600\n` (the second build goes through the learned `LiteralCache`) |

`len` needs the `algorithm` module: `runAt` sets the VM up through `EntitySystem::setupVm`, which registers it.

- [ ] Red: write the three tests; build; expect `Too many entries in a list literal (max 255).` (AST) and a wrong count (Pratt).
- [ ] Green: build the pieces above; run `LongOperands*`, then the whole `./test_compiler`.
- [ ] Commit: `compiler: long forms of OP_Build_Vector and OP_Build_Table (literals past 255 entries)`

---

### Task 4: The 257th local is a compile error

![The 257th local: an error, not slot 1](figures/long-operands/locals-limit.svg)

A frame's slots start after the callee (/src/Engine/Compiler/vm.h, `frames[0].slots = stack.data() + 1`), so a function has 256 slots for its parameters and locals, and a method gives slot 0 to `this`. Today the 257th local gets slot 256, written as the byte 0, and every later one reads an earlier local.

**How it's built**

| Piece | Where | What changes |
|---|---|---|
| Limit | /src/Engine/Compiler/compiler.h | `static constexpr int kMaxLocals = 256;` in `Compiler` (decoded_chunk.cpp already has a file-local `kMaxLocals`) |
| Check | `Compiler::addLocal` (/src/Engine/Compiler/compiler.cpp ~114) | When `localCount == kMaxLocals`, report `Too many local variables in function.` at the token and do not add it. Report it through the outermost compiler's parser (walk `enclosing`): both front-ends decide the compile result from that parser, not from the function compiler's own |

All nine callers (AST and Pratt) go through `addLocal`, so both front-ends get the error.

**Interfaces**

- Consumes: nothing from earlier tasks.
- Produces: `Compiler::kMaxLocals`.

**Tests** (in `LongOperands`)

| Test | Source | Expect |
|---|---|---|
| `TwoHundredFiftySixLocalsFit` | `fun h() {` + `numbered("  var l# = #\n", 1, 256)` + `return l1 + l256 }` / `__dprint(h())` | prints `257\n` |
| `TheTwoHundredFiftySeventhLocalIsRefused` | the same with 257 locals | `expectCompileError(..., "Too many local variables in function.")` |
| `ParametersCountAsLocals` | `fun h(p) {` + 256 locals + `}` | the same compile error |
| `ThisCountsAsALocal` | a method with 256 locals | the same compile error |

- [ ] Red: write the four tests; build; expect the last three to compile and run (today's silent wrap).
- [ ] Green: build the check; run `LongOperands*`, then the whole `./test_compiler`.
- [ ] Check by hand: run the four probes of the spec with `release/PgCompilerBootstrap` (300 functions, 300 field names, 300-entry list and table literals); each prints its result instead of an error.
- [ ] Commit: `compiler: more than 256 locals in a function is a compile error (it wrapped to slot 0)`
