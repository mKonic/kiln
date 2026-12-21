#pragma once
namespace kiln::gallery {
    // Glass over a busy, scrolling page; `plain`: the page alone, to measure against.
    void GlassDemo(bool plain = false);
    // Three looks of glass over the same page, to choose between. Each piece can be dragged.
    void GlassLooks();
    // The ready-made glass controls over the page.
    void GlassParts();
}
