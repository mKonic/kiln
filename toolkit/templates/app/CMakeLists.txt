# What the app is built from; its name, icon and permissions are in kiln.toml. The kiln program
# builds this folder together with kiln.
kiln_add_app({{name}}
    SOURCES src/main.cpp src/Counter.cpp
    LIBS kiln_material3 kiln_navigation
)
