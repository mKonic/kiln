# What the app is built from; its name, icon and permissions are in kiln.toml. The kiln program
# builds this folder together with kiln.
file(GLOB_RECURSE sources CONFIGURE_DEPENDS src/*.cpp)
kiln_add_app({{name}}
    SOURCES ${sources}
    LIBS kiln_material3 kiln_navigation
)
