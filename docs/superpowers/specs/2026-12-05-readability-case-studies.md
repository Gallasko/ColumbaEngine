# Readability cleanup: case studies

Behaviour bugs found while the compiler was cleaned up for readability, each with how it was found and fixed. A later plan turns them into docs and tutorials ("a newcomer trying to fix").

## 1. A string key holding a dot and digits read as a list's entry

**The bug.** `ProgramEffects::objectNamed` (`/src/Engine/Compiler/ast/pass/effects.cpp`) names a table by the path of keys that holds it. A list's entries move when the list changes (`insert`, `pop`), so a key that is an index is named `*`, any entry. It told an index apart by the printed location: it took the text after the last `.` of `locs.text(l)` and checked that it was all digits. A string key that holds a dot, such as `t["x.1"]`, prints as `g:t.x.1`; the text after the last dot is `1`, so the key was read as an index.

**The symptom.** No wrong program: the analysis only knew less than it could. Two tables stored at `t["x.1"]` and `t["y.1"]` were one object, `g:t.*`. A function writing `t["x.1"].v` wrote `g:t.*.v` too, and a global holding `t["y.1"]` shared its region with what `t["x.1"]` holds, so fewer consts could be inferred or joined.

```
const t = {}
t["x.1"] = {v: 1}
t["y.1"] = {w: 2}
const c = {k: t["y.1"]}
fun f() { t["x.1"].v = 3 }
f()
```

Before: `regionsOf("c")` holds `g:t.*`, and `f()` writes `g:t.*.v` and `g:t.x.1.v`. After: `regionsOf("c")` holds `g:t.y.1`, and `f()` writes only `g:t.x.1.v`.

**How it was found.** Task 9 of the readability cleanup asked for locations to be read by key, not by their printed text (audit finding 19). Writing `Locations::isIndexKey` to look at the key's own name showed that it disagreed with the text rule for keys holding a dot. A test probe printed the regions and writes of both rules side by side.

**The fix.** `Locations::isIndexKey(KeyId)` (`/src/Engine/Compiler/ast/analysis/locations.cpp`): a key is an index when its whole name is digits; a parameter key never is. `objectNamed` reads it from the key of each step of the path. The text-reading `isIndex` in `effects.cpp` is gone.

**The test.** `ProgramEffects.AKeyWithADotAndDigitsIsNoListEntry` in `/test/pgcompiler/unit/test_effects.cc` fails before the fix (all three checks) and passes after.

**Files changed.**
- `/src/Engine/Compiler/ast/analysis/locations.h`, `locations.cpp`: `isIndexKey`.
- `/src/Engine/Compiler/ast/pass/effects.cpp`: `objectNamed` uses it; `isIndex` removed.
- `/test/pgcompiler/unit/test_effects.cc`: the test.

## 2. Natives flagged NoRaise can raise, so their errors are unordered (NOT FIXED)

**The bug.** In compiled natives, `toInt`, `toFloat`, `len` and `abs(int)` carry `NativeFlag::NoRaise` (`/src/Engine/Compiler/native_spec.h:33-40`). The generator treats a NoRaise call as unable to fail and leaves it unordered against the other operands of an expression. Yet each can raise: `toInt` and `toFloat` of a string that is no number, `len` of a value that is no container, `abs` of INT64_MIN through `checkedInt`.

**The symptom.** In a native `fun`, `f(a) + toInt(s)` may report the error of `toInt(s)` before the error of `f(a)` (or the reverse of the interpreter's order) when both raise. The program fails either way, but the message and the effects that ran before the failure can differ from the interpreter's.

**How it was found.** The review of Task 13 of the readability cleanup, when the `.sz` `pure` field was first derived from `readOnly`. The flag keeps the old `isPureNative` list exactly, so it was named after what the list was used for (reordering) and not after what the natives do.

**The fix (not fixed yet).** Split the flag: a native that cannot raise keeps NoRaise; `toInt`, `toFloat`, `len` and `abs(int)` lose it and stay pure (no write, no read of mutable state) but are ordered against other raising operands. The generator then keeps their evaluation order. The cost is a few lost reorderings in compiled natives, to measure with the AOT benchmarks before the flag changes.

**Files involved.**
- `/src/Engine/Compiler/native_spec.h`: `NativeFlag::NoRaise`.
- `/tools/gen_natives.pg`: where operands are ordered.
- the `.sz` native specs that set the flag.
