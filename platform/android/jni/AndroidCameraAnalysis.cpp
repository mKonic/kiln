#include "AndroidCameraAnalysis.h"

#include <android/hardware_buffer.h>
#include <android/log.h>

namespace kiln::android {
    AndroidCameraAnalysis::AndroidCameraAnalysis(bool keepLatest, bool gpuPrivate,
        kiln::Function<void(const media::ImageFrame&)> analyzer)
        : m_KeepLatest(keepLatest), m_Private(gpuPrivate), m_Analyzer(std::move(analyzer)) {}

    std::unique_ptr<AndroidCameraAnalysis> AndroidCameraAnalysis::Open(ui::IntSize size, int fifoDepth, bool gpuPrivate,
        kiln::Function<void(const media::ImageFrame&)> analyzer, AImageReader_ImageListener listener) {
        if (fifoDepth < 0) return {};
        const bool keepLatest = fifoDepth == 0;
        const int depth = keepLatest ? 4 : fifoDepth;
        try {
            // Latest holds at most one cached and one borrowed frame, with two spare slots
            // for acquireLatestImage() to discard all but the freshest available image.
            std::unique_ptr<AndroidCameraAnalysis> pipe(new AndroidCameraAnalysis(keepLatest, gpuPrivate, std::move(analyzer)));
            media_status_t status;
            if (gpuPrivate) {
                auto open = [&](std::uint64_t usage) {
                    return AImageReader_newWithUsage(size.width, size.height, AIMAGE_FORMAT_PRIVATE, usage, depth, &pipe->m_Reader);
                };
                status = open(AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE);
                if (status == AMEDIA_ERROR_INVALID_PARAMETER) status = open(0); // Same PRIVATE format, CameraX usage fallback.
            } else status = AImageReader_new(size.width, size.height, AIMAGE_FORMAT_YUV_420_888, depth, &pipe->m_Reader);
            if (status != AMEDIA_OK || AImageReader_getWindow(pipe->m_Reader, &pipe->m_Window) != AMEDIA_OK || !pipe->m_Window)
                return {};
            pipe->m_Slots.resize(keepLatest ? 1 : std::size_t(depth));
            if (AImageReader_setImageListener(pipe->m_Reader, &listener) != AMEDIA_OK) return {};
            pipe->m_Worker = std::thread([reader = pipe.get()] { reader->Run(); });
            return pipe;
        } catch (const std::exception&) {
            return {};
        }
    }

    AndroidCameraAnalysis::~AndroidCameraAnalysis() {
        {
            std::lock_guard lock(m_Mutex);
            m_Stopping = true;
            m_Slots.clear();
        }
        m_Ready.notify_one();
        if (m_Worker.joinable()) m_Worker.join();
        // Deleting a reader invalidates plane addresses even in images still held by the app.
        if (m_Reader) AImageReader_delete(m_Reader);
    }

    void AndroidCameraAnalysis::OnAvailable(AImageReader* reader) {
        std::lock_guard lock(m_Mutex);
        if (m_Stopping || reader != m_Reader) return;
        FillLocked();
        if (m_Count > 0) m_Ready.notify_one();
    }

    void AndroidCameraAnalysis::FillLocked() {
        if (m_KeepLatest) {
            AImage* acquired = nullptr;
            const auto status = AImageReader_acquireLatestImage(m_Reader, &acquired);
            Image image(acquired);
            std::int64_t timestamp = 0;
            if (status != AMEDIA_OK || !image || AImage_getTimestamp(image.get(), &timestamp) != AMEDIA_OK || timestamp <= m_LastAccepted)
                return;
            m_LastAccepted = timestamp;
            m_Slots[0] = std::move(image); // release the previous cache, never the borrowed frame
            m_Count = 1;
        } else {
            while (m_Count + std::size_t(m_InFlight) < m_Slots.size()) {
                AImage* acquired = nullptr;
                const auto status = AImageReader_acquireNextImage(m_Reader, &acquired);
                Image image(acquired);
                if (status != AMEDIA_OK || !image) break;
                m_Slots[(m_Head + m_Count) % m_Slots.size()] = std::move(image);
                ++m_Count;
            }
        }
    }

    void AndroidCameraAnalysis::Run() {
        std::unique_lock lock(m_Mutex);
        for (;;) {
            m_Ready.wait(lock, [&] { return m_Stopping || m_Count > 0; });
            if (m_Stopping) return;
            auto image = std::move(m_Slots[m_Head]);
            m_Head = (m_Head + 1) % m_Slots.size();
            --m_Count;
            m_InFlight = true;
            lock.unlock();
            try {
                if (m_Analyzer) Deliver(image.get());
            } catch (...) {
                __android_log_write(ANDROID_LOG_WARN, "kiln", "camera: image analyzer threw");
            }
            image.reset();
            lock.lock();
            m_InFlight = false;
            if (m_Stopping) return;
            // At maxImages an availability notice can arrive before a slot has been released.
            if (!m_KeepLatest) FillLocked();
        }
    }

    void AndroidCameraAnalysis::Deliver(AImage* image) {
        media::ImageFrame frame;
        if (AImage_getWidth(image, &frame.width) != AMEDIA_OK || AImage_getHeight(image, &frame.height) != AMEDIA_OK ||
            AImage_getTimestamp(image, &frame.timestampNs) != AMEDIA_OK) return;
        AImageCropRect rect{};
        if (AImage_getCropRect(image, &rect) == AMEDIA_OK) frame.cropRect = { rect.left, rect.top, rect.right, rect.bottom };
        if (m_Private) {
            frame.format = media::AnalysisFormat::Private;
            if (AImage_getHardwareBuffer(image, &frame.hardwareBuffer) == AMEDIA_OK && frame.hardwareBuffer) m_Analyzer(frame);
            return;
        }
        if (AImage_getNumberOfPlanes(image, &frame.planeCount) != AMEDIA_OK || frame.planeCount != 3) return;
        for (int i = 0; i < frame.planeCount; ++i) {
            std::uint8_t* data = nullptr;
            int length = 0;
            auto& plane = frame.planes[std::size_t(i)];
            if (AImage_getPlaneData(image, i, &data, &length) != AMEDIA_OK || !data || length <= 0 ||
                AImage_getPlaneRowStride(image, i, &plane.rowStride) != AMEDIA_OK ||
                AImage_getPlanePixelStride(image, i, &plane.pixelStride) != AMEDIA_OK) return;
            plane.data = data;
            plane.size = std::size_t(length);
        }
        m_Analyzer(frame);
    }
}
