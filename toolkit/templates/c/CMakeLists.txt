# What the app is built from; its name, icon and permissions are in kiln.toml. The kiln program
# builds this folder together with kiln.
file(GLOB_RECURSE sources CONFIGURE_DEPENDS src/*.c)
kiln_add_app({{name}}
    SOURCES ${sources}
    WHOLE kiln_material3
)
