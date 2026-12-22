#include "kiln/foundation/CallbackImages.h"

#include "kiln/runtime/Composition.h"

#include <map>

namespace kiln::foundation {

    namespace {
        image::CachePolicy PolicyOf(ImageCaching c) {
            switch (c) {
                case ImageCaching::ReadOnly: return image::CachePolicy::ReadOnly();
                case ImageCaching::WriteOnly: return image::CachePolicy::WriteOnly();
                case ImageCaching::Off: return image::CachePolicy::Disabled();
                default: return image::CachePolicy::Enabled();
            }
        }
        class Change final : public image::Transformation {
        public:
            Change(std::string key, kiln::Function<gfx::ImageBitmap(const gfx::ImageBitmap&, int, int)> f) : m_Key(std::move(key)), m_F(std::move(f)) {}
            std::string CacheKey() const override { return "kiln.change:" + m_Key; }
            gfx::ImageBitmap Transform(const gfx::ImageBitmap& input, int width, int height) const override {
                auto out = m_F(input, width, height);
                return out ? out : input;
            }
        private:
            std::string m_Key;
            kiln::Function<gfx::ImageBitmap(const gfx::ImageBitmap&, int, int)> m_F;
        };
        image::ImageRequest RequestOf(const ImageLoad& l) {
            image::ImageRequest r;
            r.data = l.model;
            r.width = l.width;
            r.height = l.height;
            r.scale = l.scale;
            r.precision = l.allowOtherSize ? image::Precision::Inexact : image::Precision::Exact;
            r.maxWidth = l.maxWidth;
            r.maxHeight = l.maxHeight;
            for (const auto& h : l.headers) r.headers.Add(h.name, h.value);
            r.memoryCachePolicy = PolicyOf(l.memory);
            r.diskCachePolicy = PolicyOf(l.disk);
            r.networkCachePolicy = PolicyOf(l.network);
            r.memoryCacheKey = l.memoryKey;
            r.diskCacheKey = l.diskKey;
            r.placeholderMemoryCacheKey = l.placeholderMemoryKey;
            if (l.circleCrop) r.transformations.list.push_back(std::make_shared<image::CircleCropTransformation>());
            if (l.corners) r.transformations.list.push_back(std::make_shared<image::RoundedCornersTransformation>(
                l.corners->topLeft, l.corners->topRight, l.corners->bottomLeft, l.corners->bottomRight));
            if (l.change) r.transformations.list.push_back(std::make_shared<Change>(l.changeKey, l.change));
            return r;
        }
        LoadedImage ImageOf(const AsyncImageState& s) { return LoadedImage(ImageLoadState(int(s.kind)), s.result); }
        AsyncImageOptions OptionsOf(const LoadedImageOptions& o) {
            AsyncImageOptions a;
            a.placeholder = o.placeholder;
            a.error = o.error;
            a.fallback = o.fallback;
            if (o.onState) a.onState = [f = o.onState](const AsyncImageState& s) { f(ImageOf(s)); };
            a.alignment = o.alignment;
            a.contentScale = o.contentScale;
            a.alpha = o.alpha;
            a.colorFilter = o.colorFilter;
            a.filterQuality = o.filterQuality;
            a.crossfadeMillis = o.crossfadeMillis;
            return a;
        }
        rt::Composition& Here() { return *rt::Composition::Current(); }
        struct Loads { std::map<std::int64_t, rt::Job> running; std::int64_t next = 1; };
        Loads& Running() { static Loads l; return l; }     // the main thread's
    }

    LoadedImage LoadedImageScope::Image() const { return ImageOf(m_S.state); }

    void LoadedPicture(const ImageLoad& load, const std::optional<std::string>& contentDescription, const Modifier& modifier,
                       const LoadedImageOptions& options, rt::Key key) {
        Here().Section([&] { AsyncImage(RequestOf(load), contentDescription, modifier, OptionsOf(options)); }, key);
    }
    void PictureContent(const ImageLoad& load, const std::optional<std::string>& contentDescription, const Modifier& modifier,
                        const LoadedImageOptions& options, kiln::Function<void(const LoadedImageScope&)> content, rt::Key key) {
        Here().Section([&] {
            SubcomposeAsyncImage(RequestOf(load), contentDescription, modifier, OptionsOf(options), [content = std::move(content)](const SubcomposeAsyncImageScope& s) {
                const LoadedImageScope scope(s);
                if (content) content(scope);
                else SubcomposeAsyncImageContent(s);
            });
        }, key);
    }
    void PictureOf(const LoadedImageScope& scope, const Modifier& modifier, rt::Key key) {
        Here().Section([&] { SubcomposeAsyncImageContent(scope.Get(), modifier); }, key);
    }
    std::shared_ptr<Painter> RememberLoadedPainter(const ImageLoad& load, const LoadedImageOptions& options, rt::Key key) {
        std::shared_ptr<Painter> out;
        Here().Section([&] { out = RememberAsyncImagePainter(RequestOf(load), OptionsOf(options)); }, key);
        return out;
    }

    std::int64_t LoadPicture(const ImageLoad& load, kiln::Function<void(const LoadedImage&)> done) {
        auto& all = Running();
        std::erase_if(all.running, [](const auto& l) { return l.second.Done(); });
        const std::int64_t id = all.next++;
        rt::Job job = image::ImageLoader::Default().Enqueue(RequestOf(load), [done = std::move(done)](image::ImageResult r) {
            const auto state = r ? ImageLoadState::Success : ImageLoadState::Failed;
            if (done) done(LoadedImage(state, std::move(r)));
        });
        if (!job.Done()) all.running.emplace(id, std::move(job));
        return id;
    }
    void StopLoadingPicture(std::int64_t load) {
        auto node = Running().running.extract(load);
        if (node) node.mapped().Cancel();
    }
    std::optional<gfx::ImageBitmap> PictureInMemory(const ImageLoad& load) {
        auto r = image::ImageLoader::Default().Peek(RequestOf(load));
        return r && *r ? std::optional(r->image) : std::nullopt;
    }

    ImageCacheSizes CurrentImageCacheSizes() {
        auto& l = image::ImageLoader::Default();
        return { std::int64_t(l.Memory().Size()), std::int64_t(l.Memory().MaxSize()), l.Disk().Size(), l.Disk().MaxSize() };
    }
    void SetImageMemoryLimit(std::int64_t bytes) { image::ImageLoader::Default().Memory().SetMaxSize(bytes > 0 ? std::size_t(bytes) : 0); }
    void ClearImageMemory() { image::ImageLoader::Default().Memory().Clear(); }
    void ClearImageDisk() { image::ImageLoader::Default().Disk().Clear(); }
    bool ForgetImage(const std::string& memoryKey, const std::string& diskKey) {
        auto& l = image::ImageLoader::Default();
        const bool memory = !memoryKey.empty() && l.Memory().Remove(memoryKey);
        const bool disk = !diskKey.empty() && l.Disk().Remove(diskKey);
        return memory || disk;
    }

}
