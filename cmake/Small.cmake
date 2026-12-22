# Code that never runs for each frame, pixel or sound sample is compiled for size: reading media
# formats, cameras, the web, background work, widgets, navigation, databases, what a screen reader
# is told, the C API's calls that make content, setting up Vulkan, and calls to Android's services.
# It is nearly half of an app that plays media. The rest keeps -O2: as -Os, drawing the catalog
# takes about a tenth longer.
file(GLOB_RECURSE KILN_SMALL_SOURCES CONFIGURE_DEPENDS
    core/src/kiln/media/*.cpp core/src/kiln/net/*.cpp core/src/kiln/work/*.cpp core/src/kiln/glance/*.cpp
    core/src/kiln/speech/*.cpp core/src/kiln/datastore/*.cpp core/src/kiln/security/*.cpp
    foundation/src/kiln/foundation/platform/*.cpp foundation/src/kiln/foundation/playback/*.cpp
    foundation/src/kiln/foundation/capture/*.cpp foundation/src/kiln/foundation/activity/*.cpp
    foundation/src/kiln/foundation/widgets/*.cpp
    foundation/src/kiln/capi/PlatformCApi.gen.cpp foundation/src/kiln/capi/PlayerCApi.gen.cpp
    foundation/src/kiln/capi/CameraCApi.gen.cpp foundation/src/kiln/capi/WidgetCApi.gen.cpp
    core/src/kiln/ui/Accessibility*.cpp core/src/kiln/text/Html.cpp core/src/kiln/graphics/vector/Svg.cpp
    material3/src/kiln/capi/*.gen.cpp navigation/src/*.cpp sqlite/src/*.cpp paging/src/kiln/capi/*.gen.cpp
    platform/android/jni/*.cpp)
# Sound samples, pixels, the text drawn each frame, and the animation between two screens.
list(FILTER KILN_SMALL_SOURCES EXCLUDE REGEX "/(Sonic|CameraJpeg|AndroidText|AndroidCameraAnalysis|AndroidCameraCompositor|NavHost)\\.cpp$")
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    set_property(SOURCE ${KILN_SMALL_SOURCES} APPEND PROPERTY COMPILE_OPTIONS -Os)
    set_property(SOURCE ${CMAKE_CURRENT_LIST_DIR}/../vendor/hearth/vendor/vk-bootstrap/src/VkBootstrap.cpp APPEND PROPERTY COMPILE_OPTIONS -Os)
endif()

# The tables that unwind the stack say how at each call, which is where an exception or a crash
# report passes; not for each instruction in between, as the NDK's clang does by itself.
if(ANDROID AND NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_options(-fno-asynchronous-unwind-tables -funwind-tables)
endif()
