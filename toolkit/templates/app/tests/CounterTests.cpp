#include <kiln/material3/MaterialTheme.h>
#include <kiln/test/Check.h>
#include <kiln/test/ComposeUiTest.h>

#include "Counter.h"

// kiln test runs these. A test composes a screen, finds what is on it and acts on it.
TEST(Counter_countsPresses) {
    kiln::test::ComposeUiTest t;
    t.SetContent([] { kiln::material3::MaterialTheme([] { Counter(); }); });
    t.OnNodeWithText("Pressed 0 times").AssertExists();
    t.OnNodeWithText("Add").PerformClick();
    t.OnNodeWithText("Pressed 1 time").AssertExists();
}
