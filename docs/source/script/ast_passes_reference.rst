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

The VM includes **16 AST passes**. They run in this order:

.. list-table::
   :header-rows: 1
   :widths: 5 25 55 15

   * - #
     - Pass Name
     - Purpose
     - Required
   * - 1
     - :ref:`ListMethods <listmethods>`
     - Rewrites a list method call into a direct call of the underlying function, when nothing else could be called.
     - No
   * - 2
     - :ref:`ProgramConstsPass <programconstspass>`
     - Runs the whole-program analysis before any other pass rewrites the code, and records which values are built once and what it learned about each expression.
     - Yes
   * - 3
     - :ref:`TypeInference <typeinference>`
     - Requires every ``native fun`` to be fully typed; otherwise compilation fails (typed natives design, section 3).
     - Yes
   * - 4
     - :ref:`EntityLoopLowering <entitylooplowering>`
     - Lower eager getEntities() loops to lazy entity iteration.
     - No
   * - 5
     - :ref:`FunctionInlining <functioninlining>`
     - Inlines calls to functions whose body is a single ``return <expression>``, substituting the arguments for the parameters.
     - No
   * - 6
     - :ref:`NativeOverloads <nativeoverloads>`
     - Redirects a native call to one of its specialized overloads when the compiler can prove the arguments match.
     - No
   * - 7
     - :ref:`UselessStatements <uselessstatements>`
     - Removes statements whose value is discarded and that have no other effect.
     - No
   * - 8
     - :ref:`SettledConditions <settledconditions>`
     - Removes condition tests already decided by an earlier ``if`` that exits.
     - No
   * - 9
     - :ref:`StaticLoopEvaluation <staticloopevaluation>`
     - Execute fully-static loops at compile time.
     - No
   * - 10
     - :ref:`LengthHoisting <lengthhoisting>`
     - Hoists ``len(x)`` out of a loop condition so it is evaluated once, before the loop.
     - No
   * - 11
     - :ref:`LoopInvariantHoisting <loopinvarianthoisting>`
     - Hoist loop-invariant pure expressions out of loops.
     - No
   * - 12
     - :ref:`RowHoisting <rowhoisting>`
     - Hoists a repeatedly read row ``t[k]`` out of a loop so it is read once, before the loop.
     - No
   * - 13
     - :ref:`FieldHoisting <fieldhoisting>`
     - AST pass (O3): hoists repeated field reads on an instance out of a loop, so each field is read once before the loop.
     - No
   * - 14
     - :ref:`FieldReuse <fieldreuse>`
     - AST pass (O3): when a block reads the same field of a local more than once and nothing in between can change it, the field is read once into a hidden local.
     - No
   * - 15
     - :ref:`RunOnce <runonce>`
     - Top-level code that would do the same work on every run of a script on a VM runs only on the first run.
     - No
   * - 16
     - :ref:`AstSurvey <astsurvey>`
     - AST "pass" that reports optimization opportunities for other passes without changing the program.
     - No

*Required* passes run with optimizations off too: what the program means rests on them.

Passes
------

.. _listmethods:

ListMethods
~~~~~~~~~~~

**Purpose**: Rewrites a list method call into a direct call of the underlying function, when nothing else could be called.

**Properties**:

* Class name: ``ListMethodsPass``
* Runs with optimizations off: No

.. code-block:: text

    rows.push(x)      becomes   __push(rows, x)
    rows.insert(i, x)           __insert(rows, i, x)
    rows.pop()                  __pop(rows)
    rows.removeAt(i)            __removeAt(rows, i)
    rows.len()                  __len(rows)

