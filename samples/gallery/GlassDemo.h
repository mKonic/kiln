#pragma once
namespace kiln::gallery {
    // Glass over a busy, scrolling page; `plain`: the page alone, to measure against; `layered`: of a system material.
    void GlassDemo(bool plain = false, bool layered = false);
    // Three looks of glass over the same page, to choose between. Each piece can be dragged.
    void GlassLooks();
    // The same of each layered material, light or dark.
    void GlassMaterials();
    // The ready-made glass controls over the page.
    void GlassParts();
}
