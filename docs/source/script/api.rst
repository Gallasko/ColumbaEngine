Script Language API Reference
==============================

This document provides a comprehensive reference for the PgEngine script language (PgScript) syntax and built-in
functionality. The functions of the native modules and the fields of the components are listed on their own pages,
generated from the C++: :doc:`modules_reference` and :doc:`components_reference`.

Lexical Structure
-----------------

Comments
~~~~~~~~

Single-line comments start with ``//``::

    // This is a comment
    var x = 5;  // Comment after code

Block comments (``/* ... */``) are not supported. A ``//`` inside a string is part of the string.

Statements and Lines
~~~~~~~~~~~~~~~~~~~~

A statement ends at a ``;`` or at the end of its line, so semicolons are optional::

    var a = 1
    var b = 2; var c = 3

An expression can go on over several lines when the line ends with something that needs more: a binary operator,
an ``and``/``or``, a ``,`` or an opening bracket::

    var total = price * count +
        shipping

    var ok = total > 0 and
        total < 100

    var list = [
        1,
        2,
    ]

A line cannot start with an operator to go on with the line above. ``+``, ``*``, ``and``, ``.`` and the like at
the start of a line are a parse error, and a line starting with ``-`` is read as a new statement (``-shipping``,
whose value is dropped), so the line above silently loses it::

    var total = price
        - discount        // a statement of its own: total is price

The same goes for declarations: a ``fun``, a method or a ``class`` ends with its line. Two methods on one line, or
a class written on one line, do not parse. Inside ``if (...) a; else b`` written on one line, the ``;`` before
``else`` is needed.

Identifiers
~~~~~~~~~~~

Identifiers must start with a letter or underscore, followed by letters, digits, or underscores::

    var myVariable;
    var _private;
    var counter123;

