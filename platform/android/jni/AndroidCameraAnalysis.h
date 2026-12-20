#pragma once

#include "kiln/media/Camera.h"
#include "kiln/media/internal/AnalysisFlashResults.h"

#include <media/NdkImageReader.h>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>

namespace kiln::android {
    // A reader thread acquires camera buffers; the analyzer borrows each one on a separate worker.
    class AndroidCameraAnalysis {
    public:
        static std::unique_ptr<AndroidCameraAnalysis> Open(ui::IntSize size, int fifoDepth, bool gpuPrivate,
            kiln::Function<void(const media::ImageFrame&)> analyzer, AImageReader_ImageListener listener);
        ~AndroidCameraAnalysis();
        ANativeWindow* Window() const { return m_Window; }
        void OnAvailable(AImageReader* reader);
        void OnCaptureResult(std::int64_t timestamp, media::FlashState state);

    private:
        struct ImageDeleter { void operator()(AImage* image) const { AImage_delete(image); } };
        using Image = std::unique_ptr<AImage, ImageDeleter>;
        AndroidCameraAnalysis(bool keepLatest, bool gpuPrivate, int depth, kiln::Function<void(const media::ImageFrame&)> analyzer);
        void FillLocked();
        void Run();
        void Deliver(AImage* image, std::int64_t timestamp, media::FlashState state);

        const bool m_KeepLatest, m_Private;
        kiln::Function<void(const media::ImageFrame&)> m_Analyzer;
        AImageReader* m_Reader = nullptr;
        ANativeWindow* m_Window = nullptr; // reader-owned
        std::mutex m_Mutex;
        std::condition_variable m_Ready;
        std::vector<Image> m_Slots;
        media::detail::AnalysisFlashResults m_FlashResults;
        std::size_t m_Head = 0, m_Count = 0;
        std::int64_t m_LastAccepted = std::numeric_limits<std::int64_t>::min();
        bool m_InFlight = false, m_Stopping = false;
        std::thread m_Worker;
    };
}
