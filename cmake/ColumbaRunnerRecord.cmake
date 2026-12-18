# A cmake -P script: writes the record of a prebuilt runner, runner.sz, next to the runner.
# Usage: cmake -DBUILD_ID_FILE=<columba_build_id.txt> -DTARGET=<linux|windows|web|web-nothreads> -DTHREADS=<true|false>
#              -DOUT=<runner.sz> -P ColumbaRunnerRecord.cmake
#
# The record names the runner's target, the build identity of the bytecode it reads and the commit it was built from
# (both from the identity file that ColumbaBuildId.cmake writes), and whether it runs the ECS on threads. An export
# refuses a runner whose identity differs from its columba's. The file uses the engine's .sz layout, as the toolchain
# records do, and is read as a RunnerRecord.

foreach(REQUIRED BUILD_ID_FILE TARGET THREADS OUT)
    if(NOT DEFINED ${REQUIRED})
        message(FATAL_ERROR "ColumbaRunnerRecord.cmake: ${REQUIRED} is not set")
    endif()
endforeach()

if(NOT EXISTS "${BUILD_ID_FILE}")
    message(FATAL_ERROR "ColumbaRunnerRecord.cmake: ${BUILD_ID_FILE} does not exist (build the ColumbaBuildId target)")
endif()

# Line 1 is the identity, line 2 the commit.
file(STRINGS "${BUILD_ID_FILE}" ID_LINES)
list(LENGTH ID_LINES ID_LINE_COUNT)

if(ID_LINE_COUNT LESS 2)
    message(FATAL_ERROR "ColumbaRunnerRecord.cmake: ${BUILD_ID_FILE} does not hold an identity and a commit")
endif()

list(GET ID_LINES 0 BUILD_ID)
list(GET ID_LINES 1 BUILD_COMMIT)

set(CONTENT "1.0.0
runner: RunnerRecord {
\ttarget: __PGSA string {${TARGET}},
\tbuildId: __PGSA string {${BUILD_ID}},
\tcommit: __PGSA string {${BUILD_COMMIT}},
\tthreads: __PGSA bool {${THREADS}}
}
")

get_filename_component(OUT_DIR "${OUT}" DIRECTORY)
file(MAKE_DIRECTORY "${OUT_DIR}")

# The record is read by columba on any system, and the engine's Serializer only reads LF line endings. file(WRITE)
# writes CRLF on Windows, so the record is written with Unix line endings on every system
file(CONFIGURE OUTPUT "${OUT}" CONTENT "${CONTENT}" @ONLY NEWLINE_STYLE UNIX)
