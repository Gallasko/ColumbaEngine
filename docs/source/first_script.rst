Your first script
=================

In this tutorial you write a small game in PgScript, the engine's scripting language. You run it with ``columba``, the engine's script runner. You write no C++ and no CMake.

You start with one line of text. At the end, you move a blue square with the arrow keys. It collects yellow coins, and a score counts them.

Each step is a file you can run. They are in the repository, in ``examples/Columba/samples/first-steps/``:

- ``steps/1.pg``: a line of text
- ``steps/2.pg``: a square on screen
- ``steps/3.pg``: the square moves
- ``main.pg``: the coins and the score

Get columba
-----------

``columba`` is built from the engine's source. Follow *Option 2, manual build from source* in :doc:`getting_started` to clone the repository and configure it. Then build only the runner, from your build folder:

.. code-block:: bash

    cmake --build . --target Columba

This makes a folder ``columba/`` in your build folder. It holds the program ``columba`` and the files it needs (``res/`` and ``shader/``). Keep that folder whole: ``columba`` looks for its files next to itself. You can add it to your ``PATH``.

Run it with nothing after it. It prints how to use it:

.. code-block:: text

    $ columba
    columba: no script given
    usage: columba [options] <main.pg | program folder> [program arguments]

Make your program's folder
--------------------------

A program is a folder with a file ``main.pg`` in it. Make one:

.. code-block:: bash

    mkdir my-first-game
    cd my-first-game

Then create an empty file ``main.pg`` in it, with any text editor.

Step 1: say hello
-----------------

Put this in ``main.pg``:

.. literalinclude:: ../../examples/Columba/samples/first-steps/steps/1.pg
   :language: text

Lines that start with ``//`` are comments. The program ignores them.

Run your program from its folder:

.. code-block:: bash

    columba .

``.`` is the current folder: ``columba`` runs the ``main.pg`` in it. ``columba main.pg`` does the same.

A window opens. It stays empty for now. Look at the terminal: the engine writes a lot of lines there, and your line is among them:

.. code-block:: text

    Hello from columba!

``print`` writes a line on the terminal. It is the quickest way to see what your program does.

Close the window to stop the program.

.. note::

   If your script has a mistake, the terminal shows a red ``[Error]`` line and the program stops. Write ``prnt`` instead of ``print``, and you get ``Undefined global variable 'prnt'``.

``columba`` also writes a ``save/`` folder and ``.pgc`` files next to your script. The ``.pgc`` files are your scripts, compiled. ``save/`` holds what your program saves. You can delete both at any time.

Step 2: a square on screen
--------------------------

Replace ``main.pg`` with this:

.. literalinclude:: ../../examples/Columba/samples/first-steps/steps/2.pg
   :language: text

Run it again with ``columba .``. A blue square sits in the middle of the window.

What is new:

- ``import "ecs"`` and ``import "window"`` give the script the functions of two modules. Each module has a page in the :doc:`script/modules_reference`.
- :ref:`setTitle <fn-window-settitle>` names the window.
- :ref:`createEntity <fn-ecs-createentity>` makes an *entity*: a thing in your program. An entity is empty until you give it *components*.
- :ref:`attachComp <fn-ecs-attachcomp>` gives it a component, with the component's fields as name, value pairs.

The square needs three components:

- :ref:`Position <positioncomponent>` says where it is and how big. ``x`` and ``y`` are in pixels, from the window's top-left corner. ``y`` grows downwards.
- :ref:`Viewport <viewportcomponent>` says which view draws it.
- :ref:`Simple2DObject <simple2dobject>` says what it looks like: a shape and a colour. ``[70, 150, 230]`` is red, green and blue, each from 0 to 255.

Attach the ``Position`` first, then the rest. The square is then drawn in the right place from its first frame.

Step 3: move the square
-----------------------

Replace ``main.pg`` with this:

.. literalinclude:: ../../examples/Columba/samples/first-steps/steps/3.pg
   :language: text

Run it, then press the arrow keys. The square moves, and it stops at the edges of the window. If the keys do nothing, click the window first.

What is new:

- A *system* is code the engine runs for you. :ref:`createSystem <fn-ecs-createsystem>` starts one, named ``"Game"``. ``build()`` at the end hands it to the engine.
- ``onDelta`` gives the system a function to run every frame. In it, ``deltaTime`` is the seconds since the last frame. Moving by ``SPEED * deltaTime`` makes the speed the same on a fast computer and a slow one.
- :ref:`isKeyPressed <fn-input-iskeypressed>` is true while a key is held. The keys are names like ``KEY_LEFT`` and ``KEY_SPACE``, from ``import "input"``.
- ``ownComponent("Player")`` makes a component of your own, ``Player``. It has no fields: it only marks the square. :ref:`getEntities <fn-ecs-getentities>` gives every entity that has a ``Player``, so the system finds the square that way.
- ``player["PositionComponent"]`` is the square's position. Write ``pos.x`` and the square moves.
- ``keepInside`` uses :ref:`size <fn-window-size>`, the window's size, to put the square back when it goes past an edge.
- ``noSave()`` makes the system start afresh on each run. Without it, the engine saves the system's data when the window closes, and loads it the next time.

