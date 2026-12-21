// {{label}}: an app with JVM code of its own, built by Gradle (the
// kiln program hands over to it). The native side is CMakeLists.txt, built from the kiln checkout.
pluginManagement { repositories { google(); mavenCentral(); gradlePluginPortal() } }
dependencyResolutionManagement { repositories { google(); mavenCentral() } }
rootProject.name = "{{name}}"
