# Pure vendoring approach - everything is self-contained
cmake_minimum_required(VERSION 3.18)
project(ColumbaEngine VERSION 0.9.0)

# Options remain the same
option(USE_GDB "Add -ggdb to the build" OFF)
option(AUTO_CONVERT_EVENT "Auto convert event to standard event" ON)
option(PG_PROFILE "Enable the profiling of systems" OFF)
option(ENABLE_TIME_TRACE "Add -ftime-trace to Clang builds" OFF)
option(BUILD_STATIC_LIB "Build static library only" OFF)
option(BUILD_EXAMPLES "Build example applications" ON)
option(BUILD_EDITOR "Build the ColumbaEngineEditor scene editor (native builds only)" ON)
option(USE_CCACHE "Use ccache to speed up rebuilds" ON)
option(WEB_THREADS "Web builds run the ecs on threads, which needs a cross-origin isolated page. OFF: everything on the main thread, saves kept in IndexedDB" ON)
option(SKIP_COMPONENT_GENERATION "Skip regeneration of component files (use existing generated files)" OFF)
option(CHRONICLE_TESTS "Register the Chronicle game's tests with ctest (else run test_chronicle itself)" OFF)
option(PGE_BUILD_COMPARISON_BENCHMARKS "Build cross-engine comparison benchmarks (PgEngine vs EnTT/flecs/Bevy)" OFF)
option(PG_UNITY_BUILD "Compile the engine libraries as unity batches: faster full builds, slower one-file rebuilds" OFF)
set(PG_UNITY_BATCH_SIZE 8 CACHE STRING "Source files per unity batch (PG_UNITY_BUILD)")
option(COLUMBA_RELEASE "Build columba for the download: it exports with prebuilt runners only and holds no path of this tree" OFF)

# The download's executables must not carry the paths of the machine that built them. The logs and the asserts write
# __FILE__, so the source and build trees are mapped to relative paths. GCC and Clang use the last matching map, so
# the build tree, which may lie inside the source tree, comes last.
if(COLUMBA_RELEASE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-ffile-prefix-map=${CMAKE_SOURCE_DIR}/= -ffile-prefix-map=${CMAKE_BINARY_DIR}/=)
endif()

# The download's columba runs on any recent Linux, as an export does: libpng and zlib are linked from their static
# libraries. They are found here, before freetype's FindPNG and FindZLIB look for them, which then keep these cache
# entries. A tree configured before without COLUMBA_RELEASE keeps the shared ones it found (cmake -U PNG_LIBRARY_RELEASE
# -U ZLIB_LIBRARY_RELEASE clears them).
if(COLUMBA_RELEASE AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME MATCHES "Emscripten")
    if(WIN32)
        find_library(PNG_LIBRARY_RELEASE NAMES libpng16.a libpng.a)
    else()
        find_library(PNG_LIBRARY_RELEASE NAMES libpng16.a)
    endif()

    find_library(ZLIB_LIBRARY_RELEASE NAMES libz.a)
endif()

# Unity build of an engine library: its sources are compiled PG_UNITY_BATCH_SIZE at
# a time, which shares the header parsing and template instantiations of a batch.
#
# A batch is one translation unit, so the file-local names of its files meet. Most
# engine .cpp files have their own `DOM` (the log scope) in an anonymous namespace:
# around each file's include, DOM is defined as a macro naming DOM_<the file's
# unique id>, which keeps every file's DOM apart without touching the sources.
# Any other clash is fixed in the source, by giving the name a file-unique spelling.
#
# Batch size: on 32-bit MinGW cc1plus dies silently past ~2 GB, and a batch
# instantiating too many ECS templates gets there; use 4 on such a toolchain.
function(pg_unity_build target)
    if(NOT PG_UNITY_BUILD)
        return()
    endif()

    if(CMAKE_VERSION VERSION_LESS 3.20)
        message(FATAL_ERROR "PG_UNITY_BUILD needs CMake 3.20 (UNITY_BUILD_UNIQUE_ID)")
    endif()

    set(before [[
#ifndef PG_UNITY_DOM
#define PG_UNITY_DOM_(id) DOM_##id
#define PG_UNITY_DOM(id) PG_UNITY_DOM_(id)
#endif
#define DOM PG_UNITY_DOM(PG_UNITY_ID)]])

    set_target_properties(${target} PROPERTIES
        UNITY_BUILD ON
        UNITY_BUILD_BATCH_SIZE ${PG_UNITY_BATCH_SIZE}
        UNITY_BUILD_UNIQUE_ID PG_UNITY_ID
        UNITY_BUILD_CODE_BEFORE_INCLUDE "${before}"
        UNITY_BUILD_CODE_AFTER_INCLUDE "#undef DOM"
    )

    # Compiled alone: a using-directive at namespace scope outlives its file in a batch
    # and brings its names into the files after it (ast::lineOf against a file's own
    # lineOf, analysis:: against ast::)
    set_source_files_properties(
        src/Engine/engine.cpp                               # using namespace pg
        src/Engine/Compiler/ast/pass/length_hoisting.cpp    # using namespace ast
        src/Engine/Compiler/ast/pass/list_methods.cpp       # using namespace ast
        src/Engine/Compiler/ast/pass/row_hoisting.cpp       # using namespace ast
        src/Engine/Compiler/ast/pass/field_hoisting.cpp     # using namespace ast
        src/Engine/Compiler/ast/pass/field_reuse.cpp        # using namespace ast
        src/Engine/Compiler/ast/pass/effects.cpp            # using namespace analysis
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
    )

    message(STATUS "Unity build of ${target}, ${PG_UNITY_BATCH_SIZE} files a batch")
endfunction()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

# Enable ccache if available and requested
if(USE_CCACHE)
    find_program(CCACHE_PROGRAM ccache)
    if(CCACHE_PROGRAM)
        message(STATUS "Found ccache: ${CCACHE_PROGRAM}")
        message(STATUS "Enabling ccache to speed up rebuilds")
        # ccache + PCH need extra sloppiness, otherwise every PCH-built TU is
        # reported as "could not use precompiled header" and never cached.
        # The variable has to be in the environment of each compile, so it is
        # passed through the launcher: set(ENV{...}) here would only reach the
        # configure step.
        # See: https://ccache.dev/manual/latest.html#_precompiled_headers
        set(CCACHE_LAUNCHER "${CMAKE_COMMAND}" -E env "CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime" "${CCACHE_PROGRAM}")
        set(CMAKE_C_COMPILER_LAUNCHER ${CCACHE_LAUNCHER})
        set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_LAUNCHER})
    else()
        message(WARNING "ccache requested but not found - install with: sudo apt install ccache")
    endif()
endif()

# Dependency settings
set(TF_BUILD_EXAMPLES OFF)
set(TF_BUILD_TESTS OFF)
set(TF_BUILD_BENCHMARKS OFF)
set(SDL2MIXER_OPUS OFF)
set(SDL2MIXER_FLAC_LIBFLAC OFF)
set(SDL2MIXER_MOD_MODPLUG OFF)
set(SDL2MIXER_MIDI_FLUIDSYNTH OFF)
set(BUILD_SHARED_LIBS OFF)
set(SDL2_DISABLE_INSTALL ON)
set(SDL_TEST OFF)

# Dependency paths
set(SDL2_DIR "import/SDL2-2.28.5")
set(SDL2MIXER_DIR "import/SDL2_mixer-2.6.3")
set(SDL2NET_DIR "import/SDL2_net-2.2.0")
set(GLM_DIR "import/glm")
set(TASKFLOW_DIR "import/taskflow-3.6.0")
set(GTEST_DIR "import/googletest-1.14.0")
set(GLEW_DIR "import/glew-cmake")
set(TTF_DIR "import/freetype-2.13.3")
set(GLTF_DIR "import/tinygltf")

# Find system dependencies (Android links OpenGL ES from the NDK instead, see ColumbaEngine's libraries)
if(NOT ANDROID)
    find_package(OpenGL REQUIRED)
endif()

# Android: a tree configured with the NDK's toolchain file, one per ABI (docs/android.md). A game is
# a shared library, libmain.so, holding the engine and SDL, SDL_mixer, SDL_net and freetype, so every
# library is compiled position independent. No editor: it is a desktop tool
if(ANDROID)
    # Unset is the NDK's default, c++_static
    if(ANDROID_STL AND NOT ANDROID_STL STREQUAL "c++_static")
        message(FATAL_ERROR "Android: configure with -DANDROID_STL=c++_static (libmain.so carries its C++ library), not '${ANDROID_STL}'")
    endif()

    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(BUILD_EDITOR OFF)
    message(STATUS "Android build (${ANDROID_ABI}, ${ANDROID_PLATFORM}, ${ANDROID_STL}): no editor")
endif()

# Emscripten-specific setup
if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    # With threads the page has to be cross-origin isolated (SharedArrayBuffer), which a page framed by
    # another site cannot be. Without them (-DWEB_THREADS=OFF, a build tree of its own) the engine is built
    # with PG_NO_THREADS: the ecs runs in the frame callback and the save folder is kept in IndexedDB.
    if(WEB_THREADS)
        set(WEB_THREAD_COMPILE_FLAGS "-sUSE_PTHREADS=1")
        set(WEB_THREAD_LINK_FLAGS "-sUSE_PTHREADS=1")

        # The file system and the thread runtime of every web example
        set(WEB_RUNTIME_LINK "-sWASMFS -s FORCE_FILESYSTEM=1 -sPTHREAD_POOL_SIZE=4 -pthread")
    else()
        set(WEB_THREAD_COMPILE_FLAGS "-DPG_NO_THREADS")
        set(WEB_THREAD_LINK_FLAGS "")

        set(WEB_RUNTIME_LINK "-s FORCE_FILESYSTEM=1 -lidbfs.js")

        message(STATUS "Web build without threads (PG_NO_THREADS)")
    endif()

    # Set flags separately to avoid concatenation issues
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -sUSE_SDL=2 -sUSE_SDL_MIXER=2 -sUSE_SDL_NET=2 -sUSE_FREETYPE=1 -fwasm-exceptions ${WEB_THREAD_COMPILE_FLAGS}")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -sUSE_SDL=2 -sUSE_SDL_MIXER=2 -sUSE_SDL_NET=2 -sUSE_FREETYPE=1 -fwasm-exceptions ${WEB_THREAD_COMPILE_FLAGS}")

    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -O3 -sUSE_SDL=2 -sUSE_SDL_MIXER=2 -sUSE_SDL_NET=2 -sUSE_FREETYPE=1 -fwasm-exceptions ${WEB_THREAD_LINK_FLAGS} --use-preload-plugins")

    # The res/, scripts/ and shader/ copied into the build directory, packed by the web
    # examples. Per target and not in the flags above, so that a game can pack its own
    # files instead (see Chronicle).
    set(WEB_DEFAULT_PRELOAD "--preload-file res --preload-file scripts --preload-file shader --preload-file res/setupRenderer.pg --preload-file res/sysRegister.pg --preload-file res/logManager.pg")

    set(CMAKE_EXECUTABLE_SUFFIX .html)
else()
    # Add all subdirectories for native builds
    add_subdirectory(${SDL2_DIR})
    add_subdirectory(${SDL2MIXER_DIR})
    add_subdirectory(${SDL2NET_DIR})
    if(NOT ANDROID)
        add_subdirectory(${GLEW_DIR})
    endif()
    add_subdirectory(${TTF_DIR})
    add_subdirectory(${GLTF_DIR})
endif()

# Always add GLM (header-only)
add_subdirectory(${GLM_DIR})

# Compiler flags
if(NOT ${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    add_compile_options(-DGLEW_STATIC)

    if(${CMAKE_HOST_SYSTEM} MATCHES "Linux")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wnon-virtual-dtor -Woverloaded-virtual -Wfloat-equal -pedantic -pthread")
        # set(CMAKE_CXX_FLAGS "-Wall -Wextra -Wnon-virtual-dtor -Woverloaded-virtual -Wfloat-equal -pedantic -pthread -O3")

        if (${ENABLE_TIME_TRACE} AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -ftime-trace")
        endif()

        # Detect WSL
        execute_process(COMMAND grep -qi microsoft /proc/version RESULT_VARIABLE IS_WSL)
        if(IS_WSL EQUAL 0)
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DPG_WSL")
            set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DPG_WSL")
        endif()
    endif()

    if(${CMAKE_HOST_SYSTEM} MATCHES "Windows")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -pthread -Wa,-mbig-obj -s")
        if(MINGW)
            # Threads get the executable's stack reserve: 2 MB by default here, 8 MB on Linux. A script VM
            # holds its 2 MB value stack, and a VM on the stack (the tests', ScriptRunnerSystem::execute's)
            # overflowed it. Match Linux; the exports link with the same (PG_MINGW_STACK_FLAG)
            set(PG_MINGW_STACK_FLAG "-Wl,--stack,8388608")
            set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${PG_MINGW_STACK_FLAG}")
        endif()
    endif()
endif()

if(USE_GDB)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -ggdb")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -ggdb")
    message(STATUS, "GDB symbols ENABLED")
else()
    message(STATUS, "GDB symbols DISABLED")
endif()

if(AUTO_CONVERT_EVENT)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DPG_AUTO_CONVERT_EVENTS_TO_STANDARD")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DPG_AUTO_CONVERT_EVENTS_TO_STANDARD")
    message(STATUS "Auto-conversion of C++ events to StandardEvents is ENABLED")
else()
    message(STATUS "Auto-conversion of C++ events to StandardEvents is DISABLED")
endif()

if(PG_PROFILE)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DPROFILE")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DPROFILE")
    message(STATUS "Profiling of systems is ENABLED")
else()
    message(STATUS "Profiling of systems is DISABLED")
endif()

# Apply build-type specific flags directly to CMAKE_CXX_FLAGS
if(CMAKE_BUILD_TYPE MATCHES Debug)
    if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O0 -DDEBUG")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O0 -DDEBUG")
    else()
        # set(CMAKE_CXX_FLAGS_DEBUG "-Wall -Wextra -g -pthread -Wa,-mbig-obj -O0 -ggdb -DDEBUG")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -O1 -DDEBUG")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -O1 -DDEBUG")
    endif()
elseif(CMAKE_BUILD_TYPE MATCHES Release)
    if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3 -DNDEBUG")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -DNDEBUG")
    else()
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3 -DNDEBUG")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3 -DNDEBUG")
    endif()
endif()

message("Current c++ debug flags used: '${CMAKE_C_FLAGS}'")
message("Current c++ release flags used: '${CMAKE_CXX_FLAGS}'")

# Minimal engine source files (for bootstrap compiler only)
# These files are needed to run PG scripts (VM + modules + ECS for module registration)
set(MINIMAL_ENGINESOURCE
    # Core compiler/VM files
    src/Engine/Compiler/compiler_debug.cpp
    src/Engine/Compiler/script_errors.cpp
    src/Engine/Compiler/vm_core.cpp
    src/Engine/Compiler/vm_helpers.cpp
    src/Engine/Compiler/native_spec.cpp
    src/Engine/Compiler/vm_binary_op.cpp
    src/Engine/Compiler/vm_struct_op.cpp
    src/Engine/Compiler/vm_convert.cpp
    src/Engine/Compiler/vm_profiler.cpp
    src/Engine/Compiler/compiler.cpp
    src/Engine/Compiler/decoded_chunk.cpp
    src/Engine/Compiler/object.cpp
    src/Engine/Compiler/cparser.cpp
    src/Engine/Compiler/bytecode_pass.cpp
    src/Engine/Compiler/bytecode_rewriter.cpp
    src/Engine/Compiler/chunk_serializer.cpp
    src/Engine/Compiler/module_cache.cpp
    src/Engine/Compiler/bytecode_pass_module.cpp
    src/Engine/Compiler/pass/basic_operator_local_indexing.cpp
    src/Engine/Compiler/pass/constant_folding.cpp
    src/Engine/Compiler/pass/long_jump_optimization_pass.cpp
    src/Engine/Compiler/pass/popping_jump_pass.cpp
    src/Engine/Compiler/pass/loop_rotation_pass.cpp
    src/Engine/Compiler/ast/ast_compiler.cpp
    src/Engine/Compiler/ast/ast_pass.cpp
    src/Engine/Compiler/ast/pass/ast_analysis.cpp
    src/Engine/Compiler/ast/pass/loop_invariant_hoisting.cpp
    src/Engine/Compiler/ast/pass/useless_statements.cpp
    src/Engine/Compiler/ast/pass/type_inference.cpp
    src/Engine/Compiler/ast/pass/settled_conditions.cpp
    src/Engine/Compiler/ast/pass/static_loop_evaluation.cpp
    src/Engine/Compiler/ast/pass/entity_loop_lowering.cpp
    src/Engine/Compiler/ast/pass/ast_survey.cpp
    src/Engine/Compiler/ast/pass/function_inlining.cpp
    src/Engine/Compiler/ast/pass/length_hoisting.cpp
    src/Engine/Compiler/ast/pass/list_methods.cpp
    src/Engine/Compiler/ast/pass/loop_ownership.cpp
    src/Engine/Compiler/ast/pass/native_overloads.cpp
    src/Engine/Compiler/ast/pass/row_hoisting.cpp
    src/Engine/Compiler/ast/pass/field_hoisting.cpp
    src/Engine/Compiler/ast/pass/field_reuse.cpp
    src/Engine/Compiler/ast/pass/program_view.cpp
    src/Engine/Compiler/ast/pass/run_once.cpp
    src/Engine/Compiler/ast/pass/program_consts.cpp
    src/Engine/Compiler/ast/pass/effects.cpp
    src/Engine/Compiler/ast/analysis/locations.cpp
    src/Engine/Compiler/ast/analysis/ssa.cpp
    src/Engine/Compiler/ast/analysis/types.cpp
    src/Engine/Compiler/ast/analysis/native_facts.cpp
    src/Engine/Compiler/ast/analysis/typer.cpp
    src/Engine/Compiler/aot/typed_sz.cpp
    src/Engine/Compiler/aot/registry.cpp
    src/Engine/Compiler/aot/aot_runtime.cpp
    src/Engine/Compiler/ast/analysis/summaries.cpp
    src/Engine/Compiler/componentattach.cpp
    src/Engine/Compiler/componentproxy.cpp
    src/Engine/Compiler/ecsserialization.cpp
    src/Engine/Compiler/tableserialization.cpp
    # Lexer, tokens and the AST parser used by the bytecode compiler
    src/Engine/Interpreter/lexer.cpp
    src/Engine/Interpreter/token.cpp
    src/Engine/Interpreter/expression.cpp
    src/Engine/Interpreter/statement.cpp
    src/Engine/Interpreter/parser.cpp
    src/Engine/Interpreter/typespec.cpp
    # ECS system (needed for module registration and VM integration)
    src/Engine/ECS/commanddispatcher.cpp
    src/Engine/ECS/componentregistry.cpp
    src/Engine/ECS/entity.cpp
    src/Engine/ECS/entitysystem.cpp
    src/Engine/ECS/entitysystem_minimal.cpp
    src/Engine/ECS/group.cpp
    src/Engine/ECS/savemanager.cpp
    src/Engine/ECS/scriptregistry.cpp
    src/Engine/ECS/functionhook.cpp
    src/Engine/ECS/sparseset.cpp
    src/Engine/ECS/standardsystem.cpp
    src/Engine/ECS/system.cpp
    src/Engine/ECS/uniqueid.cpp
    # Essential support files
    src/Engine/logger.cpp
    src/Engine/serialization.cpp
    src/Engine/Files/filemanager.cpp
    src/Engine/Files/filebackend.cpp
    src/Engine/Files/overlaybackend.cpp
    src/Engine/Files/enginepaths.cpp
    src/Engine/Files/fileparser.cpp
    src/Engine/Memory/elementtype.cpp
    src/Engine/Memory/parallelfor.cpp
    src/Engine/Helpers/demangle.cpp
    src/Engine/Helpers/jsonmodule.cpp
    src/Engine/Helpers/szmodule.cpp
    src/Engine/Helpers/base_native_specs.cpp
    # The random module's generator: the base specs are read off the modules, the random one too
    src/Engine/Maths/randomnumbergenerator.cpp
    src/Engine/Profiler/profiler.cpp
    src/Engine/Profiler/profilerstats.cpp
    # Core systems (provides EntityName component)
    src/Engine/Systems/coresystems.cpp
    # Versioning
    src/Engine/Versioning/manifest.cpp
    src/Engine/Versioning/versionmanager.cpp
)

