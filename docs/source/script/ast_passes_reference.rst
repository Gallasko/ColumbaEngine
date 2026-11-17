AST Passes Reference
==================================================

.. note::
   This document is automatically generated from pass source code.
   Last updated: Auto-generated during build.

The AST passes run on the parsed program, between the parser and the bytecode
emission, on the AST front-end only. They see the structure of the program (loops,
access chains, whole functions) that the bytecode passes cannot recover.
For the bytecode passes, see :doc:`passes_reference`.

.. contents:: Table of Contents
   :local:
   :depth: 2

Pipeline
--------

The VM includes **11 AST passes**. They run in this order:

.. list-table::
   :header-rows: 1
   :widths: 5 25 55 15

   * - #
     - Pass Name
     - Purpose
     - Required
   * - 1
     - :ref:`ListMethods <listmethods>`
     - A list's method call is the call of the function it runs, when nothing else can run.
     - No
   * - 2
     - :ref:`ProgramConstsPass <programconstspass>`
     - What the whole program shows to be made once, read before any pass rewrites it.
     - Yes
   * - 3
     - :ref:`EntityLoopLowering <entitylooplowering>`
     - Lower eager getEntities() loops to lazy entity iteration.
     - No
   * - 4
     - :ref:`FunctionInlining <functioninlining>`
     - A call to a function that is a single ``return <expression>`` becomes that expression, its arguments in the place of its parameters.
     - No
   * - 5
     - :ref:`UselessStatements <uselessstatements>`
     - A statement whose value is dropped and that can do nothing else is removed.
     - No
   * - 6
     - :ref:`StaticLoopEvaluation <staticloopevaluation>`
     - Execute fully-static loops at compile time.
     - No
   * - 7
     - :ref:`LengthHoisting <lengthhoisting>`
     - ``len(x)`` read by a loop's condition is read once, before the loop.
     - No
   * - 8
     - :ref:`LoopInvariantHoisting <loopinvarianthoisting>`
     - Hoist loop-invariant pure expressions out of loops.
     - No
   * - 9
     - :ref:`RowHoisting <rowhoisting>`
     - ``t[k]`` read over and over by a loop is read once, before it.
     - No
   * - 10
     - :ref:`RunOnce <runonce>`
     - Top-level code a script would run the same on every run of a VM is run once.
     - No
   * - 11
     - :ref:`AstSurvey <astsurvey>`
     - AST "pass" that changes nothing and reports what other passes could do.
     - No

*Required* passes run with optimizations off too: what the program means rests on them.

Passes
------

.. _listmethods:

ListMethods
~~~~~~~~~~~

**Purpose**: A list's method call is the call of the function it runs, when nothing else can run.

**Properties**:

* Class name: ``ListMethodsPass``
* Runs with optimizations off: No

.. code-block:: text

    rows.push(x)      becomes   __push(rows, x)
    rows.insert(i, x)           __insert(rows, i, x)
    rows.pop()                  __pop(rows)
    rows.removeAt(i)            __removeAt(rows, i)
    rows.len()                  __len(rows)

