#include <kiln/kiln.hpp>
#include <kiln/material3/MaterialTheme.h>

#include "Counter.h"

extern "C" void kiln_main(kiln_app* app) {
    kiln::SetContent(app, [] { kiln::material3::MaterialTheme([] { Counter(); }); });
}