Names starting with ``__`` are used by the language itself (``__next``, ``__iter``, ``__get``, ``__set``, and the
VM's own ``__push``, ``__Table``...): avoid them for your own names.

Keywords
~~~~~~~~

Reserved keywords::

    and       as        break     class     const
    constexpr continue  else      false     for
    from      fun       if        import    native
    none      not       or        return    this
    true      var       while     __dprint

A keyword cannot be a variable name nor a bare table key (``{from: 1}`` does not parse, ``{"from": 1}`` does).
``init`` and ``in`` are not keywords: ``init`` is only the name of a class's constructor method, and for-in loops
are written with ``:``.

Data Types
----------

``typeOf(value)`` (``import "algorithm"``) gives a value's type as a string:

.. list-table::
   :header-rows: 1
   :widths: 30 30

   * - Value
     - ``typeOf``
   * - ``42``
     - ``"int"``
   * - ``3.14``
     - ``"double"``
   * - ``"text"``
     - ``"string"``
   * - ``true``
     - ``"bool"``
   * - ``none``
     - ``"none"``
   * - ``[1, 2]``
     - ``"array"``
   * - ``{a: 1}``, ``[a: 1]``, a class instance
     - ``"table"``
   * - a class
     - ``"class"``
   * - a script function, a lambda
     - ``"closure"``
   * - ``obj.method`` read without a call
     - ``"bound_method"``
   * - a native function (``print``)
     - ``"native_function"``

Number
~~~~~~

Numbers are integers or floats (64-bit doubles)::

    var integer = 42;
    var negative = -10;
    var float = 3.14;
    var whole = 2.0;     // a float
    var big = 1e6;       // a float, 1000000

* An integer is 47-bit signed: from -70368744177664 to 70368744177663. A result past that range is a runtime
  error ("Integer overflow"), not a wrap. An integer **literal** must fit 32 bits; write a larger constant as a
  computation or with ``toInt("...")``.
* A float literal needs digits before its point: ``0.5``, not ``.5``. ``5.`` is a float.
* Exponent notation is limited: ``1e6`` reads as a float, but ``1.5e10`` does not parse and ``2e-3`` is read
  as the name ``2e`` followed by ``- 3``. Write such values as a computation (``15 * 1000000000.0``,
  ``2 / 1000.0``).

**Operations:**

* Arithmetic: ``+``, ``-``, ``*``, ``/``, ``%``
* Comparison: ``==``, ``!=``, ``<``, ``>``, ``<=``, ``>=``
* Unary: ``-x`` (negation)

``/`` between two integers is integer division, truncated toward zero: ``7 / 2`` is ``3`` and ``-7 / 2`` is ``-3``.
If either side is a float, the result is a float: ``7 / 2.0`` is ``3.5``. Use ``toFloat`` (``import "algorithm"``)
to divide two integer variables as floats. ``%`` keeps the sign of the left side (``-7 % 3`` is ``-1``) and works on
floats (``7.5 % 2`` is ``1.5``). Dividing by zero, integer or float, is a runtime error.

An integer and a float mix freely (``1 + 0.5`` is ``1.5``, ``1 == 1.0`` is true).

String
~~~~~~

Strings are enclosed in double quotes. Single quotes are not strings::

    var str = "hello";
    var empty = "";
    var multiWord = "hello world";

A string literal ends on the line it starts on: use ``\n`` for a newline in it.

**Operations:**

* Concatenation: ``"hello" + " " + "world"``. Both sides must be strings: ``"n = " + 5`` is a runtime error, use
  ``"n = " + toString(5)`` (``import "string"``).
* Indexing: ``str[0]`` (zero-based) gives a one-character string.
* Negative indexing: ``str[-1]`` is the last character, ``str[-len]`` the first.
* An index out of bounds, on either side, gives ``none``: ``"abc"[3]`` and ``"abc"[-4]`` are ``none``.
* Length: ``str.len()``, with no import. ``len(str)`` and ``strlen(str)`` do the same through the ``algorithm``
  and ``string`` modules.
* Comparison: ``==`` and ``!=`` compare the text. ``<``, ``>``, ``<=`` and ``>=`` do not take strings: they are a
  runtime error.
* A string cannot be looped over with ``for (var c : str)``: loop over its indices.

Strings are **immutable**: ``str[0] = "x"`` is a runtime error ("Strings cannot be changed"). To build or edit a
string piece by piece, keep a list of strings and join it::

    import "string"

    var chars = []
    var s = "abc"

    for (var i = 0; i < s.len(); i++)
    {
        chars.push(s[i])
    }

    chars[0] = "X"
    print(join(chars, ""))  // Xbc

The ``string`` module has the rest: ``split``, ``substring``, ``replace``, ``indexOf``, ``trim``... (see
:doc:`modules_reference`).

**Escape sequences:**

* ``\n`` - newline
* ``\t`` - tab
* ``\r`` - carriage return
* ``\"`` - double quote
* ``\\`` - backslash

Any other character after a ``\`` is kept as written, backslash included.

Boolean
~~~~~~~

Boolean literals::

    var isTrue = true;
    var isFalse = false;

**Operations:**

* Logical: ``and``, ``or``, ``not``
* Comparison: ``==``, ``!=``

None
~~~~

``none`` is the value of nothing. A function that returns no value gives ``none``, and so does reading a missing
key or field (``t.missing``, ``t["missing"]``) or a list or string index out of bounds. ``none`` is equal only to
itself (``none == false`` and ``none == 0`` are false)::

    var found = table["key"];

    if (found == none)
    {
        print("no key");
    }

Truthiness
~~~~~~~~~~

In a condition (``if``, ``while``, ``and``, ``or``):

* ``false``, ``none``, the integer ``0`` and the float ``0.0`` are falsy
* All other values are truthy, including ``""``, ``[]`` and ``{}``

``not`` (``!``) is stricter: it takes only a boolean or ``none``. ``not 0`` or ``not "text"`` is a runtime error.

List
~~~~

A list (``typeOf`` gives ``"array"``) is written with square brackets and values only::

    var numbers = [1, 2, 3, 4, 5];
    print(numbers[0]);   // 1
    print(numbers[-1]);  // 5, negative indices count from the end
    print(numbers[9]);   // none, out of bounds

    var empty = [];
    var grid = [[1, 2], [3, 4]];
    print(grid[1][0]);   // 3

A list index must be an integer. Writing ``list[i] = v`` takes an index inside the list (negative ones too) or
``i == list.len()``, which appends; writing further past the end is a runtime error. A trailing comma is allowed.

**List methods** need no import:

.. list-table::
   :header-rows: 1
   :widths: 30 50

   * - Method
     - Does
   * - ``list.push(value)``
     - Appends ``value``; returns the list
   * - ``list.pop()``
     - Removes and returns the last element; a runtime error on an empty list
   * - ``list.insert(index, value)``
     - Inserts ``value`` before ``index`` (``index == list.len()`` appends); returns the list
   * - ``list.removeAt(index)``
     - Removes and returns the element at ``index``
   * - ``list.len()``
     - Number of elements

``import "algorithm"`` gives the same as functions (``push(list, v)``, ``pop(list)``, ``len(list)``...) along
with ``sort``, ``copy``, ``deepCopy`` and more (see :doc:`modules_reference`). The methods are for lists only:
``table.push(x)`` is a runtime error.

Table
~~~~~

A table (``typeOf`` gives ``"table"``) maps keys to values. A key is a name (string) or an integer. Write one with
braces, or with square brackets when at least one entry has a key::

    var person = {name: "Alice", age: 30};
    var same = [name: "Alice", age: 30];
    var empty = {};

    print(person["name"]);  // Alice
    print(person.age);      // 30, a name key reads as a field too

**Keys in a literal** can be:

* a bare name, which is the key's text, never a variable: ``{key: 1}`` has the key ``"key"``
* a quoted string: ``{"two words": 1, "from": 2}``
* a non-negative integer literal: ``{1: "one", 2: "two"}``

A computed key (``{(name): 1}``, ``{-1: x}``, ``{1 + 1: x}``) does not compile: set it after
(``t[name] = 1``).

An entry without a key takes its position in the literal as an integer key. Each entry counts, keyed or not::

    var mixed = [10, name: "Bob", 20, age: 25];
    print(mixed[0]);       // 10
    print(mixed["name"]);  // Bob
    print(mixed[2]);       // 20 (the third entry)
    print(mixed[1]);       // none

    var braces = {10, 20};  // a table with the keys 0 and 1, not a list

**Integer keys and name keys are different keys**: ``t[5]`` and ``t["5"]`` are two entries.

**Modification:**

::

    var table = {a: 1, b: 2};
    table["a"] = 10;           // Modify existing
    table.c = 3;               // Add a new key
    table[0] = 100;            // Add an integer key

A missing key reads as ``none``. ``t[k] = none`` keeps the key (with ``none`` as its value): a table has no key
removal. ``table.len()`` (no import) gives the number of entries, unless the table has a field named ``len``.

Tables, lists and instances are passed by reference: a function that changes a table it was given changes the
caller's. ``==`` on them compares identity, not content (``[1] == [1]`` is false).

Variables
---------

Declaration and Assignment
~~~~~~~~~~~~~~~~~~~~~~~~~~

Variables are declared with ``var``::

    var x;              // Declared without a value: the integer 0
    var y = 10;         // Declared and initialized
    var name = "Alice"; // String variable

Assignment::

    x = 5;              // Assign value
    y = x + 10;         // Expression assignment

An assignment is an expression whose value is the value assigned: ``var a = b = 3`` sets both.

Declaring a name again with ``var`` in the same scope is no error: it replaces the first. Reading a global that
was never declared is a runtime error ("Undefined global variable").

**Compound assignment:**

::

    x += 5;   // Equivalent to: x = x + 5
    x -= 3;   // Equivalent to: x = x - 3
    x *= 2;   // Equivalent to: x = x * 2
    x /= 4;   // Equivalent to: x = x / 4 (integer division on two integers)
    x %= 3;   // Equivalent to: x = x % 3

They work on fields and indices too: ``player.score += 10``, ``counts[key] -= 1``.

**Increment and decrement:**

::

    ++x;      // Pre-increment: increment then return
    x++;      // Post-increment: return then increment
    --x;      // Pre-decrement
    x--;      // Post-decrement

    this.count++;   // fields and indices too
    --t[key];

Scope
~~~~~

Variables have lexical scope:

* **Global scope**: Declared at the top level
* **Local scope**: Declared inside functions or blocks
* **Block scope**: Variables declared in ``if``, ``for``, ``while`` blocks, or in a bare ``{ }`` block

Example::

    var global = "global";

    fun test()
    {
        var local = "local";

        if (true)
        {
            var block = "block";
            print(global);  // Accessible
            print(local);   // Accessible
            print(block);   // Accessible
        }
        // print(block);  // Error: not accessible
    }

A function may use a global declared below it, as long as the global exists when the function is called.

Constants (const)
~~~~~~~~~~~~~~~~~

``const`` declares a value that a script keeps across its runs::

    const SPEED = 120
    const NAMES = ["north", "east", "south", "west"]

At the top level of a script, the value is made on the script's first run on a VM; later runs of the same script on
that VM keep it instead of making it again. That saves rebuilding large tables each time an engine system runs its
script. A ``const`` needs a value. Inside a function or a block, ``const`` is a plain ``var``.

Nothing stops a script from assigning a ``const`` or writing into a ``const`` table: it is a hint, not a lock. Do
not make a table ``const`` when the script writes into it (or pushes into it) on each run, as the writes would pile
up from run to run.

Tables Built Once (constexpr)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

A ``constexpr`` is a ``const`` that the compiler proves. It is built on the first run of a VM and kept, and the
statements right after it that only build it are part of it::

    import "algorithm"

    constexpr squares = []

    for (var i = 0; i < 4; i++)
    {
        push(squares, i * i)
    }

The script does not compile, with an error naming the line, unless:

* all it is made of is the same on every run: no value the host gives the script, and no ``var`` that changes;
* nothing but what builds it writes it, through any other name, in any file of the program.

It stands at the top level of a script and needs the whole program to be readable: a class with ``__get``,
``__set``, ``__iter`` or ``__next``, a ``return`` at a file's top level, an import below a file's top level or a
module that exists only as a ``.pgc`` refuse it. To change a row, change a copy: ``deepCopy(table)`` shares nothing
with it. See :doc:`overview` for the full rules.

Type Specifiers
~~~~~~~~~~~~~~~

A ``var``, a ``const``, a function's parameters and its return value can be given a type after a ``:``::

    fun half(x: float): float
    {
        return x / 2
    }

    var count: int = 2.9      // 2: a float converts to an int by truncating
    var speed: float          // 0.0
    var names: [string] = []
    var scores: {int} = {}
    var label: string? = none

The types are ``int``, ``float``, ``bool``, ``string``, ``any``, ``[T]`` (a list of ``T``), ``{T}`` (a table of
``T`` values) and ``T?`` (a ``T`` or ``none``). A value converts where it enters the specified place: at the
function's entry, at each assignment to the variable, and at ``return``.

* An integer converts to a float exactly; a float converts to an integer by truncating.
* Anything else that is not already of the type is a runtime error naming the line: a string to a number, a
  number to a bool, ``none`` to a type without ``?``.
* A list or table converts in place: ``[1, 2]`` given as ``[float]`` becomes ``[1.0, 2.0]``, in the caller's list
  too.
* A specified ``var`` without a value is allowed for ``int``, ``float`` and ``any`` only.

Code without specifiers works as before; a specifier is never required, except on a ``native fun``.

``native fun``
^^^^^^^^^^^^^^

``native`` before a top-level ``fun`` marks it for ahead-of-time compilation to C++ when the script is exported
(``PgCompilerBootstrap --export``, ``columba --export``, ``columba --export-web``). Every parameter needs a type::

    native fun pulse(t: float): float
    {
        var cycle = t * 0.5

        while (cycle >= 1.0)
        {
            cycle = cycle - 1.0
        }

        return cycle
    }

Run by the interpreter, a ``native fun`` is an ordinary function. The build refuses a ``native fun`` it cannot
type fully (a closure, a class, a call of a function value, an untyped global...), naming the line and the reason.

Operators
---------

Arithmetic Operators
~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 15 40 25

   * - Operator
     - Description
     - Example
   * - ``+``
     - Addition, or concatenation of two strings
     - ``5 + 3``
   * - ``-``
     - Subtraction
     - ``5 - 3``
   * - ``*``
     - Multiplication
     - ``5 * 3``
   * - ``/``
     - Division (integer division on two integers)
     - ``10 / 2``
   * - ``%``
     - Modulo
     - ``10 % 3``
   * - ``-``
     - Unary negation
     - ``-x``

There is no power operator: ``^`` is not an operator (``pow`` is in the ``math`` module).

Comparison Operators
~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 15 40 25

   * - Operator
     - Description
     - Example
   * - ``==``
     - Equal to
     - ``x == 5``
   * - ``!=``
     - Not equal to
     - ``x != 5``
   * - ``<``
     - Less than
     - ``x < 5``
   * - ``>``
     - Greater than
     - ``x > 5``
   * - ``<=``
     - Less than or equal
     - ``x <= 5``
   * - ``>=``
     - Greater or equal
     - ``x >= 5``

``<``, ``>``, ``<=`` and ``>=`` take numbers only. ``==`` and ``!=`` take any two values: values of different types
are not equal (``1 == "1"`` is false), strings compare by text, and lists, tables and instances by identity.
Comparisons do not chain: ``a < b < c`` compares a boolean with ``c``, a runtime error.

Logical Operators
~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 15 15 40 30

   * - Operator
     - Also written
     - Description
     - Example
   * - ``and``
     - ``&&``
     - Logical AND
     - ``x > 0 and y > 0``
   * - ``or``
     - ``||``
     - Logical OR
     - ``x == 0 or y == 0``
   * - ``not``
     - ``!``
     - Logical NOT
     - ``not done``

``and`` and ``or`` use short-circuit evaluation and give one of their operands, not a boolean: ``a or b`` is ``a``
when ``a`` is truthy, else ``b``; ``a and b`` is ``a`` when ``a`` is falsy, else ``b``. So ``name or "default"``
gives a fallback for ``none``. ``not`` takes a boolean or ``none`` only (see Truthiness).

Operator Precedence
~~~~~~~~~~~~~~~~~~~

From highest to lowest precedence:

1. Calls, field access, indexing, postfix ``++`` and ``--``: ``f()``, ``a.b``, ``a[i]``, ``x++``
2. Unary: ``-``, ``not``, ``!``, prefix ``++`` and ``--``
3. Multiplicative: ``*``, ``/``, ``%``
4. Additive: ``+``, ``-``
5. Comparison: ``<``, ``>``, ``<=``, ``>=``
6. Equality: ``==``, ``!=``
7. Logical AND: ``and``
8. Logical OR: ``or``
9. Assignment: ``=``, ``+=``, ``-=``, ``*=``, ``/=``, ``%=`` (right to left)

Parentheses group as usual. Since ``not`` binds tighter than ``==``, ``not a == b`` is ``(not a) == b``: write
``not (a == b)`` or ``a != b``.

Control Flow
------------

The condition of ``if``, ``while`` and ``for`` goes in parentheses. The body is a block in braces or a single
statement.

If Statement
~~~~~~~~~~~~

**Basic if:**

::

    if (condition)
    {
        // code
    }

**If-else:**

::

    if (condition)
    {
        // code when true
    }
    else
    {
        // code when false
    }

**If-else if-else chain:**

::

    if (condition1)
    {
        // code
    }
    else if (condition2)
    {
        // code
    }
    else if (condition3)
    {
        // code
    }
    else
    {
        // default code
    }

Single statements::

    if (n == 1) print("one");
    else print("other");

While Loop
~~~~~~~~~~

::

    while (condition)
    {
        // code
        // remember to modify condition to avoid infinite loop
    }

Example::

    var i = 0;
    while (i < 5)
    {
        print(i);
        i = i + 1;
    }

For Loop
~~~~~~~~

**Traditional for loop:**

::

    for (initialization; condition; increment)
    {
        // code
    }

Example::

    for (var i = 0; i < 5; i++)
    {
        print(i);
    }

Each part may be left out: ``for (;;)`` loops until a ``break``.

**For-in loop:**

::

    for (var name : collection)
    {
        // code
    }

Over a **list**, the variable takes each value in order::

    var numbers = [1, 2, 3, 4, 5];
    for (var value : numbers)
    {
        print(value);
    }

Over a **table**, the variable takes each key. Integer keys come first, in ascending order, then the name keys::

    var person = {name: "Alice", age: 30};

    // To access the keys
    for (var key : person)
    {
        print(key);  // Prints: name, age
    }

    // To access the values
    for (var key : person)
    {
        print(person[key]);  // Prints: Alice, 30
    }

Name keys have come out in the order they were added so far, but nothing promises it: when the order matters, use
integer keys or a list. A string cannot be looped over this way.

Break and Continue
~~~~~~~~~~~~~~~~~~

``break`` leaves the innermost loop; ``continue`` goes to its next turn (in a ``for``, the increment runs first).
Both work in ``while``, ``for`` and for-in loops::

    for (var i = 0; i < 10; i++)
    {
        if (i == 2) continue;
        if (i == 5) break;
        print(i);  // Prints: 0, 1, 3, 4
    }

Iterating over a class
~~~~~~~~~~~~~~~~~~~~~~

An instance of a class with a ``__next()`` method is an **iterator**: the loop calls
``__next()`` before each turn and takes what it returns, until it returns ``none``.
A value that is falsy but not ``none`` (``0``, ``false``) does not end the loop,
so an iterator cannot give ``none`` as a value::

    class Countdown
    {
        init(n)
        {
            this.n = n;
        }

        __next()
        {
            if (this.n == 0)
                return none;
            this.n = this.n - 1;
            return this.n + 1;
        }
    }

    for (var v : Countdown(3))
    {
        print(v);  // Prints: 3, 2, 1
    }

An iterator is used up by the loop: a second loop over the same instance does nothing.

An instance of a class with a ``__iter()`` method is **iterable**: the loop calls ``__iter()``
once, when it starts, and loops over what it returns, which can be an iterator, a list or a
table. Returning a new iterator from ``__iter()`` lets the same object be looped over again::

    class Bag
    {
        init()
        {
            this.items = [];
        }

        add(v)
        {
            this.items.push(v);
        }

        __iter()
        {
            return this.items;
        }
    }

When a class has both, ``__iter()`` is called first; an iterator can return ``this`` from it.
Only methods of the class count: a plain table with a ``__next`` field is still looped over
by its keys.

Functions
---------

Function Declaration
~~~~~~~~~~~~~~~~~~~~

::

    fun functionName(param1, param2, ...)
    {
        // function body
        return value;  // optional
    }

Example::

    fun add(a, b)
    {
        return a + b;
    }

    var result = add(5, 3);
    print(result);  // 8

* A function without a ``return``, or with a bare ``return;``, returns ``none``.
* A call must pass exactly as many arguments as the function has parameters: more or fewer is a runtime error.
  There are no default parameter values.
* The body may be a single statement: ``fun square(x) return x * x;``
* Declaring a second function of the same name replaces the first, for every caller, without an error.

First-Class Functions
~~~~~~~~~~~~~~~~~~~~~

Functions can be assigned to variables and passed as arguments::

    fun greet(name)
    {
        return "Hello, " + name;
    }

    var greeter = greet;
    print(greeter("World"));  // Hello, World

Anonymous Functions
~~~~~~~~~~~~~~~~~~~

Functions can be defined without a name, anywhere an expression goes::

    var square = fun(x)
    {
        return x * x;
    };

    fun apply(f, v)
    {
        return f(v);
    }

    print(apply(fun(x) { return x + 1; }, 3));  // 4

Closures
~~~~~~~~

Functions can capture variables from their enclosing scope, and read and write them::

    fun makeCounter()
    {
        var count = 0;

        fun increment()
        {
            count = count + 1;
            return count;
        }

        return increment;
    }

    var counter = makeCounter();
    print(counter());  // 1
    print(counter());  // 2
    print(counter());  // 3

Nested closures::

    fun outer()
    {
        var a = 1;
        fun middle()
        {
            var b = 2;
            fun inner()
            {
                return a + b;  // Captures both a and b
            }
            return inner;
        }
        return middle;
    }

    var mid = outer();
    var inn = mid();
    print(inn());  // 3

Classes
-------

Class Declaration
~~~~~~~~~~~~~~~~~

::

    class ClassName
    {
        init(param1, param2)
        {
            this.property1 = param1;
            this.property2 = param2;
        }

        methodName()
        {
            // method body
        }
    }

A class body holds methods only, each ending its line. There is no inheritance. ``this`` outside a class is a
compile error.

Constructor
~~~~~~~~~~~

The ``init`` method is the constructor, called when creating instances::

    class Point
    {
        init(x, y)
        {
            this.x = x;
            this.y = y;
        }
    }

    var point = Point(10, 20);

A class without ``init`` is created with no arguments.

Instance Creation
~~~~~~~~~~~~~~~~~

Create instances by calling the class as a function::

    var instance = ClassName(arg1, arg2);

An instance is a table (``typeOf`` gives ``"table"``): its fields can also be read and written with ``[]``.

Instance Methods
~~~~~~~~~~~~~~~~

Methods defined in a class have access to ``this``::

    class Rectangle
    {
        init(width, height)
        {
            this.width = width;
            this.height = height;
        }

        area()
        {
            return this.width * this.height;
        }

        perimeter()
        {
            return 2 * (this.width + this.height);
        }
    }

    var rect = Rectangle(5, 10);
    print(rect.area());       // 50
    print(rect.perimeter());  // 30

Properties
~~~~~~~~~~

Access and modify properties using dot notation::

    class Person
    {
        init(name, age)
        {
            this.name = name;
            this.age = age;
        }
    }

    var person = Person("Alice", 30);
    print(person.name);  // Alice

    person.age = 31;        // Modify property
    person.city = "NYC";    // Add new property
    print(person.email);    // none: a missing property reads as none

A field of the same name as a method hides the method.

Method Binding
~~~~~~~~~~~~~~

Methods maintain their binding to the instance::

    class Counter
    {
        init()
        {
            this.count = 0;
        }

        increment()
        {
            this.count = this.count + 1;
        }
    }

    var counter = Counter();
    var incr = counter.increment;
    incr();  // Still bound to counter instance

Property Metamethods
~~~~~~~~~~~~~~~~~~~~

A class can catch reads and writes of its instances' properties:

* ``__get(name)`` is called for a read of a property (``obj.name`` or ``obj["name"]``) the instance does not
  have; what it returns is the value read.
* ``__set(name, value)`` is called for every write to a property from outside the class's own methods, in place
  of the write: store the value yourself if it should be kept. Writes inside the class's methods, and writes to
  names starting with ``__``, are plain writes.

::

    class Defaults
    {
        init()
        {
            this.known = 1;
        }

        __get(name)
        {
            return 0;
        }
    }

    var d = Defaults();
    print(d.known);    // 1
    print(d.unknown);  // 0

Module System
-------------

Import Statement
~~~~~~~~~~~~~~~~

Import modules using the ``import`` keyword::

    import "module_path"

Example::

    import "utils/helper"           // utils/helper.pg
    import "string", "algorithm"    // several at once
    import "math" as m              // a native module's functions in a table: m.abs(-2)

An import names a script file (the ``.pg`` extension is optional) or a native module. A file is looked for first;
when there is none, the name is taken as a native module, and a name that is neither is a compile error.

* **Where files are found:** from the folder of the script being run, not the folder of the file holding the
  import, nor the working directory. A module in ``lib/`` that imports a sibling ``lib/other.pg`` writes
  ``import "lib/other"``.
* **Compiled modules:** a ``.pgc`` next to the ``.pg`` (``helper.pgc``) is loaded instead of the source, without
  checking which is newer, so a stale ``.pgc`` hides edits to the ``.pg``.
* **Running:** an imported file's top level runs where the import stands, in the same globals. Importing a file a
  second time runs it again, resetting the globals it declares.
* ``import "x" as name`` takes native modules only: the module's functions go into the table ``name`` and not into
  the globals.
* An import may stand inside a function.

Native Modules
~~~~~~~~~~~~~~

The engine's native modules (``math``, ``string``, ``algorithm``, ``file``, ``ecs``, ``ui``...), each with
the functions it gives and their prototypes, are listed in :doc:`modules_reference`, generated from the C++
that registers them. What a script reads and writes on a component is in :doc:`components_reference`.

Creating Custom Modules
~~~~~~~~~~~~~~~~~~~~~~~~

Create a ``.pg`` file with functions and variables::

    // mymodule.pg
    fun helper(x)
    {
        return x * 2;
    }

    var constant = 42;

Import and use in another script::

    import "mymodule"

    var result = helper(5);    // 10
    print(constant);        // 42

Built-in Functions
------------------

The functions a script calls without an import (``print``, ``logInfo``, ``debugTable``...), and those of the
command-line tools (``getArg``...), are listed under "Globals" in :doc:`modules_reference`. The list methods
(``push``, ``pop``, ``insert``, ``removeAt``, ``len``) need no import either: see `List`_.

print()
~~~~~~~

Print values for debugging::

    print(value, ...)

``print`` takes any number of values and writes them on one line, separated by spaces. Numbers, strings, booleans
and ``none`` are written as they are; a list is written ``<vector>``, a table or instance ``<instance>``, a function
``<closure>``. Use ``toString`` (``import "string"``) to put a number into a string, and ``debugTable`` to see a
table's contents.

Example::

    print(42);
    print("Hello");
    print("x =", 3, "done:", true);  // x = 3 done: true

__dprint
~~~~~~~~

``__dprint(expression)`` is a statement, not a function, that writes one value. Tests and development scripts use
it.

Best Practices
--------------

Naming Conventions
~~~~~~~~~~~~~~~~~~

* Use camelCase for variable and function names: ``myVariable``, ``calculateTotal()``
* Use PascalCase for class names: ``MyClass``, ``CoffeeMaker``
* Prefix internal/helper functions with underscore: ``_helperFunction()``
* Leave names starting with ``__`` to the language

Code Organization
~~~~~~~~~~~~~~~~~

* Group related functions into modules
* Keep functions small and focused
* Use meaningful variable and function names
* Add comments for complex logic

Performance Tips
~~~~~~~~~~~~~~~~

* Compile scripts to ``.pgc`` bytecode for faster loading
* Make large tables that never change ``const`` (or ``constexpr``) so they are built once
* Minimize global variables
* Use local variables when possible
* Avoid deep closure chains in hot paths

Error Handling
~~~~~~~~~~~~~~

* Check for ``none`` values before use: a missing key, field or index reads as ``none``
* Validate function arguments
* Use defensive programming techniques

Example Programs
----------------

Fibonacci Sequence
~~~~~~~~~~~~~~~~~~

::

    fun fibonacci(n)
    {
        if (n <= 1)
        {
            return n;
        }

        return fibonacci(n - 1) + fibonacci(n - 2);
    }

    for (var i = 0; i < 10; i++)
    {
        print(fibonacci(i));
    }

File Processing
~~~~~~~~~~~~~~~

::

    import "file"
    import "string"

    var content = readFile("data.txt");
    var lines = splitLines(content);

    for (var i = 0; i < lines.len(); i++)
    {
        print("Line " + toString(i) + ": " + lines[i]);
    }

Object-Oriented Counter
~~~~~~~~~~~~~~~~~~~~~~~

::

    class Counter
    {
        init(start)
        {
            this.value = start;
        }

        increment()
        {
            this.value++;
            return this.value;
        }

        decrement()
        {
            this.value--;
            return this.value;
        }

        reset()
        {
            this.value = 0;
        }
    }

    var counter = Counter(10);
    print(counter.increment());  // 11
    print(counter.increment());  // 12
    print(counter.decrement());  // 11
    counter.reset();
    print(counter.value);        // 0

Table Manipulation
~~~~~~~~~~~~~~~~~~

::

    import "string"

    var inventory = {
        sword: 1,
        shield: 1,
        potion: 5
    };

    // Add item
    inventory["armor"] = 1;

    // Update item
    inventory.potion += 3;

    // List inventory
    for (var item : inventory)
    {
        print(item + ": " + toString(inventory[item]));
    }