A list has these methods of itself (``len`` is a table's and a string's too: VM's invoke), and the
VM gives the same functions as globals under these names, which no import is needed for. The
passes after it know them as they know ``push`` and ``len``: what ``push(rows, x)`` is hoisted or owned
through, ``rows.push(x)`` is too. Left alone, a method call is the call of a value unknown to them.

Safety rules: under a name the call can run nothing but the list's method.

- No class of the program (any of its files, at any depth) has a method of that name: an
  instance's method is called first.
- No field of the program may have that name: no ``.push = ...``, no ``{push: ...}`` key and no
  string "push" anywhere (a key ``t["push"]``): a table's field is called first.
- The program is read whole (ProgramFiles): a module read as bytecode only could hold either.
- The call gives the method what it takes (``push`` one argument, ``pop`` none, ...): one that does
  not stops the script either way, and stays as it is.

Known (accepted) limits, as for the classes the effects analysis follows: a key built while the
script runs (``"pu" + "sh"``), or a table a native makes, is not seen. The ``__`` names are the
engine's: a script defining ``__push`` is not looked for.

**Source**: `list_methods.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/list_methods.h>`_


.. _programconstspass:

ProgramConstsPass
~~~~~~~~~~~~~~~~~

**Purpose**: What the whole program shows to be made once, read before any pass rewrites it.

**Properties**:

* Class name: ``ProgramConstsPass``
* Runs with optimizations off: Yes

Runs first, at O3 only (VmOptimizationLevel), so that the analysis and what it decides see the
same statements. For the script compiled and every module it imports (ast::ProgramEffects):

- A top-level ``var`` the program defines once, never rebinds and never writes into, made of what
  is the same on every run, is a const (VariableStatement::inferredConst).
- A statement in a run of consts (ast::walkConsts) that sets a constant entry of one, or reads
  only what is the same on every run and writes only into them, joins it
  (VariableStatement::keptFills): it is part of making it. The passes after this one do not see
  it: it runs once.

A module is compiled from a parse of its own, of the same source as the one analyzed: what was
decided is applied by index. A file that does not line up has nothing applied.

A ``constexpr`` is a promise the compiler checks, and what a program means rests on what joins it. So
the pass runs at every level: below O3 (``everything`` off) it reads the program for a constexpr, and
only a program that has one is analyzed, then gets what O3 gets. One not proved does not compile
(ast::ConstexprProblem).

**Source**: `program_consts.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/program_consts.h>`_


.. _entitylooplowering:

EntityLoopLowering
~~~~~~~~~~~~~~~~~~

**Purpose**: Lower eager getEntities() loops to lazy entity iteration.

**Properties**:

* Class name: ``EntityLoopLoweringPass``
* Runs with optimizations off: No

Rewrites

.. code-block:: text

    for (var e : getEntities("Position")) { var p = e.PositionComponent ... }

into

.. code-block:: text

    for (var @eid0 : __ecsEntityIds("Position")) {
        var e = __ecsEntityView(@eid0, "PositionComponent")
        ...original body...
    }

getEntities eagerly materializes, for EVERY entity, a full table with ALL
components serialized plus two per-entity native closures - before the
loop runs at all. The lowered form snapshots only the entity ids and
builds, per iteration, a minimal table containing just the components the
body actually accesses (statically known from the e.<Member> usage).

Lowering conditions (ALL must hold, otherwise the loop is left untouched):

- The iterable is a call to the bare global ``getEntities`` with one arg.
- The program nowhere declares or assigns ``getEntities``, ``__ecsEntityIds``
  or ``__ecsEntityView`` (shadow guard - if it does, NOTHING is lowered).
- Every use of the loop variable in the body is a member read or write:
  dot form (e.X / e.X = v) or bracket form with a string literal
  (e["X"]). The loop bails if the variable escapes (passed bare, indexed
  with a dynamic key, captured by a nested function/class), is reassigned
  or shadowed, or if ``has``/``attachComp`` members are used (the lazy view
  does not attach those closures).

Documented semantic divergences vs the eager path (pinned by tests):

- The body mutating the ECS mid-loop: components attached to a
  NOT-yet-visited entity become visible to its iteration (the lazy view
  is built per step); the eager path snapshots everything up front.
- An entity deleted mid-loop yields a table with only __entityId
  (deterministic) where the eager path kept a stale pre-built table.

**Source**: `entity_loop_lowering.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/entity_loop_lowering.h>`_


.. _functioninlining:

FunctionInlining
~~~~~~~~~~~~~~~~

**Purpose**: A call to a function that is a single ``return <expression>`` becomes that expression, its arguments in the place of its parameters.

**Properties**:

* Class name: ``FunctionInliningPass``
* Runs with optimizations off: No

.. code-block:: text

    fun statOf(character, stat) { return lookup(character, stat, 0) }
    ... statOf(character, req.stat) ...      ->      ... lookup(character, req.stat, 0) ...

so the call costs no frame of its own. Inlined code is inlined again (a few levels deep), so
chains of wrappers fold down.

Safety rules:

- The whole program is read for each outermost script compiled (the script, then every module it
  imports, as the compiler finds them; a module compiled meanwhile shares it): the function must be a top-level ``fun`` defined once in all of it, and
  never assigned, declared as a variable or a class of the same name anywhere. A module the
  pass cannot read as source (a .pgc only) disables the pass for the program.
- Its expression holds only operators, constants, variables, field and index reads, table
  literals and calls: no assignment, no write, no prefix/postfix operator, no ``this``, no nested
  function. It does not call itself.
- Every argument is a constant or none, or (when the expression calls only natives, no script
  code that could write what it reads) a variable, or a chain of field reads on a variable whose
  parameter the expression uses exactly once. Nothing else: the count and the order of what the
  arguments evaluate cannot change.
- Neither the function's name nor any free name of its expression is a local or a parameter
  where it is called (it would bind to that instead of the global).
- The number of arguments is the number of parameters.

Runs right after entity-loop lowering (which wants the loops as written), before the other AST
passes: what it folds away leaves fewer calls for them to refuse.

**Source**: `function_inlining.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/function_inlining.h>`_


.. _uselessstatements:

UselessStatements
~~~~~~~~~~~~~~~~~

**Purpose**: A statement whose value is dropped and that can do nothing else is removed.

**Properties**:

* Class name: ``UselessStatementsPass``
* Runs with optimizations off: No

.. code-block:: text

    a1 == a2;
    x;
    1;

are gone. A statement kept would read its operands and drop what it made: removed, it cannot be
told apart, provided it runs no code. The language does not keep the error of a value nobody
reads: ``a + 1;`` may overflow, ``-s;`` refuse a string, and optimized they do not stop the script.
Only these are taken:

- literals, none included;
- a local in scope (a parameter, a ``var`` of an enclosing block or function, read before or as an
  upvalue);
- the operators: ``==``, ``!=``, ``<`` and the like, ``+ - * / %``, negation and ``not``;
- ``and`` / ``or``, which only test what their operands are;
- parentheses around any of these.

A global stays, alone or as an operand: an undefined one is most likely a misspelled name, an
error worth keeping. Calls, field and index reads (metamethods), assignments and steps stay.

A body of an ``if`` or a loop that was such a statement becomes an empty block. Anonymous
functions are left as they are.

**Source**: `useless_statements.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/useless_statements.h>`_


.. _staticloopevaluation:

StaticLoopEvaluation
~~~~~~~~~~~~~~~~~~~~

**Purpose**: Execute fully-static loops at compile time.

**Properties**:

* Class name: ``StaticLoopEvaluationPass``
* Runs with optimizations off: No

Rewrites

.. code-block:: text

    var total = 0
    for (var i = 0; i < 10; i++) total += i;

into

.. code-block:: text

    var total = 0
    total = 45

by interpreting the loop during compilation. A loop folds only when the
whole computation is provably static:

- Every variable it reads is a tracked compile-time constant (int or
  bool) established by the preceding statements in the same scope.
- Its body/condition/increment use only pure constructs: literals,
  variables, arithmetic/comparison/logic operators, assignments,
  prefix/postfix inc/dec, blocks, if, nested while/for, break/continue.
  Calls, property access, indexing, tables, floats and strings all bail.
- It terminates within the step budget; otherwise it is left untouched
  (so an infinite or huge loop never hangs compilation).

Evaluation matches VM semantics exactly: int64 arithmetic, C++ truncating
division/modulo (division by zero bails and stays a runtime error), and
the VM's truthiness rules. Results that don't fit in an int32 literal
bail, since script constants are 32-bit.

Loop-scoped variables die with the loop; only variables that existed
before the loop and were modified get a final-value assignment.

**Source**: `static_loop_evaluation.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/static_loop_evaluation.h>`_


.. _lengthhoisting:

LengthHoisting
~~~~~~~~~~~~~~

**Purpose**: ``len(x)`` read by a loop's condition is read once, before the loop.

**Properties**:

* Class name: ``LengthHoistingPass``
* Runs with optimizations off: No

.. code-block:: text

    for (var i = 0; i < len(rows); i++) { ... }

becomes

.. code-block:: text

    {
        var @len0 = len(rows)
        for (var i = 0; i < @len0; i++) { ... }
    }

(and the body's own ``len(rows)`` reads the hidden local too).

x may be a row too: ``len(table[i])``, a chain of indexing by names and numbers.

Safety rules: nothing in the loop (initializer, condition, increment, body; not the bodies of
functions it only defines) can change how long x is.

- The names of x are never assigned or declared in the loop.
- The condition reads ``len(x)`` on its first evaluation (not only on the right of an ``and`` / ``or``,
  where it may never have been evaluated: ``x != none and i < len(x)``).
- Every call in the loop is to a native known not to change any table and not to call back into
  script (len, lookup, toFloat, the string and math functions, ...): no script function, no
  method, nothing else. The name must be no function, variable or class of the program (read
  whole, as FunctionInlining reads it) and no local where it is called.
- push / insert / pop / removeAt, index and field writes only on a local list other than x's that is
  made from a literal in the function and never leaves it (only pushed to, indexed, measured,
  iterated, compared or returned; never passed elsewhere, stored or captured), so that x cannot
  be the same list. A row of that list counts when the list holds all it holds alone: only given
  new tables and what is no table, no row read anywhere it could leave (Ownership::ownedDeep).
  A local only ever given rows of it counts as that list (Ownership::rowOfOwned).
- Or x is beyond them, and any list other than x's may be written: x is such a list itself,
  which nothing else can name, or a local that only ever holds what is no table (a string, which
  no write changes).
- A local only ever given ``[...]`` is no table, so no field write matters to it: a new field only
  lengthens a table, and one written on a list stops the script (FunctionScope::isList). A row
  may be a table, whatever its list is.

Known (accepted) limits. As for LoopInvariantHoisting: field reads and writes on class instances
run __get / __set metamethods, which could change a list, and an operator metamethod could
return a table where a number is taken for granted. As ever here: a name read before the function
declares it is taken for the local.

**Source**: `length_hoisting.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/length_hoisting.h>`_


.. _loopinvarianthoisting:

LoopInvariantHoisting
~~~~~~~~~~~~~~~~~~~~~

**Purpose**: Hoist loop-invariant pure expressions out of loops.

**Properties**:

* Class name: ``LoopInvariantHoistingPass``
* Runs with optimizations off: No

Rewrites

.. code-block:: text

    while (i < n) { result = result + (a * b + c) }

into

.. code-block:: text

    {
        var @hoist0 = a * b + c
        while (i < n) { result = result + @hoist0 }
    }

so the invariant is evaluated once instead of every iteration. The hidden
variable also becomes a LOCAL slot, so at script top level this replaces
per-iteration global hash lookups with a stack read.

Conservative safety rules (v1):

- A loop containing ANY call is left untouched: a call can mutate captured
  locals and globals, so nothing is provably invariant across it.
- Hoistable expressions are pure by construction: literals and variables
  (never assigned/declared inside the loop) combined with unary, binary
  and logic operators. No property access, no indexing, no calls - those
  can hit metamethods/natives with side effects or aliasing.
- Nested function/class bodies inside the loop are ignored (they don't
  execute per iteration) and their own loops are transformed separately.

Known (accepted) observability limit: operator metamethods on class
instances (__add/__mul/...) run once instead of per iteration for hoisted
expressions; an impure operator metamethod could detect this.

**Source**: `loop_invariant_hoisting.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/loop_invariant_hoisting.h>`_


.. _rowhoisting:

RowHoisting
~~~~~~~~~~~

**Purpose**: ``t[k]`` read over and over by a loop is read once, before it.

**Properties**:

* Class name: ``RowHoistingPass``
* Runs with optimizations off: No

.. code-block:: text

    for (var j = 0; j < @len0; j++)
    {
        res[i][j] = table[i][j] * 2
    }

becomes

.. code-block:: text

    {
        var @row0 = res[i]
        var @row1 = table[i]
        for (var j = 0; j < @len0; j++)
        {
            @row0[j] = @row1[j] * 2
        }
    }

t is a name, k a name or a number: what is deeper is left to be read from the row. A read goes to
the outermost loop it holds for, so it runs after LoopInvariantHoisting has named what k may be
made of (``table[i + x]``).

Safety rules, in a function only (a function may reach any global). As with LengthHoisting, the
program is read whole for the natives.

- The names of the read are never assigned or declared in the loop.
- Nothing in the loop can put something else at ``t[k]``: every call is to a native that changes no
  table and calls no script code, push / insert / pop / removeAt and index or field writes are on
  a list that cannot be t (Ownership). A write into a row of t is not one when t holds all it
  holds alone: only then can a row of t not be t.
- The loop may never read it, so the read must not fail, and only a read that cannot run code or
  stop the script moves. A program that names a metamethod anywhere is left alone: even a plain
  table runs ``t.__get``, and one built while the script runs (``"__g" + "et"``) is an accepted limit.
  t is a list, a table or a string, where an integer reads none past the ends or for a key not
  there. t is known to be one when it is a local made from a literal, or a local that never
  changes which a ``len`` that has run measured (len stops the script on anything else). k is known
  to be an integer when it is a local only ever given integers.
- Or the hidden declaration right before the loop reads it anyway (``var @len0 = len(t[k])``).

A statement that writes back what it reads, ``t[a][k] += 1``, reads ``t[a]`` once, loop or not: the
same names, read one right after the other.

**Source**: `row_hoisting.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/row_hoisting.h>`_


.. _runonce:

RunOnce
~~~~~~~

**Purpose**: Top-level code a script would run the same on every run of a VM is run once.

**Properties**:

* Class name: ``RunOncePass``
* Runs with optimizations off: No

A rule script runs whole at every call, and so do the modules it imports: its top-level ``fun``
definitions made a new closure each time, and the fills of its ``const`` tables wrote the same
entries again. Like a ``const``'s initializer (VariableStatement::isConst), they are made on the
script's first run on a VM and kept by the later ones (OP_Global_Missing; a script reloaded on
the VM makes them anew, VM::forgetKeptConsts):

- A top-level ``fun`` the whole program defines once and never writes (no assignment, variable
  or class of its name anywhere: ast::ProgramView) is marked FunctionStatement::keptOnce.
- The statements right after a top-level ``const t = ...`` that set an entry of it to a
  constant (``t["key"] = "value"``, ``t.key = 3``) join its initializer
  (VariableStatement::keptFills): nothing runs between them, so nothing could see the table
  half filled. Function definitions and other consts made of constant data may stand between;
  any other statement ends the run of fills.

The whole program is read for each outermost script compiled; a module compiled meanwhile
shares what was read (as FunctionInlining does). The walk of the consts is ast::walkConsts.
One walk decides the fills: with the whole-program analysis on, ProgramConstsPass walks them
first, with all it knows, and this pass is made with ``fills`` off, marking the functions only.

**Source**: `run_once.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/run_once.h>`_


.. _astsurvey:

AstSurvey
~~~~~~~~~

**Purpose**: AST "pass" that changes nothing and reports what other passes could do.

**Properties**:

* Class name: ``AstSurveyPass``
* Runs with optimizations off: No

Enabled with the environment variable PG_AST_SURVEY=<file> (EntitySystem::setupVm adds it then):
every script compiled by the AST front-end appends to that file

  - its functions whose body is a single ``return <expression>``, with how often the file calls
    each of them (inlining candidates: ``fun has(t, k) { return contain(t, k) }``);
  - the functions it calls most, by name;
  - its loops whose condition calls ``len(x)`` while the body never changes x (no assignment to
    x, no push / insert / removeAt / pop on it): the length could be read once;
  - field reads repeated inside one loop body on a variable the body does not assign
    (``a.requires`` read four times): candidates for a hidden local;
  - how many of its loops contain a call (the loop-invariant hoisting pass leaves those alone).

Read-only: it never transforms the statements, and returns false.

**Source**: `ast_survey.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/ast_survey.h>`_


Source Code
-----------

All AST passes are located in `src/Engine/Compiler/ast/pass/ <https://github.com/Gallasko/ColumbaEngine/tree/main/src/Engine/Compiler/ast/pass>`_
