#include <kiln/kiln_m3.h>

#include "counter.h"

static void app(void* user) {
    (void)user;
    kiln_m3_color_scheme colors;
    kiln_m3_color_scheme_init(&colors);
    if (kiln_system_is_in_dark_theme()) kiln_m3_dark_color_scheme(KILN_HERE, (kiln_m3_fn_color_scheme){ 0 }, &colors);
    else kiln_m3_light_color_scheme(KILN_HERE, (kiln_m3_fn_color_scheme){ 0 }, &colors);
    kiln_m3_material_theme_args theme;
    kiln_m3_material_theme_args_init(&theme);
    theme.color_scheme = &colors;
    kiln_m3_material_theme(KILN_HERE, &theme, KILN_FN(counter, NULL));
}

void kiln_main(kiln_app* a) {
    kiln_app_set_content(a, KILN_FN(app, NULL));
}