The system is built before the square gets its ``Player``: a component must belong to a system before an entity can have it.

A function given to ``onDelta`` runs on its own, apart from the rest of the file. It can use the file's functions, its ``const`` values and its imports. It cannot use the file's ``var`` variables. That is why ``SPEED`` is a ``const``, and why the system finds the square with ``getEntities`` and not through the ``player`` variable. :doc:`script/script_context` lists what such a function can read: ``deltaTime``, ``sysData``, ``event`` and the rest.

Step 4: collect coins
---------------------

Replace ``main.pg`` with this. It is the sample's own ``main.pg``:

.. literalinclude:: ../../examples/Columba/samples/first-steps/main.pg
   :language: text

Run it. Move the blue square onto the yellow coin. The coin jumps to a new place, and the score at the top-left goes up.

What is new:

- The coin is a second entity, with a ``Coin`` component to find it.
- :ref:`createText <fn-ui-createtext>` (from ``import "ui"``) writes ``Coins: 0`` on the screen. ``"default"`` is the font ``columba`` loads for you, ``0.6`` is the size, then come red, green, blue and opacity. It gives back an entity, and that entity gets a ``ScoreLabel`` component.
- ``sysData`` is the system's own data, kept from one frame to the next. ``onInit`` runs once, when the system starts, and sets the score to 0.
- Each frame, ``touches`` checks whether the square and the coin overlap. When they do, the score goes up, ``showScore`` writes it on the label, and ``moveCoin`` sends the coin somewhere else.
- ``showScore`` finds the label by its ``ScoreLabel`` component and changes the ``text`` field of its :ref:`TTFText <ttftext>`. :ref:`toString <fn-string-tostring>` turns the number into text.
- :ref:`randomInt <fn-random-randomint>` picks the coin's new place. :ref:`randomSeed <fn-random-randomseed>` with :ref:`clockMs <fn-window-clockms>` makes those places differ from one run to the next.

You have a small game. Try a few changes: a faster ``SPEED``, a bigger coin, a second coin, a colour change when you score.

Change it while it runs
-----------------------

``columba`` watches the script files it runs. A hook in a file of its own reloads when you save that file, and the program keeps running. Give a hook a file path instead of a function:

.. code-block:: text

    game.onDelta("move.pg")

Then ``move.pg`` holds the body of the hook, as a script of its own. Save a change to it, and the running program uses it on the next frames. The ``hooks`` sample, in ``examples/Columba/samples/hooks/``, is written this way.

``main.pg`` itself, and the functions written in it, are read once. After a change to them, close the window and run ``columba .`` again.

``columba --no-watch .`` turns the reloading off.

Share it
--------

``columba`` can turn your program into something you can give to others. Both commands take the folder to write, then your program. Write it outside your program's folder:

.. code-block:: bash

    columba --export ../my-first-game-linux .
    columba --export-web ../my-first-game-web .

- ``--export`` writes a folder that runs on Linux without ``columba``. Run the program inside it, or double-click it.
- ``--export-web`` writes a web page. Put the folder on a web server. Add ``--no-threads`` for a page that runs on any host and inside another page's frame.

An export compiles your program with the engine's runner libraries. Those must be built in the same build folder as your ``columba``: the ``ColumbaDesktopRunner`` target for ``--export``, and an Emscripten build of ``ColumbaWebRunner`` for ``--export-web``. If one is missing or older than the engine, the export says which command to run. ``examples/Columba/README.md`` gives the details. Every option is on :doc:`script/columba_cli`.

Where next
----------

- :doc:`script/api`: the PgScript language itself, its values, loops, functions and classes.
- :doc:`script/modules_reference`: every module a script can import, and every function in it.
- :doc:`script/components_reference`: the engine's components and their fields.
- :doc:`script/script_context`: the hooks of a system, the globals they read, and the events the engine sends (mouse clicks, key presses).
- :doc:`script/project_file`: ``project.sz``, to set the window's size, title and colour without code.
- The `playground <https://columbaengine.org/playground>`_: write and run PgScript in your browser, with a cheat sheet of tested examples.
- The other samples, in ``examples/Columba/samples/``: bouncing squares, a tile editor, a flock of birds.