# Full engine source files
set(ENGINESOURCE
    src/Engine/engine.cpp
    src/Engine/window.cpp
    src/Engine/configuration.cpp
    src/Engine/Versioning/manifest.cpp
    src/Engine/Versioning/versionmanager.cpp
    src/Engine/logger.cpp
    src/Engine/serialization.cpp
    src/Engine/2D/animator2d.cpp
    src/Engine/2D/camera2d.cpp
    src/Engine/2D/camerasystem.cpp
    src/Engine/2D/collisionsystem.cpp
    src/Engine/2D/decoratedshapes.cpp
    src/Engine/2D/position.cpp
    src/Engine/2D/simple2dobject.cpp
    src/Engine/2D/texture.cpp
    src/Engine/Audio/audiosystem.cpp
    src/Engine/Compiler/compiler_debug.cpp
    src/Engine/Compiler/script_errors.cpp
    src/Engine/Compiler/vm_core.cpp
    src/Engine/Compiler/vm_helpers.cpp
    src/Engine/Compiler/native_spec.cpp
    src/Engine/Compiler/vm_binary_op.cpp
    src/Engine/Compiler/vm_struct_op.cpp
    src/Engine/Compiler/vm_convert.cpp
    src/Engine/Compiler/vm_profiler.cpp
    src/Engine/Compiler/vmreaders.cpp
    src/Engine/Compiler/compiler.cpp
    src/Engine/Compiler/decoded_chunk.cpp
    src/Engine/Compiler/componentattach.cpp
    src/Engine/Compiler/componentproxy.cpp
    src/Engine/Compiler/ecsserialization.cpp
    src/Engine/Compiler/tableserialization.cpp
    src/Engine/Compiler/object.cpp
    src/Engine/Compiler/cparser.cpp
    src/Engine/Compiler/bytecode_pass.cpp
    src/Engine/Compiler/bytecode_rewriter.cpp
    src/Engine/Compiler/chunk_serializer.cpp
    src/Engine/Compiler/module_cache.cpp
    src/Engine/Compiler/bytecode_pass_module.cpp
    src/Engine/Compiler/pass/basic_operator_local_indexing.cpp
    src/Engine/Compiler/pass/constant_folding.cpp
    src/Engine/Compiler/pass/long_jump_optimization_pass.cpp
    src/Engine/Compiler/pass/popping_jump_pass.cpp
    src/Engine/Compiler/pass/loop_rotation_pass.cpp
    src/Engine/Compiler/ast/ast_compiler.cpp
    src/Engine/Compiler/ast/ast_pass.cpp
    src/Engine/Compiler/ast/pass/ast_analysis.cpp
    src/Engine/Compiler/ast/pass/loop_invariant_hoisting.cpp
    src/Engine/Compiler/ast/pass/useless_statements.cpp
    src/Engine/Compiler/ast/pass/type_inference.cpp
    src/Engine/Compiler/ast/pass/settled_conditions.cpp
    src/Engine/Compiler/ast/pass/static_loop_evaluation.cpp
    src/Engine/Compiler/ast/pass/entity_loop_lowering.cpp
    src/Engine/Compiler/ast/pass/ast_survey.cpp
    src/Engine/Compiler/ast/pass/function_inlining.cpp
    src/Engine/Compiler/ast/pass/length_hoisting.cpp
    src/Engine/Compiler/ast/pass/list_methods.cpp
    src/Engine/Compiler/ast/pass/loop_ownership.cpp
    src/Engine/Compiler/ast/pass/native_overloads.cpp
    src/Engine/Compiler/ast/pass/row_hoisting.cpp
    src/Engine/Compiler/ast/pass/field_hoisting.cpp
    src/Engine/Compiler/ast/pass/field_reuse.cpp
    src/Engine/Compiler/ast/pass/program_view.cpp
    src/Engine/Compiler/ast/pass/run_once.cpp
    src/Engine/Compiler/ast/pass/program_consts.cpp
    src/Engine/Compiler/ast/pass/effects.cpp
    src/Engine/Compiler/ast/analysis/locations.cpp
    src/Engine/Compiler/ast/analysis/ssa.cpp
    src/Engine/Compiler/ast/analysis/types.cpp
    src/Engine/Compiler/ast/analysis/native_facts.cpp
    src/Engine/Compiler/ast/analysis/typer.cpp
    src/Engine/Compiler/aot/typed_sz.cpp
    src/Engine/Compiler/aot/registry.cpp
    src/Engine/Compiler/aot/aot_runtime.cpp
    src/Engine/Compiler/ast/analysis/summaries.cpp
    src/Engine/ECS/commanddispatcher.cpp
    src/Engine/ECS/componentregistry.cpp
    src/Engine/ECS/entity.cpp
    src/Engine/ECS/entitysystem.cpp
    src/Engine/ECS/entitysystem_full.cpp
    src/Engine/ECS/group.cpp
    src/Engine/ECS/savemanager.cpp
    src/Engine/ECS/scriptregistry.cpp
    src/Engine/ECS/functionhook.cpp
    src/Engine/ECS/sparseset.cpp
    src/Engine/ECS/standardsystem.cpp
    src/Engine/ECS/system.cpp
    src/Engine/ECS/uniqueid.cpp
    src/Engine/Event/eventloop.cpp
    src/Engine/Files/filemanager.cpp
    src/Engine/Files/filebackend.cpp
    src/Engine/Files/overlaybackend.cpp
    src/Engine/Files/enginepaths.cpp
    src/Engine/Files/fileparser.cpp
    src/Engine/Profiler/profiler.cpp
    src/Engine/Profiler/profilerstats.cpp
    src/Engine/Profiler/profileroverlay.cpp
    src/Engine/Init/coresystems.cpp
    src/Engine/Init/rendersystems.cpp
    src/Engine/Init/scriptmodules.cpp
    src/Engine/Init/inputsystems.cpp
    src/Engine/Init/uisystems.cpp
    src/Engine/Init/audiosystems.cpp
    src/Engine/Helpers/demangle.cpp
    src/Engine/Helpers/jsonmodule.cpp
    src/Engine/Helpers/szmodule.cpp
    src/Engine/Helpers/base_native_specs.cpp
    src/Engine/Helpers/fsm.cpp
    src/Engine/Helpers/openglobject.cpp
    src/Engine/Helpers/tinyfiledialogs.cpp
    src/Engine/Helpers/filedialog.cpp
    src/Engine/Helpers/platform.cpp
    src/Engine/Input/input.cpp
    src/Engine/Input/clipboard.cpp
    src/Engine/Input/inputcomponent.cpp
    src/Engine/Interpreter/expression.cpp
    src/Engine/Interpreter/lexer.cpp
    src/Engine/Interpreter/parser.cpp
    src/Engine/Interpreter/typespec.cpp
    src/Engine/Interpreter/statement.cpp
    src/Engine/Interpreter/token.cpp
    src/Engine/Loaders/atlasloader.cpp
    src/Engine/Loaders/gridatlasloader.cpp
    src/Engine/Loaders/svgloader.cpp
    src/Engine/Loaders/Aseprite/asepritefile.cpp
    src/Engine/Loaders/Aseprite/asepritefileatlasloader.cpp
    src/Engine/Loaders/Aseprite/asepriteloader.cpp
    src/Engine/Maths/noise.cpp
    src/Engine/Maths/randomnumbergenerator.cpp
    src/Engine/Memory/elementtype.cpp
    src/Engine/Memory/parallelfor.cpp
    src/Engine/Networking/backend_sdl.cpp
    src/Engine/Networking/common.cpp
    src/Engine/Networking/network_system.cpp
    src/Engine/Renderer/mesh.cpp
    src/Engine/Renderer/particle.cpp
    src/Engine/Renderer/renderer.cpp
    src/Engine/Renderer/camera.cpp
    src/Engine/Scene/scenemanager.cpp
    src/Engine/Shader/shader.cpp
    src/Engine/Systems/achievement.cpp
    src/Engine/Systems/coresystems.cpp
    src/Engine/Systems/gamefacts.cpp
    src/Engine/Systems/oneventcomponent.cpp
    src/Engine/Systems/scriptrunner.cpp
    src/Engine/UI/button.cpp
    src/Engine/UI/focusable.cpp
    src/Engine/UI/fontatlas.cpp
    src/Engine/UI/iconatlas.cpp
    src/Engine/UI/iconsystem.cpp
    src/Engine/UI/listview.cpp
    src/Engine/UI/namedanchor.cpp
    src/Engine/UI/prefabbuilder.cpp
    src/Engine/UI/prefabloader.cpp
    src/Engine/Project/projectfile.cpp
    src/Engine/Project/projectapply.cpp
    src/Engine/UI/enginefactories.cpp
    src/Engine/UI/progressbar.cpp
    src/Engine/UI/scrollable.cpp
    src/Engine/UI/sentencesystem.cpp
    src/Engine/UI/sizer.cpp
    src/Engine/UI/textinput.cpp
    src/Engine/UI/texteditor/textbuffer.cpp
    src/Engine/UI/texteditor/wrap.cpp
    src/Engine/UI/texteditor/markdown.cpp
    src/Engine/UI/texteditor/search.cpp
    src/Engine/UI/texteditor/markup.cpp
    src/Engine/UI/texteditor/texteditor.cpp
    src/Engine/UI/theme.cpp
    src/Engine/UI/themesystem.cpp
    src/Engine/UI/tooltip.cpp
    src/Engine/UI/ttftext.cpp
    src/Engine/UI/uianimation.cpp
    src/Engine/UI/uiconstant.cpp
    src/Engine/UI/uisystem.cpp
)

# Android: the files shipped in the APK, read through SDL (ColumbaEngine only, the minimal engine has no SDL)
if(ANDROID)
    list(APPEND ENGINESOURCE src/Engine/Files/androidfiles.cpp)
endif()

# ===============================================
# COMPONENT GENERATION SETUP (Two-stage build)
# ===============================================

