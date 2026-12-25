#include "kiln/QuadRenderer.h"

#include <kiln/Shaders.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace kiln {

    using namespace hearth;

    namespace { std::atomic<std::uint64_t> g_TextureChanges{ 0 }; }
    std::uint64_t TextureChanges() { return g_TextureChanges.load(std::memory_order_relaxed); }
    void NoteTextureChange() { g_TextureChanges.fetch_add(1, std::memory_order_relaxed); }

    AtlasPage::AtlasPage(Device& device, std::uint32_t width, std::uint32_t height, Kind kind)
        : m_Width(width), m_Height(height) {
        TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = kind == Kind::Coverage ? Format::R8_UNORM : Format::RGBA8_UNORM;
        desc.alphaOnly = kind == Kind::Coverage;
        desc.cleared = true;
        desc.ownMemory = std::size_t(width) * height >= 1024 * 1024;   // kept for the app's life
        desc.debugName = "kiln.atlas";
        m_Texture = device.CreateTexture(desc);
    }

    AtlasPage::AtlasPage(Device& device, std::uint32_t width, std::uint32_t height, const void* rgba)
        : m_Width(width), m_Height(height) {
        TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = Format::RGBA8_UNORM;
        desc.debugName = "kiln.image";
        m_Texture = device.CreateTexture(desc);
        NoteTextureChange();
        m_Texture->Upload(rgba, std::size_t(width) * height * 4);
    }

    void AtlasPage::Upload(const void* rgba, std::uint32_t strideBytes, std::uint32_t x,
                           std::uint32_t y, std::uint32_t w, std::uint32_t h) {
        if (w == 0 || h == 0) return;
        NoteTextureChange();
        const auto* src = static_cast<const std::uint8_t*>(rgba);
        if (strideBytes == w * 4) {
            m_Texture->UploadRegion(src, x, y, w, h);
            return;
        }
        m_Scratch.resize(std::size_t(w) * h * 4);
        for (std::uint32_t row = 0; row < h; ++row)
            std::memcpy(&m_Scratch[std::size_t(row) * w * 4], src + std::size_t(row) * strideBytes, w * 4);
        m_Texture->UploadRegion(m_Scratch.data(), x, y, w, h);
    }

    QuadRenderer::QuadRenderer(Device& device) : m_Device(device) {
        auto vs = device.CreateShader({ { std::begin(shaders::kQuadVert), std::end(shaders::kQuadVert) },
                                        ShaderStage::Vertex, "main", "kiln.quad.vert" });
        auto fs = device.CreateShader({ { std::begin(shaders::kQuadFrag), std::end(shaders::kQuadFrag) },
                                        ShaderStage::Fragment, "main", "kiln.quad.frag" });
        PipelineDesc desc;
        desc.vertex = vs;
        desc.fragment = fs;
        VertexBufferLayout layout;
        layout.stride = sizeof(Instance);
        layout.stepMode = VertexStepMode::Instance;
        for (u32 i = 0; i < 13; ++i)
            layout.attributes.push_back({ i, Format::RGBA32_SFLOAT, i * 16 });
        desc.vertexBuffers.push_back(layout);
        desc.bindings.push_back({ 0, BindingType::SampledTexture, 1, StageBit(ShaderStage::Fragment) });
        desc.bindings.push_back({ 1, BindingType::SampledTexture, 1, StageBit(ShaderStage::Fragment) });
        desc.bindings.push_back({ 2, BindingType::SampledTexture, 1, StageBit(ShaderStage::Fragment) });
        desc.bindings.push_back({ 3, BindingType::SampledTexture, 1, StageBit(ShaderStage::Fragment) });   // blend destination
        desc.pushConstantSize = 28;   // viewport size, device origin of the target, of the blend destination copy, pixel size
        desc.topology = PrimitiveTopology::TriangleStrip;
        desc.blend = BlendMode::AlphaPremultiplied;
        desc.colorFormats = { device.SwapchainFormat() };
        desc.debugName = "kiln.quad";
        m_Pipeline = device.CreatePipeline(desc);
        desc.fragment = device.CreateShader({ { std::begin(shaders::kQuadSolidFrag), std::end(shaders::kQuadSolidFrag) },
                                              ShaderStage::Fragment, "main", "kiln.quad_solid.frag" });
        desc.debugName = "kiln.quad.solid";
        m_SolidPipeline = device.CreatePipeline(desc);
        desc.fragment = device.CreateShader({ { std::begin(shaders::kQuadCoverageFrag), std::end(shaders::kQuadCoverageFrag) },
                                              ShaderStage::Fragment, "main", "kiln.quad_coverage.frag" });
        desc.debugName = "kiln.quad.coverage";
        m_CoveragePipeline = device.CreatePipeline(desc);
        desc.fragment = device.CreateShader({ { std::begin(shaders::kQuadFlatFrag), std::end(shaders::kQuadFlatFrag) },
                                              ShaderStage::Fragment, "main", "kiln.quad_flat.frag" });
        desc.debugName = "kiln.quad.flat";
        m_FlatPipeline = device.CreatePipeline(desc);
        desc.fragment = device.CreateShader({ { std::begin(shaders::kQuadStretchFrag), std::end(shaders::kQuadStretchFrag) },
                                              ShaderStage::Fragment, "main", "kiln.quad_stretch.frag" });
        desc.debugName = "kiln.quad.stretch";
        m_StretchPipeline = device.CreatePipeline(desc);
        // Embedded external surface frames: built per Y'CbCr conversion on first use.
        m_ExternalDesc = desc;
        m_ExternalDesc.fragment = device.CreateShader({ { std::begin(shaders::kQuadExternalFrag), std::end(shaders::kQuadExternalFrag) },
                                                        ShaderStage::Fragment, "main", "kiln.quad_external.frag" });
        desc.fragment = device.CreateShader({ { std::begin(shaders::kQuadFilteredFrag), std::end(shaders::kQuadFilteredFrag) },
                                              ShaderStage::Fragment, "main", "kiln.quad_filtered.frag" });
        desc.debugName = "kiln.quad.filtered";
        m_FilteredPipeline = device.CreatePipeline(desc);
        // Blend modes compute the result from the destination copy and replace the pixel.
        desc.blend = BlendMode::None;
        desc.debugName = "kiln.quad.blend";
        m_BlendPipeline = device.CreatePipeline(desc);
        desc.fragment = fs;
        // DstIn: dst * src.alpha, for masking a layer to a path.
        desc.blend = BlendMode::Custom;
        desc.blendFactors = { BlendFactor::Zero, BlendFactor::SrcAlpha, BlendOp::Add, BlendFactor::Zero, BlendFactor::SrcAlpha, BlendOp::Add };
        desc.debugName = "kiln.quad.mask";
        m_MaskPipeline = device.CreatePipeline(desc);
        {
            PipelineDesc tri;
            tri.vertex = device.CreateShader({ { std::begin(shaders::kTriVert), std::end(shaders::kTriVert) },
                                               ShaderStage::Vertex, "main", "kiln.tri.vert" });
            tri.fragment = device.CreateShader({ { std::begin(shaders::kTriFrag), std::end(shaders::kTriFrag) },
                                                 ShaderStage::Fragment, "main", "kiln.tri.frag" });
            VertexBufferLayout vl;
            vl.stride = sizeof(Vertex);
            vl.stepMode = VertexStepMode::Vertex;
            vl.attributes.push_back({ 0, Format::RG32_SFLOAT, 0 });
            vl.attributes.push_back({ 1, Format::RGBA32_SFLOAT, 8 });
            vl.attributes.push_back({ 2, Format::RGBA32_SFLOAT, 24 });
            vl.attributes.push_back({ 3, Format::RGBA32_SFLOAT, 40 });
            vl.attributes.push_back({ 4, Format::RGBA32_SFLOAT, 56 });
            vl.attributes.push_back({ 5, Format::RGBA32_SFLOAT, 72 });
            tri.vertexBuffers.push_back(vl);
            tri.bindings = desc.bindings;   // the quads' textures: image, ramp, filters, destination
            tri.pushConstantSize = 108;   // viewport, origin, clip (rect, radii, inverse, enabled, outer rect), blend origin, pixel size
            tri.topology = PrimitiveTopology::TriangleList;
            tri.blend = BlendMode::AlphaPremultiplied;
            tri.colorFormats = { device.SwapchainFormat() };
            tri.debugName = "kiln.tri";
            m_TriPipeline = device.CreatePipeline(tri);
            tri.blend = BlendMode::None;
            tri.debugName = "kiln.tri.blend";
            m_TriBlendPipeline = device.CreatePipeline(tri);
        }
        m_White = device.CreateSolidTexture(0xffffffffu);
        m_Buffers.resize(device.Caps().framesInFlight);
        m_TriBuffers.resize(device.Caps().framesInFlight);
        m_Pool.resize(device.Caps().framesInFlight);
    }

    void QuadRenderer::Begin(std::uint32_t w, std::uint32_t h) {
        if (m_Shown) {
            m_Shown = false;
            m_Last.targets = std::move(m_Targets);
            m_Last.layerPages = std::move(m_LayerPages);
            m_Last.layerOrder = std::move(m_LayerOrder);
            m_Last.vertices = std::move(m_TriVerts);
            std::copy(std::begin(m_RootClear), std::end(m_RootClear), m_Last.clear);
        }
        m_Viewport[0] = float(w);
        m_Viewport[1] = float(h);
        m_Targets.clear();
        m_Targets.emplace_back();
        m_Targets[0].size[0] = float(w);
        m_Targets[0].size[1] = float(h);
        m_Stack = { 0 };
        m_LayerOrder.clear();
        m_Questions.clear();
        m_LayerPages.clear();
        m_Uploaded = false;
        // Layers this slot has not used for a while go (an animated size leaves one per 64 px
        // step); the slot's previous frame has finished with them.
        auto& pool = m_Pool[m_Device.FrameIndex() % m_Pool.size()];
        std::erase_if(pool, [this](PooledLayer& l) {
            l.idleFrames = l.used ? 0 : l.idleFrames + 1;
            l.used = false;
            if (l.idleFrames <= kLayerIdleFrames) return false;
            ForgetPage(l.page.get());
            return true;
        });
        m_Clip = {};
        m_BlendMode = 3;
        m_TriVerts.clear();
        m_Transform = {};
    }

    bool QuadRenderer::SameAsShown() const {
        const auto same = [](const auto& a, const auto& b) { return std::memcmp(&a, &b, sizeof a) == 0; };   // floats alone, so no padding
        const auto all = [](const auto& a, const auto& b) {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof a[0]) == 0);
        };
        if (m_Last.targets.size() != m_Targets.size() || !m_Questions.empty() || !same(m_RootClear, m_Last.clear) || m_LayerOrder != m_Last.layerOrder ||
            m_LayerPages.size() != m_Last.layerPages.size() || !all(m_TriVerts, m_Last.vertices)) return false;
        // A layer's page is of the frame's own pool: the same one is the same target's.
        const auto page = [this](const AtlasPage* a, const AtlasPage* b) {
            if (!a || !b) return a == b;
            const auto now = std::find(m_LayerPages.begin(), m_LayerPages.end(), a);
            const auto then = std::find(m_Last.layerPages.begin(), m_Last.layerPages.end(), b);
            const bool layer = now != m_LayerPages.end(), was = then != m_Last.layerPages.end();
            if (layer != was) return false;
            if (!layer) return a == b;
            return now - m_LayerPages.begin() == then - m_Last.layerPages.begin() && a->Width() == b->Width() && a->Height() == b->Height();
        };
        const auto clip = [&](const Clip& a, const Clip& b) {
            return a.enabled == b.enabled && a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1 && same(a.radii, b.radii) &&
                   same(a.inverse, b.inverse) && same(a.outer, b.outer);
        };
        for (std::size_t i = 0; i < m_Targets.size(); ++i) {
            const Target &a = m_Targets[i], &b = m_Last.targets[i];
            if (!same(a.origin, b.origin) || !same(a.size, b.size) || !same(a.scissor, b.scissor) || !same(a.clear, b.clear) || a.pixel != b.pixel ||
                a.aliased != b.aliased || a.alias != b.alias || a.runs.size() != b.runs.size() || !all(a.instances, b.instances)) return false;
            for (std::size_t r = 0; r < a.runs.size(); ++r) {
                const Run &x = a.runs[r], &y = b.runs[r];
                if (x.lite == 5) return false;   // an external frame's pixels change on their own
                if (x.first != y.first || x.count != y.count || x.mask != y.mask || x.filtered != y.filtered || x.triangles != y.triangles || x.lite != y.lite ||
                    !same(x.dstOrigin, y.dstOrigin) || !page(x.page, y.page) || !page(x.dst, y.dst) || !page(x.aux, y.aux) || !clip(x.clip, y.clip)) return false;
            }
        }
        return true;
    }

    void QuadRenderer::BeginMeasure() { m_Measures.emplace_back(); }

    RectF QuadRenderer::EndMeasure() {
        if (m_Measures.empty()) return {};
        const Measure m = std::move(m_Measures.back());
        m_Measures.pop_back();
        if (m.x1 < m.x0 || m.y1 < m.y0) return {};
        // A nested measurement's ink is the enclosing one's too.
        if (!m_Measures.empty()) AddInk(m.x0, m.y0, m.x1, m.y1);
        return { m.x0, m.y0, m.x1 - m.x0, m.y1 - m.y0 };
    }

    void QuadRenderer::AddInk(float x0, float y0, float x1, float y1) {
        if (m_Clip.enabled) {
            x0 = std::max(x0, m_Clip.outer[0]); y0 = std::max(y0, m_Clip.outer[1]);
            x1 = std::min(x1, m_Clip.outer[2]); y1 = std::min(y1, m_Clip.outer[3]);
            const Transform& ci = m_Clip.inverse;
            if (ci.a == 1 && ci.b == 0 && ci.c == 0 && ci.d == 1 && ci.g == 0 && ci.h == 0) {
                // A clip in device pixels moved by (e, f): its rect in device pixels.
                x0 = std::max(x0, m_Clip.x0 - ci.e); y0 = std::max(y0, m_Clip.y0 - ci.f);
                x1 = std::min(x1, m_Clip.x1 - ci.e); y1 = std::min(y1, m_Clip.y1 - ci.f);
            }
        }
        if (x1 <= x0 || y1 <= y0) return;
        Measure& m = m_Measures.back();
        m.x0 = std::min(m.x0, x0); m.y0 = std::min(m.y0, y0);
        m.x1 = std::max(m.x1, x1); m.y1 = std::max(m.y1, y1);
    }

    void QuadRenderer::AddInkQuad(const RectF& r) {
        const Transform& t = m_Transform;
        const float xs[2] = { r.x, r.x + r.w }, ys[2] = { r.y, r.y + r.h };
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (float x : xs)
            for (float y : ys) {
                const float w = t.g * x + t.h * y + 1;
                if (!(w > 1e-6f)) { AddInk(-1e9f, -1e9f, 1e9f, 1e9f); return; }   // behind the eye: unbounded
                const float px = (t.a * x + t.c * y + t.e) / w, py = (t.b * x + t.d * y + t.f) / w;
                x0 = std::min(x0, px); y0 = std::min(y0, py); x1 = std::max(x1, px); y1 = std::max(y1, py);
            }
        AddInk(x0, y0, x1, y1);
    }

    void QuadRenderer::Push(const Instance& in, const AtlasPage* page, const Paint* paint, bool mask) {
        if (Measuring()) { AddInkQuad({ in.rect[0], in.rect[1], in.rect[2], in.rect[3] }); return; }
        Instance instance = in;
        if (paint && paint->kind != Paint::Kind::Color) {
            for (int i = 0; i < 4; ++i) instance.paint[i] = paint->geometry[i];
            instance.paint2[0] = float(paint->kind);
            instance.paint2[1] = float(paint->tile);
            instance.paint2[2] = paint->rampV;
            instance.paint2[3] = 0;
        } else if (instance.params[1] != float(Mode::Ripple) && instance.params[1] != float(Mode::Lighting)) {   // these keep their uniforms there
            for (int i = 0; i < 4; ++i) instance.paint[i] = instance.paint2[i] = 0;
        }
        instance.clip[0] = m_Clip.x0; instance.clip[1] = m_Clip.y0; instance.clip[2] = m_Clip.x1; instance.clip[3] = m_Clip.y1;
        for (int i = 0; i < 4; ++i) instance.clipParams[i] = m_Clip.radii[i];
        const Transform& t = m_Transform;
        instance.xform[0] = t.a; instance.xform[1] = t.b; instance.xform[2] = t.c; instance.xform[3] = t.d;
        instance.xform2[0] = t.e; instance.xform2[1] = t.f; instance.xform2[2] = t.g; instance.xform2[3] = t.h;
        const Transform& ci = m_Clip.inverse;
        instance.clipInv[0] = ci.a; instance.clipInv[1] = ci.b; instance.clipInv[2] = ci.c; instance.clipInv[3] = ci.d;
        instance.clipInv2[0] = ci.e; instance.clipInv2[1] = ci.f; instance.clipInv2[2] = m_Clip.enabled ? 1.0f : 0.0f; instance.clipInv2[3] = 0;
        for (int i = 0; i < 4; ++i) instance.clipOuter[i] = m_Clip.outer[i];
        const AtlasPage* dst = nullptr;
        // Stretch and blur passes composite layers themselves and never blend (nor do external
        // frames: their pipeline has no destination read).
        if (m_BlendMode != 3 && !mask && !m_PushExternal && (instance.params[1] <= float(Mode::Color) || instance.params[1] == float(Mode::MaskShader) ||
                                               instance.params[1] == float(Mode::Ripple) || instance.params[1] == float(Mode::Lighting))) {
            dst = DestinationCopy(instance);
            instance.params[3] = float(m_BlendMode + 1);
        }
        Target& t2 = Current();
        const bool filtered = instance.params[2] >= 0;
        // Flat-colour draws without a filter or blend mode take a small pipeline.
        std::uint8_t lite = 0;
        if (m_PushExternal) {
            lite = 5;
        } else if (m_PushGlass) {
            lite = 6;
        } else if (!filtered && !dst && !mask && instance.paint2[0] == 0) {
            const float m = instance.params[1];
            if (m == float(Mode::Solid)) {
                lite = 1;
                // Square, axis-aligned, unclipped, edges on whole device pixels: fully covered
                // pixels only, the same result as the anti-aliased edge gives there.
                const float a = instance.xform[0], b = instance.xform[1], c = instance.xform[2], d = instance.xform[3];
                if (instance.params[0] <= 0 && b == 0 && c == 0 && a > 0 && d > 0 && instance.xform2[2] == 0 && instance.xform2[3] == 0 &&
                    instance.clipInv2[2] == 0) {
                    const float x0 = a * instance.rect[0] + instance.xform2[0], y0 = d * instance.rect[1] + instance.xform2[1];
                    const float x1 = x0 + a * instance.rect[2], y1 = y0 + d * instance.rect[3];
                    auto whole = [](float v) { return std::abs(v - std::round(v)) < 1e-3f; };
                    if (whole(x0) && whole(y0) && whole(x1) && whole(y1)) {
                        lite = 3;
                        instance.params[1] = float(Mode::Flat);   // the vertex shader grows only AA shapes
                    }
                }
            }
            else if (m == float(Mode::Stretch)) lite = 4;
            else if (m == float(Mode::TintedCoverage) || m == float(Mode::TextCoverage) || (m == float(Mode::Color) && instance.params[0] < 0.5f)) lite = 2;
        }
        if (t2.runs.empty() || t2.runs.back().page != page || t2.runs.back().mask != mask || t2.runs.back().filtered != filtered ||
            t2.runs.back().dst != dst || dst || t2.runs.back().triangles || t2.runs.back().lite != lite || t2.runs.back().aux != m_PushAux) {
            t2.runs.push_back({ page, std::uint32_t(t2.instances.size()), 0, mask, filtered, dst });
            if (dst) { t2.runs.back().dstOrigin[0] = m_CopyOrigin[0]; t2.runs.back().dstOrigin[1] = m_CopyOrigin[1]; }
            t2.runs.back().lite = lite;
            t2.runs.back().aux = m_PushAux;
        }
        t2.instances.push_back(instance);
        ++t2.runs.back().count;
    }

    void QuadRenderer::FillRect(const RectF& r, Rgba c, float radius, const Paint* paint, int filterRow) {
        // Solid quads ignore the atlas, so they join whatever run is open instead of splitting it.
        const bool openMask = !Current().runs.empty() && (Current().runs.back().mask || Current().runs.back().dst || Current().runs.back().triangles ||
                                                          Current().runs.back().filtered != (filterRow >= 0));
        const AtlasPage* page = Current().runs.empty() || openMask ? nullptr : Current().runs.back().page;
        Push({ { r.x, r.y, r.w, r.h }, { 0, 0, 0, 0 }, { c.r, c.g, c.b, c.a },
               { radius, float(Mode::Solid), float(filterRow), 0 }, {}, {}, {}, {}, {}, {}, {}, {} }, page, paint);
    }

    void QuadRenderer::DrawAtlas(const RectF& r, const RectF& uv, const AtlasPage& page, Rgba c, Mode mode, const Paint* paint, int filterRow,
                                 bool nearest) {
        Push({ { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.x + uv.w, uv.y + uv.h }, { c.r, c.g, c.b, c.a },
               { nearest ? 1.0f : 0.0f, float(mode), float(filterRow), 0 }, {}, {}, {}, {}, {}, {}, {}, {} }, &page, paint);
    }

    void QuadRenderer::DrawExternal(const RectF& r, const RectF& uv, const AtlasPage& page, float a, bool opaque) {
        m_PushExternal = true;
        Push({ { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.x + uv.w, uv.y + uv.h }, { a, a, a, a },
               { opaque ? 1.0f : 0.0f, float(Mode::Color), -1, 0 }, {}, {}, {}, {}, {}, {}, {}, {} }, &page, nullptr);
        m_PushExternal = false;
    }

    const Ref<Pipeline>& QuadRenderer::ExternalPipeline(const AtlasPage* page) {
        const Ref<Texture>& texture = page->Texture();
        const std::uint64_t key = texture->SamplerConversionKey();
        auto it = m_ExternalPipelines.find(key);
        if (it == m_ExternalPipelines.end()) {
            PipelineDesc desc = m_ExternalDesc;
            if (key) desc.bindings[0].immutableSampler = texture;   // the conversion's sampler
            desc.debugName = "kiln.quad.external";
            it = m_ExternalPipelines.emplace(key, m_Device.CreatePipeline(desc)).first;
        }
        return it->second;
    }

    void QuadRenderer::DrawGlyph(const RectF& r, const RectF& uv, const AtlasPage& page, Rgba c, float maskGamma) {
        Push({ { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.x + uv.w, uv.y + uv.h }, { c.r, c.g, c.b, c.a },
               { maskGamma, float(Mode::TextCoverage), -1, 0 }, {}, {}, {}, {}, {}, {}, {}, {} }, &page, nullptr);
    }

    void QuadRenderer::DrawRipple(const Ripple& r) {
        if (r.dataRow < 0 || !(r.radius > 0)) return;
        const bool openMask = !Current().runs.empty() && (Current().runs.back().mask || Current().runs.back().dst || Current().runs.back().triangles ||
                                                          Current().runs.back().filtered);
        const AtlasPage* page = Current().runs.empty() || openMask ? nullptr : Current().runs.back().page;
        Instance in{ { r.originX - r.radius, r.originY - r.radius, 2 * r.radius, 2 * r.radius },
                     { r.originX, r.originY, r.touchX, r.touchY }, { r.color.r, r.color.g, r.color.b, r.color.a },
                     { float(r.dataRow), float(Mode::Ripple), -1, 0 }, {}, {},
                     { r.progress, r.maxRadius, r.width, r.height }, { r.noisePhase, r.sparkleAlpha, r.alpha, 0 }, {}, {}, {}, {} };
        Push(in, page, nullptr);
    }

    void QuadRenderer::DrawLighting(const Lighting& l) {
        if (l.dataRow < 0 || !(l.width > 0) || !(l.height > 0)) return;
        const bool openMask = !Current().runs.empty() && (Current().runs.back().mask || Current().runs.back().dst || Current().runs.back().triangles ||
                                                          Current().runs.back().filtered);
        const AtlasPage* page = Current().runs.empty() || openMask ? nullptr : Current().runs.back().page;
        Instance in{ { l.x, l.y, l.width, l.height }, { l.x, l.y, 0, 0 }, { 1, 1, 1, 1 }, { float(l.dataRow), float(Mode::Lighting), -1, 0 }, {}, {},
                     {}, {}, {}, {}, {}, {} };
        Push(in, page, nullptr);
    }

    void QuadRenderer::DrawGlass(const Glass& g, const AtlasPage& page) {
        if (g.dataRow < 0 || !(g.rect.w > 0) || !(g.rect.h > 0) || !(g.source.w > 0) || !(g.source.h > 0)) return;
        if (!m_GlassPipeline) {
            PipelineDesc desc = m_ExternalDesc;
            desc.fragment = m_Device.CreateShader({ { std::begin(shaders::kQuadGlassFrag), std::end(shaders::kQuadGlassFrag) },
                                                    ShaderStage::Fragment, "main", "kiln.quad_glass.frag" });
            desc.debugName = "kiln.quad.glass";
            m_GlassPipeline = m_Device.CreatePipeline(desc);
        }
        const float w = float(page.Width()), h = float(page.Height());
        Instance in{ { g.rect.x, g.rect.y, g.rect.w, g.rect.h }, { g.rect.x, g.rect.y, (g.width - 0.5f) / w, (g.height - 0.5f) / h }, { 1, 1, 1, 1 },
                     { float(g.dataRow), float(Mode::Glass), -1, 0 }, {}, {}, {}, {}, {}, {}, {}, {} };
        m_PushGlass = true;
        Push(in, &page, nullptr);
        m_PushGlass = false;
        if (Measuring()) return;   // nothing pushed
        Instance& last = Current().instances.back();
        last.paint[0] = m_Transform.a; last.paint[1] = m_Transform.b; last.paint[2] = m_Transform.c; last.paint[3] = m_Transform.d;
        last.paint2[0] = g.source.x; last.paint2[1] = g.source.y;
        last.paint2[2] = g.width / (g.source.w * w); last.paint2[3] = g.height / (g.source.h * h);
    }

    Ref<BindGroup> QuadRenderer::GroupFor(const AtlasPage* page, const AtlasPage* dst, const Ref<Pipeline>& pipeline) {
        const Ref<Pipeline>& layout = pipeline ? pipeline : m_Pipeline;
        for (auto& g : m_Groups)
            if (g.page == page && g.dst == dst && g.pipeline == layout.get()) return g.group;
        BindGroupEntry entry;
        entry.binding = 0;
        entry.type = BindingType::SampledTexture;
        entry.textures = { page ? page->Texture() : m_White };
        BindGroupEntry ramp;
        ramp.binding = 1;
        ramp.type = BindingType::SampledTexture;
        ramp.textures = { m_Ramp ? m_Ramp : m_White };
        BindGroupEntry filters;
        filters.binding = 2;
        filters.type = BindingType::SampledTexture;
        filters.textures = { m_Filters ? m_Filters : m_White };
        BindGroupEntry destination;
        destination.binding = 3;
        destination.type = BindingType::SampledTexture;
        destination.textures = { dst ? dst->Texture() : m_White };
        auto group = m_Device.CreateBindGroup(layout, { entry, ramp, filters, destination });
        m_Groups.push_back({ page, dst, group, layout.get() });
        return group;
    }

    void QuadRenderer::DrawMask(const RectF& r, const RectF& uv, const AtlasPage& page) {
        Push({ { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.x + uv.w, uv.y + uv.h }, { 1, 1, 1, 1 },
               { 0, float(Mode::TintedCoverage), -1, 0 }, {}, {}, {}, {}, {}, {}, {}, {} }, &page, nullptr, true);
    }

    void QuadRenderer::DrawStretched(const RectF& r, const RectF& uv, const AtlasPage& page, float a, float sx, float sy) {
        Instance in{ { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.x + uv.w, uv.y + uv.h }, { a, a, a, a },
                     { 0, float(Mode::Stretch), -1, 0 }, {}, {}, {}, {}, {}, {}, {}, {} };
        Push(in, &page, nullptr);
        if (Measuring()) return;   // nothing pushed
        // Stretch parameters ride in the paint slots (Push zeroes them for a null paint).
        Instance& last = Current().instances.back();
        last.paint[0] = sx; last.paint[1] = sy; last.paint[2] = r.w; last.paint[3] = r.h;
    }

    void QuadRenderer::DrawBlur(const RectF& r, const RectF& uv, const AtlasPage& page, float a, float su, float sv, float sigma, bool decal) {
        Instance in{ { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.x + uv.w, uv.y + uv.h }, { a, a, a, a },
                     { 0, float(Mode::Blur), -1, 0 }, {}, {}, {}, {}, {}, {}, {}, {} };
        Push(in, &page, nullptr);
        if (Measuring()) return;   // nothing pushed
        Instance& last = Current().instances.back();
        last.paint[0] = su; last.paint[1] = sv; last.paint[2] = sigma; last.paint[3] = decal ? 1.0f : 0.0f;
    }

    void QuadRenderer::DrawGrain(const RectF& r, const RectF& uv, const AtlasPage& page, float grain) {
        DrawBlur(r, uv, page, 1, 0, 0, 0, false);
        if (!Measuring()) Current().instances.back().paint2[0] = grain;
    }

    void QuadRenderer::DrawProgressiveBlur(const RectF& r, const RectF& uv, const AtlasPage& page, float su, float sv, float maxRadius,
                                           bool decal, const Paint& intensity, const AtlasPage* intensityMask, float grain) {
        // Pass parameters ride in the colour; the intensity gradient in the paint slots (kind 4:
        // the mask's alpha, bound in the destination slot).
        m_PushAux = intensityMask;
        Push({ { r.x, r.y, r.w, r.h }, { uv.x, uv.y, uv.x + uv.w, uv.y + uv.h }, { su, sv, maxRadius, grain },
               { decal ? 1.0f : 0.0f, float(Mode::ProgressiveBlur), -1, 0 }, {}, {}, {}, {}, {}, {}, {}, {} }, &page, &intensity);
        m_PushAux = nullptr;
        if (intensityMask && !Measuring()) Current().instances.back().paint2[0] = 4;
    }

    void QuadRenderer::DrawTriangles(const Vertex* v, std::size_t count, const TrianglePaint& paint, int blendMode) {
        if (count < 3) return;
        if (Measuring()) {
            float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            for (std::size_t i = 0; i < count; ++i) {
                x0 = std::min(x0, v[i].x); y0 = std::min(y0, v[i].y); x1 = std::max(x1, v[i].x); y1 = std::max(y1, v[i].y);
            }
            AddInk(x0, y0, x1, y1);
            return;
        }
        Target& t = Current();
        const auto first = std::uint32_t(m_TriVerts.size());
        m_TriVerts.insert(m_TriVerts.end(), v, v + count);
        float paintGeometry[4] = {}, paint2[4] = {};
        if (paint.image) {
            paint2[0] = 4;
            paint2[1] = float(paint.tileX);
            paint2[3] = float(paint.tileY);
        } else if (paint.paint && paint.paint->kind != Paint::Kind::Color) {
            std::copy(std::begin(paint.paint->geometry), std::end(paint.paint->geometry), paintGeometry);
            paint2[0] = float(paint.paint->kind);
            paint2[1] = float(paint.paint->tile);
            paint2[2] = paint.paint->rampV;
        }
        Run run{ paint.image, first, std::uint32_t(count) };
        if (blendMode != 3) {
            // Device bounds of the triangles in target pixels, a pixel of slack around them.
            float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            for (std::size_t i = 0; i < count; ++i) {
                x0 = std::min(x0, v[i].x); y0 = std::min(y0, v[i].y);
                x1 = std::max(x1, v[i].x); y1 = std::max(y1, v[i].y);
            }
            const float ox = t.origin[0], oy = t.origin[1];
            run.dst = DestinationCopy(std::max(0.0f, std::floor(x0 - ox) - 2), std::max(0.0f, std::floor(y0 - oy) - 2),
                                      std::min(t.size[0], std::ceil(x1 - ox) + 2), std::min(t.size[1], std::ceil(y1 - oy) + 2));
            run.dstOrigin[0] = m_CopyOrigin[0];
            run.dstOrigin[1] = m_CopyOrigin[1];
        }
        Target& cur = Current();   // DestinationCopy may have grown m_Targets
        for (std::size_t i = first; i < m_TriVerts.size(); ++i) {
            Vertex& out = m_TriVerts[i];
            std::copy(std::begin(paintGeometry), std::end(paintGeometry), out.paint);
            std::copy(std::begin(paint2), std::end(paint2), out.paint2);
            out.paint3[0] = float(paint.filterRow + 1);
            out.paint3[1] = blendMode != 3 ? float(blendMode + 1) : 0.0f;
            out.paint3[2] = paint.imageWidth;
            out.paint3[3] = paint.imageHeight;
        }
        run.triangles = true;
        run.clip = m_Clip;
        cur.runs.push_back(run);
    }

    void QuadRenderer::ReleaseLayerPool() {
        for (auto& pool : m_Pool) {
            for (auto& l : pool) ForgetPage(l.page.get());
            pool.clear();
        }
    }

    namespace { constexpr int kLayerPoolStep = 64; }

    bool QuadRenderer::CanAllocateLayer(float width, float height) const {
        const auto max = m_Device.Caps().maxTextureSize / kLayerPoolStep * kLayerPoolStep;
        return width > 0 && height > 0 && width <= max && height <= max;
    }

    QuadRenderer::PooledLayer& QuadRenderer::AcquireLayer(int w, int h) {
        // Pooled targets come in 64 px steps so animated sizes reuse them.
        const auto extent = [](int n) { return std::uint32_t((std::max(n, 1) + kLayerPoolStep - 1) / kLayerPoolStep * kLayerPoolStep); };
        const std::uint32_t tw = extent(w), th = extent(h);
        auto& pool = m_Pool[m_Device.FrameIndex() % m_Pool.size()];
        PooledLayer* layer = nullptr;
        for (auto& l : pool) if (!l.used && l.width == tw && l.height == th) { layer = &l; break; }
        if (!layer) {
            RenderTargetDesc d;
            d.width = tw;
            d.height = th;
            d.colorFormats = { m_Device.SwapchainFormat() };
            d.debugName = "kiln.layer";
            PooledLayer l;
            l.rt = m_Device.CreateRenderTarget(d);
            l.page = std::make_unique<AtlasPage>(l.rt->ColorTexture(0), tw, th);
            l.width = tw;
            l.height = th;
            pool.push_back(std::move(l));
            layer = &pool.back();
        }
        layer->used = true;
        return *layer;
    }

    void QuadRenderer::BeginLayer(int x, int y, int w, int h) {
        if (Measuring()) { m_Measures.back().layers.push_back({ float(x), float(y), float(x + w), float(y + h) }); return; }
        PooledLayer& layer = AcquireLayer(w, h);
        Target t;
        t.origin[0] = float(x);
        t.origin[1] = float(y);
        t.size[0] = float(layer.width);
        t.size[1] = float(layer.height);
        t.rt = layer.rt.get();
        m_Targets.push_back(std::move(t));
        m_Stack.push_back(m_Targets.size() - 1);
        m_LayerPages.push_back(layer.page.get());
    }

    const AtlasPage* QuadRenderer::DestinationCopy(const Instance& in) {
        const std::size_t index = m_Stack.back();
        const Target& cur = m_Targets[index];
        const float ox = cur.origin[0], oy = cur.origin[1], tw = cur.size[0], th = cur.size[1];
        // Device bounds of the quad (with the solid-edge growth), in target pixels.
        float x0 = 0, y0 = 0, x1 = tw, y1 = th;
        if (in.xform2[2] == 0 && in.xform2[3] == 0) {
            x0 = y0 = 1e30f; x1 = y1 = -1e30f;
            for (const float cx : { in.rect[0], in.rect[0] + in.rect[2] })
                for (const float cy : { in.rect[1], in.rect[1] + in.rect[3] }) {
                    const float dx = in.xform[0] * cx + in.xform[2] * cy + in.xform2[0] - ox;
                    const float dy = in.xform[1] * cx + in.xform[3] * cy + in.xform2[1] - oy;
                    x0 = std::min(x0, dx); y0 = std::min(y0, dy); x1 = std::max(x1, dx); y1 = std::max(y1, dy);
                }
            x0 = std::max(0.0f, std::floor(x0) - 2); y0 = std::max(0.0f, std::floor(y0) - 2);
            x1 = std::min(tw, std::ceil(x1) + 2); y1 = std::min(th, std::ceil(y1) + 2);
        }
        return DestinationCopy(x0, y0, x1, y1);
    }

    QuadRenderer::RunPrefix QuadRenderer::MarkTargetPrefix() const {
        const auto& runs = m_Targets[m_Stack.back()].runs;
        return {runs.size(), runs.empty() ? 0 : runs.back().count};
    }

    const AtlasPage* QuadRenderer::CopyTarget(std::size_t level, int x, int y, int w, int h, std::optional<RunPrefix> prefix, int shrink) {
        if (Measuring() || level >= m_Stack.size()) return nullptr;
        const Target& t = m_Targets[m_Stack[level]];
        const float x0 = float(x) - t.origin[0], y0 = float(y) - t.origin[1];
        return DestinationCopy(x0, y0, x0 + float(w), y0 + float(h), level, prefix, shrink);
    }

    const AtlasPage* QuadRenderer::DestinationCopy(float x0, float y0, float x1, float y1) { return DestinationCopy(x0, y0, x1, y1, m_Stack.size() - 1); }

    const AtlasPage* QuadRenderer::DestinationCopy(float x0, float y0, float x1, float y1, std::size_t level,
                                                    std::optional<RunPrefix> prefix, int shrink) {
        const std::size_t index = m_Stack[level];
        const Target& cur = m_Targets[index];
        const float ox = cur.origin[0], oy = cur.origin[1], tw = cur.size[0], th = cur.size[1];
        // A copy of just the pixels the draw covers, at their device position: the blend reads
        // it at the fragment's device position less this origin.
        const int w = (std::max(1, int(x1 - x0)) + shrink - 1) / shrink, h = (std::max(1, int(y1 - y0)) + shrink - 1) / shrink;
        Target copy;
        copy.pixel = float(shrink);
        copy.origin[0] = ox + x0;
        copy.origin[1] = oy + y0;
        m_CopyOrigin[0] = copy.origin[0];
        m_CopyOrigin[1] = copy.origin[1];
        const std::size_t runs = prefix ? std::min(prefix->first, cur.runs.size()) : cur.runs.size();
        copy.runs.assign(cur.runs.begin(), cur.runs.begin() + std::ptrdiff_t(runs));
        if (prefix && !copy.runs.empty()) copy.runs.back().count = std::min(copy.runs.back().count, prefix->second);
        copy.aliased = true;
        copy.alias = index;
        if (index == 0) std::copy(std::begin(m_RootClear), std::end(m_RootClear), copy.clear);
        copy.scissor[0] = 0;
        copy.scissor[1] = 0;
        copy.scissor[2] = std::uint32_t(w);
        copy.scissor[3] = std::uint32_t(h);
        (void)tw; (void)th;
        PooledLayer& layer = AcquireLayer(w, h);
        copy.size[0] = float(layer.width);
        copy.size[1] = float(layer.height);
        copy.rt = layer.rt.get();
        m_Targets.push_back(std::move(copy));
        m_LayerPages.push_back(layer.page.get());
        m_LayerOrder.push_back(m_Targets.size() - 1);
        return layer.page.get();
    }

    QuadRenderer::LayerResult QuadRenderer::EndLayer() {
        if (Measuring() && !m_Measures.back().layers.empty()) {
            // What the layer would composite: at most its bounds (with the clip when it ends).
            const auto b = m_Measures.back().layers.back();
            m_Measures.back().layers.pop_back();
            AddInk(b[0], b[1], b[2], b[3]);
            return {};
        }
        if (m_Stack.size() <= 1) return {};
        const std::size_t index = m_Stack.back();
        m_Stack.pop_back();
        m_LayerOrder.push_back(index);
        const AtlasPage* page = m_LayerPages[index - 1];
        return { page, { 0, 0, 1, 1 } };
    }

    void QuadRenderer::Upload() {
        if (m_Uploaded) return;
        m_Uploaded = true;
        if (!m_TriVerts.empty()) {
            auto& tb = m_TriBuffers[m_Device.FrameIndex() % m_TriBuffers.size()];
            const u64 triBytes = m_TriVerts.size() * sizeof(Vertex);
            if (!tb || tb->Size() < triBytes) {
                BufferDesc desc;
                desc.size = triBytes * 2;
                desc.usage = BufferUsage::Vertex;
                desc.memory = MemoryKind::HostVisible;
                desc.debugName = "kiln.triangles";
                tb = m_Device.CreateBuffer(desc);
            }
            tb->Upload(m_TriVerts.data(), triBytes);
        }
        std::size_t total = 0;
        for (auto& t : m_Targets) { t.base = std::uint32_t(total); total += t.instances.size(); }
        if (total == 0) return;
        auto& buffer = m_Buffers[m_Device.FrameIndex() % m_Buffers.size()];
        const u64 bytes = total * sizeof(Instance);
        if (!buffer || buffer->Size() < bytes) {
            BufferDesc desc;
            desc.size = bytes * 2;
            desc.usage = BufferUsage::Vertex;
            desc.memory = MemoryKind::HostVisible;
            desc.debugName = "kiln.quads";
            buffer = m_Device.CreateBuffer(desc);
        }
        m_Staging.resize(total);
        for (auto& t : m_Targets) std::copy(t.instances.begin(), t.instances.end(), m_Staging.begin() + t.base);
        buffer->Upload(m_Staging.data(), bytes);
    }

    void QuadRenderer::DrawTarget(CommandList& cmd, const Target& t) {
        if (t.runs.empty()) return;
        const std::uint32_t base = t.aliased ? m_Targets[t.alias].base : t.base;
        auto& buffer = m_Buffers[m_Device.FrameIndex() % m_Buffers.size()];
        float push[7] = { t.size[0] * t.pixel, t.size[1] * t.pixel, t.origin[0], t.origin[1], 0, 0, t.pixel };
        const ScissorRect scissor = t.aliased ? ScissorRect{ i32(t.scissor[0]), i32(t.scissor[1]), t.scissor[2], t.scissor[3] }
                                              : ScissorRect{ 0, 0, u32(t.size[0]), u32(t.size[1]) };
        if (scissor.width == 0 || scissor.height == 0) return;
        const Pipeline* boundPipeline = nullptr;
        for (const Run& run : t.runs) {
            if (run.triangles) {
                const Clip& c = run.clip;
                const float tp[27] = { t.size[0] * t.pixel, t.size[1] * t.pixel, t.origin[0], t.origin[1],
                                       c.x0, c.y0, c.x1, c.y1,
                                       c.radii[0], c.radii[1], c.radii[2], c.radii[3],
                                       c.inverse.a, c.inverse.b, c.inverse.c, c.inverse.d,
                                       c.inverse.e, c.inverse.f, c.enabled ? 1.0f : 0.0f, 0,
                                       c.outer[0], c.outer[1], c.outer[2], c.outer[3], run.dstOrigin[0], run.dstOrigin[1], t.pixel };
                const Ref<Pipeline>& tri = run.dst ? m_TriBlendPipeline : m_TriPipeline;
                cmd.BindPipeline(tri);
                cmd.SetViewport({ 0, 0, t.size[0], t.size[1], 0, 1 });
                cmd.SetScissor(scissor);
                cmd.SetPushConstants(tp, sizeof(tp));
                cmd.BindBindGroup(GroupFor(run.page, run.dst, tri));
                cmd.BindVertexBuffer(0, m_TriBuffers[m_Device.FrameIndex() % m_TriBuffers.size()]);
                cmd.Draw(run.count, 1, run.first, 0);
                boundPipeline = nullptr;   // the quad state is set again
                continue;
            }
            const Ref<Pipeline>& want = run.mask ? m_MaskPipeline : run.dst ? m_BlendPipeline : run.filtered ? m_FilteredPipeline
                                      : run.lite == 1 ? m_SolidPipeline : run.lite == 2 ? m_CoveragePipeline
                                      : run.lite == 3 ? m_FlatPipeline : run.lite == 4 ? m_StretchPipeline
                                      : run.lite == 5 ? ExternalPipeline(run.page) : run.lite == 6 ? m_GlassPipeline : m_Pipeline;
            if (boundPipeline != want.get()) {
                cmd.BindPipeline(want);
                cmd.SetViewport({ 0, 0, t.size[0], t.size[1], 0, 1 });
                cmd.SetScissor(scissor);
                cmd.SetPushConstants(push, sizeof(push));
                cmd.BindVertexBuffer(0, buffer);
                boundPipeline = want.get();
            }
            if (run.dst && (push[4] != run.dstOrigin[0] || push[5] != run.dstOrigin[1])) {
                push[4] = run.dstOrigin[0];
                push[5] = run.dstOrigin[1];
                cmd.SetPushConstants(push, sizeof(push));
            }
            cmd.BindBindGroup(run.lite == 5 ? GroupFor(run.page, run.dst, want) : GroupFor(run.page, run.dst ? run.dst : run.aux));
            cmd.Draw(4, run.count, 0, base + run.first);
        }
    }

    struct BrightnessProbe::Slots {
        static constexpr std::uint32_t kCount = 256;
        Ref<Buffer> buffer;
        std::vector<std::uint32_t> free;
    };

    void QuadRenderer::RenderLayers(CommandList& cmd) {
        Upload();
        for (std::size_t index : m_LayerOrder) {
            const Target& t = m_Targets[index];
            RenderPassDesc pass;
            pass.target = t.rt;
            pass.clearColor = { t.clear[0], t.clear[1], t.clear[2], t.clear[3] };
            cmd.BeginRenderPass(pass);
            DrawTarget(cmd, t);
            cmd.EndRenderPass();
        }
        if (m_Questions.empty()) return;
        cmd.FullBarrier();
        cmd.BindPipeline(m_BrightnessPipeline);
        for (const Question& q : m_Questions) {
            // Kept with the drawing's own groups: the GPU reads them after this returns.
            auto known = std::find_if(m_Groups.begin(), m_Groups.end(), [&](const Group& g) { return g.page == q.page && g.pipeline == m_BrightnessPipeline.get(); });
            if (known == m_Groups.end()) {
                BindGroupEntry page, out;
                page.binding = 0;
                page.type = BindingType::SampledTexture;
                page.textures = { q.page->Texture() };
                out.binding = 1;
                out.type = BindingType::StorageBuffer;
                out.buffer = m_ProbeSlots->buffer;
                auto group = m_Device.CreateBindGroup(m_BrightnessPipeline, { page, out });
                known = m_Groups.insert(m_Groups.end(), { q.page, nullptr, group, m_BrightnessPipeline.get() });
            }
            cmd.BindBindGroup(known->group);
            const struct { float uv[4]; std::uint32_t slot; } push{ { q.uv[0], q.uv[1], q.uv[2], q.uv[3] }, q.slot };
            cmd.SetPushConstants(&push, sizeof push);
            cmd.Dispatch(1);
        }
        cmd.FullBarrier();
    }

    BrightnessProbe::~BrightnessProbe() {
        if (const auto s = m_Slots.lock()) s->free.push_back(m_Slot);
    }

    std::optional<float> BrightnessProbe::Value() const {
        const auto s = m_Slots.lock();
        if (!s) return std::nullopt;
        const std::uint32_t word = static_cast<const volatile std::uint32_t*>(s->buffer->Map())[m_Slot];
        if (word == 0) return std::nullopt;
        return float(word - 1) / 65535.0f;
    }

    void QuadRenderer::AskBrightness(const AtlasPage& page, const std::array<float, 4>& uv, BrightnessProbe& probe) {
        if (Measuring()) return;
        if (!m_ProbeSlots) {
            ComputePipelineDesc desc;
            desc.compute = m_Device.CreateShader({ { std::begin(shaders::kBrightnessComp), std::end(shaders::kBrightnessComp) },
                                                   ShaderStage::Compute, "main", "kiln.brightness.comp" });
            desc.bindings = { { 0, BindingType::SampledTexture, 1, StageBit(ShaderStage::Compute), {} },
                              { 1, BindingType::StorageBuffer, 1, StageBit(ShaderStage::Compute), {} } };
            desc.pushConstantSize = 20;
            desc.debugName = "kiln.brightness";
            m_BrightnessPipeline = m_Device.CreateComputePipeline(desc);
            m_ProbeSlots = std::make_shared<BrightnessProbe::Slots>();
            m_ProbeSlots->buffer = m_Device.CreateBuffer({ BrightnessProbe::Slots::kCount * 4, BufferUsage::Storage, MemoryKind::HostVisible, "kiln.brightness" });
            for (std::uint32_t i = BrightnessProbe::Slots::kCount; i-- > 0;) m_ProbeSlots->free.push_back(i);
        }
        if (probe.m_Slots.lock() != m_ProbeSlots) {   // its first question, or the first to this renderer
            if (m_ProbeSlots->free.empty()) return;
            if (const auto s = probe.m_Slots.lock()) s->free.push_back(probe.m_Slot);
            probe.m_Slot = m_ProbeSlots->free.back();
            m_ProbeSlots->free.pop_back();
            probe.m_Slots = m_ProbeSlots;
            static_cast<volatile std::uint32_t*>(m_ProbeSlots->buffer->Map())[probe.m_Slot] = 0;
        }
        m_Questions.push_back({ &page, uv, probe.m_Slot });
    }

    QuadRenderer::Stats QuadRenderer::ComputeStats() const {
        Stats st;
        st.screenPixels = double(m_Targets[0].size[0]) * m_Targets[0].size[1];
        for (std::size_t ti = 0; ti < m_Targets.size(); ++ti) {
            const Target& t = m_Targets[ti];
            const Target& src = t.aliased ? m_Targets[t.alias] : t;
            float sx0 = 0, sy0 = 0, sx1 = t.size[0], sy1 = t.size[1];
            if (t.aliased) {
                ++st.destinationCopies;
                sx0 = float(t.scissor[0]); sy0 = float(t.scissor[1]);
                sx1 = sx0 + float(t.scissor[2]); sy1 = sy0 + float(t.scissor[3]);
                st.copyPixels += double(t.scissor[2]) * t.scissor[3];
            } else if (ti > 0) {
                ++st.layers;
                st.layerPixels += double(t.size[0]) * t.size[1];
            }
            for (const Run& r : t.runs) {
                if (r.triangles) { st.triangles += r.count / 3; continue; }
                for (std::uint32_t i = r.first; i < r.first + r.count && i < src.instances.size(); ++i) {
                    const Instance& in = src.instances[i];
                    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
                    for (const float cx : { in.rect[0], in.rect[0] + in.rect[2] })
                        for (const float cy : { in.rect[1], in.rect[1] + in.rect[3] }) {
                            const float dx = in.xform[0] * cx + in.xform[2] * cy + in.xform2[0] - t.origin[0];
                            const float dy = in.xform[1] * cx + in.xform[3] * cy + in.xform2[1] - t.origin[1];
                            x0 = std::min(x0, dx); y0 = std::min(y0, dy); x1 = std::max(x1, dx); y1 = std::max(y1, dy);
                        }
                    x0 = std::max(x0, sx0); y0 = std::max(y0, sy0); x1 = std::min(x1, sx1); y1 = std::min(y1, sy1);
                    ++st.quads;
                    if (x1 > x0 && y1 > y0) {
                        const double px = double(x1 - x0) * (y1 - y0);
                        st.quadPixels += px;
                        const int pipe = r.mask ? 5 : r.dst ? 4 : r.filtered ? 3 : r.lite == 1 ? 0 : r.lite == 2 ? 1 : r.lite == 3 ? 6 : r.lite == 4 ? 7 : 2;
                        st.pipelinePixels[pipe] += px;
                        if (pipe == 0 && in.params[0] <= 0) st.squarePixels += px;
                        if (pipe == 2) {
                            st.fullByMode[std::clamp(int(in.params[1] + 0.5f), 0, 9)] += px;
                            if (in.paint2[0] != 0) st.fullGradient += px;
                        }
                    }
                }
            }
        }
        return st;
    }

    void QuadRenderer::Flush(CommandList& cmd) {
        Upload();
        DrawTarget(cmd, m_Targets[0]);
    }

}
