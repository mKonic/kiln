# kiln devtools' window, an app like any other. The kiln program (toolkit/src/devtools.rs) starts
# it, writes to its input what the inspected app does, and reads what to do from its output.
file(GLOB sources CONFIGURE_DEPENDS src/*.cpp)
add_executable(kiln_devtools EXCLUDE_FROM_ALL ${sources})
target_link_libraries(kiln_devtools PRIVATE kiln_hostdev kiln_material3)
target_link_options(kiln_devtools PRIVATE -Wl,--gc-sections)