Lists have these methods built in (``len`` also works on tables and strings; see the VM's invoke),
and the VM also exposes the same functions as globals under these names, with no import needed.
Later passes recognize these globals the same way they recognize ``push`` and ``len``, so
``rows.push(x)`` gets the same hoisting and ownership treatment as ``push(rows, x)``. Left as a method
call, it would be an indirect call of an unknown value to them.

Safety rules: the call must be unable to reach anything other than the list method.

- No class in the program (in any file, at any nesting depth) has a method of that name, since an
  instance's own method takes precedence.
- No field in the program may have that name: no ``.push = ...``, no ``{push: ...}`` key, and no
  string "push" anywhere (it could be used as a key, ``t["push"]``), since a table's field takes
  precedence.
- The whole program is read (ProgramFiles), because a module available only as bytecode could
  contain either.
- The call passes the expected number of arguments (``push`` one, ``pop`` none, ...). A call with the
  wrong count raises an error either way, so it is left unchanged.

Known (accepted) limits, the same as for the classes the effects analysis follows: a key built at
runtime (``"pu" + "sh"``) or a table created by a native is not detected. The ``__`` names are
reserved for the engine: a script that defines its own ``__push`` is not checked for.

**Source**: `list_methods.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/list_methods.h>`_


.. _programconstspass:

ProgramConstsPass
~~~~~~~~~~~~~~~~~

**Purpose**: Runs the whole-program analysis before any other pass rewrites the code, and records which values are built once and what it learned about each expression.

**Properties**:

* Class name: ``ProgramConstsPass``
* Runs with optimizations off: Yes

Runs first, so that the analysis and the decisions based on it see the same statements. At O3
(VmOptimizationLevel) it always analyzes; below O3, see the constexpr paragraph at the end. For the
script being compiled and every module it imports (ast::ProgramEffects):

- A top-level ``var`` that the program defines once, never reassigns, never writes into, and
  initializes from values that are the same on every run is inferred to be a const
  (VariableStatement::inferredConst).
- A statement in a sequence of consts (ast::walkConsts) that sets a constant entry of one of them,
  or that reads only values that are the same on every run and writes only into those consts,
  becomes part of the const's initialization (VariableStatement::keptFills). Later passes do not
  see it, since it runs only once.

- At O3, what the analysis found about each expression is attached to it as marks
  (ProgramEffects::Marks): a field read on something that is definitely an instance, an element
  read in a counted loop that is in range, the classes a field write may write into, and the fields
  a call may write. Later passes read these marks; a missing mark means nothing is known.

A module is compiled from its own parse of the same source that was analyzed. Decisions are applied
by statement index, and marks by the order of an expression walk. If a file's statements do not
line up, nothing is applied or marked for it.

A ``constexpr`` is a promise the compiler verifies, and the program's meaning depends on which
statements become part of its initialization. So the pass runs at every optimization level: below
O3 (``everything`` off) it scans the program for a constexpr, and only a program containing one is
analyzed, in which case it gets the same treatment as at O3. A constexpr that cannot be proven is
a compile error (ast::ConstexprProblem).

**Source**: `program_consts.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/program_consts.h>`_


.. _typeinference:

TypeInference
~~~~~~~~~~~~~

**Purpose**: Requires every ``native fun`` to be fully typed; otherwise compilation fails (typed natives design, section 3).

**Properties**:

* Class name: ``TypeInferencePass``
* Runs with optimizations off: Yes

Starting from each ``native fun``'s parameter annotations, the pass infers types through its body and
every function it calls (analysis/typer.h). It rejects anything the AOT emitter cannot translate to
C++, with an error giving the location and a fix: ambiguous or unknown types ("give it a
specifier"), closures, ``this``, indirect calls, calls to functions that cannot be compiled, natives
without a signature, recursion without a declared return type, and writes of the wrong element type
into a typed list.

The pass only checks; it does not modify the AST. Files with no ``native fun`` are skipped right away.
Imported modules run their own pass pipeline, so each module is checked separately.

**Source**: `type_inference.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/type_inference.h>`_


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

**Purpose**: Inlines calls to functions whose body is a single ``return <expression>``, substituting the arguments for the parameters.

**Properties**:

* Class name: ``FunctionInliningPass``
* Runs with optimizations off: No

.. code-block:: text

    fun statOf(character, stat) { return lookup(character, stat, 0) }
    ... statOf(character, req.stat) ...      ->      ... lookup(character, req.stat, 0) ...

This saves the call frame. Inlined code is itself inlined again (up to a few levels deep), so
chains of wrapper functions collapse.

Safety rules:

- The whole program is read once per outermost script compiled: the script plus every module it
  imports, resolved as the compiler resolves them (modules compiled during that time share the
  result). The function must be a top-level ``fun`` defined exactly once in the whole program, never
  assigned, and not shadowed by a variable or class of the same name anywhere. If any module is
  not available as source (only a .pgc), the pass is disabled for the whole program.
- Its expression contains only operators, constants, variables, field and index reads, table
  literals and calls: no assignments or other writes, no prefix/postfix operators, no ``this``, no
  nested functions. It is not recursive.
- Every argument is a constant or none. When the expression calls only natives (so no script code
  could write what it reads), an argument may also be a variable, or a chain of field reads on a
  variable if the matching parameter appears exactly once in the expression. Nothing else is
  allowed, so the number and order of the arguments' evaluations cannot change.
- Neither the function's name nor any free variable of its expression is shadowed by a local or
  parameter at the call site (it would bind to that instead of the global).
- The call passes exactly as many arguments as there are parameters.

Runs right after entity-loop lowering (which needs the loops as written) and before the other AST
passes: every call it removes is one fewer call blocking their optimizations.

**Source**: `function_inlining.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/function_inlining.h>`_


.. _nativeoverloads:

NativeOverloads
~~~~~~~~~~~~~~~

**Purpose**: Redirects a native call to one of its specialized overloads when the compiler can prove the arguments match.

**Properties**:

* Class name: ``NativeOverloadsPass``
* Runs with optimizations off: No

.. code-block:: text

    fun f() { var xs = [3, 1, 2]; xs.push(4); return sort(xs) }

becomes

.. code-block:: text

    fun f() { var xs = [3, 1, 2]; xs.push(4); return sort@0(xs) }

An overload (NativeModule::addOverload) is a specialized function for a name. It is defined as a
global under a hidden name (overloadName: "sort@0") wherever the general function's module is
loaded, including imports replayed from a .pgc. Calling the plain name never reaches the overload;
only this rewrite does. A script can still call the hidden name directly (the lexer accepts ``@``),
so the overload checks the shape of its arguments, but not the contents of lists.

Safety rules: the call can only reach the general native, and its arguments are proven to fit.

- The callee is a name that is not a local at the call site, not a ``fun`` in the program, and never
  assigned anywhere in it (ProgramView's ``defined`` and ``poisoned``; the whole program must be read,
  since a module available only as bytecode could define it).
- None of its overloads' hidden names is defined or assigned by the program (ProgramView again).
- Either the name is, when the pass runs, a VM global still holding the native installed by the
  declaration that defines the overload, and each hidden name still holds its own overload (a
  script, this one or an earlier one on the same VM, may have overwritten either:
  VM::holdsInstalledNative). Or the name is not a global yet and is exported by a native module
  the file imports at top level, with no script file of that name next to it (the import would
  pick that file first). A script calling ``sort`` without the import still fails on ``sort``, not on
  the hidden name.
- The arguments are typed by inferring the enclosing function on its own, with no parameter types
  known (ProgramTypes::typeOf(f, {})), and one of the overload's signatures accepts them as proven
  (ProgramTypes::argumentFits): no unknown types, nothing still unresolved, and every element of
  every list proven at every nesting level. A list that escaped the function (passed to a call,
  stored, or captured by a lambda) is not proven. Neither is a list that is not, at every level,
  allocated in the function (by a literal or by a call that creates one): a list coming from a
  type annotation or a parameter has a declared type, not one derived by following its writes
  (FunctionTypes::foreign). A list created from such a list (a script function's return value or
  parameter, a copy) stays foreign, and a function that reads elements of one is skipped
  (FunctionTypes::readsForeign), since what it reads could be anything.

A module compiled as part of the script is typed using only its own files' functions; every other
name the program defines or assigns is treated as unknown. Its results therefore depend only on its
sources and on which names the program owns, which is what a module cache entry is keyed by
(factsAboutIdentifiers).

Cost: nothing is typed unless a top-level ``fun`` contains a call to a native that has overloads,
and only those functions are typed. The program is read once per script, as in the other
whole-program passes, and only when the script calls such a native inside a ``fun`` or imports a
file that may.

Known (accepted) limits: only top-level `fun`s are typed. Top-level code, class methods and lambda
bodies are not, so their calls keep using the general function.

**Source**: `native_overloads.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/native_overloads.h>`_


.. _uselessstatements:

UselessStatements
~~~~~~~~~~~~~~~~~

**Purpose**: Removes statements whose value is discarded and that have no other effect.

**Properties**:

* Class name: ``UselessStatementsPass``
* Runs with optimizations off: No

.. code-block:: text

    a1 == a2;
    x;
    1;

are removed. Kept, such a statement would only evaluate its operands and discard the result; as
long as it runs no code, removing it cannot be observed. The language does not preserve errors from
a value nobody reads: ``a + 1;`` may overflow and ``-s;`` would reject a string, but once optimized
they raise no error. Only statements built from these are removed:

- literals, including none;
- a local in scope (a parameter, or a ``var`` of an enclosing block or function, read directly or as
  an upvalue);
- the operators ``==``, ``!=``, ``<`` and the other comparisons, ``+ - * / %``, negation and ``not``;
- ``and`` / ``or``, which only test their operands;
- parentheses around any of these.

A global is kept, alone or as an operand: an undefined global is most likely a misspelled name, an
error worth keeping. Calls, field and index reads (which may run metamethods), assignments and
increments/decrements are kept.

If the body of an ``if`` or a loop was such a statement, it becomes an empty block. Anonymous
functions are left unchanged.

**Source**: `useless_statements.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/useless_statements.h>`_


.. _settledconditions:

SettledConditions
~~~~~~~~~~~~~~~~~

**Purpose**: Removes condition tests already decided by an earlier ``if`` that exits.

**Properties**:

* Class name: ``SettledConditionsPass``
* Runs with optimizations off: No

.. code-block:: text

    if (table[i] == none)
    {
        table[i] = value
        return
    }

    if (table[i] != none and table[i].dist > value.dist)

The second ``if`` only runs when the first condition was false, so ``table[i] != none`` is known to be
true there, and the test becomes

.. code-block:: text

    if (table[i].dist > value.dist)

Facts are learned from an ``if`` with no else whose body always exits (return, break, continue, or
an if/else whose branches both exit): after it, its condition is false, and so is each of its ``or``
operands. ``x == none`` being false means x is not none; ``x != none`` being false means it is none.
The facts stay valid as long as the following statements are such `if`s whose conditions run no
code; any other statement discards them. In the next ``if``'s condition, a leading ``and`` operand that
a fact proves true is removed; an ``if`` whose whole condition is proven true is replaced by its then
branch.

x is a name or a (possibly nested) index read ``a[b]`` of names and literals: nothing runs between
the two reads, so they return the same value. A program that names a metamethod, or that cannot be
read whole, is skipped, since a read could then run code.

**Source**: `settled_conditions.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/settled_conditions.h>`_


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

**Purpose**: Hoists ``len(x)`` out of a loop condition so it is evaluated once, before the loop.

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

(Calls to ``len(rows)`` in the body use the hidden local too.)

x may also be a row such as ``len(table[i])``: a chain of index reads whose keys are names or numbers.

Safety rules: nothing in the loop (initializer, condition, increment, or body, but not the bodies
of functions it merely defines) can change the length of x.

- No name in x is assigned or declared in the loop.
- The condition always evaluates ``len(x)`` on its first evaluation, i.e. not only on the right side
  of an ``and`` / ``or``, where it may not run at all (``x != none and i < len(x)``).
- Every call in the loop is to a native known not to modify any table nor call back into script
  (len, lookup, toFloat, the string and math functions, ...): no script functions, no methods,
  nothing else. The callee name must not be defined as a function, variable or class anywhere in
  the program (read whole, as in FunctionInlining) and must not be shadowed by a local at the call
  site.
- push / insert / pop / removeAt and index or field writes only target a local list other than
  x's, created from a literal in this function and never escaping it (only pushed to, indexed,
  measured, iterated, compared or returned; never passed elsewhere, stored or captured), so it
  cannot alias x. A write into a row of that list is also allowed when the list exclusively owns
  its contents: it is only given fresh tables and non-table values, and none of its rows is read
  anywhere it could escape (Ownership::ownedDeep). A local that is only ever assigned rows of such a
  list counts as that list (Ownership::rowOfOwned).
- Alternatively, x is out of reach of all writes, so any list other than x may be written: x is
  itself such an owned list, which nothing else can reference, or a local that only ever holds
  non-table values (such as a string, which no write can change).
- A local only ever assigned list literals ``[...]`` is not a table, so field writes cannot affect
  its length: adding a field only lengthens a table, and writing a field on a list is a runtime
  error (FunctionScope::isList). A row, however, may be a table whatever list it comes from.

Known (accepted) limits, as for LoopInvariantHoisting: field reads and writes on class instances
run __get / __set metamethods, which could change a list, and an operator metamethod could return
a table where a number is assumed. As elsewhere in these passes, a name read before the function
declares it is assumed to refer to the local.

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

**Purpose**: Hoists a repeatedly read row ``t[k]`` out of a loop so it is read once, before the loop.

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

t is a name and k is a name or a number; deeper indexing is left to read from the hoisted row. A
read is hoisted out of the outermost loop for which it is valid. The pass runs after
LoopInvariantHoisting, which has already moved a computed key such as ``i + x`` in ``table[i + x]``
into a hidden local.

Safety rules. Only applied inside a function (a function may reach any global). As in
LengthHoisting, the whole program is read to know which natives are safe.

- No name in the read is assigned or declared in the loop.
- Nothing in the loop can store a different value at ``t[k]``: every call is to a native that
  modifies no table and calls no script code, and push / insert / pop / removeAt and index or field
  writes only target a list that cannot alias t (Ownership). A write into a row of t is allowed
  only when t exclusively owns its contents, since only then is a row of t guaranteed not to be t.
- The loop might never execute the read, so the hoisted read must not fail: only a read that
  cannot run code or raise an error is moved. A program that names a metamethod anywhere is
  skipped, since even a plain table runs ``t.__get``; a metamethod name built at runtime
  (``"__g" + "et"``) is an accepted limit. t must be a list, table or string, where an integer key
  past the end or not present reads as none. t is known to be one of these when it is a local
  created from a literal, or an unchanging local that a ``len`` call has already measured (len
  raises an error on anything else). k is known to be an integer when it is a local only ever
  assigned integers.
- Alternatively, the hidden declaration right before the loop already reads it
  (``var @len0 = len(t[k])``), so hoisting adds no new failure.

A compound assignment such as ``t[a][k] += 1`` reads ``t[a]`` only once, inside a loop or not, since
both reads use the same names back to back.

**Source**: `row_hoisting.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/row_hoisting.h>`_


.. _fieldhoisting:

FieldHoisting
~~~~~~~~~~~~~

**Purpose**: AST pass (O3): hoists repeated field reads on an instance out of a loop, so each field is read once before the loop.

**Properties**:

* Class name: ``FieldHoistingPass``
* Runs with optimizations off: No

.. code-block:: text

    for (var j = 0; j < @len1; j++)
    {
        const p1 = points[i]
        res += p1.x * p1.y
    }

becomes

.. code-block:: text

    {
        var @row0 = points[i]
        var @field0 = @row0.x
        var @field1 = @row0.y
        for (var j = 0; j < @len1; j++)
        {
            res += @field0 * @field1
        }
    }

It relies on the marks the whole-program analysis attaches to the AST (ProgramConstsPass at O3);
below O3 there are no marks and the pass does nothing. Loops are processed one at a time, outermost
first. A field read ``x.f`` is hoisted when all of the following hold:

- Its Get is marked as definitely reading from an instance of known classes (instanceClasses). A
  field read on an instance cannot fail (a missing field reads as none), so reading it before the
  loop behaves the same as reading it inside.
- x holds the same value throughout the loop: it is a local that neither the loop nor any nested
  function of the enclosing function assigns (a closure called in the loop could). Alternatively,
  x is a local declared once in the loop and never assigned, initialized from ``t[k]`` (with t and k
  locals of the first kind) or from another such local. ``t[k]`` is then hoisted too. That requires
  the read to be safe: it is marked in range (IndexGet::inRange) or it is an integer-keyed read of a
  list (RowHoisting's rule), neither of which can fail. It also requires that nothing in the loop
  writes an element: no index write into a table or list with a possibly-integer key, and no call
  that may write a table's elements.
- Nothing in the loop writes field f on those classes. A blocking write is a field or index write
  marked with one of those classes (an index write whose key is not a constant string counts as
  writing every field), or a call whose marked writes include one. An unmarked write may write
  anything, as may code the analysis does not follow (a dprint, a class defined below the top
  level, ``this`` outside a method), so a loop containing either is skipped. Code copied in by
  FunctionInlining carries no marks: its reads are not hoisted and its writes count as writing
  anything.
- The program does not name a metamethod anywhere (same rule as RowHoisting).

Once its row has been hoisted, the original declaration (now ``const p1 = @row0``) is removed if
nothing after it in its block reads or assigns the name, nested functions included, and it has no
type annotation requiring a conversion. Removing it is safe because reading a local cannot fail.

The hidden declarations are placed right before the loop: in the block another pass already
created for its own hidden locals, or otherwise in a new block.

**Source**: `field_hoisting.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/field_hoisting.h>`_


.. _fieldreuse:

FieldReuse
~~~~~~~~~~

**Purpose**: AST pass (O3): when a block reads the same field of a local more than once and nothing in between can change it, the field is read once into a hidden local.

**Properties**:

* Class name: ``FieldReusePass``
* Runs with optimizations off: No

.. code-block:: text

    const dx = p2.x - @field0
    const dy = p2.y - @field1
    const x3 = p2.x - dy
    const y3 = p2.y + dx

becomes

.. code-block:: text

    var @field2 = p2.x
    const dx = @field2 - @field0
    var @field3 = p2.y
    const dy = @field3 - @field1
    const x3 = @field2 - dy
    const y3 = @field3 + dx

Blocks are processed one at a time, statement by statement, tracking which cached reads are still
valid. A candidate is ``x.f`` where x is a local of the function (at top level, a block-local; never a
global, since any function could change a global) and no nested function assigns x. Only fields of
a plain name are candidates: ``p.x.y`` deliberately never starts one.

- The whole-program analysis has marked the first read as definitely on an instance (of a class, or
  a table created by a literal). A component proxy may create a new table on every read or run code
  on a write, and only the analysis can tell it apart. Below O3 nothing is marked and the pass does
  nothing.
- The first read is the first thing its statement evaluates, or is preceded only by literals and
  names that cannot fail (a visible local, or at top level a global defined by an earlier top-level
  statement; inside a function, no globals: ast::firstOperand). The hidden declaration goes right
  before that statement, so a read that raises an error still raises it at the same point. A read
  on the right side of ``and`` / ``or`` cannot be a first read, because it may not run.
- Later reads use the hidden local, including reads inside a branch or loop of a later statement
  (the first read has already run), as long as no statement from the first one onward (the first
  included) could change the field. These invalidate it: an assignment or redeclaration of x; code
  the analysis does not follow (a dprint, a class, an import, ``this`` outside a method); a write that
  may reach field f of x, judged by class from the marks as in FieldHoisting. An unmarked write or
  call may write anything: a write into an object the analysis knows nothing about (such as a
  component proxy) runs a setter that may send an event handled immediately, and its listeners may
  write anything they can reach.
- Only fields read at least twice are rewritten; a single read is left as is.
- A program that names a metamethod anywhere is skipped, as in RowHoisting, since a field read
  could then run code.

**Source**: `field_reuse.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/field_reuse.h>`_


.. _runonce:

RunOnce
~~~~~~~

**Purpose**: Top-level code that would do the same work on every run of a script on a VM runs only on the first run.

**Properties**:

* Class name: ``RunOncePass``
* Runs with optimizations off: No

A rule script runs in full on every call, and so do the modules it imports. Without this pass,
its top-level ``fun`` definitions created a new closure each time, and the code filling its ``const``
tables wrote the same entries again. Like a ``const`` initializer (VariableStatement::isConst), these
now run on the script's first run on a VM and are kept for later runs (OP_Global_Missing;
reloading the script on the VM runs them again, VM::forgetKeptConsts):

- A top-level ``fun`` that is defined once in the whole program and never assigned (no assignment,
  variable or class with its name anywhere: ast::ProgramView) is marked
  FunctionStatement::keptOnce.
- The statements right after a top-level ``const t = ...`` that set an entry of it to a constant
  (``t["key"] = "value"``, ``t.key = 3``) become part of its initializer
  (VariableStatement::keptFills): nothing runs between them, so nothing could observe the table
  half-filled. Function definitions and other consts built from constant data may appear in
  between; any other statement ends the sequence of fills.

The whole program is read once per outermost script compiled, and modules compiled during that
time share the result (as in FunctionInlining). The consts are walked by ast::walkConsts. Only one
walk decides the fills: when the whole-program analysis is on, ProgramConstsPass walks them first
with everything it knows, and this pass is constructed with ``fills`` off so it only marks functions.

**Source**: `run_once.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/run_once.h>`_


.. _astsurvey:

AstSurvey
~~~~~~~~~

**Purpose**: AST "pass" that reports optimization opportunities for other passes without changing the program.

**Properties**:

* Class name: ``AstSurveyPass``
* Runs with optimizations off: No

Enabled by setting the environment variable PG_AST_SURVEY=<file>; EntitySystem::setupVm then adds
the pass. Every script compiled by the AST front-end appends a report to that file listing:

  - functions whose body is a single ``return <expression>``, with how often the file calls each
    of them (inlining candidates: ``fun has(t, k) { return contain(t, k) }``);
  - the most-called functions, by name;
  - loops whose condition calls ``len(x)`` while the body never modifies x (no assignment to x, and
    no push / insert / removeAt / pop on it): the length could be read once before the loop;
  - field reads repeated in a single loop body on a variable the body never assigns (e.g.
    ``a.requires`` read four times): candidates for caching in a hidden local;
  - how many loops contain a call (the loop-invariant hoisting pass skips those).

Read-only: it never transforms the statements and always returns false.

**Source**: `ast_survey.h <https://github.com/Gallasko/ColumbaEngine/blob/main/src/Engine/Compiler/ast/pass/ast_survey.h>`_


Source Code
-----------

All AST passes are located in `src/Engine/Compiler/ast/pass/ <https://github.com/Gallasko/ColumbaEngine/tree/main/src/Engine/Compiler/ast/pass>`_
