#include <kiln/kiln_m3.h>
#include <kiln/kiln_test.h>

#include "counter.h"

static void screen(void* user) {
    (void)user;
    kiln_m3_material_theme(KILN_HERE, NULL, KILN_FN(counter, NULL));
}

/* kiln test runs these. A test composes a screen, finds what is on it and acts on it. */
KILN_TEST(counter_counts_presses) {
    kiln_test* t = kiln_test_open(NULL);
    kiln_test_set_content(t, KILN_FN(screen, NULL));
    KILN_CHECK(kiln_test_node_exists(kiln_test_text(t, "Pressed 0 times")));
    kiln_test_node_click(kiln_test_text(t, "Add"));
    KILN_CHECK(kiln_test_node_exists(kiln_test_text(t, "Pressed 1 times")));
    kiln_test_close(t);
}
