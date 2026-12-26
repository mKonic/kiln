# kiln_add_app(name SOURCES src... [LIBS lib...] [WHOLE lib...])
#
# An app: a shared library on Android, an executable with a desktop window elsewhere; and
# <name>_debug, which the kiln program runs: with the debug connection, and built so that hot
# reload can replace its functions. What the app is called, its icon and its
# permissions are in kiln.toml beside the app's CMakeLists.txt, which the kiln program reads when
# it packs the app. Folders beside it are used when they are there:
#   assets/           files the app opens by name
#   res/              Android resources: their names in kiln_res.h (R::), their values from
#                     Android on a device and from generated tables on the desktop
#   src/main/kotlin/  an app Gradle builds: the app's half of the JVM bridge (tools/gen-jvm), in
#                     C++ (kiln_bridge.h), C when the app's sources are all C (kiln_bridge_c.h), or Rust
# RUST adds the Rust package beside it (Cargo.toml, a staticlib that uses bindings/rust/kiln);
# SOURCES are then C and C++ to go with it, if any. The kiln crate's features link what they need
# (glass, navigation, database, paging, constraint, streaming).
# WHOLE links a library's every object: the C ABI's (kiln_material3), reached only through kiln.h.
#
# <build>/app/<name>/ holds what is built, and app.txt, which tells the kiln program where.

