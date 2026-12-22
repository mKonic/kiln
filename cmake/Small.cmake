# Code that never runs for each frame, pixel or sound sample is compiled for size: reading media
# formats, cameras, the web, background work, widgets, and calls to Android's services. It is a
# third of an app that plays media. The rest keeps -O2: as -Os, drawing the catalog takes about a
# tenth longer.
file(GLOB_RECURSE KILN_SMALL_SOURCES CONFIGURE_DEPENDS
    core/src/kiln/media/*.cpp core/src/kiln/net/*.cpp core/src/kiln/work/*.cpp core/src/kiln/glance/*.cpp
    core/src/kiln/speech/*.cpp core/src/kiln/datastore/*.cpp core/src/kiln/security/*.cpp
    foundation/src/kiln/foundation/platform/*.cpp foundation/src/kiln/foundation/playback/*.cpp
    foundation/src/kiln/foundation/capture/*.cpp foundation/src/kiln/foundation/activity/*.cpp
    foundation/src/kiln/foundation/widgets/*.cpp
    foundation/src/kiln/capi/PlatformCApi.gen.cpp foundation/src/kiln/capi/PlayerCApi.gen.cpp
    foundation/src/kiln/capi/CameraCApi.gen.cpp foundation/src/kiln/capi/WidgetCApi.gen.cpp
    platform/android/jni/*.cpp)
# Sound samples, pixels, and the text drawn each frame.
list(FILTER KILN_SMALL_SOURCES EXCLUDE REGEX "/(Sonic|CameraJpeg|AndroidText|AndroidCameraAnalysis|AndroidCameraCompositor)\\.cpp$")
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    set_property(SOURCE ${KILN_SMALL_SOURCES} APPEND PROPERTY COMPILE_OPTIONS -Os)
endif()
