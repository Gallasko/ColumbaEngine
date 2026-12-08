# The index of an APK's assets, pg-assets.index
#
#   cmake -DROOT=<assets folder> -DOUT=<file> -P cmake/android_index.cmake
#
# An APK's assets cannot be listed from the app, so the file layer reads this index instead
# (Files/androidfiles.cpp): one path a line, relative to ROOT, with / separators, files only
# (a folder is known from the files under it), sorted bytewise, no ./ prefix, each line ending
# with \n. The index itself, when it is already at ROOT, is not listed.
#
# Nor is what aapt leaves out of the APK, by its default ignoreAssetsPattern
# (!.svn:!.git:!.ds_store:!*.scc:.*:<dir>_*:!CVS:!thumbs.db:!picasa.ini:!*~), matched without case on
# every name of the path: a name starting with ".", a folder starting with "_", CVS, thumbs.db,
# picasa.ini, *.scc and *~. Listed, such a file would read as missing on the device only.

if(NOT ROOT OR NOT OUT)
    message(FATAL_ERROR "usage: cmake -DROOT=<assets folder> -DOUT=<file> -P android_index.cmake")
endif()

if(NOT IS_DIRECTORY ${ROOT})
    message(FATAL_ERROR "android_index: ${ROOT} is not a folder")
endif()

file(GLOB_RECURSE files LIST_DIRECTORIES false RELATIVE ${ROOT} ${ROOT}/*)

list(REMOVE_ITEM files pg-assets.index)

function(aapt_ignores path out)
    string(TOLOWER "${path}" lower)
    string(REPLACE "/" ";" names "${lower}")
    list(LENGTH names count)
    math(EXPR last "${count} - 1")

    set(index 0)

    foreach(name IN LISTS names)
        if(name MATCHES "^\\." OR name MATCHES "\\.scc$" OR name MATCHES "~$"
           OR name STREQUAL "cvs" OR name STREQUAL "thumbs.db" OR name STREQUAL "picasa.ini")
            set(${out} TRUE PARENT_SCOPE)
            return()
        endif()

        if(index LESS last AND name MATCHES "^_")
            set(${out} TRUE PARENT_SCOPE)
            return()
        endif()

        math(EXPR index "${index} + 1")
    endforeach()

    set(${out} FALSE PARENT_SCOPE)
endfunction()

set(kept "")

foreach(file IN LISTS files)
    aapt_ignores("${file}" ignored)

    if(NOT ignored)
        list(APPEND kept "${file}")
    endif()
endforeach()

set(files ${kept})

# A string sort compares the bytes, case and all
list(SORT files COMPARE STRING CASE SENSITIVE)

set(index "")

foreach(file ${files})
    string(APPEND index "${file}\n")
endforeach()

file(WRITE ${OUT} "${index}")