# Find all .pgcomp component definition files
file(GLOB COMPONENT_DEFINITIONS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Engine/Components/*.pgcomp"
)

# columba_generate_components(), shared by the engine and the examples that have their own .pgcomp
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ColumbaComponents.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/typed_natives.cmake)

# pg_add_game(): a game is an executable, or libmain.so on Android
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ColumbaAndroid.cmake)

# Note: ColumbaEngine library will be created AFTER component generation

# A release from a cross tree (Android, web): -DPG_HOST_TREE=<a configured native tree> (/release).
# The host tools this tree's files are made with are built there before anything here needs them
# (pg_host_tools, at the end of this file), and PREGENERATED_COMPONENTS_DIR and
# CHRONICLE_RULES_COMPILER take that tree's when they are not given by hand
if(CMAKE_CROSSCOMPILING)
    set(PG_HOST_TREE "" CACHE PATH "A native build tree whose host tools make this cross tree's generated files (a release)")

    if(PG_HOST_TREE AND NOT EXISTS ${PG_HOST_TREE}/CMakeCache.txt)
        message(FATAL_ERROR "PG_HOST_TREE: ${PG_HOST_TREE} is not a configured build tree (cmake it first)")
    endif()
else()
    # A native tree runs its own tools
    set(PG_HOST_TREE "")
endif()

# Output generated files into the build directory instead of the source tree
# Use -DPREGENERATED_COMPONENTS_DIR=<path> to point to an existing generated dir
# (e.g. from a native build) instead of generating locally.
set(PREGENERATED_COMPONENTS_DIR "" CACHE PATH "Path to pre-generated component files (e.g. from a native build)")

# The host tree's, made by its RegenerateComponents before the engine compiles here
set(PG_COMPONENTS_FROM_HOST OFF)
if(PG_HOST_TREE AND NOT PREGENERATED_COMPONENTS_DIR)
    set(PREGENERATED_COMPONENTS_DIR "${PG_HOST_TREE}/generated/Components")
    set(PG_COMPONENTS_FROM_HOST ON)
endif()

if(PREGENERATED_COMPONENTS_DIR)
    set(GENERATED_COMPONENTS_DIR "${PREGENERATED_COMPONENTS_DIR}")
    message(STATUS "Using pre-generated components from: ${GENERATED_COMPONENTS_DIR}")
else()
    set(GENERATED_COMPONENTS_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/Components")
    file(MAKE_DIRECTORY ${GENERATED_COMPONENTS_DIR})
endif()

# ===============================================
# MINIMAL ENGINE LIBRARY + BOOTSTRAP COMPILER
# (native builds only - a cross build (web, Android) cannot run its tools on the host)
# ===============================================
if(NOT CMAKE_CROSSCOMPILING)
    # Create a minimal engine library with only VM + modules + ECS
    # This is used ONLY for building the bootstrap compiler
    add_library(ColumbaEngineMinimal STATIC ${MINIMAL_ENGINESOURCE})

    # Disable PCH for minimal engine to avoid rebuilding it
    # (The minimal engine is small enough that PCH overhead isn't worth it,
    #  and it would need a separate PCH due to PG_MINIMAL_BUILD definition)
    set_target_properties(ColumbaEngineMinimal PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)

    # Define PG_MINIMAL_BUILD for the minimal engine
    target_compile_definitions(ColumbaEngineMinimal PRIVATE PG_MINIMAL_BUILD)

    pg_unity_build(ColumbaEngineMinimal)

    message(STATUS "Created minimal engine library")

    # Minimal engine needs minimal include directories (no SDL2, no rendering libs)
    target_include_directories(ColumbaEngineMinimal PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/Engine>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${GLM_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${TASKFLOW_DIR}>
    )

    # Minimal engine linking (much simpler - no rendering, no audio, no networking)
    # For minimal builds, we don't need SDL2 at all - just GLM for math types
    target_link_libraries(ColumbaEngineMinimal PUBLIC glm)

    # The script run path shared by the command-line tools and the exported programs. It links no
    # engine library: each consumer links its own after it, so the full and minimal engines never
    # meet in one link. The os module is built into the command-line tools only, never into an engine
    # library a game links: a game cannot run a command by construction
    add_library(PgScriptHost STATIC
        src/Engine/Helpers/scripthost.cpp
        src/Engine/Helpers/osmodule.cpp
        src/Engine/Helpers/process.cpp
    )

    target_include_directories(PgScriptHost PUBLIC
        $<TARGET_PROPERTY:ColumbaEngineMinimal,INTERFACE_INCLUDE_DIRECTORIES>
    )

    # What every exporter does whatever its platform (PgCompilerBootstrap --export, columba --export-web).
    # Not process.cpp: each consumer has it already (PgScriptHost, or its own sources), and links this first
    add_library(PgExportCore STATIC src/Engine/Export/exportcore.cpp)
    target_include_directories(PgExportCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/Engine)

    # ===============================================
    # BOOTSTRAP COMPILER EXECUTABLE
    # ===============================================
    # Create a minimal PgCompiler executable that can run component generator
    # This uses the minimal engine library to avoid circular dependencies
    add_executable(PgCompilerBootstrap
        examples/PgCompiler/main.cpp
        examples/PgCompiler/application.cpp
        examples/PgCompiler/constant_uniformity_pass.cpp
        examples/PgCompiler/export.cpp
    )

    target_compile_definitions(PgCompilerBootstrap PRIVATE PG_MINIMAL_BUILD SDL_MAIN_HANDLED)

    target_include_directories(PgCompilerBootstrap PUBLIC examples/PgCompiler)
    target_include_directories(PgCompilerBootstrap PRIVATE ${CMAKE_BINARY_DIR}/export)

    # Link against minimal engine (no rendering, no generated components)
    target_link_libraries(PgCompilerBootstrap PRIVATE PgExportCore PgScriptHost ColumbaEngineMinimal)

    message(STATUS "Bootstrap compiler 'PgCompilerBootstrap' created (links to minimal engine)")

    # What --export compiles a payload and links it with (examples/PgCompiler/export.cpp). The tree's
    # own flags as they are: -DPROFILE or -DPG_AUTO_CONVERT_EVENTS_TO_STANDARD change EntitySystem's
    # layout, so the payload must see the headers as the libraries it links were built
    string(TOUPPER "${CMAKE_BUILD_TYPE}" PG_EXPORT_CONFIG)
    separate_arguments(PG_EXPORT_COMPILE_FLAGS UNIX_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${PG_EXPORT_CONFIG}}")
    list(APPEND PG_EXPORT_COMPILE_FLAGS ${CMAKE_CXX17_EXTENSION_COMPILE_OPTION} -DPG_MINIMAL_BUILD)

    # Static on Windows, winpthread too: an exported executable needs no MinGW DLL beside it. Stripped (-s)
    # as this tree's executables are
    if(MINGW)
        set(PG_EXPORT_LINK_FLAGS ${PG_MINGW_STACK_FLAG} -s -static -pthread -static-libstdc++ -static-libgcc)
    else()
        set(PG_EXPORT_LINK_FLAGS -pthread -static-libstdc++ -static-libgcc)
    endif()

    set(PG_EXPORT_LINK_FLAG_LINES "")
    foreach(flag ${PG_EXPORT_LINK_FLAGS})
        string(APPEND PG_EXPORT_LINK_FLAG_LINES "\"${flag}\", ")
    endforeach()

    set(PG_EXPORT_FLAG_LINES "")
    foreach(flag ${PG_EXPORT_COMPILE_FLAGS})
        string(REPLACE "\\" "\\\\" flag "${flag}")
        string(REPLACE "\"" "\\\"" flag "${flag}")
        string(APPEND PG_EXPORT_FLAG_LINES "                \"${flag}\",\n")
    endforeach()

    file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/export/pg_export_toolchain.h CONTENT
"#pragma once

// Generated by CMake for this build tree: what PgCompilerBootstrap --export compiles and links with
namespace pg
{
    namespace exporter
    {
        namespace toolchain
        {
            const char* const compiler = \"${CMAKE_CXX_COMPILER}\";

            const char* const compileFlags[] = {
${PG_EXPORT_FLAG_LINES}                \"-I$<JOIN:$<TARGET_PROPERTY:ColumbaEngineMinimal,INTERFACE_INCLUDE_DIRECTORIES>,\"$<COMMA>\n                \"-I>\",
                nullptr
            };

            const char* const linkInputs[] = {
                \"$<TARGET_FILE:PgScriptHost>\",
                \"$<TARGET_FILE:ColumbaEngineMinimal>\",
                nullptr
            };

            const char* const linkFlags[] = {${PG_EXPORT_LINK_FLAG_LINES}nullptr};

            const char* const genNatives = \"${CMAKE_SOURCE_DIR}/tools/gen_natives.pg\";
        }
    }
}
")

    # ===============================================
    # VM OP-KERNEL REGENERATION (automatic, stage-0 bootstrap)
    # ===============================================
    # src/Engine/Compiler/generated/*.inc are rendered from the declarative
    # kernel spec tools/vm_ops_def.pg by the PgScript generator
    # tools/gen_vm_ops.pg (self-hosted codegen).
    #
    # The .inc files are inputs to ColumbaEngineMinimal, which
    # PgCompilerBootstrap links against — so regeneration cannot depend on
    # the PgCompilerBootstrap TARGET (circular). Classic self-hosting
    # solution: every successful bootstrap build persists a stage-0 copy of
    # the binary; when the spec or generator changes, a build-time rule
    # regenerates the .inc files with that stage-0 copy BEFORE the engine
    # libraries compile. On a clean build directory there is no stage-0 yet
    # and the committed .inc files serve as the bootstrap seed
    # (check_vm_ops_fresh.sh guards that seed).
    set(VM_OPS_STAGE0 ${CMAKE_BINARY_DIR}/stage0/PgCompilerBootstrap)
    set(VM_OPS_STAMP ${CMAKE_BINARY_DIR}/stage0/vm_ops_regen.stamp)

    add_custom_command(TARGET PgCompilerBootstrap POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:PgCompilerBootstrap> ${VM_OPS_STAGE0}
        COMMENT "Persisting stage-0 PgCompilerBootstrap for VM ops codegen"
        VERBATIM
    )

    add_custom_command(
        OUTPUT ${VM_OPS_STAMP}
        COMMAND ${CMAKE_COMMAND}
                -DSTAGE0=${VM_OPS_STAGE0}
                -DTOOLS_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tools
                -DGEN_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/Engine/Compiler/generated
                -DSTAMP=${VM_OPS_STAMP}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/regen_vm_ops_stage0.cmake
        DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_vm_ops.pg
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/vm_ops_def.pg
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/regen_vm_ops_stage0.cmake
        COMMENT "Checking VM op kernels against tools/vm_ops_def.pg"
        VERBATIM
    )
    add_custom_target(AutoGenVmOps DEPENDS ${VM_OPS_STAMP})
    add_dependencies(ColumbaEngineMinimal AutoGenVmOps)

    # Manual force-regen (uses the freshly built bootstrap, not stage-0):
    #   cmake --build <build-dir> --target GenerateVmOps
    add_custom_target(GenerateVmOps
        COMMAND $<TARGET_FILE:PgCompilerBootstrap> gen_vm_ops.pg ${CMAKE_CURRENT_SOURCE_DIR}/src/Engine/Compiler/generated
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tools
        DEPENDS PgCompilerBootstrap
        SOURCES tools/gen_vm_ops.pg tools/vm_ops_def.pg
        COMMENT "Regenerating VM op kernels from tools/vm_ops_def.pg"
        VERBATIM
    )

    # The script reference pages (docs/source/script/components_reference.rst and
    # modules_reference.rst), from the .pgcomp files and the C++ that registers the native modules:
    #   cmake --build <build-dir> --target GenerateScriptDocs
    add_custom_target(GenerateScriptDocs
        COMMAND $<TARGET_FILE:PgCompilerBootstrap> gen_script_docs.pg ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/docs/source/script
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tools
        DEPENDS PgCompilerBootstrap
        SOURCES tools/gen_script_docs.pg
        COMMENT "Regenerating the script reference pages"
        VERBATIM
    )

    # ===============================================
    # COMPONENT REGENERATION TARGET
    # ===============================================
    # Create a target to regenerate components when .pgcomp files change
    # This uses the bootstrap compiler to avoid circular dependencies
    if(SKIP_COMPONENT_GENERATION)
        message(STATUS "SKIP_COMPONENT_GENERATION is ON: skipping component regeneration (using existing generated files)")
    elseif(COMPONENT_DEFINITIONS)
        # Regenerate_<Name> targets regenerate a single component by hand
        columba_generate_components(
            DEFINITIONS ${COMPONENT_DEFINITIONS}
            OUTPUT_DIR ${GENERATED_COMPONENTS_DIR}
            OUTPUTS_VAR ALL_GENERATED_FILES
            TARGET_PREFIX Regenerate_
        )

        # Create a target to regenerate all components (for manual use)
        add_custom_target(RegenerateComponents
            DEPENDS ${ALL_GENERATED_FILES}
            COMMENT "All components up to date"
        )

        # Refresh the committed component seed (src/Engine/Components/generated),
        # the base used by CI and cross builds (web, Android) that cannot run the bootstrap.
        # Run after changing a .pgcomp file or the generator, then commit the result:
        #   cmake --build . --target SnapshotComponents
        add_custom_target(SnapshotComponents
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    ${GENERATED_COMPONENTS_DIR}
                    ${CMAKE_CURRENT_SOURCE_DIR}/src/Engine/Components/generated
            DEPENDS ${ALL_GENERATED_FILES}
            COMMENT "Snapshotting generated components into src/Engine/Components/generated"
            VERBATIM
        )

        list(LENGTH COMPONENT_DEFINITIONS NUM_DEFINITIONS)
        message(STATUS "Component regeneration configured for ${NUM_DEFINITIONS} components")
        message(STATUS "  Components will regenerate only when .pgcomp files change")
        message(STATUS "  Manual regeneration: cmake --build . --target RegenerateComponents")
    endif()
else()
    if(NOT PREGENERATED_COMPONENTS_DIR)
        # No native build available to generate from: fall back to the committed
        # component seed, kept fresh via the SnapshotComponents target. It is copied
        # under generated/Components, as a native tree lays it out: the engine includes
        # "Components/X.generated.h", which the seed's own folder name does not give.
        set(GENERATED_COMPONENTS_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/Components")
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/src/Engine/Components/generated/" DESTINATION "${GENERATED_COMPONENTS_DIR}")
        message(STATUS "Cross build: using committed generated components from ${CMAKE_CURRENT_SOURCE_DIR}/src/Engine/Components/generated")
        message(STATUS "  Override with -DPREGENERATED_COMPONENTS_DIR=<native-build-dir>/generated/Components")
    endif()
endif()

# ===============================================
# FULL ENGINE LIBRARY (with generated components)
# ===============================================
# Build the list of generated component sources
set(GENERATED_COMPONENT_SOURCES "")
if(COMPONENT_DEFINITIONS)
    foreach(COMP_DEF ${COMPONENT_DEFINITIONS})
        get_filename_component(COMP_NAME ${COMP_DEF} NAME_WE)
        list(APPEND GENERATED_COMPONENT_SOURCES
            "${GENERATED_COMPONENTS_DIR}/${COMP_NAME}.generated.cpp"
            "${GENERATED_COMPONENTS_DIR}/${COMP_NAME}.serialization.cpp"
        )
    endforeach()

    list(LENGTH GENERATED_COMPONENT_SOURCES NUM_GEN_SOURCES)
    message(STATUS "ColumbaEngine will include ${NUM_GEN_SOURCES} generated component source files")

    # Written in the host tree by pg_host_tools, before the engine compiles: not there at configure yet
    if(PG_COMPONENTS_FROM_HOST)
        set_source_files_properties(${GENERATED_COMPONENT_SOURCES} PROPERTIES GENERATED TRUE)
    endif()
endif()

# Create the full engine library with generated components
add_library(ColumbaEngine STATIC ${ENGINESOURCE} ${GENERATED_COMPONENT_SOURCES})

# Set precompiled headers - but don't make them public for consumers
# PCH is enabled on all platforms including MinGW. If you hit PCH-related
# build errors on MinGW, the most common cause is ccache: make sure
# CCACHE_SLOPPINESS includes pch_defines,time_macros (configured above).
target_precompile_headers(ColumbaEngine PRIVATE src/Engine/stdafx.h)

# Clang stamps the PCH with its build time, which ccache rejects. Without the stamp
# the TUs using the PCH can be served from the cache.
if(USE_CCACHE AND CCACHE_PROGRAM AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(ColumbaEngine PRIVATE "SHELL:-Xclang -fno-pch-timestamp")
endif()

# Unity build (-DPG_UNITY_BUILD=ON), see pg_unity_build at the top
pg_unity_build(ColumbaEngine)

# Make ColumbaEngine depend on component regeneration (native builds only)
if(COMPONENT_DEFINITIONS AND NOT CMAKE_CROSSCOMPILING AND NOT SKIP_COMPONENT_GENERATION)
    add_dependencies(ColumbaEngine RegenerateComponents)
endif()

# VM op kernels regenerate automatically (stage-0 bootstrap) before the full
# engine compiles too, in case ColumbaEngineMinimal isn't part of the build.
if(TARGET AutoGenVmOps)
    add_dependencies(ColumbaEngine AutoGenVmOps)
endif()

# Include directories - ONLY use generator expressions for proper build/install interface
target_include_directories(ColumbaEngine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/Engine>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/GameElements>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${GLM_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${TASKFLOW_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${GLTF_DIR}/include>
    # Generated components (resolves "Components/X.generated.h" includes)
    $<BUILD_INTERFACE:${GENERATED_COMPONENTS_DIR}/..>
    $<BUILD_INTERFACE:${GENERATED_COMPONENTS_DIR}>
    $<INSTALL_INTERFACE:include/ColumbaEngine>
    $<INSTALL_INTERFACE:include/ColumbaEngine/GameElements>
    $<INSTALL_INTERFACE:include/glm>
    $<INSTALL_INTERFACE:include/taskflow>
    $<INSTALL_INTERFACE:include>
)

# Add platform-specific build interface includes
if(NOT ${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    target_include_directories(ColumbaEngine PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${SDL2_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${SDL2MIXER_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${SDL2NET_DIR}>
    )

    # No GLEW on Android: a stray <GL/glew.h> fails there instead of compiling against a library it lacks
    if(NOT ANDROID)
        target_include_directories(ColumbaEngine PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${GLEW_DIR}/include>
        )
    endif()

    target_include_directories(ColumbaEngine PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/${TTF_DIR}/include>
    )
endif()

# Platform-specific linking - Keep dependencies PUBLIC since we're exporting them
if (${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    # Emscripten - link publicly so they get exported
    target_link_libraries(ColumbaEngine PUBLIC glm)

    target_compile_options(ColumbaEngine PRIVATE ${USE_FLAGS})
else()
    # Native platforms - link publicly so they get exported
    if (TARGET SDL2::SDL2main)
        target_link_libraries(ColumbaEngine PUBLIC SDL2::SDL2main)
    endif()

    target_link_options(ColumbaEngine PRIVATE -static-libgcc -static-libstdc++)

    # Check for target name variations and use the correct ones
    set(SDL2_TARGETS)
    if(TARGET SDL2::SDL2-static)
        list(APPEND SDL2_TARGETS SDL2::SDL2-static)
    elseif(TARGET SDL2-static)
        list(APPEND SDL2_TARGETS SDL2-static)
    endif()

    # Handle SDL2_mixer target name variations - use the actual target name, not alias
    if(TARGET SDL2_mixer)
        list(APPEND SDL2_TARGETS SDL2_mixer)
    elseif(TARGET SDL2_mixer::SDL2_mixer-static)
        list(APPEND SDL2_TARGETS SDL2_mixer::SDL2_mixer-static)
    elseif(TARGET SDL2_mixer-static)
        list(APPEND SDL2_TARGETS SDL2_mixer-static)
    endif()

    # Handle SDL2_net target name variations - use the actual target name
    if(TARGET SDL2_net)
        list(APPEND SDL2_TARGETS SDL2_net)
    elseif(TARGET SDL2_net::SDL2_net-static)
        list(APPEND SDL2_TARGETS SDL2_net::SDL2_net-static)
    elseif(TARGET SDL2_net-static)
        list(APPEND SDL2_TARGETS SDL2_net-static)
    endif()

    message(STATUS "SDL2 targets to link: ${SDL2_TARGETS}")

    if(ANDROID)
        # OpenGL ES 3 and the system libraries SDL's Android backend calls
        target_link_libraries(ColumbaEngine PUBLIC
            ${SDL2_TARGETS}
            glm
            freetype
            GLESv3
            EGL
            android
            log
        )
    else()
        target_link_libraries(ColumbaEngine PUBLIC
            ${SDL2_TARGETS}
            glm
            libglew_static
            freetype
            OpenGL::GL
        )
    endif()
endif()

# Debug: Print all available targets
get_property(ALL_TARGETS DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY BUILDSYSTEM_TARGETS)
message(STATUS "All available targets: ${ALL_TARGETS}")

# Check specific targets and their actual names
foreach(target IN ITEMS SDL2main SDL2-static SDL2_mixer-static SDL2_mixer SDL2_net glm libglew_static freetype)
    if(TARGET ${target})
        message(STATUS "Target ${target} exists")
    else()
        message(STATUS "Target ${target} does NOT exist")
    endif()
endforeach()

# Also check for SDL2_mixer target variations
foreach(target IN ITEMS "SDL2_mixer::SDL2_mixer-static" "SDL2_mixer::SDL2_mixer" "SDL2_mixer-static" "SDL2_mixer")
    if(TARGET ${target})
        message(STATUS "SDL2_mixer target ${target} exists")
    else()
        message(STATUS "SDL2_mixer target ${target} does NOT exist")
    endif()
endforeach()

# Installation - Install ColumbaEngine and all its static dependencies
if (${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    # Emscripten build - only install ColumbaEngine and glm
    install(TARGETS ColumbaEngine glm
        EXPORT ColumbaEngineTargets
        ARCHIVE DESTINATION lib
        LIBRARY DESTINATION lib
        RUNTIME DESTINATION bin
    )
else()
    # Native build - install all static dependencies
    # First check which targets actually exist
    set(TARGETS_TO_INSTALL ColumbaEngine)

    # Add targets that exist (check for both alias and direct names)
    if(TARGET SDL2-static)
        list(APPEND TARGETS_TO_INSTALL SDL2-static)
    endif()

    if(TARGET SDL2main)
        list(APPEND TARGETS_TO_INSTALL SDL2main)
    endif()

    if(TARGET SDL2_mixer-static)
        list(APPEND TARGETS_TO_INSTALL SDL2_mixer-static)
    elseif(TARGET SDL2_mixer)
        list(APPEND TARGETS_TO_INSTALL SDL2_mixer)
    endif()

    if(TARGET SDL2_net-static)
        list(APPEND TARGETS_TO_INSTALL SDL2_net-static)
    elseif(TARGET SDL2_net)
        list(APPEND TARGETS_TO_INSTALL SDL2_net)
    endif()

    if(TARGET glm)
        list(APPEND TARGETS_TO_INSTALL glm)
    endif()

    if(TARGET libglew_static)
        list(APPEND TARGETS_TO_INSTALL libglew_static)
    endif()

    if(TARGET freetype)
        list(APPEND TARGETS_TO_INSTALL freetype)
    endif()

    if(TARGET tinygltf)
        list(APPEND TARGETS_TO_INSTALL tinygltf)
    endif()

    # Debug: Print what targets we're installing
    message(STATUS "Installing targets: ${TARGETS_TO_INSTALL}")

    install(TARGETS ${TARGETS_TO_INSTALL}
        EXPORT ColumbaEngineTargets
        ARCHIVE DESTINATION lib
        LIBRARY DESTINATION lib
        RUNTIME DESTINATION bin
        INCLUDES DESTINATION include
    )
endif()

# Install ALL headers including dependencies. The .inc files are the VM op kernels
# (Compiler/generated), which vm.h reaches through decoded_fusion.h. The committed
# component seed (Components/generated) is left out: the headers built from it are
# installed below, where the engine's "Components/X.generated.h" includes find them.
install(DIRECTORY src/Engine/
    DESTINATION include/ColumbaEngine
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp" PATTERN "*.inc"
    REGEX "/Components/generated$" EXCLUDE
)

install(DIRECTORY ${GENERATED_COMPONENTS_DIR}/
    DESTINATION include/ColumbaEngine/Components
    FILES_MATCHING PATTERN "*.h"
)

install(DIRECTORY src/GameElements/
    DESTINATION include/ColumbaEngine/GameElements
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp"
)

# Export targets - this creates the ColumbaEngineTargets.cmake file
install(EXPORT ColumbaEngineTargets
    FILE ColumbaEngineTargets.cmake
    NAMESPACE ColumbaEngine::
    DESTINATION lib/cmake/ColumbaEngine
)

# Install vendored dependencies headers
install(DIRECTORY ${GLM_DIR}/glm/
    DESTINATION include/glm
    FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h" PATTERN "*.inl"
)

install(DIRECTORY ${TASKFLOW_DIR}/taskflow/
    DESTINATION include/taskflow
    FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h"
)

install(DIRECTORY ${GLTF_DIR}/include/
    DESTINATION include
    FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h"
)

# Install platform-specific headers for native builds
if(NOT ${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    # Install SDL2 headers
    install(DIRECTORY ${SDL2_DIR}/include/
        DESTINATION include
        FILES_MATCHING PATTERN "*.h"
    )

    # And under SDL2/, as the engine includes them (<SDL2/SDL.h>): the copies SDL's build makes, with this
    # platform's SDL_config.h. A machine without the system's SDL finds them nowhere else
    install(DIRECTORY ${CMAKE_BINARY_DIR}/${SDL2_DIR}/include/SDL2/
        DESTINATION include/SDL2
        FILES_MATCHING PATTERN "*.h"
    )
    install(FILES ${CMAKE_BINARY_DIR}/${SDL2_DIR}/include-config-$<LOWER_CASE:$<CONFIG>>/SDL2/SDL_config.h
        DESTINATION include/SDL2
    )

    # Install SDL2_mixer headers - be explicit about the path
    install(FILES ${SDL2MIXER_DIR}/include/SDL_mixer.h
        DESTINATION include
    )

    # Install SDL2_net headers
    install(DIRECTORY ${SDL2NET_DIR}/
        DESTINATION include
        FILES_MATCHING PATTERN "*.h"
        PATTERN "CMakeLists.txt" EXCLUDE
        PATTERN "*.c" EXCLUDE
        PATTERN "*.cpp" EXCLUDE
    )

    # Install GLEW headers
    install(DIRECTORY ${GLEW_DIR}/include/
        DESTINATION include
        FILES_MATCHING PATTERN "*.h"
    )

    # Install FreeType headers
    install(DIRECTORY ${TTF_DIR}/include/
        DESTINATION include
        FILES_MATCHING PATTERN "*.h"
    )
endif()

# Create package config files
include(CMakePackageConfigHelpers)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/ColumbaEngineConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY AnyNewerVersion
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ColumbaEngineConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/ColumbaEngineConfig.cmake"
    INSTALL_DESTINATION lib/cmake/ColumbaEngine
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/ColumbaEngineConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/ColumbaEngineConfigVersion.cmake"
    DESTINATION lib/cmake/ColumbaEngine
)

# Only build examples if not building static lib only
if(NOT BUILD_STATIC_LIB AND BUILD_EXAMPLES)
    # Chronicle's sources, shared by its native target, its web target and test_chronicle
    set(CHRONICLE_CORE
        examples/Chronicle/Core/textmetrics.cpp
        examples/Chronicle/Core/motion.cpp
        examples/Chronicle/Core/rulevm.cpp
        examples/Chronicle/Core/factrouter.cpp
        examples/Chronicle/Core/analytics.cpp
        examples/Chronicle/Core/bugreport.cpp
        examples/Chronicle/Core/bugsend.cpp
        examples/Chronicle/Core/platformoffers.cpp
        examples/Chronicle/Core/logring.cpp
        examples/Chronicle/Core/screenshot.cpp
        examples/Chronicle/Scenes/lifesave.cpp
        examples/Chronicle/Scenes/lifescene.cpp
        examples/Chronicle/Scenes/lifewalk.cpp
        examples/Chronicle/Scenes/lifeoptions.cpp
        examples/Chronicle/Scenes/lifereport.cpp
        examples/Chronicle/Core/settings.cpp
        examples/Chronicle/UI/label.cpp
        examples/Chronicle/UI/mark.cpp
        examples/Chronicle/UI/ornament.cpp
        examples/Chronicle/UI/panel.cpp
        examples/Chronicle/UI/focusorder.cpp
        examples/Chronicle/UI/button.cpp
        examples/Chronicle/UI/gloss.cpp
        examples/Chronicle/UI/tabs.cpp
        examples/Chronicle/UI/progressrule.cpp
        examples/Chronicle/UI/statline.cpp
        examples/Chronicle/UI/requirementlist.cpp
        examples/Chronicle/UI/lifeclock.cpp
        examples/Chronicle/UI/activityrow.cpp
        examples/Chronicle/UI/windowmeter.cpp
        examples/Chronicle/UI/resourceledger.cpp
        examples/Chronicle/UI/eventlog.cpp
        examples/Chronicle/UI/placetile.cpp
        examples/Chronicle/UI/factories.cpp
        examples/Chronicle/UI/switch.cpp
        examples/Chronicle/UI/radiocard.cpp
        examples/Chronicle/UI/wordfield.cpp
    )

    # The game's version, as its changelog heads it ("## 0.8 - unreleased: ..." gives "0.8"): the
    # Options page's footer says it. CMake runs again when the changelog changes
    file(STRINGS ${CMAKE_SOURCE_DIR}/examples/Chronicle/CHANGELOG.md CHRONICLE_VERSION_LINE REGEX "^## [0-9]" LIMIT_COUNT 1)
    string(REGEX REPLACE "^## ([0-9][0-9.]*).*" "\\1" CHRONICLE_VERSION "${CHRONICLE_VERSION_LINE}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/examples/Chronicle/CHANGELOG.md)
    set_source_files_properties(examples/Chronicle/Scenes/lifeoptions.cpp PROPERTIES COMPILE_DEFINITIONS "CHRONICLE_VERSION=\"${CHRONICLE_VERSION}\"")
    set_source_files_properties(examples/Chronicle/Core/bugreport.cpp PROPERTIES COMPILE_DEFINITIONS "CHRONICLE_VERSION=\"${CHRONICLE_VERSION}\"")

    set(CHRONICLE_APP
        examples/Chronicle/application.cpp
        examples/Chronicle/Scenes/typespecimen.cpp
        examples/Chronicle/Scenes/devscenes.cpp
        examples/Chronicle/Scenes/labelgallery.cpp
        examples/Chronicle/Scenes/markgallery.cpp
        examples/Chronicle/Scenes/ornamentgallery.cpp
        examples/Chronicle/Scenes/panelgallery.cpp
        examples/Chronicle/Scenes/buttongallery.cpp
        examples/Chronicle/Scenes/tabsglossgallery.cpp
        examples/Chronicle/Scenes/progressgallery.cpp
        examples/Chronicle/Scenes/statgallery.cpp
        examples/Chronicle/Scenes/requirementgallery.cpp
        examples/Chronicle/Scenes/prefabfilegallery.cpp
        examples/Chronicle/Scenes/clockgallery.cpp
        examples/Chronicle/Scenes/activitygallery.cpp
        examples/Chronicle/Scenes/windowgallery.cpp
        examples/Chronicle/Scenes/ledgergallery.cpp
        examples/Chronicle/Scenes/loggallery.cpp
        examples/Chronicle/Scenes/towngallery.cpp
    )

    # Everything Chronicle reads at run time, packed from the source tree under the same paths by
    # the web build and the APK (no WEB_DEFAULT_PRELOAD: nothing comes from the build directory).
    # A file read from a new place has to be added here, or it is missing in the browser and on
    # the device. The textures are the ones res/setupRenderer.pg loads at boot.
    set(CHRONICLE_WEB_FILES
        shader
        res/None.png
        res/logManager.pg
        res/setupRenderer.pg
        res/sysRegister.pg
        res/scripts/ui_loader.pg
        tools/yaml_parser.pg
        res/menu/LightBlueTexture.png
        res/object/cursor.png
        res/object/slider.png
        res/TetrisRes/tiles
        res/font/font.png
        res/font/CormorantGaramond
        res/font/EBGaramond
        res/icons/chronicle
        res/icons/chronicle-ornaments
        res/chronicle/manifest.json
        res/chronicle/tokens.json
        res/chronicle/ui
    )

    # chronicle_compiled_rules(<out-var>)
    #
    # The rules shipped compiled by the native ChronicleRules tool, for a cross tree (web, Android):
    # the game loads their .pgc and compiles nothing at start, and the tool compiles them again
    # whenever a script changes. The tool is CHRONICLE_RULES_COMPILER, or PG_HOST_TREE's
    # ChronicleRules (built there by pg_host_tools first). <out-var> is the folder they are written
    # to, to pack as examples/Chronicle/rules, and <out-var>_STAMP the file touched once they are;
    # the target chronicle_rules makes them. Both are "" without a tool: the rules are then packed
    # as sources, and compiled at every start.
    function(chronicle_compiled_rules out)
        set(CHRONICLE_RULES_COMPILER "" CACHE FILEPATH "The native ChronicleRules tool, to ship Chronicle's rules compiled")

        set(compiler "${CHRONICLE_RULES_COMPILER}")

        if(NOT compiler AND PG_HOST_TREE)
            set(compiler ${PG_HOST_TREE}/ChronicleRules)
            set_property(GLOBAL APPEND PROPERTY PG_HOST_TOOLS ChronicleRules)
        elseif(compiler AND NOT EXISTS ${compiler})
            message(WARNING "Chronicle: CHRONICLE_RULES_COMPILER is ${compiler}, which is not built yet: "
                            "the rules are packed as sources. Build it (make ChronicleRules in its native tree), then run cmake here again.")
            set(compiler "")
        endif()

        if(NOT compiler)
            set(${out} "" PARENT_SCOPE)
            set(${out}_STAMP "" PARENT_SCOPE)
            return()
        endif()

        file(GLOB CHRONICLE_RULE_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/examples/Chronicle/rules/*.pg)

        set(CHRONICLE_RULES_OUT ${CMAKE_CURRENT_BINARY_DIR}/chronicle-rules)
        set(CHRONICLE_RULES_STAMP ${CMAKE_CURRENT_BINARY_DIR}/chronicle-rules.stamp)

        add_custom_command(
            OUTPUT ${CHRONICLE_RULES_STAMP}
            COMMAND ${compiler} ${CMAKE_SOURCE_DIR}/examples/Chronicle/rules ${CHRONICLE_RULES_OUT}
            COMMAND ${CMAKE_COMMAND} -E touch ${CHRONICLE_RULES_STAMP}
            DEPENDS ${CHRONICLE_RULE_SOURCES} ${compiler}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            COMMENT "Compiling the Chronicle rules to ship them"
            VERBATIM
        )
        add_custom_target(chronicle_rules DEPENDS ${CHRONICLE_RULES_STAMP})

        # The host tree's tool is not there before pg_host_tools has built it
        if(NOT CHRONICLE_RULES_COMPILER)
            add_dependencies(chronicle_rules pg_host_tools)
        endif()

        message(STATUS "Chronicle: its rules are shipped compiled by ${compiler}")

        set(${out} ${CHRONICLE_RULES_OUT} PARENT_SCOPE)
        set(${out}_STAMP ${CHRONICLE_RULES_STAMP} PARENT_SCOPE)
    endfunction()

    # A list as the .sz strings of a Vector, one a line: the toolchain records of columba's exports
    function(columba_sz_strings OUT)
        set(text "")
        foreach(item ${ARGN})
            if(NOT text STREQUAL "")
                string(APPEND text ",\n")
            endif()
            string(APPEND text "\t\t__PGSA string {${item}}")
        endforeach()
        set(${OUT} "${text}" PARENT_SCOPE)
    endfunction()

    # The build identity of the bytecode and the commit: a header and a text file generated into the build tree. The
    # target is always out of date so the commit is read at every build; the script rewrites a file only when its
    # content changes, so an unchanged id and commit never force a recompile or a relink.
    set(COLUMBA_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
    add_custom_target(ColumbaBuildId
        COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -DOUT_DIR=${COLUMBA_GENERATED_DIR}
                -P ${CMAKE_SOURCE_DIR}/cmake/ColumbaBuildId.cmake
        BYPRODUCTS ${COLUMBA_GENERATED_DIR}/columba_build_id.h ${COLUMBA_GENERATED_DIR}/columba_build_id.txt
        COMMENT "Computing the columba build identity")

    # Where the prebuilt runners are laid out, one folder per target (runners/<target>/): a web tree puts its runner
    # into the desktop tree's columba, as COLUMBA_WEB_TREE defaults to the user's layout
    if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
        set(COLUMBA_RUNNERS_DEFAULT "${CMAKE_SOURCE_DIR}/release/columba/runners")
    else()
        set(COLUMBA_RUNNERS_DEFAULT "${CMAKE_BINARY_DIR}/columba/runners")
    endif()
    set(COLUMBA_RUNNERS_DIR "${COLUMBA_RUNNERS_DEFAULT}" CACHE PATH "The folder make ColumbaRunners and make ColumbaWebRunners lay the prebuilt runners out in")

    if (${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
        add_executable(GMTK2025 examples/GMTK2025/main.cpp)

        target_include_directories(GMTK2025 PUBLIC examples/GMTK2025)

        target_sources(GMTK2025 PRIVATE
            examples/GMTK2025/application.cpp
            examples/GMTK2025/ribbonmesh.cpp
            examples/GMTK2025/polygonmesh.cpp
        )

        target_link_libraries(GMTK2025 PRIVATE ColumbaEngine)

        set_target_properties(GMTK2025
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(BoxBouncer examples/SimpleBoxBouncer/main.cpp)

        target_include_directories(BoxBouncer PUBLIC examples/SimpleBoxBouncer)

        target_sources(BoxBouncer PRIVATE
            examples/SimpleBoxBouncer/application.cpp
        )

        target_link_libraries(BoxBouncer PRIVATE ColumbaEngine)

        set_target_properties(BoxBouncer
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(RenderingTest examples/RenderingTest/main.cpp)

        target_include_directories(RenderingTest PUBLIC examples/RenderingTest)

        target_sources(RenderingTest PRIVATE
            examples/RenderingTest/application.cpp
        )

        target_link_libraries(RenderingTest PRIVATE ColumbaEngine)

        set_target_properties(RenderingTest
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(IconAtlasTest examples/IconAtlasTest/main.cpp)

        target_include_directories(IconAtlasTest PUBLIC examples/IconAtlasTest)

        target_sources(IconAtlasTest PRIVATE
            examples/IconAtlasTest/application.cpp
        )

        target_link_libraries(IconAtlasTest PRIVATE ColumbaEngine)

        set_target_properties(IconAtlasTest
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(ShapesTest examples/ShapesTest/main.cpp)

        target_include_directories(ShapesTest PUBLIC examples/ShapesTest)

        target_sources(ShapesTest PRIVATE
            examples/ShapesTest/application.cpp
        )

        target_link_libraries(ShapesTest PRIVATE ColumbaEngine)

        set_target_properties(ShapesTest
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(Asteroid examples/Asteroid/main.cpp)

        target_include_directories(Asteroid PUBLIC examples/Asteroid)

        target_sources(Asteroid PRIVATE
            examples/Asteroid/application.cpp
        )

        target_link_libraries(Asteroid PRIVATE ColumbaEngine)

        set_target_properties(Asteroid
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(InvadersBreaker examples/InvadersBreaker/main.cpp)

        target_include_directories(InvadersBreaker PUBLIC examples/InvadersBreaker)

        target_sources(InvadersBreaker PRIVATE
            examples/InvadersBreaker/application.cpp
        )

        target_link_libraries(InvadersBreaker PRIVATE ColumbaEngine)

        set_target_properties(InvadersBreaker
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(VoxelTest examples/VoxelTest/main.cpp)

        target_include_directories(VoxelTest PUBLIC examples/VoxelTest)

        target_sources(VoxelTest PRIVATE
            examples/VoxelTest/application.cpp
            examples/VoxelTest/cubemesh.cpp
            examples/VoxelTest/voxelrenderer.cpp
            examples/VoxelTest/camera3dcontroller.cpp
            examples/VoxelTest/camera3dcontrollereditor.cpp
            examples/VoxelTest/editorsystem.cpp
            examples/VoxelTest/editorui.cpp
            examples/VoxelTest/voxelserializer.cpp
        )

        target_link_libraries(VoxelTest PRIVATE ColumbaEngine)

        set_target_properties(VoxelTest
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(GameDevJs2026 examples/GameDevJs2026/main.cpp)

        target_include_directories(GameDevJs2026 PUBLIC
            examples/GameDevJs2026
            examples/GameDevJs2026/Core
            examples/GameDevJs2026/Registries
            examples/GameDevJs2026/Systems
            examples/GameDevJs2026/UI
        )

        target_sources(GameDevJs2026 PRIVATE
            examples/GameDevJs2026/application.cpp
                        examples/GameDevJs2026/Core/canvasgenerator.cpp
                        examples/GameDevJs2026/Core/saveserialization.cpp
            examples/GameDevJs2026/Registries/inventory.cpp
            examples/GameDevJs2026/Registries/itemregistry.cpp
            examples/GameDevJs2026/Registries/buildingregistry.cpp
            examples/GameDevJs2026/Registries/reciperegistry.cpp
            examples/GameDevJs2026/Registries/missionregistry.cpp
                        examples/GameDevJs2026/Systems/gridsystem.cpp
            examples/GameDevJs2026/Systems/gamesystem.cpp
            examples/GameDevJs2026/Systems/minersystem.cpp
            examples/GameDevJs2026/Systems/transportsystem.cpp
            examples/GameDevJs2026/Systems/insertersystem.cpp
            examples/GameDevJs2026/Systems/craftingsystem.cpp
            examples/GameDevJs2026/Systems/storagesystem.cpp
            examples/GameDevJs2026/Systems/handcraftingsystem.cpp
            examples/GameDevJs2026/Systems/playerinventory.cpp
            examples/GameDevJs2026/Systems/manualmining.cpp
            examples/GameDevJs2026/Systems/depotsystem.cpp
            examples/GameDevJs2026/UI/hotbarsystem.cpp
            examples/GameDevJs2026/UI/inventoryui.cpp
            examples/GameDevJs2026/UI/minerui.cpp
            examples/GameDevJs2026/UI/craftingui.cpp
            examples/GameDevJs2026/UI/recipemachineuibase.cpp
            examples/GameDevJs2026/UI/machineuicoordinator.cpp
            examples/GameDevJs2026/UI/storageui.cpp
            examples/GameDevJs2026/UI/tooltipsystem.cpp
            examples/GameDevJs2026/UI/tutorialsystem.cpp
            examples/GameDevJs2026/UI/spotlightoverlaysystem.cpp
            examples/GameDevJs2026/UI/tileinspectorsystem.cpp
            examples/GameDevJs2026/Systems/placementoverlaysystem.cpp
            examples/GameDevJs2026/UI/machinedemosystem.cpp
            examples/GameDevJs2026/UI/depotui.cpp
            examples/GameDevJs2026/UI/hudbarsystem.cpp
            examples/GameDevJs2026/Systems/missionsystem.cpp
            examples/GameDevJs2026/Systems/analyticssystem.cpp
            examples/GameDevJs2026/UI/missionui.cpp
            examples/GameDevJs2026/UI/slotsystem.cpp
        )

        target_link_libraries(GameDevJs2026 PRIVATE ColumbaEngine)

        set_target_properties(GameDevJs2026
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -s SAFE_HEAP=1 ${USE_FLAGS} ${WEB_DEFAULT_PRELOAD}")

        ###

        add_executable(Chronicle examples/Chronicle/main.cpp)

        target_include_directories(Chronicle PUBLIC examples/Chronicle examples/Chronicle/Core examples/Chronicle/Scenes)

        target_sources(Chronicle PRIVATE
            ${CHRONICLE_APP}
            ${CHRONICLE_CORE}
        )

        target_link_libraries(Chronicle PRIVATE ColumbaEngine)

        # 1 MB of stack for the main thread and for each worker: the default is 64 KB, and the
        # rules are compiled and the pages built from the ECS workers (from the main thread
        # without WEB_THREADS).
        # SAFE_HEAP checks every memory access, a debugging aid the other web examples link with.
        # Without threads the whole game runs in the frame callback and it costs too much there.
        if(WEB_THREADS)
            set(CHRONICLE_WEB_HEAP_CHECK "-s SAFE_HEAP=1")
        else()
            set(CHRONICLE_WEB_HEAP_CHECK "")
        endif()

        set_target_properties(Chronicle
            PROPERTIES SUFFIX ".html"
            LINK_FLAGS "${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 ${CHRONICLE_WEB_HEAP_CHECK} -sSTACK_SIZE=1048576 -sDEFAULT_PTHREAD_STACK_SIZE=1048576 ${USE_FLAGS}")

        # What it reads is CHRONICLE_WEB_FILES (above). The rules are shipped compiled when the
        # native ChronicleRules tool is given (chronicle_compiled_rules); without it their sources
        # are packed, and the browser compiles them at every start.
        chronicle_compiled_rules(CHRONICLE_RULES_OUT)

        if(CHRONICLE_RULES_OUT)
            add_dependencies(Chronicle chronicle_rules)

            target_link_options(Chronicle PRIVATE "--preload-file=${CHRONICLE_RULES_OUT}@examples/Chronicle/rules")
            set_property(TARGET Chronicle APPEND PROPERTY LINK_DEPENDS ${CHRONICLE_RULES_OUT_STAMP})
        else()
            list(APPEND CHRONICLE_WEB_FILES examples/Chronicle/rules)

            # Nor the tool that stands with the rules: the game never loads it
            target_link_options(Chronicle PRIVATE "--exclude-file=*depgraph.pg")

            message(STATUS "Chronicle: the web build compiles its rules in the browser (no CHRONICLE_RULES_COMPILER)")
        endif()

        foreach(WEB_FILE ${CHRONICLE_WEB_FILES})
            target_link_options(Chronicle PRIVATE "--preload-file=${CMAKE_SOURCE_DIR}/${WEB_FILE}@${WEB_FILE}")

            # No compiled script is packed from the source tree, where one may be stale: what has a
            # source is compiled from it in the browser (the shipped rules come from the build tree)
            target_link_options(Chronicle PRIVATE "--exclude-file=${CMAKE_SOURCE_DIR}/${WEB_FILE}/*.pgc")

            # The pack is made at link time: link again when one of its files changes
            if(IS_DIRECTORY ${CMAKE_SOURCE_DIR}/${WEB_FILE})
                file(GLOB_RECURSE WEB_FILE_DEPENDS ${CMAKE_SOURCE_DIR}/${WEB_FILE}/*)
                list(FILTER WEB_FILE_DEPENDS EXCLUDE REGEX "\\.pgc$")
            else()
                set(WEB_FILE_DEPENDS ${CMAKE_SOURCE_DIR}/${WEB_FILE})
            endif()

            set_property(TARGET Chronicle APPEND PROPERTY LINK_DEPENDS ${WEB_FILE_DEPENDS})
        endforeach()

        # What is published: chronicle-web/ and chronicle-web.zip, the page and the three files it loads
        # The page is told whether the build needs threads: without them it starts on any page
        if(WEB_THREADS)
            set(CHRONICLE_WEB_NEEDS_THREADS "true")
        else()
            set(CHRONICLE_WEB_NEEDS_THREADS "false")
        endif()

        # The page is written when the game is packed, with the stamp of the three files it loads
        add_custom_target(ChronicleWeb
            COMMAND ${CMAKE_COMMAND} -E make_directory chronicle-web
            COMMAND ${CMAKE_COMMAND} -E copy Chronicle.js Chronicle.wasm Chronicle.data chronicle-web
            COMMAND ${CMAKE_COMMAND} -DTEMPLATE=${CMAKE_SOURCE_DIR}/examples/Chronicle/web/index.html.in -DOUT=${CMAKE_CURRENT_BINARY_DIR}/chronicle-web/index.html -DFILES=${CMAKE_CURRENT_BINARY_DIR}/chronicle-web -DNEEDS_THREADS=${CHRONICLE_WEB_NEEDS_THREADS} -P ${CMAKE_SOURCE_DIR}/examples/Chronicle/web/packpage.cmake
            COMMAND ${CMAKE_COMMAND} -E chdir chronicle-web ${CMAKE_COMMAND} -E tar cf ../chronicle-web.zip --format=zip index.html Chronicle.js Chronicle.wasm Chronicle.data
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            COMMENT "Packing chronicle-web.zip"
            VERBATIM
        )
        add_dependencies(ChronicleWeb Chronicle)

        ###

        # columba --export-web: the runner as a library each export links with its program and its natives,
        # and the record a desktop columba reads to compile and link them as this tree does
        add_library(ColumbaWebRunnerLibrary STATIC
            examples/Columba/application.cpp
            examples/Columba/playground.cpp
            examples/Columba/runneroptions.cpp
            examples/Columba/webprogram.cpp
            examples/Columba/webmain.cpp
        )
        set_target_properties(ColumbaWebRunnerLibrary PROPERTIES OUTPUT_NAME ColumbaWebRunner)
        target_include_directories(ColumbaWebRunnerLibrary PUBLIC examples/Columba)
        target_link_libraries(ColumbaWebRunnerLibrary PUBLIC ColumbaEngine)

        # make ColumbaWebRunner: the runner and its engine, then the stamp of the tree's last build. An export
        # compiles against headers older than it: the runner's archive is not remade when only its engine changed,
        # so its time cannot tell
        add_custom_target(ColumbaWebRunner
            COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/export/columba_web_built.stamp
            COMMENT "Stamping the web runner's build for columba --export-web"
            VERBATIM
        )
        add_dependencies(ColumbaWebRunner ColumbaWebRunnerLibrary)

        string(TOUPPER "${CMAKE_BUILD_TYPE}" COLUMBA_WEB_BUILD_TYPE)

        # The compile: the tree's flags, then the runner's definitions and include folders (its engine's among
        # them), each prefixed when there is one
        separate_arguments(COLUMBA_WEB_CXX_FLAGS UNIX_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${COLUMBA_WEB_BUILD_TYPE}} ${CMAKE_CXX17_EXTENSION_COMPILE_OPTION}")
        columba_sz_strings(COLUMBA_WEB_CXX_FLAGS_SZ ${COLUMBA_WEB_CXX_FLAGS})

        set(COLUMBA_WEB_ITEM "$<COMMA>\n\t\t__PGSA string {")
        set(COLUMBA_WEB_DEFINITIONS "$<TARGET_PROPERTY:ColumbaWebRunnerLibrary,COMPILE_DEFINITIONS>")
        set(COLUMBA_WEB_INCLUDES "$<TARGET_PROPERTY:ColumbaWebRunnerLibrary,INCLUDE_DIRECTORIES>")
        string(APPEND COLUMBA_WEB_CXX_FLAGS_SZ
            "$<$<BOOL:${COLUMBA_WEB_DEFINITIONS}>:${COLUMBA_WEB_ITEM}-D$<JOIN:${COLUMBA_WEB_DEFINITIONS},}${COLUMBA_WEB_ITEM}-D>}>"
            "$<$<BOOL:${COLUMBA_WEB_INCLUDES}>:${COLUMBA_WEB_ITEM}-I$<JOIN:${COLUMBA_WEB_INCLUDES},}${COLUMBA_WEB_ITEM}-I>}>")

        # The link: what Chronicle links with, without SAFE_HEAP (a debugging aid that costs too much). The stacks
        # are a desktop thread's, 8 MB: a system built from main.pg runs its init hook (a VM set up and run) from
        # inside main.pg's own run, deeper than 1 MB holds
        separate_arguments(COLUMBA_WEB_LINK_FLAGS UNIX_COMMAND
            "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${COLUMBA_WEB_BUILD_TYPE}} ${CMAKE_EXE_LINKER_FLAGS} ${WEB_RUNTIME_LINK} -s ALLOW_MEMORY_GROWTH=1 -s USE_WEBGL2=1 -s FULL_ES3=1 -sSTACK_SIZE=8388608 -sDEFAULT_PTHREAD_STACK_SIZE=8388608 ${USE_FLAGS}")
        columba_sz_strings(COLUMBA_WEB_LINK_FLAGS_SZ ${COLUMBA_WEB_LINK_FLAGS})

        # The engine's files, packed under /engine where the web main looks for them
        set(COLUMBA_WEB_ENGINE_FILES
            "${CMAKE_SOURCE_DIR}/examples/Columba/engine/res@/engine/res"
            "${CMAKE_SOURCE_DIR}/res/None.png@/engine/res/None.png"
            "${CMAKE_SOURCE_DIR}/res/font/Inter/static/Inter_24pt-Regular.ttf@/engine/res/font/Inter_24pt-Regular.ttf"
            "${CMAKE_SOURCE_DIR}/shader@/engine/shader")
        columba_sz_strings(COLUMBA_WEB_ENGINE_FILES_SZ ${COLUMBA_WEB_ENGINE_FILES})

        if(WEB_THREADS)
            set(COLUMBA_WEB_THREADS true)
        else()
            set(COLUMBA_WEB_THREADS false)
        endif()

        file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/export/columba_web_toolchain.sz CONTENT
"1.0.0
toolchain: WebToolchain {
\ttree: __PGSA string {${CMAKE_BINARY_DIR}},
\tcompiler: __PGSA string {${CMAKE_CXX_COMPILER}},
\tcompileFlags: Vector {
${COLUMBA_WEB_CXX_FLAGS_SZ}
\t},
\tlinkInputs: Vector {
\t\t__PGSA string {$<TARGET_FILE:ColumbaWebRunnerLibrary>},
\t\t__PGSA string {$<TARGET_FILE:ColumbaEngine>}
\t},
\tlinkFlags: Vector {
${COLUMBA_WEB_LINK_FLAGS_SZ}
\t},
\tengineFiles: Vector {
${COLUMBA_WEB_ENGINE_FILES_SZ}
\t},
\tthreads: __PGSA bool {${COLUMBA_WEB_THREADS}}
}
")

        # The prebuilt web runner of a downloaded columba, which cannot compile nor link: webmain.cpp with
        # COLUMBA_PREBUILT_RUNNER, so that it reads the program's settings from /program/program.sz, linked as an
        # export is, the engine's files packed at /engine (columba.data). The page an export writes loads the program's
        # own pack before main runs, with the file system and the run dependencies the runtime exports. It is not
        # part of a plain make: make ColumbaWebRunners builds it
        add_executable(ColumbaPrebuiltWeb EXCLUDE_FROM_ALL
            examples/Columba/application.cpp
            examples/Columba/playground.cpp
            examples/Columba/runneroptions.cpp
            examples/Columba/webprogram.cpp
            examples/Columba/webmain.cpp
        )
        target_include_directories(ColumbaPrebuiltWeb PRIVATE examples/Columba)
        target_compile_definitions(ColumbaPrebuiltWeb PRIVATE COLUMBA_PREBUILT_RUNNER)
        target_link_libraries(ColumbaPrebuiltWeb PRIVATE ColumbaEngine)

        # columba.js, columba.wasm and columba.data, in a folder of their own: the playground has the same names
        set_target_properties(ColumbaPrebuiltWeb PROPERTIES
            OUTPUT_NAME columba
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/prebuilt)

        # As one string: link options would fold the "-s" of each "-s NAME=1" pair
        string(REPLACE ";" " " COLUMBA_PREBUILT_WEB_LINK_FLAGS "${COLUMBA_WEB_LINK_FLAGS}")
        set_target_properties(ColumbaPrebuiltWeb PROPERTIES LINK_FLAGS
            "${COLUMBA_PREBUILT_WEB_LINK_FLAGS} -sEXPORTED_RUNTIME_METHODS=FS,addRunDependency,removeRunDependency")

        foreach(COLUMBA_ENGINE_FILE ${COLUMBA_WEB_ENGINE_FILES})
            target_link_options(ColumbaPrebuiltWeb PRIVATE "--preload-file=${COLUMBA_ENGINE_FILE}")
        endforeach()

        # The pack is made at link time: link again when one of the engine's files changes
        file(GLOB_RECURSE COLUMBA_PREBUILT_WEB_DEPENDS
            ${CMAKE_SOURCE_DIR}/examples/Columba/engine/res/*
            ${CMAKE_SOURCE_DIR}/shader/*)
        list(APPEND COLUMBA_PREBUILT_WEB_DEPENDS
            ${CMAKE_SOURCE_DIR}/res/None.png
            ${CMAKE_SOURCE_DIR}/res/font/Inter/static/Inter_24pt-Regular.ttf)
        set_property(TARGET ColumbaPrebuiltWeb APPEND PROPERTY LINK_DEPENDS ${COLUMBA_PREBUILT_WEB_DEPENDS})

        if(WEB_THREADS)
            set(COLUMBA_RUNNER_TARGET web)
        else()
            set(COLUMBA_RUNNER_TARGET web-nothreads)
        endif()

        set(COLUMBA_RUNNER_OUT "${COLUMBA_RUNNERS_DIR}/${COLUMBA_RUNNER_TARGET}")

        # make ColumbaWebRunners: runners/web/ (or web-nothreads/) made anew, the three files the page loads, the
        # page's template, the third-party notices an exported page carries and the runner's record, runner.sz
        add_custom_target(ColumbaWebRunners
            COMMAND ${CMAKE_COMMAND} -E remove_directory ${COLUMBA_RUNNER_OUT}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${COLUMBA_RUNNER_OUT}
            COMMAND ${CMAKE_COMMAND} -E copy
                    $<TARGET_FILE_DIR:ColumbaPrebuiltWeb>/columba.js
                    $<TARGET_FILE_DIR:ColumbaPrebuiltWeb>/columba.wasm
                    $<TARGET_FILE_DIR:ColumbaPrebuiltWeb>/columba.data
                    ${CMAKE_SOURCE_DIR}/examples/Columba/web/index.html.in
                    ${CMAKE_SOURCE_DIR}/examples/Columba/download/THIRD-PARTY.md
                    ${COLUMBA_RUNNER_OUT}
            COMMAND ${CMAKE_COMMAND} -DBUILD_ID_FILE=${COLUMBA_GENERATED_DIR}/columba_build_id.txt
                    -DTARGET=${COLUMBA_RUNNER_TARGET} -DTHREADS=${COLUMBA_WEB_THREADS} -DOUT=${COLUMBA_RUNNER_OUT}/runner.sz
                    -P ${CMAKE_SOURCE_DIR}/cmake/ColumbaRunnerRecord.cmake
            COMMENT "Laying out the prebuilt web runner in ${COLUMBA_RUNNER_OUT}"
            VERBATIM
        )
        add_dependencies(ColumbaWebRunners ColumbaPrebuiltWeb ColumbaBuildId)

        # The script playground's runner: the export's link and engine pack, a fixed program, no ECS threads (its
        # frame is sandboxed, with no cross-origin isolation). It does not link ColumbaWebRunnerLibrary: that holds
        # webmain.cpp, which defines main
        if(NOT WEB_THREADS)
            add_executable(ColumbaPlayground
                examples/Columba/application.cpp
                examples/Columba/playground.cpp
                examples/Columba/runneroptions.cpp
                examples/Columba/webprogram.cpp
                examples/Columba/playgroundmain.cpp
            )
            target_include_directories(ColumbaPlayground PRIVATE examples/Columba)
            target_link_libraries(ColumbaPlayground PRIVATE ColumbaEngine)

            # columba.js, columba.wasm and columba.data, the names the runner frame loads
            set_target_properties(ColumbaPlayground PROPERTIES OUTPUT_NAME columba)

            # As one string: link options would fold the "-s" of each "-s NAME=1" pair
            string(REPLACE ";" " " COLUMBA_PLAYGROUND_LINK_FLAGS "${COLUMBA_WEB_LINK_FLAGS}")
            set_target_properties(ColumbaPlayground PROPERTIES LINK_FLAGS "${COLUMBA_PLAYGROUND_LINK_FLAGS}")

            target_link_options(ColumbaPlayground PRIVATE
                "--preload-file=${CMAKE_SOURCE_DIR}/examples/Columba/engine/res@/engine/res"
                "--preload-file=${CMAKE_SOURCE_DIR}/res/None.png@/engine/res/None.png"
                "--preload-file=${CMAKE_SOURCE_DIR}/res/font/Inter/static/Inter_24pt-Regular.ttf@/engine/res/font/Inter_24pt-Regular.ttf"
                "--preload-file=${CMAKE_SOURCE_DIR}/shader@/engine/shader")

            # What the page serves: the playground folder as it is now (later files join it), without its checks,
            # and the three files the frame loads
            add_custom_target(ColumbaPlaygroundWeb
                COMMAND ${CMAKE_COMMAND} -E remove_directory playground-web
                COMMAND ${CMAKE_COMMAND} -E make_directory playground-web
                COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/examples/Columba/playground playground-web
                COMMAND ${CMAKE_COMMAND} -DDIR=${CMAKE_CURRENT_BINARY_DIR}/playground-web -P ${CMAKE_SOURCE_DIR}/examples/Columba/playground_prune.cmake
                COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE_DIR:ColumbaPlayground>/columba.js $<TARGET_FILE_DIR:ColumbaPlayground>/columba.wasm $<TARGET_FILE_DIR:ColumbaPlayground>/columba.data playground-web
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                COMMENT "Packing playground-web"
                VERBATIM
            )
            add_dependencies(ColumbaPlaygroundWeb ColumbaPlayground)
        endif()

    else()
        if (BUILD_EDITOR)
            # The editor's logic with no window: project, undo history and its commands, asset import
            add_library(ColumbaEditorCore STATIC
                src/Editor/Core/history.cpp
                src/Editor/Core/commands.cpp
                src/Editor/Core/editorcore.cpp
                src/Editor/Core/editorproject.cpp
                src/Editor/Core/scenesession.cpp
                src/Editor/Core/assetimport.cpp
            )

            target_include_directories(ColumbaEditorCore PUBLIC src/Editor)
            target_link_libraries(ColumbaEditorCore PUBLIC ColumbaEngine)

            add_executable(test_editor test/maintest.cc)

            target_sources(test_editor PRIVATE
                test/editor/history.cc
                test/editor/editorcore.cc
                test/editor/project.cc
                test/editor/snapping.cc
                test/editor/assetimport.cc
                test/editor/sample.cc
                src/Editor/Gui/sceneview.cpp
            )

            target_include_directories(test_editor PRIVATE test test/editor)
            target_link_libraries(test_editor PRIVATE gtest gtest_main ColumbaEditorCore)

            add_executable(ColumbaEngineEditor src/main.cpp)

            target_include_directories(ColumbaEngineEditor PUBLIC src/Editor)

            target_sources(ColumbaEngineEditor PRIVATE
                src/application.cpp
                src/application.h
                src/Editor/Gui/contextmenu.cpp
                src/Editor/Gui/inspector.cpp
                src/Editor/Gui/entitylist.cpp
                src/Editor/Gui/projectmanager.cpp
                src/Editor/Gui/sceneview.cpp
                src/Editor/Gui/startscreen.cpp
                src/Editor/Gui/assetpanel.cpp
            )

            target_link_libraries(ColumbaEngineEditor PRIVATE ColumbaEditorCore)
        endif()

        add_executable(GameOff examples/GameOff/main.cpp)

        # configure_file(res/main.pg nexus.pg COPYONLY)

        target_include_directories(GameOff PUBLIC examples/GameOff)

        target_sources(GameOff PRIVATE
            examples/GameOff/application.cpp
            examples/GameOff/character.cpp
            examples/GameOff/characustomizationscene.cpp
            examples/GameOff/fightscene.cpp
            examples/GameOff/inventory.cpp
            examples/GameOff/item.cpp
            examples/GameOff/location.cpp
            examples/GameOff/locationscene.cpp
            examples/GameOff/mainscene.cpp
            examples/GameOff/managenerator.cpp
            examples/GameOff/nexusbindings.cpp
            examples/GameOff/nexusmodule.cpp
            examples/GameOff/nexusscene.cpp
            examples/GameOff/skilltree.cpp
            examples/GameOff/passives.cpp
            examples/GameOff/spells.cpp
            examples/GameOff/theme.cpp
        )

        target_link_libraries(GameOff PRIVATE ColumbaEngine)

        pg_add_game(PixelJam examples/PixelJam/main.cpp)

        target_include_directories(PixelJam PUBLIC examples/PixelJam)

        target_sources(PixelJam PRIVATE
            examples/PixelJam/application.cpp
            examples/PixelJam/Characters/enemy.cpp
            examples/PixelJam/Characters/player.cpp
            examples/PixelJam/config.cpp
            examples/PixelJam/Tiled_Lib/TiledLoader.cpp
            examples/PixelJam/Tiled_Lib/TileMapAtlasLoader.cpp
            examples/PixelJam/Room/room.cpp
        )

        target_link_libraries(PixelJam PRIVATE ColumbaEngine)

        add_executable(TugOfWar examples/TugOfWar/main.cpp)

        target_include_directories(TugOfWar PUBLIC examples/TugOfWar)

        target_sources(TugOfWar PRIVATE
            examples/TugOfWar/application.cpp
        )

        target_link_libraries(TugOfWar PRIVATE ColumbaEngine)

        ###

        add_executable(SimpleClientServer examples/SimpleClientServer/main.cpp)

        target_sources(SimpleClientServer PRIVATE
            examples/SimpleClientServer/application.cpp
        )

        target_link_libraries(SimpleClientServer PRIVATE ColumbaEngine)

        ###

        add_executable(BasicTerminal examples/BasicTerminal/main.cpp)

        target_include_directories(BasicTerminal PUBLIC examples/BasicTerminal)

        target_sources(BasicTerminal PRIVATE
            examples/BasicTerminal/application.cpp
        )

        target_link_libraries(BasicTerminal PRIVATE ColumbaEngine)

        ###

        pg_add_game(EmptyApp examples/EmptyAppTemplate/main.cpp)

        target_include_directories(EmptyApp PUBLIC examples/EmptyAppTemplate)

        target_sources(EmptyApp PRIVATE
            examples/EmptyAppTemplate/application.cpp
        )

        target_link_libraries(EmptyApp PRIVATE ColumbaEngine)

        # Its APK on Android (cmake/ColumbaAndroid.cmake): the engine's files, and the textures
        # res/setupRenderer.pg loads at start
        pg_android_app(EmptyApp
            PACKAGE     com.columba.emptyapp
            LABEL       "Empty App"
            ORIENTATION landscape
            ASSETS      shader res/None.png res/logManager.pg res/setupRenderer.pg res/sysRegister.pg
                        res/menu/LightBlueTexture.png res/object/cursor.png res/object/slider.png
                        res/TetrisRes/tiles res/font/font.png
        )

        ###

        add_executable(GMTK2025 examples/GMTK2025/main.cpp)

        target_include_directories(GMTK2025 PUBLIC examples/GMTK2025)

        target_sources(GMTK2025 PRIVATE
            examples/GMTK2025/application.cpp
            examples/GMTK2025/ribbonmesh.cpp
            examples/GMTK2025/polygonmesh.cpp
        )

        target_link_libraries(GMTK2025 PRIVATE ColumbaEngine)

        ###

        pg_add_game(InvadersBreaker examples/InvadersBreaker/main.cpp)

        target_include_directories(InvadersBreaker PUBLIC examples/InvadersBreaker)

        target_sources(InvadersBreaker PRIVATE
            examples/InvadersBreaker/application.cpp
        )

        target_link_libraries(InvadersBreaker PRIVATE ColumbaEngine)

        # Its APK on Android, the proving game for sound: the engine's files and the textures
        # res/setupRenderer.pg loads at start, then its three fonts, its music and its effects
        pg_android_app(InvadersBreaker
            PACKAGE     com.columba.invadersbreaker
            LABEL       "Invaders Breaker"
            ORIENTATION landscape
            ASSETS      shader res/None.png res/logManager.pg res/setupRenderer.pg res/sysRegister.pg
                        res/menu/LightBlueTexture.png res/object/cursor.png res/object/slider.png
                        res/TetrisRes/tiles res/font/font.png
                        res/font/Inter/static/Inter_28pt-Light.ttf
                        res/font/Inter/static/Inter_28pt-Bold.ttf
                        res/font/Inter/static/Inter_28pt-Italic.ttf
                        res/audio/gm.ogg res/audio/powerup.ogg
                        res/audio/SFX/Enemy_Hurt.ogg res/audio/SFX/Player_Hurt.ogg
        )

        ###

        add_executable(BoxBouncer examples/SimpleBoxBouncer/main.cpp)

        target_include_directories(BoxBouncer PUBLIC examples/SimpleBoxBouncer)

        target_sources(BoxBouncer PRIVATE
            examples/SimpleBoxBouncer/application.cpp
        )

        target_link_libraries(BoxBouncer PRIVATE ColumbaEngine)

        ###

        add_executable(RenderingTest examples/RenderingTest/main.cpp)

        target_include_directories(RenderingTest PUBLIC examples/RenderingTest)

        target_sources(RenderingTest PRIVATE
            examples/RenderingTest/application.cpp
        )

        target_link_libraries(RenderingTest PRIVATE ColumbaEngine)

        ###

        add_executable(IconAtlasTest examples/IconAtlasTest/main.cpp)

        target_include_directories(IconAtlasTest PUBLIC examples/IconAtlasTest)

        target_sources(IconAtlasTest PRIVATE
            examples/IconAtlasTest/application.cpp
        )

        target_link_libraries(IconAtlasTest PRIVATE ColumbaEngine)

        ###

        add_executable(ShapesTest examples/ShapesTest/main.cpp)

        target_include_directories(ShapesTest PUBLIC examples/ShapesTest)

        target_sources(ShapesTest PRIVATE
            examples/ShapesTest/application.cpp
        )

        target_link_libraries(ShapesTest PRIVATE ColumbaEngine)

        ###

        add_executable(Asteroid examples/Asteroid/main.cpp)

        target_include_directories(Asteroid PUBLIC examples/Asteroid)

        target_sources(Asteroid PRIVATE
            examples/Asteroid/application.cpp
        )

        target_link_libraries(Asteroid PRIVATE ColumbaEngine)

        ###

        add_executable(Columba examples/Columba/main.cpp)
        set_target_properties(Columba PROPERTIES
            OUTPUT_NAME columba
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/columba)
        target_include_directories(Columba PUBLIC examples/Columba)
        target_include_directories(Columba PRIVATE ${COLUMBA_GENERATED_DIR})
        add_dependencies(Columba ColumbaBuildId)
        target_sources(Columba PRIVATE
            examples/Columba/application.cpp
            examples/Columba/playground.cpp
            examples/Columba/runneroptions.cpp
            examples/Columba/webprogram.cpp
            examples/Columba/webtoolchain.cpp
            examples/Columba/programexport.cpp
            examples/Columba/targz.cpp
            src/Engine/Helpers/osmodule.cpp
            src/Engine/Helpers/process.cpp
        )
        target_link_libraries(Columba PRIVATE ColumbaEngine)

        # columba --export-web: the web trees whose records (export/columba_web_toolchain.sz) it compiles and
        # links with, and this tree's PgCompilerBootstrap that writes the natives' C++
        set(COLUMBA_WEB_TREE "${CMAKE_SOURCE_DIR}/em" CACHE PATH "The web build tree with threads that columba --export-web links with")
        set(COLUMBA_WEB_NOTHREADS_TREE "${CMAKE_SOURCE_DIR}/em-nothreads" CACHE PATH "The web build tree without threads that columba --export-web --no-threads links with")

        # A cross-compiled tree (Android) has no PgCompilerBootstrap nor PgExportCore: its columba exports nothing
        set(COLUMBA_EXPORT_DEFINITIONS "")
        set(COLUMBA_EXPORT_LIBRARIES "")

        if(TARGET PgCompilerBootstrap AND TARGET PgExportCore)
            set(COLUMBA_EXPORT_DEFINITIONS
                COLUMBA_WEB_EXPORT
                COLUMBA_WEB_TREE="${COLUMBA_WEB_TREE}"
                COLUMBA_WEB_NOTHREADS_TREE="${COLUMBA_WEB_NOTHREADS_TREE}"
                COLUMBA_DESKTOP_TREE="${CMAKE_BINARY_DIR}"
                COLUMBA_BOOTSTRAP="$<TARGET_FILE:PgCompilerBootstrap>"
                COLUMBA_GEN_NATIVES="${CMAKE_SOURCE_DIR}/tools/gen_natives.pg"
                PG_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
            set(COLUMBA_EXPORT_LIBRARIES PgExportCore)

            # columba --export: the runner as a library each desktop export links with its program and its natives,
            # and the record columba reads to compile and link them as this tree does
            add_library(ColumbaDesktopRunnerLibrary STATIC
                examples/Columba/application.cpp
                examples/Columba/playground.cpp
                examples/Columba/runneroptions.cpp
                examples/Columba/webprogram.cpp
                examples/Columba/desktopmain.cpp
                src/Engine/Helpers/osmodule.cpp
                src/Engine/Helpers/process.cpp
            )
            set_target_properties(ColumbaDesktopRunnerLibrary PROPERTIES OUTPUT_NAME ColumbaDesktopRunner)
            target_include_directories(ColumbaDesktopRunnerLibrary PUBLIC examples/Columba)
            target_link_libraries(ColumbaDesktopRunnerLibrary PUBLIC ColumbaEngine)

            # make ColumbaDesktopRunner: the runner and its engine, then the stamp of the tree's last build
            add_custom_target(ColumbaDesktopRunner
                COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/export/columba_desktop_built.stamp
                COMMENT "Stamping the desktop runner's build for columba --export"
                VERBATIM
            )
            add_dependencies(ColumbaDesktopRunner ColumbaDesktopRunnerLibrary)

            # An export runs on any recent Linux, or any Windows with MinGW-w64: libpng and zlib linked in, the C++
            # runtime too (on Windows winpthread as well, so the folder holds no DLL)
            if(WIN32)
                find_library(COLUMBA_EXPORT_PNG NAMES libpng16.a libpng.a)
            else()
                find_library(COLUMBA_EXPORT_PNG libpng16.a)
            endif()
            find_library(COLUMBA_EXPORT_Z libz.a)

            # The in-tree freetype links what it finds of bzip2, brotli and harfbuzz: the record does not list them, and
            # they would be system libraries a friend's machine lacks. Found and not disabled, the export cannot link
            set(COLUMBA_DESKTOP_BLOCKER "")

            if(WIN32 AND NOT MINGW)
                set(COLUMBA_DESKTOP_BLOCKER "the Windows export compiles and links with MinGW-w64's g++, not ${CMAKE_CXX_COMPILER_ID}")
            elseif((NOT COLUMBA_EXPORT_PNG OR NOT COLUMBA_EXPORT_Z) AND WIN32)
                set(COLUMBA_DESKTOP_BLOCKER "it needs MinGW's static libpng.a and libz.a (MSYS2: pacman -S mingw-w64-x86_64-libpng mingw-w64-x86_64-zlib)")
            elseif(NOT COLUMBA_EXPORT_PNG OR NOT COLUMBA_EXPORT_Z)
                set(COLUMBA_DESKTOP_BLOCKER "it needs the static libpng16.a and libz.a (apt install libpng-dev zlib1g-dev)")
            elseif((BZIP2_LIBRARY_RELEASE AND NOT FT_DISABLE_BZIP2) OR (BROTLIDEC_LIBRARIES AND NOT FT_DISABLE_BROTLI)
                   OR (HarfBuzz_LIBRARY AND NOT FT_DISABLE_HARFBUZZ))
                set(COLUMBA_DESKTOP_BLOCKER "freetype found bzip2, brotli or harfbuzz, which an export does not link: configure with -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_BROTLI=ON -DFT_DISABLE_HARFBUZZ=ON")
            endif()

            if(COLUMBA_DESKTOP_BLOCKER)
                message(WARNING "columba --export: ${COLUMBA_DESKTOP_BLOCKER}. No desktop record written, and no prebuilt desktop runner (make ColumbaRunners)")

                # A record of an earlier configure would pass for this one's
                file(REMOVE ${CMAKE_BINARY_DIR}/export/columba_desktop_toolchain.sz)
            else()
                string(TOUPPER "${CMAKE_BUILD_TYPE}" COLUMBA_DESKTOP_BUILD_TYPE)

                separate_arguments(COLUMBA_DESKTOP_CXX_FLAGS UNIX_COMMAND "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${COLUMBA_DESKTOP_BUILD_TYPE}} ${CMAKE_CXX17_EXTENSION_COMPILE_OPTION}")
                columba_sz_strings(COLUMBA_DESKTOP_CXX_FLAGS_SZ ${COLUMBA_DESKTOP_CXX_FLAGS})

                set(COLUMBA_DESKTOP_ITEM "$<COMMA>\n\t\t__PGSA string {")
                set(COLUMBA_DESKTOP_DEFINITIONS "$<TARGET_PROPERTY:ColumbaDesktopRunnerLibrary,COMPILE_DEFINITIONS>")
                set(COLUMBA_DESKTOP_INCLUDES "$<TARGET_PROPERTY:ColumbaDesktopRunnerLibrary,INCLUDE_DIRECTORIES>")
                string(APPEND COLUMBA_DESKTOP_CXX_FLAGS_SZ
                    "$<$<BOOL:${COLUMBA_DESKTOP_DEFINITIONS}>:${COLUMBA_DESKTOP_ITEM}-D$<JOIN:${COLUMBA_DESKTOP_DEFINITIONS},}${COLUMBA_DESKTOP_ITEM}-D>}>"
                    "$<$<BOOL:${COLUMBA_DESKTOP_INCLUDES}>:${COLUMBA_DESKTOP_ITEM}-I$<JOIN:${COLUMBA_DESKTOP_INCLUDES},}${COLUMBA_DESKTOP_ITEM}-I>}>")

                # What Columba links, in its order (its link.txt), static libpng and zlib in place of the system's
                set(COLUMBA_DESKTOP_INPUTS
                    "$<TARGET_FILE:ColumbaDesktopRunnerLibrary>"
                    "$<TARGET_FILE:ColumbaEngine>")

                if(TARGET SDL2::SDL2main)
                    list(APPEND COLUMBA_DESKTOP_INPUTS "$<TARGET_LINKER_FILE:SDL2::SDL2main>")
                endif()

                # SDL2 itself after SDL2_mixer and SDL2_net, which use it: a static library comes after its users
                set(COLUMBA_DESKTOP_SDL_TARGETS ${SDL2_TARGETS})
                list(REVERSE COLUMBA_DESKTOP_SDL_TARGETS)

                foreach(COLUMBA_DESKTOP_SDL ${COLUMBA_DESKTOP_SDL_TARGETS})
                    list(APPEND COLUMBA_DESKTOP_INPUTS "$<TARGET_LINKER_FILE:${COLUMBA_DESKTOP_SDL}>")
                endforeach()

                list(APPEND COLUMBA_DESKTOP_INPUTS
                    "$<TARGET_LINKER_FILE:libglew_static>"
                    "$<TARGET_LINKER_FILE:freetype>"
                    "${COLUMBA_EXPORT_PNG}"
                    "${COLUMBA_EXPORT_Z}")

                if(WIN32)
                    # The system's DLLs SDL2, GLEW and the engine call (SDL2-static's own list, then OpenGL's and the
                    # dialogs'), and SDL2main's WinMain, which calls the runner's main (SDL_main once SDL.h renamed it:
                    # asked for from the start, as the runner's library comes before SDL2main). Stripped (-s) as this tree's
                    # executables are; -static: winpthread linked in
                    set(COLUMBA_DESKTOP_LINK_FLAGS
                        -Wl,--undefined=WinMain -Wl,--undefined=SDL_main ${PG_MINGW_STACK_FLAG} -s -static -pthread -static-libstdc++ -static-libgcc
                        -lm -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lversion -luuid -ladvapi32
                        -lsetupapi -lshell32 -ldinput8 -lws2_32 -liphlpapi -lopengl32 -lwinspool -lcomdlg32)
                else()
                    list(APPEND COLUMBA_DESKTOP_INPUTS
                        "${X11_Xext_LIB}"
                        "${X11_X11_LIB}"
                        "${OPENGL_glx_LIBRARY}"
                        "${OPENGL_opengl_LIBRARY}")
                    set(COLUMBA_DESKTOP_LINK_FLAGS -pthread -lm -ldl -static-libstdc++ -static-libgcc)
                endif()

                columba_sz_strings(COLUMBA_DESKTOP_LINK_FLAGS_SZ ${COLUMBA_DESKTOP_LINK_FLAGS})
                columba_sz_strings(COLUMBA_DESKTOP_INPUTS_SZ ${COLUMBA_DESKTOP_INPUTS})

                # The engine's files, copied beside the executable: "source@destination in <out>"
                set(COLUMBA_DESKTOP_ENGINE_FILES
                    "${CMAKE_SOURCE_DIR}/examples/Columba/engine/res@res"
                    "${CMAKE_SOURCE_DIR}/res/None.png@res/None.png"
                    "${CMAKE_SOURCE_DIR}/res/font/Inter/static/Inter_24pt-Regular.ttf@res/font/Inter_24pt-Regular.ttf"
                    "${CMAKE_SOURCE_DIR}/res/font/Inter/OFL.txt@res/font/OFL.txt"
                    "${CMAKE_SOURCE_DIR}/shader@shader")
                columba_sz_strings(COLUMBA_DESKTOP_ENGINE_FILES_SZ ${COLUMBA_DESKTOP_ENGINE_FILES})

                file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/export/columba_desktop_toolchain.sz CONTENT
"1.0.0
toolchain: WebToolchain {
\ttree: __PGSA string {${CMAKE_BINARY_DIR}},
\tcompiler: __PGSA string {${CMAKE_CXX_COMPILER}},
\tcompileFlags: Vector {
${COLUMBA_DESKTOP_CXX_FLAGS_SZ}
\t},
\tlinkInputs: Vector {
${COLUMBA_DESKTOP_INPUTS_SZ}
\t},
\tlinkFlags: Vector {
${COLUMBA_DESKTOP_LINK_FLAGS_SZ}
\t},
\tengineFiles: Vector {
${COLUMBA_DESKTOP_ENGINE_FILES_SZ}
\t},
\tthreads: __PGSA bool {true}
}
")

                # The prebuilt desktop runner of a downloaded columba, which cannot compile nor link: the runner's
                # sources with COLUMBA_PREBUILT_RUNNER, so that it reads the program's settings from program.sz and is
                # linked with no program and no natives. It links as an export does: the record's inputs and flags in
                # the record's order, not ColumbaEngine's own libraries (the system's shared libpng and zlib). It is
                # not part of a plain make: make ColumbaRunners builds it
                add_executable(ColumbaPrebuiltDesktop EXCLUDE_FROM_ALL
                    examples/Columba/application.cpp
                    examples/Columba/playground.cpp
                    examples/Columba/runneroptions.cpp
                    examples/Columba/webprogram.cpp
                    examples/Columba/desktopmain.cpp
                    src/Engine/Helpers/osmodule.cpp
                    src/Engine/Helpers/process.cpp
                )
                set_target_properties(ColumbaPrebuiltDesktop PROPERTIES
                    OUTPUT_NAME columba-runner
                    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/prebuilt)

                # The engine's usage requirements (its headers, SDL's, glm's...) without its link line
                target_include_directories(ColumbaPrebuiltDesktop PRIVATE
                    examples/Columba
                    $<TARGET_PROPERTY:ColumbaEngine,INTERFACE_INCLUDE_DIRECTORIES>)
                target_compile_definitions(ColumbaPrebuiltDesktop PRIVATE
                    COLUMBA_PREBUILT_RUNNER
                    $<TARGET_PROPERTY:ColumbaEngine,INTERFACE_COMPILE_DEFINITIONS>)
                target_compile_options(ColumbaPrebuiltDesktop PRIVATE
                    $<TARGET_PROPERTY:ColumbaEngine,INTERFACE_COMPILE_OPTIONS>)

                # The record's inputs without the runner's library, whose main is the compiled program's
                set(COLUMBA_PREBUILT_INPUTS ${COLUMBA_DESKTOP_INPUTS})
                list(REMOVE_AT COLUMBA_PREBUILT_INPUTS 0)
                target_link_libraries(ColumbaPrebuiltDesktop PRIVATE ${COLUMBA_PREBUILT_INPUTS} ${COLUMBA_DESKTOP_LINK_FLAGS})

                # The inputs are files, not targets: the libraries that make them are built first
                add_dependencies(ColumbaPrebuiltDesktop ColumbaEngine)

                if(WIN32)
                    set(COLUMBA_RUNNER_TARGET windows)
                else()
                    set(COLUMBA_RUNNER_TARGET linux)
                endif()

                set(COLUMBA_RUNNER_OUT "${COLUMBA_RUNNERS_DIR}/${COLUMBA_RUNNER_TARGET}")

                # The engine's files as the record copies them beside an exported executable
                set(COLUMBA_RUNNER_COPIES "")

                foreach(COLUMBA_ENGINE_FILE ${COLUMBA_DESKTOP_ENGINE_FILES})
                    string(FIND "${COLUMBA_ENGINE_FILE}" "@" COLUMBA_AT REVERSE)
                    string(SUBSTRING "${COLUMBA_ENGINE_FILE}" 0 ${COLUMBA_AT} COLUMBA_FROM)
                    math(EXPR COLUMBA_AT "${COLUMBA_AT} + 1")
                    string(SUBSTRING "${COLUMBA_ENGINE_FILE}" ${COLUMBA_AT} -1 COLUMBA_TO)

                    if(IS_DIRECTORY "${COLUMBA_FROM}")
                        list(APPEND COLUMBA_RUNNER_COPIES
                            COMMAND ${CMAKE_COMMAND} -E copy_directory ${COLUMBA_FROM} ${COLUMBA_RUNNER_OUT}/${COLUMBA_TO})
                    else()
                        get_filename_component(COLUMBA_TO_DIR "${COLUMBA_RUNNER_OUT}/${COLUMBA_TO}" DIRECTORY)
                        list(APPEND COLUMBA_RUNNER_COPIES
                            COMMAND ${CMAKE_COMMAND} -E make_directory ${COLUMBA_TO_DIR}
                            COMMAND ${CMAKE_COMMAND} -E copy ${COLUMBA_FROM} ${COLUMBA_RUNNER_OUT}/${COLUMBA_TO})
                    endif()
                endforeach()

                # make ColumbaRunners: runners/linux/ (or windows/) made anew, the runner, its engine files, the
                # third-party notices and its record, runner.sz. The folder is the one an export copies
                add_custom_target(ColumbaRunners
                    COMMAND ${CMAKE_COMMAND} -E remove_directory ${COLUMBA_RUNNER_OUT}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${COLUMBA_RUNNER_OUT}
                    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:ColumbaPrebuiltDesktop>
                            ${CMAKE_SOURCE_DIR}/examples/Columba/download/THIRD-PARTY.md ${COLUMBA_RUNNER_OUT}
                    ${COLUMBA_RUNNER_COPIES}
                    COMMAND ${CMAKE_COMMAND} -DBUILD_ID_FILE=${COLUMBA_GENERATED_DIR}/columba_build_id.txt
                            -DTARGET=${COLUMBA_RUNNER_TARGET} -DTHREADS=true -DOUT=${COLUMBA_RUNNER_OUT}/runner.sz
                            -P ${CMAKE_SOURCE_DIR}/cmake/ColumbaRunnerRecord.cmake
                    COMMENT "Laying out the prebuilt runner in ${COLUMBA_RUNNER_OUT}"
                    VERBATIM
                )
                add_dependencies(ColumbaRunners ColumbaPrebuiltDesktop ColumbaBuildId)
            endif()
        endif()

        # A release columba knows no tree: without COLUMBA_WEB_EXPORT and the tree paths, every export takes the
        # prebuilt runners beside it. It still links the exporter, which compiles the program to bytecode
        if(COLUMBA_RELEASE)
            target_link_libraries(Columba PRIVATE ${COLUMBA_EXPORT_LIBRARIES})

            # The C++ runtime is linked in as well; with MinGW-w64, winpthread too, so that columba.exe needs no DLL
            if(MINGW)
                target_link_options(Columba PRIVATE -static -static-libstdc++ -static-libgcc)
            elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
                target_link_options(Columba PRIVATE -static-libstdc++ -static-libgcc)
            endif()
        else()
            target_compile_definitions(Columba PRIVATE ${COLUMBA_EXPORT_DEFINITIONS})
            target_link_libraries(Columba PRIVATE ${COLUMBA_EXPORT_LIBRARIES})

            if(TARGET ColumbaDesktopRunner)
                add_dependencies(Columba ColumbaDesktopRunner PgCompilerBootstrap)
            endif()
        endif()
        add_custom_command(TARGET Columba POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/examples/Columba/engine/res $<TARGET_FILE_DIR:Columba>/res
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/shader $<TARGET_FILE_DIR:Columba>/shader
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/res/None.png $<TARGET_FILE_DIR:Columba>/res/None.png
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/res/font/Inter/static/Inter_24pt-Regular.ttf $<TARGET_FILE_DIR:Columba>/res/font/Inter_24pt-Regular.ttf
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/res/font/Inter/OFL.txt $<TARGET_FILE_DIR:Columba>/res/font/OFL.txt
        )

        # make ColumbaDownload: download/columba/ made anew, the folder a release archives. It holds columba, its engine
        # files, the download's README, the licence and third-party notices, and the runners of COLUMBA_RUNNERS_DIR,
        # whichever targets are there; the release job adds the runners of the other system and of the web before it
        # archives the folder
        set(COLUMBA_DOWNLOAD_OUT "${CMAKE_BINARY_DIR}/download/columba")

        add_custom_target(ColumbaDownload
            COMMAND ${CMAKE_COMMAND} -E remove_directory ${COLUMBA_DOWNLOAD_OUT}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${COLUMBA_DOWNLOAD_OUT}/runners
            COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:Columba> ${COLUMBA_DOWNLOAD_OUT}
            COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:Columba>/res ${COLUMBA_DOWNLOAD_OUT}/res
            COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_FILE_DIR:Columba>/shader ${COLUMBA_DOWNLOAD_OUT}/shader
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/examples/Columba/download/README.md
                    ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/examples/Columba/download/THIRD-PARTY.md ${COLUMBA_DOWNLOAD_OUT}
            # The runners folder is created first, so that a tree with no runner yet copies an empty folder
            COMMAND ${CMAKE_COMMAND} -E make_directory ${COLUMBA_RUNNERS_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${COLUMBA_RUNNERS_DIR} ${COLUMBA_DOWNLOAD_OUT}/runners
            COMMENT "Laying out the download in ${COLUMBA_DOWNLOAD_OUT}"
            VERBATIM
        )
        add_dependencies(ColumbaDownload Columba)

        # The runner of this system is laid out first, so that the download never holds an older one
        if(TARGET ColumbaRunners)
            add_dependencies(ColumbaDownload ColumbaRunners)
        endif()

        # The boids sample in C++, next to columba to share its engine files and compare the two
        add_executable(BoidsCpp examples/BoidsCpp/main.cpp)
        set_target_properties(BoidsCpp PROPERTIES
            OUTPUT_NAME boids-cpp
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/columba)
        target_include_directories(BoidsCpp PUBLIC examples/BoidsCpp)
        target_link_libraries(BoidsCpp PRIVATE ColumbaEngine)
        add_dependencies(BoidsCpp Columba)

        add_executable(BlockBreaker examples/BlockBreaker/main.cpp)

        target_include_directories(BlockBreaker PUBLIC examples/BlockBreaker)

        target_sources(BlockBreaker PRIVATE
            examples/BlockBreaker/application.cpp
        )

        target_link_libraries(BlockBreaker PRIVATE ColumbaEngine)

        ###

        add_executable(StandardSys examples/StandardSys/main.cpp)

        target_include_directories(StandardSys PUBLIC examples/StandardSys)

        target_sources(StandardSys PRIVATE
            examples/StandardSys/application.cpp
        )

        target_link_libraries(StandardSys PRIVATE ColumbaEngine)

        ###

        add_executable(VoxelTest examples/VoxelTest/main.cpp)

        target_include_directories(VoxelTest PUBLIC examples/VoxelTest)

        target_sources(VoxelTest PRIVATE
            examples/VoxelTest/application.cpp
            examples/VoxelTest/cubemesh.cpp
            examples/VoxelTest/voxelrenderer.cpp
            examples/VoxelTest/camera3dcontroller.cpp
            examples/VoxelTest/camera3dcontrollereditor.cpp
            examples/VoxelTest/editorsystem.cpp
            examples/VoxelTest/editorui.cpp
            examples/VoxelTest/voxelserializer.cpp
        )

        target_link_libraries(VoxelTest PRIVATE ColumbaEngine)

        ###

        add_executable(PgInterpreter examples/PgInterpreter/main.cpp)

        target_include_directories(PgInterpreter PUBLIC examples/PgInterpreter)

        target_sources(PgInterpreter PRIVATE
            examples/PgInterpreter/application.cpp
        )

        target_link_libraries(PgInterpreter PRIVATE ColumbaEngine)

        ###

        add_executable(AtlasPicker examples/AtlasPicker/main.cpp)

        target_include_directories(AtlasPicker PUBLIC
            examples/AtlasPicker
            examples/GameDevJs2026/Core
        )

        target_sources(AtlasPicker PRIVATE
            examples/AtlasPicker/application.cpp
            examples/AtlasPicker/atlaspickersystem.cpp
        )

        target_link_libraries(AtlasPicker PRIVATE ColumbaEngine)

        ###

        # A host tool: PgScriptHost is made by native builds only
        if(NOT CMAKE_CROSSCOMPILING)
            add_executable(PgCompiler examples/PgCompiler/main.cpp)

            target_include_directories(PgCompiler PUBLIC examples/PgCompiler)

            target_sources(PgCompiler PRIVATE
                examples/PgCompiler/application.cpp
                examples/PgCompiler/constant_uniformity_pass.cpp
            )

            target_link_libraries(PgCompiler PRIVATE PgScriptHost ColumbaEngine)
        endif()

        ###

        add_executable(EcsSerializationExample examples/PgCompiler/ecs_serialization_example.cpp)

        target_include_directories(EcsSerializationExample PUBLIC examples/PgCompiler)

        target_sources(EcsSerializationExample PRIVATE
        )

        target_link_libraries(EcsSerializationExample PRIVATE ColumbaEngine)

        ###

        add_executable(GameDevJs2026 examples/GameDevJs2026/main.cpp)

        target_include_directories(GameDevJs2026 PUBLIC
            examples/GameDevJs2026
            examples/GameDevJs2026/Core
            examples/GameDevJs2026/Registries
            examples/GameDevJs2026/Systems
            examples/GameDevJs2026/UI
        )

        target_sources(GameDevJs2026 PRIVATE
            examples/GameDevJs2026/application.cpp
                        examples/GameDevJs2026/Core/canvasgenerator.cpp
                        examples/GameDevJs2026/Core/saveserialization.cpp
            examples/GameDevJs2026/Registries/inventory.cpp
            examples/GameDevJs2026/Registries/itemregistry.cpp
            examples/GameDevJs2026/Registries/buildingregistry.cpp
            examples/GameDevJs2026/Registries/reciperegistry.cpp
            examples/GameDevJs2026/Registries/missionregistry.cpp
                        examples/GameDevJs2026/Systems/gridsystem.cpp
            examples/GameDevJs2026/Systems/gamesystem.cpp
            examples/GameDevJs2026/Systems/minersystem.cpp
            examples/GameDevJs2026/Systems/transportsystem.cpp
            examples/GameDevJs2026/Systems/insertersystem.cpp
            examples/GameDevJs2026/Systems/craftingsystem.cpp
            examples/GameDevJs2026/Systems/storagesystem.cpp
            examples/GameDevJs2026/Systems/handcraftingsystem.cpp
            examples/GameDevJs2026/Systems/playerinventory.cpp
            examples/GameDevJs2026/Systems/manualmining.cpp
            examples/GameDevJs2026/Systems/depotsystem.cpp
            examples/GameDevJs2026/UI/hotbarsystem.cpp
            examples/GameDevJs2026/UI/inventoryui.cpp
            examples/GameDevJs2026/UI/minerui.cpp
            examples/GameDevJs2026/UI/craftingui.cpp
            examples/GameDevJs2026/UI/recipemachineuibase.cpp
            examples/GameDevJs2026/UI/machineuicoordinator.cpp
            examples/GameDevJs2026/UI/storageui.cpp
            examples/GameDevJs2026/UI/tooltipsystem.cpp
            examples/GameDevJs2026/UI/tutorialsystem.cpp
            examples/GameDevJs2026/UI/spotlightoverlaysystem.cpp
            examples/GameDevJs2026/UI/tileinspectorsystem.cpp
            examples/GameDevJs2026/Systems/placementoverlaysystem.cpp
            examples/GameDevJs2026/UI/machinedemosystem.cpp
            examples/GameDevJs2026/UI/depotui.cpp
            examples/GameDevJs2026/UI/hudbarsystem.cpp
            examples/GameDevJs2026/Systems/missionsystem.cpp
            examples/GameDevJs2026/Systems/analyticssystem.cpp
            examples/GameDevJs2026/UI/missionui.cpp
            examples/GameDevJs2026/UI/slotsystem.cpp
        )

        target_link_libraries(GameDevJs2026 PRIVATE ColumbaEngine)

        # Only build tests if not building static lib only
        enable_testing()

        add_subdirectory(${GTEST_DIR})

        include_directories(${GTEST_DIR}/googletest/include)
        include_directories(${GTEST_DIR}/googletest/include/gtest)
        include_directories(${GTEST_DIR}/googletest/include/gtest/internal)

        add_executable(t1 test/maintest.cc)

        target_sources(t1 PRIVATE
            src/Engine/Helpers/osmodule.cpp
            src/Engine/Helpers/process.cpp
            test/achievement.cc
            test/collision2d.cc
            test/componentproxy.cc
            test/enginepaths.cc
            test/scriptmodules.cc
            test/scripterrors.cc
            test/scriptattach.cc
            test/runneroptions.cc
            test/webprogram.cc
            test/webtoolchain.cc
            test/programexport.cc
            test/prebuilt.cc
            test/standardsystem.cc
            test/functionhook.cc
            test/playground.cc
            test/script_examples.cc
            test/programapi.cc
            test/rendermodule.cc
            examples/Columba/playground.cpp
            examples/Columba/runneroptions.cpp
            examples/Columba/webprogram.cpp
            examples/Columba/webtoolchain.cpp
            examples/Columba/programexport.cpp
            examples/Columba/targz.cpp
            test/ecssystem.cc
            test/filemanager.cc
            test/framelimiter.cc
            test/texteditor.cc
            test/gamefacts.cc
            test/profilertools.cc
            test/layout.cc
            test/prefab.cc
            test/prefabbuilder.cc
            test/prefabtree.cc
            test/prefabloader.cc
            test/vmreaders.cc
            test/position.cc
            test/memorypool.cc
            test/mocklogger.h
            test/mockloggertest.cc
            test/renderer.cc
            test/audio.cc
            test/svgloader.cc
            test/iconatlas.cc
            test/iconsystem.cc
            test/ttftext.cc
            test/theme.cc
            test/decoratedshapes.cc
            test/hover.cc
            test/tooltip.cc
            test/clip.cc
            test/scenesystem.cc
            test/projectfile.cc
            test/scriptregistry.cc
            test/serialize.cc
            test/sparsesettest.cc
            test/semanticversion.cc
            test/manifest.cc
        )

        target_include_directories(t1 PRIVATE examples/Columba)
        target_include_directories(t1 PRIVATE ${COLUMBA_GENERATED_DIR})
        add_dependencies(t1 ColumbaBuildId)
        target_link_libraries(t1 PRIVATE gtest gtest_main ColumbaEngine)
        target_compile_definitions(t1 PRIVATE ${COLUMBA_EXPORT_DEFINITIONS})
        target_link_libraries(t1 PRIVATE ${COLUMBA_EXPORT_LIBRARIES})

        add_custom_command(TARGET t1 PRE_BUILD
                           COMMAND ${CMAKE_COMMAND} -E copy_directory
                           ${CMAKE_SOURCE_DIR}/testdeps/ $<TARGET_FILE_DIR:t1>
                           COMMAND ${CMAKE_COMMAND} -E copy_directory
                           ${CMAKE_SOURCE_DIR}/tools $<TARGET_FILE_DIR:t1>/tools
                           COMMAND ${CMAKE_COMMAND} -E copy_directory
                           ${CMAKE_SOURCE_DIR}/res/scripts $<TARGET_FILE_DIR:t1>/res/scripts
                           # The files the loader tests read from the disk, so a fresh tree has them
                           COMMAND ${CMAKE_COMMAND} -E make_directory
                           $<TARGET_FILE_DIR:t1>/res/sprites $<TARGET_FILE_DIR:t1>/res/audio/OST $<TARGET_FILE_DIR:t1>/res/audio/SFX
                           COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           ${CMAKE_SOURCE_DIR}/res/None.png $<TARGET_FILE_DIR:t1>/res/None.png
                           COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           ${CMAKE_SOURCE_DIR}/res/sprites/bazooka.png $<TARGET_FILE_DIR:t1>/res/sprites/bazooka.png
                           COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           ${CMAKE_SOURCE_DIR}/res/audio/OST/Normal.mp3 $<TARGET_FILE_DIR:t1>/res/audio/OST/Normal.mp3
                           COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           ${CMAKE_SOURCE_DIR}/res/audio/SFX/Shot1.mp3 $<TARGET_FILE_DIR:t1>/res/audio/SFX/Shot1.mp3)

        include(GoogleTest)

        gtest_discover_tests(t1
            PROPERTIES
            FAIL_REGULAR_EXPRESSION "FAILED"
            LABELS engine
        )

        # The index an APK ships with its assets (cmake/android_index.cmake), written on any host
        add_test(NAME android_index_format
                 COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -DWORK=${CMAKE_BINARY_DIR}/android_index_format
                         -P ${CMAKE_SOURCE_DIR}/test/android_index/check.cmake)
        set_tests_properties(android_index_format PROPERTIES LABELS engine)

        ###  Chronicle

        # Chronicle's own generated components: .pgcomp specs generated with the
        # same bootstrap pipeline as the engine's, but compiled into the game
        # targets instead of ColumbaEngine. Native-only: the web target has no
        # bootstrap to run and would need a committed seed of them.
        file(GLOB CHRONICLE_COMPONENT_DEFINITIONS
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/Chronicle/Components/*.pgcomp"
        )
        set(CHRONICLE_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/ChronicleComponents")

        # A cross build (Android) has no bootstrap either: it builds while Chronicle has no .pgcomp
        if(NOT CMAKE_CROSSCOMPILING)
            columba_generate_components(
                DEFINITIONS ${CHRONICLE_COMPONENT_DEFINITIONS}
                OUTPUT_DIR ${CHRONICLE_GENERATED_DIR}
                SOURCES_VAR CHRONICLE_GENERATED_SOURCES
            )
        elseif(CHRONICLE_COMPONENT_DEFINITIONS)
            message(FATAL_ERROR "Chronicle: its .pgcomp components need the bootstrap compiler, which a cross build cannot run")
        else()
            set(CHRONICLE_GENERATED_SOURCES "")
        endif()

        pg_add_game(Chronicle examples/Chronicle/main.cpp)
        target_include_directories(Chronicle PUBLIC examples/Chronicle examples/Chronicle/Core examples/Chronicle/Scenes ${CHRONICLE_GENERATED_DIR})
        target_sources(Chronicle PRIVATE
            ${CHRONICLE_GENERATED_SOURCES}
            ${CHRONICLE_APP}
            ${CHRONICLE_CORE}
        )
        target_link_libraries(Chronicle PRIVATE ColumbaEngine)

        # Its APK on Android (cmake/ColumbaAndroid.cmake): what the web build packs, and the rules
        # compiled by ChronicleRules (PG_HOST_TREE's, or CHRONICLE_RULES_COMPILER); without a tool,
        # their sources, compiled at every start. sensor: Chronicle has a phone page
        set(CHRONICLE_RULES_ASSET examples/Chronicle/rules)

        if(ANDROID)
            chronicle_compiled_rules(CHRONICLE_RULES_OUT)

            if(CHRONICLE_RULES_OUT)
                add_dependencies(Chronicle chronicle_rules)
                set(CHRONICLE_RULES_ASSET ${CHRONICLE_RULES_OUT}@examples/Chronicle/rules)
            endif()
        endif()

        pg_android_app(Chronicle PACKAGE com.columba.chronicle LABEL "Chronicle" ORIENTATION sensor
            ASSETS ${CHRONICLE_WEB_FILES} ${CHRONICLE_RULES_ASSET}
            HOST_TOOLS ChronicleRules)

        # A window holding one text editor, to try the widget by hand
        add_executable(TextEditorDemo examples/TextEditorDemo/main.cpp)
        target_include_directories(TextEditorDemo PUBLIC examples/TextEditorDemo)
        target_sources(TextEditorDemo PRIVATE examples/TextEditorDemo/application.cpp)
        target_link_libraries(TextEditorDemo PRIVATE ColumbaEngine)

        # The Writer: a window over the article tool (tools/writer/); its model is tested by test_writer
        add_executable(Writer examples/Writer/main.cpp)
        target_include_directories(Writer PUBLIC examples/Writer)
        target_sources(Writer PRIVATE
            examples/Writer/application.cpp
            examples/Writer/ui/painter.cpp
            examples/Writer/ui/writerview.cpp
            examples/Writer/ui/articleview.cpp
            examples/Writer/ui/ideasview.cpp
            examples/Writer/ui/homeview.cpp
            examples/Writer/ui/consoleview.cpp
            examples/Writer/ui/script.cpp
            examples/Writer/model/state.cpp
            examples/Writer/model/screen.cpp
            examples/Writer/model/files.cpp
            examples/Writer/model/runner.cpp
            examples/Writer/model/preview.cpp
            examples/Writer/model/home.cpp
            examples/Writer/model/console.cpp
            src/Engine/Helpers/process.cpp
        )
        target_link_libraries(Writer PRIVATE ColumbaEngine)

        # The Writer app's model (examples/Writer/model/): plain C++, tested with no window
        set(WRITER_MODEL_SOURCES
            examples/Writer/model/state.cpp
            examples/Writer/model/screen.cpp
            examples/Writer/model/files.cpp
            examples/Writer/model/runner.cpp
            examples/Writer/model/preview.cpp
            examples/Writer/model/home.cpp
            examples/Writer/model/console.cpp
            src/Engine/Helpers/process.cpp
        )
        add_executable(test_writer
            ${WRITER_MODEL_SOURCES}
            test/writer/state.cc
            test/writer/screen.cc
            test/writer/files.cc
            test/writer/runner.cc
            test/writer/preview.cc
            test/writer/home.cc
            test/writer/console.cc
        )
        target_include_directories(test_writer PRIVATE examples/Writer ${CMAKE_SOURCE_DIR}/src/Engine)
        target_compile_definitions(test_writer PRIVATE WRITER_TEST_DATA="${CMAKE_SOURCE_DIR}/test/writer/data")
        target_link_libraries(test_writer PRIVATE gtest gtest_main)

        add_executable(test_chronicle test/chronicle/maintest.cc)
        target_include_directories(test_chronicle PUBLIC examples/Chronicle examples/Chronicle/Core ${CMAKE_SOURCE_DIR}/test ${CHRONICLE_GENERATED_DIR})
        target_sources(test_chronicle PRIVATE
            ${CHRONICLE_GENERATED_SOURCES}
            test/chronicle/motion.cc
            test/chronicle/label.cc
            test/chronicle/mark.cc
            test/chronicle/ornament.cc
            test/chronicle/panel.cc
            test/chronicle/focusorder.cc
            test/chronicle/button.cc
            test/chronicle/gloss.cc
            test/chronicle/tabs.cc
            test/chronicle/progressrule.cc
            test/chronicle/statline.cc
            test/chronicle/textmetrics.cc
            test/chronicle/requirementlist.cc
            test/chronicle/factories.cc
            test/chronicle/lifeclock.cc
            test/chronicle/activityrow.cc
            test/chronicle/windowmeter.cc
            test/chronicle/resourceledger.cc
            test/chronicle/eventlog.cc
            test/chronicle/placetile.cc
            test/chronicle/rules.cc
            test/chronicle/expedition.cc
            test/chronicle/story.cc
            test/chronicle/analytics.cc
            test/chronicle/bugreport.cc
            test/chronicle/lifescene.cc
            test/chronicle/options.cc
            test/chronicle/platformoffers.cc
            ${CHRONICLE_CORE}
        )
        target_link_libraries(test_chronicle PRIVATE gtest gtest_main ColumbaEngine)
        target_compile_definitions(test_chronicle PRIVATE CHRONICLE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")   # lifescene_test.no_scene_arithmetic reads the scene's source
        add_custom_command(TARGET test_chronicle PRE_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/testdeps/ $<TARGET_FILE_DIR:test_chronicle>
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/tools $<TARGET_FILE_DIR:test_chronicle>/tools
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/res/scripts $<TARGET_FILE_DIR:test_chronicle>/res/scripts)

        # The rule scripts beside the test binary, copied on every build: a .pg edit changes no
        # C++, so a PRE_BUILD step (which runs only when the binary relinks) would miss it.
        add_custom_target(chronicle_test_rules ALL
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/examples/Chronicle/rules ${CMAKE_CURRENT_BINARY_DIR}/rules
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/testdeps/rules ${CMAKE_CURRENT_BINARY_DIR}/rules
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/res/chronicle/ui ${CMAKE_CURRENT_BINARY_DIR}/res/chronicle/ui
            # The game's own tokens, not a copy kept beside the tests (one fell behind the Options tab)
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/chronicle
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/res/chronicle/tokens.json ${CMAKE_CURRENT_BINARY_DIR}/chronicle/tokens.json
            COMMENT "Copying the Chronicle rule scripts, pages and tokens beside test_chronicle")
        add_dependencies(test_chronicle chronicle_test_rules)
        # The game's tests are not the engine's: ctest runs them only when asked. Run as one binary
        # they compile the rules once; ctest's process a test would compile them for each
        if(CHRONICLE_TESTS)
            gtest_discover_tests(test_chronicle
                WORKING_DIRECTORY $<TARGET_FILE_DIR:test_chronicle>
                PROPERTIES FAIL_REGULAR_EXPRESSION "FAILED" LABELS chronicle)
        endif()

        # Host tools, run where they are built: a cross build takes them from a native tree
        if(NOT CMAKE_CROSSCOMPILING)
            # The rules compiled as the game compiles them, for the web build to ship the .pgc
            # instead of compiling them at every start: its CHRONICLE_RULES_COMPILER is this tool
            add_executable(ChronicleRules examples/Chronicle/precompile.cpp)
            target_include_directories(ChronicleRules PUBLIC examples/Chronicle examples/Chronicle/Core examples/Chronicle/Scenes ${CHRONICLE_GENERATED_DIR})
            target_sources(ChronicleRules PRIVATE
                ${CHRONICLE_GENERATED_SOURCES}
                ${CHRONICLE_CORE}
            )
            target_link_libraries(ChronicleRules PRIVATE ColumbaEngine)

            # The solver: runs examples/Chronicle/solver/solver.pg, which plays the rules to find
            # out whether every task can be done (the rule scripts are lent to it by this host)
            add_executable(ChronicleSolver examples/Chronicle/solver/main.cpp)
            target_include_directories(ChronicleSolver PUBLIC examples/Chronicle examples/Chronicle/Core examples/Chronicle/Scenes ${CHRONICLE_GENERATED_DIR})
            target_sources(ChronicleSolver PRIVATE
                ${CHRONICLE_GENERATED_SOURCES}
                ${CHRONICLE_CORE}
            )
            target_link_libraries(ChronicleSolver PRIVATE ColumbaEngine)
        endif()

        add_executable(bench benchmark/mainbenchmark.cc)

        target_sources(bench PRIVATE
            benchmark/memorypool.cc
            benchmark/componentproxy.cc
            benchmark/serialization.cc
            benchmark/script_performance.cc
            benchmark/frontend_comparison.cc
            benchmark/ecs_performance.cc
        )

        target_link_libraries(bench PRIVATE gtest gtest_main ColumbaEngine)

        add_custom_command(TARGET bench PRE_BUILD
                           COMMAND ${CMAKE_COMMAND} -E copy_directory
                           ${CMAKE_SOURCE_DIR}/test/bench $<TARGET_FILE_DIR:bench>/test/bench)

        # Script corpus for the front-end comparison benchmark
        add_custom_command(TARGET bench PRE_BUILD
                           COMMAND ${CMAKE_COMMAND} -E copy_directory
                           ${CMAKE_SOURCE_DIR}/test/pgcompiler/scripts $<TARGET_FILE_DIR:bench>/test/pgcompiler/scripts)

        # Cross-engine comparison benchmarks (opt-in: -DPGE_BUILD_COMPARISON_BENCHMARKS=ON).
        if(PGE_BUILD_COMPARISON_BENCHMARKS)
            add_subdirectory(benchmark/comparisons/ecs)
            add_subdirectory(benchmark/comparisons/script)
        endif()

        # Down to the end of the native examples: the compiler's tests run PgCompilerBootstrap and
        # link the minimal engine, which a cross build (Android) does not make. Not indented, so
        # the block reads as it did
        if(NOT CMAKE_CROSSCOMPILING)

        # ===============================================
        # COMPILER TEST TARGET (simple script-based testbench)
        # ===============================================

        # Create the compiler test executable with simple script testbench
        add_executable(test_compiler test/pgcompiler/script_testbench.cc)

        target_sources(test_compiler PRIVATE
            src/Engine/Helpers/osmodule.cpp
            src/Engine/Helpers/process.cpp
            test/pgcompiler/ast_parser_parity.cc
            test/pgcompiler/differential_testbench.cc
            test/pgcompiler/unit/test_ast_passes.cc
            test/pgcompiler/unit/test_field_passes.cc
            test/pgcompiler/unit/test_entity_loop_lowering.cc
            test/pgcompiler/unit/test_loop_control_flow.cc
            test/pgcompiler/unit/test_vm_memory.cc
            test/pgcompiler/unit/test_vm_prepared.cc
            test/pgcompiler/unit/test_bytecode_rewriter.cc
            test/pgcompiler/unit/test_none_value.cc
            test/pgcompiler/unit/test_closure.cc
            test/pgcompiler/unit/test_long_operands.cc
            test/pgcompiler/unit/test_int_range.cc
            test/pgcompiler/unit/test_loop_shapes.cc
            test/pgcompiler/unit/test_chunk_constants.cc
            test/pgcompiler/unit/test_counted_pool.cc
            test/pgcompiler/unit/test_run_once.cc
            test/pgcompiler/unit/test_cross_script.cc
            test/pgcompiler/unit/test_constexpr.cc
            test/pgcompiler/unit/test_effects.cc
            test/pgcompiler/unit/test_module_cache.cc
            test/pgcompiler/unit/test_shape_budget.cc
            test/pgcompiler/unit/test_import_as.cc
            test/pgcompiler/unit/test_json_module.cc
            test/pgcompiler/unit/test_sz_module.cc
            test/pgcompiler/unit/test_aot.cc
            test/pgcompiler/unit/test_os_module.cc
            test/pgcompiler/unit/test_process.cc
            test/pgcompiler/unit/test_script_host.cc
            src/Engine/Helpers/scripthost.cpp
            test/pgcompiler/unit/test_export.cc
            examples/PgCompiler/export.cpp
            test/pgcompiler/unit/test_number_natives.cc
            test/pgcompiler/unit/test_native_specs.cc
            test/pgcompiler/fixtures/native_spec_check.cpp
            test/pgcompiler/unit/test_typespec.cc
            test/pgcompiler/unit/test_typed_syntax.cc
            test/pgcompiler/unit/test_typed_conversions.cc
            test/pgcompiler/unit/test_type_inference.cc
        )

        # Include directories for compiler tests
        target_include_directories(test_compiler PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/examples/PgCompiler
            ${CMAKE_BINARY_DIR}/export
        )

        # Link libraries for compiler tests
        target_link_libraries(test_compiler PRIVATE
            gtest
            gtest_main
            PgExportCore
            ColumbaEngineMinimal
        )

        # Add DEBUG_CHECK_STACK define for test_compiler target
        # target_compile_definitions(test_compiler PRIVATE DEBUG_CHECK_STACK)
        target_compile_definitions(test_compiler PRIVATE IN_PGCOMPILER_TESTS_BUILD)
        target_compile_definitions(test_compiler PRIVATE PG_SOURCE_DIR="${CMAKE_SOURCE_DIR}")   # tests reading the repo's samples

        # The export tests run the CLI: never a stale one
        add_dependencies(test_compiler PgCompilerBootstrap)

        # Copy test script files to build directory, emptied first: a script removed from the source
        # must not stay there (the differential test runs every .pg it finds, with its old .pgc)
        add_custom_command(TARGET test_compiler POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:test_compiler>/test/pgcompiler/scripts
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    ${CMAKE_SOURCE_DIR}/test/pgcompiler/scripts $<TARGET_FILE_DIR:test_compiler>/test/pgcompiler/scripts)

        add_custom_command(TARGET test_compiler POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf $<TARGET_FILE_DIR:test_compiler>/test/pgcompiler/examples
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    ${CMAKE_SOURCE_DIR}/test/pgcompiler/examples $<TARGET_FILE_DIR:test_compiler>/test/pgcompiler/examples)

        # Register compiler tests with CTest
        gtest_discover_tests(test_compiler
            WORKING_DIRECTORY $<TARGET_FILE_DIR:test_compiler>
            PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:test_compiler>"
            LABELS compiler
        )

        # Typed natives: each script of test/pgcompiler/aot/scripts with its native funs as C++, run
        # against the interpreter (tools/gen_natives.pg, cmake/typed_natives.cmake)
        add_executable(test_aot test/pgcompiler/aot/test_aot_natives.cc)
        target_link_libraries(test_aot PRIVATE gtest gtest_main ColumbaEngineMinimal)
        target_compile_definitions(test_aot PRIVATE AOT_SCRIPTS_DIR="${CMAKE_SOURCE_DIR}/test/pgcompiler/aot/scripts")

        file(GLOB AOT_TEST_SCRIPTS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/test/pgcompiler/aot/scripts/*.pg)

        foreach(aotScript ${AOT_TEST_SCRIPTS})
            get_filename_component(aotStem ${aotScript} NAME_WE)
            pg_typed_natives(test_aot ${aotStem} ${aotScript})
        endforeach()

        # The AOT experiment's three loops as native funs, generated, against the interpreter
        # (benchmark/aot_experiment/README.md)
        add_executable(aot_natives_bench benchmark/aot_experiment/aot_natives_bench.cpp)
        target_link_libraries(aot_natives_bench PRIVATE ColumbaEngineMinimal)
        target_compile_definitions(aot_natives_bench PRIVATE AOT_BENCH_DIR="${CMAKE_SOURCE_DIR}/benchmark/aot_experiment/natives")

        foreach(benchLoop pi matmul boids)
            pg_typed_natives(aot_natives_bench bench_${benchLoop} ${CMAKE_SOURCE_DIR}/benchmark/aot_experiment/natives/${benchLoop}.pg)
        endforeach()

        endif() # NOT CMAKE_CROSSCOMPILING: the compiler's tests
    endif()
endif()

# Android: only the engine and the games that opted in are built by default (cmake/ColumbaAndroid.cmake)
if(ANDROID)
    pg_android_finish()
endif()

# A release from a cross tree: the host tools its files are made with are built in PG_HOST_TREE first,
# with that tree's own settings: the engine's components (RegenerateComponents), and every tool a game
# names (pg_android_app's HOST_TOOLS, gathered in PG_HOST_TOOLS). The engine and every APK wait for it
if(PG_HOST_TREE)
    get_property(PG_HOST_TOOL_TARGETS GLOBAL PROPERTY PG_HOST_TOOLS)

    if(PG_HOST_TOOL_TARGETS)
        list(REMOVE_DUPLICATES PG_HOST_TOOL_TARGETS)
    endif()

    add_custom_target(pg_host_tools
        COMMAND ${CMAKE_COMMAND} --build ${PG_HOST_TREE} --target RegenerateComponents ${PG_HOST_TOOL_TARGETS}
        COMMENT "Building the host tools in ${PG_HOST_TREE}: RegenerateComponents ${PG_HOST_TOOL_TARGETS}"
        USES_TERMINAL
        VERBATIM
    )

    add_dependencies(ColumbaEngine pg_host_tools)

    get_property(PG_HOST_APPS GLOBAL PROPERTY PG_ANDROID_APPS)

    foreach(app ${PG_HOST_APPS})
        add_dependencies(${app}Apk pg_host_tools)
    endforeach()

    message(STATUS "Host tools from ${PG_HOST_TREE}: RegenerateComponents ${PG_HOST_TOOL_TARGETS} (pg_host_tools)")
endif()

# CPack configuration for creating installers
set(CPACK_PACKAGE_NAME "ColumbaEngine")
set(CPACK_PACKAGE_VENDOR "PigeonCodeur")
set(CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
set(CPACK_PACKAGE_VERSION "${CPACK_PACKAGE_VERSION_MAJOR}.${CPACK_PACKAGE_VERSION_MINOR}.${CPACK_PACKAGE_VERSION_PATCH}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "ColumbaEngine - A modern C++ game engine")
set(CPACK_PACKAGE_DESCRIPTION "ColumbaEngine is a feature-rich game engine with 2D/3D rendering, ECS architecture, audio system, and scripting capabilities.")
set(CPACK_PACKAGE_CONTACT "pigeoncodeur@gmail.com")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/Gallasko/ColumbaEngine")

# DEB package specific settings
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libgl1-mesa-dev, libfreetype6-dev")
set(CPACK_DEBIAN_PACKAGE_SECTION "devel")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

# RPM package specific settings
set(CPACK_RPM_PACKAGE_GROUP "Development/Libraries")
set(CPACK_RPM_PACKAGE_LICENSE "MIT") # Adjust based on your license
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)

# TGZ archive
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)

# Detect available generators
set(CPACK_GENERATOR "TGZ")

# Check for DEB tools
find_program(DPKG_CMD dpkg)
if(DPKG_CMD)
    list(APPEND CPACK_GENERATOR "DEB")
endif()

# Check for RPM tools
find_program(RPMBUILD_CMD rpmbuild)
if(RPMBUILD_CMD)
    list(APPEND CPACK_GENERATOR "RPM")
endif()

message(STATUS "CPack generators: ${CPACK_GENERATOR}")

include(CPack)
