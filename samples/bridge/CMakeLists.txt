# C++ and Kotlin calling each other through the JVM bridge (tools/gen-jvm). Gradle builds it; its
# Kotlin is in src/main/kotlin.
kiln_add_app(bridge SOURCES main.cpp LIBS kiln_material3)
