# PgScript: long operands for functions, names and literals

Date: 2026-12-18. Size: a small change (short design).

## Why

PgScript stops compiling a file long before a user expects it to. A `fun` after the file's 256th
constant, the 257th distinct field name in a function, and a list or table literal of more than
255 entries are compile errors. A newcomer hits these without understanding why, and none of
GDScript, Lua or C# has such limits. One more limit is worse: a function with more than 256
local variables compiles without error and reads the wrong variables (`l257` reads `l1`).

## What happens today (checked with /release/PgCompilerBootstrap)

| Case | Result | Cause |
|---|---|---|
| `fun`, `class` or method after the chunk's 256th constant | "Too many constants for single-byte index" | `OP_Closure`, `OP_Class`, `OP_Method` take a 1-byte constant index (`Chunk::addConstantIndex`) |
| 257th distinct field or method name in one function | "Too many constant strings in chunk." | `OP_Get_Property`, `OP_Set_Property`, `OP_Invoke`, `OP_Convert`, `OP_Check_Distinct` take a 1-byte `constantStrings` index |
| List literal of more than 255 entries | "Too many entries in a list literal (max 255)." | 1-byte count of `OP_Build_Vector` |
| Table literal of more than 255 entries | The same message, which wrongly says "list literal" | 1-byte count of `OP_Build_Table` |
| More than 256 locals in one function | No error; the slot wraps around (300 reads slot 44) | `OP_Get_Local` / `OP_Set_Local` slot is 1 byte, and `Compiler::addLocal` has no check |

## Goals

- Lift the first four limits to 2^24 per chunk, in both front-ends (AST and Pratt).
- Code that is under the limits today compiles to the same bytes as before.
- Already compiled `.pgc` files keep loading.
- Code past the limits runs at the same speed as code under them, once decoded.
- More than 256 locals in a function becomes a clear compile error.

## Non-goals

- Widening local slots: `OP_Get_Local` is the hottest opcode, and 256 locals is enough (clox
  makes the same choice).
- The 255 parameter limit and the 255 captured variable limit (both are clear errors already,
  and nobody hits them).
- Any change to the short forms or to the optimization passes beyond teaching them the new sizes.

## Approaches

- **A. Long forms of the opcodes (chosen by the user).** New opcodes with 3-byte operands,
  appended after `OP_List_Push`. The compiler emits the short form while the index fits in a
  byte and the long form after. This follows `OP_LongConstant`, `OP_Get_Long_Constant_Global` and
  `OP_Long_Jump`.
- B. Widen the existing operands to 2 bytes. One form per opcode, but every `.pgc` must be
  rebuilt, every reader of those operands changes, each field access grows by a byte, and the
  limit only moves to 65,536.
