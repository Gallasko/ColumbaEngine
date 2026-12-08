# The index of an APK's assets, pg-assets.index
#
#   cmake -DROOT=<assets folder> -DOUT=<file> -P cmake/android_index.cmake
#
# An APK's assets cannot be listed from the app, so the file layer reads this index instead
# (Files/androidfiles.cpp): one path a line, relative to ROOT, with / separators, files only
# (a folder is known from the files under it), sorted bytewise, no ./ prefix, each line ending
# with \n. The index itself, when it is already at ROOT, is not listed.

if(NOT ROOT OR NOT OUT)
    message(FATAL_ERROR "usage: cmake -DROOT=<assets folder> -DOUT=<file> -P android_index.cmake")
endif()

if(NOT IS_DIRECTORY ${ROOT})
    message(FATAL_ERROR "android_index: ${ROOT} is not a folder")
endif()

file(GLOB_RECURSE files LIST_DIRECTORIES false RELATIVE ${ROOT} ${ROOT}/*)

list(REMOVE_ITEM files pg-assets.index)

# A string sort compares the bytes, case and all
list(SORT files COMPARE STRING CASE SENSITIVE)

set(index "")

foreach(file ${files})
    string(APPEND index "${file}\n")
endforeach()

file(WRITE ${OUT} "${index}")
