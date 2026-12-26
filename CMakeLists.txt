cmake_minimum_required(VERSION 3.24)   # $<LINK_LIBRARY:WHOLE_ARCHIVE,...>
project(kiln LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/Small.cmake)
include(cmake/Hearth.cmake)
include(cmake/Shaders.cmake)

# Clipper2 (polygon booleans behind Path.op).
add_library(clipper2 STATIC vendor/Clipper2/CPP/Clipper2Lib/src/clipper.engine.cpp)
target_include_directories(clipper2 SYSTEM PUBLIC vendor/Clipper2/CPP/Clipper2Lib/include)
# Z carries each point's source curve sample, so Path.op can give curves back.
target_compile_definitions(clipper2 PUBLIC USINGZ)

# kiln_core: platform-independent; never includes JNI or Android headers.
file(GLOB_RECURSE KILN_CORE_SOURCES CONFIGURE_DEPENDS core/src/*.cpp render/*.cpp)
file(GLOB SKIA_SHADOW_SOURCES CONFIGURE_DEPENDS vendor/skia-shadow/src/*.cpp)
add_library(skia_shadow STATIC ${SKIA_SHADOW_SOURCES})
target_include_directories(skia_shadow PUBLIC vendor/skia-shadow/src)
# Select Skia's curve subdivision, not its non-Ganesh control-polygon fallback.
target_compile_definitions(skia_shadow PRIVATE SK_GANESH)
# streaming: HLS, DASH, SmoothStreaming and RTSP for the player (LIBS kiln_streaming), its own library
# as an app that plays files has no way to tell that it needs none of them (media/stream/Streaming.h).
set(KILN_STREAMING_SOURCES ${KILN_CORE_SOURCES})
list(FILTER KILN_STREAMING_SOURCES INCLUDE REGEX "/media/(hls/|dash/|rtsp/|smoothstreaming/SsManifest|stream/AdaptiveFormats)")
list(REMOVE_ITEM KILN_CORE_SOURCES ${KILN_STREAMING_SOURCES})
# Atrium OS: a Linux whose compositor takes buffers and whose services come through libatrium.
option(KILN_ATRIUM "Build for Atrium OS" OFF)
set(ATRIUM_SDK "" CACHE PATH "The sysroot of Atrium's SDK (libatrium.so and its headers)")
if(KILN_ATRIUM)
    set(CMAKE_SKIP_RPATH ON)   # the system has them where the loader looks
endif()
if(KILN_ATRIUM)
    list(FILTER KILN_CORE_SOURCES EXCLUDE REGEX "/net/HttpCurl")
endif()
add_library(kiln_core STATIC ${KILN_CORE_SOURCES})
target_include_directories(kiln_core PUBLIC include core/src render)
target_link_libraries(kiln_core PUBLIC hearth PRIVATE clipper2 skia_shadow)
target_compile_options(kiln_core PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)
kiln_embed_shaders(kiln_core render/shaders)
if(ANDROID)
    # Locale matching uses the NDK's ICU API even without the JNI platform layer.
    # PGS subtitle samples may be zlib-compressed; Android exports zlib from the NDK.
    target_link_libraries(kiln_core PRIVATE icu z)
elseif(KILN_ATRIUM)
    find_package(ZLIB REQUIRED)
    target_sources(kiln_core PRIVATE platform/atrium/AtriumHttp.cpp)
    target_include_directories(kiln_core SYSTEM PUBLIC ${ATRIUM_SDK}/usr/include)
    target_link_libraries(kiln_core PRIVATE ZLIB::ZLIB ${ATRIUM_SDK}/usr/lib/libatrium.so)
else()
    # net::Fetch on the desktop (Android goes through HttpURLConnection).
    find_package(CURL REQUIRED)
    find_package(ZLIB REQUIRED)
    target_link_libraries(kiln_core PRIVATE CURL::libcurl ZLIB::ZLIB)
endif()

add_library(kiln_streaming STATIC ${KILN_STREAMING_SOURCES})
target_link_libraries(kiln_streaming PUBLIC kiln_core)
target_link_options(kiln_streaming INTERFACE -Wl,--undefined=kiln_streaming)   # nothing else names it
target_compile_options(kiln_streaming PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)

# Volition's commands (the debug endpoint): linked whole into debug apps and the tests only.
file(GLOB_RECURSE KILN_VOLITION_SOURCES CONFIGURE_DEPENDS volition/src/*.cpp)
add_library(kiln_volition STATIC ${KILN_VOLITION_SOURCES})
target_link_libraries(kiln_volition PUBLIC kiln_core)
target_compile_options(kiln_volition PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)

# The debug connection (hot reload): linked whole into debug apps only.
file(GLOB_RECURSE KILN_CONNECT_SOURCES CONFIGURE_DEPENDS connect/src/*.cpp)
add_library(kiln_connect STATIC ${KILN_CONNECT_SOURCES})
target_include_directories(kiln_connect PUBLIC connect/src)
target_link_libraries(kiln_connect PUBLIC kiln_core)
target_compile_options(kiln_connect PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

file(GLOB_RECURSE KILN_FOUNDATION_SOURCES CONFIGURE_DEPENDS foundation/src/*.cpp)
add_library(kiln_foundation STATIC ${KILN_FOUNDATION_SOURCES})
target_include_directories(kiln_foundation PUBLIC foundation/src)
target_link_libraries(kiln_foundation PUBLIC kiln_core)
target_compile_options(kiln_foundation PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)

# glass: glass controls (LIBS kiln_glass).
file(GLOB_RECURSE KILN_GLASS_SOURCES CONFIGURE_DEPENDS glass/src/*.cpp)
add_library(kiln_glass STATIC ${KILN_GLASS_SOURCES})
target_include_directories(kiln_glass PUBLIC glass/src)
target_link_libraries(kiln_glass PUBLIC kiln_foundation)
if(KILN_ATRIUM)
    target_compile_definitions(kiln_glass PUBLIC KILN_ATRIUM)   # its look by default
endif()
target_compile_options(kiln_glass PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)

# navigation3: header-only (templates over the key type).
add_library(kiln_navigation3 INTERFACE)
target_include_directories(kiln_navigation3 INTERFACE navigation3/src)
target_link_libraries(kiln_navigation3 INTERFACE kiln_foundation)

# navigation: navigation-common, -runtime and -compose (routes, NavController, NavHost).
file(GLOB_RECURSE KILN_NAVIGATION_SOURCES CONFIGURE_DEPENDS navigation/src/*.cpp)
add_library(kiln_navigation STATIC ${KILN_NAVIGATION_SOURCES})
target_include_directories(kiln_navigation PUBLIC navigation/src)
target_link_libraries(kiln_navigation PUBLIC kiln_foundation)
target_compile_options(kiln_navigation PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)

# constraintlayout: constraintlayout-core's solver and widgets, and constraintlayout-compose's
# ConstraintLayout. No FMA contraction, so float results match the Java solver's.
file(GLOB_RECURSE KILN_CONSTRAINTLAYOUT_SOURCES CONFIGURE_DEPENDS constraintlayout/src/*.cpp)
add_library(kiln_constraintlayout STATIC ${KILN_CONSTRAINTLAYOUT_SOURCES})
target_include_directories(kiln_constraintlayout PUBLIC constraintlayout/src)
target_link_libraries(kiln_constraintlayout PUBLIC kiln_foundation)
target_compile_options(kiln_constraintlayout PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)

# ui_test: the UI testing library (Compose ui-test): finders, matchers, actions, asserts and
# the main clock over the semantics tree, on the host and on devices.
file(GLOB_RECURSE KILN_UI_TEST_SOURCES CONFIGURE_DEPENDS testing/src/*.cpp)
add_library(kiln_ui_test STATIC ${KILN_UI_TEST_SOURCES})
target_include_directories(kiln_ui_test PUBLIC testing/src)
target_link_libraries(kiln_ui_test PUBLIC kiln_foundation)
target_compile_options(kiln_ui_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)
# The main of a test executable: TEST cases (kiln/test/Check.h), run by name.
add_library(kiln_test_main STATIC testing/main/Main.cpp)
target_link_libraries(kiln_test_main PUBLIC kiln_ui_test)
# Optional write-site diagnostics for UI test assertions. libstdc++ ships
# std::stacktrace in a separate archive on hosts that support it.
if(NOT ANDROID)
    include(CheckCXXSourceCompiles)
    include(CMakePushCheckState)
    cmake_push_check_state(RESET)
    set(CMAKE_REQUIRED_LIBRARIES stdc++exp)
    check_cxx_source_compiles("#include <stacktrace>
        int main() { return std::stacktrace::current().empty(); }" KILN_TEST_STACKTRACE)
    cmake_pop_check_state()
    if(KILN_TEST_STACKTRACE)
        target_link_libraries(kiln_ui_test PRIVATE stdc++exp)
        set_source_files_properties(testing/src/kiln/test/StateIntegrity.cpp PROPERTIES COMPILE_DEFINITIONS KILN_TEST_STACKTRACE)
    endif()
endif()

# sqlite: the SQLite amalgamation (vendor/sqlite; the NDK does not export the platform's) built
# with androidx sqlite-bundled's options, and kiln's wrapper (connections, statements, a
# database with migrations and observed queries). Apps name it in LIBS; sqlite3.h is public.
add_library(kiln_sqlite3 STATIC vendor/sqlite/sqlite3.c)
target_include_directories(kiln_sqlite3 SYSTEM PUBLIC vendor/sqlite)
target_compile_definitions(kiln_sqlite3 PRIVATE
    HAVE_USLEEP=1 SQLITE_DEFAULT_AUTOVACUUM=1 SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_DEFAULT_WAL_SYNCHRONOUS=1
    SQLITE_ENABLE_COLUMN_METADATA SQLITE_ENABLE_FTS3 SQLITE_ENABLE_FTS3_PARENTHESIS SQLITE_ENABLE_FTS4
    SQLITE_ENABLE_FTS5 SQLITE_ENABLE_JSON1 SQLITE_ENABLE_MATH_FUNCTIONS SQLITE_ENABLE_NORMALIZE
    SQLITE_ENABLE_RTREE SQLITE_ENABLE_STAT4 SQLITE_HAVE_ISNAN SQLITE_OMIT_BUILTIN_TEST SQLITE_OMIT_DEPRECATED
    SQLITE_OMIT_PROGRESS_CALLBACK SQLITE_OMIT_SHARED_CACHE SQLITE_SECURE_DELETE SQLITE_TEMP_STORE=3
    SQLITE_THREADSAFE=2)
# For size: half a megabyte less, and only reading through whole tables takes longer (8%).
target_compile_options(kiln_sqlite3 PRIVATE -w $<$<NOT:$<CONFIG:Debug>>:-Os>)
file(GLOB_RECURSE KILN_SQLITE_SOURCES CONFIGURE_DEPENDS sqlite/src/*.cpp)
add_library(kiln_sqlite STATIC ${KILN_SQLITE_SOURCES})
target_include_directories(kiln_sqlite PUBLIC sqlite/src)
target_link_libraries(kiln_sqlite PUBLIC kiln_foundation kiln_sqlite3)
target_compile_options(kiln_sqlite PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

# paging: paging-common and paging-compose (PagingSource, Pager, CachedIn, LazyPagingItems):
# templates over the item type, and the forms other languages use.
file(GLOB_RECURSE KILN_PAGING_SOURCES CONFIGURE_DEPENDS paging/src/*.cpp)
add_library(kiln_paging STATIC ${KILN_PAGING_SOURCES})
target_include_directories(kiln_paging PUBLIC paging/src)
target_link_libraries(kiln_paging PUBLIC kiln_foundation)
target_compile_options(kiln_paging PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

file(GLOB_RECURSE MCU_SOURCES CONFIGURE_DEPENDS vendor/material-color-utilities/cpp/*.cc)
add_library(mcu STATIC ${MCU_SOURCES})
target_include_directories(mcu PUBLIC vendor/material-color-utilities PRIVATE vendor/material-color-utilities/compat)
# It calls abs() on doubles without std::. Only the C++ math.h makes that the floating-point one
# everywhere; without it some compilers take C's, for whole numbers.
target_compile_options(mcu PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-include math.h>)

file(GLOB_RECURSE KILN_MATERIAL3_SOURCES CONFIGURE_DEPENDS material3/src/*.cpp)
add_library(kiln_material3 STATIC ${KILN_MATERIAL3_SOURCES})
target_include_directories(kiln_material3 PUBLIC material3/src)
target_link_libraries(kiln_material3 PUBLIC kiln_foundation kiln_navigation3 PRIVATE mcu)
target_compile_options(kiln_material3 PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)

if(ANDROID)
    file(GLOB KILN_ANDROID_SOURCES CONFIGURE_DEPENDS platform/android/jni/*.cpp)
    add_library(kiln_android STATIC ${KILN_ANDROID_SOURCES})
    target_link_libraries(kiln_android PUBLIC kiln_foundation jnigraphics android nativewindow log mediandk aaudio camera2ndk)
    target_compile_options(kiln_android PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)
elseif(KILN_ATRIUM)
    file(GLOB KILN_ATRIUM_SOURCES CONFIGURE_DEPENDS platform/atrium/*.cpp)
    list(FILTER KILN_ATRIUM_SOURCES EXCLUDE REGEX "/AtriumHttp")
    # Named as the desktop's: apps link it by that name.
    add_library(kiln_hostdev STATIC ${KILN_ATRIUM_SOURCES} platform/hostdev/HostText.cpp platform/hostdev/HostImage.cpp)
    target_compile_options(kiln_hostdev PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(HB REQUIRED IMPORTED_TARGET harfbuzz freetype2 libpng libjpeg)
    target_link_libraries(kiln_hostdev PUBLIC kiln_foundation PkgConfig::HB ${ATRIUM_SDK}/usr/lib/libatrium.so)
    # All of kiln as one library of the system's, which every app shares (libkiln.so). It has `main`,
    # and calls the app's kiln_main.
    file(WRITE ${CMAKE_BINARY_DIR}/kiln_system.cpp "")
    add_library(kiln_system SHARED ${CMAKE_BINARY_DIR}/kiln_system.cpp)
    set_target_properties(kiln_system PROPERTIES OUTPUT_NAME kiln SOVERSION 0)
    target_link_libraries(kiln_system PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,kiln_hostdev,kiln_core,kiln_streaming,kiln_foundation,kiln_material3,kiln_glass,kiln_navigation,kiln_constraintlayout,kiln_sqlite,kiln_paging,hearth>")
    target_link_libraries(kiln_system INTERFACE ${ATRIUM_SDK}/usr/lib/libatrium.so)   # apps may call it too
    target_link_options(kiln_system INTERFACE -Wl,-rpath-link,${ATRIUM_SDK}/usr/lib)
    target_link_options(kiln_system PRIVATE -Wl,-Bsymbolic-functions -Wl,--gc-sections -Wl,-z,pack-relative-relocs)
else()
    file(GLOB KILN_HOSTDEV_SOURCES CONFIGURE_DEPENDS platform/hostdev/*.cpp)
    find_package(glfw3 REQUIRED)
    add_library(kiln_hostdev STATIC ${KILN_HOSTDEV_SOURCES})
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(HB REQUIRED IMPORTED_TARGET harfbuzz freetype2 libpng libjpeg)
    target_link_libraries(kiln_hostdev PUBLIC kiln_foundation glfw PkgConfig::HB)
endif()

# The kiln program names a folder with these libraries' objects when it has them ready-made: they are
# taken in place of the sources (toolkit/src/ready.rs).
set(KILN_READY "" CACHE PATH "Objects of kiln's libraries, ready-made")
if(KILN_READY)
    file(GLOB libraries LIST_DIRECTORIES true RELATIVE ${KILN_READY} ${KILN_READY}/*)
    foreach(library ${libraries})
        file(GLOB objects ${KILN_READY}/${library}/*.o)
        if(objects)
            set_target_properties(${library} PROPERTIES SOURCES "${objects}" LINKER_LANGUAGE CXX)
        endif()
    endforeach()
endif()

include(cmake/KilnApp.cmake)
# An app elsewhere (the kiln program sets this to the one it builds) takes the samples' place, whose
# names it may use. kiln's libraries are built once for all of them.
set(KILN_APPS "" CACHE STRING "Folders of apps to build with kiln, instead of its samples")
foreach(dir ${KILN_APPS})
    file(TO_CMAKE_PATH ${dir} dir)
    string(SHA1 id ${dir})
    string(SUBSTRING ${id} 0 8 id)
    get_filename_component(app ${dir} NAME)
    add_subdirectory(${dir} ${CMAKE_BINARY_DIR}/external/${app}-${id})
endforeach()
if(NOT KILN_APPS)
    file(GLOB samples RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/samples CONFIGURE_DEPENDS samples/*/kiln.toml)
