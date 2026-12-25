#include "kiln/PathCache.h"

#include <algorithm>

namespace kiln {

    void PathCache::BeginFrame() {
        std::erase_if(m_Retired, [](Retired& r) { return --r.frames <= 0; });
        if (!m_Overflowed) return;
        // Start over in the pages already allocated: creating and destroying large pages costs
        // hundreds of milliseconds on slow devices, so pages are kept for the app's lifetime.
        m_Overflowed = false;
        m_Entries.clear();
        for (Page& p : m_Pages)
            if (!p.dedicated) p.shelfY = p.shelfH = p.cursorX = 0;
        for (Page& p : m_Pages)
            if (p.dedicated) p.dedicatedKey = 0;
    }

    PathCache::Page* PathCache::DedicatedPage(std::uint64_t key, int w, int h) {
        Page* page = nullptr;
        std::size_t count = 0;
        for (Page& p : m_Pages) {
            if (!p.dedicated) continue;
            ++count;
            // A free page that fits, else the least recently filled one.
            const bool free = p.dedicatedKey == 0 || !m_Entries.contains(p.dedicatedKey);
            if (free && p.width >= w && p.height >= h) { page = &p; break; }
        }
        if (!page && count < kMaxDedicatedPages) {
            m_Pages.emplace_back();
            page = &m_Pages.back();
            page->dedicated = true;
            page->width = w;
            page->height = h;
        }
        if (!page) {
            for (Page& p : m_Pages)
                if (p.dedicated && (!page || p.lastUse < page->lastUse)) page = &p;
            m_Entries.erase(page->dedicatedKey);
            if (page->width < w || page->height < h) {
                // Too small: retired, not destroyed, while frames in flight may still read it.
                m_Retired.push_back({ std::move(page->gpu), kRetireFrames });
                page->width = std::max(page->width, w);
                page->height = std::max(page->height, h);
            }
        }
        if (!page->gpu) {
            page->gpu = std::make_unique<AtlasPage>(m_Device, std::uint32_t(page->width), std::uint32_t(page->height), AtlasPage::Kind::Coverage);
        }
        page->dedicatedKey = key;
        // Of several masks in one frame the last is the one that goes up.
        page->added.clear();
        page->pixels.clear();
        return page;
    }

    const PathCache::Entry* PathCache::Find(std::uint64_t key) const {
        auto it = m_Entries.find(key);
        return it == m_Entries.end() ? nullptr : &it->second;
    }

    bool PathCache::Place(Page& p, int w, int h, int& outX, int& outY) {
        if (p.dedicated) return false;
        if (p.cursorX + w > p.width) { p.shelfY += p.shelfH; p.shelfH = 0; p.cursorX = 0; }
        if (p.shelfY + h > p.height) return false;
        outX = p.cursorX;
        outY = p.shelfY;
        p.cursorX += w;
        p.shelfH = std::max(p.shelfH, h);
        return true;
    }

    const PathCache::Entry* PathCache::Insert(std::uint64_t key, const gfx::Mask& mask, int originX, int originY) {
        const int pad = 1;   // keeps bilinear-free sampling from bleeding into neighbours
        const int w = mask.width + 2 * pad, h = mask.height + 2 * pad;
        if (mask.width <= 0) return nullptr;
        int px = 0, py = 0;
        Page* page = nullptr;
        const bool overflowed = m_Overflowed;
        if (w > int(kPageSize) || h > int(kPageSize)) {
            page = DedicatedPage(key, w, h);
        } else {
            for (Page& p : m_Pages) {
                if (Place(p, w, h, px, py)) { page = &p; break; }
                if (!p.dedicated && p.width == int(kPageSize)) m_Overflowed = true;   // full: reset at the next frame
            }
            if (page) m_Overflowed = overflowed;
        }
        if (!page) {
            m_Pages.emplace_back();
            Page& p = m_Pages.back();
            const bool first = std::none_of(m_Pages.begin(), m_Pages.end() - 1, [](const Page& o) { return !o.dedicated; });
            if (first && w <= int(kFirstPageSize) && h <= int(kFirstPageSize)) p.width = p.height = int(kFirstPageSize);
            p.gpu = std::make_unique<AtlasPage>(m_Device, std::uint32_t(p.width), std::uint32_t(p.height), AtlasPage::Kind::Coverage);
            if (!Place(p, w, h, px, py)) return nullptr;
            page = &p;
        }
        // The padding is cleared: something else may have been there.
        const std::size_t start = page->pixels.size();
        page->added.push_back({ std::uint32_t(px), std::uint32_t(py), std::uint32_t(w), std::uint32_t(h) });
        page->pixels.resize(start + std::size_t(w) * h, 0);
        for (int y = 0; y < mask.height; ++y)
            std::copy_n(&mask.alpha[std::size_t(y) * mask.width], mask.width, &page->pixels[start + std::size_t(y + pad) * w + pad]);
        page->lastUse = ++m_Inserts;
        const float invW = 1.0f / float(page->width), invH = 1.0f / float(page->height);
        Entry e;
        e.page = page->gpu.get();
        e.uv = { float(px + pad) * invW, float(py + pad) * invH, float(mask.width) * invW, float(mask.height) * invH };
        e.x = mask.x - originX;
        e.y = mask.y - originY;
        e.w = mask.width;
        e.h = mask.height;
        return &(m_Entries[key] = e);
    }

    void PathCache::Sync() {
        for (Page& p : m_Pages) {
            if (!p.gpu || p.added.empty()) continue;
            p.gpu->Upload(p.pixels.data(), p.added);
            p.added.clear();
            p.pixels = {};   // most frames add nothing
        }
    }

    std::vector<const AtlasPage*> PathCache::Pages() const {
        std::vector<const AtlasPage*> out;
        for (const Page& p : m_Pages) if (p.gpu) out.push_back(p.gpu.get());
        for (const Retired& r : m_Retired) if (r.page) out.push_back(r.page.get());
        return out;
    }

}
