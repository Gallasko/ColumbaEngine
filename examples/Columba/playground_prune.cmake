# Removes the playground folder's check files from the copy that is served: cmake -DDIR=<copy> -P this
file(GLOB_RECURSE PRUNED "${DIR}/*.test.mjs" "${DIR}/check.mjs")
if(PRUNED)
    file(REMOVE ${PRUNED})
endif()
