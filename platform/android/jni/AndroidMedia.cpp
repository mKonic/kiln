// media::Player's engine on Android: an extractor and an AMediaCodec decoder per track, sound
// through AAudio, on a playback thread that works every 10 ms while it plays (ExoPlayer's
// doSomeWork loop). Video frames are released against the audio clock, or a standalone clock
// without sound (StandaloneMediaClock), as DecideFrameRelease says. HLS and DASH come from
// media::stream's loaders: each track reads their pieces (runs of one rendition's segments)
// through an extractor per piece, switching renditions at segment boundaries.
#include "AndroidMedia.h"
#include "kiln/PlatformPart.h"
#include "AndroidDrmSession.h"
#include "AndroidTsCaptions.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/LivePlaybackSpeedControl.h"
#include "kiln/media/Player.h"
#include "kiln/media/Ttml.h"
#include "kiln/media/Tx3g.h"
#include "kiln/media/internal/DrmKeepalive.h"
#include "kiln/media/internal/DrmRenewalInbox.h"
#include "kiln/media/rtsp/RtspSession.h"
#include "kiln/media/Webvtt.h"
#include "kiln/media/stream/SegmentProbe.h"
#include "kiln/media/stream/AdaptiveSource.h"
#include "kiln/media/stream/Streaming.h"
#include "kiln/media/stream/CeaTrackBuffer.h"
#include "kiln/media/stream/HttpCachedSource.h"
#include "kiln/media/stream/CeaTransport.h"
#include "kiln/media/stream/MatroskaText.h"
#include "kiln/media/stream/Mp4CaptionReader.h"
#include "kiln/media/stream/Mp4Text.h"
#include "kiln/media/stream/RemoteMatroskaText.h"
#include "kiln/media/stream/RemoteMp4Captions.h"
#include "kiln/media/stream/BandwidthMeter.h"
#include "kiln/media/stream/SegmentStream.h"
#include "kiln/media/stream/TsCaptionServices.h"
#include "kiln/net/Http.h"
#include "kiln/runtime/TaskDispatchers.h"
#include "kiln/ui/ContentResolver.h"