endif()
foreach(sample ${samples})
    get_filename_component(sample ${sample} DIRECTORY)
    # Gradle builds the JVM bridge's samples, for Android only.
    if(ANDROID OR NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/samples/${sample}/build.gradle.kts)
        add_subdirectory(samples/${sample})
    endif()
endforeach()

if(NOT ANDROID AND NOT KILN_ATRIUM)
    add_subdirectory(devtools)
endif()

if(KILN_ATRIUM)
    return()
endif()
enable_testing()
file(GLOB KILN_TEST_SOURCES CONFIGURE_DEPENDS tests/*.cpp)
# tests/capi: content written in C against include/kiln (the header must stay valid C).
file(GLOB KILN_CAPI_TEST_SOURCES CONFIGURE_DEPENDS tests/capi/*.c tests/capi/*.cpp)
set_source_files_properties(${KILN_CAPI_TEST_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wpedantic;-Werror")
# A test reads its own file's name in a stack trace, also where nothing else has debug information.
set_source_files_properties(tests/SnapshotApplyTests.cpp PROPERTIES COMPILE_OPTIONS -g1)
# Only the upstream quantizer tests include mcu's private implementation headers.
set_source_files_properties(tests/ColorQuantizerTests.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/vendor/material-color-utilities")
add_executable(kiln_tests ${KILN_TEST_SOURCES} ${KILN_CAPI_TEST_SOURCES})
# App resources as an app has them: R:: names and, everywhere (no Android Resources in the test
# process), the generated tables.
kiln_app_resources(kiln_tests ${CMAKE_SOURCE_DIR}/tests/res TABLE ICONS ${CMAKE_SOURCE_DIR}/tests/icons)
target_link_libraries(kiln_tests PRIVATE kiln_material3 kiln_glass kiln_navigation kiln_constraintlayout kiln_sqlite kiln_paging kiln_streaming kiln_test_main "$<LINK_LIBRARY:WHOLE_ARCHIVE,kiln_volition>")
# Content in Rust, for RustTests.cpp.
kiln_rust_library(kiln_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/rust debug)
if(ANDROID)
    # Run on a device with `kiln test -d <device>`, which builds it and pushes it to /data/local/tmp.
    set_target_properties(kiln_tests PROPERTIES EXCLUDE_FROM_ALL ON)
    # The JNI helpers that foundation's Android views use; an app gets them with kiln's platform layer.
    target_sources(kiln_tests PRIVATE platform/android/jni/Jvm.cpp platform/android/jni/Foreign.cpp)
    target_compile_options(kiln_tests PRIVATE -ffp-contract=off)   # as the code whose results they work out
    target_link_options(kiln_tests PRIVATE -Wl,-z,max-page-size=16384)
else()
    add_test(NAME kiln_tests COMMAND kiln_tests)
endif()
