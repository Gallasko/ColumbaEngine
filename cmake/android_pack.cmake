# A game packed as an APK: run by the <Game>Apk target of pg_android_app (cmake/ColumbaAndroid.cmake),
# with every value of the call passed as -D:
#
#   SOURCE_DIR, TREE        the repository and the Android build tree
#   TARGET                  the game's target
#   PACKAGE, LABEL          the application id and the name under the icon
#   ORIENTATION             the manifest's screenOrientation (sensorLandscape, portrait, fullSensor)
#   VERSION_CODE, VERSION_NAME
#   ICON                    the launcher icon, a png ("" keeps SDL's)
#   ASSETS                  the files and folders the game reads, <path> or <path>@<dest>
#   ABI, LIB                this tree's ABI and its libmain.so
#   LIB_PATH, ABI_TREES     libmain.so's place in a tree, and the other trees whose ABIs join the APK
#   TEMPLATE, SDL_PROJECT   /templates/android and SDL's android-project
#
# Into <TREE>/<TARGET>-android/: the project, filled; app/src/main/jniLibs/<abi>/libmain.so; the
# assets and their index, pg-assets.index. Then Gradle packs it, and <TREE>/<TARGET>.apk (and
# .aab with a keystore) is what it made. Gradle's own folders (.gradle, app/build) are kept from
# one pack to the next; app/src is made again each time, so nothing a past pack copied lingers.

# IN_LIST, in a script run with -P
cmake_policy(SET CMP0057 NEW)

set(project ${TREE}/${TARGET}-android)
set(main ${project}/app/src/main)

# 1. The template and SDL's Java code

file(REMOVE_RECURSE ${main})
file(MAKE_DIRECTORY ${project})

file(COPY ${TEMPLATE}/ DESTINATION ${project}
     PATTERN "*.in" EXCLUDE
     PATTERN "gradlew" EXCLUDE)

