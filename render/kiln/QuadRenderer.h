#pragma once

#include "kiln/BrightnessProbe.h"

#include <array>

#include <unordered_map>
#include <hearth/Device.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <span>
#include <vector>

namespace kiln {

    // Premultiplied linear-in-gamma RGBA, the space Android's HWUI blends in (the swapchain is
    // UNORM on purpose, see hearth VulkanSwapchain).
    struct Rgba {
        float r = 0, g = 0, b = 0, a = 1;
        static Rgba FromArgb(std::uint32_t argb) {
            const float a = ((argb >> 24) & 0xff) / 255.0f;
            return { ((argb >> 16) & 0xff) / 255.0f * a, ((argb >> 8) & 0xff) / 255.0f * a,
                     (argb & 0xff) / 255.0f * a, a };
        }
    };

    struct RectF { float x = 0, y = 0, w = 0, h = 0; };

    // How often the pixels of anything a frame samples were set: the same draws can show something else after.
    std::uint64_t TextureChanges();
    void NoteTextureChange();

    // An RGBA8 texture page that glyphs or images are packed into. The CPU copy lives with
    // whoever rasterises into it; Upload() pushes the dirty region to the GPU before drawing.
    class AtlasPage {
    public:
        enum class Kind : std::uint8_t { Color, Coverage };
        // Coverage: a byte a pixel, read as white with it as the alpha.
        AtlasPage(hearth::Device& device, std::uint32_t width, std::uint32_t height, Kind kind = Kind::Color);
        // A whole image uploaded once. No mip chain: Android draws bitmaps with bilinear sampling
        // alone (hwui Paint::sampling() is SkSamplingOptions(filterMode)), so a minified photo
        // keeps the same detail it has there.
        AtlasPage(hearth::Device& device, std::uint32_t width, std::uint32_t height, const void* rgba);
        // Wraps an existing texture (an offscreen layer's colour attachment).
        AtlasPage(hearth::Ref<hearth::Texture> texture, std::uint32_t width, std::uint32_t height)
            : m_Texture(std::move(texture)), m_Width(width), m_Height(height) { NoteTextureChange(); }
        void Upload(const void* rgba, std::uint32_t strideBytes, std::uint32_t x, std::uint32_t y,
                    std::uint32_t w, std::uint32_t h);
        // The pixels of each region after those of the one before.
        void Upload(const void* pixels, std::span<const hearth::TextureRegion> regions) { NoteTextureChange(); m_Texture->UploadRegions(pixels, regions); }
        const hearth::Ref<hearth::Texture>& Texture() const { return m_Texture; }
        std::uint32_t Width() const { return m_Width; }
        std::uint32_t Height() const { return m_Height; }

    private:
        hearth::Ref<hearth::Texture> m_Texture;
        std::uint32_t m_Width, m_Height;
        std::vector<std::uint8_t> m_Scratch;
    };

    // Batches instanced quads: anti-aliased rounded rects, tinted coverage glyphs and colour
    // glyphs/images. One draw per run of quads sharing an atlas page, in submission order.
    class QuadRenderer {
    public:
        enum class Mode : std::uint8_t { Solid = 0, TintedCoverage = 1, Color = 2, Stretch = 3, Blur = 4, ProgressiveBlur = 5, MaskShader = 6, Ripple = 7,
                                          TextCoverage = 8,
                                          Flat = 9,     // Flat: set by Push for pixel-aligned unclipped solid rects
                                          Lighting = 10, Glass = 11 };

        // A gradient paint instead of the flat colour: geometry in framebuffer pixels (linear
        // x0,y0,x1,y1; radial cx,cy,r; sweep cx,cy), the ramp row in the ramp texture.
        struct Paint {
            enum class Kind : std::uint8_t { Color = 0, Linear = 1, Radial = 2, Sweep = 3 };
            Kind kind = Kind::Color;
            float geometry[4] = {};
            std::uint8_t tile = 0;       // gfx::TileMode
            float rampV = 0;             // texture v of the ramp row centre
        };

        explicit QuadRenderer(hearth::Device& device);

