.. ColumbaEngine documentation master file, created by
   sphinx-quickstart on Fri Mar 14 10:59:18 2025.
   You can adapt this file completely to your liking, but it should at least
   contain the root `toctree` directive.

ColumbaEngine documentation
===========================

ColumbaEngine is a free and open-source C++17 game engine with a pure ECS architecture, a production-ready 2D pipeline, a hot-reloadable scripting language (PgScript), and first-class WebAssembly support.

New here? Pick the way in that fits you:

- **Write scripts with columba.** Make a game in PgScript alone, no C++ and no CMake: start with :doc:`first_script`.
- **Build a game in C++.** Set up the engine with :doc:`getting_started`, then build Breakout with :doc:`tutorials`.

.. toctree::
    :maxdepth: 1
    :caption: Contents:

    getting_started
    first_script
    tutorials
    modules/index
    api/api

.. toctree::
    :maxdepth: 2
    :caption: Script Language:

    script/overview
    script/api
    script/script_context
    script/columba_cli
    script/project_file
    script/components_reference
    script/modules_reference
    script/vm_internals
    script/opcodes_reference
    script/optimizer
    script/passes_reference
    script/ast_passes_reference