file(COPY ${TEMPLATE}/gradlew DESTINATION ${project}
     FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

file(COPY ${SDL_PROJECT}/app/src/main/java/org/libsdl/app DESTINATION ${main}/java/org/libsdl)

# The launcher icon in each density SDL gives one, the game's own when it has one
file(GLOB mipmaps LIST_DIRECTORIES true ${SDL_PROJECT}/app/src/main/res/mipmap-*)

foreach(mipmap ${mipmaps})
    get_filename_component(density ${mipmap} NAME)

    if(ICON)
        configure_file(${ICON} ${main}/res/${density}/ic_launcher.png COPYONLY)
    else()
        configure_file(${mipmap}/ic_launcher.png ${main}/res/${density}/ic_launcher.png COPYONLY)
    endif()
endforeach()

# 2. The .in files

# The label is an XML attribute; the version name a Groovy string
set(PG_LABEL "${LABEL}")
string(REPLACE "&" "&amp;" PG_LABEL "${PG_LABEL}")
string(REPLACE "<" "&lt;" PG_LABEL "${PG_LABEL}")
string(REPLACE ">" "&gt;" PG_LABEL "${PG_LABEL}")
string(REPLACE "\"" "&quot;" PG_LABEL "${PG_LABEL}")

set(PG_VERSION_NAME "${VERSION_NAME}")
string(REPLACE "\\" "\\\\" PG_VERSION_NAME "${PG_VERSION_NAME}")
string(REPLACE "\"" "\\\"" PG_VERSION_NAME "${PG_VERSION_NAME}")
string(REPLACE "$" "\\$" PG_VERSION_NAME "${PG_VERSION_NAME}")

set(PG_PACKAGE "${PACKAGE}")
set(PG_ORIENTATION "${ORIENTATION}")
set(PG_VERSION_CODE "${VERSION_CODE}")

string(REPLACE "." "/" packageFolder "${PACKAGE}")

configure_file(${TEMPLATE}/app/build.gradle.in ${project}/app/build.gradle @ONLY)
configure_file(${TEMPLATE}/app/src/main/AndroidManifest.xml.in ${main}/AndroidManifest.xml @ONLY)
configure_file(${TEMPLATE}/GameActivity.java.in ${main}/java/${packageFolder}/GameActivity.java @ONLY)

# 3. libmain.so, this tree's and the other trees'

if(NOT EXISTS ${LIB})
    message(FATAL_ERROR "${LIB} is not built: make ${TARGET}")
endif()

file(COPY ${LIB} DESTINATION ${main}/jniLibs/${ABI})

set(abis ${ABI})

foreach(tree ${ABI_TREES})
    set(cache ${tree}/CMakeCache.txt)

    if(NOT EXISTS ${cache})
        message(FATAL_ERROR "PG_ANDROID_ABI_TREES: ${tree} is not a configured build tree")
    endif()

    file(STRINGS ${cache} treeAbi REGEX "^ANDROID_ABI:")
    string(REGEX REPLACE "^ANDROID_ABI:[A-Z]+=" "" treeAbi "${treeAbi}")

    if(NOT treeAbi)
        message(FATAL_ERROR "PG_ANDROID_ABI_TREES: ${tree} is not an Android tree (no ANDROID_ABI)")
    endif()

    if(treeAbi IN_LIST abis)
        message(FATAL_ERROR "PG_ANDROID_ABI_TREES: ${tree} is ${treeAbi} too, an ABI the APK already has")
    endif()

    if(NOT EXISTS ${tree}/${LIB_PATH})
        message(FATAL_ERROR "${tree}/${LIB_PATH} is not built: make ${TARGET} in ${tree}")
    endif()

    file(COPY ${tree}/${LIB_PATH} DESTINATION ${main}/jniLibs/${treeAbi})
    list(APPEND abis ${treeAbi})
endforeach()

# 4. The assets

set(assets ${main}/assets)
file(MAKE_DIRECTORY ${assets})

foreach(asset ${ASSETS})
    string(FIND "${asset}" "@" at REVERSE)

    if(at EQUAL -1)
        set(from "${asset}")
        set(to "${asset}")

        if(IS_ABSOLUTE "${from}")
            message(FATAL_ERROR "ASSETS: ${from} is absolute, give it its place in the APK: ${from}@<dest>")
        endif()
    else()
        string(SUBSTRING "${asset}" 0 ${at} from)
        math(EXPR at "${at} + 1")
        string(SUBSTRING "${asset}" ${at} -1 to)
    endif()

    string(REGEX REPLACE "/+$" "" to "${to}")

    # A path of the source tree is a source: its compiled scripts are left out, as on web, and
    # compiled from it on the device. A path the build made is taken whole
    if(IS_ABSOLUTE "${from}")
        set(fromSource FALSE)
    else()
        set(from ${SOURCE_DIR}/${from})
        set(fromSource TRUE)
    endif()

    if(NOT EXISTS ${from})
        message(FATAL_ERROR "ASSETS: ${from} does not exist")
    endif()

    if(IS_DIRECTORY ${from})
        if(fromSource)
            file(COPY ${from}/ DESTINATION ${assets}/${to} PATTERN "*.pgc" EXCLUDE)
        else()
            file(COPY ${from}/ DESTINATION ${assets}/${to})
        endif()
    else()
        configure_file(${from} ${assets}/${to} COPYONLY)
    endif()
endforeach()

# 5. Their index

execute_process(
    COMMAND ${CMAKE_COMMAND} -DROOT=${assets} -DOUT=${assets}/pg-assets.index -P ${CMAKE_CURRENT_LIST_DIR}/android_index.cmake
    RESULT_VARIABLE indexed
)

if(NOT indexed EQUAL 0)
    message(FATAL_ERROR "The assets' index could not be written")
endif()

# 6. Gradle: a debug APK, or with a keystore a signed bundle and APK for a release

if(NOT DEFINED ENV{ANDROID_HOME} AND NOT DEFINED ENV{ANDROID_SDK_ROOT})
    message(FATAL_ERROR "Gradle needs the SDK: set ANDROID_HOME (docs/android.md)")
endif()

if(DEFINED ENV{PG_ANDROID_KEYSTORE} AND NOT "$ENV{PG_ANDROID_KEYSTORE}" STREQUAL "")
    foreach(secret PG_ANDROID_KEY_ALIAS PG_ANDROID_KEYSTORE_PASSWORD PG_ANDROID_KEY_PASSWORD)
        if(NOT DEFINED ENV{${secret}})
            message(FATAL_ERROR "PG_ANDROID_KEYSTORE is set, ${secret} is not: a release is signed with all four (docs/android.md)")
        endif()
    endforeach()

    set(release TRUE)
    set(tasks bundleRelease assembleRelease)
else()
    set(release FALSE)
    set(tasks assembleDebug)
endif()

message(STATUS "Packing ${TARGET} (${abis}) with Gradle: ${tasks}")

execute_process(
    COMMAND ${project}/gradlew ${tasks}
    WORKING_DIRECTORY ${project}
    RESULT_VARIABLE packed
)

if(NOT packed EQUAL 0)
    message(FATAL_ERROR "Gradle could not pack ${TARGET} (${packed})")
endif()

# 7. What it made, beside the tree's other outputs

if(release)
    set(outputs
        ${project}/app/build/outputs/apk/release/app-release.apk ${TREE}/${TARGET}.apk
        ${project}/app/build/outputs/bundle/release/app-release.aab ${TREE}/${TARGET}.aab
    )
else()
    set(outputs ${project}/app/build/outputs/apk/debug/app-debug.apk ${TREE}/${TARGET}.apk)
endif()

while(outputs)
    list(POP_FRONT outputs made kept)

    if(NOT EXISTS ${made})
        message(FATAL_ERROR "Gradle succeeded but ${made} is not there")
    endif()

    # A copy that failed would leave the last pack's file for Install
    execute_process(COMMAND ${CMAKE_COMMAND} -E copy ${made} ${kept} RESULT_VARIABLE copied)

    if(NOT copied EQUAL 0)
        message(FATAL_ERROR "${made} could not be copied to ${kept} (${copied})")
    endif()

    message(STATUS "${kept}")
endwhile()
