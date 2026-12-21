# Google Play Billing from C++, through the JVM bridge (tools/gen-jvm). Gradle builds it; the Kotlin
# that wraps the billing library is in src/main/kotlin.
kiln_add_app(billing SOURCES main.cpp LIBS kiln_material3)
