#include "AndroidTsCaptions.h"

#include "kiln/jvm/Jvm.h"
#include "kiln/media/stream/StreamUtil.h"

#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace kiln::android {
    using namespace media::stream;

    std::optional<CeaVideoCodec> CaptionVideoCodec(std::string_view mime) {
        if (mime == MimeTypes::VIDEO_H264) return CeaVideoCodec::Avc;
        if (mime == MimeTypes::VIDEO_H265) return CeaVideoCodec::Hevc;
        if (mime == MimeTypes::VIDEO_MPEG2) return CeaVideoCodec::Mpeg2;
        return {};
    }

    namespace {
        struct Cursor {
            TsReadAt read;
            std::optional<std::uint64_t> size;
            AMediaDataSource* data = nullptr;
            AMediaExtractor* extractor = nullptr;
            std::optional<CeaVideoCodec> codec;
            std::vector<std::uint8_t> bytes;

            Cursor(TsReadAt read, std::optional<std::uint64_t> size) : read(std::move(read)), size(size) {}
            ~Cursor() {
                if (extractor) AMediaExtractor_delete(extractor);
                if (data) AMediaDataSource_delete(data);
            }
            static ssize_t Read(void* self, off64_t at, void* buffer, std::size_t count) {
                if (at < 0) return -1;
                auto& cursor = *static_cast<Cursor*>(self);
                const auto position = std::uint64_t(at);
                if (cursor.size && position >= *cursor.size) return 0;
                const auto remaining = cursor.size ? *cursor.size - position : count;
                auto out = std::span(static_cast<std::uint8_t*>(buffer), std::size_t(std::min<std::uint64_t>(count, remaining)));
                try {
                    std::size_t done = 0;
                    while (done < out.size()) {
                        const auto n = cursor.read(position + done, out.subspan(done));
                        if (!n) return cursor.size ? -1 : ssize_t(done);
                        done += n;
                    }
                    return ssize_t(done);
                } catch (const std::exception&) { return -1; }
            }
            bool Open(int videoTrack) {
                if (size && *size > std::numeric_limits<ssize_t>::max()) return false;
                data = AMediaDataSource_new();
                AMediaDataSource_setUserdata(data, this);
                AMediaDataSource_setReadAt(data, &Read);
                AMediaDataSource_setGetSize(data, [](void* self) {
                    const auto value = static_cast<Cursor*>(self)->size;
                    return value ? ssize_t(*value) : ssize_t(-1);
                });
                AMediaDataSource_setClose(data, [](void*) {});
                extractor = AMediaExtractor_new();
                if (AMediaExtractor_setDataSourceCustom(extractor, data) != AMEDIA_OK ||
                    AMediaExtractor_selectTrack(extractor, videoTrack) != AMEDIA_OK) return false;
                auto* f = AMediaExtractor_getTrackFormat(extractor, videoTrack);
                if (!f) return false;
                const char* mime = nullptr;
                if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && mime) codec = CaptionVideoCodec(mime);
                AMediaFormat_delete(f);
                return codec.has_value();
            }
            AndroidTsCaptions::Update ReadThrough(std::int64_t throughUs) {
                AndroidTsCaptions::Update out;
                for (int i = 0; i < 64; ++i) {
                    const auto length = AMediaExtractor_getSampleSize(extractor);
                    if (length < 0) { out.ended = true; break; }
                    out.nextUs = AMediaExtractor_getSampleTime(extractor);
                    if (out.nextUs > throughUs) break;
                    if (length && !(AMediaExtractor_getSampleFlags(extractor) & AMEDIAEXTRACTOR_SAMPLE_FLAG_ENCRYPTED)) {
                        bytes.resize(std::size_t(length));
                        if (AMediaExtractor_readSampleData(extractor, bytes.data(), bytes.size()) == length)
                            ReadCeaVideoSample(bytes, *codec, [&](auto data) {
                                out.packets.push_back({ out.nextUs, { data.begin(), data.end() } });
                            });
                    }
                    if (!AMediaExtractor_advance(extractor)) { out.ended = true; break; }
                }
                return out;
            }
        };
    }

    AndroidTsCaptions::AndroidTsCaptions(std::shared_ptr<net::HttpEngine> http, std::string uri, int videoTrack)
        : m_Source(http, uri), m_Forward(std::move(http), std::move(uri)), m_VideoTrack(videoTrack), m_Worker([this] { Run(); }) {}

    AndroidTsCaptions::~AndroidTsCaptions() {
        {
            std::lock_guard lock(m_Mutex);
            m_Closed = true;
        }
        m_Source.Cancel();
        m_Forward.Cancel();
        m_Ready.notify_one();
        m_Worker.join();
    }

    bool AndroidTsCaptions::WantsRead() const {
        return m_Selected && !m_Update.ended && m_Update.packets.empty() &&
               m_ThroughUs != media::kTimeUnset && m_Update.nextUs <= m_ThroughUs;
    }

    bool AndroidTsCaptions::Busy() const {
        std::lock_guard lock(m_Mutex);
        return m_Preparing || m_Update.formats.has_value() || m_Updated || WantsRead();
    }

    AndroidTsCaptions::Update AndroidTsCaptions::Poll(std::int64_t throughUs) {
        std::lock_guard lock(m_Mutex);
        m_ThroughUs = throughUs;
        m_Updated = false;
        auto formats = std::exchange(m_Update.formats, {});
        auto packets = std::exchange(m_Update.packets, {});
        m_Ready.notify_one();
        return { std::move(formats), std::move(packets), m_Update.nextUs, m_Update.ended };
    }

    void AndroidTsCaptions::Restart(bool selected) {
        std::lock_guard lock(m_Mutex);
        ++m_Selection;
        m_Selected = selected;
        m_Updated = false;
        m_ThroughUs = media::kTimeUnset;
        m_Update.packets.clear();
        m_Update.nextUs = media::kTimeUnset;
        m_Update.ended = false;
        m_Ready.notify_one();
    }

    void AndroidTsCaptions::Run() {
        std::optional<std::uint64_t> size;
        std::optional<std::vector<media::Format>> formats;
        bool forward = false;
        const auto read = [&](auto at, auto out) {
            return forward ? m_Forward.ReadAt(at, out) : m_Source.ReadAt(at, out);
        };
        try {
            jvm::Env(); // Required when creating an NDK extractor with a custom source.
            if (const auto length = m_Source.Open()) size = length;
            else if ((forward = m_Forward.Open())) size = m_Forward.Length();
            if (size || forward) formats = ReadTsCaptionServices(size.value_or(UINT64_MAX), read);
        } catch (const std::exception&) {}
        if (!formats || formats->empty()) m_Forward.Cancel();
        std::unique_ptr<Cursor> cursor;
        std::unique_lock lock(m_Mutex);
        m_Preparing = false;
        if (m_Closed || !formats || formats->empty()) return;
        m_Update.formats = std::move(formats);
        std::uint64_t serial = 0;
        for (;;) {
            m_Ready.wait(lock, [&] { return m_Closed || serial != m_Selection || WantsRead(); });
            if (m_Closed) return;
            if (serial != m_Selection) {
                serial = m_Selection;
                lock.unlock();
                cursor.reset();
                lock.lock();
                continue;
            }
            const auto through = m_ThroughUs;
            lock.unlock();
            Update fresh;
            try {
                if (!cursor) {
                    cursor = std::make_unique<Cursor>(read, size);
                    if (!cursor->Open(m_VideoTrack)) cursor.reset();
                }
                if (cursor) fresh = cursor->ReadThrough(through);
                else fresh.ended = true;
            } catch (const std::exception&) { fresh.ended = true; }
            lock.lock();
            if (serial != m_Selection) continue;
            m_Updated = true;
            m_Update.nextUs = fresh.nextUs;
            m_Update.ended = fresh.ended;
            m_Update.packets = std::move(fresh.packets);
        }
    }

}