# Set here, read when the functions run: from another project they still find kiln's files.
set(KILN_APP_MAP ${CMAKE_CURRENT_SOURCE_DIR}/platform/android/app.map CACHE INTERNAL "")
set(KILN_GEN_JVM ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen-jvm CACHE INTERNAL "")
set(KILN_GEN_APP_RES ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen-app-res CACHE INTERNAL "")
set(KILN_ANDROID_RES_PY ${CMAKE_CURRENT_SOURCE_DIR}/tools/android_res.py CACHE INTERNAL "")
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# kiln_app_resources(target dir [TABLE] [ICONS dir]): the app's res/ folder, and the SVG files of its
# icons/ folder, as R:: names (kiln_res.h) and,
# with TABLE (desktop builds), the values the generated tables serve.
function(kiln_app_resources target dir)
    cmake_parse_arguments(RES "TABLE" "ICONS" "" ${ARGN})
    set(out ${CMAKE_CURRENT_BINARY_DIR}/kiln_res/${target})
    file(GLOB_RECURSE files CONFIGURE_DEPENDS ${dir}/*)
    if(RES_ICONS)
        file(GLOB icons CONFIGURE_DEPENDS ${RES_ICONS}/*.svg)
        list(APPEND files ${icons})
    endif()
    # A file renamed or removed is not newer than the names: the list of files changes instead.
    string(REPLACE ";" "\n" list "${files}")
    file(CONFIGURE OUTPUT ${out}/files.txt CONTENT "${list}\n" @ONLY)
    add_custom_command(OUTPUT ${out}/kiln_res.h ${out}/kiln_res_c.h ${out}/kiln_res_table.cpp
                       COMMAND ${Python3_EXECUTABLE} ${KILN_GEN_APP_RES} ${dir} ${out} ${RES_ICONS}
                       DEPENDS ${files} ${out}/files.txt ${KILN_GEN_APP_RES} ${KILN_ANDROID_RES_PY}
                       COMMENT "App resources for ${target}" VERBATIM)
    target_include_directories(${target} PRIVATE ${out})
    if(RES_TABLE)
        target_sources(${target} PRIVATE ${out}/kiln_res_table.cpp)
    else()
        target_sources(${target} PRIVATE ${out}/kiln_res.h)
    endif()
endfunction()

# kiln_rust_library(target dir profile): the package in dir, linked into target.
function(kiln_rust_library target dir profile)
    file(READ ${dir}/Cargo.toml manifest)
    if(NOT manifest MATCHES "name *= *\"([^\"]+)\"")
        message(FATAL_ERROR "${dir}/Cargo.toml has no package name")
    endif()
    string(REPLACE "-" "_" crate ${CMAKE_MATCH_1})
    string(SHA1 id ${dir})
    string(SUBSTRING ${id} 0 8 id)
    set(cargo_dir ${CMAKE_BINARY_DIR}/cargo/${id})
    # kiln is linked here, so its crate only makes the bindings.
    set(environment KILN_LINKED=1 CARGO_TARGET_DIR=${cargo_dir})
    set(arguments build --lib)
    if(ANDROID)
        if(ANDROID_ABI STREQUAL "arm64-v8a")
            set(triple aarch64-linux-android)
        else()
            set(triple x86_64-linux-android)
        endif()
        # For crates with C code of their own.
        string(REPLACE "-" "_" name ${triple})
        string(TOUPPER ${name} upper)
        set(clang ${ANDROID_TOOLCHAIN_ROOT}/bin/${triple}${ANDROID_NATIVE_API_LEVEL}-clang)
        list(APPEND environment CC_${name}=${clang} CXX_${name}=${clang}++ AR_${name}=${CMAKE_AR}
             CARGO_TARGET_${upper}_LINKER=${clang} KILN_NDK=${CMAKE_ANDROID_NDK})
        list(APPEND arguments --target ${triple})
        set(cargo_dir ${cargo_dir}/${triple})
    endif()
    if(profile STREQUAL "release")
        list(APPEND arguments --release)
        # The crates as one: smaller and faster code. An app with a release profile of its own keeps that.
        if(NOT manifest MATCHES "\\[profile\\.release\\]")
            list(APPEND environment CARGO_PROFILE_RELEASE_LTO=fat CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1)
        endif()
    endif()
    set(library ${cargo_dir}/${profile}/lib${crate}.a)
    file(GLOB manifests CONFIGURE_DEPENDS ${dir}/Cargo.toml ${dir}/Cargo.lock ${dir}/build.rs)
    add_custom_command(OUTPUT ${library}
                       COMMAND ${CMAKE_COMMAND} -E env ${environment} cargo ${arguments}
                       COMMAND ${CMAKE_COMMAND} -E touch ${library}
                       DEPENDS ${manifests}
                       DEPFILE ${cargo_dir}/${profile}/lib${crate}.d
                       WORKING_DIRECTORY ${dir} COMMENT "Rust code of ${target}" VERBATIM)
    set(empty ${CMAKE_CURRENT_BINARY_DIR}/kiln_rust.cpp)
    file(CONFIGURE OUTPUT ${empty} CONTENT "// CMake wants a source file; the app is in Rust.\n")
    # All of the app's own code, for what runs as it loads (`on_load!`) in a file that nothing else uses.
    # As a target: CMake links a file that is also a source without the WHOLE_ARCHIVE.
    add_custom_target(${target}_rust DEPENDS ${library})
    add_library(${target}_rust_code STATIC IMPORTED)
    set_target_properties(${target}_rust_code PROPERTIES IMPORTED_LOCATION ${library})
    add_dependencies(${target}_rust_code ${target}_rust)
    target_sources(${target} PRIVATE ${empty})
    target_link_libraries(${target} PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,${target}_rust_code>")
endfunction()

# kiln_shared_libraries(out lib...): the shared libraries among these and what they link, which go into the
# APK with the app.
function(kiln_shared_libraries out)
    set(found "")
    set(seen "")
    set(left ${ARGN})
    while(left)
        list(POP_FRONT left lib)
        if(NOT TARGET ${lib} OR lib MATCHES "^kiln_" OR lib IN_LIST seen)
            continue()
        endif()
        list(APPEND seen ${lib})
        get_target_property(type ${lib} TYPE)
        if(type STREQUAL "SHARED_LIBRARY")
            list(APPEND found ${lib})
        endif()
        foreach(property INTERFACE_LINK_LIBRARIES LINK_LIBRARIES)
            get_target_property(more ${lib} ${property})
            if(more)
                # A static library's private ones are $<LINK_ONLY:...>.
                list(TRANSFORM more REPLACE "^\\$<LINK_ONLY:(.+)>$" "\\1")
                list(APPEND left ${more})
            endif()
        endforeach()
    endwhile()
    set(${out} ${found} PARENT_SCOPE)
endfunction()

function(kiln_add_app name)
    cmake_parse_arguments(APP "RUST" "" "SOURCES;LIBS;WHOLE" ${ARGN})
    if(APP_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "kiln_add_app(${name}): unknown ${APP_UNPARSED_ARGUMENTS} (an app's name, icon and permissions are in kiln.toml)")
    endif()
    set(dir ${CMAKE_CURRENT_SOURCE_DIR})
    set(out ${CMAKE_BINARY_DIR}/app/${name})
    set(targets ${name} ${name}_debug)
    set(rust_libs "")
    if(APP_RUST)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${dir}/Cargo.toml)
        file(READ ${dir}/Cargo.toml manifest)
        foreach(part glass=kiln_glass navigation=kiln_navigation database=kiln_sqlite paging=kiln_paging constraint=kiln_constraintlayout streaming=kiln_streaming)
            string(REPLACE "=" ";" part ${part})
            list(GET part 0 feature)
            list(GET part 1 library)
            if(manifest MATCHES "features *= *\\[[^]]*\"${feature}\"")
                list(APPEND rust_libs ${library})
            endif()
        endforeach()
    endif()
    if(ANDROID)
        add_library(${name} SHARED ${APP_SOURCES})
        add_library(${name}_debug SHARED EXCLUDE_FROM_ALL ${APP_SOURCES})
    else()
        add_executable(${name} ${APP_SOURCES})
        add_executable(${name}_debug EXCLUDE_FROM_ALL ${APP_SOURCES})
    endif()
    foreach(target ${targets})
        # Linked as C++ also for an app in C: kiln is, which CMake cannot tell from ready-made objects.
        set_target_properties(${target} PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${out} RUNTIME_OUTPUT_DIRECTORY ${out} LINKER_LANGUAGE CXX)
        set(whole_libs ${APP_WHOLE})
        if(APP_RUST)
            if(target STREQUAL "${name}_debug")
                kiln_rust_library(${target} ${dir} debug)
            else()
                kiln_rust_library(${target} ${dir} release)
            endif()
            list(APPEND whole_libs kiln_material3)
        endif()
        set(libs ${APP_LIBS} ${rust_libs})
        if(ANDROID)
            # JNI_OnLoad and the natives it registers are reached only from the VM.
            list(PREPEND whole_libs kiln_android)
            target_link_options(${target} PRIVATE -Wl,--no-undefined -Wl,-z,max-page-size=16384)
        else()
            list(PREPEND libs kiln_hostdev)
        endif()
        if(KILN_ATRIUM AND NOT target STREQUAL "${name}_debug")
            # The system has all of kiln in one library: its parts give their headers only.
            foreach(list libs whole_libs)
                list(TRANSFORM ${list} REPLACE "^(kiln_.*)$" "$<COMPILE_ONLY:\\1>")
            endforeach()
            target_link_libraries(${target} PRIVATE kiln_system ${whole_libs})
            set(whole_libs "")
        endif()
        if(target STREQUAL "${name}_debug")
            list(APPEND whole_libs kiln_volition kiln_connect)
            # All of kiln, so that an edit can use any part of it.
            set_target_properties(${target} PROPERTIES LINK_LIBRARY_OVERRIDE
                "WHOLE_ARCHIVE,kiln_core,kiln_foundation,kiln_material3,kiln_glass,kiln_navigation,kiln_constraintlayout,kiln_sqlite,kiln_paging")
            # For hot reload: room for a jump where each function starts, nothing inlined, a
            # section for each variable, and every function kept.
            if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
                set(entry 1)
            else()
                set(entry 5)
            endif()
            target_compile_options(${target} PRIVATE -O0 -fpatchable-function-entry=${entry} -ffunction-sections -fdata-sections)
            if(KILN_COMPILE)
                set_target_properties(${target} PROPERTIES CXX_COMPILER_LAUNCHER "${KILN_COMPILE};compile;--")
            endif()
            target_link_options(${target} PRIVATE -Wl,--no-gc-sections -Wl,--build-id=sha1)
            if(ANDROID)
                target_link_options(${target} PRIVATE -Wl,-Bsymbolic)
            endif()
        elseif(ANDROID)
            # The library exports JNI_OnLoad alone, so the linker drops the code nothing reaches,
            # and folds identical functions whose address is never taken.
            target_link_options(${target} PRIVATE -Wl,--icf=safe -Wl,--version-script=${KILN_APP_MAP})
            set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${KILN_APP_MAP})
        endif()
        if(whole_libs)
            string(REPLACE ";" "," whole "${whole_libs}")
            target_link_libraries(${target} PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,${whole}>")
        endif()
        target_link_libraries(${target} PRIVATE ${libs})
        if(IS_DIRECTORY ${dir}/res OR IS_DIRECTORY ${dir}/icons)
            if(ANDROID)
                kiln_app_resources(${target} ${dir}/res ICONS ${dir}/icons)
            else()
                kiln_app_resources(${target} ${dir}/res TABLE ICONS ${dir}/icons)
            endif()
        endif()
    endforeach()
    if(ANDROID AND IS_DIRECTORY ${dir}/src/main/kotlin)
        file(GLOB_RECURSE kotlin CONFIGURE_DEPENDS ${dir}/src/main/kotlin/*.kt)
        set(bridge ${CMAKE_CURRENT_BINARY_DIR}/kiln_bridge_${name})
        # The language the app has its side in: Rust, C when it has no C++, else C++.
        set(others ${APP_SOURCES})
        list(FILTER others EXCLUDE REGEX "\\.c$")
        if(APP_RUST)
            set(language rust)
            set(more ${bridge}/kiln_bridge_rs.cpp)
        elseif(APP_SOURCES AND NOT others)
            set(language c)
            set(more ${bridge}/kiln_bridge_c.cpp ${bridge}/kiln_bridge_c.h)
        else()
            set(language cpp)
            set(more "")
        endif()
        add_custom_command(OUTPUT ${bridge}/kiln_bridge.h ${bridge}/kiln_bridge.cpp ${more}
                           COMMAND ${Python3_EXECUTABLE} ${KILN_GEN_JVM} --lib ${name} --cpp ${bridge} --for ${language} ${kotlin}
                           DEPENDS ${kotlin} ${KILN_GEN_JVM}
                           COMMENT "JVM bridge for ${name}" VERBATIM)
        foreach(target ${targets})
            target_sources(${target} PRIVATE ${bridge}/kiln_bridge.cpp ${more})
            target_include_directories(${target} PRIVATE ${bridge})
        endforeach()
    endif()
    if(NOT ANDROID AND IS_DIRECTORY ${dir}/assets)
        file(GLOB_RECURSE assets CONFIGURE_DEPENDS ${dir}/assets/*)
        add_custom_command(OUTPUT ${out}/assets.stamp
                           COMMAND ${CMAKE_COMMAND} -E copy_directory ${dir}/assets ${out}/assets
                           COMMAND ${CMAKE_COMMAND} -E touch ${out}/assets.stamp
                           DEPENDS ${assets} VERBATIM)
        add_custom_target(${name}_assets DEPENDS ${out}/assets.stamp)
        add_dependencies(${name} ${name}_assets)
        add_dependencies(${name}_debug ${name}_assets)
    endif()
    # The app's own tests (tests/*.c and *.cpp, kiln_ui_test): <name>_tests, which kiln test runs.
    file(GLOB tests CONFIGURE_DEPENDS ${dir}/tests/*.c ${dir}/tests/*.cpp)
    set(test_line "")
    if(tests)
        set(sources ${APP_SOURCES})
        list(FILTER sources EXCLUDE REGEX "(^|/)main\\.(c|cpp|cc)$")
        add_executable(${name}_tests EXCLUDE_FROM_ALL ${tests} ${sources})
        set_target_properties(${name}_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${out} LINKER_LANGUAGE CXX)
        target_include_directories(${name}_tests PRIVATE ${dir}/src)
        target_link_libraries(${name}_tests PRIVATE kiln_test_main kiln_ui_test ${APP_LIBS} ${APP_WHOLE})
        if(IS_DIRECTORY ${dir}/res)
            kiln_app_resources(${name}_tests ${dir}/res TABLE ICONS ${dir}/icons)   # no Android Resources in a test process
        endif()
        if(ANDROID)
            target_sources(${name}_tests PRIVATE ${CMAKE_SOURCE_DIR}/platform/android/jni/Jvm.cpp ${CMAKE_SOURCE_DIR}/platform/android/jni/Foreign.cpp)
            target_link_options(${name}_tests PRIVATE -Wl,-z,max-page-size=16384)
        endif()
        set(test_line "tests=$<TARGET_FILE:${name}_tests>\n")
    endif()
    set(with_lines "")
    if(ANDROID)
        kiln_shared_libraries(shared ${APP_LIBS})
        foreach(lib ${shared})
            string(APPEND with_lines "with=$<TARGET_FILE:${lib}>\n")
        endforeach()
    endif()
    file(GENERATE OUTPUT ${out}/app.txt CONTENT "dir=${dir}\nbuilt=$<TARGET_FILE:${name}>\ndebug=$<TARGET_FILE:${name}_debug>\n${with_lines}${test_line}")
endfunction()
