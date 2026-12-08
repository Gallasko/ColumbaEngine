# PgScript: `v.push(x)` as one opcode

Short design, 2026-12-08. Found while profiling AoC 2026 day 4 part 1 (`logs20`).

## Why

A statement `v.push(x)` runs as five dispatches: `Get_Constant_Global __push`, `Get_Local v`, the
value, `OP_Call` (about 48 ns, a native call frame), and `PopN` to drop the list `__push` returns.
In day 4 part 1, three push statements in `getAllPermutation` are about 40% of the run. Pushing
into a list is one of the most common statements in the AoC scripts and in Chronicle's rules.

## Goal

At O2 and above, a statement `v.push(x)` with `v` a local appends `x` in place: the value, then one
`OP_List_Push`. No global read, no call frame, no result to pop. The output and the errors stay
exactly what they are today.

Non-goals: `push` used as an expression (`var w = v.push(x)`), a receiver that is not a plain local
(`this.items.push(x)`, `t[i].push(x)`), the other list methods, O0.

## Approaches

- **P1. A compiler opcode (picked by the user).** `AstCompiler` emits it for a `__push(v, x)`
  statement, which ListMethodsPass already makes of `v.push(x)` at O2+. Covers every value shape.
- **P2. Decode-time fusion like `FUSED_Len`.** Every level, but only for a one-instruction value
  (local, constant, `t[i]` of locals): `res.push([])` and longer values keep the call.
- **P3. Pair `Call` with `Pop`, with a push fast path in the call.** General, but saves only the
  pop.

P1 is the only one that drops the call frame and the global read for every value shape.

## Design

- **When it is emitted.** In `AstCompiler::visitStatement(ExpressionStatement*)`: the expression is a
  call to the global `__push` with two arguments, and the first is a local of the function being
  compiled. Then: compile the second argument, write `OP_List_Push <local slot>`, and no `OP_Pop`.
  Anything else compiles as today.
- **What it does.** The value is on top of the stack. When the local holds a list and `__push` is
  still the push native, the value moves into the list (the stack's reference becomes the list's,
  no retain and release pair) and nothing is left on the stack.
- **Otherwise, the call as it was.** When the local is not a list, or `__push` is no longer the
  native, the handler runs what the five instructions ran: call the global with the local and the
  value, then drop the result. Same message, same line.
- **Evaluation order.** Today `v` is read before the value is worked out; with the opcode it is read
  after. That only differs when working out the value can change `v`. So the opcode is not used
  when the value expression assigns `v`, or when `v` is captured by a closure (any call in the value
  could then reassign it).

## Constraints

- The passes see nothing new: they run on the AST before `AstCompiler`, where the statement is
  still `__push(v, x)`.
- The bytecode passes, the decoder, the dumps (`-gb`, `-p`) and `.pgc` must know the opcode and
  its operand.
- O0 and O2+ print the same thing for every script, and Chronicle's rules pass.

## Left to the builder

- Whether the local's slot and the global's slot both go in the operands, or the handler finds
  `__push` another way.
- Fusing a local value into the opcode (`newPerm.push(k)` in one dispatch), if the existing operand
  fusion does not do it already.

## My calls (not confirmed by the user)

- Keep the check that `__push` is still the native, as `FUSED_Len` does: one compare, and a script
  assigning `__push` keeps its meaning.
- `push(v, x)` written directly (the `algorithm` import) is not covered: only `__push`, which only
  ListMethodsPass writes.

## How it is checked

- Tests: push into a local list; into a local that is not a list (the same error as today); into a
  local captured by a closure; a value that reassigns the local; `push` as an expression; O0 and O2
  giving the same output.
- Measured: `perf stat -e instructions` on benchmark/list_push/permutations.pg, before and after (a stand-in for getAllPermutation; day 4 part 1 was not measured).

## Results

Measured on 2026-12-08 with the current build (Task 1 and Task 2 together; Task 1 alone was not measured).

- benchmark/list_push/permutations.pg still prints 100800.
- Instructions, three runs: 2.4866 G, 2.4864 G, 2.4863 G. The median is 2.486 G, against 3.45 G before: about -27.9 percent.
- Wall time: 0.24 s before, 0.18 s after.
- The profile (-p) shows the new opcodes on the push lines: FUSED_ListPush(L) at instruction offsets 233 and 243 (2116800 and 705600 runs), OP_List_Push at instruction offsets 16 and 46. The OP_Call count on those lines is gone; the remaining OP_Call lines are unrelated calls.
- Advent of Code 2025: all 13 part*.pg files that have an .expected print the same output (the "8 bytes per Value" banner line is not in the .expected files and was left out of the comparison).
- Suites: test_compiler 1113/1113, test_chronicle 764/764.
