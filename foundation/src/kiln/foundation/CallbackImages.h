#pragma once

// Pictures from an address with everything their loading can do, as plain values and callbacks, for
// languages without C++'s classes and coroutines (the C API, kiln++ and Rust). C++ apps use
// AsyncImage.h and kiln/image/ImageLoader.h.

#include "kiln/Internal.h"
#include "kiln/foundation/AsyncImage.h"
#include "kiln/foundation/Compose.h"
#include "kiln/image/ImageLoader.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kiln::foundation {

    enum class ImageCaching : std::uint8_t { ReadAndWrite, ReadOnly, WriteOnly, Off };
    struct ImageHeader { std::string name, value; };
    struct ImageCorners { float topLeft = 0, topRight = 0, bottomLeft = 0, bottomRight = 0; };     // px
    // What to load, and how.
    struct ImageLoad {
        std::string store;                  // where it is kept: see KeepPictures; empty: with all the others
        std::string model;                  // a URL, a content or file URI, a path, asset:///path or a data: URI
        int width = 0, height = 0;          // px to load it at; 0: as large as the place it is shown in
        image::Scale scale = image::Scale::Fit;
        bool allowOtherSize = false;        // a picture of another size in the memory will do
        int maxWidth = 4096, maxHeight = 4096;
        std::vector<ImageHeader> headers;   // of the request
        ImageCaching memory = ImageCaching::ReadAndWrite, disk = ImageCaching::ReadAndWrite, network = ImageCaching::ReadAndWrite;
        std::string memoryKey, diskKey;     // instead of those made of the model
        std::string placeholderMemoryKey;   // the picture in the memory to show meanwhile
        bool circleCrop = false;
        std::optional<ImageCorners> corners;
        // The picture made into another one, given its size to be, off the main thread. The key says
        // what it does: pictures in the memory are told apart by it.
        std::string changeKey;
        kiln::Function<gfx::ImageBitmap(const gfx::ImageBitmap& picture, int width, int height)> change;
    };

    enum class ImageLoadState : std::uint8_t { Empty, Loading, Success, Failed };
    // What came of it.
    class LoadedImage {
    public:
        LoadedImage(ImageLoadState state, image::ImageResult r) : m_State(state), m_R(std::move(r)) {}
        ImageLoadState State() const { return m_State; }
        std::optional<gfx::ImageBitmap> Picture() const { return m_R.image.Pixels() ? std::optional(m_R.image) : std::nullopt; }
        std::string Error() const { return m_R.error; }
        image::DataSource From() const { return m_R.dataSource; }
        bool IsSampled() const { return m_R.sampled; }              // smaller than the original
        std::string MemoryKey() const { return m_R.memoryCacheKey; }    // empty when it is not there
        std::string DiskKey() const { return m_R.diskCacheKey; }
        bool WasPlaceholderCached() const { return m_R.isPlaceholderCached; }
    private:
        ImageLoadState m_State;
        image::ImageResult m_R;
    };

    struct LoadedImageOptions {
        std::shared_ptr<Painter> placeholder, error, fallback;      // while it loads, when it fails, and without a model
        kiln::Function<void(const LoadedImage& image)> onState;
        Alignment alignment = Alignment::Center();
        ContentScale contentScale = ContentScale::Fit();
        float alpha = 1;
        std::optional<gfx::ColorFilter> colorFilter;
        gfx::FilterQuality filterQuality = gfx::FilterQuality::Low;
        int crossfadeMillis = 0;                // from the placeholder, for a picture that was not in the memory
    };
    // Content for a picture that loads.
    class LoadedImageScope {
    public:
        explicit LoadedImageScope(SubcomposeAsyncImageScope s) : m_S(std::move(s)) {}
        LoadedImage Image() const;
        KILN_INTERNAL const SubcomposeAsyncImageScope& Get() const { return m_S; }
    private:
        SubcomposeAsyncImageScope m_S;   // its own: content inside the content may use it later
    };

    // AsyncImage for a load of its own.
    void LoadedPicture(const ImageLoad& load, const std::optional<std::string>& contentDescription, const Modifier& modifier = {},
                       const LoadedImageOptions& options = {}, rt::Key key = {});
    // SubcomposeAsyncImage: content for each state, which draws the picture with PictureOf.
    void PictureContent(const ImageLoad& load, const std::optional<std::string>& contentDescription, const Modifier& modifier,
                        const LoadedImageOptions& options, kiln::Function<void(const LoadedImageScope& scope)> content, rt::Key key = {});
    // The picture itself, or its placeholder.
    void PictureOf(const LoadedImageScope& scope, const Modifier& modifier = {}, rt::Key key = {});
    // To draw or paint with: it loads at the size it is first drawn at.
    std::shared_ptr<Painter> RememberLoadedPainter(const ImageLoad& load, const LoadedImageOptions& options = {}, rt::Key key = {});

    // Loads without showing: `done` runs on the main thread. For StopLoadingPicture.
    std::int64_t LoadPicture(const ImageLoad& load, kiln::Function<void(const LoadedImage& image)> done = {});
    void StopLoadingPicture(std::int64_t load);
    // What is in the memory for it already.
    std::optional<gfx::ImageBitmap> PictureInMemory(const ImageLoad& load);

    // A store of pictures of its own, apart from the others: what many small ones, or a few large ones, are
    // kept in. Named once, before anything is loaded into it; it stays until the app ends.
    struct PictureStore {
        std::int64_t memoryBytes = 0;       // 0: a part of what the app may have
        bool keepInMemory = true;           // off: only what is still shown is found again
        bool findShown = true;              // what left the memory is found while something still shows it
        std::string folder;                 // empty: one of its own in the app's cache folder
        std::int64_t diskBytes = 0;         // 0: a part of what is free
    };
    // False when there is one with this name.
    bool KeepPictures(const std::string& store, const PictureStore& options = {});
    // The pictures that are kept: in the memory, and in the app's cache folder.
    struct ImageCacheSizes { std::int64_t memoryBytes = 0, maxMemoryBytes = 0, diskBytes = 0, maxDiskBytes = 0; };
    ImageCacheSizes CurrentImageCacheSizes(const std::string& store = {});       // reads the folder
    void SetImageMemoryLimit(std::int64_t bytes, const std::string& store = {});
    // How much of its limit the memory keeps while the app is not on screen: 0 to 1, all of it unless set.
    void SetImageMemoryShareInBackground(float share, const std::string& store = {});
    void ClearImageMemory(const std::string& store = {});
    void ClearImageDisk(const std::string& store = {});
    bool ForgetImage(const std::string& memoryKey, const std::string& diskKey = {}, const std::string& store = {});     // empty: not there

}