        void Begin(std::uint32_t viewportWidth, std::uint32_t viewportHeight);
        // With a paint, colour.a modulates the gradient.
        // filterRow: a row of the filter table (FilterTable), or -1 for none.
        void FillRect(const RectF& rect, Rgba color, float cornerRadius = 0.0f, const Paint* paint = nullptr, int filterRow = -1);
        // nearest: Color mode samples the nearest texel instead of filtering (FilterQuality.None).
        void DrawAtlas(const RectF& rect, const RectF& uv, const AtlasPage& page, Rgba color, Mode mode,
                       const Paint* paint = nullptr, int filterRow = -1, bool nearest = false);
        // A glyph mask tinted by the text colour, with Skia's A8 mask gamma for that colour's
        // luminance (SkMaskGamma, contrast 0): dark text thins, light text thickens. maskGamma is
        // the gamma the mask was already corrected with for white (1: raw coverage, no correction).
        void DrawGlyph(const RectF& rect, const RectF& uv, const AtlasPage& page, Rgba color, float maskGamma);
        // A frame of an embedded external surface: a page over an imported hardware buffer,
        // sampled through its Y'CbCr conversion when it has one (a pipeline per conversion).
        void DrawExternal(const RectF& rect, const RectF& uv, const AtlasPage& page, float alpha, bool opaque);
        void SetFilterTexture(hearth::Ref<hearth::Texture> t) { m_Filters = std::move(t); m_Groups.clear(); }
        // The gradient ramp texture (bound next to every atlas page).
        // Drops the cached bind group of a page about to be destroyed.
        void ForgetPage(const AtlasPage* page) { std::erase_if(m_Groups, [page](const auto& g) { return g.page == page || g.dst == page; }); }
        // Frees the pooled offscreen layers (memory pressure). The GPU must be idle.
        void ReleaseLayerPool();
        void SetRampTexture(hearth::Ref<hearth::Texture> ramp) { m_Ramp = std::move(ramp); m_Groups.clear(); }
        // Affine transform (x' = a*x + c*y + e, y' = b*x + d*y + f) applied to quads submitted
        // after this call: their rects are in its local space.
        // Affine a..f; g, h are the perspective row (x' = (a x + c y + e) / (g x + h y + 1)).
        struct Transform { float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0, g = 0, h = 0; };
        void SetTransform(const Transform& t) { m_Transform = t; }
        // Blend mode of quads submitted after this call (gfx::BlendMode order; 3 = SrcOver). Other
        // modes read the target: what it holds so far renders into a copy that the quad samples.
        void SetBlendMode(int mode) { m_BlendMode = mode; }
        // The main target's clear colour (destination copies of it start from the same pixels).
        void SetClearColor(float r, float g, float b, float a) { m_RootClear[0] = r; m_RootClear[1] = g; m_RootClear[2] = b; m_RootClear[3] = a; }
        // Clip applied to quads submitted after this call: a rounded rect (x0, y0, x1, y1, radius)
        // in the space `inverse` maps framebuffer pixels into (identity: framebuffer pixels).
        struct Clip {
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0; float radii[4] = {}; bool enabled = false; Transform inverse;   // radii: TL, TR, BR, BL
            float outer[4] = { -1e9f, -1e9f, 1e9f, 1e9f };   // a plain rect (device px) that also clips, while enabled
        };
        void SetClip(const Clip& clip) { m_Clip = clip; }
        // Multiplies what the current target holds by the coverage in `page` (DstIn): masks an
        // offscreen layer to a path before it is composited.
        void DrawMask(const RectF& rect, const RectF& uv, const AtlasPage& page);
        // A layer composited through HWUI's stretch (StretchEffect.cpp): stretchX/Y are the
        // normalised overscroll vector (dampStretchVector of the edge distances).
        void DrawStretched(const RectF& rect, const RectF& uv, const AtlasPage& page, float alpha, float stretchX, float stretchY);
        // One Gaussian pass over a layer: `step` is one texel along the pass axis in uv, `sigma` in
        // texels; outside the layer the edge repeats, or with `decal` is transparent.
        void DrawBlur(const RectF& rect, const RectF& uv, const AtlasPage& page, float alpha, float stepU, float stepV, float sigma, bool decal);
        // Film grain over a layer: `grain` is the noise cell's size in pixels plus its amplitude
        // (below 1); 0 for none.
        void DrawGrain(const RectF& rect, const RectF& uv, const AtlasPage& page, float grain);
        // A progressive blur pass: the radius at each pixel is maxRadius (texels) times the alpha
        // of `intensity` (a gradient paint) there; Compose's sigma = radius / 2.
        // With `intensityMask` (a layer over the same pixels as `page`), its alpha is the
        // intensity instead.
        void DrawProgressiveBlur(const RectF& rect, const RectF& uv, const AtlasPage& page, float stepU, float stepV, float maxRadius,
                                 bool decal, const Paint& intensity, const AtlasPage* intensityMask = nullptr, float grain = 0);
        // RippleShader (frameworks/base RippleShader.java) filling the circle HWUI's drawRipple
        // draws (AnimatedDrawables.h): centre `origin`, radius `radius`, local space. maxRadius,
        // width and height are the shader's in_maxRadius and resolution; the colour is straight
        // (not premultiplied); dataRow is a filter table data row holding in_tCircle1..3 and
        // in_tRotation1..3.
        struct Ripple {
            float originX = 0, originY = 0, touchX = 0, touchY = 0, radius = 0;
            float progress = 0, maxRadius = 0, width = 1, height = 1, noisePhase = 0;
            Rgba color;
            float sparkleAlpha = 0, alpha = 1;   // alpha: the paint's, over the shader's output
            int dataRow = -1;
        };
        void DrawRipple(const Ripple& ripple);
        // illuminate: lights over a rect (local), their uniforms in consecutive filter-table rows
        // from dataRow (see quad_body.glsl lightColor).
        struct Lighting { float x = 0, y = 0, width = 0, height = 0; int dataRow = -1; };
        void DrawLighting(const Lighting& lighting);
        // Pieces of glass over a rect (local), described by consecutive filter-table rows from
        // dataRow (see glass.glsl). `page` holds what is behind them, blurred: `source` is the
        // device rect it covers, in its first width x height texels.
        struct Glass { RectF rect, source; float width = 0, height = 0; int dataRow = -1; };
        void DrawGlass(const Glass& glass, const AtlasPage& page);
        // Triangles (a list, three vertices each) with per-vertex colour: positions in device
        // pixels, colours premultiplied. Clipped like quads.
        // shadow: GrRRectShadowGeoProc's (offset x, y, distance correction) with mode 1, which
        // scales the colour by the shadow falloff. Mode 2 filters the interpolated sx coverage
        // through SkGaussianColorFilter; mode 0 draws the colour as is. Mode 3 modulates the
        // colour by the paint's shader at the texture coordinate (sx, sy).
        // paint, paint2, paint3 are filled by DrawTriangles from its paint and blend mode.
        struct Vertex {
            float x, y; float r, g, b, a; float sx = 0, sy = 0, sz = 0, mode = 0;
            float paint[4] = {}, paint2[4] = {}, paint3[4] = {};
        };
        // The paint of a triangle draw: a gradient (`paint`, geometry in texture coordinates) or
        // an image shader (`image`, its pixel size and tile modes), and a colour filter row.
        struct TrianglePaint {
            const Paint* paint = nullptr;
            const AtlasPage* image = nullptr;
            float imageWidth = 0, imageHeight = 0;
            std::uint8_t tileX = 0, tileY = 0;
            int filterRow = -1;
        };
        // blendMode as SetBlendMode's (3 = SrcOver): others read a copy of the target within the
        // triangles' bounds. Vertices with mode 3 sample the paint's shader.
        void DrawTriangles(const Vertex* vertices, std::size_t count, const TrianglePaint& paint, int blendMode = 3);
        void DrawTriangles(const Vertex* vertices, std::size_t count) { DrawTriangles(vertices, count, TrianglePaint{}); }