- C. A "wide" prefix opcode (like Python's `EXTENDED_ARG`). One opcode covers everything, but
  every bytecode pass must treat the prefix and the instruction as one unit, which is where the
  jump and peephole passes would break.

## Design

### New opcodes

Appended at the end of `OpCode` in /src/Engine/Compiler/chunk.h, so existing numbers do not
change. Every index and count is 3 bytes, high byte first, like `OP_LongConstant`.

| Long form | Operands | Short form it stands for |
|---|---|---|
| `OP_Long_Closure` | constant index, then an `<isLocal> <index>` pair per upvalue | `OP_Closure` |
| `OP_Long_Class` | constant index | `OP_Class` |
| `OP_Long_Method` | constant index | `OP_Method` |
| `OP_Long_Get_Property` | `constantStrings` index | `OP_Get_Property` |
| `OP_Long_Set_Property` | `constantStrings` index | `OP_Set_Property` |
| `OP_Long_Invoke` | `constantStrings` index, then a 1-byte argument count | `OP_Invoke` |
| `OP_Long_Convert` | `constantStrings` index | `OP_Convert` |
| `OP_Long_Check_Distinct` | 1-byte slot, then a `constantStrings` index | `OP_Check_Distinct` |

Literals do not get long forms (changed after the final review, 2026-12-18). A literal pushes two values
per entry before it is built, and the VM's value stack is a fixed 262,144 values that `push` checks only
in debug builds; each call is promised 2048 free values (`FRAME_ROOM`). A literal of more than 255
entries is therefore built 255 entries at a time, so one literal never holds more than 510 values on the
stack, as before:

| Opcode | Operands | What it does |
|---|---|---|
| `OP_Extend_Vector` | 1-byte pair count | Pops the pairs and adds them to the list below them, which stays on the stack |
| `OP_Extend_Table` | 1-byte pair count | Pops the pairs and adds them to the table below them, which stays on the stack |

The first batch is an ordinary `OP_Build_Vector` / `OP_Build_Table` (with its `LiteralCache`), each
later batch an extend. The Pratt front-end reads a literal once, so a list whose first explicit key comes
after its 255th entry is a compile error there; the AST front-end knows the kind before it emits.

`OP_Long_Convert` and `OP_Long_Check_Distinct` are needed because lifting the name limit lets a
type specifier's text land past index 255.

Each enum entry gets a one-line comment in the style of its neighbours, because the opcode
documentation page is generated from these comments.

### Compiler

- `Chunk::addConstantIndex` returns the full index instead of a `uint8_t`, and no longer throws
  past 255. One helper writes the short form when the index fits in a byte and the long form
  otherwise. Every emitter of the ten opcodes goes through it, in /src/Engine/Compiler/ast/ast_compiler.cpp
  and /src/Engine/Compiler/cparser.cpp.
- The 256 cap in `AstCompiler::internString` and in the Pratt `internName` paths is lifted to 2^24.
- The 255-entry check on list and table literals is lifted: a literal has no entry limit (built in
  batches, above).
- Declaring a 257th local in a function is a compile error, "Too many local variables in function.",
  in both front-ends. A frame's slots start after the callee, so a function has 256 slots for its
  parameters and locals; a method gives slot 0 to `this`. This covers the hidden locals the compiler adds itself (loop iterators and
  the like).

### Decoding and the VM

- The decoder reads a long form and records it under its short opcode, with the full index, so
  the handlers, the property and invoke caches and decode-time fusion work without knowing long
  forms exist. The real byte size of the instruction stays recorded (`meta.operandBytes`), because
  jump targets are bytecode offsets.
- The handlers that read their index from `operands.byte` (`op_closure_decoded`,
  `op_class_decoded`, `op_method_decoded`, `op_build_vector_decoded`, `op_build_table_decoded`)
  read the full index instead. The property, invoke, convert and check-distinct handlers already
  read pointers that the decoder resolves.
- `op_closure_decoded` skips the upvalue payload by a size that depends on the form.

### Everything that walks bytecode

- `getInstructionSize` learns the long forms.
- The variable-length closure handling in /src/Engine/Compiler/bytecode_rewriter.cpp,
  /src/Engine/Compiler/pass/popping_jump_pass.cpp and
  /src/Engine/Compiler/pass/long_jump_optimization_pass.cpp learns `OP_Long_Closure`.
- The disassembler in /src/Engine/Compiler/compiler_debug.cpp prints the long forms.
- The `.pgc` serializer copies code bytes as they are, so it needs no change. Old `.pgc` files
  contain no long forms and load as before.

## Tests

Script tests whose sources are generated in the test, each run at O0 and O3 and through both
front-ends:

- 300 functions in one file, the last one called.
- 300 string constants followed by a `fun` and a `class` with methods.
- One function reading, writing and invoking 300 distinct field names.
- A typed parameter conversion after 300 distinct names.
- A list literal and a table literal of 300 entries each, read back at both ends.
- 257 locals in one function: the expected compile error (256 still compile).
- One long-form script saved as `.pgc` and loaded back.

## Left to the builder

- The name of the emit helper and how it is shared between the two front-ends.
- Whether the decoder stores the full index in `operands.dword` or elsewhere, as long as the
  `OP_Invoke` and `OP_Check_Distinct` layouts keep their second operand where their handlers
  read it.
- Where the local limit check lives (`Compiler::addLocal` has no access to the parser's error
  reporting today).
- Auditing other readers of `meta.originalOpcode` that compute an instruction size from it.
