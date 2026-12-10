# Removes the playground folder's test files from the copy that is served: cmake -DDIR=<copy> -P this
file(GLOB_RECURSE PRUNED "${DIR}/*.test.mjs")
if(PRUNED)
    file(REMOVE ${PRUNED})
endif()
