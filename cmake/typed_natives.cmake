# Typed natives (phase 3): a script's `native fun`s compiled to C++ and built into a target.
#
#   pg_typed_natives(<target> <name> <entry.pg> [DEPENDS <other .pg>...])
#
# 1. PgCompilerBootstrap compiles <entry.pg> at O3 and writes the typed AST of each native fun to
#    ${CMAKE_BINARY_DIR}/natives/<name>.sz (--typed-natives).
# 2. tools/gen_natives.pg writes ${CMAKE_BINARY_DIR}/natives/<name>.natives.cpp from it.
# 3. That file joins <target>'s sources: it registers each native by (name, hash) when the program
#    starts, and the define of a native fun takes its C++ (OP_Native_Or_Closure).
#
# The generated file is never committed. Only targets that call this build it: there is no
# bootstrap cycle.

function(pg_typed_natives target name entry)
    cmake_parse_arguments(PTN "" "" "DEPENDS" ${ARGN})

    set(dir ${CMAKE_BINARY_DIR}/natives)
    set(typed ${dir}/${name}.sz)
    set(generated ${dir}/${name}.natives.cpp)

    add_custom_command(
        OUTPUT ${generated}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${dir}
        COMMAND $<TARGET_FILE:PgCompilerBootstrap> -O3 --typed-natives ${typed} ${entry}
        COMMAND $<TARGET_FILE:PgCompilerBootstrap> ${CMAKE_SOURCE_DIR}/tools/gen_natives.pg ${typed} ${generated} ${name}
        DEPENDS ${entry} ${PTN_DEPENDS} ${CMAKE_SOURCE_DIR}/tools/gen_natives.pg PgCompilerBootstrap
        COMMENT "Typed natives: ${entry} -> natives/${name}.natives.cpp"
        VERBATIM
    )

    target_sources(${target} PRIVATE ${generated})
endfunction()
