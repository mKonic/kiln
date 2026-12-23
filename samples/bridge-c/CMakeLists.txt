# samples/bridge with its native side in C: the Kotlin is that sample's. All its sources are C, so
# tools/gen-jvm writes kiln_bridge_c.h.
kiln_add_app(bridge-c SOURCES main.c LIBS kiln_material3)
