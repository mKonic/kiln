#include <kiln/kiln.hpp>
#include <kiln/material3/ColorScheme.h>
#include <kiln/material3/MaterialTheme.h>
#include <kiln/ui/Configuration.h>

#include "Counter.h"

extern "C" void kiln_main(kiln_app* app) {
    using namespace kiln::material3;
    kiln::SetContent(app, [] {
        MaterialTheme({ .colorScheme = kiln::ui::IsSystemInDarkTheme() ? DarkColorScheme() : LightColorScheme() }, [] { Counter(); });
    });
}
