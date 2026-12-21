# The androidx material3 catalog: gen-registry writes the registry and icons.
file(GLOB samples CONFIGURE_DEPENDS samples/*.cpp)
kiln_add_app(catalog SOURCES main.cpp Registry.gen.cpp ComponentPreviews.cpp gen/Icons.cpp ${samples}
             LIBS kiln_material3 kiln_navigation)