        // Offscreen layers: quads submitted between BeginLayer and EndLayer render into a target
        // covering the device-space rect `bounds` (whole pixels). EndLayer returns the texture and
        // its uv extent; draw it back with DrawAtlas(Mode::Color). Layers nest.
        void BeginLayer(int x, int y, int width, int height);
        // Offscreen textures are rounded to the allocator's pool step.
        bool CanAllocateLayer(float width, float height) const;
        struct LayerResult { const AtlasPage* page = nullptr; RectF uv; };
        LayerResult EndLayer();
        // What the target `level` (0: the window, then the open layers) holds so far, over the
        // device rect. The page starts at that rect's left and top.
        std::size_t OpenTargets() const { return m_Stack.size(); }
        using RunPrefix = std::pair<std::size_t, std::uint32_t>;
        RunPrefix MarkTargetPrefix() const;
        // `shrink`: how many device pixels across each of the page's covers (a cheap start for a blur).
        const AtlasPage* CopyTarget(std::size_t level, int x, int y, int width, int height,
                                    std::optional<RunPrefix> prefix = {}, int shrink = 1);

        // Ink measurement: between BeginMeasure and EndMeasure nothing is drawn; each quad and
        // triangle adds its device bounds (after transform and clip), and a layer the bounds it
        // would composite over (EndLayer returns no page). Measurements nest. EndMeasure returns
        // the union (w = 0: nothing drawn).
        void BeginMeasure();
        RectF EndMeasure();
        bool Measuring() const { return !m_Measures.empty(); }

