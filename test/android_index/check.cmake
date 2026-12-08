# The ctest android_index_format: cmake/android_index.cmake over a fixture, against expected.index
#
#   cmake -DSOURCE_DIR=<repository> -DWORK=<scratch folder> -P test/android_index/check.cmake
#
# The fixture is copied to WORK first, with the empty folder e/ that git cannot keep: a folder
# holds no line of the index, only its files do. Then the names aapt leaves out of an APK (not
# listed) and their near misses (listed), written here so no .gitignore can drop them.

set(fixture ${SOURCE_DIR}/test/android_index)

file(REMOVE_RECURSE ${WORK})
file(COPY ${fixture}/assets DESTINATION ${WORK})
file(MAKE_DIRECTORY ${WORK}/assets/e)

foreach(ignored .hidden a/.dot/x.txt _private/y.txt a/_skip/z.txt Thumbs.db a/b/c.pg~ x.SCC CVS/Entries picasa.ini)
    file(WRITE ${WORK}/assets/${ignored} "ignored")
endforeach()

foreach(listed _kept.txt a/b_c/d.txt)
    file(WRITE ${WORK}/assets/${listed} "listed")
endforeach()

execute_process(
    COMMAND ${CMAKE_COMMAND} -DROOT=${WORK}/assets -DOUT=${WORK}/pg-assets.index -P ${SOURCE_DIR}/cmake/android_index.cmake
    RESULT_VARIABLE written
)

if(NOT written EQUAL 0)
    message(FATAL_ERROR "android_index.cmake failed (${written})")
endif()

execute_process(
    COMMAND ${CMAKE_COMMAND} -E compare_files ${WORK}/pg-assets.index ${fixture}/expected.index
    RESULT_VARIABLE same
)

if(NOT same EQUAL 0)
    file(READ ${WORK}/pg-assets.index got)
    message(FATAL_ERROR "The index differs from expected.index; it reads:\n${got}")
endif()