#include <aaudio/AAudio.h>
#include "kiln/media/Sonic.h"
#include "kiln/media/TrackSelection.h"
#include "kiln/ui/Configuration.h"
#include <android/log.h>
#include <dlfcn.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace kiln::android {
    class ProtectedVideoViewBridge {
    public:
        static void Install() {
            auto* env = jvm::Env();
            const JNINativeMethod method{ "nativeSurface", "(JLandroid/view/Surface;)Z", reinterpret_cast<void*>(&Surface) };
            jvm::detail::RegisterNatives(env, Class(), &method, 1);
        }
        static std::string SecureDecoder(const std::string& mime, AMediaFormat* format) {
            try {
                auto* env = jvm::Env();
                static const auto method = jvm::detail::StaticMethod(env, Class(), "secureDecoder", "(Ljava/lang/String;III)Ljava/lang/String;");
                const auto type = jvm::ToJava(env, mime);
                std::int32_t width = 0, height = 0, profile = 0;
                AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &width);
                AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &height);
                AMediaFormat_getInt32(format, "profile", &profile);
                const jvm::Local<jstring> name(static_cast<jstring>(env->CallStaticObjectMethod(Class(), method, type.get(), width, height, profile)), env);
                jvm::Check(env);
                return name ? jvm::ToString(env, name.get()) : std::string{};
            } catch (const std::exception&) { return {}; }
        }
    private:
        static jclass Class() {
            static const auto cls = jvm::FindClass("dev/kiln/KilnProtectedVideoView");
            return cls.get();
        }
        static jboolean JNICALL Surface(JNIEnv* env, jclass, jlong token, jobject surface) {
            if (!surface) return media::detail::DeliverProtectedVideoWindow(std::uint64_t(token), std::nullopt);
            auto* window = ANativeWindow_fromSurface(env, surface);
            if (!window) return JNI_FALSE;
            return media::detail::DeliverProtectedVideoWindow(std::uint64_t(token),
                media::detail::ProtectedVideoWindow(std::shared_ptr<void>(window, [](void* w) { ANativeWindow_release(static_cast<ANativeWindow*>(w)); })));
        }
    };

    namespace {
        std::int64_t NowNs() {
            timespec ts{};
            clock_gettime(CLOCK_MONOTONIC, &ts);
            return std::int64_t(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
        }
        std::int64_t NowUs() { return NowNs() / 1000; }

        // Where the bytes come from: a file descriptor range, a URL, or memory.
        struct Source {
            int fd = -1;
            off64_t offset = 0, length = 0;
            std::string url;
            std::shared_ptr<std::vector<std::uint8_t>> bytes;
            std::vector<std::uint64_t> captionBoxTypes; // separate c608 tracks read by kiln
            // Encrypted WebM tracks, which the platform's extractor takes for clear ones: kiln reads
            // what is in front of their frames.
            std::vector<media::stream::MatroskaProtectedTrack> webmProtected;
            // What is at `url`, for all that read it.
            std::shared_ptr<media::stream::HttpCachedSource> web;
            // The extractors that read through kiln, by their data source. They read on Binder threads.
            struct Reader {
                Source* source;
                std::atomic<std::uint64_t> at{ 0 };   // after what it read last
            };
            std::map<AMediaDataSource*, std::unique_ptr<Reader>> readers;
            ~Source() { if (fd >= 0) close(fd); }
        };

        std::uint64_t LocalSourceSize(const Source& source) {
            if (source.bytes) return source.bytes->size();
            return source.fd >= 0 && source.length > 0 ? std::uint64_t(source.length) : 0;
        }
        std::size_t ReadLocalSource(const Source& source, std::uint64_t position, void* buffer, std::size_t size) {
            const auto end = LocalSourceSize(source);
            if (!size || position >= end) return 0;
            const auto count = std::size_t(std::min<std::uint64_t>(size, end - position));
            if (source.bytes) {
                std::memcpy(buffer, source.bytes->data() + position, count);
                return count;
            }
            if (source.offset < 0 || position > std::uint64_t(INT64_MAX - source.offset)) return 0;
            ssize_t n;
            do { n = pread64(source.fd, buffer, count, source.offset + off64_t(position)); }
            while (n < 0 && errno == EINTR);
            return n > 0 ? std::size_t(n) : 0;
        }

        ssize_t ReadMemory(void* user, off64_t offset, void* buffer, size_t size) {
            auto* bytes = static_cast<std::vector<std::uint8_t>*>(user);
            if (offset < 0) return -1;
            if (std::uint64_t(offset) >= bytes->size()) return 0;
            size_t n = std::min(size, bytes->size() - std::size_t(offset));
            std::memcpy(buffer, bytes->data() + offset, n);
            return ssize_t(n);
        }
        ssize_t MemorySize(void* user) { return ssize_t(static_cast<std::vector<std::uint8_t>*>(user)->size()); }
        // AOSP's MP4 extractor can reject the movie on an unsupported c608 sample
        // entry. Its A/V reader sees those caption-only tracks as padding. The
        // original file, track sample offsets, and A/V data are unchanged.
        ssize_t ReadCaptionMaskedAv(void* user, off64_t offset, void* buffer, size_t size) {
            auto& reader = *static_cast<Source::Reader*>(user);
            auto& source = *reader.source;
            if (!size) return 0;
            if (offset < 0) return -1;
            const auto start = std::uint64_t(offset);
            // Binder's CallbackDataSource retains a short final read when the next
            // read returns zero. Returning -1 discards that read as an I/O error.
            const auto length = source.web ? source.web->Length() : std::optional(LocalSourceSize(source));
            if (length && start >= *length) return 0;
            std::size_t n = 0;
            if (source.web) {
                auto out = std::span(static_cast<std::uint8_t*>(buffer), length ? std::size_t(std::min<std::uint64_t>(size, *length - start)) : size);
                try {
                    while (n < out.size()) {
                        const auto got = source.web->ReadAt(start + n, out.subspan(n));
                        if (!got) {
                            if (source.web->LastError() != media::stream::HttpCachedSource::Error::None) return -1;
                            break; // a response of unknown length ended
                        }
                        n += got;
                    }
                } catch (const std::exception&) { return -1; }
            } else {
                n = ReadLocalSource(source, start, buffer, size);
                if (!n) return -1;
            }
            const auto end = start + n;
            reader.at = end;
            const auto mask = [&](std::uint64_t at, const auto& with, std::size_t length) {
                const auto from = std::max<std::uint64_t>(start, at), to = std::min<std::uint64_t>(end, at + length);
                if (from < to) std::memcpy(static_cast<char*>(buffer) + (from - start), std::data(with) + (from - at), to - from);
            };
            for (auto type : source.captionBoxTypes) mask(type, "free", 4);
            for (const auto& track : source.webmProtected) mask(track.encodingsOffset, media::stream::kMatroskaMaskedEncodings, 2);
            return ssize_t(n);
        }
        ssize_t CaptionMaskedAvSize(void* user) {
            const auto& source = *static_cast<const Source::Reader*>(user)->source;
            if (!source.web) return ssize_t(LocalSourceSize(source));
            const auto length = source.web->Length();
            return length ? ssize_t(*length) : -1;
        }
        bool OpenRemoteMp4Av(Source& source) {
            try {
                const auto& reader = source.web;
                const auto length = reader->Length();
                auto boxes = media::stream::ReadMp4CaptionBoxTypes(length.value_or(UINT64_MAX), [&](auto at, void* dest, auto bytes) {
                    return reader->ReadAt(at, std::span(static_cast<std::uint8_t*>(dest), bytes));
                });
                if (boxes.empty()) return false;
                source.captionBoxTypes = std::move(boxes);
                return true;
            } catch (const std::exception&) { return false; }
        }
        // Finds the encrypted tracks of a WebM file and has them read as ones that are not.
        void OpenProtectedWebm(Source& source) {
            try {
                const auto& reader = source.web;
                const auto length = reader ? reader->Length() : std::optional(LocalSourceSize(source));
                std::vector<std::uint8_t> header;
                for (const std::size_t limit : { std::size_t(16) << 10, std::size_t(256) << 10, std::size_t(4) << 20 }) {
                    const auto wanted = std::size_t(std::min<std::uint64_t>(limit, length.value_or(limit)));
                    std::size_t have = header.size();
                    header.resize(wanted);
                    while (have < wanted) {
                        const auto n = reader ? reader->ReadAt(have, std::span(header).subspan(have)) : ReadLocalSource(source, have, header.data() + have, wanted - have);
                        if (!n) break;
                        have += n;
                    }
                    header.resize(have);
                    if (auto tracks = media::stream::ReadMatroskaProtectedTracks(header)) {
                        if (tracks->empty()) return;
                        source.webmProtected = std::move(*tracks);
                        return;
                    }
                    if (have < limit) return;
                }
            } catch (const std::exception&) {}
        }
        void MemoryClose(void*) {}

        std::unique_ptr<Source> OpenSource(const std::string& uri, std::string& error) {
            auto s = std::make_unique<Source>();
            auto prefixed = [&](const char* p) { return uri.rfind(p, 0) == 0; };
            if (prefixed("http://") || prefixed("https://")) {
                s->url = uri;
                s->web = std::make_shared<media::stream::HttpCachedSource>(net::GetHttpEngine(), uri);
                return s;
            }
            if (prefixed("asset:///") || prefixed("file:///android_asset/")) {
                std::string path = uri.substr(prefixed("asset:///") ? 9 : 22);
                AAssetManager* mgr = AssetManager();
                AAsset* a = mgr ? AAssetManager_open(mgr, path.c_str(), AASSET_MODE_RANDOM) : nullptr;
                if (!a) {
                    error = "no asset " + path;
                    return nullptr;
                }
                off64_t start = 0, length = 0;
                s->fd = AAsset_openFileDescriptor64(a, &start, &length);
                if (s->fd >= 0) {
                    s->offset = start;
                    s->length = length;
                } else {
                    // Compressed in the APK: read it into memory.
                    const auto* data = static_cast<const std::uint8_t*>(AAsset_getBuffer(a));
                    if (data) s->bytes = std::make_shared<std::vector<std::uint8_t>>(data, data + AAsset_getLength64(a));
                }
                AAsset_close(a);
                if (s->fd < 0 && !s->bytes) {
                    error = "cannot read asset " + path;
                    return nullptr;
                }
                return s;
            }
            if (prefixed("content://")) {
                s->fd = ui::GetContentResolver().OpenFileDescriptor(uri, "r");
            } else {
                std::string path = prefixed("file://") ? uri.substr(7) : uri;
                s->fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
            }
            if (s->fd < 0) {
                error = "cannot open " + uri;
                return nullptr;
            }
            struct stat st{};
            fstat(s->fd, &st);
            s->length = st.st_size;
            return s;
        }

        // An extractor's view of a stream piece (AMediaDataSource's user data).
        struct PieceReader {
            std::shared_ptr<media::stream::StreamPiece> piece;
            int reader = 0;
        };
        ssize_t ReadPiece(void* user, off64_t offset, void* buffer, size_t size) {
            auto* r = static_cast<PieceReader*>(user);
            return ssize_t(r->piece->ReadAt(r->reader, offset, static_cast<std::uint8_t*>(buffer), size));
        }
        ssize_t PieceSize(void* user) {
            const std::int64_t size = static_cast<PieceReader*>(user)->piece->Size();
            return size < 0 ? -1 : ssize_t(size);
        }
        void PieceClose(void*) {}

        const media::stream::SchemeData* FindDrmScheme(const media::stream::DrmInitData& init, const media::stream::Uuid& uuid) {
            using namespace media::stream;
            const SchemeData* fallback = nullptr;
            for (const auto& scheme : init.schemeDatas) {
                if (scheme.uuid != uuid && scheme.uuid != kUuidNil && !(uuid == kClearkeyUuid && scheme.uuid == kCommonPsshUuid)) continue;
                if (scheme.HasData()) return &scheme;
                if (!fallback) fallback = &scheme;
            }
            return fallback;
        }

        // RendererCapabilities' format support from the platform's decoders
        // (KilnMedia.decoderSupport): 2 handled (with media::kDecoderHardwareAccelerated when the
        // decoder is), 1 the type but not these properties, 0 no decoder. Unknown types count as
        // handled (the decoder decides). Level(): the support without the flag. Protected content
        // has no DRM session to decrypt it (DrmSessionManager.DRM_UNSUPPORTED:
        // FORMAT_UNSUPPORTED_DRM).
        int DecoderSupport(const media::Format& f, const media::MediaItem::DrmConfiguration* drm) {
            if (f.drmInitData && (!drm || !FindDrmScheme(*f.drmInitData, drm->scheme))) return 0;
            if (f.sampleMimeType.empty()) return 2;
            const std::string key = f.sampleMimeType + "|" + f.codecs + "|" + std::to_string(f.width) + "x" + std::to_string(f.height) + "@" +
                                    std::to_string(f.frameRate) + "|" + std::to_string(f.channelCount) + "|" + std::to_string(f.sampleRate);
            static std::mutex mutex;
            static std::map<std::string, int> cache;
            {
                std::lock_guard lock(mutex);
                if (auto it = cache.find(key); it != cache.end()) return it->second;
            }
            int support = 2;
            try {
                JNIEnv* env = jvm::Env();
                static jvm::Global<jclass> media = jvm::FindClass("dev/kiln/KilnMedia");
                static jmethodID method = jvm::detail::StaticMethod(env, media.get(), "decoderSupport", "(Ljava/lang/String;Ljava/lang/String;IIFII)I");
                jvm::Local<jstring> mime = jvm::ToJava(env, f.sampleMimeType);
                jvm::Local<jstring> codecs = jvm::ToJava(env, f.codecs);
                support = env->CallStaticIntMethod(media.get(), method, mime.get(), codecs.get(), jint(f.width), jint(f.height), jfloat(f.frameRate),
                                                   jint(f.channelCount), jint(f.sampleRate));
                if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                    support = 2;
                }
            } catch (const std::exception&) {
                support = 2;
            }
            std::lock_guard lock(mutex);
            cache[key] = support;
            return support;
        }

        int SupportLevel(int support) { return support & 3; }

        // The physical display's mode (TrackSelectionParameters' viewport by default).
        std::optional<std::pair<int, int>> DisplayModeSize() {
            static std::optional<std::pair<int, int>> size;
            static bool asked = false;
            if (asked) return size;
            asked = true;
            try {
                JNIEnv* env = jvm::Env();
                static jvm::Global<jclass> media = jvm::FindClass("dev/kiln/KilnMedia");
                static jmethodID method = jvm::detail::StaticMethod(env, media.get(), "displayModeSize", "()[I");
                jvm::Local<jintArray> array(static_cast<jintArray>(env->CallStaticObjectMethod(media.get(), method)), env);
                if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                    return size;
                }
                jint values[2] = {};
                if (array.get() && env->GetArrayLength(array.get()) == 2) env->GetIntArrayRegion(array.get(), 0, 2, values);
                if (values[0] > 0 && values[1] > 0) size = std::pair{ int(values[0]), int(values[1]) };
            } catch (const std::exception&) {
            }
            return size;
        }

        // DefaultBandwidthMeter.getSingletonInstance: one estimate for every player.
        media::stream::DefaultBandwidthMeter& BandwidthMeter() {
            static std::unique_ptr<media::stream::DefaultBandwidthMeter> meter = media::stream::DefaultBandwidthMeter::Builder().Build();
            return *meter;
        }

        struct FormatDeleter {
            void operator()(AMediaFormat* f) const { AMediaFormat_delete(f); }
        };
        using FormatPtr = std::unique_ptr<AMediaFormat, FormatDeleter>;
        struct CryptoInfoDeleter {
            void operator()(AMediaCodecCryptoInfo* info) const { AMediaCodecCryptoInfo_delete(info); }
        };
        using CryptoInfo = std::unique_ptr<AMediaCodecCryptoInfo, CryptoInfoDeleter>;
        std::optional<media::stream::Uuid> SampleKeyId(AMediaCodecCryptoInfo* info) {
            media::stream::Uuid id{};
            return info && AMediaCodecCryptoInfo_getKey(info, id.data()) == AMEDIA_OK ? std::optional(id) : std::nullopt;
        }


        // The encryption of an MP4 track's samples that AMediaExtractor_getSampleCryptoInfo leaves
        // out: it drops the pattern (cbcs), and hands on the extractor's number for AES-CBC, which
        // is another mode to the codec (MediaCodec's JNI layer translates it, the NDK does not).
        struct SampleCipher {
            bool cbc = false;
            cryptoinfo_pattern_t pattern{};
            explicit SampleCipher(AMediaFormat* format) {
                std::int32_t mode = 0;
                cbc = format && AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_CRYPTO_MODE, &mode) && mode == 2;
                if (!cbc) return;
                AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_CRYPTO_ENCRYPTED_BYTE_BLOCK, &pattern.encryptBlocks);
                AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_CRYPTO_SKIP_BYTE_BLOCK, &pattern.skipBlocks);
            }
        };
        CryptoInfo SampleCrypto(AMediaExtractor* extractor, const SampleCipher& cipher) {
            CryptoInfo info(AMediaExtractor_getSampleCryptoInfo(extractor));
            if (!info || !cipher.cbc) return info;
            std::uint8_t key[16], iv[16];
            const auto n = AMediaCodecCryptoInfo_getNumSubSamples(info.get());
            std::vector<std::size_t> clear(n), encrypted(n);
            if (AMediaCodecCryptoInfo_getKey(info.get(), key) != AMEDIA_OK || AMediaCodecCryptoInfo_getIV(info.get(), iv) != AMEDIA_OK ||
                AMediaCodecCryptoInfo_getClearBytes(info.get(), clear.data()) != AMEDIA_OK ||
                AMediaCodecCryptoInfo_getEncryptedBytes(info.get(), encrypted.data()) != AMEDIA_OK) return nullptr;
            info.reset(AMediaCodecCryptoInfo_new(int(n), key, iv, AMEDIACODECRYPTOINFO_MODE_AES_CBC, clear.data(), encrypted.data()));
            auto pattern = cipher.pattern;
            if (info) AMediaCodecCryptoInfo_setPattern(info.get(), &pattern);
            return info;
        }

        bool ProtectedFormat(AMediaFormat* format) {
            std::int32_t mode = 0;
            return format && AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_CRYPTO_MODE, &mode) && mode != 0;
        }

        CryptoInfo WebmCryptoInfo(const media::stream::MatroskaProtectedTrack& track, media::stream::WebmFrame& frame) {
            auto key = track.keyId;
            return CryptoInfo(AMediaCodecCryptoInfo_new(int(frame.clearSizes.size()), key.data(), frame.iv.data(), AMEDIACODECRYPTOINFO_MODE_AES_CTR,
                                                        frame.clearSizes.data(), frame.encryptedSizes.data()));
        }

        bool EncryptedSample(AMediaExtractor* extractor) {
            const auto flags = AMediaExtractor_getSampleFlags(extractor);
            return flags != UINT32_MAX && (flags & AMEDIAEXTRACTOR_SAMPLE_FLAG_ENCRYPTED); // all bits set at EOF
        }

        // An adaptive stream track's extraction, on a thread of its own (ExoPlayer extracts on its
        // loading thread into sample queues): it reads the stream's pieces in turn, an extractor
        // each, into a short queue the playback thread takes from without waiting. The platform's
        // extractors read ahead of the samples they return, so a read may wait for the next
        // segment; only this thread waits.
        // Where a streamed track's samples come from (an adaptive stream's pieces, an RTSP
        // session's sample queue): its format first, then samples, then the end.
        class SampleSource {
        public:
            struct Item {
                enum class Kind { Format, Sample, End, NoTrack } kind = Kind::Sample;
                FormatPtr format;   // Format: the piece's track format
                std::shared_ptr<const media::stream::DrmInitData> protection;
                std::optional<media::stream::Uuid> firstKey;
                CryptoInfo crypto;
                bool protectedFormat = false;
                std::int64_t minPresentationUs = media::stream::kTimeUnset;
                std::optional<std::pair<int, std::int64_t>> pieceBoundary;   // discontinuity number and piece start
                std::vector<std::uint8_t> data;   // Sample
                std::int64_t timeUs = 0;
                bool encrypted = false;
            };
            virtual ~SampleSource() = default;
            virtual std::optional<Item> Pop() = 0;
            // The first item (the format, or that there is no such track); nullopt until the deadline.
            virtual std::optional<Item> PopFirst(std::int64_t timeoutUs) = 0;
            // Nothing queued, and more is awaited from the network: playback will stall.
            virtual bool Starving() const = 0;
        };

        class TrackReader final : public SampleSource {
        public:
            using Item = SampleSource::Item;

            TrackReader(std::shared_ptr<media::stream::SegmentStream> stream, int reader, bool video)
                : m_Stream(std::move(stream)), m_Reader(reader), m_Video(video), m_Thread([this] { Run(); }) {}
            ~TrackReader() {
                {
                    std::lock_guard lock(m_Mutex);
                    m_Quit = true;
                    if (m_Piece) m_Piece->Cancel();   // a read that waits gives up
                }
                m_Cv.notify_all();
                m_Thread.join();
            }

            std::optional<Item> Pop() override {
                std::optional<Item> item;
                {
                    std::lock_guard lock(m_Mutex);
                    if (m_Queue.empty()) return std::nullopt;
                    item = std::move(m_Queue.front());
                    m_Queue.pop_front();
                    m_QueuedBytes -= item->data.size();
                }
                m_Cv.notify_all();
                return item;
            }
            // The first item (the first piece's format, or that it has no such track); nullopt
            // until the deadline.
            std::optional<Item> PopFirst(std::int64_t timeoutUs) override {
                std::unique_lock lock(m_Mutex);
                m_Cv.wait_for(lock, std::chrono::microseconds(timeoutUs), [this] { return !m_Queue.empty() || m_Finished; });
                lock.unlock();
                return Pop();
            }
            // Nothing queued, and the extractor waits for bytes not loaded yet: playback will stall.
            bool Starving() const override {
                std::lock_guard lock(m_Mutex);
                return m_Queue.empty() && !m_Finished && (!m_Piece || m_Piece->IsWaiting(m_Reader) || !m_Piece->CanOpen());
            }

        private:
            // An extractor on a piece (released in reverse order).
            struct Extraction {
                PieceReader pieceReader;
                AMediaDataSource* dataSource = nullptr;
                AMediaExtractor* extractor = nullptr;
                ~Extraction() {
                    if (extractor) AMediaExtractor_delete(extractor);
                    if (dataSource) AMediaDataSource_delete(dataSource);
                }
            };

            bool Quit() const {
                std::lock_guard lock(m_Mutex);
                return m_Quit;
            }
            // Waits a little; false once told to quit.
            bool Pause() {
                std::unique_lock lock(m_Mutex);
                m_Cv.wait_for(lock, std::chrono::milliseconds(10), [this] { return m_Quit; });
                return !m_Quit;
            }
            void Push(Item item) {
                {
                    std::lock_guard lock(m_Mutex);
                    m_QueuedBytes += item.data.size();
                    m_Queue.push_back(std::move(item));
                }
                m_Cv.notify_all();
            }
            void Finish() {
                {
                    std::lock_guard lock(m_Mutex);
                    m_Finished = true;
                }
                m_Cv.notify_all();
            }
            // Room in the queue: about two seconds of samples, at most 8 MB.
            bool AwaitRoom() {
                std::unique_lock lock(m_Mutex);
                const std::size_t maxItems = m_Video ? 60 : 100;
                m_Cv.wait(lock, [&] { return m_Quit || (m_Queue.size() < maxItems && m_QueuedBytes < (8u << 20)); });
                return !m_Quit;
            }
            void SetPiece(std::shared_ptr<media::stream::StreamPiece> piece) {
                std::lock_guard lock(m_Mutex);
                m_Piece = std::move(piece);
                if (m_Quit && m_Piece) m_Piece->Cancel();
            }

            // The piece's track of this type selected; its format, or none.
            FormatPtr Open(Extraction& e, const std::shared_ptr<media::stream::StreamPiece>& piece) {
                e.pieceReader = PieceReader{ piece, m_Reader };
                e.dataSource = AMediaDataSource_new();
                AMediaDataSource_setUserdata(e.dataSource, &e.pieceReader);
                AMediaDataSource_setReadAt(e.dataSource, &ReadPiece);
                AMediaDataSource_setGetSize(e.dataSource, &PieceSize);
                AMediaDataSource_setClose(e.dataSource, &PieceClose);
                // The TS extractor probes for tracks for two seconds of wall time unless its reads
                // fail at the end of what is loaded; any extractor's sniffing does not count as
                // reading on.
                const bool ts = piece->Container() == media::stream::SegmentContainer::Ts;
                if (ts) piece->SetNonBlocking(m_Reader, true);
                piece->SetOpening(m_Reader, true);
                e.extractor = AMediaExtractor_new();
                const media_status_t r = AMediaExtractor_setDataSourceCustom(e.extractor, e.dataSource);
                piece->SetOpening(m_Reader, false);
                if (ts) piece->SetNonBlocking(m_Reader, false);
                if (r != AMEDIA_OK) {
                    if (!Quit()) __android_log_print(ANDROID_LOG_WARN, "kiln", "media: cannot read a %s piece (%d)", m_Video ? "video" : "audio", int(r));
                    return nullptr;
                }
                const char* prefix = m_Video ? "video/" : "audio/";
                for (size_t i = 0, n = AMediaExtractor_getTrackCount(e.extractor); i < n; ++i) {
                    FormatPtr f(AMediaExtractor_getTrackFormat(e.extractor, i));
                    const char* mime = nullptr;
                    if (AMediaFormat_getString(f.get(), AMEDIAFORMAT_KEY_MIME, &mime) && mime && std::strncmp(mime, prefix, 6) == 0) {
                        AMediaExtractor_selectTrack(e.extractor, i);
                        return f;
                    }
                }
                return nullptr;
            }

            // Waits until the piece's successor is known; false once told to quit.
            bool AwaitEnd(const std::shared_ptr<media::stream::StreamPiece>& piece) {
                while (!piece->Ended())
                    if (!Pause()) return false;
                return true;
            }

            void Run() {
                std::shared_ptr<media::stream::StreamPiece> piece;
                bool first = true;
                while (!Quit()) {
                    if (!piece) piece = m_Stream->FirstPiece();
                    if (!piece || !piece->CanOpen()) {
                        if (!Pause()) break;
                        continue;
                    }
                    SetPiece(piece);
                    Extraction e;
                    FormatPtr format = Open(e, piece);
                    if (!format) {
                        if (first) {
                            Push({ .kind = Item::Kind::NoTrack });
                            break;
                        }
                        // A piece without this track (a gap): on to the next.
                        if (!AwaitEnd(piece)) break;
                        if (piece->IsLast()) {
                            Push({ .kind = Item::Kind::End });
                            break;
                        }
                        piece = piece->Next();
                        continue;
                    }
                    first = false;
                    const bool protectedPiece = piece->Protection() || ProtectedFormat(format.get());
                    // Fragmented MP4 and WebM say of each sample whether it is encrypted, and a
                    // protected track may start with clear ones (a clear lead). Elsewhere an
                    // unmarked sample of a protected track is not known to be clear.
                    const bool samplesMarked = piece->Container() == media::stream::SegmentContainer::Mp4 ||
                                               piece->Container() == media::stream::SegmentContainer::WebM;
                    const media::stream::MatroskaProtectedTrack* webm = nullptr;
                    for (const auto& track : piece->WebmProtectedTracks())
                        if (!webm && track.video == m_Video) webm = &track;
                    const bool firstEncrypted = EncryptedSample(e.extractor);
                    const SampleCipher cipher(format.get());
                    CryptoInfo firstCrypto(firstEncrypted ? AMediaExtractor_getSampleCryptoInfo(e.extractor) : nullptr);
                    Push({ .kind = Item::Kind::Format, .format = std::move(format), .protection = piece->Protection(),
                           .firstKey = webm ? std::optional(webm->keyId) : SampleKeyId(firstCrypto.get()), .protectedFormat = protectedPiece || firstEncrypted || webm,
                           .minPresentationUs = piece->MinPresentationUs(),
                           .pieceBoundary = std::pair(piece->Discontinuity(), piece->StartUs()) });
                    // Known once the piece can open (CanOpen waits for TS and packed audio's).
                    const std::int64_t offsetUs = piece->TimeOffsetUs().value_or(piece->StartUs());
                    for (;;) {
                        if (!AwaitRoom()) break;
                        // The end is no sample track: a time may be negative (MPEG4Extractor shifts by
                        // the edit list, so a gapless track's priming samples come before 0).
                        if (AMediaExtractor_getSampleTrackIndex(e.extractor) < 0) break;
                        const std::int64_t sampleUs = AMediaExtractor_getSampleTime(e.extractor);
                        Item sample;
                        const ssize_t sampleSize = AMediaExtractor_getSampleSize(e.extractor);
                        sample.data.resize(std::size_t(std::max<ssize_t>(sampleSize, 0)));
                        const ssize_t n = AMediaExtractor_readSampleData(e.extractor, sample.data.data(), sample.data.size());
                        if (n < 0) {
                            __android_log_print(ANDROID_LOG_WARN, "kiln", "media: cannot read a %s sample at %lld (size %zd)", m_Video ? "video" : "audio", (long long)sampleUs, sampleSize);
                            break;
                        }
                        sample.data.resize(std::size_t(n));
                        sample.timeUs = sampleUs + offsetUs;
                        sample.minPresentationUs = piece->MinPresentationUs();
                        const bool encrypted = EncryptedSample(e.extractor);
                        sample.encrypted = encrypted || (protectedPiece && !samplesMarked);
                        if (encrypted) sample.crypto = SampleCrypto(e.extractor, cipher);
                        if (webm) {
                            // Malformed: queued without crypto data, which playback reports.
                            auto frame = media::stream::ParseWebmFrame(sample.data);
                            sample.encrypted = !frame || frame->encrypted;
                            if (frame) {
                                if (frame->encrypted) sample.crypto = WebmCryptoInfo(*webm, *frame);
                                sample.data.erase(sample.data.begin(), sample.data.begin() + std::ptrdiff_t(frame->dataOffset));
                            }
                        }
                        Push(std::move(sample));
                        AMediaExtractor_advance(e.extractor);
                    }
                    if (Quit() || !AwaitEnd(piece)) break;
                    if (piece->IsLast()) {
                        Push({ .kind = Item::Kind::End });
                        break;
                    }
                    piece = piece->Next();
                }
                Finish();
            }

            const std::shared_ptr<media::stream::SegmentStream> m_Stream;
            const int m_Reader;
            const bool m_Video;
            mutable std::mutex m_Mutex;
            std::condition_variable m_Cv;
            bool m_Quit = false, m_Finished = false;
            std::deque<Item> m_Queue;
            std::size_t m_QueuedBytes = 0;
            std::shared_ptr<media::stream::StreamPiece> m_Piece;
            std::thread m_Thread;   // last
        };

        // One track: its own extractor (seeked on its own) and decoder.
        // media::Format as MediaCodec takes it (MediaCodecUtil / Format.getMediaFormat): the codec
        // data as csd buffers.
        AMediaFormat* ToMediaFormat(const media::Format& f) {
            AMediaFormat* m = AMediaFormat_new();
            const bool raw = f.sampleMimeType == media::rtsp::kMimeAudioRaw;
            AMediaFormat_setString(m, AMEDIAFORMAT_KEY_MIME, f.sampleMimeType.c_str());
            if (f.width > 0) AMediaFormat_setInt32(m, AMEDIAFORMAT_KEY_WIDTH, f.width);
            if (f.height > 0) AMediaFormat_setInt32(m, AMEDIAFORMAT_KEY_HEIGHT, f.height);
            if (f.sampleRate > 0) AMediaFormat_setInt32(m, AMEDIAFORMAT_KEY_SAMPLE_RATE, f.sampleRate);
            if (f.channelCount > 0) AMediaFormat_setInt32(m, AMEDIAFORMAT_KEY_CHANNEL_COUNT, f.channelCount);
            if (raw) AMediaFormat_setInt32(m, "pcm-encoding", 2);   // 16-bit (the reader converts to it)
            const auto& init = f.initializationData;
            auto setCsd = [&](const char* key, const std::vector<std::uint8_t>& data) { AMediaFormat_setBuffer(m, key, data.data(), data.size()); };
            if (f.sampleMimeType == media::stream::MimeTypes::VIDEO_H265 && !init.empty()) {
                std::vector<std::uint8_t> all;
                for (const auto& d : init) all.insert(all.end(), d.begin(), d.end());
                setCsd("csd-0", all);   // VPS, SPS and PPS together
            } else {
                static const char* kKeys[] = { "csd-0", "csd-1", "csd-2" };
                for (std::size_t i = 0; i < init.size() && i < 3; ++i) setCsd(kKeys[i], init[i]);
            }
            return m;
        }

        // An RTSP track's samples from its session (RtspMediaPeriod's SampleStreamImpl), raw PCM
        // turned into 16-bit little-endian for the output.
        class RtspTrackReader final : public SampleSource {
        public:
            RtspTrackReader(std::shared_ptr<media::rtsp::RtspSession> session, int track) : m_Session(std::move(session)), m_Track(track) {}
            std::optional<Item> Pop() override {
                std::optional<media::rtsp::SampleQueue::Item> next = m_Session->Read(m_Track);
                if (!next) {
                    if (!m_EndGiven && m_Session->IsEnded(m_Track)) {
                        m_EndGiven = true;
                        Item end;
                        end.kind = Item::Kind::End;
                        return end;
                    }
                    return std::nullopt;
                }
                Item item;
                if (next->kind == media::rtsp::SampleQueue::Item::Kind::Format) {
                    item.kind = Item::Kind::Format;
                    m_PcmEncoding = next->format.pcmEncoding;
                    item.format.reset(ToMediaFormat(next->format));
                    return item;
                }
                item.kind = Item::Kind::Sample;
                item.timeUs = next->timeUs;
                item.data = std::move(next->data);
                if (m_PcmEncoding == media::rtsp::kEncodingPcm16BitBigEndian) {
                    for (std::size_t i = 0; i + 1 < item.data.size(); i += 2) std::swap(item.data[i], item.data[i + 1]);
                } else if (m_PcmEncoding == media::rtsp::kEncodingPcm8Bit) {
                    std::vector<std::uint8_t> wide(item.data.size() * 2);
                    for (std::size_t i = 0; i < item.data.size(); ++i) {
                        const std::int16_t v = std::int16_t((int(item.data[i]) - 128) << 8);
                        wide[i * 2] = std::uint8_t(v & 0xff);
                        wide[i * 2 + 1] = std::uint8_t((v >> 8) & 0xff);
                    }
                    item.data = std::move(wide);
                }
                return item;
            }
            std::optional<Item> PopFirst(std::int64_t timeoutUs) override {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(timeoutUs);
                for (;;) {
                    if (auto item = Pop()) return item;
                    if (m_Session->Error() || std::chrono::steady_clock::now() > deadline) return std::nullopt;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            bool Starving() const override { return !m_Session->HasSamples(m_Track) && !m_Session->IsEnded(m_Track); }

        private:
            std::shared_ptr<media::rtsp::RtspSession> m_Session;
            int m_Track;
            int m_PcmEncoding = -1;
            bool m_EndGiven = false;
        };

        struct DrmRequestInfo {
            std::vector<std::uint8_t> init;
            std::string manifestLicense, containerMime;
            bool operator==(const DrmRequestInfo&) const = default;
        };

        struct TrackDrmSession {
            std::unique_ptr<AndroidDrmSession> session;
            DrmRequestInfo request;
            media::detail::DrmKeepaliveIdentity identity;
            std::weak_ptr<media::detail::DrmRenewalInbox> inbox;
            std::uint64_t epoch = 0;
            ~TrackDrmSession() {
                if (auto owner = inbox.lock()) {
                    std::shared_ptr<net::HttpCall> transfer;
                    {
                        std::lock_guard lock(owner->mutex);
                        transfer = owner->ResetSessionLocked(epoch, true);
                    }
                    if (transfer) transfer->Cancel();
                    owner->changed.notify_all();
                }
            }
        };

        struct Track {
            int index = -1;
            std::string mime;
            AMediaExtractor* extractor = nullptr;
            AMediaDataSource* dataSource = nullptr;
            AMediaFormat* format = nullptr;
            AMediaCodec* codec = nullptr;
            bool inputDone = false, outputDone = false, codecHasOutputFormat = false;
            std::int64_t seekTargetUs = 0;   // frames before it are decoded, not shown or played

            // An adaptive stream's track: its samples come from a reader thread.
            std::shared_ptr<media::stream::SegmentStream> stream;
            int reader = 0;
            bool video = false;
            std::unique_ptr<SampleSource> sampleReader;
            // A streamed track (an adaptive stream's or an RTSP session's): its reader, and how
            // to make a new one after a seek.
            bool streamed = false;
            std::function<std::unique_ptr<SampleSource>()> makeReader;
            bool drmProtected = false;
            bool secureDecoderRequired = false;
            // A web file's: it waits for more to arrive, and what it has goes up to there.
            bool starved = false;
            std::int64_t fedUs = 0;
            // The extractor takes several samples from the file at once. How many, and in how many
            // bytes, is as it was the last time; at first what NuMediaExtractor takes of a sound, for it
            // has those by then.
            struct Fetch {
                std::uint64_t at = 0, bytes = 32 << 10;
                int samples = 64, taken = 0;
            } fetch;
            std::shared_ptr<TrackDrmSession> drmSession; // Retained until after the codec drains and releases its crypto binding.
            std::shared_ptr<const media::stream::DrmInitData> streamProtection;
            std::optional<media::stream::Uuid> firstStreamKey;
            std::optional<DrmRequestInfo> rotatedKeyRequest;
            bool protectedStreamFormat = false;
            // A single file's extractor marks this track's encrypted samples, so the others are clear.
            bool samplesMarked = false;
            // A single WebM file's encrypted track.
            std::optional<media::stream::MatroskaProtectedTrack> webm;
            std::vector<std::size_t> clearSizes, encryptedSizes; // reused for validated subsamples
            std::optional<TrackReader::Item> pending;   // taken from the reader, waiting for an input buffer
            bool fed = false;                            // samples went to a decoder since the start or a seek
            // A new rendition: its codec-specific data goes in before its samples, or the decoder
            // drains and starts again with its format.
            std::vector<std::vector<std::uint8_t>> pendingConfig;
            AMediaFormat* reinitFormat = nullptr;
            struct ProtectionChange {
                bool protectedFormat = false;
                std::shared_ptr<const media::stream::DrmInitData> init;
                std::optional<media::stream::Uuid> firstKey;
                std::int64_t firstPresentationUs = media::stream::kTimeUnset;
            };
            std::optional<ProtectionChange> reinitProtection;

            void ReleaseCodec() {
                codecHasOutputFormat = false;
                if (codec) {
                    AMediaCodec_stop(codec);
                    AMediaCodec_delete(codec);
                    codec = nullptr;
                }
            }
            ~Track() {
                sampleReader.reset();
                ReleaseCodec();
                if (format) AMediaFormat_delete(format);
                if (reinitFormat) AMediaFormat_delete(reinitFormat);
                if (extractor) AMediaExtractor_delete(extractor);
                if (dataSource) AMediaDataSource_delete(dataSource);
            }
        };

        AMediaExtractor* NewExtractor(Source& s, AMediaDataSource** dataSource) {
            AMediaExtractor* ex = AMediaExtractor_new();
            media_status_t r;
            if (s.web || !s.captionBoxTypes.empty() || !s.webmProtected.empty()) {
                *dataSource = AMediaDataSource_new();
                auto& reader = s.readers[*dataSource];
                reader.reset(new Source::Reader{ &s });
                AMediaDataSource_setUserdata(*dataSource, reader.get());
                AMediaDataSource_setReadAt(*dataSource, &ReadCaptionMaskedAv);
                AMediaDataSource_setGetSize(*dataSource, &CaptionMaskedAvSize);
                AMediaDataSource_setClose(*dataSource, &MemoryClose);
                r = AMediaExtractor_setDataSourceCustom(ex, *dataSource);
            } else if (s.bytes) {
                *dataSource = AMediaDataSource_new();
                AMediaDataSource_setUserdata(*dataSource, s.bytes.get());
                AMediaDataSource_setReadAt(*dataSource, &ReadMemory);
                AMediaDataSource_setGetSize(*dataSource, &MemorySize);
                AMediaDataSource_setClose(*dataSource, &MemoryClose);
                r = AMediaExtractor_setDataSourceCustom(ex, *dataSource);
            } else {
                r = AMediaExtractor_setDataSourceFd(ex, s.fd, s.offset, s.length);
            }
            if (r != AMEDIA_OK) {
                AMediaExtractor_delete(ex);
                return nullptr;
            }
            return ex;
        }

        class Engine final : public media::PlayerEngine {
        public:
            Engine() : m_Thread([this] { Run(); }) {}
            ~Engine() override {
                AskToQuit();
                m_Thread.join();
            }
            bool Quit() override {
                AskToQuit();
                std::unique_lock lock(m_Mutex);
                return m_Cv.wait_for(lock, std::chrono::milliseconds(500), [this] { return m_Stopped; });   // ExoPlayer.DEFAULT_RELEASE_TIMEOUT_MS
            }
            void AskToQuit() {
                std::shared_ptr<net::HttpCall> drm, renewal;
                std::shared_ptr<media::stream::HttpCachedSource> web;
                {
                    std::lock_guard lock(m_Mutex);
                    m_Quit = true;
                    web = m_Web.lock();
                    drm = m_DrmHttp;
                    renewal = m_DrmWake->CallLocked();
                }
                if (web) web->Cancel();
                if (drm) drm->Cancel();
                if (renewal) renewal->Cancel();
                m_Cv.notify_all();
            }

            void Load(media::EngineLoad load) override {
                std::shared_ptr<net::HttpCall> drm, renewal;
                std::shared_ptr<media::stream::HttpCachedSource> web;
                Command([&] {
                    web = m_Web.lock();
                    drm = m_DrmHttp;
                    renewal = m_DrmWake->CallLocked();
                    m_Load = std::move(load);
                    m_UriChanged = true;
                });
                if (web) web->Cancel();
                if (drm) drm->Cancel();
                if (renewal) renewal->Cancel();
            }
            void SetPlayWhenReady(bool play) override { Command([&] { m_PlayWhenReady = play; }); }
            void SeekTo(std::int64_t ms) override { Command([&] { m_SeekUs = ms == media::kTimeUnset ? kDefaultPositionUs : ms * 1000; }); }
            void SetRepeat(bool repeat) override { Command([&] { m_RepeatWanted = repeat; }); }
            void SetVolume(float v) override { Command([&] { m_VolumeWanted = v; }); }
            void SetPlaybackParameters(media::PlaybackParameters p) override { Command([&] { m_ParamsWanted = p; }); }
            void SetTrackSelectionParameters(media::TrackSelectionParameters p) override {
                Command([&] {
                    m_TrackSelectionWanted = std::move(p);
                    m_TrackSelectionChanged = true;
                });
            }
            void SetTextTrack(std::string groupId, int track, std::uint64_t selection) override {
                Command([&] { m_TextWanted = TextSelection{ std::move(groupId), track, selection }; });
            }
            // AAudio's usage and content type have AudioAttributes' values; used when the stream
            // next opens.
            void SetAudioAttributes(media::AudioAttributes a) override {
                m_Usage = int(a.usage);
                m_ContentType = int(a.contentType);
                m_CapturePolicy = a.allowedCapturePolicy;
                m_Spatialization = a.spatializationBehavior;
            }
            void SetSurface(ui::PlatformSurface surface) override {
                auto* w = static_cast<ANativeWindow*>(surface.nativeWindow);
                if (w) ANativeWindow_acquire(w);
                SetOutput({ w ? std::shared_ptr<ANativeWindow>(w, ANativeWindow_release) : nullptr, false }, !w);
            }
            void SetProtectedSurface(std::optional<media::detail::ProtectedVideoWindow> surface) override {
                // Retain the old secure window on the playback thread through codec teardown.
                // Android's view callback does not wait on a network or DRM operation.
                SetOutput({ surface ? std::static_pointer_cast<ANativeWindow>(surface->Owner()) : nullptr, bool(surface) }, false);
            }

        private:
            struct VideoOutput {
                std::shared_ptr<ANativeWindow> window;
                bool protectedWindow = false;
                media::detail::VideoOutputKind Kind() const {
                    using Kind = media::detail::VideoOutputKind;
                    return !window ? Kind::None : protectedWindow ? Kind::Protected : Kind::Ordinary;
                }
            };
            void SetOutput(VideoOutput output, bool waitForRetirement) {
                std::unique_lock lock(m_Mutex);
                m_Output = std::move(output);
                const auto generation = ++m_SurfaceGeneration;
                m_Cv.notify_all();
                // An ordinary surface owner can release its BufferQueue after returning.
                // While an item opens there is no decoder to use it. ExoPlayer.DEFAULT_DETACH_SURFACE_TIMEOUT_MS.
                if (waitForRetirement)
                    m_Cv.wait_for(lock, std::chrono::seconds(2), [&] { return m_AppliedSurface >= generation || m_Opening || m_Quit; });
            }

            using DrmWake = media::detail::DrmRenewalInbox;
            struct IdleDrmSession {
                media::detail::DrmKeepaliveIdentity identity;
                std::optional<DrmRequestInfo> rotated;
                media::detail::DrmKeepaliveClock::time_point until;
            };
            struct DrmRenewal {
                std::uint64_t epoch = 0;
                std::deque<DrmRequestInfo> requests;
                bool offline = false;
                bool provisioning = false;
                bool triedProvisioning = false;
            };

            // An adaptive stream's groups and tracks that play.
            struct StreamSelection {
                int videoGroup = -1, audioGroup = -1;   // audioGroup == videoGroup: muxed
                std::vector<int> videoTracks, audioTracks;
                bool renderVideo = false;             // the group may supply only embedded tracks
                bool readVideoForCaptions = false;
                bool operator==(const StreamSelection&) const = default;
            };

            template<typename F>
            void Command(F&& f) {
                {
                    std::lock_guard lock(m_Mutex);
                    f();
                }
                m_Cv.notify_all();
            }

            // --- the playback thread ---------------------------------------------------------
            void Run() {
                // Attached to the JVM: an extractor on a URL makes its HTTP service through JNI
                // (NdkMediaDataSource refuses an unattached thread), and the decoder checks call Java.
                jvm::Env();
                for (;;) {
                    std::unique_lock lock(m_Mutex);
                    // A stream that buffers or loads keeps working too (its buffer decides when to play,
                    // and its buffered position moves while paused).
                    bool busy = m_Prepared && (m_Playing || !m_FirstFrameRendered || NeedsDecoding() || StreamsBusy());
                    const auto commandPending = [this] {
                        return m_Quit || m_UriChanged || m_SeekUs || m_PlayWhenReady != m_PlayingWanted || m_AppliedSurface != m_SurfaceGeneration ||
                               m_RepeatWanted != m_Repeat || m_VolumeWanted != m_Volume || m_ParamsWanted != m_Params || m_TrackSelectionChanged ||
                               m_TextWanted.has_value() || m_DrmWake->PendingLocked();
                    };
                    if (busy) {
                        if (!m_DrmWake->PendingLocked()) m_Cv.wait_for(lock, std::chrono::milliseconds(10));
                    } else if (const auto until = DrmExpiry()) m_Cv.wait_until(lock, *until, commandPending);
                    else m_Cv.wait(lock, commandPending);
                    if (m_Quit) break;
                    auto renewalReply = m_DrmWake->TakeReplyLocked();
                    const auto keyRequired = m_DrmWake->TakeRequestLocked();
                    // Take the commands.
                    std::optional<media::EngineLoad> load;
                    if (m_UriChanged) { load = m_Load; m_UriChanged = false; }
                    std::optional<std::int64_t> seek = std::exchange(m_SeekUs, std::nullopt);
                    bool play = m_PlayWhenReady;
                    m_Repeat = m_RepeatWanted;
                    m_Volume = m_VolumeWanted;
                    const bool parametersChanged = m_ParamsWanted != m_Params;
                    const media::PlaybackParameters parameters = m_ParamsWanted;
                    std::optional<media::TrackSelectionParameters> trackSelection;
                    if (m_TrackSelectionChanged) trackSelection = m_TrackSelectionWanted;
                    m_TrackSelectionChanged = false;
                    auto text = std::exchange(m_TextWanted, std::nullopt);
                    const bool surfaceChanged = m_AppliedSurface != m_SurfaceGeneration;
                    const std::uint64_t generation = m_SurfaceGeneration;
                    auto output = surfaceChanged ? m_Output : VideoOutput{};
                    lock.unlock();

                    const auto now = media::detail::DrmKeepaliveClock::now();
                    m_TrackDrmKeepalive.Expire(now);
                    if (m_IdleDrm && now >= m_IdleDrm->until) ReleaseIdleDrm();
                    if (load) {
                        m_LoadId = load->loadId;
                        // -1: the default position.
                        m_StartUs = load->startPositionMs == media::kTimeUnset ? -1 : std::max<std::int64_t>(load->startPositionMs, 0) * 1000;
                        m_LiveItemConfiguration = load->liveConfiguration;
                        m_EndUs = load->endPositionMs == media::kTimeEndOfSource ? -1 : load->endPositionMs * 1000;
                        m_StartClipUs = std::max<std::int64_t>(load->clipStartMs, 0) * 1000;
                        // From the item's start (a clipped start, or where playback resumes).
                        m_Uri = load->uri;
                        m_MimeType = load->mimeType;
                        m_DrmOptions = std::move(load->drmConfiguration);
                        m_TextGroup.clear();   // the player chooses the new item's text track
                        m_TextTrack = -1;
                        m_TrackSelection = load->trackSelection;
                        // When the item and its output arrive together, do not try the previous
                        // item's window. Open releases the old codec before this lease goes away.
                        VideoOutput previous;
                        if (surfaceChanged) previous = std::exchange(m_LastOutput, std::move(output));
                        Open(load->uri, m_StartUs);
                        std::lock_guard l(m_Mutex);
                        m_Opening = false;
                    }
                    if (surfaceChanged) {
                        if (!load) ApplySurface(std::move(output));
                        {
                            std::lock_guard l(m_Mutex);
                            m_AppliedSurface = std::max(m_AppliedSurface, generation);   // opening may have taken a newer one
                        }
                        m_Cv.notify_all();
                    }
                    // Positions from the player are in the window (an adaptive stream's moves).
                    if (seek && m_Prepared) {
                        if (*seek == kDefaultPositionUs) SeekToDefaultPosition();
                        else SeekWithLiveOverride(m_WindowStartUs + std::min(*seek, m_DurationUs > 0 ? m_DurationUs - m_WindowStartUs : *seek));
                    }
                    if (parametersChanged) ApplyParameters(parameters);
                    if (trackSelection) ApplyTrackSelection(std::move(*trackSelection));
                    if (text) ApplyTextTrack(std::move(text->group), text->track, text->generation);
                    if (renewalReply) FinishRenewal(std::move(*renewalReply));
                    if (keyRequired) StartRenewal(keyRequired);
                    m_PlayingWanted = play;
                    if (m_Prepared) {
                        SetPlaying(play && m_State.state != media::PlaybackState::Ended);
                        DoSomeWork();
                    }
                    Report();
                }
                Close();
                m_LastOutput = {};
                Command([this] { m_Stopped = true; });
            }

            bool NeedsDecoding() const {
                return (m_Video && !m_Video->outputDone && m_Video->codec && !m_FirstFrameRendered)
                    || (m_Audio && !m_AudioReady);
            }

            void Fail(const std::string& message, int code = media::PlaybackException::Unspecified) {
                __android_log_print(ANDROID_LOG_ERROR, "kiln", "media: %s", message.c_str());
                Close();
                m_State = {};
                m_ReportedVideoSize = {};
                m_RenderedFirstFrame = false;
                m_State.error = message;
                m_State.playerError = media::PlaybackException{ .errorCode = code, .message = message,
                                                                .timestampMs = NowUs() / 1000 };
                m_State.playWhenReady = m_PlayingWanted;
            }

            // The web file cannot be read.
            void FailWeb() {
                using Error = media::stream::HttpCachedSource::Error;
                const auto error = m_Source->web->LastError();
                const int status = m_Source->web->LastStatus();
                Fail(error == Error::Status ? "the server answered " + std::to_string(status) + " for " + m_Source->url : "cannot load " + m_Source->url,
                     error == Error::Status      ? media::PlaybackException::IoBadHttpStatus
                     : error == Error::Cleartext ? media::PlaybackException::IoCleartextNotPermitted
                     : error == Error::Permission ? media::PlaybackException::IoNoPermission
                                                 : media::PlaybackException::IoNetworkConnectionFailed);
            }

            void ProtectionError() {
                Fail("The media contains encrypted samples and no DRM session is available.", media::PlaybackException::DrmSchemeUnsupported);
            }

            void Close() {
                CancelRenewal(true);
                m_IdleDrm.reset();
                m_InitialDrmRequest = {};
                CloseAudio();
                m_Video.reset();
                m_Audio.reset();
                m_TrackDrmKeepalive.Clear();
                m_DrmSession.reset();  // release the crypto binding after both decoders
                m_EmbeddedText.reset();
                m_EmbeddedTextParser.reset();
                m_InbandCaptions.reset();
                m_InbandFormats.clear();
                m_StreamMp4Captions.reset();
                m_StreamMp4Formats.clear();
                m_StreamMp4Piece.reset();
                m_StreamMp4Track = -1;
                m_RemoteTsCaptions.reset();
                m_ProgressiveCaptionInput.reset();
                m_ProgressiveCaptionVideo = -1;
                m_ProgressiveCaptionNextUs = media::kTimeUnset;
                m_ProgressiveCaptionPreroll = false;
                m_InbandTrack = -1;
                m_InbandDiscontinuity.reset();
                m_Mp4CaptionPlayback.reset();
                m_Mp4Captions.clear();
                m_RemoteMp4Captions.reset();
                m_RemoteMp4Formats.clear();
                m_RemoteMp4Track.reset();
                m_MatroskaText.reset();
                m_RemoteMatroskaText.reset();
                m_RemoteMatroskaTracks.clear();
                m_MatroskaTrack = 0;
                m_MatroskaTextBusy = false;
                m_Rtsp.reset();   // TEARDOWN, the loaders stop
                m_Source.reset();
                m_VideoStream.reset();
                m_AudioStream.reset();
                m_TextStream.reset();
                m_TextPiece.reset();
                m_Adaptive.reset();
                m_WindowStartUs = 0;
                m_LiveWindow = {};
                m_LiveSpeedControl = media::LivePlaybackSpeedControl();
                m_LiveSpeed = 1.f;
                m_SpeedAfterDrain.reset();
                m_SpeedDrained = false;
                m_Rebuffering = false;
                m_Prepared = false;
                m_Playing = false;
                m_PendingVideo = -1;
            }

            // Reading starts at startUs: the extractors seek before the decoders see any input (a
            // flush straight after start loses a decoder's output on some codecs).
            void Open(const std::string& uri, std::int64_t startUs) {
                Close();
                Command([this] { m_Opening = true; });
                m_State = {};
                m_State.playWhenReady = m_PlayingWanted;
                if (uri.empty()) return;
                if (IsRtsp(uri)) return OpenRtsp(uri, startUs);
                if (media::stream::AdaptiveSource::InferProtocol(uri, m_MimeType)) return OpenAdaptive(uri, startUs);
                std::string error;
                m_Source = OpenSource(uri, error);
                if (!m_Source)
                    return Fail(error, uri.starts_with("http") ? media::PlaybackException::IoNetworkConnectionFailed
                                                              : media::PlaybackException::IoFileNotFound);
                if (m_Source->web) {
                    {
                        std::lock_guard lock(m_Mutex);
                        if (m_Quit || m_UriChanged) return Close();
                        m_Web = m_Source->web;
                    }
                    if (!m_Source->web->Open()) {
                        {
                            std::lock_guard lock(m_Mutex);
                            if (m_Quit || m_UriChanged) return Close();
                        }
                        return FailWeb();
                    }
                }
                OpenLocalTextTracks();
                AMediaDataSource* probeSource = nullptr;
                AMediaExtractor* probe = NewExtractor(*m_Source, &probeSource);
                // When AOSP cannot open the movie, try masking only validated caption-only track boxes.
                if (!m_Source->url.empty() && (!probe || !AMediaExtractor_getTrackCount(probe)) && OpenRemoteMp4Av(*m_Source)) {
                    if (probe) AMediaExtractor_delete(probe);
                    if (probeSource) AMediaDataSource_delete(probeSource);
                    probeSource = nullptr;
                    probe = NewExtractor(*m_Source, &probeSource);
                }
                bool moved = false;
                // The extractor flags every frame of an encrypted WebM track, the clear ones too.
                if (FormatPtr container(probe ? AMediaExtractor_getFileFormat(probe) : nullptr); container) {
                    const char* mime = nullptr;
                    AMediaFormat_getString(container.get(), AMEDIAFORMAT_KEY_MIME, &mime);
                    const std::string_view type(mime ? mime : "");
                    if (type.find("matroska") != std::string_view::npos || type.ends_with("/webm")) {
                        moved = true;
                        bool encrypted = false;
                        for (size_t i = 0, n = AMediaExtractor_getTrackCount(probe); i < n && !encrypted; ++i) {
                            if (AMediaExtractor_selectTrack(probe, i) != AMEDIA_OK) continue;
                            encrypted = EncryptedSample(probe);
                            AMediaExtractor_unselectTrack(probe, i);
                        }
                        if (encrypted) OpenProtectedWebm(*m_Source);
                    }
                }
                bool abandoned;
                {
                    std::lock_guard lock(m_Mutex);
                    abandoned = m_Quit || m_UriChanged;
                }
                if (abandoned) {
                    if (probe) AMediaExtractor_delete(probe);
                    if (probeSource) AMediaDataSource_delete(probeSource);
                    return Close();
                }
                if (!probe) {
                    if (probeSource) AMediaDataSource_delete(probeSource);
                    return Fail("cannot read " + uri, media::PlaybackException::ParsingContainerUnsupported);
                }
                m_DurationUs = -1;
                m_Formats.clear();
                m_Types.clear();
                bool anyAudioOrVideo = false;
                for (size_t i = 0, n = AMediaExtractor_getTrackCount(probe); i < n; ++i) {
                    AMediaFormat* f = AMediaExtractor_getTrackFormat(probe, i);
                    std::int64_t d = 0;
                    if (AMediaFormat_getInt64(f, AMEDIAFORMAT_KEY_DURATION, &d)) m_DurationUs = std::max(m_DurationUs, d);
                    const media::Format format = FormatOf(f, int(i));
                    const std::string& mime = format.sampleMimeType;
                    m_Types.push_back(mime.starts_with("video/") ? media::TrackType::Video
                                      : mime.starts_with("audio/") ? media::TrackType::Audio
                                      : mime.starts_with("text/") || mime.starts_with("application/") ? media::TrackType::Text
                                                                                                   : media::TrackType::Unknown);
                    anyAudioOrVideo = anyAudioOrVideo || m_Types.back() == media::TrackType::Video || m_Types.back() == media::TrackType::Audio;
                    m_Formats.push_back(format);
                    AMediaFormat_delete(f);
                }
                if (anyAudioOrVideo) {
                    FormatPtr container(AMediaExtractor_getFileFormat(probe));
                    const char* value = nullptr;
                    if (container && AMediaFormat_getString(container.get(), AMEDIAFORMAT_KEY_MIME, &value) && value) {
                        const std::string_view mime(value);
                        if (!m_Source->url.empty() && (mime.find("matroska") != std::string_view::npos || mime.ends_with("/webm"))) {
                            m_RemoteMatroskaText = std::make_unique<media::stream::RemoteMatroskaText>(net::GetHttpEngine(), m_Source->web->Address());
                        } else if (!m_Source->url.empty() && (!m_Source->captionBoxTypes.empty() || mime.ends_with("/mp4") || mime.ends_with("/quicktime"))) {
                            m_RemoteMp4Captions = std::make_unique<media::stream::RemoteMp4Captions>(net::GetHttpEngine(), m_Source->web->Address());
                        } else if (mime == "video/mp2ts" || mime == media::stream::MimeTypes::VIDEO_MP2T) {
                            const auto first = std::ranges::find(m_Types, media::TrackType::Video);
                            if (first != m_Types.end()) {
                                m_ProgressiveCaptionVideo = int(first - m_Types.begin());
                                if (!m_Source->url.empty()) {
                                    m_RemoteTsCaptions = std::make_unique<AndroidTsCaptions>(net::GetHttpEngine(), m_Source->web->Address(), m_ProgressiveCaptionVideo);
                                } else if (auto captions = media::stream::ReadTsCaptionServices(LocalSourceSize(*m_Source), [&](auto at, auto bytes) {
                                    return ReadLocalSource(*m_Source, at, bytes.data(), bytes.size());
                                })) m_InbandFormats = std::move(*captions);
                            }
                        }
                    }
                }
                // The first track is read by the extractor that is open already: another one connects
                // again, with every redirect on the way. (WebM's was moved to look for encryption, and
                // may read another source now.)
                struct Ready {
                    AMediaExtractor* extractor;
                    AMediaDataSource* dataSource;
                    ~Ready() {
                        if (extractor) AMediaExtractor_delete(extractor);
                        if (dataSource) AMediaDataSource_delete(dataSource);
                    }
                } ready{ probe, probeSource };
                if (moved) {
                    AMediaExtractor_delete(std::exchange(ready.extractor, nullptr));
                    if (probeSource) AMediaDataSource_delete(std::exchange(ready.dataSource, nullptr));
                }
                const auto open = [&](int index) {
                    AMediaDataSource* source = ready.extractor ? std::exchange(ready.dataSource, nullptr) : nullptr;
                    return OpenTrack(index, std::exchange(ready.extractor, nullptr), source);
                };
                if (!anyAudioOrVideo) return Fail("no audio or video in " + uri, media::PlaybackException::ParsingContainerUnsupported);
                const auto [videoIndex, audioIndex] = SelectTracks();
                ReportTracks(videoIndex, audioIndex);
                if (videoIndex >= 0 && !(m_Video = open(videoIndex)))
                    return Fail("cannot read the video of " + uri, media::PlaybackException::ParsingContainerMalformed);
                if (audioIndex >= 0 && !(m_Audio = open(audioIndex)))
                    return Fail("cannot read the audio of " + uri, media::PlaybackException::ParsingContainerMalformed);
                for (Track* t : { m_Video.get(), m_Audio.get() }) {
                    if (!t) continue;
                    if (startUs > 0) {
                        SeekProgressiveTrack(*t, startUs);
                        t->seekTargetUs = startUs;
                    }
                }
                m_State.durationMs = m_DurationUs >= 0 ? m_DurationUs / 1000 : -1;
                m_Network = uri.starts_with("http://") || uri.starts_with("https://");
                FinishOpen(std::max<std::int64_t>(startUs, 0));
            }

            // The platform's A/V extractors do not expose the subtitle tracks in Matroska
            // or c608 tracks in MP4. Inspect metadata on the same seekable source.
            void OpenLocalTextTracks() {
                Source& source = *m_Source;
                const auto size = LocalSourceSize(source);
                if (!size) return;
                try {
                    m_MatroskaText = media::stream::MatroskaTextExtractor::Open(size,
                        [&source](std::uint64_t position, std::span<std::uint8_t> dest) {
                            return ReadLocalSource(source, position, dest.data(), dest.size());
                        });
                    if (!m_MatroskaText) m_Mp4Captions = media::stream::ReadMp4CaptionTracks(size,
                        [&source](std::uint64_t position, void* buffer, std::size_t count) {
                            return ReadLocalSource(source, position, buffer, count);
                        });
                    for (const auto& track : m_Mp4Captions) source.captionBoxTypes.push_back(track.trackBoxTypeOffset);
                } catch (const std::exception&) {
                    // Missing or malformed text metadata isn't an audio/video playback failure.
                }
            }

            // Both kinds of source: the decoders and the start (startUs on the clock's timeline).
            // Select only init data belonging to this authenticated DRM scheme. The native
            // extractor retains PSSH payloads but omits the v1 KID list. The protected track's
            // per-sample CryptoInfo supplies those KIDs for the standard common ClearKey atom.
            DrmRequestInfo DrmInitData(const Track* only = nullptr) const {
                using namespace media::stream;
                const auto& scheme = m_DrmOptions->scheme;
                DrmRequestInfo request;
                request.containerMime = (only ? only->video : m_Video && m_Video->drmProtected) ? "video/mp4" : "audio/mp4";
                for (const auto* track : { m_Video.get(), m_Audio.get() }) {
                    if (!track || (only && track != only) || !track->drmProtected || !track->streamProtection) continue;
                    const auto* data = FindDrmScheme(*track->streamProtection, scheme);
                    if (!data) return {};
                    if (request.manifestLicense.empty()) request.manifestLicense = data->licenseServerUrl;
                    if (request.init.empty() && data->data && !data->data->empty()) {
                        request.init = *data->data;
                        if (!data->mimeType.empty()) request.containerMime = data->mimeType;
                    }
                }
                if (!request.init.empty()) return request;
                if (scheme == kClearkeyUuid) {
                    std::vector<Uuid> keys;
                    for (const auto* track : { m_Video.get(), m_Audio.get() }) {
                        if (!track || (only && track != only) || !track->drmProtected) continue;
                        const auto& kid = track->firstStreamKey;
                        if (!kid) return {};
                        if (std::ranges::find(keys, *kid) == keys.end()) keys.push_back(*kid);
                    }
                    if (keys.empty()) return {};
                    request.init = BuildPsshAtom(kCommonPsshUuid, &keys, nullptr);
                    return request;
                }
                for (const auto* track : { m_Video.get(), m_Audio.get() }) {
                    if (!track || (only && track != only) || !track->drmProtected || !track->extractor) continue;
                    if (track->webm) {   // MatroskaExtractor: the key id is the initialization data
                        request.init.assign(track->webm->keyId.begin(), track->webm->keyId.end());
                        request.containerMime = "video/webm";
                        return request;
                    }
                    if (auto* info = AMediaExtractor_getPsshInfo(track->extractor)) {
                        for (std::size_t i = 0; i < info->numentries; ++i) {
                            const auto& entry = info->entries[i];
                            if (!std::equal(scheme.begin(), scheme.end(), entry.uuid) || !entry.data || !entry.datalen) continue;
                            const auto* begin = static_cast<const std::uint8_t*>(entry.data);
                            request.init = BuildPsshAtom(scheme, { begin, begin + entry.datalen });
                            return request;
                        }
                    }
                }
                return {};
            }

            bool PrepareDrm() {
                bool protectedContent = false;
                for (auto* track : { m_Video.get(), m_Audio.get() }) {
                    if (!track) continue;
                    if (track->webm) {
                        track->drmProtected = track->samplesMarked = protectedContent = true;
                        track->firstStreamKey = track->webm->keyId;
                        continue;
                    }
                    track->drmProtected = track->protectedStreamFormat || ProtectedFormat(track->format) || (track->extractor && EncryptedSample(track->extractor));
                    protectedContent |= track->drmProtected;
                    if (track->drmProtected && track->extractor) FindEncryptedSample(*track);
                }
                return !protectedContent || OpenSelectedDrm();
            }

            // Android's extractor marks the encrypted samples of a fragmented file and none in a
            // file with one sample table, which may be encrypted all the same. When the first
            // sample is not marked, a marked one further on tells the two apart.
            void FindEncryptedSample(Track& t) {
                const auto check = [&](AMediaExtractor* extractor) {
                    if (!EncryptedSample(extractor)) return false;
                    const CryptoInfo info(AMediaExtractor_getSampleCryptoInfo(extractor));
                    t.firstStreamKey = SampleKeyId(info.get());
                    return t.samplesMarked = true;
                };
                if (check(t.extractor) || m_DurationUs <= 0) return;
                if (const auto probe = OpenTrack(t.index))
                    for (const std::int64_t at : { m_DurationUs / 2, m_DurationUs })
                        if (AMediaExtractor_seekTo(probe->extractor, at, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC) == AMEDIA_OK && check(probe->extractor)) return;
            }

            bool MultiSessionDrm() const {
                return m_DrmOptions && m_DrmOptions->multiSession && !m_DrmOptions->offlineLicenseKeySetId;
            }

            std::optional<media::detail::DrmKeepaliveClock::time_point> DrmExpiry() const {
                if (m_IdleDrm) return m_IdleDrm->until; // only the default session mode uses this
                return m_TrackDrmKeepalive.NextExpiry();
            }

            static void CheckDecoderProtection(Track& track, AndroidDrmSession& session) {
                track.secureDecoderRequired = session.RequiresSecureDecoder(track.mime);
                if (track.secureDecoderRequired && !track.video)
                    throw DrmPlaybackError(media::PlaybackException::DrmDisallowedOperation, "This DRM session requires a secure audio path.");
            }

            AndroidDrmSession* SessionFor(const Track& track) const {
                return track.drmSession ? track.drmSession->session.get() : m_DrmSession.get();
            }

            TrackDrmSession* TrackSessionForEpoch(std::uint64_t epoch) const {
                for (const auto* track : { m_Video.get(), m_Audio.get() })
                    if (track && track->drmSession && track->drmSession->epoch == epoch) return track->drmSession.get();
                return m_TrackDrmKeepalive.Find([=](const TrackDrmSession& peer) { return peer.epoch == epoch; });
            }

            void RetireTrackDrm(Track& track) {
                if (!track.drmSession) return;
                // The old codec has already released its MediaCrypto binding. Start the idle
                // deadline only when the last selected track drops this peer.
                auto peer = std::exchange(track.drmSession, {});
                for (const auto* selected : { m_Video.get(), m_Audio.get() })
                    if (selected && selected->drmSession == peer) return;
                m_TrackDrmKeepalive.Retain(std::move(peer), media::detail::DrmKeepaliveClock::now());
            }

            AndroidDrmSession* RenewalSession() const {
                if (!MultiSessionDrm()) return m_DrmSession.get();
                const auto* peer = TrackSessionForEpoch(m_DrmRenewal.epoch);
                return peer ? peer->session.get() : nullptr;
            }

            bool BindTrackDrm(Track& track) {
                // Compare the authorized inputs, not a bare handle or a codec format MIME.
                auto request = DrmInitData(&track);
                const auto key = track.firstStreamKey;
                if (key && m_DrmOptions->scheme == media::stream::kClearkeyUuid) {
                    const std::vector<media::stream::Uuid> ids{ *key };
                    request.init = media::stream::BuildPsshAtom(media::stream::kCommonPsshUuid, &ids, nullptr);
                }
                if (request.init.empty()) {
                    Fail("The selected track has no usable DRM initialization data.", media::PlaybackException::DrmContentError);
                    return false;
                }
                const media::detail::DrmKeepaliveIdentity identity{ request.containerMime, track.streamProtection, key };
                return WithDrmLicense([&](net::HttpCall& call) {
                    const auto matches = [&](const TrackDrmSession& candidate) {
                        return candidate.request == request &&
                            media::detail::CanReuseDrmSession(candidate.identity, identity, m_DrmOptions->scheme, false);
                    };
                    std::shared_ptr<TrackDrmSession> peer;
                    for (const auto* selected : { m_Video.get(), m_Audio.get() }) {
                        if (selected && selected->drmSession && matches(*selected->drmSession)) {
                            peer = selected->drmSession;
                            break;
                        }
                    }
                    if (peer != track.drmSession) RetireTrackDrm(track);
                    m_TrackDrmKeepalive.Expire(media::detail::DrmKeepaliveClock::now());
                    if (!peer) peer = m_TrackDrmKeepalive.Take(matches);
                    const bool newPeer = !peer;
                    if (newPeer) {
                        const auto open = [&] {
                            return AndroidDrmSession::Open(*m_DrmOptions, request.init, request.containerMime.c_str(), call, request.manifestLicense);
                        };
                        peer = std::make_shared<TrackDrmSession>();
                        try { peer->session = open(); }
                        catch (const DrmResourceBusy&) {
                            // Media3 retries once after releasing idle references, never a live decoder's session.
                            if (call.Cancelled() || !m_TrackDrmKeepalive.Clear()) throw;
                            peer->session = open();
                        }
                    }
                    CheckDecoderProtection(track, *peer->session);
                    if (newPeer) {
                        peer->request = std::move(request);
                        peer->identity = identity;
                        peer->inbox = m_DrmWake;
                        {
                            std::lock_guard lock(m_Mutex);
                            peer->epoch = m_DrmWake->ArmLocked();
                        }
                        peer->session->ListenForKeys([weak = peer->inbox, epoch = peer->epoch] {
                            if (auto wake = weak.lock()) wake->KeyRequired(epoch);
                        });
                    }
                    track.drmSession = std::move(peer);
                });
            }

            bool OpenSelectedDrm() {
                if (!m_DrmOptions || m_Rtsp) { ProtectionError(); return false; }
                for (const auto* track : { m_Video.get(), m_Audio.get() }) {
                    if (track && track->drmProtected && track->streamProtection && !FindDrmScheme(*track->streamProtection, m_DrmOptions->scheme)) {
                        Fail("The selected track does not declare the configured DRM scheme.", media::PlaybackException::DrmSchemeUnsupported);
                        return false;
                    }
                }
                if (MultiSessionDrm()) {
                    for (auto* track : { m_Video.get(), m_Audio.get() }) {
                        if (!track || !track->drmProtected) continue;
                        if (!BindTrackDrm(*track)) return false;
                    }
                    return true;
                }
                auto init = m_DrmOptions->offlineLicenseKeySetId ? DrmRequestInfo{} : DrmInitData();
                if (init.init.empty() && !m_DrmOptions->offlineLicenseKeySetId) {
                    Fail("The protected track has no usable DRM initialization data.", media::PlaybackException::DrmContentError);
                    return false;
                }
                return WithDrmLicense([&](net::HttpCall& call) {
                    m_DrmSession = AndroidDrmSession::Open(*m_DrmOptions, init.init, init.containerMime.c_str(), call, init.manifestLicense);
                    if (auto renewed = m_DrmSession->TakeRenewedOfflineKeySetId(); !renewed.empty())
                        m_DrmOptions->offlineLicenseKeySetId = std::move(renewed);
                    for (auto* track : { m_Video.get(), m_Audio.get() })
                        if (track && track->drmProtected) CheckDecoderProtection(*track, *m_DrmSession);
                    m_InitialDrmRequest = std::move(init);
                    std::uint64_t epoch;
                    {
                        std::lock_guard lock(m_Mutex);
                        epoch = m_DrmWake->ArmLocked();
                    }
                    m_DrmSession->ListenForKeys([weak = std::weak_ptr(m_DrmWake), epoch] {
                        if (auto wake = weak.lock()) wake->KeyRequired(epoch);
                    });
                });
            }

            bool WithDrmLicense(auto work) {
                const auto call = std::make_shared<net::HttpCall>();
                {
                    std::lock_guard lock(m_Mutex);
                    if (m_Quit || m_UriChanged) return false;
                    m_DrmHttp = call;
                }
                std::optional<std::pair<media::PlaybackException::Code, std::string>> failure;
                try { work(*call); }
                catch (const DrmPlaybackError& error) { failure.emplace(error.code, error.what()); }
                catch (const std::exception&) {
                    failure.emplace(media::PlaybackException::DrmSystemError, "Could not prepare the Android DRM session.");
                }
                bool obsolete;
                {
                    std::lock_guard lock(m_Mutex);
                    obsolete = m_Quit || m_UriChanged;
                    m_DrmHttp.reset();
                }
                if (obsolete || call->Cancelled()) { Close(); return false; }
                if (failure) { Fail(failure->second, failure->first); return false; }
                return true;
            }

            void CancelRenewal(bool disarm = false) {
                std::shared_ptr<net::HttpCall> call;
                {
                    std::lock_guard lock(m_Mutex);
                    call = m_DrmWake->ResetLocked(disarm);
                }
                if (call) call->Cancel();
                m_DrmRenewal = {};
            }

            void FinishRenewal(std::uint64_t epoch) {
                std::shared_ptr<net::HttpCall> call;
                {
                    std::lock_guard lock(m_Mutex);
                    call = m_DrmWake->ResetSessionLocked(epoch, false);
                }
                if (call) call->Cancel();
                m_DrmRenewal = {};
            }

            void RenewalFailed() {
                // As in Media3's OPENED_WITH_KEYS state, a failed renewal does not remove
                // already installed keys. The secure codec still checks key availability.
                __android_log_print(ANDROID_LOG_WARN, "kiln", "media: Android DRM license renewal failed");
                FinishRenewal(m_DrmRenewal.epoch);
            }

            void StartRenewal(std::uint64_t epoch) {
                {
                    std::lock_guard lock(m_Mutex);
                    if (m_Quit || m_UriChanged || !m_DrmWake->RequestActiveLocked(epoch)) return;
                }
                m_DrmRenewal = {};
                m_DrmRenewal.epoch = epoch;
                if (MultiSessionDrm()) {
                    const auto* peer = TrackSessionForEpoch(epoch);
                    if (!peer) { FinishRenewal(epoch); return; }
                    m_DrmRenewal.requests.push_back(peer->request);
                    SendRenewalRequest(false);
                    return;
                }
                if (!m_DrmSession || m_IdleDrm || !m_DrmOptions) { FinishRenewal(epoch); return; }
                if (m_DrmOptions->offlineLicenseKeySetId) {
                    try {
                        if (!m_DrmSession->OfflineRenewalDue(*m_DrmOptions)) { FinishRenewal(epoch); return; }
                    } catch (const std::exception&) { RenewalFailed(); return; }
                    m_DrmRenewal.offline = true;
                    SendRenewalRequest(false);
                    return;
                }
                bool hasRotated = false, needsInitial = false;
                for (auto* track : { m_Video.get(), m_Audio.get() }) {
                    if (!track || !track->drmProtected) continue;
                    if (!track->rotatedKeyRequest) { needsInitial = true; continue; }
                    hasRotated = true;
                    const auto& request = *track->rotatedKeyRequest;
                    if (std::ranges::find(m_DrmRenewal.requests, request) == m_DrmRenewal.requests.end())
                        m_DrmRenewal.requests.push_back(request);
                }
                if (!hasRotated || needsInitial) {
                    auto request = hasRotated ? DrmInitData() : m_InitialDrmRequest;
                    if (!request.init.empty() && std::ranges::find(m_DrmRenewal.requests, request) == m_DrmRenewal.requests.end())
                        m_DrmRenewal.requests.push_back(std::move(request));
                }
                if (m_DrmRenewal.requests.empty()) { RenewalFailed(); return; }
                SendRenewalRequest(false);
            }

            void ProvisionForRenewal() {
                if (std::exchange(m_DrmRenewal.triedProvisioning, true)) { RenewalFailed(); return; }
                SendRenewalRequest(true);
            }

            void SendRenewalRequest(bool provision) {
                try {
                    auto* session = RenewalSession();
                    if (!session) { FinishRenewal(m_DrmRenewal.epoch); return; }
                    auto request = [&] {
                        if (provision) return session->MakeProvisionRequest();
                        if (m_DrmRenewal.offline) return session->MakeOfflineKeyRequest(*m_DrmOptions);
                        const auto& data = m_DrmRenewal.requests.front();
                        return session->MakeKeyRequest(*m_DrmOptions, data.init, data.containerMime.c_str(), data.manifestLicense);
                    }();
                    auto call = std::make_shared<net::HttpCall>();
                    {
                        std::lock_guard lock(m_Mutex);
                        if (m_Quit || m_UriChanged || !m_DrmWake->RequestActiveLocked(m_DrmRenewal.epoch)) return;
                        m_DrmWake->SetCallLocked(call);
                    }
                    m_DrmRenewal.provisioning = provision;
                    // Only opaque HTTP runs off the player thread. The IO callback never owns
                    // the player or MediaDrm, so releasing a player doesn't wait on the server.
                    rt::TaskDispatchers::Platform().IO().Execute([
                            weak = std::weak_ptr(m_DrmWake), call, request = std::move(request), provision]() mutable {
                        std::optional<std::string> body;
                        if (!call->Cancelled()) try { body = AndroidDrmSession::FetchResponse(std::move(request), *call, provision); }
                        catch (const std::exception&) {}
                        if (auto wake = weak.lock()) wake->PostReply({ std::move(call), std::move(body) });
                    });
                } catch (const DrmNotProvisioned&) { ProvisionForRenewal(); }
                catch (const std::exception&) { RenewalFailed(); }
            }

            void FinishRenewal(DrmWake::Reply reply) {
                {
                    std::lock_guard lock(m_Mutex);
                    if (m_Quit || m_UriChanged || reply.call->Cancelled() || m_DrmWake->CallLocked() != reply.call) return;
                    m_DrmWake->SetCallLocked({});
                }
                if (!reply.body) { RenewalFailed(); return; }
                try {
                    auto* session = RenewalSession();
                    if (!session) { FinishRenewal(m_DrmRenewal.epoch); return; }
                    if (m_DrmRenewal.provisioning) {
                        session->AcceptProvisionResponse(*reply.body);
                        SendRenewalRequest(false);
                        return;
                    }
                    if (m_DrmRenewal.offline) {
                        auto renewed = session->AcceptOfflineKeyResponse(*reply.body);
                        if (!renewed.empty()) m_DrmOptions->offlineLicenseKeySetId = std::move(renewed);
                    } else {
                        session->AcceptKeyResponse(*reply.body);
                        m_DrmRenewal.requests.pop_front();
                    }
                    if (m_DrmRenewal.requests.empty()) {
                        __android_log_print(ANDROID_LOG_DEBUG, "kiln", "media: Android DRM license renewed");
                        FinishRenewal(m_DrmRenewal.epoch);
                    } else SendRenewalRequest(false);
                } catch (const DrmNotProvisioned&) { ProvisionForRenewal(); }
                catch (const std::exception&) { RenewalFailed(); }
            }

            bool LoadRotatedKeys(Track& track, const std::shared_ptr<const media::stream::DrmInitData>& protection,
                                 std::optional<media::stream::Uuid> key) {
                using namespace media::stream;
                if (!m_DrmSession || !m_DrmOptions) { ProtectionError(); return false; }
                const auto* data = protection ? FindDrmScheme(*protection, m_DrmOptions->scheme) : nullptr;
                if (protection && !data) {
                    Fail("The new segment's protection does not match the configured DRM scheme.", media::PlaybackException::DrmSchemeUnsupported);
                    return false;
                }
                if (m_DrmOptions->offlineLicenseKeySetId || m_DrmOptions->scheme != kClearkeyUuid) {
                    // A license can contain several keys (each rendition's, the audio's), and a second
                    // request on a licensed session is a renewal, which its policy may refuse. As in
                    // DefaultDrmSessionManager, the shared session keeps its license and the secure
                    // queue checks the new key; separately licensed keys need multiSession. A
                    // restored offline license never falls back to a streaming request either.
                    track.streamProtection = protection;
                    track.firstStreamKey = key;
                    return true;
                }
                std::vector<std::uint8_t> common;
                if (key && m_DrmOptions->scheme == kClearkeyUuid) {
                    const std::vector<Uuid> ids{ *key };
                    common = BuildPsshAtom(kCommonPsshUuid, &ids, nullptr);
                }
                const auto init = common.empty() && data && data->data ? std::span<const std::uint8_t>(*data->data) : std::span<const std::uint8_t>(common);
                if (init.empty()) {
                    Fail("No usable initialization data for the new DRM key.", media::PlaybackException::DrmContentError);
                    return false;
                }
                const char* mime = data && !data->mimeType.empty() ? data->mimeType.c_str() : track.video ? "video/mp4" : "audio/mp4";
                const std::string_view license = data ? std::string_view(data->licenseServerUrl) : std::string_view{};
                CancelRenewal();
                if (!WithDrmLicense([&](net::HttpCall& call) {
                    m_DrmSession->LoadKeys(*m_DrmOptions, init, mime, call, license);
                })) return false;
                track.rotatedKeyRequest = DrmRequestInfo{ { init.begin(), init.end() }, std::string(license), mime };
                track.streamProtection = protection;
                track.firstStreamKey = key;
                return true;
            }

            void FinishOpen(std::int64_t startUs) {
                if (!PrepareDrm()) return;
                VideoOutput previous;   // released outside the lock
                {
                    // The output may have changed while the item opened.
                    std::lock_guard lock(m_Mutex);
                    m_Opening = false;
                    if (m_AppliedSurface != m_SurfaceGeneration) {
                        previous = std::exchange(m_LastOutput, m_Output);
                        m_AppliedSurface = m_SurfaceGeneration;
                    }
                }
                m_DecodedVideoSize = {};
                const bool renderVideo = m_Video && (!m_Adaptive || m_StreamSelection.renderVideo);
                if (renderVideo) {
                    std::int32_t w = 0, h = 0, rotation = 0, sarW = 0, sarH = 0;
                    AMediaFormat_getInt32(m_Video->format, AMEDIAFORMAT_KEY_WIDTH, &w);
                    AMediaFormat_getInt32(m_Video->format, AMEDIAFORMAT_KEY_HEIGHT, &h);
                    AMediaFormat_getInt32(m_Video->format, AMEDIAFORMAT_KEY_ROTATION, &rotation);
                    m_State.videoWidth = w;
                    m_State.videoHeight = h;
                    m_State.rotationDegrees = rotation;
                    // Format.pixelWidthHeightRatio: the container's sample aspect ratio.
                    m_PixelRatio = AMediaFormat_getInt32(m_Video->format, "sar-width", &sarW) && AMediaFormat_getInt32(m_Video->format, "sar-height", &sarH)
                                       && sarW > 0 && sarH > 0 ? float(sarW) / float(sarH) : 1.0f;
                } else {
                    m_ReportedVideoSize = {};   // the video renderer is disabled (clearReportedVideoSize)
                }
                if (m_Audio && !CreateAudioCodec()) return;
                m_Prepared = true;
                m_State.hasVideo = renderVideo;
                m_State.hasAudio = bool(m_Audio);
                if (renderVideo && m_LastOutput.window && !CreateVideoCodec()) return;
                StartFrom(startUs);
                if (!m_Adaptive && !m_TextGroup.empty()) ApplyTextTrack(m_TextGroup, m_TextTrack, m_TextGeneration);
            }

            // ready: an extractor of the source that nothing was read from; the track takes it.
            std::unique_ptr<Track> OpenTrack(int index, AMediaExtractor* ready = nullptr, AMediaDataSource* readySource = nullptr) {
                auto t = std::make_unique<Track>();
                t->index = index;
                t->video = m_Types[std::size_t(index)] == media::TrackType::Video;
                t->extractor = ready;
                t->dataSource = readySource;
                if (!ready) t->extractor = NewExtractor(*m_Source, &t->dataSource);
                if (!t->extractor) return nullptr;
                if (AMediaExtractor_selectTrack(t->extractor, size_t(index)) != AMEDIA_OK) return nullptr;
                t->format = AMediaExtractor_getTrackFormat(t->extractor, size_t(index));
                if (!t->format) return nullptr;
                const char* mime = nullptr;
                AMediaFormat_getString(t->format, AMEDIAFORMAT_KEY_MIME, &mime);
                t->mime = mime ? mime : "";
                if (t->video) t->fetch.samples = 1;
                // The nth encrypted track of its type, when the file has several.
                std::size_t nth = 0;
                for (int i = 0; i < index; ++i) nth += m_Types[std::size_t(i)] == m_Types[std::size_t(index)];
                for (const auto& track : m_Source->webmProtected)
                    if (track.video == t->video) {
                        t->webm = track;
                        if (!nth--) break;
                    }
                return t;
            }

            void SeekProgressiveTrack(Track& t, std::int64_t positionUs) {
                const auto result = AMediaExtractor_seekTo(t.extractor, positionUs, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
                const bool sequentialMp4 = m_Source && m_Source->web && !m_Source->web->UsesRanges();
                if (!m_RemoteTsCaptions && !m_RemoteMatroskaText && !sequentialMp4) return;
                const auto canDecodeHere = [&] {
                    return AMediaExtractor_getSampleTrackIndex(t.extractor) >= 0 &&
                           (!t.video || (AMediaExtractor_getSampleFlags(t.extractor) & AMEDIAEXTRACTOR_SAMPLE_FLAG_SYNC));
                };
                if (result == AMEDIA_OK && canDecodeHere()) return;
                // AOSP's URL extractors can run to EOS (TS) or return a non-sync
                // frame (Matroska without ranges) for a previous-sync seek. Rewind
                // and keep the original target so the codec discards the preroll.
                if (AMediaExtractor_seekTo(t.extractor, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC) == AMEDIA_OK && canDecodeHere()) return;
                if (auto fresh = OpenTrack(t.index)) {
                    std::swap(t.extractor, fresh->extractor);
                    std::swap(t.dataSource, fresh->dataSource);
                }
            }

            bool CreateAudioCodec(bool keepOutput = false) {
                Track& t = *m_Audio;
                t.codec = AMediaCodec_createDecoderByType(t.mime.c_str());
                if (!t.codec || AMediaCodec_configure(t.codec, t.format, nullptr, t.drmProtected ? SessionFor(t)->Crypto() : nullptr, 0) != AMEDIA_OK || AMediaCodec_start(t.codec) != AMEDIA_OK) {
                    Fail("no decoder for " + t.mime, media::PlaybackException::DecoderInitFailed);
                    return false;
                }
                const int oldRate = m_SampleRate, oldChannels = m_Channels;
                AMediaFormat_getInt32(t.format, AMEDIAFORMAT_KEY_SAMPLE_RATE, &m_SampleRate);
                AMediaFormat_getInt32(t.format, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &m_Channels);
                if (!keepOutput || oldRate != m_SampleRate || oldChannels != m_Channels) {
                    m_AudioOpened = false;
                    ConfigureSonic();
                }
                return true;
            }

            bool CreateVideoCodec() {
                auto* drm = m_Video->drmProtected ? SessionFor(*m_Video) : nullptr;
                auto* crypto = drm ? drm->Crypto() : nullptr;
                if (m_Video->drmProtected && !crypto) { ProtectionError(); return false; }
                if (drm) {
                    try { CheckDecoderProtection(*m_Video, *drm); }
                    catch (const DrmPlaybackError& e) { Fail(e.what(), e.code); return false; }
                }
                using Route = media::detail::VideoDecoderRoute;
                const auto route = media::detail::ChooseVideoDecoderRoute(m_Video->secureDecoderRequired, m_LastOutput.Kind());
                if (route == Route::WaitForSurface) return true;
                if (route == Route::Denied) {
                    Fail("This DRM session requires the protected video surface.", media::PlaybackException::DrmDisallowedOperation);
                    return false;
                }
                // MediaCodecVideoRenderer.getCodecMaxValues: room for the largest rendition the
                // stream may switch to, so a switch needs no new decoder.
                if (m_Video->stream && m_VideoTracks.size() > 1) {
                    std::int32_t maxWidth = 0, maxHeight = 0;
                    AMediaFormat_getInt32(m_Video->format, AMEDIAFORMAT_KEY_WIDTH, &maxWidth);
                    AMediaFormat_getInt32(m_Video->format, AMEDIAFORMAT_KEY_HEIGHT, &maxHeight);
                    for (int track : m_VideoTracks) {
                        const media::Format& f = m_Adaptive->Groups()[std::size_t(m_VideoGroup)].formats[std::size_t(track)];
                        maxWidth = std::max(maxWidth, std::int32_t(f.width));
                        maxHeight = std::max(maxHeight, std::int32_t(f.height));
                    }
                    if (maxWidth > 0 && maxHeight > 0) {
                        AMediaFormat_setInt32(m_Video->format, AMEDIAFORMAT_KEY_MAX_WIDTH, maxWidth);
                        AMediaFormat_setInt32(m_Video->format, AMEDIAFORMAT_KEY_MAX_HEIGHT, maxHeight);
                    }
                }
                FormatPtr secureFormat;
                if (route == Route::Secure) {
                    const auto name = ProtectedVideoViewBridge::SecureDecoder(m_Video->mime, m_Video->format);
                    secureFormat.reset(AMediaFormat_new());
                    if (!name.empty() && secureFormat && AMediaFormat_copy(secureFormat.get(), m_Video->format) == AMEDIA_OK) {
                        AMediaFormat_setInt32(secureFormat.get(), "feature-secure-playback", 1);
                        m_Video->codec = AMediaCodec_createCodecByName(name.c_str());
                    }
                } else m_Video->codec = AMediaCodec_createDecoderByType(m_Video->mime.c_str());
                if (!m_Video->codec || AMediaCodec_configure(m_Video->codec, secureFormat ? secureFormat.get() : m_Video->format, m_LastOutput.window.get(), crypto, 0) != AMEDIA_OK
                    || AMediaCodec_start(m_Video->codec) != AMEDIA_OK) {
                    m_Video->ReleaseCodec();
                    Fail(std::string(route == Route::Secure ? "no secure decoder for " : "no decoder for ") + m_Video->mime,
                        media::PlaybackException::DecoderInitFailed);
                    return false;
                }
                return true;
            }

            // The decoder moves to the window (or lets go of the old one) before that is released.
            void ApplySurface(VideoOutput output) {
                auto previous = std::exchange(m_LastOutput, std::move(output));
                auto* window = m_LastOutput.window.get();
                if (!m_Video || (m_Adaptive && !m_StreamSelection.renderVideo)) return;
                // Never pass another output to an existing secure decoder. Re-evaluate the
                // decoder/surface pair after retiring it, before feeding another sample.
                if (window && previous.Kind() == m_LastOutput.Kind() && !m_Video->secureDecoderRequired && m_Video->codec &&
                        AMediaCodec_setOutputSurface(m_Video->codec, window) == AMEDIA_OK) {
                    m_FirstFrameRendered = false;   // show the current frame on the new surface
                    return;
                }
                m_PendingVideo = -1;
                m_Video->ReleaseCodec();
                if (window && m_Video->streamed) {
                    if (!CreateVideoCodec()) return;
                    m_FirstFrameRendered = false;
                    // Nothing read yet (no surface since the start): decoding starts where the
                    // track is, showing from the clock on. Otherwise a stream reads on, not back:
                    // everything starts again from the clock.
                    if (!m_Video->fed) m_Video->seekTargetUs = std::max(m_Video->seekTargetUs, ClockUs());
                    else Seek(ClockUs());
                    return;
                }
                if (window && CreateVideoCodec()) {
                    // Decode from the keyframe before the clock, showing from the clock on.
                    std::int64_t now = ClockUs();
                    SeekProgressiveTrack(*m_Video, now);
                    m_Video->inputDone = m_Video->outputDone = false;
                    m_Video->seekTargetUs = now;
                    m_FirstFrameRendered = false;
                }
            }

            // --- adaptive streams --------------------------------------------------------------
            // HlsMediaSource / DashMediaSource preparing: the manifest, the track groups, the
            // loaders from the start position (a live stream's default one when none is given),
            // then the tracks of their first pieces.
            // `source`: the manifest already loaded (new track preferences), playing on from
            // `periodPositionUs`.
            // Util.inferContentType: an rtsp / rtspt URI, or MimeTypes.APPLICATION_RTSP.
            bool IsRtsp(const std::string& uri) const {
                std::string scheme = uri.substr(0, uri.find(':'));
                for (char& c : scheme) c = char(std::tolower(static_cast<unsigned char>(c)));
                return scheme == "rtsp" || scheme == "rtspt" || m_MimeType == "application/x-rtsp";
            }
            // RtspMediaSource: the session describes the presentation; its tracks play from
            // their sample queues.
            void OpenRtsp(const std::string& uri, std::int64_t startUs) {
                const auto* streaming = media::stream::Streaming();
                if (!streaming) return Fail(media::stream::kNoStreaming, media::PlaybackException::ParsingManifestUnsupported);
                auto session = streaming->openRtsp(uri);
                session->Prepare();
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                while (!session->IsPrepared()) {
                    if (const auto error = session->Error()) return Fail(*error, media::PlaybackException::IoNetworkConnectionFailed);
                    if (std::chrono::steady_clock::now() > deadline) return Fail("timed out describing " + uri, media::PlaybackException::IoNetworkConnectionTimeout);
                    {
                        std::lock_guard lock(m_Mutex);
                        if (m_Quit || m_UriChanged) return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                m_Rtsp = session;
                m_Formats = session->TrackFormats();
                m_Types.clear();
                for (const auto& f : m_Formats)
                    m_Types.push_back(f.sampleMimeType.starts_with("video/") ? media::TrackType::Video
                                      : f.sampleMimeType.starts_with("audio/") ? media::TrackType::Audio
                                                                                : media::TrackType::Unknown);
                const media::rtsp::RtspSession::Timeline timeline = session->GetTimeline();
                m_DurationUs = timeline.durationUs == media::stream::kTimeUnset ? -1 : timeline.durationUs;
                m_State.durationMs = m_DurationUs >= 0 ? m_DurationUs / 1000 : -1;
                const auto [video, audio] = SelectTracks();
                std::vector<int> selected;
                for (int t : { video, audio })
                    if (t >= 0) selected.push_back(t);
                if (selected.empty()) return Fail("no playable track in " + uri, media::PlaybackException::ParsingContainerUnsupported);
                const std::int64_t positionUs = std::max<std::int64_t>(startUs, 0);
                session->SelectTracks(selected, positionUs);
                auto openTrack = [&](int index, bool isVideo) -> std::unique_ptr<Track> {
                    auto t = std::make_unique<Track>();
                    t->index = index;
                    t->video = isVideo;
                    t->streamed = true;
                    t->seekTargetUs = positionUs;
                    t->makeReader = [session, index] { return std::make_unique<RtspTrackReader>(session, index); };
                    t->sampleReader = t->makeReader();
                    std::optional<TrackReader::Item> first = t->sampleReader->PopFirst(30'000'000);
                    if (!first || first->kind != TrackReader::Item::Kind::Format) return nullptr;
                    t->format = first->format.release();
                    t->streamProtection = std::move(first->protection);
                    t->firstStreamKey = first->firstKey;
                    t->protectedStreamFormat = first->protectedFormat;
                    t->mime = m_Formats[std::size_t(index)].sampleMimeType;
                    return t;
                };
                if (video >= 0) m_Video = openTrack(video, true);
                if (audio >= 0) m_Audio = openTrack(audio, false);
                if (!m_Video && !m_Audio) {
                    if (const auto error = session->Error()) return Fail(*error, media::PlaybackException::IoNetworkConnectionFailed);
                    return Fail("no audio or video from " + uri, media::PlaybackException::ParsingContainerUnsupported);
                }
                ReportTracks(video, audio);
                m_Network = true;
                FinishOpen(positionUs);
            }

            void OpenAdaptive(const std::string& uri, std::int64_t startUs, std::shared_ptr<media::stream::AdaptiveSource> source = nullptr,
                              std::optional<std::int64_t> periodPositionUs = std::nullopt) {
                using namespace media::stream;
                const StreamingPart* streaming = Streaming();
                if (!streaming) return Fail(kNoStreaming, media::PlaybackException::ParsingManifestUnsupported);
                try {
                    if (source) {
                        m_Adaptive = std::move(source);
                    } else {
                        auto fetcher = std::make_shared<SegmentFetcher>(net::GetHttpEngine(), &BandwidthMeter());
                        m_Adaptive = streaming->open(uri, m_MimeType, std::move(fetcher), nullptr);
                        m_Adaptive->SetLiveConfiguration(m_LiveItemConfiguration);
                    }
                } catch (const HttpStatusError& e) {
                    return Fail(e.what(), media::PlaybackException::IoBadHttpStatus);
                } catch (const ParserException& e) {
                    return Fail(e.what(), media::PlaybackException::ParsingManifestMalformed);
                } catch (const std::exception& e) {
                    return Fail(e.what(), media::PlaybackException::IoNetworkConnectionFailed);
                }
                const StreamWindow w = m_Adaptive->Window();
                m_WindowStartUs = w.startUs;
                ApplyLiveWindow(w);
                m_DurationUs = w.dynamic || w.durationUs == kTimeUnset ? -1 : w.startUs + w.durationUs;
                m_State.durationMs = w.durationUs == kTimeUnset ? -1 : w.durationUs / 1000;
                const std::int64_t positionUs = periodPositionUs ? *periodPositionUs : w.startUs + (startUs < 0 ? w.defaultPositionUs : startUs);
                // ExoPlayerImplInternal.updatePlaybackSpeedSettingsForNewPeriod: a start asked
                // for keeps its live offset as the target; the default position, the media's.
                if (!periodPositionUs && LiveControlled()) m_LiveSpeedControl.SetTargetLiveOffsetOverrideUs(startUs < 0 ? kTimeUnset : LiveOffsetUs(positionUs));
                m_StreamSelection = SelectStreamGroups();
                const StreamSelection& sel = m_StreamSelection;
                if (sel.videoGroup >= 0) m_InbandFormats = m_Adaptive->Groups()[sel.videoGroup].embeddedCaptions;
                if (sel.videoGroup < 0 && sel.audioGroup < 0) {
                    for (const auto& group : m_Adaptive->Groups()) {
                        if (group.type != media::TrackType::Audio && group.type != media::TrackType::Video) continue;
                        if (std::ranges::any_of(group.formats, [](const auto& f) { return f.drmInitData.has_value(); })) return ProtectionError();
                    }
                    return Fail("no audio or video in " + uri, media::PlaybackException::ParsingContainerUnsupported);
                }
                const bool muxed = sel.audioGroup >= 0 && sel.audioGroup == sel.videoGroup;
                auto makeStream = [&](int group, const std::vector<int>& tracks, int readers) {
                    SegmentStream::Config config;
                    config.group = group;
                    config.tracks = tracks;
                    config.readers = readers;
                    config.bandwidthMeter = &BandwidthMeter();
                    auto stream = std::make_shared<SegmentStream>(m_Adaptive, config);
                    stream->Start(positionUs);
                    return stream;
                };
                m_VideoGroup = sel.videoGroup;
                m_VideoTracks = sel.videoTracks;
                if (sel.videoGroup >= 0) m_VideoStream = makeStream(sel.videoGroup, sel.videoTracks, muxed ? 2 : 1);
                if (muxed) m_AudioStream = m_VideoStream;
                else if (sel.audioGroup >= 0) m_AudioStream = makeStream(sel.audioGroup, sel.audioTracks, 1);
                // The first pieces (blocking, as an extractor on a URL does while it prepares).
                for (const auto& s : { m_VideoStream, m_AudioStream }) {
                    if (!s) continue;
                    const std::int64_t deadline = NowUs() + 30'000'000;
                    for (;;) {
                        if (auto piece = s->FirstPiece(); piece && piece->CanOpen()) break;
                        if (const std::string error = s->Error(); !error.empty())
                            return Fail(error, error.starts_with("HTTP ") ? media::PlaybackException::IoBadHttpStatus : media::PlaybackException::IoNetworkConnectionFailed);
                        if (NowUs() > deadline) return Fail("timed out loading " + uri, media::PlaybackException::IoNetworkConnectionTimeout);
                        {
                            std::lock_guard lock(m_Mutex);
                            if (m_Quit || m_UriChanged) return Close();
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                }
                auto openTrack = [&](const std::shared_ptr<SegmentStream>& stream, int reader, bool video) -> std::unique_ptr<Track> {
                    auto t = std::make_unique<Track>();
                    t->stream = stream;
                    t->reader = reader;
                    t->video = video;
                    t->seekTargetUs = positionUs;
                    t->streamed = true;
                    t->makeReader = [stream, reader, video] { return std::make_unique<TrackReader>(stream, reader, video); };
                    t->sampleReader = t->makeReader();
                    std::optional<TrackReader::Item> first = t->sampleReader->PopFirst(30'000'000);
                    if (!first || first->kind != TrackReader::Item::Kind::Format) return nullptr;
                    t->format = first->format.release();
                    t->streamProtection = std::move(first->protection);
                    t->firstStreamKey = first->firstKey;
                    t->protectedStreamFormat = first->protectedFormat;
                    const char* mime = nullptr;
                    AMediaFormat_getString(t->format, AMEDIAFORMAT_KEY_MIME, &mime);
                    t->mime = mime ? mime : "";
                    if (first->minPresentationUs != kTimeUnset) t->seekTargetUs = std::max(t->seekTargetUs, first->minPresentationUs);
                    return t;
                };
                if (m_VideoStream && sel.videoGroup >= 0 && m_Adaptive->Groups()[std::size_t(sel.videoGroup)].type == media::TrackType::Video) {
                    if (const auto first = m_VideoStream->FirstPiece()) {
                        if (m_InbandFormats.empty()) m_InbandFormats = first->TsCaptionFormats();
                        m_StreamMp4Formats = first->Mp4CaptionFormats();
                        if (!m_StreamMp4Formats.empty())
                            m_StreamMp4Captions = std::make_unique<CeaTrackBuffer>(m_StreamMp4Formats);
                    }
                    if (sel.renderVideo || (sel.readVideoForCaptions && !m_InbandFormats.empty()))
                        m_Video = openTrack(m_VideoStream, 0, true);
                    if (m_Video && !m_InbandFormats.empty()) m_InbandCaptions = std::make_unique<CeaTrackBuffer>(m_InbandFormats);
                }
                if (m_AudioStream) m_Audio = openTrack(m_AudioStream, muxed ? 1 : 0, false);
                ReportStreamTracks();
                // A reader without its track (the variants' segments hold no audio after all)
                // must not hold segments back.
                if (muxed && !m_Audio) m_VideoStream->DetachReader(1);
                if (!m_Video && m_VideoStream) {
                    if (muxed || m_StreamMp4Captions) m_VideoStream->DetachReader(0);
                    else m_VideoStream.reset();
                }
                if (!m_Video && !m_Audio && !m_StreamMp4Captions) return Fail("no audio or video in " + uri, media::PlaybackException::ParsingContainerUnsupported);
                m_Network = true;
                FinishOpen(positionUs);
                // Reopened for new track preferences: the text track goes on.
                if (!m_TextGroup.empty() && m_Prepared) ApplyTextTrack(m_TextGroup, m_TextTrack, m_TextGeneration);
            }

            // DefaultTrackSelector over the stream's groups: the first video group (adaptive over
            // its tracks), and the audio AudioTrackInfo ranks first among the audio groups and the
            // variants' muxed audio; an override picks a group and its tracks.
            int DecoderSupportForLoad(const media::Format& format) const {
                return DecoderSupport(format, m_DrmOptions ? &*m_DrmOptions : nullptr);
            }

            StreamSelection SelectStreamGroups() const {
                StreamSelection out;
                const auto& groups = m_Adaptive->Groups();
                auto overrideFor = [&](media::TrackType type) -> const media::TrackSelectionOverride* {
                    for (const auto& o : m_TrackSelection.overrides)
                        if (o.type == type) return &o;
                    return nullptr;
                };
                auto groupIndex = [&](const std::string& id) {
                    for (std::size_t i = 0; i < groups.size(); ++i)
                        if (groups[i].id == id) return int(i);
                    return -1;
                };
                auto all = [&](int group) {
                    std::vector<int> tracks;
                    for (int i = 0; i < int(groups[std::size_t(group)].formats.size()); ++i) tracks.push_back(i);
                    return tracks;
                };
                // DefaultTrackSelector: the tracks within the decoders' capabilities, else those
                // that exceed them (exceedRendererCapabilitiesIfNecessary), else all.
                // Trick-play (I-frame only) tracks are never selected; adaptation stays within one
                // MIME type (isCompatibleForAdaptationWith without allowMixedMimeTypes): the type
                // with the most such tracks.
                auto supported = [&](int group) {
                    std::vector<int> handled, exceeding, any;
                    const auto& formats = groups[std::size_t(group)].formats;
                    for (int i = 0; i < int(formats.size()); ++i) {
                        if (formats[std::size_t(i)].roleFlags & media::kRoleFlagTrickPlay) continue;
                        any.push_back(i);
                        const int support = SupportLevel(DecoderSupportForLoad(formats[std::size_t(i)]));
                        if (support == 2) handled.push_back(i);
                        else if (support == 1) exceeding.push_back(i);
                    }
                    std::vector<int> tracks = !handled.empty() ? handled : !exceeding.empty() ? exceeding : !any.empty() ? any : all(group);
                    std::map<std::string, int> perMime;
                    std::string mime;
                    for (int i : tracks)
                        if (++perMime[formats[std::size_t(i)].sampleMimeType] > perMime[mime] || mime.empty()) mime = formats[std::size_t(i)].sampleMimeType;
                    std::erase_if(tracks, [&](int i) { return formats[std::size_t(i)].sampleMimeType != mime; });
                    return tracks;
                };
                int primary = -1;
                for (std::size_t i = 0; i < groups.size(); ++i)
                    if (groups[i].primary) primary = int(i);
                if (!m_TrackSelection.disabledTrackTypes.contains(media::TrackType::Video)) {
                    if (const auto* o = overrideFor(media::TrackType::Video)) {
                        const int g = groupIndex(o->groupId);
                        if (g >= 0 && !o->trackIndices.empty()) {
                            out.videoGroup = g;
                            out.videoTracks = o->trackIndices;
                        }
                    } else {
                        // DefaultTrackSelector.selectVideoTrack over the video groups.
                        std::vector<std::vector<media::Format>> videoGroups;
                        std::vector<std::vector<int>> support;
                        std::vector<int> indices;
                        for (std::size_t i = 0; i < groups.size(); ++i) {
                            if (groups[i].type != media::TrackType::Video) continue;
                            videoGroups.push_back(groups[i].formats);
                            support.emplace_back();
                            for (const auto& f : groups[i].formats) support.back().push_back(DecoderSupportForLoad(f));
                            indices.push_back(int(i));
                        }
                        const media::VideoSelection v = media::SelectVideoTracks(videoGroups, support, m_TrackSelection, std::nullopt, DisplayModeSize());
                        if (v.group >= 0) {
                            out.videoGroup = indices[std::size_t(v.group)];
                            out.videoTracks = v.tracks;
                        }
                    }
                }
                out.renderVideo = out.videoGroup >= 0;
                if (!m_TrackSelection.disabledTrackTypes.contains(media::TrackType::Audio)) {
                    // Candidates: the audio groups (by their first format) and the muxed audio.
                    std::vector<media::Format> formats;
                    std::vector<int> owners;   // the group; for muxed audio, the primary group
                    for (std::size_t i = 0; i < groups.size(); ++i) {
                        if (groups[i].type == media::TrackType::Audio && !groups[i].formats.empty()) {
                            formats.push_back(groups[i].formats.front());
                            owners.push_back(int(i));
                        }
                        if (groups[i].embeddedAudio) {
                            formats.push_back(*groups[i].embeddedAudio);
                            owners.push_back(int(i));
                        }
                    }
                    if (const auto* o = overrideFor(media::TrackType::Audio)) {
                        const std::string id = o->groupId;
                        const int g = groupIndex(id.ends_with(":audio") ? id.substr(0, id.size() - 6) : id);
                        if (g >= 0 && !o->trackIndices.empty()) {
                            out.audioGroup = g;
                            out.audioTracks = id.ends_with(":audio") ? out.videoTracks : o->trackIndices;
                        }
                    } else if (!formats.empty()) {
                        // Only formats a decoder takes (within its capabilities when any is).
                        std::vector<int> support(formats.size());
                        bool anyHandled = false;
                        for (std::size_t i = 0; i < formats.size(); ++i) {
                            support[i] = SupportLevel(DecoderSupportForLoad(formats[i]));
                            anyHandled = anyHandled || support[i] == 2;
                        }
                        std::vector<bool> playable(formats.size());
                        for (std::size_t i = 0; i < formats.size(); ++i) playable[i] = anyHandled ? support[i] == 2 : support[i] >= 1;
                        const int best = media::SelectAudioTrack(formats, playable, m_TrackSelection, ui::PlatformLocaleList());
                        if (best >= 0) {
                            out.audioGroup = owners[std::size_t(best)];
                            out.audioTracks = groups[std::size_t(out.audioGroup)].type == media::TrackType::Audio ? supported(out.audioGroup) : out.videoTracks;
                        }
                    }
                    // Muxed audio with the video disabled: the variants still load, for the audio.
                    if (out.audioGroup >= 0 && groups[std::size_t(out.audioGroup)].type != media::TrackType::Audio && out.audioTracks.empty())
                        out.audioTracks = all(out.audioGroup);
                    if (out.audioGroup >= 0 && out.audioGroup == primary && out.videoGroup < 0) {
                        out.videoGroup = out.audioGroup;   // its loader
                        out.videoTracks = out.audioTracks;
                    }
                }
                // An HLS wrapper stays enabled for selected text even when its video
                // renderer is disabled. DASH's orphan embedded tracks are empty streams.
                if (m_Adaptive->GetProtocol() == media::stream::AdaptiveSource::Protocol::Hls && !out.renderVideo &&
                    !m_TrackSelection.disabledTrackTypes.contains(media::TrackType::Text)) {
                    const auto carrier = [&](int i) {
                        if (i < 0) return false;
                        const auto& g = groups[std::size_t(i)];
                        return g.type == media::TrackType::Video && (g.discoverTsCaptions || g.discoverMp4Captions || !g.embeddedCaptions.empty());
                    };
                    int group = -1;
                    if (const auto* override = overrideFor(media::TrackType::Text)) {
                        for (std::size_t i = 0; i < groups.size(); ++i)
                            if (!override->trackIndices.empty() && carrier(int(i)) && (override->groupId.starts_with(groups[i].id + ":cc:") || override->groupId.starts_with(groups[i].id + ":mp4cc:"))) {
                                group = int(i);
                                break;
                            }
                    } else {
                        if (carrier(out.audioGroup)) group = out.audioGroup;
                        else if (carrier(primary)) group = primary;
                        else for (std::size_t i = 0; i < groups.size(); ++i)
                            if (carrier(int(i))) { group = int(i); break; }
                    }
                    if (group >= 0) {
                        out.readVideoForCaptions = true;
                        if (group != out.videoGroup) {
                            out.videoGroup = group;
                            out.videoTracks = group == out.audioGroup ? out.audioTracks : all(group);
                        }
                    }
                }
                return out;
            }

            // getCurrentTracks for a stream: its groups (the variants' muxed audio as a group of
            // its own), the selection's tracks selected.
            void ReportStreamTracks() {
                m_State.tracks = {};
                const auto& groups = m_Adaptive->Groups();
                const StreamSelection& sel = m_StreamSelection;
                for (std::size_t i = 0; i < groups.size(); ++i) {
                    const auto& g = groups[i];
                    media::Tracks::Group out;
                    out.id = g.id;
                    out.type = g.type;
                    out.formats = g.formats;
                    for (const auto& f : g.formats)
                        out.trackSupported.push_back(g.type == media::TrackType::Text ? TextSupported(f) : SupportLevel(DecoderSupportForLoad(f)) == 2);
                    out.trackSelected.assign(g.formats.size(), false);
                    const bool videoHere = int(i) == sel.videoGroup && g.type == media::TrackType::Video;
                    const bool audioHere = int(i) == sel.audioGroup && g.type == media::TrackType::Audio;
                    for (int t : videoHere && sel.renderVideo ? sel.videoTracks : audioHere ? sel.audioTracks : std::vector<int>{})
                        if (t >= 0 && t < int(g.formats.size())) out.trackSelected[std::size_t(t)] = true;
                    m_State.tracks.groups.push_back(std::move(out));
                    if (g.embeddedAudio) {
                        media::Tracks::Group audio;
                        audio.id = g.id + ":audio";
                        audio.type = media::TrackType::Audio;
                        audio.formats = { *g.embeddedAudio };
                        audio.trackSupported = { SupportLevel(DecoderSupportForLoad(*g.embeddedAudio)) == 2 };
                        audio.trackSelected = { int(i) == sel.audioGroup };
                        m_State.tracks.groups.push_back(std::move(audio));
                    }
                    const auto& captions = videoHere ? m_InbandFormats : g.embeddedCaptions;
                    for (std::size_t c = 0; c < captions.size(); ++c) {
                        const auto& format = captions[c];
                        m_State.tracks.groups.push_back({ .id = g.id + ":cc:" + std::to_string(c), .type = media::TrackType::Text,
                                                         .formats = { format }, .trackSupported = { videoHere && bool(m_Video) && !format.drmInitData },
                                                         .trackSelected = { false } });
                    }
                    if (videoHere) for (const auto& format : m_StreamMp4Formats) {
                        m_State.tracks.groups.push_back({ .id = g.id + ":mp4cc:" + format.id, .type = media::TrackType::Text,
                                                         .formats = { format }, .trackSupported = { true }, .trackSelected = { false } });
                    }
                }
            }

            static std::vector<std::uint8_t> FormatBuffer(AMediaFormat* f, const char* key) {
                void* data = nullptr;
                size_t size = 0;
                if (!AMediaFormat_getBuffer(f, key, &data, &size) || !data) return {};
                const auto* bytes = static_cast<const std::uint8_t*>(data);
                return { bytes, bytes + size };
            }
            // MediaCodecRenderer.onInputFormatChanged / canReuseCodec: video of the same type
            // keeps its decoder (the new codec-specific data first); other changes drain it.
            void ApplyNewFormat(Track& t, AMediaFormat* format, const std::string& mime) {
                if (t.video && mime == t.mime) {
                    for (const char* key : { "csd-0", "csd-1" }) {
                        std::vector<std::uint8_t> csd = FormatBuffer(format, key);
                        if (!csd.empty()) t.pendingConfig.push_back(std::move(csd));
                    }
                    AMediaFormat_delete(format);
                    return;
                }
                if (!t.video && mime == t.mime) {
                    std::int32_t rate = 0, channels = 0, oldRate = 0, oldChannels = 0;
                    AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate);
                    AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channels);
                    AMediaFormat_getInt32(t.format, AMEDIAFORMAT_KEY_SAMPLE_RATE, &oldRate);
                    AMediaFormat_getInt32(t.format, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &oldChannels);
                    if (rate == oldRate && channels == oldChannels && FormatBuffer(format, "csd-0") == FormatBuffer(t.format, "csd-0")) {
                        AMediaFormat_delete(format);
                        return;
                    }
                }
                if (t.reinitFormat) AMediaFormat_delete(t.reinitFormat);
                t.reinitFormat = format;
            }

            void ReleaseIdleDrm() {
                if (!m_IdleDrm) return;
                CancelRenewal(true);
                m_IdleDrm.reset();
                m_DrmSession.reset();
                m_InitialDrmRequest = {};
            }

            bool ChangeDecoderProtection(Track& t, Track::ProtectionChange next, std::string oldMime) {
                auto prior = media::detail::DrmKeepaliveIdentity{ std::move(oldMime), std::move(t.streamProtection), t.firstStreamKey };
                auto rotated = std::exchange(t.rotatedKeyRequest, {});
                const bool wasProtected = t.drmProtected;
                t.protectedStreamFormat = t.drmProtected = next.protectedFormat;
                t.streamProtection = std::move(next.init);
                t.firstStreamKey = next.firstKey;
                if (MultiSessionDrm()) {
                    if (!t.drmProtected) { RetireTrackDrm(t); return true; }
                    if (t.streamProtection && !FindDrmScheme(*t.streamProtection, m_DrmOptions->scheme)) {
                        Fail("The selected track does not declare the configured DRM scheme.", media::PlaybackException::DrmSchemeUnsupported);
                        return false;
                    }
                    return BindTrackDrm(t);
                }
                if (t.drmProtected) {
                    if (m_IdleDrm) {
                        const auto same = m_DrmOptions && media::detail::CanReuseDrmSession(m_IdleDrm->identity,
                            { t.mime, t.streamProtection, t.firstStreamKey }, m_DrmOptions->scheme,
                            m_DrmOptions->offlineLicenseKeySetId.has_value());
                        if (same && media::detail::DrmKeepaliveClock::now() < m_IdleDrm->until) {
                            t.rotatedKeyRequest = std::move(m_IdleDrm->rotated);
                            m_IdleDrm.reset();
                            return true;
                        }
                        ReleaseIdleDrm();
                    }
                    if (!m_DrmSession) return OpenSelectedDrm();
                    return LoadRotatedKeys(t, t.streamProtection, t.firstStreamKey);
                }
                // The old codec has released MediaCrypto. A different selected track can still
                // be bound to this session, and must keep its keys while this track goes clear.
                const bool stillProtected = (m_Video && m_Video->drmProtected) || (m_Audio && m_Audio->drmProtected);
                if (wasProtected && !stillProtected && m_DrmSession) {
                    CancelRenewal();
                    m_IdleDrm = IdleDrmSession{ std::move(prior), std::move(rotated),
                        media::detail::DrmKeepaliveClock::now() + media::detail::kDrmKeepalive };
                }
                return true;
            }

            // The drained decoder gives way to one for the new format.
            void Reinitialize(Track& t) {
                const auto oldMime = t.mime;
                auto protection = std::exchange(t.reinitProtection, {});
                AMediaFormat_delete(t.format);
                t.format = std::exchange(t.reinitFormat, nullptr);
                const char* mime = nullptr;
                AMediaFormat_getString(t.format, AMEDIAFORMAT_KEY_MIME, &mime);
                t.mime = mime ? mime : "";
                t.ReleaseCodec();
                t.inputDone = t.outputDone = t.fed = false;
                t.pendingConfig.clear();
                if (protection && protection->firstPresentationUs != media::stream::kTimeUnset)
                    t.seekTargetUs = std::max(t.seekTargetUs, protection->firstPresentationUs);
                if (protection && !ChangeDecoderProtection(t, std::move(*protection), oldMime)) return;
                t.secureDecoderRequired = false;
                if (t.drmProtected) {
                    auto* drm = SessionFor(t);
                    if (!drm) return ProtectionError();
                    try { CheckDecoderProtection(t, *drm); }
                    catch (const DrmPlaybackError& e) { return Fail(e.what(), e.code); }
                }
                if (&t == m_Video.get()) {
                    m_PendingVideo = -1;
                    if (m_LastOutput.window) CreateVideoCodec();
                    return;
                }
                CreateAudioCodec(protection.has_value());
            }

            // The reader's items into the decoder: formats (codec-specific data, or a drain for a
            // new decoder), samples, and the end.
            void CaptionPiece(const Track& track, const SampleSource::Item& item) {
                if (!track.video || !m_InbandCaptions || !item.pieceBoundary) return;
                const auto [discontinuity, startUs] = *item.pieceBoundary;
                if (m_InbandDiscontinuity && *m_InbandDiscontinuity != discontinuity) m_InbandCaptions->Discontinuity(startUs);
                m_InbandDiscontinuity = discontinuity;
            }
            void CaptionPayload(const Track& track, std::int64_t timeUs, std::span<const std::uint8_t> bytes) {
                if (!track.video || !m_InbandCaptions) return;
                if (auto codec = CaptionVideoCodec(track.mime))
                    media::stream::ReadCeaVideoSample(bytes, *codec, [&](auto data) { m_InbandCaptions->Queue(timeUs, data); });
            }
            void CaptionSample(const Track& track, const SampleSource::Item& item) {
                if (!item.encrypted && item.timeUs >= item.minPresentationUs) CaptionPayload(track, item.timeUs, item.data);
            }
            void RestartProgressiveCaptions() {
                // TS video seeks may discard SEI in pictures before the requested frame.
                // A separate cursor replays CEA commands from the beginning to recover state.
                if (m_ProgressiveCaptionVideo < 0 || m_InbandTrack < 0) return;
                m_ProgressiveCaptionInput.reset();
                if (m_RemoteTsCaptions) m_RemoteTsCaptions->Restart(true);
                else m_ProgressiveCaptionInput = OpenTrack(m_ProgressiveCaptionVideo);
                m_ProgressiveCaptionNextUs = media::kTimeUnset;
                m_ProgressiveCaptionPreroll = m_RemoteTsCaptions || m_ProgressiveCaptionInput;
                m_InbandCaptions = std::make_unique<media::stream::CeaTrackBuffer>(m_InbandFormats);
            }
            void FeedProgressiveCaptions(std::int64_t through) {
                auto* t = m_ProgressiveCaptionInput.get();
                if (!t || t->inputDone) return;
                for (int i = 0; i < 64 && !t->inputDone; ++i) {
                    const auto size = AMediaExtractor_getSampleSize(t->extractor);
                    if (size < 0) { t->inputDone = true; break; }
                    m_ProgressiveCaptionNextUs = AMediaExtractor_getSampleTime(t->extractor);
                    if (m_ProgressiveCaptionNextUs > through) break;
                    if (!(AMediaExtractor_getSampleFlags(t->extractor) & AMEDIAEXTRACTOR_SAMPLE_FLAG_ENCRYPTED)) {
                        m_ProgressiveCaptionBytes.resize(std::size_t(size));
                        if (size && AMediaExtractor_readSampleData(t->extractor, m_ProgressiveCaptionBytes.data(), m_ProgressiveCaptionBytes.size()) == size)
                            CaptionPayload(*t, m_ProgressiveCaptionNextUs, m_ProgressiveCaptionBytes);
                    }
                    t->inputDone = !AMediaExtractor_advance(t->extractor);
                }
            }
            void ProcessInbandCaptions() {
                if (!m_RemoteTsCaptions && !m_InbandCaptions) return;
                const auto now = ClockUs();
                const auto through = now + 250'000;
                bool prerollPending = false;
                if (m_RemoteTsCaptions) {
                    auto update = m_RemoteTsCaptions->Poll(through);
                    if (update.formats) {
                        m_InbandFormats = std::move(*update.formats);
                        ReportTracks(m_SelectedVideo, m_SelectedAudio);
                    }
                    if (m_InbandCaptions)
                        for (const auto& packet : update.packets) m_InbandCaptions->Queue(packet.timeUs, packet.data);
                    prerollPending = !update.ended && update.nextUs <= now;
                } else {
                    FeedProgressiveCaptions(through);
                    prerollPending = m_ProgressiveCaptionInput && !m_ProgressiveCaptionInput->inputDone && m_ProgressiveCaptionNextUs <= now;
                }
                if (!m_InbandCaptions) return;
                auto cues = m_InbandCaptions->Advance(now, m_InbandTrack);
                if (m_ProgressiveCaptionPreroll) {
                    if (prerollPending) return;
                    m_ProgressiveCaptionPreroll = false;
                    if (!cues) cues = m_InbandCaptions->Current(m_InbandTrack);
                }
                if (cues && onCues)
                    onCues({ std::move(*cues) }, false, m_LoadId, m_TextGeneration, media::CueReplacementBehavior::Replace);
            }
            void ProcessStreamMp4Captions() {
                if (!m_StreamMp4Captions || !m_VideoStream) return;
                const auto now = ClockUs();
                if (!m_StreamMp4Piece) m_StreamMp4Piece = m_VideoStream->FirstPiece();
                for (int guard = 0; guard < 16 && m_StreamMp4Piece; ++guard) {
                    const auto& formats = m_StreamMp4Piece->Mp4CaptionFormats();
                    for (const auto& packet : m_StreamMp4Piece->TakeMp4Captions(now)) {
                        if (packet.track >= formats.size()) continue;
                        const auto& format = formats[packet.track];
                        auto target = std::ranges::find(m_StreamMp4Formats, format.id, &media::Format::id);
                        if (target == m_StreamMp4Formats.end() && formats.size() == m_StreamMp4Formats.size() &&
                            m_StreamMp4Formats[packet.track].language == format.language)
                            target = m_StreamMp4Formats.begin() + packet.track;
                        if (target != m_StreamMp4Formats.end())
                            m_StreamMp4Captions->QueueMp4(target - m_StreamMp4Formats.begin(), packet.timeUs, packet.data);
                    }
                    auto next = m_StreamMp4Piece->Next();
                    if (!next || next->StartUs() > now) break;
                    if (next->Discontinuity() != m_StreamMp4Piece->Discontinuity())
                        m_StreamMp4Captions->Discontinuity(next->StartUs());
                    m_StreamMp4Piece = std::move(next);
                }
                if (auto cues = m_StreamMp4Captions->Advance(now, m_StreamMp4Track); cues && onCues)
                    onCues({ std::move(*cues) }, false, m_LoadId, m_TextGeneration, media::CueReplacementBehavior::Replace);
            }

            // No rendering surface is needed to read captions. Advance the same sample
            // reader near the clock; attaching a surface after reading reseeks the video.
            void FeedCaptionVideoWithoutSurface(Track& t) {
                if (!t.video || !t.stream || !m_InbandCaptions || m_InbandTrack < 0) return;
                const auto through = ClockUs() + 250'000;
                for (int i = 0; i < 8 && !t.inputDone; ++i) {
                    if (!t.pending) t.pending = t.sampleReader->Pop();
                    if (!t.pending) break;
                    auto& item = *t.pending;
                    switch (item.kind) {
                        case SampleSource::Item::Kind::Format: {
                            CaptionPiece(t, item);
                            const char* mime = nullptr;
                            AMediaFormat_getString(item.format.get(), AMEDIAFORMAT_KEY_MIME, &mime);
                            t.mime = mime ? mime : "";
                            if (t.format) AMediaFormat_delete(t.format);
                            t.format = item.format.release();
                            break;
                        }
                        case SampleSource::Item::Kind::Sample:
                            if (item.timeUs > through) return;
                            CaptionSample(t, item);
                            t.fed = true;
                            break;
                        case SampleSource::Item::Kind::End: t.inputDone = true; break;
                        case SampleSource::Item::Kind::NoTrack: break;
                    }
                    t.pending.reset();
                }
            }

            void FeedStreamInput(Track& t) {
                for (int i = 0; i < 8 && !t.inputDone; ++i) {
                    if (t.reinitFormat) {
                        // A decoder to replace drains first: the end of its input.
                        const ssize_t idx = AMediaCodec_dequeueInputBuffer(t.codec, 0);
                        if (idx < 0) return;
                        AMediaCodec_queueInputBuffer(t.codec, size_t(idx), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        t.inputDone = true;
                        return;
                    }
                    if (!t.pending) {
                        t.pending = t.sampleReader->Pop();
                        if (!t.pending) return;
                    }
                    TrackReader::Item& item = *t.pending;
                    if (item.kind == TrackReader::Item::Kind::Format) {
                        const bool sameProtection = item.protection == t.streamProtection ||
                            (item.protection && t.streamProtection && *item.protection == *t.streamProtection);
                        const bool changedKey = item.firstKey && item.firstKey != t.firstStreamKey;
                        const bool changesDecoderProtection = item.protectedFormat != t.drmProtected ||
                            (MultiSessionDrm() && t.drmProtected && (!sameProtection || changedKey));
                        if (!changesDecoderProtection && t.drmProtected && (!sameProtection || changedKey) &&
                            !LoadRotatedKeys(t, item.protection, item.firstKey)) return;
                        CaptionPiece(t, item);
                        if (changesDecoderProtection) {
                            // Like a nonreusable format, this needs a fresh codec. Do not
                            // change the old codec's DRM state while it is still draining.
                            t.reinitProtection = Track::ProtectionChange{ item.protectedFormat, std::move(item.protection), item.firstKey,
                                                                          item.minPresentationUs };
                            t.reinitFormat = item.format.release();
                        } else {
                            if (item.minPresentationUs != media::stream::kTimeUnset)
                                t.seekTargetUs = std::max(t.seekTargetUs, item.minPresentationUs);
                            const char* mime = nullptr;
                            AMediaFormat_getString(item.format.get(), AMEDIAFORMAT_KEY_MIME, &mime);
                            ApplyNewFormat(t, item.format.release(), mime ? mime : "");
                        }
                        t.pending.reset();
                        continue;
                    }
                    if (item.kind == TrackReader::Item::Kind::NoTrack) {
                        t.pending.reset();
                        continue;
                    }
                    if (item.encrypted && (!SessionFor(t) || !t.drmProtected)) return ProtectionError();
                    if (t.drmProtected && m_DrmOptions->scheme == media::stream::kClearkeyUuid) {
                        const auto key = SampleKeyId(item.crypto.get());
                        if (key && key != t.firstStreamKey) {
                            if (MultiSessionDrm()) {
                                FormatPtr copy(AMediaFormat_new());
                                if (!copy || AMediaFormat_copy(copy.get(), t.format) != AMEDIA_OK)
                                    return Fail("Could not prepare the protected decoder format.", media::PlaybackException::DrmSystemError);
                                t.reinitFormat = copy.release();
                                t.reinitProtection = Track::ProtectionChange{ true, t.streamProtection, key, item.minPresentationUs };
                                continue;
                            }
                            if (!LoadRotatedKeys(t, t.streamProtection, key)) return;
                        }
                    }
                    const ssize_t idx = AMediaCodec_dequeueInputBuffer(t.codec, 0);
                    if (idx < 0) return;
                    size_t capacity = 0;
                    std::uint8_t* buffer = AMediaCodec_getInputBuffer(t.codec, size_t(idx), &capacity);
                    if (!t.pendingConfig.empty()) {
                        const std::vector<std::uint8_t> csd = std::move(t.pendingConfig.front());
                        t.pendingConfig.erase(t.pendingConfig.begin());
                        const size_t n = buffer ? std::min(capacity, csd.size()) : 0;
                        if (n) std::memcpy(buffer, csd.data(), n);
                        AMediaCodec_queueInputBuffer(t.codec, size_t(idx), 0, n, 0, AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG);
                        continue;
                    }
                    if (item.kind == TrackReader::Item::Kind::End) {
                        AMediaCodec_queueInputBuffer(t.codec, size_t(idx), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        t.inputDone = true;
                        t.pending.reset();
                        return;
                    }
                    CaptionSample(t, item);
                    const size_t n = buffer ? std::min(capacity, item.data.size()) : 0;
                    if (n) std::memcpy(buffer, item.data.data(), n);
                    const auto pts = std::uint64_t(std::max<std::int64_t>(item.timeUs, 0));
                    if (item.encrypted) {
                        if (n != item.data.size()) return Fail("The protected sample exceeds its decoder buffer.", media::PlaybackException::DrmContentError);
                        if (!FeedProtected(t, size_t(idx), n, item.crypto.get(), pts)) return;
                    } else AMediaCodec_queueInputBuffer(t.codec, size_t(idx), 0, n, pts, 0);
                    t.fed = true;
                    t.pending.reset();
                }
            }

            // A renderer that is not ready (MediaCodecRenderer.isReady): its reader has nothing and
            // waits for the network, and it has nothing left to play either: no audio pending in
            // the sink (AudioRenderer's audioSink.hasPendingData), no video frame to show.
            bool StreamsStarving() const {
                for (const Track* t : { m_Video.get(), m_Audio.get() }) {
                    if (!t || !t->streamed || !t->codec || t->inputDone || t->pending || !t->sampleReader || !t->sampleReader->Starving()) continue;
                    if (t == m_Audio.get()) {
                        if (m_PendingPcmOffset < m_PendingPcm.size()) continue;
                        if (m_Stream && AAudioStream_getFramesWritten(m_Stream) - AAudioStream_getFramesRead(m_Stream) > m_SampleRate / 50) continue;
                        return true;
                    }
                    if (m_PendingVideo >= 0 || NowUs() - m_LastReleaseUs < 200'000) continue;
                    return true;
                }
                return false;
            }

            // --- a stream's text (HlsMediaPeriod's subtitle wrappers, DASH text adaptation sets) ---
            static bool TextSupported(const media::Format& f) {
                if (f.drmInitData) return false;
                using namespace media::stream::MimeTypes;
                return f.sampleMimeType == APPLICATION_TTML || f.sampleMimeType == APPLICATION_MP4VTT || f.sampleMimeType == TEXT_VTT;
            }
            // The player's text track: its own loader, from where playback is.
            void ApplyTextTrack(std::string group, int track, std::uint64_t generation) {
                m_TextStream.reset();
                m_TextPiece.reset();
                m_TextDelivered.clear();
                m_EmbeddedText.reset();
                m_EmbeddedTextParser.reset();
                m_MatroskaTrack = 0;
                m_InbandTrack = -1;
                m_StreamMp4Track = -1;
                m_ProgressiveCaptionInput.reset();
                m_ProgressiveCaptionPreroll = false;
                if (m_RemoteTsCaptions) m_RemoteTsCaptions->Restart(false);
                if (!m_Adaptive) m_InbandCaptions.reset();
                m_Mp4CaptionPlayback.reset();
                m_RemoteMp4Track.reset();
                if (m_RemoteMp4Captions) m_RemoteMp4Captions->Select({});
                m_MatroskaTextBusy = false;
                if (m_MatroskaText) m_MatroskaText->Select(0);
                if (m_RemoteMatroskaText) m_RemoteMatroskaText->Select(0);
                m_TextGroup = group;
                m_TextTrack = track;
                m_TextGeneration = generation;
                if (onCues) onCues({}, true, m_LoadId, m_TextGeneration, {});
                if (group.empty()) return;
                if (!m_Adaptive) {
                    if (!m_Source || track != 0) return;
                    if (m_ProgressiveCaptionVideo >= 0) for (std::size_t i = 0; i < m_InbandFormats.size(); ++i) {
                        if (group != "ts:cc:" + std::to_string(i)) continue;
                        m_InbandTrack = int(i);
                        RestartProgressiveCaptions();
                        return;
                    }
                    for (const auto& caption : m_Mp4Captions) {
                        if (group != "mp4cc:" + caption.format.id) continue;
                        m_Mp4CaptionPlayback = std::make_unique<media::stream::Mp4CaptionPlayback>(caption);
                        return;
                    }
                    for (std::size_t i = 0; i < m_RemoteMp4Formats.size(); ++i) {
                        if (group != "mp4cc:" + m_RemoteMp4Formats[i].id) continue;
                        m_RemoteMp4Track = i;
                        m_RemoteMp4Captions->Select(i);
                        return;
                    }
                    for (const auto& text : MatroskaTracks()) {
                        if (group != "mkv:" + text.format.id || !text.supported) continue;
                        m_MatroskaTrack = text.number;
                        RestartMatroskaText();
                        return;
                    }
                    for (std::size_t i = 0; i < m_Formats.size(); ++i) {
                        const auto& format = m_Formats[i];
                        if (group != "m" + std::to_string(i) || !IsTx3g(format.sampleMimeType)) continue;
                        m_EmbeddedText = OpenTrack(int(i));
                        if (!m_EmbeddedText) return;
                        m_EmbeddedTextParser = std::make_unique<media::Tx3gParser>(format.initializationData);
                        const auto positionUs = std::max<std::int64_t>(ClockUs(), 0);
                        m_EmbeddedTextReadThroughUs = media::kTimeUnset;
                        if (positionUs > 0) AMediaExtractor_seekTo(m_EmbeddedText->extractor, positionUs, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
                        return;
                    }
                    return;
                }
                const auto& groups = m_Adaptive->Groups();
                if (m_StreamMp4Captions && track == 0) {
                    const auto& video = groups[m_StreamSelection.videoGroup];
                    for (std::size_t i = 0; i < m_StreamMp4Formats.size(); ++i) {
                        if (group != video.id + ":mp4cc:" + m_StreamMp4Formats[i].id) continue;
                        m_StreamMp4Track = int(i);
                        if (auto cues = m_StreamMp4Captions->Current(m_StreamMp4Track); cues && onCues)
                            onCues({ std::move(*cues) }, false, m_LoadId, m_TextGeneration, media::CueReplacementBehavior::Replace);
                        return;
                    }
                }
                if (m_InbandCaptions && track == 0) {
                    const auto& video = groups[m_StreamSelection.videoGroup];
                    for (std::size_t i = 0; i < m_InbandFormats.size(); ++i) {
                        if (group != video.id + ":cc:" + std::to_string(i) || m_InbandFormats[i].drmInitData) continue;
                        m_InbandTrack = int(i);
                        if (auto cues = m_InbandCaptions->Current(m_InbandTrack); cues && onCues)
                            onCues({ std::move(*cues) }, false, m_LoadId, m_TextGeneration, media::CueReplacementBehavior::Replace);
                        return;
                    }
                }
                for (std::size_t i = 0; i < groups.size(); ++i) {
                    if (groups[i].id != group || groups[i].type != media::TrackType::Text) continue;
                    if (track < 0 || track >= int(groups[i].formats.size()) || !TextSupported(groups[i].formats[std::size_t(track)])) return;
                    media::stream::SegmentStream::Config config;
                    config.group = int(i);
                    config.tracks = { track };
                    m_TextStream = std::make_shared<media::stream::SegmentStream>(m_Adaptive, config);
                    m_TextStream->Start(m_Prepared ? ClockUs() : m_WindowStartUs);
                    return;
                }
            }
            void ProcessMp4Captions() {
                if (m_RemoteMp4Captions) {
                    auto update = m_RemoteMp4Captions->Poll(ClockUs());
                    if (update.formats) {
                        m_RemoteMp4Formats = std::move(*update.formats);
                        ReportTracks(m_SelectedVideo, m_SelectedAudio);
                    }
                    if (m_RemoteMp4Track && onCues) {
                        if (update.failed) onCues({}, true, m_LoadId, m_TextGeneration, {});
                        else if (update.cue)
                            onCues({ std::move(*update.cue) }, false, m_LoadId, m_TextGeneration, media::CueReplacementBehavior::Replace);
                    }
                    return;
                }
                if (!m_Mp4CaptionPlayback || !m_Source || !onCues) return;
                try {
                    if (auto cues = m_Mp4CaptionPlayback->Advance(ClockUs(), [&](auto offset, void* buffer, auto size) {
                        return ReadLocalSource(*m_Source, offset, buffer, size);
                    })) onCues({ std::move(*cues) }, false, m_LoadId, m_TextGeneration, media::CueReplacementBehavior::Replace);
                } catch (const std::exception&) {
                    m_Mp4CaptionPlayback.reset();
                    onCues({}, true, m_LoadId, m_TextGeneration, {});
                }
            }

            const std::vector<media::stream::MatroskaTextTrack>& MatroskaTracks() const {
                return m_MatroskaText ? m_MatroskaText->Tracks() : m_RemoteMatroskaTracks;
            }
            void RestartMatroskaText() {
                m_MatroskaReadThroughUs = media::kTimeUnset;
                if (m_RemoteMatroskaText) m_RemoteMatroskaText->Select(m_MatroskaTrack);
                else m_MatroskaTextBusy = m_MatroskaText && m_MatroskaText->Select(m_MatroskaTrack);
            }

            void ProcessMatroskaText() {
                if (m_RemoteMatroskaText) {
                    auto update = m_RemoteMatroskaText->Poll(ClockUs());
                    if (update.tracks) {
                        m_RemoteMatroskaTracks = std::move(*update.tracks);
                        ReportTracks(m_SelectedVideo, m_SelectedAudio);
                    }
                    if (m_MatroskaTrack && onCues && !update.cues.empty())
                        onCues(std::move(update.cues), false, m_LoadId, m_TextGeneration, {});
                    return;
                }
                if (!m_MatroskaTextBusy || !onCues) return;
                const auto now = ClockUs();
                if (m_MatroskaReadThroughUs > now) return;
                std::vector<media::CuesWithTiming> fresh;
                try {
                    // Advance a bounded slice between A/V decoder turns. Skip video/audio
                    // samples by their headers; only copy selected subtitle payloads.
                    m_MatroskaTextBusy = m_MatroskaText->ScanThrough(256, now, m_MatroskaReadThroughUs, fresh);
                } catch (const std::exception&) {
                    m_MatroskaTextBusy = false;
                }
                if (!fresh.empty()) onCues(std::move(fresh), false, m_LoadId, m_TextGeneration, {});
            }

            // TextRenderer with a separate progressive extractor, advancing through the current
            // sample and one future sample so the player's cue timer knows the next change.
            void ProcessEmbeddedText() {
                if (!m_EmbeddedText || m_EmbeddedText->inputDone || !onCues) return;
                const std::int64_t nowUs = ClockUs();
                if (m_EmbeddedTextReadThroughUs > nowUs) return;
                auto* extractor = m_EmbeddedText->extractor;
                std::vector<media::CuesWithTiming> fresh;
                std::vector<std::uint8_t> bytes;
                for (int guard = 0; guard < 16; ++guard) {
                    const std::int64_t timeUs = AMediaExtractor_getSampleTime(extractor);
                    const ssize_t size = AMediaExtractor_getSampleSize(extractor);
                    if (timeUs < 0 || size < 0) { m_EmbeddedText->inputDone = true; break; }
                    if ((AMediaExtractor_getSampleFlags(extractor) & AMEDIAEXTRACTOR_SAMPLE_FLAG_ENCRYPTED) == 0) {
                        bytes.resize(std::size_t(size));
                        if (bytes.empty()) {
                            fresh.emplace_back(std::vector<media::Cue>{}, timeUs, media::kTimeUnset);
                        } else if (AMediaExtractor_readSampleData(extractor, bytes.data(), bytes.size()) == size) {
                            try {
                                m_EmbeddedTextParser->Parse(bytes, media::SubtitleOutputOptions::AllCues(), [&](media::CuesWithTiming parsed) {
                                    // SubtitleTranscodingTrackOutput: tx3g sample-relative timing.
                                    const auto start = parsed.startTimeUs == media::kTimeUnset ? timeUs : timeUs + parsed.startTimeUs;
                                    fresh.emplace_back(std::move(parsed.cues), start, parsed.durationUs);
                                });
                            } catch (const std::exception&) {
                                // A malformed subtitle sample does not stop audio or video.
                            }
                        }
                    }
                    m_EmbeddedText->inputDone = !AMediaExtractor_advance(extractor);
                    m_EmbeddedTextReadThroughUs = timeUs;
                    if (m_EmbeddedText->inputDone || (timeUs > nowUs && AMediaExtractor_getSampleTime(extractor) != timeUs)) break;
                }
                if (!fresh.empty()) onCues(std::move(fresh), false, m_LoadId, m_TextGeneration, media::CueReplacementBehavior::Replace);
            }

            // Loaded text segments, parsed and placed on the period's timeline, to the player.
            void ProcessText() {
                if (!m_TextStream || !onCues) return;
                for (int guard = 0; guard < 16; ++guard) {
                    if (!m_TextPiece) {
                        m_TextPiece = m_TextStream->FirstPiece();
                        m_TextPieceDone = false;
                        if (!m_TextPiece) return;
                    }
                    if (!m_TextPieceDone) {
                        if (!m_TextPiece->IsComplete()) return;
                        std::optional<std::vector<media::CuesWithTiming>> cues = ParseText(*m_TextPiece);
                        if (!cues) return;   // its timestamp source has not started yet
                        std::vector<media::CuesWithTiming> fresh;
                        for (auto& c : *cues) {
                            if (m_TextPiece->Container() != media::stream::SegmentContainer::WebVtt) {
                                fresh.push_back(std::move(c));
                                continue;
                            }
                            // A cue repeated in the next segment (HLS lets segments overlap) shows once.
                            std::string key = std::to_string(c.startTimeUs) + "/" + std::to_string(c.endTimeUs);
                            for (const auto& cue : c.cues) key += "/" + cue.text.Text();
                            if (m_TextDelivered.insert(std::move(key)).second) fresh.push_back(std::move(c));
                        }
                        if (!fresh.empty()) {
                            using namespace media::stream::MimeTypes;
                            const auto& mime = m_TextPiece->GetFormat().sampleMimeType;
                            const bool sampleVtt = m_TextPiece->Container() == media::stream::SegmentContainer::Mp4 &&
                                                   (mime == APPLICATION_MP4VTT || mime == TEXT_VTT);
                            onCues(std::move(fresh), false, m_LoadId, m_TextGeneration,
                                   sampleVtt ? media::CueReplacementBehavior::Replace : media::CueReplacementBehavior::Merge);
                        }
                        m_TextPieceDone = true;
                    }
                    if (!m_TextPiece->Ended() || m_TextPiece->IsLast()) return;
                    m_TextPiece = m_TextPiece->Next();
                    m_TextPieceDone = false;
                }
            }
            // HLS WebvttExtractor: the first cue's time, moved by X-TIMESTAMP-MAP onto the MPEG-TS
            // timeline, through the discontinuity's timestamp adjuster; DASH: the period's offset.
            std::optional<std::vector<media::CuesWithTiming>> ParseText(media::stream::StreamPiece& piece) {
                std::vector<media::CuesWithTiming> cues;
                const std::int64_t size = piece.Size();
                const auto container = piece.Container();
                using media::stream::SegmentContainer;
                if (size <= 0 || (container != SegmentContainer::WebVtt && container != SegmentContainer::Ttml && container != SegmentContainer::Mp4))
                    return cues;
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
                if (piece.ReadAt(0, 0, bytes.data(), bytes.size()) != size) return cues;
                try {
                    if (container == SegmentContainer::Mp4) {
                        auto offset = piece.DashTimeOffsetUs();
                        if (const auto& adjuster = piece.Adjuster()) {
                            if (!adjuster->IsInitialized()) return std::nullopt;
                            offset = adjuster->GetTimestampOffsetUs();
                        }
                        const auto initSize = piece.InitializationSize();
                        const std::span<const std::uint8_t> data(bytes);
                        return media::stream::ParseMp4Text(data.first(initSize), data.subspan(initSize),
                                                          piece.MediaSourceOffset(), offset == media::kTimeUnset ? 0 : offset,
                                                          piece.GetFormat().sampleMimeType);
                    }
                    cues = container == SegmentContainer::Ttml ? media::TtmlParser().ParseAll(bytes) : media::WebvttParser().ParseAll(bytes);
                } catch (const std::exception&) {
                    return std::vector<media::CuesWithTiming>{};   // a segment that can't be parsed shows nothing
                }
                if (cues.empty()) return cues;
                std::int64_t offsetUs = 0;
                if (const auto& adjuster = piece.Adjuster()) {
                    if (!adjuster->IsInitialized()) return std::nullopt;
                    std::int64_t vttTimestampUs = 0, tsTimestampUs = 0;
                    const std::string text(bytes.begin(), bytes.end());
                    for (std::size_t at = 0, end; at < text.size(); at = end + 1) {
                        end = text.find('\n', at);
                        if (end == std::string::npos) end = text.size();
                        std::string line = text.substr(at, end - at);
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (at > 0 && line.empty()) break;   // the header ends
                        if (!line.starts_with("X-TIMESTAMP-MAP")) continue;
                        const std::size_t local = line.find("LOCAL:"), mpegts = line.find("MPEGTS:");
                        if (local == std::string::npos || mpegts == std::string::npos) return std::vector<media::CuesWithTiming>{};
                        const std::size_t localEnd = line.find(',', local);
                        vttTimestampUs = media::webvtt::ParseTimestampUs(line.substr(local + 6, localEnd == std::string::npos ? std::string::npos : localEnd - local - 6));
                        tsTimestampUs = media::stream::TimestampAdjuster::PtsToUs(std::stoll(line.substr(mpegts + 7)));
                    }
                    std::int64_t firstCueUs = cues.front().startTimeUs;
                    for (const auto& c : cues) firstCueUs = std::min(firstCueUs, c.startTimeUs);
                    const std::int64_t sampleTimeUs =
                        adjuster->AdjustTsTimestamp(media::stream::TimestampAdjuster::UsToWrappedPts(firstCueUs + tsTimestampUs - vttTimestampUs));
                    offsetUs = sampleTimeUs - firstCueUs;
                } else {
                    offsetUs = piece.TimeOffsetUs().value_or(piece.StartUs());
                }
                for (auto& c : cues) c = media::CuesWithTiming(std::move(c.cues), c.startTimeUs + offsetUs, c.durationUs);
                return cues;
            }

            bool StreamsBusy() const {
                if (m_Rtsp) return true;   // samples arrive without a wake-up
                if (!m_Adaptive) return (m_Mp4CaptionPlayback && m_Mp4CaptionPlayback->Due(m_ClockBaseUs)) ||
                                        (m_RemoteMp4Captions && m_RemoteMp4Captions->Busy()) ||
                                        (m_MatroskaTextBusy && m_MatroskaReadThroughUs <= m_ClockBaseUs) ||
                                        (m_ProgressiveCaptionInput && !m_ProgressiveCaptionInput->inputDone && m_ProgressiveCaptionNextUs <= m_ClockBaseUs + 250'000) ||
                                        (m_RemoteTsCaptions && m_RemoteTsCaptions->Busy()) ||
                                        (m_RemoteMatroskaText && m_RemoteMatroskaText->Busy());
                if (m_State.state == media::PlaybackState::Buffering) return true;
                // A subtitle can arrive after playback has paused and A/V has finished loading.
                // Keep consuming available text until its loader is caught up.
                if (m_TextStream) {
                    if (m_TextStream->IsLoading()) return true;
                    if (m_TextPiece) {
                        const auto& adjuster = m_TextPiece->Adjuster();
                        if (!m_TextPieceDone && m_TextPiece->IsComplete() && (!adjuster || adjuster->IsInitialized())) return true;
                        if (m_TextPieceDone && m_TextPiece->Next()) return true;
                    } else if (m_TextStream->FirstPiece() || (!m_TextStream->IsEnded() && m_TextStream->Error().empty())) {
                        return true;
                    }
                }
                for (const auto& st : { m_VideoStream, m_AudioStream })
                    if (st && st->IsLoading()) return true;
                return false;
            }

            std::string StreamError() const {
                for (const auto& s : { m_VideoStream, m_AudioStream })
                    if (s)
                        if (std::string e = s->Error(); !e.empty()) return e;
                return {};
            }
            bool StreamsEnded() const {
                if (m_Rtsp) return m_Rtsp->BufferedPositionUs() == INT64_MIN;   // loading finished
                for (const auto& s : { m_VideoStream, m_AudioStream })
                    if (s && !s->IsEnded()) return false;
                return true;
            }
            // How far every stream is loaded (kTimeUnset while one has nothing).
            std::int64_t StreamsBufferedUs() const {
                if (m_Rtsp) {
                    const std::int64_t b = m_Rtsp->BufferedPositionUs();
                    return b == INT64_MIN ? media::stream::kTimeUnset : b;
                }
                std::int64_t buffered = INT64_MAX;
                for (const auto& s : { m_VideoStream, m_AudioStream }) {
                    if (!s || s->IsEnded()) continue;
                    const std::int64_t b = s->BufferedPositionUs();
                    if (b == media::stream::kTimeUnset) return media::stream::kTimeUnset;
                    buffered = std::min(buffered, b);
                }
                return buffered == INT64_MAX ? media::stream::kTimeUnset : buffered;
            }
            // DefaultLoadControl.shouldStartPlayback: 2.5 s loaded ahead (5 s after a rebuffer, at
            // most half a live stream's target offset), or everything.
            // A track of a web file waits for data, and has nothing left to play.
            bool Starved() {
                constexpr std::int64_t kHeldUs = 100'000;   // by the decoder and the output, which do not end
                for (Track* t : { m_Video.get(), m_Audio.get() })
                    if (t && t->starved && t->codec && !t->inputDone && t->fedUs - kHeldUs <= ClockUs()) return true;
                return false;
            }
            bool StreamsReadyToPlay() const {
                if ((!m_Adaptive && !m_Rtsp) || StreamsEnded()) return true;
                if (StreamsStarving()) return false;
                const std::int64_t buffered = StreamsBufferedUs();
                if (buffered == media::stream::kTimeUnset) return false;
                std::int64_t minUs = m_Rebuffering ? 5'000'000 : 2'500'000;
                // The speed control's target (unset without one: DefaultLoadControl's
                // targetLiveOffsetUs).
                const std::int64_t targetLiveOffsetUs = LiveControlled() ? m_LiveSpeedControl.GetTargetLiveOffsetUs() : media::stream::kTimeUnset;
                if (targetLiveOffsetUs != media::stream::kTimeUnset) minUs = std::min(minUs, targetLiveOffsetUs / 2);
                minUs = std::int64_t(double(minUs) * Speed());
                return buffered - m_ClockBaseUs >= minUs;
            }
            // A live window moves as the playlists refresh: positions follow it once a second.
            void RefreshWindow() {
                const std::int64_t now = NowUs();
                if (now - m_WindowCheckedUs < 1'000'000) return;
                m_WindowCheckedUs = now;
                const media::stream::StreamWindow w = m_Adaptive->Window();
                if (!w.dynamic) {
                    if (m_DurationUs < 0 && w.durationUs != media::stream::kTimeUnset) {
                        // A live stream that ended (its end tag arrived).
                        m_DurationUs = w.startUs + w.durationUs;
                    }
                }
                m_WindowStartUs = w.startUs;
                ApplyLiveWindow(w);
                m_State.durationMs = w.durationUs == media::stream::kTimeUnset ? -1 : w.durationUs / 1000;
            }

            // --- live playback speed ------------------------------------------------------------
            void ApplyLiveWindow(const media::stream::StreamWindow& w) {
                m_LiveWindow = w;
                if (LiveControlled()) m_LiveSpeedControl.SetLiveConfiguration(*w.liveConfiguration);
            }
            // ExoPlayerImplInternal.shouldUseLivePlaybackSpeedControl: a live, moving window whose
            // wall-clock start is known.
            bool LiveControlled() const {
                return m_Adaptive && m_LiveWindow.liveConfiguration && m_LiveWindow.dynamic && m_LiveWindow.windowStartTimeMs != media::stream::kTimeUnset;
            }
            // getLiveOffsetUs: wall-clock now (the server's) less the time at periodUs.
            std::int64_t LiveOffsetUs(std::int64_t periodUs) const {
                const std::int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                return (nowMs + m_LiveWindow.serverClockOffsetMs - m_LiveWindow.windowStartTimeMs) * 1000 - (periodUs - m_LiveWindow.startUs);
            }
            // The speed playback runs at: the player's, else (at 1) the live speed control's.
            float Speed() const { return m_Params.speed == 1.f ? m_LiveSpeed : m_Params.speed; }
            // ExoPlayerImplInternal.doSomeWork: while playing a live stream at the player's unit
            // speed, the speed control's speed; else 1.
            void UpdateLiveSpeed() {
                std::optional<float> wanted;
                if (!LiveControlled() || m_Params.speed != 1.f) {
                    wanted = 1.f;
                } else if (m_PlayingWanted && m_State.state == media::PlaybackState::Ready) {
                    const std::int64_t now = ClockUs();
                    const std::int64_t buffered = StreamsBufferedUs();
                    const std::int64_t bufferedDurationUs = buffered == media::stream::kTimeUnset ? 0 : std::max<std::int64_t>(buffered - now, 0);
                    wanted = m_LiveSpeedControl.GetAdjustedPlaybackSpeed(LiveOffsetUs(now), bufferedDurationUs);
                }
                if (!wanted || *wanted == (m_SpeedAfterDrain ? *m_SpeedAfterDrain : m_LiveSpeed)) return;
                if (m_Params.speed != 1.f) {   // not in use: no audio to change
                    m_LiveSpeed = *wanted;
                    m_SpeedAfterDrain.reset();
                    return;
                }
                // DefaultAudioSink.setAudioProcessorPlaybackParameters: written audio is drained
                // first so the frame where the new speed starts is known.
                if (m_Audio && m_Stream && m_AudioBaseFrame >= 0) {
                    m_SpeedAfterDrain = *wanted;
                    return;
                }
                SetSpeedNow(*wanted);
            }
            void SetSpeedNow(float speed) {
                // The standalone clock goes on from where it is at the new speed.
                m_ClockBaseUs = ClockUs();
                m_ClockRealUs = NowUs();
                m_LiveSpeed = speed;
                m_SpeedAfterDrain.reset();
                m_SpeedDrained = false;
                if (m_Audio) ConfigureSonic();
            }
            // Between decoded buffers, once Sonic has given out what it held: the new speed, with
            // a checkpoint where its audio starts (applyAudioProcessorPlaybackParametersAndSkipSilence).
            bool ApplySpeedAfterDrain() {
                if (Stretching() && !m_SpeedDrained) {
                    m_SpeedDrained = true;
                    m_Sonic.QueueEndOfStream();
                    m_PendingPcm.clear();
                    m_PendingPcmOffset = 0;
                    m_Sonic.GetOutput(m_PendingPcm);
                    if (m_Volume < 1) for (auto& v : m_PendingPcm) v = std::int16_t(float(v) * m_Volume);
                    if (!m_PendingPcm.empty()) return false;   // written first
                }
                const float speed = *m_SpeedAfterDrain;
                if (m_Stream && m_AudioBaseFrame >= 0) m_AudioCheckpoints.push_back({ speed, m_PcmEndUs, AAudioStream_getFramesWritten(m_Stream) });
                SetSpeedNow(speed);
                return true;
            }
            void SeekToDefaultPosition() {
                std::int64_t us = 0;
                if (m_Adaptive) {
                    const media::stream::StreamWindow w = m_Adaptive->Window();
                    m_WindowStartUs = w.startUs;
                    ApplyLiveWindow(w);
                    us = w.startUs + w.defaultPositionUs;
                }
                Seek(us);
                if (LiveControlled()) m_LiveSpeedControl.SetTargetLiveOffsetOverrideUs(media::stream::kTimeUnset);
            }
            void SeekWithLiveOverride(std::int64_t us) {
                Seek(us);
                if (LiveControlled()) m_LiveSpeedControl.SetTargetLiveOffsetOverrideUs(LiveOffsetUs(us));
            }

            // --- tracks ---------------------------------------------------------------------------
            // A track's Format from the extractor (its id the container's track id, else n + 1).
            static bool IsTx3g(std::string_view mime) {
                return mime == "text/3gpp-tt" || mime == "text/3gpp" || mime == "application/x-quicktime-tx3g";
            }

            // MPEG4Extractor returns the full tx3g atoms in TEXT_FORMAT_DATA rather than
            // Media3's sample entry payload. Strip the atom and SampleEntry headers.
            static void ReadTx3gInitializationData(AMediaFormat* f, media::Format& format) {
                void* ptr = nullptr;
                std::size_t size = 0;
                if (!AMediaFormat_getBuffer(f, AMEDIAFORMAT_KEY_TEXT_FORMAT_DATA, &ptr, &size) || !ptr) return;
                auto data = std::span(static_cast<const std::uint8_t*>(ptr), size);
                while (data.size() >= 16) {
                    const auto length = (std::uint32_t(data[0]) << 24) | (std::uint32_t(data[1]) << 16) |
                                        (std::uint32_t(data[2]) << 8) | data[3];
                    if (length < 16 || length > data.size()) break;
                    if (std::memcmp(data.data() + 4, "tx3g", 4) == 0)
                        format.initializationData.emplace_back(data.begin() + 16, data.begin() + length);
                    data = data.subspan(length);
                }
            }

            static media::Format FormatOf(AMediaFormat* f, int index) {
                media::Format out;
                const char* s = nullptr;
                if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &s) && s) out.sampleMimeType = s;
                if (IsTx3g(out.sampleMimeType)) {
                    out.cueReplacementBehavior = media::CueReplacementBehavior::Replace;
                    ReadTx3gInitializationData(f, out);
                }
                if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_LANGUAGE, &s) && s && std::strcmp(s, "und") != 0) out.language = media::NormalizeLanguageCode(s);
                std::int32_t v = 0;
                out.id = std::to_string(AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_TRACK_ID, &v) ? v : index + 1);
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_BIT_RATE, &v) && v > 0) out.bitrate = v;
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &v) && v > 0) out.channelCount = v;
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &v) && v > 0) out.sampleRate = v;
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &v) && v > 0) out.width = v;
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &v) && v > 0) out.height = v;
                float rate = 0;
                if (AMediaFormat_getFloat(f, AMEDIAFORMAT_KEY_FRAME_RATE, &rate) && rate > 0) out.frameRate = rate;
                else if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, &v) && v > 0) out.frameRate = float(v);
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_IS_DEFAULT, &v) && v) out.selectionFlags |= media::kSelectionFlagDefault;
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_IS_FORCED_SUBTITLE, &v) && v) out.selectionFlags |= media::kSelectionFlagForced;
                if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_IS_AUTOSELECT, &v) && v) out.selectionFlags |= media::kSelectionFlagAutoselect;
                return out;
            }
            // Which of the media's tracks play, by the track selection parameters: an override, else
            // the first video track and the audio track AudioTrackInfo ranks first. Embedded text
            // tracks are listed but not played.
            std::pair<int, int> SelectTracks() const {
                auto pick = [&](media::TrackType type, auto&& otherwise) -> int {
                    if (m_TrackSelection.disabledTrackTypes.contains(type)) return -1;
                    if (auto o = media::OverrideForType(m_TrackSelection, type)) {
                        for (std::size_t i = 0; i < m_Formats.size(); ++i)
                            if (m_Types[i] == type && o->groupId == "m" + std::to_string(i)) return o->track == 0 ? int(i) : -1;
                    }
                    return otherwise();
                };
                const int video = pick(media::TrackType::Video, [&] {
                    // DefaultTrackSelector.selectVideoTrack: each of the file's video tracks is a group.
                    std::vector<std::vector<media::Format>> groups;
                    std::vector<std::vector<int>> support;
                    std::vector<int> indices;
                    for (std::size_t i = 0; i < m_Formats.size(); ++i)
                        if (m_Types[i] == media::TrackType::Video) {
                            groups.push_back({ m_Formats[i] });
                            support.push_back({ DecoderSupportForLoad(m_Formats[i]) });
                            indices.push_back(int(i));
                        }
                    const media::VideoSelection v = media::SelectVideoTracks(groups, support, m_TrackSelection, std::nullopt, DisplayModeSize());
                    return v.group >= 0 ? indices[std::size_t(v.group)] : -1;
                });
                const int audio = pick(media::TrackType::Audio, [&] {
                    std::vector<media::Format> formats;
                    std::vector<int> indices;
                    for (std::size_t i = 0; i < m_Formats.size(); ++i)
                        if (m_Types[i] == media::TrackType::Audio) {
                            formats.push_back(m_Formats[i]);
                            indices.push_back(int(i));
                        }
                    const int best = media::SelectAudioTrack(formats, std::vector<bool>(formats.size(), true), m_TrackSelection, ui::PlatformLocaleList());
                    return best < 0 ? -1 : indices[std::size_t(best)];
                });
                return { video, audio };
            }
            void ReportTracks(int video, int audio) {
                m_SelectedVideo = video;
                m_SelectedAudio = audio;
                m_State.tracks = {};
                for (std::size_t i = 0; i < m_Formats.size(); ++i) {
                    media::Tracks::Group g;
                    g.id = "m" + std::to_string(i);
                    g.type = m_Types[i];
                    g.formats = { m_Formats[i] };
                    g.trackSupported = { m_Types[i] == media::TrackType::Video || m_Types[i] == media::TrackType::Audio ||
                                         IsTx3g(m_Formats[i].sampleMimeType) };
                    g.trackSelected = { int(i) == video || int(i) == audio };
                    m_State.tracks.groups.push_back(std::move(g));
                }
                for (std::size_t i = 0; i < m_InbandFormats.size(); ++i)
                    m_State.tracks.groups.push_back({ .id = "ts:cc:" + std::to_string(i), .type = media::TrackType::Text,
                                                     .formats = { m_InbandFormats[i] }, .trackSupported = { m_ProgressiveCaptionVideo >= 0 }, .trackSelected = { false } });
                const auto reportMp4Caption = [&](const auto& format) {
                    m_State.tracks.groups.push_back({ .id = "mp4cc:" + format.id, .type = media::TrackType::Text,
                                                     .formats = { format }, .trackSupported = { true }, .trackSelected = { false } });
                };
                for (const auto& track : m_Mp4Captions) reportMp4Caption(track.format);
                for (const auto& format : m_RemoteMp4Formats) reportMp4Caption(format);
                for (const auto& track : MatroskaTracks()) {
                    m_State.tracks.groups.push_back({ .id = "mkv:" + track.format.id, .type = media::TrackType::Text,
                                                     .formats = { track.format }, .trackSupported = { track.supported }, .trackSelected = { false } });
                }
            }
            // New preferences: when the chosen tracks change, the media opens again where it is.
            void ApplyTrackSelection(media::TrackSelectionParameters p) {
                m_TrackSelection = std::move(p);
                if (!m_Prepared) return;
                if (m_Adaptive) {
                    // New groups or tracks: the streams start again where playback is, with the
                    // manifest already loaded.
                    const StreamSelection selection = SelectStreamGroups();
                    if (selection == m_StreamSelection) return;
                    const std::int64_t now = ClockUs();
                    std::shared_ptr<media::stream::AdaptiveSource> source = m_Adaptive;
                    Close();
                    m_State = {};
                    m_State.playWhenReady = m_PlayingWanted;
                    OpenAdaptive(m_Uri, 0, std::move(source), now);
                    return;
                }
                const auto [video, audio] = SelectTracks();
                if (video == m_SelectedVideo && audio == m_SelectedAudio) return;
                const std::int64_t now = std::max<std::int64_t>(ClockUs(), 0);
                Open(m_Uri, now);
            }

            // --- position and seeking -----------------------------------------------------------
            // SonicAudioProcessor for speed and pitch (it passes audio through at the defaults).
            void ConfigureSonic() {
                m_Sonic.Configure(std::max(m_SampleRate, 1), std::max(m_Channels, 1), Speed(), m_Params.pitch);
                m_SonicEnded = false;
                m_SonicFirst = true;
            }
            // Not when there is no audio output (the sound's time passes on the standalone clock).
            bool Stretching() const { return m_Sonic.IsActive() && (m_Stream || !m_AudioOpened); }
            // New playback parameters: from where playback is, with nothing queued at the old speed.
            void ApplyParameters(const media::PlaybackParameters& p) {
                const std::int64_t now = m_Prepared ? ClockUs() : 0;
                m_Params = p;
                m_LiveSpeed = 1.f;
                m_SpeedAfterDrain.reset();
                if (m_Audio) ConfigureSonic();
                if (m_Prepared) {
                    Seek(std::max<std::int64_t>(now, 0));
                    // Ready again starts the stream anew (SetPlaying(m_PlayingWanted)).
                    m_Playing = false;
                }
            }

            void StartFrom(std::int64_t us) {
                // A speed waiting for the audio to drain applies at once: nothing is queued.
                if (m_SpeedAfterDrain) {
                    m_LiveSpeed = *std::exchange(m_SpeedAfterDrain, std::nullopt);
                    if (m_Audio) ConfigureSonic();
                }
                m_SpeedDrained = false;
                m_AudioCheckpoints.clear();
                m_AllowDiscontinuity = true;
                m_Rebase = false;
                m_Sonic.Flush();
                m_SonicEnded = false;
                m_SonicFirst = true;
                m_ClockBaseUs = us;
                m_ClockRealUs = NowUs();
                m_AudioBaseFrame = -1;
                m_AudioPlayedOut = false;
                m_FirstFrameRendered = false;
                m_AudioReady = !m_Audio;
                m_PendingPcm.clear();
                m_PendingPcmOffset = 0;
                m_State.state = media::PlaybackState::Buffering;
                m_LastReleaseUs = NowUs();
            }

            // tellSource false: the source moved by itself (an RTSP discontinuity).
            void Seek(std::int64_t us, bool tellSource = true, bool loops = false) {
                m_PendingVideo = -1;
                if (!loops) {
                    // Not playing until it does so from there: finding the place in a web file can take a while.
                    m_State.state = media::PlaybackState::Buffering;
                    SetPlaying(m_PlayingWanted);
                    if (m_Source && m_Source->web) {
                        m_ClockBaseUs = us;
                        Report();
                    }
                }
                // Streams load again from the segment containing the position.
                // The readers stop before their pieces go; they start again on the new ones.
                for (Track* t : { m_Video.get(), m_Audio.get() })
                    if (t && t->streamed) t->sampleReader.reset();
                // HlsMediaPeriod.seekToUs: the timestamp adjusters start again with the new chunks.
                if (m_Adaptive) m_Adaptive->Adjusters().Reset();
                if (m_Rtsp && tellSource) m_Rtsp->SeekToUs(us);
                if (m_VideoStream) m_VideoStream->Start(us);
                if (m_AudioStream && m_AudioStream != m_VideoStream) m_AudioStream->Start(us);
                if (m_TextStream) {
                    m_TextStream->Start(us);
                    m_TextPiece.reset();
                    m_TextDelivered.clear();
                    if (onCues) onCues({}, true, m_LoadId, m_TextGeneration, {});
                }
                if (m_MatroskaTrack) {
                    RestartMatroskaText();
                    if (onCues) onCues({}, true, m_LoadId, m_TextGeneration, {});
                }
                if (m_InbandCaptions) {
                    if (m_ProgressiveCaptionVideo >= 0) RestartProgressiveCaptions();
                    else m_InbandCaptions->Reset();
                    m_InbandDiscontinuity.reset();
                    if (m_InbandTrack >= 0 && onCues) onCues({}, true, m_LoadId, m_TextGeneration, {});
                }
                if (m_StreamMp4Captions) {
                    m_StreamMp4Piece.reset();
                    m_StreamMp4Captions->Reset();
                    if (m_StreamMp4Track >= 0 && onCues) onCues({}, true, m_LoadId, m_TextGeneration, {});
                }
                if (m_Mp4CaptionPlayback || m_RemoteMp4Track) {
                    if (m_Mp4CaptionPlayback) m_Mp4CaptionPlayback->Reset();
                    if (m_RemoteMp4Track) m_RemoteMp4Captions->Select(m_RemoteMp4Track);
                    if (onCues) onCues({}, true, m_LoadId, m_TextGeneration, {});
                }
                if (m_EmbeddedText) {
                    AMediaExtractor_seekTo(m_EmbeddedText->extractor, us, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
                    m_EmbeddedText->inputDone = false;
                    m_EmbeddedTextParser->Reset();
                    m_EmbeddedTextReadThroughUs = media::kTimeUnset;
                    if (onCues) onCues({}, true, m_LoadId, m_TextGeneration, {});
                }
                for (Track* t : { m_Video.get(), m_Audio.get() }) {
                    if (!t) continue;
                    if (t->streamed) {
                        t->sampleReader = t->makeReader();
                        t->pending.reset();
                        t->pendingConfig.clear();
                        if (t->reinitFormat) AMediaFormat_delete(t->reinitFormat);
                        t->reinitFormat = nullptr;
                        t->reinitProtection.reset();
                    } else {
                        SeekProgressiveTrack(*t, us);
                    }
                    if (t->codec && (t->fed || t->inputDone)) {
                        // A flush before the first output format can discard the codec-specific
                        // data queued at startup. Recreate the decoder to submit that data again.
                        if (t->codecHasOutputFormat) {
                            AMediaCodec_flush(t->codec);
                        } else {
                            t->ReleaseCodec();
                            if (!(t == m_Video.get() ? CreateVideoCodec() : CreateAudioCodec())) return;
                        }
                    }
                    t->fed = t->starved = false;
                    t->fedUs = us;
                    t->fetch = { .samples = t->video ? 1 : 64 };
                    t->inputDone = t->outputDone = false;
                    t->seekTargetUs = us;
                }
                m_Rebuffering = false;
                if (m_Stream) {
                    AAudioStream_requestPause(m_Stream);
                    AAudioStream_requestFlush(m_Stream);
                    m_StreamStarted = false;
                }
                StartFrom(us);
            }

            // Everything there is to hear was decoded and handed to the output.
            bool AudioDone() const {
                return !m_Audio || (m_Audio->outputDone && m_PendingPcmOffset >= m_PendingPcm.size() && (!Stretching() || m_SonicEnded));
            }

            // The media time: the audio's while it plays, else the standalone clock.
            std::int64_t ClockUs() {
                if (m_Playing && m_Stream && m_StreamStarted && m_AudioBaseFrame >= 0 && !m_AudioPlayedOut) {
                    std::int64_t frame = 0, time = 0, played = 0;   // played: the output's frame now
                    // Only a timestamp taken since the stream (re)started: after a pause or flush
                    // AAudio still reports the last one, from before.
                    if (AAudioStream_getTimestamp(m_Stream, CLOCK_MONOTONIC, &frame, &time) == AAUDIO_OK && frame > m_AudioBaseFrame
                        && time >= m_StreamStartNs) {
                        played = frame + (NowNs() - time) * m_SampleRate / 1'000'000'000;
                    } else {
                        // AudioTrackPositionTracker without a timestamp yet: the playback head (the
                        // frames read), and until it moves, the position where the audio starts,
                        // not real time (which runs ahead of the output's latency, then jumps back).
                        played = std::max<std::int64_t>(AAudioStream_getFramesRead(m_Stream), m_AudioBaseFrame);
                    }
                    // DefaultAudioSink.applyMediaPositionParameters: audio at a new speed plays
                    // from its checkpoint on; until then, the old speed's.
                    while (!m_AudioCheckpoints.empty() && played >= m_AudioCheckpoints.front().frame) {
                        const AudioCheckpoint& c = m_AudioCheckpoints.front();
                        m_AudioBaseFrame = c.frame;
                        m_AudioBasePtsUs = c.mediaUs;
                        m_AudioBaseSpeed = c.speed;
                        m_AudioCheckpoints.pop_front();
                    }
                    const std::int64_t playoutUs = (played - m_AudioBaseFrame) * 1'000'000 / m_SampleRate;
                    // Time-stretched audio: the media time it played (getMediaDuration); audio
                    // processed before a speed change: scaled by its speed.
                    std::int64_t us = m_AudioBasePtsUs + (!m_AudioCheckpoints.empty() ? std::int64_t(double(playoutUs) * m_AudioBaseSpeed)
                                                          : Stretching()                ? m_Sonic.MediaDuration(playoutUs)
                                                                                        : playoutUs);
                    // MediaCodecAudioRenderer.updateCurrentPosition: never backwards, except
                    // after a discontinuity (a seek or a new start).
                    if (!m_AllowDiscontinuity) us = std::max(us, m_AudioPositionUs);
                    m_AllowDiscontinuity = false;
                    m_AudioPositionUs = us;
                    // The standalone clock follows, to take over without a jump.
                    m_ClockBaseUs = us;
                    m_ClockRealUs = NowUs();
                    // DefaultMediaClock.shouldUseStandaloneClock: the sound ended before the
                    // picture. The output's position stays at its last frame.
                    if (AudioDone() && played >= AAudioStream_getFramesWritten(m_Stream)) m_AudioPlayedOut = true;
                    return us;
                }
                // StandaloneMediaClock: real time at the playback speed.
                return m_Playing && m_State.state == media::PlaybackState::Ready
                           ? m_ClockBaseUs + std::int64_t(double(NowUs() - m_ClockRealUs) * Speed())
                           : m_ClockBaseUs;
            }

            void SetPlaying(bool play) {
                bool started = play && m_State.state == media::PlaybackState::Ready;
                if (started == m_Playing) return;
                m_ClockBaseUs = ClockUs();
                m_ClockRealUs = NowUs();
                m_Playing = started;
                if (m_Stream) {
                    if (started) {
                        AAudioStream_requestStart(m_Stream);
                        m_StreamStarted = true;
                        m_StreamStartNs = NowNs();
                    } else {
                        AAudioStream_requestPause(m_Stream);
                        m_StreamStarted = false;
                    }
                }
            }

            // --- decoding ------------------------------------------------------------------------
            bool FeedProtected(Track& t, std::size_t slot, std::size_t payload, AMediaCodecCryptoInfo* info, std::uint64_t pts) {
                if (!SessionFor(t) || !t.drmProtected || !info) {
                    Fail("The protected sample has no authenticated crypto metadata.", media::PlaybackException::DrmContentError);
                    return false;
                }
                const auto subsamples = AMediaCodecCryptoInfo_getNumSubSamples(info);
                t.clearSizes.resize(subsamples);
                t.encryptedSizes.resize(subsamples);
                bool valid = subsamples && AMediaCodecCryptoInfo_getClearBytes(info, t.clearSizes.data()) == AMEDIA_OK &&
                    AMediaCodecCryptoInfo_getEncryptedBytes(info, t.encryptedSizes.data()) == AMEDIA_OK;
                for (std::size_t i = 0; i < subsamples && valid; ++i) {
                    if (t.clearSizes[i] > payload) { valid = false; break; }
                    payload -= t.clearSizes[i];
                    if (t.encryptedSizes[i] > payload) { valid = false; break; }
                    payload -= t.encryptedSizes[i];
                }
                if (!valid || payload) {
                    Fail("The protected sample's crypto sizes do not match the payload.", media::PlaybackException::DrmContentError);
                    return false;
                }
                const auto result = AMediaCodec_queueSecureInputBuffer(t.codec, slot, 0, info, pts, 0);
                if (result == AMEDIA_OK) return true;
                const auto code = result == AMEDIA_DRM_LICENSE_EXPIRED ? media::PlaybackException::DrmLicenseExpired : SessionFor(t)->DecryptionError();
                Fail(code == media::PlaybackException::DrmLicenseExpired        ? "The DRM license has expired."
                     : code == media::PlaybackException::DrmDisallowedOperation ? "The DRM license does not allow this output."
                                                                                : "Android could not decrypt the protected sample.", code);
                return false;
            }

            Source::Reader* WebReader(const Track& t) const {
                if (!m_Source || !m_Source->web || t.streamed) return nullptr;
                const auto found = m_Source->readers.find(t.dataSource);
                return found == m_Source->readers.end() ? nullptr : found->second.get();
            }
            // Whether the track's next samples have arrived. The extractor would wait for them, and
            // the player with it.
            bool HasArrived(Track& t) {
                constexpr std::uint64_t kLeast = 4 << 10, kAgain = 32 << 10, kMost = 512 << 10;
                auto* reader = WebReader(t);
                if (!reader) return true;
                // The extractor has it; stepping past the last one takes the next.
                if (!t.starved && t.fetch.taken + 1 < t.fetch.samples) return true;
                const auto needed = std::clamp(t.fetch.bytes + t.fetch.bytes / 4, t.starved ? kAgain : kLeast, kMost);
                t.starved = !m_Source->web->Ready(reader->at, needed);
                return !t.starved;
            }
            void CountFetched(Track& t) {
                auto* reader = WebReader(t);
                if (!reader) return;
                if (const auto at = reader->at.load(); at != t.fetch.at) {
                    if (t.fetch.at) t.fetch = { .at = at, .bytes = at > t.fetch.at ? at - t.fetch.at : 0, .samples = t.fetch.taken };
                    else t.fetch.at = at;
                    t.fetch.taken = 0;
                }
                ++t.fetch.taken;
            }

            void FeedInput(Track& t) {
                if (!t.codec) return FeedCaptionVideoWithoutSurface(t);
                if (t.streamed) return FeedStreamInput(t);
                for (int i = 0; i < 4 && !t.inputDone; ++i) {
                    if (!HasArrived(t)) return;
                    bool encrypted = t.webm || EncryptedSample(t.extractor) || (t.drmProtected && !t.samplesMarked);
                    if (encrypted && (!SessionFor(t) || !t.drmProtected)) return ProtectionError();
                    ssize_t idx = AMediaCodec_dequeueInputBuffer(t.codec, 0);
                    if (idx < 0) return;
                    size_t capacity = 0;
                    std::uint8_t* buffer = AMediaCodec_getInputBuffer(t.codec, size_t(idx), &capacity);
                    ssize_t size = buffer ? AMediaExtractor_readSampleData(t.extractor, buffer, capacity) : -1;
                    if (size < 0) {
                        // An extractor takes a file that breaks off for one that ended.
                        if (WebReader(t) && m_Source->web->LastError() != media::stream::HttpCachedSource::Error::None) return FailWeb();
                        AMediaCodec_queueInputBuffer(t.codec, size_t(idx), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        t.inputDone = true;
                        return;
                    }
                    // A negative time (gapless priming before the edit list's start) cannot be a
                    // buffer's time: it decodes at 0.
                    const auto pts = std::uint64_t(std::max<std::int64_t>(AMediaExtractor_getSampleTime(t.extractor), 0));
                    media_status_t queued;
                    CryptoInfo info;
                    if (t.webm && std::size_t(size) <= capacity) {
                        if (auto frame = media::stream::ParseWebmFrame({ buffer, std::size_t(size) })) {
                            encrypted = frame->encrypted;
                            if (encrypted) info = WebmCryptoInfo(*t.webm, *frame);
                            size -= ssize_t(frame->dataOffset);
                            std::memmove(buffer, buffer + frame->dataOffset, std::size_t(size));
                        }
                    }
                    if (encrypted) {
                        if (!t.webm) info = SampleCrypto(t.extractor, SampleCipher(t.format));
                        if (std::size_t(size) > capacity)
                            return Fail("The protected sample exceeds its decoder buffer.", media::PlaybackException::DrmContentError);
                        if (!FeedProtected(t, size_t(idx), std::size_t(size), info.get(), pts)) return;
                        queued = AMEDIA_OK;
                    } else queued = AMediaCodec_queueInputBuffer(t.codec, size_t(idx), 0, size_t(size), pts, 0);
                    if (queued == AMEDIA_OK) t.fed = true;
                    t.fedUs = std::int64_t(pts);
                    CountFetched(t);
                    AMediaExtractor_advance(t.extractor);
                }
            }

            void OpenAudio() {
                CloseAudio();
                // A new output mid-stream (DISCONNECTED): the position goes on from where the old
                // one got to, counted in the new stream's frames.
                if (m_AudioBaseFrame >= 0) {
                    m_AudioBaseFrame = -1;
                    m_Rebase = true;
                }
                m_AudioCheckpoints.clear();
                AAudioStreamBuilder* b = nullptr;
                if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return;
                AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
                AAudioStreamBuilder_setChannelCount(b, m_Channels);
                AAudioStreamBuilder_setSampleRate(b, m_SampleRate);
                AAudioStreamBuilder_setUsage(b, aaudio_usage_t(m_Usage.load()));
                AAudioStreamBuilder_setAllowedCapturePolicy(b, aaudio_allowed_capture_policy_t(m_CapturePolicy.load()));
                // AAudioStreamBuilder_setSpatializationBehavior: API 32, above kiln's minimum.
                using SetSpatialization = void (*)(AAudioStreamBuilder*, aaudio_spatialization_behavior_t);
                static const auto setSpatialization = reinterpret_cast<SetSpatialization>(dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setSpatializationBehavior"));
                if (setSpatialization)
                    setSpatialization(b, m_Spatialization.load() == 1 ? AAUDIO_SPATIALIZATION_BEHAVIOR_NEVER : AAUDIO_SPATIALIZATION_BEHAVIOR_AUTO);
                const int content = m_ContentType.load();
                AAudioStreamBuilder_setContentType(b, content ? aaudio_content_type_t(content) : m_Video ? AAUDIO_CONTENT_TYPE_MOVIE : AAUDIO_CONTENT_TYPE_MUSIC);
                if (AAudioStreamBuilder_openStream(b, &m_Stream) != AAUDIO_OK) {
                    m_Stream = nullptr;
                    __android_log_print(ANDROID_LOG_WARN, "kiln", "media: no audio output; playing without sound");
                }
                AAudioStreamBuilder_delete(b);
                m_StreamStarted = false;
                if (m_Stream && m_Playing) {
                    AAudioStream_requestStart(m_Stream);
                    m_StreamStarted = true;
                    m_StreamStartNs = NowNs();
                }
            }
            void CloseAudio() {
                if (m_Stream) AAudioStream_close(m_Stream);
                m_Stream = nullptr;
                m_StreamStarted = false;
                m_AudioOpened = false;
            }

            void DrainAudio() {
                Track& t = *m_Audio;
                while (m_PendingPcmOffset >= m_PendingPcm.size() && !t.outputDone) {
                    if (m_SpeedAfterDrain && !ApplySpeedAfterDrain()) break;
                    AMediaCodecBufferInfo info{};
                    ssize_t idx = AMediaCodec_dequeueOutputBuffer(t.codec, &info, 0);
                    if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                        t.codecHasOutputFormat = true;
                        AMediaFormat* f = AMediaCodec_getOutputFormat(t.codec);
                        const int oldRate = m_SampleRate, oldChannels = m_Channels;
                        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, &m_SampleRate);
                        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &m_Channels);
                        AMediaFormat_delete(f);
                        if (!m_AudioOpened || oldRate != m_SampleRate || oldChannels != m_Channels) {
                            m_AudioOpened = false;
                            ConfigureSonic();
                        }
                        continue;
                    }
                    if (idx < 0) return;
                    const bool endOfStream = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                    if (endOfStream && !t.reinitFormat) t.outputDone = true;
                    size_t size = 0;
                    std::uint8_t* data = AMediaCodec_getOutputBuffer(t.codec, size_t(idx), &size);
                    std::int64_t frames = info.size / std::int64_t(2 * std::max(m_Channels, 1));
                    std::int64_t endUs = info.presentationTimeUs + frames * 1'000'000 / std::max(m_SampleRate, 1);
                    if (data && info.size > 0 && endUs > t.seekTargetUs) {
                        const auto* pcm = reinterpret_cast<const std::int16_t*>(data + info.offset);
                        m_PendingPcmOffset = 0;
                        m_PcmEndUs = endUs;
                        if (Stretching()) {
                            // Through Sonic; its output comes in pitch periods, not buffer by buffer.
                            if (m_SonicFirst) {
                                m_PendingPts = info.presentationTimeUs;
                                m_SonicFirst = false;
                            }
                            m_Sonic.QueueInput(pcm, int(frames));
                            m_PendingPcm.clear();
                            m_Sonic.GetOutput(m_PendingPcm);
                        } else {
                            m_PendingPcm.assign(pcm, pcm + info.size / 2);
                            m_PendingPts = info.presentationTimeUs;
                        }
                        if (m_Volume < 1) for (auto& s : m_PendingPcm) s = std::int16_t(float(s) * m_Volume);
                    }
                    AMediaCodec_releaseOutputBuffer(t.codec, size_t(idx), false);
                    if (endOfStream && t.reinitFormat) {
                        Reinitialize(t);
                        return;
                    }
                }
                // The stream ended: what Sonic still holds.
                if (t.outputDone && Stretching() && !m_SonicEnded && m_PendingPcmOffset >= m_PendingPcm.size()) {
                    m_Sonic.QueueEndOfStream();
                    m_SonicEnded = true;
                    m_PendingPcm.clear();
                    m_PendingPcmOffset = 0;
                    m_Sonic.GetOutput(m_PendingPcm);
                    if (m_Volume < 1) for (auto& s : m_PendingPcm) s = std::int16_t(float(s) * m_Volume);
                }
                if (!m_AudioOpened && m_PendingPcmOffset < m_PendingPcm.size()) {
                    OpenAudio();
                    m_AudioOpened = true;
                }
                if (m_PendingPcmOffset < m_PendingPcm.size()) {
                    if (!m_Stream) {
                        // No output: the sound's time passes on the standalone clock.
                        if (m_PendingPts <= ClockUs() || !m_Playing) {
                            m_AudioReady = true;
                            if (m_Playing) m_PendingPcmOffset = m_PendingPcm.size();
                        }
                        return;
                    }
                    if (m_AudioBaseFrame < 0) {
                        m_AudioBaseFrame = AAudioStream_getFramesWritten(m_Stream);
                        m_AudioBaseSpeed = Speed();
                        if (std::exchange(m_Rebase, false)) {
                            // Unstretched: the next sample's time; stretched: where playback got to,
                            // with Sonic's time mapping counted from here.
                            const std::int64_t offsetFrames = std::int64_t(m_PendingPcmOffset) / std::max(m_Channels, 1);
                            m_AudioBasePtsUs = Stretching() ? m_AudioPositionUs : m_PendingPts + offsetFrames * 1'000'000 / std::max(m_SampleRate, 1);
                            m_Sonic.RestartDurationCounts();
                        } else {
                            m_AudioBasePtsUs = m_PendingPts;
                        }
                        m_AllowDiscontinuity = true;
                    }
                    int channels = std::max(m_Channels, 1);
                    std::int64_t left = std::int64_t(m_PendingPcm.size() - m_PendingPcmOffset) / channels;
                    aaudio_result_t n = AAudioStream_write(m_Stream, m_PendingPcm.data() + m_PendingPcmOffset, std::int32_t(left), 0);
                    if (n > 0) m_PendingPcmOffset += std::size_t(n) * std::size_t(channels);
                    else if (n == AAUDIO_ERROR_DISCONNECTED) m_AudioOpened = false;   // a new output (headphones)
                    m_AudioReady = true;
                }
                if (t.outputDone) m_AudioReady = true;
            }

            void DrainVideo() {
                Track& t = *m_Video;
                if (!t.codec) return;
                while (!t.outputDone) {
                    if (m_PendingVideo < 0) {
                        AMediaCodecBufferInfo info{};
                        ssize_t idx = AMediaCodec_dequeueOutputBuffer(t.codec, &info, 0);
                        if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                            t.codecHasOutputFormat = true;
                            AMediaFormat* f = AMediaCodec_getOutputFormat(t.codec);
                            DecodedVideoSize(f);
                            AMediaFormat_delete(f);
                            continue;
                        }
                        if (idx < 0) return;
                        m_PendingVideo = idx;
                        m_PendingVideoPts = info.presentationTimeUs;
                        m_PendingVideoEos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                        m_PendingVideoEmpty = info.size == 0;
                    }
                    size_t idx = size_t(m_PendingVideo);
                    if (m_PendingVideoEmpty) {
                        AMediaCodec_releaseOutputBuffer(t.codec, idx, false);
                        m_PendingVideo = -1;
                        if (m_PendingVideoEos) {
                            if (t.reinitFormat) return Reinitialize(t);
                            t.outputDone = true;
                        }
                        continue;
                    }
                    // A drain for a new decoder: its last frame shows, the rest of the stream goes on.
                    if (m_PendingVideoEos && t.reinitFormat) {
                        AMediaCodec_releaseOutputBuffer(t.codec, idx, true);
                        m_PendingVideo = -1;
                        return Reinitialize(t);
                    }
                    // Decode-only frames between the keyframe and the seek target.
                    if (m_PendingVideoPts < t.seekTargetUs && !m_PendingVideoEos) {
                        AMediaCodec_releaseOutputBuffer(t.codec, idx, false);
                        m_PendingVideo = -1;
                        continue;
                    }
                    media::FrameTiming timing;
                    // calculateEarlyTimeUs: media time ahead, in real time at the playback speed.
                    timing.earlyUs = std::int64_t(double(m_PendingVideoPts - ClockUs()) / Speed());
                    timing.started = m_Playing;
                    timing.firstFrameRendered = m_FirstFrameRendered;
                    timing.lastFrame = m_PendingVideoEos;
                    timing.sinceLastReleaseUs = NowUs() - m_LastReleaseUs;
                    switch (media::DecideFrameRelease(timing)) {
                        case media::FrameRelease::TryAgainLater:
                            return;
                        case media::FrameRelease::Immediately:
                            AMediaCodec_releaseOutputBuffer(t.codec, idx, true);
                            OnFrameRendered();
                            m_LastReleaseUs = NowUs();
                            break;
                        case media::FrameRelease::Scheduled:
                            AMediaCodec_releaseOutputBufferAtTime(t.codec, idx, NowNs() + timing.earlyUs * 1000);
                            OnFrameRendered();
                            m_LastReleaseUs = NowUs();
                            break;
                        case media::FrameRelease::Drop:
                            AMediaCodec_releaseOutputBuffer(t.codec, idx, false);
                            break;
                    }
                    m_PendingVideo = -1;
                    if (m_PendingVideoEos) t.outputDone = true;
                }
            }

            // onOutputFormatChanged: the decoder's crop, turned by the rotation it applies on the
            // way to the surface (90 and 270 swap the sides and invert the pixel aspect ratio).
            void DecodedVideoSize(AMediaFormat* f) {
                std::int32_t w = 0, h = 0, left = 0, top = 0, right = 0, bottom = 0;
                if (AMediaFormat_getRect(f, AMEDIAFORMAT_KEY_DISPLAY_CROP, &left, &top, &right, &bottom)) {
                    w = right - left + 1;
                    h = bottom - top + 1;
                } else {
                    AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &w);
                    AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &h);
                }
                if (w <= 0 || h <= 0) return;   // transient invalid formats some decoders report
                float ratio = m_PixelRatio;
                if (m_State.rotationDegrees == 90 || m_State.rotationDegrees == 270) {
                    std::swap(w, h);
                    ratio = 1 / ratio;
                }
                m_DecodedVideoSize = { .width = w, .height = h, .pixelWidthHeightRatio = ratio };
            }
            // A frame went to the surface: the size it was decoded at (maybeNotifyVideoSizeChanged)
            // and, the first since a load, seek or new surface, onRenderedFirstFrame.
            void OnFrameRendered() {
                if (m_DecodedVideoSize.width == 0 && m_Video && m_Video->codec) {
                    AMediaFormat* f = AMediaCodec_getOutputFormat(m_Video->codec);
                    if (f) {
                        DecodedVideoSize(f);
                        AMediaFormat_delete(f);
                    }
                }
                if (m_DecodedVideoSize.width > 0) m_ReportedVideoSize = m_DecodedVideoSize;
                if (!m_FirstFrameRendered) {
                    m_FirstFrameRendered = true;
                    m_RenderedFirstFrame = true;
                }
            }

            void DoSomeWork() {
                if (m_Rtsp) {
                    if (const auto error = m_Rtsp->Error()) return Fail(*error, media::PlaybackException::IoNetworkConnectionFailed);
                    // readDiscontinuity: the server would not seek; playback goes on from 0.
                    if (m_Rtsp->ReadDiscontinuity()) Seek(0, false);
                }
                if (m_Adaptive) {
                    if (const std::string error = StreamError(); !error.empty())
                        return Fail(error, error.starts_with("HTTP ") ? media::PlaybackException::IoBadHttpStatus : media::PlaybackException::IoNetworkConnectionFailed);
                    const std::int64_t now = ClockUs();
                    for (const auto& s : { m_VideoStream, m_AudioStream, m_TextStream })
                        if (s) s->SetPlaybackPosition(now, Speed());
                    RefreshWindow();
                    UpdateLiveSpeed();
                    ProcessText();
                    ProcessStreamMp4Captions();
                } else {
                    ProcessEmbeddedText();
                    ProcessMp4Captions();
                    ProcessMatroskaText();
                }
                if (m_Video) FeedInput(*m_Video);
                if (!m_Prepared) return; // Feeding a protected sample without DRM closes the item.
                ProcessInbandCaptions();
                if (m_Audio) FeedInput(*m_Audio);
                if (!m_Prepared) return;
                if (m_Audio) DrainAudio();
                if (m_Video) DrainVideo();
                bool videoReady = !m_Video || !m_Video->codec || m_FirstFrameRendered || m_Video->outputDone;
                if (m_State.state == media::PlaybackState::Buffering && videoReady && m_AudioReady && StreamsReadyToPlay() && !Starved()) {
                    m_State.state = media::PlaybackState::Ready;
                    m_Rebuffering = false;
                    m_ClockRealUs = NowUs();
                    SetPlaying(m_PlayingWanted);
                }
                // ExoPlayerImplInternal: playing with nothing loaded for the position: buffering
                // again (until DefaultLoadControl's buffer after a rebuffer is there).
                if ((m_Adaptive || m_Rtsp) && m_State.state == media::PlaybackState::Ready && !StreamsEnded()) {
                    const std::int64_t buffered = StreamsBufferedUs();
                    if ((buffered != media::stream::kTimeUnset && buffered <= ClockUs()) || StreamsStarving()) {
                        m_State.state = media::PlaybackState::Buffering;
                        m_Rebuffering = true;
                        m_LiveSpeedControl.NotifyRebuffer();
                        SetPlaying(m_PlayingWanted);
                    }
                }
                // A web file: what arrived was played.
                if (m_State.state == media::PlaybackState::Ready && Starved()) {
                    m_State.state = media::PlaybackState::Buffering;
                    m_Rebuffering = true;
                    SetPlaying(m_PlayingWanted);
                }
                bool videoDone = !m_Video || !m_Video->codec || m_Video->outputDone;
                if (m_StreamMp4Captions && m_VideoStream && !m_VideoStream->IsEnded()) videoDone = false;
                const bool audioDone = AudioDone();
                // The media's end, or the item's clipped end (ClippingMediaSource).
                const std::int64_t clipEndUs = m_EndUs >= 0 ? m_WindowStartUs + m_EndUs : -1;
                const std::int64_t endUs = clipEndUs >= 0 && (m_DurationUs < 0 || clipEndUs < m_DurationUs) ? clipEndUs : m_DurationUs;
                const bool clippedEnd = clipEndUs >= 0 && ClockUs() >= clipEndUs;
                if (m_State.state == media::PlaybackState::Ready && ((videoDone && audioDone && ClockUs() >= m_DurationUs - 1000) || clippedEnd)) {
                    if (m_Repeat) {
                        Seek(m_WindowStartUs + m_StartClipUs, true, true);
                        if (onLooped) onLooped(m_LoadId);
                    } else {
                        m_ClockBaseUs = std::max<std::int64_t>(endUs, 0);
                        SetPlaying(false);
                        m_State.state = media::PlaybackState::Ended;
                    }
                }
            }

            void Report() {
                media::PlayerState s = m_State;
                s.videoSize = m_ReportedVideoSize;
                s.playWhenReady = m_PlayingWanted;
                s.isPlaying = m_Playing;
                if (m_Prepared && (m_Adaptive || m_Rtsp)) {
                    s.positionInFirstPeriodMs = m_WindowStartUs / 1000;
                    s.isCurrentMediaItemLive = m_LiveWindow.liveConfiguration.has_value();
                    s.isCurrentMediaItemDynamic = m_LiveWindow.dynamic;
                    s.currentLiveConfiguration = m_LiveWindow.liveConfiguration;
                    if (s.currentLiveConfiguration && LiveControlled() && m_LiveSpeedControl.GetTargetLiveOffsetUs() != media::stream::kTimeUnset)
                        s.currentLiveConfiguration->targetOffsetMs = m_LiveSpeedControl.GetTargetLiveOffsetUs() / 1000;
                    s.windowStartTimeMs = m_LiveWindow.windowStartTimeMs;
                    s.windowClockOffsetMs = m_LiveWindow.serverClockOffsetMs;
                    std::int64_t us = ClockUs();
                    if (m_DurationUs > 0) us = std::min(us, m_DurationUs);
                    s.positionMs = std::max<std::int64_t>(us - m_WindowStartUs, 0) / 1000;
                    const std::int64_t buffered = StreamsEnded() && m_DurationUs > 0 ? m_DurationUs : StreamsBufferedUs();
                    s.bufferedPositionMs = buffered == media::stream::kTimeUnset ? s.positionMs : std::max<std::int64_t>(buffered - m_WindowStartUs, 0) / 1000;
                    s.bufferedPositionMs = std::max(s.bufferedPositionMs, s.positionMs);
                    s.isLoading = false;
                    for (const auto& st : { m_VideoStream, m_AudioStream })
                        if (st && st->IsLoading()) s.isLoading = true;
                    if (m_Rtsp) {
                        // RtspMediaSource's SinglePeriodTimeline: live (with the item's live
                        // configuration) when the range is open, never dynamic.
                        s.isLoading = m_Rtsp->IsLoading();
                        if (m_Rtsp->GetTimeline().live) {
                            s.isCurrentMediaItemLive = true;
                            s.currentLiveConfiguration = m_LiveItemConfiguration;
                        }
                    }
                } else if (m_Prepared) {
                    std::int64_t us = ClockUs();
                    if (m_DurationUs > 0) us = std::min(us, m_DurationUs);
                    s.positionMs = std::max<std::int64_t>(us, 0) / 1000;
                    // How far the source is read ahead: all of a local file; what the extractor
                    // has cached of a stream.
                    std::int64_t cached = -1;
                    if (m_Network) {
                        Track* t = m_Audio ? m_Audio.get() : m_Video.get();
                        // The time of what is there after what was read, if every second is as long as the others.
                        const auto length = m_Source && m_Source->web ? m_Source->web->Length() : std::nullopt;
                        if (auto* reader = t ? WebReader(*t) : nullptr; reader && length && *length && m_DurationUs > 0) {
                            const auto at = reader->at.load(), ahead = m_Source->web->AvailableFrom(at);
                            cached = at + ahead >= *length ? m_DurationUs : std::max<std::int64_t>(t->fedUs - us, 0) + std::int64_t(double(ahead) / double(*length) * double(m_DurationUs));
                        }
                    }
                    if (!m_Network) s.bufferedPositionMs = m_DurationUs >= 0 ? m_DurationUs / 1000 : s.positionMs;
                    else s.bufferedPositionMs = cached >= 0 ? s.positionMs + cached / 1000 : s.positionMs;
                    if (m_DurationUs >= 0) s.bufferedPositionMs = std::min<std::int64_t>(s.bufferedPositionMs, m_DurationUs / 1000);
                    s.isLoading = m_Network && cached >= 0 && (m_DurationUs < 0 || s.bufferedPositionMs < m_DurationUs / 1000);
                }
                std::int64_t now = NowUs();
                media::PlayerState withoutPosition = s, lastWithoutPosition = m_Reported;
                withoutPosition.positionMs = lastWithoutPosition.positionMs = 0;
                withoutPosition.bufferedPositionMs = lastWithoutPosition.bufferedPositionMs = 0;
                const bool moved = s.positionMs != m_Reported.positionMs || s.bufferedPositionMs != m_Reported.bufferedPositionMs;
                if (withoutPosition != lastWithoutPosition || m_LoadId != m_ReportedLoad || (moved && now - m_ReportedUs >= 250'000)) {
                    m_Reported = s;
                    m_ReportedUs = now;
                    m_ReportedLoad = m_LoadId;
                    if (onState) onState(s, m_LoadId);
                }
                if (std::exchange(m_RenderedFirstFrame, false) && onRenderedFirstFrame) onRenderedFirstFrame(m_LoadId);
            }

            // Shared with the main thread and weak DRM callbacks; one lock and wake predicate.
            const std::shared_ptr<DrmWake> m_DrmWake = std::make_shared<DrmWake>();
            std::mutex& m_Mutex = m_DrmWake->mutex;
            std::condition_variable& m_Cv = m_DrmWake->changed;
            bool m_Quit = false, m_Stopped = false;
            bool m_Opening = false;   // an item connects and loads; no decoder has the output
            media::EngineLoad m_Load;
            std::weak_ptr<media::stream::HttpCachedSource> m_Web; // m_Mutex; cancelled by a replacement load
            std::shared_ptr<net::HttpCall> m_DrmHttp; // m_Mutex protects cancellation on a replacement load
            bool m_UriChanged = false;
            bool m_PlayWhenReady = false;
            std::optional<std::int64_t> m_SeekUs;
            bool m_RepeatWanted = false;
            float m_VolumeWanted = 1;
            std::atomic<int> m_Usage{ AAUDIO_USAGE_MEDIA }, m_ContentType{ 0 }, m_CapturePolicy{ AAUDIO_ALLOW_CAPTURE_BY_ALL }, m_Spatialization{ 0 };
            VideoOutput m_Output;
            std::uint64_t m_SurfaceGeneration = 0, m_AppliedSurface = 0;

            // The playback thread's.
            bool m_PlayingWanted = false, m_Repeat = false;
            float m_Volume = 1;
            std::unique_ptr<Source> m_Source;
            std::unique_ptr<Track> m_Video, m_Audio;
            VideoOutput m_LastOutput;
            bool m_Prepared = false, m_Playing = false, m_FirstFrameRendered = false, m_AudioReady = false;
            std::int64_t m_DurationUs = -1;
            std::int64_t m_ClockBaseUs = 0, m_ClockRealUs = 0, m_LastReleaseUs = 0;
            ssize_t m_PendingVideo = -1;
            std::int64_t m_PendingVideoPts = 0;
            bool m_PendingVideoEos = false, m_PendingVideoEmpty = false;
            AAudioStream* m_Stream = nullptr;
            bool m_StreamStarted = false, m_AudioOpened = false;
            std::int64_t m_StreamStartNs = 0;
            std::int32_t m_SampleRate = 44100, m_Channels = 2;
            std::vector<std::int16_t> m_PendingPcm;
            std::size_t m_PendingPcmOffset = 0;
            std::int64_t m_PendingPts = 0, m_AudioBaseFrame = -1, m_AudioBasePtsUs = 0;
            bool m_AudioPlayedOut = false;   // the sound ended: the standalone clock goes on
            media::PlayerState m_State, m_Reported;
            std::int64_t m_ReportedUs = 0;
            std::uint64_t m_LoadId = 0, m_ReportedLoad = 0;
            std::optional<media::MediaItem::DrmConfiguration> m_DrmOptions;
            std::unique_ptr<AndroidDrmSession> m_DrmSession;
            std::optional<IdleDrmSession> m_IdleDrm;
            media::detail::IdleDrmSessions<TrackDrmSession> m_TrackDrmKeepalive;
            DrmRequestInfo m_InitialDrmRequest;
            DrmRenewal m_DrmRenewal;
            std::int64_t m_StartUs = 0, m_EndUs = -1;   // this load's start and clipped end (-1: none)
            std::int64_t m_StartClipUs = 0;              // where a repeat starts again
            bool m_Network = false;
            media::PlaybackParameters m_ParamsWanted, m_Params;   // wanted: shared (m_Mutex)
            media::TrackSelectionParameters m_TrackSelectionWanted, m_TrackSelection;   // wanted: shared
            bool m_TrackSelectionChanged = false;                                         // shared
            std::string m_Uri, m_MimeType;
            // An adaptive stream: its manifest, the loaders the tracks read from (one for both
            // when the audio is muxed into the video's segments), and its window on the period's
            // timeline (the clock runs on that timeline; the player sees positions in the window).
            std::shared_ptr<media::stream::AdaptiveSource> m_Adaptive;
            std::shared_ptr<media::stream::SegmentStream> m_VideoStream, m_AudioStream;
            std::int64_t m_WindowStartUs = 0, m_WindowCheckedUs = 0;
            // A live stream: the item's configuration, the window last seen, and the speed that
            // keeps playback at its target offset (applied to the audio once it drains, then from
            // its checkpoint's frame on).
            static constexpr std::int64_t kDefaultPositionUs = INT64_MIN;
            media::MediaItem::LiveConfiguration m_LiveItemConfiguration;
            // An RTSP presentation (its tracks read from it).
            std::shared_ptr<media::rtsp::RtspSession> m_Rtsp;
            media::stream::StreamWindow m_LiveWindow;
            media::LivePlaybackSpeedControl m_LiveSpeedControl;
            float m_LiveSpeed = 1.f;
            std::optional<float> m_SpeedAfterDrain;
            bool m_SpeedDrained = false;
            struct AudioCheckpoint { float speed; std::int64_t mediaUs, frame; };
            std::deque<AudioCheckpoint> m_AudioCheckpoints;
            float m_AudioBaseSpeed = 1.f;
            std::int64_t m_PcmEndUs = 0;   // the end of the decoded audio given to Sonic or the output
            bool m_Rebuffering = false;
            StreamSelection m_StreamSelection;
            int m_VideoGroup = -1;
            std::vector<int> m_VideoTracks;
            // The text track (wanted: shared, m_Mutex): its loader, the piece being read, and the
            // cues already given (a cue repeated across segments goes once).
            struct TextSelection { std::string group; int track; std::uint64_t generation; };
            std::optional<TextSelection> m_TextWanted;
            std::string m_TextGroup;
            int m_TextTrack = -1;
            std::uint64_t m_TextGeneration = 0;
            std::vector<media::Format> m_InbandFormats, m_StreamMp4Formats;
            std::unique_ptr<media::stream::CeaTrackBuffer> m_StreamMp4Captions;
            std::shared_ptr<media::stream::StreamPiece> m_StreamMp4Piece;
            int m_StreamMp4Track = -1;
            int m_ProgressiveCaptionVideo = -1;
            std::unique_ptr<AndroidTsCaptions> m_RemoteTsCaptions;
            std::unique_ptr<Track> m_ProgressiveCaptionInput;
            std::int64_t m_ProgressiveCaptionNextUs = media::kTimeUnset;
            bool m_ProgressiveCaptionPreroll = false;
            std::vector<std::uint8_t> m_ProgressiveCaptionBytes;
            std::unique_ptr<media::stream::CeaTrackBuffer> m_InbandCaptions;
            int m_InbandTrack = -1;
            std::optional<int> m_InbandDiscontinuity;
            std::unique_ptr<Track> m_EmbeddedText;
            std::unique_ptr<media::SubtitleParser> m_EmbeddedTextParser;
            std::int64_t m_EmbeddedTextReadThroughUs = media::kTimeUnset;
            std::vector<media::stream::Mp4CaptionTrack> m_Mp4Captions;
            std::unique_ptr<media::stream::Mp4CaptionPlayback> m_Mp4CaptionPlayback;
            std::unique_ptr<media::stream::RemoteMp4Captions> m_RemoteMp4Captions;
            std::vector<media::Format> m_RemoteMp4Formats;
            std::optional<std::size_t> m_RemoteMp4Track;
            std::unique_ptr<media::stream::MatroskaTextExtractor> m_MatroskaText;
            std::unique_ptr<media::stream::RemoteMatroskaText> m_RemoteMatroskaText;
            std::vector<media::stream::MatroskaTextTrack> m_RemoteMatroskaTracks;
            std::uint64_t m_MatroskaTrack = 0;
            bool m_MatroskaTextBusy = false;
            std::int64_t m_MatroskaReadThroughUs = media::kTimeUnset;
            std::shared_ptr<media::stream::SegmentStream> m_TextStream;
            std::shared_ptr<media::stream::StreamPiece> m_TextPiece;
            bool m_TextPieceDone = false;
            std::set<std::string> m_TextDelivered;
            std::vector<media::Format> m_Formats;   // the media's tracks
            std::vector<media::TrackType> m_Types;
            int m_SelectedVideo = -1, m_SelectedAudio = -1;
            media::SonicProcessor m_Sonic;
            bool m_SonicEnded = false, m_SonicFirst = true;
            bool m_AllowDiscontinuity = true, m_Rebase = false;
            media::VideoSize m_DecodedVideoSize, m_ReportedVideoSize;
            float m_PixelRatio = 1;
            bool m_RenderedFirstFrame = false;   // to report (onRenderedFirstFrame)
            std::int64_t m_AudioPositionUs = 0;
            std::thread m_Thread;   // last: starts once the members exist
        };
    }

    void InstallMedia() {
        try { ProtectedVideoViewBridge::Install(); }
        catch (const std::exception& e) {
            __android_log_print(ANDROID_LOG_ERROR, "kiln", "protected video view unavailable: %s", e.what());
        }
        media::SetPlayerEngineFactory([] { return std::unique_ptr<media::PlayerEngine>(std::make_unique<Engine>()); });
    }

}

extern "C" void kiln_part_media() { kiln::android::InstallMedia(); }