        // Records the offscreen layers' passes; call before the main render pass.
        void RenderLayers(hearth::CommandList& cmd);
        // Has the GPU note how bright `uv` (left, top, right, bottom) of a page of this frame is.
        void AskBrightness(const AtlasPage& page, const std::array<float, 4>& uv, BrightnessProbe& probe);
        // Draws the main batch inside the open (swapchain) render pass.
        void Flush(hearth::CommandList& cmd);

        // Whether this frame's draws are those of the frame marked as shown (from the same pixels:
        // see TextureChanges), so that showing it would change nothing. The mark outlives Begin.
        bool SameAsShown() const;
        void MarkShown() { m_Shown = true; }
        void ForgetShown() { m_Shown = false; m_Last = {}; }

        // What the frame asks the GPU to shade (debug.kiln.frametimes): fragments are estimated
        // from each quad's device bounds within its target.
        struct Stats {
            std::size_t quads = 0, triangles = 0, layers = 0, destinationCopies = 0;
            double quadPixels = 0, layerPixels = 0, copyPixels = 0, screenPixels = 0;
            // quadPixels split by pipeline: solid, coverage, full uber-shader, filtered, blend, mask, flat.
            double pipelinePixels[8] = {};   // [7]: stretch
            // Of the solid pixels, those of square quads (no corner radius).
            double squarePixels = 0;
            // Of the full uber-shader's pixels, by mode (0-9), and those with a gradient paint.
            double fullByMode[10] = {}, fullGradient = 0;
        };
        Stats ComputeStats() const;

    private:
        struct Instance { float rect[4]; float uv[4]; float color[4]; float params[4]; float clip[4]; float clipParams[4]; float paint[4]; float paint2[4];
                         float xform[4]; float xform2[4]; float clipInv[4]; float clipInv2[4]; float clipOuter[4]; };
        struct Run { const AtlasPage* page; std::uint32_t first, count; bool mask = false; bool filtered = false; const AtlasPage* dst = nullptr;
                     bool triangles = false; Clip clip{}; std::uint8_t lite = 0;
                     const AtlasPage* aux = nullptr;
                     float dstOrigin[2] = {}; };   // the device origin of `dst` (a destination copy)   // aux: a second texture in the destination slot (progressive blur masks)   // lite: 1 solid, 2 coverage, 3 flat, 4 stretch, 5 external, 6 glass   // triangles: first/count into m_TriVerts

        void Push(const Instance& instance, const AtlasPage* page, const Paint* paint, bool mask = false);
        struct Target {
            std::vector<Instance> instances;
            std::vector<Run> runs;
            float origin[2] = { 0, 0 }, size[2] = { 1, 1 };
            hearth::RenderTarget* rt = nullptr;   // null: the swapchain
            std::uint32_t base = 0;               // first instance in the shared buffer
            // A destination copy: draws the first runs of target `alias` (its instances),
            // within the scissor (target pixels x, y, w, h).
            bool aliased = false;
            std::size_t alias = 0;
            std::uint32_t scissor[4] = { 0, 0, 0, 0 };
            float clear[4] = { 0, 0, 0, 0 };
            float pixel = 1;                      // device pixels across one of the target's
        };
        // The current target's content so far, rendered into a layer within the device bounds
        // of `instance` (for a blend mode's destination reads).
        const AtlasPage* DestinationCopy(const Instance& instance);
        // The same within target pixels [x0, x1) x [y0, y1).
        const AtlasPage* DestinationCopy(float x0, float y0, float x1, float y1);
        const AtlasPage* DestinationCopy(float x0, float y0, float x1, float y1, std::size_t level,
                                         std::optional<RunPrefix> prefix = {}, int shrink = 1);
        struct PooledLayer;
        PooledLayer& AcquireLayer(int width, int height);
        struct PooledLayer {
            hearth::Ref<hearth::RenderTarget> rt;
            std::unique_ptr<AtlasPage> page;
            std::uint32_t width = 0, height = 0;
            bool used = false;
            int idleFrames = 0;   // frames of this slot it went unused
        };
        Target& Current() { return m_Targets[m_Stack.back()]; }
        void Upload();
        void DrawTarget(hearth::CommandList& cmd, const Target& t);
        // Bind groups are made for `pipeline`'s layout (the main one's by default, which every
        // pipeline but an external one with an immutable sampler shares).
        hearth::Ref<hearth::BindGroup> GroupFor(const AtlasPage* page, const AtlasPage* dst = nullptr, const hearth::Ref<hearth::Pipeline>& pipeline = nullptr);
        // The external-frame pipeline for a page (its texture's conversion fixes the sampler).
        const hearth::Ref<hearth::Pipeline>& ExternalPipeline(const AtlasPage* page);
        hearth::PipelineDesc m_ExternalDesc;
        std::unordered_map<std::uint64_t, hearth::Ref<hearth::Pipeline>> m_ExternalPipelines;
        bool m_PushExternal = false, m_PushGlass = false;
        hearth::Ref<hearth::Pipeline> m_GlassPipeline;   // made by the first DrawGlass, so apps without glass leave it out
        const AtlasPage* m_PushAux = nullptr;

