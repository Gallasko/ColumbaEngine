# A cmake -P script: writes the build identity of the bytecode into OUT_DIR.
# Usage: cmake -DSOURCE_DIR=<repo> -DOUT_DIR=<dir> -P ColumbaBuildId.cmake
#
# The identity is the first 16 hex digits of a SHA-256 over the hashes of the sources that define the bytecode.
# It is written to columba_build_id.h (for C++) and columba_build_id.txt (the id, then the commit, one per line).
# A file is rewritten only when its content changes, so an unchanged identity never triggers a recompile or relink.

set(ID_FILES
    src/Engine/Compiler/chunk.h
    src/Engine/Compiler/chunk_serializer.h
    src/Engine/Compiler/chunk_serializer.cpp)

file(GLOB GENERATED_INC RELATIVE "${SOURCE_DIR}" "${SOURCE_DIR}/src/Engine/Compiler/generated/*.inc")
list(SORT GENERATED_INC)
list(APPEND ID_FILES ${GENERATED_INC}
    tools/vm_ops_def.pg
    src/Engine/Compiler/tableserialization.cpp
    src/Engine/Compiler/ecsserialization.cpp)

# Each file is hashed with its line endings made LF: a Windows checkout (core.autocrlf) has the same sources with CRLF,
# and must get the same identity. The content stays in quoted variables, so CMake never splits it on ';' or reads it
# as a list.
set(ALL_HASHES "")
foreach(F IN LISTS ID_FILES)
    file(READ "${SOURCE_DIR}/${F}" CONTENT)
    string(REPLACE "\r\n" "\n" CONTENT "${CONTENT}")
    string(SHA256 H "${CONTENT}")
    string(APPEND ALL_HASHES "${H}")
endforeach()
string(SHA256 TOTAL "${ALL_HASHES}")
string(SUBSTRING "${TOTAL}" 0 16 BUILD_ID)

# The commit is informational only; a missing git or a tree that is not a repository gives "unknown".
set(BUILD_COMMIT "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
        WORKING_DIRECTORY "${SOURCE_DIR}"
        OUTPUT_VARIABLE GIT_OUT
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE GIT_RESULT
        ERROR_QUIET)
    if(GIT_RESULT EQUAL 0 AND NOT GIT_OUT STREQUAL "")
        set(BUILD_COMMIT "${GIT_OUT}")
    endif()
endif()

# Writes a file only when its content differs from what is already there.
function(write_if_changed PATH CONTENT)
    set(OLD "")
    if(EXISTS "${PATH}")
        file(READ "${PATH}" OLD)
    endif()
    if(NOT OLD STREQUAL CONTENT)
        file(WRITE "${PATH}" "${CONTENT}")
    endif()
endfunction()

file(MAKE_DIRECTORY "${OUT_DIR}")
write_if_changed("${OUT_DIR}/columba_build_id.h"
    "#pragma once\n#define COLUMBA_BUILD_ID \"${BUILD_ID}\"\n#define COLUMBA_BUILD_COMMIT \"${BUILD_COMMIT}\"\n")
write_if_changed("${OUT_DIR}/columba_build_id.txt" "${BUILD_ID}\n${BUILD_COMMIT}\n")