        hearth::Device& m_Device;
        hearth::Ref<hearth::Pipeline> m_Pipeline;
        hearth::Ref<hearth::Pipeline> m_MaskPipeline;
        hearth::Ref<hearth::Pipeline> m_FilteredPipeline;
        // Small shaders for the common draws (Impeller's per-content pipelines): flat-colour
        // (rounded) rects, and glyphs / masks / images with a flat colour.
        hearth::Ref<hearth::Pipeline> m_SolidPipeline;
        hearth::Ref<hearth::Pipeline> m_CoveragePipeline;
        hearth::Ref<hearth::Pipeline> m_FlatPipeline;
        hearth::Ref<hearth::Pipeline> m_StretchPipeline;
        hearth::Ref<hearth::Pipeline> m_BlendPipeline;
        hearth::Ref<hearth::Pipeline> m_TriPipeline;
        hearth::Ref<hearth::Pipeline> m_TriBlendPipeline;   // blend modes: no fixed-function blending
        std::vector<Vertex> m_TriVerts;
        std::vector<hearth::Ref<hearth::Buffer>> m_TriBuffers;   // one per frame in flight   // filtered shader, no fixed-function blending
        int m_BlendMode = 3;
        float m_RootClear[4] = { 0, 0, 0, 1 };
        hearth::Ref<hearth::Texture> m_White;
        hearth::Ref<hearth::Texture> m_Ramp;
        hearth::Ref<hearth::Texture> m_Filters;
        std::vector<Target> m_Targets;            // [0] is the main batch
        std::vector<std::size_t> m_Stack;         // open targets
        struct Question { const AtlasPage* page; std::array<float, 4> uv; std::uint32_t slot; };
        std::vector<Question> m_Questions;
        std::shared_ptr<BrightnessProbe::Slots> m_ProbeSlots;
        hearth::Ref<hearth::Pipeline> m_BrightnessPipeline;   // made when first asked
        std::vector<std::size_t> m_LayerOrder;    // finished layers, inner ones first
        std::vector<std::vector<PooledLayer>> m_Pool;   // per frame in flight
        static constexpr int kLayerIdleFrames = 120;    // per slot: about 6 s at 60 Hz with 3 slots
        bool m_Uploaded = false;
        std::vector<const AtlasPage*> m_LayerPages;   // per offscreen target (index - 1)
        // The draws of the frame on screen, for SameAsShown.
        struct Draws {
            std::vector<Target> targets;
            std::vector<const AtlasPage*> layerPages;
            std::vector<std::size_t> layerOrder;
            std::vector<Vertex> vertices;
            float clear[4] = {};
        };
        Draws m_Last;
        bool m_Shown = false;   // what is being drawn goes to m_Last at the next Begin
        std::vector<Instance> m_Staging;
        std::vector<hearth::Ref<hearth::Buffer>> m_Buffers;   // one per frame in flight
        struct Group { const AtlasPage* page; const AtlasPage* dst; hearth::Ref<hearth::BindGroup> group; const hearth::Pipeline* pipeline = nullptr; };
        std::vector<Group> m_Groups;
        float m_Viewport[2] = { 1, 1 };
        Clip m_Clip;
        Transform m_Transform;
        struct Measure { float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f; std::vector<std::array<float, 4>> layers; };
        std::vector<Measure> m_Measures;
        float m_CopyOrigin[2] = {};   // the last DestinationCopy's device origin
        void AddInk(float x0, float y0, float x1, float y1);
        void AddInkQuad(const RectF& r);
    };

}
