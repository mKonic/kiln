#include "kiln/media/Camera.h"
#include "kiln/PlatformPart.h"
#include "kiln/media/CameraHighSpeed.h"
#include "kiln/media/CameraHdrVideo.h"
#include "kiln/media/CameraJpeg.h"
#include "kiln/media/internal/CameraStillCrop.h"
#include "kiln/media/CameraSessionQuery.h"
#include "kiln/media/ConcurrentCamera.h"
#include "kiln/media/internal/CameraAutoRotation.h"
#include "kiln/media/internal/CameraAnalysisTransform.h"
#include "kiln/runtime/TaskDispatchers.h"

#include "kiln/Log.h"
#include "kiln/graphics/Image.h"
#include "kiln/ui/Sensors.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <limits>

namespace kiln::media {

    namespace {
        CameraHost& Host() {
            KILN_PLATFORM_PART(camera);
            static CameraHost h;
            return h;
        }
    }

    namespace {
        std::atomic<std::int64_t> g_DefaultRetryCeiling{-1};
        std::atomic<bool> g_ForceRepeatingStream{true};

        std::chrono::milliseconds CameraRetryLimit(bool activeResume, std::int64_t ceiling) {
            const std::int64_t policy = activeResume ? 30 * 60 * 1000 : 10 * 1000;
            return std::chrono::milliseconds(ceiling < 0 ? policy : std::min(policy, ceiling));
        }

        std::int64_t CameraRetryDelay(bool activeResume, rt::Dispatcher::Clock::duration elapsed) {
            if (!activeResume || elapsed < std::chrono::minutes(2)) return 500;
            return elapsed < std::chrono::minutes(5) ? 2000 : 4000;
        }
    }
    bool SetDefaultCameraOpenRetryCeiling(std::int64_t milliseconds) {
        if (milliseconds < -1) return false;
        g_DefaultRetryCeiling.store(milliseconds, std::memory_order_relaxed);
        return true;
    }
    void SetDefaultCameraForceRepeatingStream(bool enabled) {
        g_ForceRepeatingStream.store(enabled, std::memory_order_relaxed);
    }
    void SetCameraHost(CameraHost host) { Host() = std::move(host); }
    const CameraHost& GetCameraHost() { return Host(); }

    std::vector<CameraInfo> Cameras() { return Host().cameras ? Host().cameras() : std::vector<CameraInfo>{}; }
    bool MustPlayShutterSound() { return Host().mustPlayShutterSound && Host().mustPlayShutterSound(); }
    float IntrinsicZoomRatio(const std::string& cameraId) {
        const auto ratio = !cameraId.empty() && Host().intrinsicZoomRatio ? Host().intrinsicZoomRatio(cameraId) : 1.0f;
        return std::isfinite(ratio) && ratio > 0 ? ratio : 1.0f;
    }

    std::optional<CameraInfo> FindCamera(LensFacing facing) {
        for (CameraInfo& c : Cameras()) if (c.facing == facing) return std::move(c);
        return std::nullopt;
    }

    std::optional<CameraInfo> FindCamera() {
        auto cameras = Cameras();
        if (cameras.empty()) return std::nullopt;
        return std::move(cameras.front());
    }

    std::vector<PhysicalCameraInfo> PhysicalCameraInfos(const std::string& logicalCameraId) {
        if (logicalCameraId.empty() || !Host().physicalCameras) return {};
        auto cameras = Host().physicalCameras(logicalCameraId);
        std::erase_if(cameras, [&](const auto& camera) { return camera.id.empty() || camera.id == logicalCameraId; });
        std::ranges::sort(cameras, {}, &PhysicalCameraInfo::id);
        const auto duplicates = std::ranges::unique(cameras, {}, &PhysicalCameraInfo::id);
        cameras.erase(duplicates.begin(), duplicates.end());
        return cameras;
    }

    namespace {
        int RotateFromSensor(LensFacing facing, int sensorOrientation, int displayRotation) {
            return facing == LensFacing::Front ? (sensorOrientation + displayRotation) % 360
                                               : (sensorOrientation - displayRotation + 360) % 360;
        }
    }

    int PreviewRotation(const CameraInfo& camera, int displayRotation) {
        return RotateFromSensor(camera.facing, camera.sensorOrientation, displayRotation);
    }

    std::array<float, 9> PreviewTransform(int rotation, bool mirror, float w, float h) {
        rotation = ((rotation % 360) + 360) % 360;
        // Quarter turns only: exact cosines and sines.
        const float c = rotation == 0 ? 1.0f : rotation == 180 ? -1.0f : 0.0f;
        const float s = rotation == 90 ? 1.0f : rotation == 270 ? -1.0f : 0.0f;
        // The stretch undone: a quarter-turned frame swaps the element's aspect ratio.
        const float sx = rotation % 180 != 0 ? h / w : 1.0f, sy = rotation % 180 != 0 ? w / h : 1.0f;
        float a = c * sx, b = -s * sy, d = s * sx, e = c * sy;
        if (mirror) {
            a = -a;
            b = -b;
        }
        // About the element's centre.
        const float tx = w / 2 - (a * w / 2 + b * h / 2), ty = h / 2 - (d * w / 2 + e * h / 2);
        return { a, b, tx, d, e, ty, 0, 0, 1 };
    }

    std::array<float, 9> CroppedPreviewTransform(int rotation, bool mirror, ui::IntSize element,
                                                  ui::IntSize buffer, ui::IntRect crop) {
        auto m = PreviewTransform(rotation, mirror, float(element.width), float(element.height));
        const int w = crop.right - crop.left, h = crop.bottom - crop.top;
        if (w <= 0 || h <= 0 || buffer.width <= 0 || buffer.height <= 0) return m;
        const float sx = float(buffer.width) / w, sy = float(buffer.height) / h;
        const float tx = -float(crop.left) * element.width / w, ty = -float(crop.top) * element.height / h;
        m[2] += m[0] * tx + m[1] * ty;
        m[5] += m[3] * tx + m[4] * ty;
        m[0] *= sx; m[1] *= sy; m[3] *= sx; m[4] *= sy;
        return m;
    }

    namespace {
        // The size with the aspect ratio nearest `aspect`, the largest of those, within `limit`.
        ui::IntSize Choose(const std::vector<ui::IntSize>& sizes, float aspect, int maxLong, int maxShort) {
            ui::IntSize best{};
            float bestAspectError = 1e9f;
            for (const ui::IntSize& s : sizes) {
                const int longSide = std::max(s.width, s.height), shortSide = std::min(s.width, s.height);
                if (s.width <= 0 || s.height <= 0 || longSide > maxLong || shortSide > maxShort) continue;
                const float error = aspect > 0 ? std::abs(std::log(float(s.width) / float(s.height) / aspect)) : 0;
                const bool closer = error < bestAspectError - 1e-3f;
                const bool asClose = std::abs(error - bestAspectError) <= 1e-3f;
                if (closer || (asClose && std::int64_t(s.width) * s.height > std::int64_t(best.width) * best.height)) {
                    best = s;
                    bestAspectError = error;
                }
            }
            return best;
        }
    }

    ui::IntSize ChoosePreviewSize(const std::vector<ui::IntSize>& sizes, float aspect) { return Choose(sizes, aspect, 1920, 1080); }
    ui::IntSize ChooseCaptureSize(const std::vector<ui::IntSize>& sizes, float aspect) {
        return Choose(sizes, aspect, std::numeric_limits<int>::max(), std::numeric_limits<int>::max());
    }

    // --- ImageAnalysis ------------------------------------------------------------------------------

    std::vector<std::uint8_t> YuvToRgba(const ImageFrame& f) {
        std::vector<std::uint8_t> out(std::size_t(std::max(f.width, 0)) * std::max(f.height, 0) * 4);
        if ((f.format != AnalysisFormat::Yuv420 && f.format != AnalysisFormat::Nv21) || f.planeCount < 3) return out;
        const ImagePlane &y = f.planes[0], &u = f.planes[1], &v = f.planes[2];
        auto at = [](const ImagePlane& p, int x, int row) -> int {
            const std::size_t i = std::size_t(row) * p.rowStride + std::size_t(x) * std::max(p.pixelStride, 1);
            return i < p.size ? p.data[i] : 128;
        };
        auto clamp = [](float c) { return std::uint8_t(std::clamp(int(std::lround(c)), 0, 255)); };
        for (int row = 0; row < f.height; ++row) {
            std::uint8_t* d = out.data() + std::size_t(row) * f.width * 4;
            for (int x = 0; x < f.width; ++x, d += 4) {
                const float Y = float(at(y, x, row));
                const float U = float(at(u, x / 2, row / 2)) - 128, V = float(at(v, x / 2, row / 2)) - 128;
                // Full-swing BT.601 (JPEG).
                d[0] = clamp(Y + 1.402f * V);
                d[1] = clamp(Y - 0.344136f * U - 0.714136f * V);
                d[2] = clamp(Y + 1.772f * U);
                d[3] = 255;
            }
        }
        return out;
    }

    ui::IntSize ChooseAnalysisSize(const std::vector<ui::IntSize>& sizes, ui::IntSize target) {
        if (target.width <= 0 || target.height <= 0) return ChooseCaptureSize(sizes);
        const float aspect = float(target.width) / float(target.height);
        float best = 1e9f;
        for (const auto& s : sizes)
            if (s.width > 0 && s.height > 0) best = std::min(best, std::abs(std::log(float(s.width) / float(s.height) / aspect)));
        ui::IntSize covering{}, largest{};
        for (const auto& s : sizes) {
            if (s.width <= 0 || s.height <= 0 || std::abs(std::abs(std::log(float(s.width) / float(s.height) / aspect)) - best) > 1e-3f) continue;
            const std::int64_t area = std::int64_t(s.width) * s.height;
            if (s.width >= target.width && s.height >= target.height
                && (covering.width == 0 || area < std::int64_t(covering.width) * covering.height))
                covering = s;
            if (area > std::int64_t(largest.width) * largest.height) largest = s;
        }
        return covering.width ? covering : largest;
    }

    // --- VideoCapture -------------------------------------------------------------------------------

    namespace {
        // Quality.QUALITIES_ORDER_BY_SIZE.
        constexpr Quality kBySize[] = { Quality::Uhd, Quality::Qhd, Quality::Fhd, Quality::Hd, Quality::Sd };
        std::vector<ui::IntSize> SizesOf(Quality q) {
            switch (q) {
                case Quality::Sd: return { { 720, 480 }, { 640, 480 } };
                case Quality::Hd: return { { 1280, 720 } };
                case Quality::Fhd: return { { 1920, 1080 } };
                case Quality::Qhd: return { { 2560, 1440 } };
                case Quality::Uhd: return { { 3840, 2160 } };
                default: return {};
            }
        }
    }

    std::vector<Quality> SupportedQualities(const CameraInfo& camera) {
        std::vector<Quality> out;
        for (Quality q : kBySize)
            if (QualitySize(camera, q).width > 0) out.push_back(q);
        return out;
    }

    ui::IntSize QualitySize(const CameraInfo& camera, Quality q) {
        for (const ui::IntSize& s : SizesOf(q))
            if (std::find(camera.previewSizes.begin(), camera.previewSizes.end(), s) != camera.previewSizes.end()) return s;
        return {};
    }

    std::vector<Quality> QualitySelector::PrioritizedQualities(const std::vector<Quality>& supported) const {
        std::vector<Quality> out;
        auto add = [&](Quality q) {
            if (std::find(out.begin(), out.end(), q) == out.end()) out.push_back(q);
        };
        if (supported.empty()) return out;
        for (Quality q : qualities) {
            if (q == Quality::Highest) {
                for (Quality s : supported) add(s);
                break;
            }
            if (q == Quality::Lowest) {
                for (auto it = supported.rbegin(); it != supported.rend(); ++it) add(*it);
                break;
            }
            if (std::find(supported.begin(), supported.end(), q) != supported.end()) add(q);
        }
        // addByFallbackStrategy: the supported qualities larger and smaller than the fallback one.
        if (fallbackRule == FallbackRule::None || out.size() == supported.size()) return out;
        const Quality fallback = fallbackQuality == Quality::Highest ? kBySize[0]
                               : fallbackQuality == Quality::Lowest ? kBySize[std::size(kBySize) - 1] : fallbackQuality;
        int index = 0;
        while (index < int(std::size(kBySize)) && kBySize[index] != fallback) ++index;
        std::vector<Quality> larger, smaller;
        for (int i = index - 1; i >= 0; --i)
            if (std::find(supported.begin(), supported.end(), kBySize[i]) != supported.end()) larger.push_back(kBySize[i]);
        for (int i = index + 1; i < int(std::size(kBySize)); ++i)
            if (std::find(supported.begin(), supported.end(), kBySize[i]) != supported.end()) smaller.push_back(kBySize[i]);
        auto addAll = [&](const std::vector<Quality>& v) { for (Quality q : v) add(q); };
        switch (fallbackRule) {
            case FallbackRule::HigherOrLower: addAll(larger); addAll(smaller); break;
            case FallbackRule::Higher: addAll(larger); break;
            case FallbackRule::LowerOrHigher: addAll(smaller); addAll(larger); break;
            case FallbackRule::Lower: addAll(smaller); break;
            case FallbackRule::None: break;
        }
        return out;
    }

    int DefaultVideoBitrate(ui::IntSize size, int frameRate) {
        // VideoConfigUtil.scaleBitrate from the 720p30 8-bit base.
        const double scaled = 4'000'000.0 * (double(size.width) / 1280.0) * (double(size.height) / 720.0) * (double(frameRate) / 30.0);
        return int(scaled);
    }
    int DefaultAudioBitrate(int channels, int sampleRate) {
        return int(156'000.0 * (double(channels) / 2.0) * (double(sampleRate) / 48'000.0));
    }

    std::vector<std::pair<int, int>> RecordingAudioCandidates(int channels, int sampleRate, int fallbackChannels) {
        std::vector<int> counts{ channels };
        for (const int c : { fallbackChannels, 1 })
            if (c > 0 && std::ranges::find(counts, c) == counts.end()) counts.push_back(c);
        std::vector<int> rates{ 192000, 48000, 44100, 24000, 22050, 16000, 12000, 11025, 8000, 4800 };
        std::ranges::stable_sort(rates, [&](int a, int b) {
            const int x = std::abs(a - sampleRate), y = std::abs(b - sampleRate);
            return x != y ? x < y : a < b;
        });
        std::erase(rates, sampleRate);
        rates.insert(rates.begin(), sampleRate);
        std::vector<std::pair<int, int>> out;
        for (const int c : counts) for (const int r : rates) out.emplace_back(c, r);
        return out;
    }

    // --- ZoomMath ---------------------------------------------------------------------------------

    namespace {
        bool NearZero(float v) { return std::abs(v) < 2.0f * std::nextafter(std::abs(v), INFINITY) - 2.0f * std::abs(v) + 1e-30f; }
        bool FloatsEqual(float a, float b) {
            // ZoomMath.areFloatsEqual: |a - b| < 2 ulp(|a - b|), i.e. a == b in practice.
            const float d = std::abs(a - b);
            return d == 0 || d < 2.0f * (std::nextafter(d, INFINITY) - d);
        }
    }

    float LinearZoomFromZoomRatio(float zoomRatio, float minZoomRatio, float maxZoomRatio) {
        if (FloatsEqual(minZoomRatio, maxZoomRatio)) return 0;   // zoom unsupported
        if (zoomRatio == 0 || NearZero(zoomRatio)) return 0;
        if (FloatsEqual(zoomRatio, maxZoomRatio)) return 1;
        if (FloatsEqual(zoomRatio, minZoomRatio)) return 0;
        // The share of the crop width given up, relative to the range.
        const float crop = 1.0f / zoomRatio, cropMax = 1.0f / maxZoomRatio, cropMin = 1.0f / minZoomRatio;
        return std::clamp((cropMin - crop) / (cropMin - cropMax), 0.0f, 1.0f);
    }

    float ZoomRatioFromLinearZoom(float linearZoom, float minZoomRatio, float maxZoomRatio) {
        if (FloatsEqual(linearZoom, 1)) return maxZoomRatio;
        if (FloatsEqual(linearZoom, 0)) return minZoomRatio;
        const float cropMax = 1.0f / maxZoomRatio, cropMin = 1.0f / minZoomRatio;
        const float crop = cropMin - (cropMin - cropMax) * linearZoom;
        return std::clamp(1.0f / crop, minZoomRatio, maxZoomRatio);
    }

    // --- metering ---------------------------------------------------------------------------------

    FocusMeteringAction FocusMeteringAction::Of(MeteringPoint point, int modes) {
        FocusMeteringAction a;
        a.AddPoint(point, modes);
        return a;
    }
    FocusMeteringAction& FocusMeteringAction::AddPoint(MeteringPoint point, int modes) {
        if (modes & kMeteringAf) afPoints.push_back(point);
        if (modes & kMeteringAe) aePoints.push_back(point);
        if (modes & kMeteringAwb) awbPoints.push_back(point);
        return *this;
    }

    std::vector<MeteringRectangle> MeteringRegionsFromMeteringPoints(const std::vector<MeteringPoint>& points, int maxRegions,
                                                                     ui::IntRect crop, float defaultAspectRatio) {
        std::vector<MeteringRectangle> out;
        if (points.empty() || maxRegions == 0 || crop.Empty()) return out;
        const float cropAspect = float(crop.Width()) / float(crop.Height());
        for (const MeteringPoint& p : points) {
            if (int(out.size()) >= maxRegions) break;
            if (!(p.x >= 0 && p.x <= 1 && p.y >= 0 && p.y <= 1)) continue;
            // getFovAdjustedPoint: the point's field of view letterboxed into the crop region's.
            float x = p.x, y = p.y;
            const float fov = p.surfaceAspectRatio.value_or(defaultAspectRatio);
            if (std::abs(fov - cropAspect) > 1e-6f) {
                if (fov > cropAspect) {
                    const float vertical = fov / cropAspect;
                    y = ((vertical - 1) / 2 + y) * (1 / vertical);
                } else {
                    const float horizontal = cropAspect / fov;
                    x = ((horizontal - 1) / 2 + x) * (1 / horizontal);
                }
            }
            // getMeteringRect: centred there, the point's size of the crop region, inside it.
            const int cx = int(float(crop.left) + x * float(crop.Width())), cy = int(float(crop.top) + y * float(crop.Height()));
            const int w = int(p.size * float(crop.Width())), h = int(p.size * float(crop.Height()));
            ui::IntRect r{ cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2 };
            r.left = std::clamp(r.left, crop.left, crop.right);
            r.right = std::clamp(r.right, crop.left, crop.right);
            r.top = std::clamp(r.top, crop.top, crop.bottom);
            r.bottom = std::clamp(r.bottom, crop.top, crop.bottom);
            out.push_back({ r, 1000 });
        }
        return out;
    }

    MeteringPoint PreviewMeteringPoint(ui::Offset tap, ui::IntSize element, int rotation, bool mirror, ui::IntSize previewSize) {
        MeteringPoint p;
        if (element.width <= 0 || element.height <= 0) return p;
        // Undo the preview's transform: the tap in the stretched sensor frame.
        const auto m = PreviewTransform(rotation, mirror, float(element.width), float(element.height));
        const float det = m[0] * m[4] - m[1] * m[3];
        if (det == 0) return p;
        const float dx = tap.x - m[2], dy = tap.y - m[5];
        const float sx = (m[4] * dx - m[1] * dy) / det, sy = (-m[3] * dx + m[0] * dy) / det;
        p.x = sx / float(element.width);
        p.y = sy / float(element.height);
        if (previewSize.width > 0 && previewSize.height > 0) p.surfaceAspectRatio = float(previewSize.width) / float(previewSize.height);
        return p;
    }

    MeteringPoint detail::DisplayPreviewMeteringPoint(ui::Offset tap, ui::IntSize element, int rotation, bool mirror, ui::IntSize preview) {
        // Undo the SurfaceView's centered fill before undoing Camera2 orientation/mirroring.
        if (element.width > 0 && element.height > 0 && preview.width > 0 && preview.height > 0) {
            const auto upright = rotation % 180 != 0 ? ui::IntSize{ preview.height, preview.width } : preview;
            const float scale = std::max(float(element.width) / upright.width, float(element.height) / upright.height);
            tap.x = element.width * (0.5f + (tap.x - element.width * 0.5f) / (scale * upright.width));
            tap.y = element.height * (0.5f + (tap.y - element.height * 0.5f) / (scale * upright.height));
        }
        return PreviewMeteringPoint(tap, element, rotation, mirror, preview);
    }

    MeteringPoint detail::ViewPortMeteringPoint(ui::Offset tap, ui::IntSize element, int rotation, bool mirror,
                                              ui::IntSize preview, ui::IntRect crop, bool nativeDisplay) {
        const bool cropped = !crop.Empty() && preview.width > 0 && preview.height > 0;
        auto point = nativeDisplay ? DisplayPreviewMeteringPoint(tap, element, rotation, mirror, cropped ? crop.GetSize() : preview)
                                   : PreviewMeteringPoint(tap, element, rotation, mirror, preview);
        if (cropped) {
            // Undo display center-fill in the aperture's aspect, then map from the
            // aperture back into the full sensor raster for Camera2 metering.
            point.x = (crop.left + point.x * crop.Width()) / preview.width;
            point.y = (crop.top + point.y * crop.Height()) / preview.height;
            point.surfaceAspectRatio = float(preview.width) / preview.height;
        }
        return point;
    }

    // --- Camera -----------------------------------------------------------------------------------

    namespace {
        CameraError Canceled(std::string m) { return { CameraError::Kind::OperationCanceled, std::move(m) }; }
        CameraError Argument(std::string m) { return { CameraError::Kind::IllegalArgument, std::move(m) }; }
        bool Has(const std::vector<int>& v, int x) { return std::find(v.begin(), v.end(), x) != v.end(); }
        constexpr int kAfModeOff = 0, kAfModeAuto = 1, kAfModeContinuousPicture = 4;
        constexpr int kAeModeOff = 0, kAeModeOn = 1, kAeModeOnAutoFlash = 2, kAeModeOnAlwaysFlash = 3, kAeModeOnExternalFlash = 5;
        constexpr int kAeModeLowLightBoost = 6;
        constexpr std::int64_t kScreenFlashApplyMs = 3000, kScreenFlash3aMs = 2000;
        void RunNextPicture(const std::shared_ptr<Camera::Impl>& m);
        // CapturePipeline's 3A time limits.
        constexpr std::int64_t kCheck3aTimeoutMs = 1000, kCheck3aWithFlashTimeoutMs = 5000, kAutoFocusTimeoutMs = 5000;
        // CameraGraph.Constants3A.DEFAULT_TIME_LIMIT_NS + CHECK_3A_TIMEOUT_BUFFER_IN_MS.
        constexpr std::int64_t kControlFrameTimeoutMs = 3500;

        rt::Job After(std::int64_t ms, kiln::Function<void()> fn) {
            return rt::Launch(rt::Dispatcher::Main(), [](std::int64_t delay, kiln::Function<void()> f) -> rt::Task<> {
                co_await rt::Delay(delay);
                f();
            }(ms, std::move(fn)));
        }
        std::string Format(const char* fmt, float a, float b, float c) {
            char buf[160];
            std::snprintf(buf, sizeof buf, fmt, double(a), double(b), double(c));
            return buf;
        }
    }

    static ui::IntRect ResizeRecordingCrop(ui::IntRect crop, ui::IntSize bounds, ui::IntSize dimensions) {
        if (crop.Empty() || dimensions.width <= 0 || dimensions.height <= 0 ||
            dimensions.width > bounds.width || dimensions.height > bounds.height) return {};
        const int left = std::clamp(crop.left + crop.Width() / 2 - dimensions.width / 2, 0, bounds.width - dimensions.width);
        const int top = std::clamp(crop.top + crop.Height() / 2 - dimensions.height / 2, 0, bounds.height - dimensions.height);
        return {left, top, left + dimensions.width, top + dimensions.height};
    }

    static ui::IntRect MoveCropBetweenApertures(ui::IntRect crop, ui::IntRect from, ui::IntRect to, ui::IntSize bounds) {
        if (crop.Empty() || from.Empty() || to.Empty() || bounds.width <= 0 || bounds.height <= 0) return {};
        const auto project = [](int at, int in, int inLength, int out, int outLength) {
            return out + int(std::lround(double(at - in) * outLength / inLength));
        };
        const auto x = [&](int v) { return project(v, from.left, from.Width(), to.left, to.Width()); };
        const auto y = [&](int v) { return project(v, from.top, from.Height(), to.top, to.Height()); };
        const int left = std::clamp(x(crop.left), 0, bounds.width - 1), top = std::clamp(y(crop.top), 0, bounds.height - 1);
        return {left, top, std::clamp(x(crop.right), left + 1, bounds.width), std::clamp(y(crop.bottom), top + 1, bounds.height)};
    }

    struct Recording::State {
        std::uint64_t handle = 0;                 // the host's; 0 once finished
        kiln::Function<void(const VideoRecordEvent&)> listener;
        RecordingStats stats;
        std::weak_ptr<Camera::Impl> source;
        ui::IntSize size;
        std::string videoMimeType;
        std::optional<CameraResolutionInfo> videoInput;
        std::optional<Quality> videoQuality;
        int frameRate = 0, orientationHint = 0, displayRotation = 0;
        bool croppedSource = false, appEffect = false;
        bool persistent = false;
        bool audio = false, paused = false, muted = false, finished = false, stopping = false;
        VideoRecordEvent::Error stopReason = VideoRecordEvent::Error::None;   // source loss when the host has no error

        void Emit(VideoRecordEvent::Type type, VideoRecordEvent::Error error = VideoRecordEvent::Error::None, std::string message = {},
                  std::string uri = {}) {
            if (finished) return;
            VideoRecordEvent e;
            e.type = type;
            e.stats = stats;
            e.error = error;
            e.message = std::move(message);
            e.outputUri = std::move(uri);
            if (type == VideoRecordEvent::Type::Finalize) {
                finished = true;
                handle = 0;
            }
            if (listener) listener(e);
        }
        void UpdateStats(const RecordingStats& latest) {
            const auto audioState = stats.audioState;
            stats = latest;
            if (stats.audioState == RecordingStats::AudioState::Active || stats.audioState == RecordingStats::AudioState::Disabled)
                stats.audioState = audioState;   // muted / disabled as the recording knows it
        }
        void RequestStop() {
            if (finished || stopping || !handle || !Host().stopRecording) return;
            stopping = true;
            Host().stopRecording(handle);
        }
        void Finish(VideoRecordEvent::Error error, std::string message, std::string outputUri) {
            if (finished) return;
            if (error == VideoRecordEvent::Error::None ||
                (error == VideoRecordEvent::Error::NoValidData && stopReason != VideoRecordEvent::Error::None)) {
                error = stopReason;
                if (error == VideoRecordEvent::Error::SourceInactive && message.empty()) message = "The recording source is inactive.";
            }
            Emit(VideoRecordEvent::Type::Finalize, error, std::move(message), std::move(outputUri));
        }
    };

    struct detail::ConcurrentOpen : std::enable_shared_from_this<ConcurrentOpen> {
        using Members = std::array<std::shared_ptr<Camera::Impl>, 2>;
        struct CompositionLifetime {
            std::shared_ptr<CameraCompositor> compositor;
            ~CompositionLifetime() { compositor->Close(); }
        };
        struct ProducerLease { std::shared_ptr<CompositionLifetime> composition; };
        std::array<std::weak_ptr<Camera::Impl>, 2> members;
        std::array<std::weak_ptr<ProducerLease>, 2> producers;
        std::shared_ptr<CompositionLifetime> compositionLifetime;
        std::optional<rt::Dispatcher::Clock::time_point> retrySince;
        rt::Job retryJob;
        std::uint64_t generation = 0;
        std::array<bool, 2> ready{};
        std::shared_ptr<CameraCompositor> compositor;
        std::array<ui::IntRect,2> compositionCrops{};
        std::array<ui::IntSize,2> compositionRasters{};
        ui::IntRect compositionVideoCrop;
        bool started = false, stopped = false;

        Members LiveMembers() const { return { members[0].lock(), members[1].lock() }; }
        bool Retiring() const { return !producers[0].expired() || !producers[1].expired(); }
        void Opened(std::size_t slot);
        void Retire(const Members& cameras);
        bool Retry(CameraState::Error error, const std::string& message, bool deviceFailure);
        void Stop(CameraState::Error error, const std::string& message);
    };

    namespace {
        std::weak_ptr<detail::ConcurrentOpen> g_ConcurrentOpen;
        std::vector<std::weak_ptr<Camera::Impl>> g_SingleCameras;
    }

    struct Camera::Impl : std::enable_shared_from_this<Impl> {
        std::shared_ptr<detail::ConcurrentOpen> group;
        std::size_t groupSlot = 0;
        CameraInfo info;
        CameraOptions options;
        std::optional<std::vector<OrdinaryCameraFeature>> selectedFeatures;
        std::vector<FeatureSelectionObserver> featureObservers;
        bool selectionPublished = false;
        std::int64_t openRetryCeilingMs = -1;
        bool forceRepeatingStream = true, meteringConfigured = false;
        std::uint64_t handle = 0;
        bool open = false, cameraRemoved = false, disposed = false;
        std::atomic<std::uint64_t> openEpoch = 0;
        ui::IntSize openPreviewSize;
        std::optional<rt::Dispatcher::Clock::time_point> retrySince;
        rt::Job retryJob;
        std::shared_ptr<void> presence;
        rt::MutableStateFlow<CameraState> state{ CameraState{} };
        CameraOutputs outputs;
        std::vector<PhysicalCameraInfo> physicalInfos;
        FlashMode flashMode = FlashMode::Off;

        const PhysicalCameraInfo* Physical(const std::string& id) const {
            if (id.empty()) return nullptr;
            const auto it = std::ranges::find(physicalInfos, id, &PhysicalCameraInfo::id);
            return it != physicalInfos.end() ? &*it : nullptr;
        }
        const std::string& PreviewPhysicalId(CameraPreviewStream stream) const {
            return stream == CameraPreviewStream::Secondary ? outputs.physicalCameras.secondaryPreview : outputs.physicalCameras.preview;
        }
        ui::PlatformSurface PreviewWindow(CameraPreviewStream stream) const {
            if (stream == CameraPreviewStream::Secondary) return outputs.secondaryPreview;
            return sharedSize.width > 0 ? sharedPreview : outputs.preview;
        }
        void SetPreviewSurface(ui::PlatformSurface surface, ui::IntSize size, CameraPreviewStream stream, bool embedded = false);
        int Rotation(const std::string& physicalId, int displayRotation) const {
            if (const auto* sensor = Physical(physicalId)) return RotateFromSensor(sensor->facing, sensor->sensorOrientation, displayRotation);
            return PreviewRotation(info, displayRotation);
        }

        // The repeating request's parts (State3AControl, ZoomControl, EvCompControl, TorchControl).
        float zoomRatio = 1;
        bool torch = false, lowLightBoost = false;
        int evIndex = 0;
        std::optional<int> preferredAfMode;   // AUTO while focus is locked
        std::optional<std::vector<MeteringRectangle>> afRegions, aeRegions, awbRegions;
        bool aeLock = false, awbLock = false;
        CameraRequest applied;
        CameraExtensionControls extensionControls;
        bool physicalFlash = false;
        std::optional<StabilizationMode> stabilization;
        std::uint64_t requestRevision = 0;

        // Operations completing with the next frame that carries their request.
        CameraDone zoomDone, evDone, torchStrengthDone, lowLightBoostDone;
        struct FrameAck {
            CameraDone done;
            rt::Job deadline;
            CameraDone Take() {
                deadline.Cancel();
                return std::exchange(done, {});
            }
        } torchAck, focusCancelAck;
        // The focus and metering in progress.
        struct Focus {
            kiln::Function<void(std::optional<FocusMeteringResult>, std::optional<CameraError>)> done;
            bool triggerAf = false, lockAe = false, lockAwb = false, aeAwbLocked = false;
            rt::Job timeout, autoCancel;
        };
        std::shared_ptr<Focus> focus;
        // Frame waiters: called with each result until they return true.
        std::vector<kiln::Function<bool(const CameraFrameResult&)>> waiters;
        std::optional<CameraFrameResult> lastResult;

        // Pictures, one at a time (TakePictureManager).
        struct Picture {
            OutputFileOptions output;
            ImageCaptureCallbacks callbacks;
            int orientation = 0;
            ui::IntSize jpegSize, snapshotAspect;
            ui::IntRect jpegCrop, rawCrop;
            bool gainMap = false;
        };
        ui::IntSize stillCropAspect;
        int stillCropReference = 0;
        struct InFlightPicture {
            ImageCaptureCallbacks callbacks;
            bool started = false, postviewDelivered = false;
            int progress = -1;
            FlashState flashState = FlashState::Unknown;
            bool screenLighting = false, capture3aStarted = false, flashOverridesBoost = false;
            std::atomic<bool> canceled = false;
            kiln::Function<void()> clearScreenFlash;
            rt::Job screenApplyDeadline;
            void ClearScreenFlash() {
                screenApplyDeadline.Cancel();
                if (auto clear = std::exchange(clearScreenFlash, {})) try { clear(); }
                catch (const std::exception&) { log::Warn("kiln", "camera: screen flash clear callback failed"); }
            }
        };
        std::deque<Picture> pictures;
        bool capturing = false;
        bool captureProgressAvailable = false;
        // Active request identity, even for callers that don't ask for a final callback.
        std::shared_ptr<InFlightPicture> inflight;

        // The analyzer, read on the analysis worker.
        struct Analysis {
            std::mutex mutex;
            std::atomic<bool> replacing{ false };
            kiln::Function<void(const ImageFrame&)> analyzer;
            AnalysisFormat format = AnalysisFormat::Yuv420;
            bool rotateOutput = false, shiftPixels = false;
            ui::IntRect sensorActiveArray;
            AnalysisCoordinates coordinates = AnalysisCoordinates::Original;
            std::mutex viewMutex; // Never held across app analysis or conversion.
            std::optional<std::array<float, 9>> sensorToView;
            ui::IntSize cropBasis;
            ui::IntRect viewPortCrop;
            std::atomic<int> rotation{ 0 };
            std::vector<std::uint8_t> rgba, rotated, nv21, shifted;
            void Deliver(ImageFrame f) {
                std::lock_guard lock(mutex);
                if (replacing || !analyzer) return;
                f.rotationDegrees = rotation.load();
                const ui::IntSize sourceSize{ f.width, f.height };
                f.cropRect = detail::AnalysisBufferCrop(f.cropRect, sourceSize);
                {
                    std::lock_guard viewLock(viewMutex);
                    if (cropBasis == sourceSize && viewPortCrop.right > viewPortCrop.left && viewPortCrop.bottom > viewPortCrop.top) {
                        const auto& viewport = viewPortCrop;
                        const ui::IntRect combined{std::max(f.cropRect.left, viewport.left), std::max(f.cropRect.top, viewport.top),
                            std::min(f.cropRect.right, viewport.right), std::min(f.cropRect.bottom, viewport.bottom)};
                        if (combined.right <= combined.left || combined.bottom <= combined.top) return;
                        f.cropRect = combined;
                    }
                }
                if (shiftPixels && !detail::ShiftAnalysisPlanes(f, shifted)) return;
                if (format == AnalysisFormat::Rgba8888) {
                    rgba = YuvToRgba(f);
                    f.format = AnalysisFormat::Rgba8888;
                    f.planes = {};
                    f.planes[0] = { rgba.data(), rgba.size(), f.width * 4, 4 };
                    f.planeCount = 1;
                }
                // CameraX converts to RGBA before rotating it. Rotating subsampled chroma first
                // changes which pixels share a chroma sample for odd source dimensions.
                int bufferRotation = 0;
                if (rotateOutput) {
                    const int angle = detail::AnalysisQuarterTurn(f.rotationDegrees);
                    if (angle >= 0 && detail::RotateAnalysisPlanes(f, angle, rotated)) {
                        f.cropRect = detail::RotateAnalysisCrop(f.cropRect, sourceSize, angle);
                        bufferRotation = angle;
                        f.rotationDegrees = 0;
                    }
                }
                if (format == AnalysisFormat::Nv21 && !detail::ConvertAnalysisToNv21(f, nv21)) return;
                f.sensorToBufferTransform = detail::AnalysisSensorToBuffer(sensorActiveArray, sourceSize, bufferRotation);
                f.coordinateTransform.reset();
                if (coordinates == AnalysisCoordinates::Sensor && f.sensorToBufferTransform)
                    f.coordinateTransform = detail::InvertAnalysisTransform(*f.sensorToBufferTransform);
                else if (coordinates == AnalysisCoordinates::ViewReferenced) {
                    std::lock_guard viewLock(viewMutex);
                    f.coordinateTransform = sensorToView;
                }
                analyzer(f);
            }
        };
        std::shared_ptr<Analysis> analysis = std::make_shared<Analysis>();
        ui::IntSize viewfinderSize;
        int viewfinderRotation = 0;
        bool configuredPreview = false;
        ui::IntSize configuredAnalysisSize;

        bool PreviewMirrored(CameraPreviewStream stream = CameraPreviewStream::Primary) const {
            const auto* sensor = Physical(PreviewPhysicalId(stream));
            return MirrorsLens(options.previewMirrorMode, sensor ? sensor->facing : info.facing);
        }

        bool VideoMirrored(MirrorMode mode) const {
            const auto* sensor = Physical(outputs.physicalCameras.videoCapture);
            return !highSpeedProfile && MirrorsLens(mode, sensor ? sensor->facing : info.facing);
        }

        bool IsAnalysisViewfinder(CameraPreviewStream stream) const {
            return analysis->coordinates == AnalysisCoordinates::ViewReferenced && options.imageAnalysis->viewfinder == stream;
        }
        void UpdateAnalysisView() {
            if (analysis->coordinates != AnalysisCoordinates::ViewReferenced) return;
            const auto stream = options.imageAnalysis->viewfinder;
            std::optional<std::array<float, 9>> transform;
            const auto& sensorId = PreviewPhysicalId(stream);
            if (open && configuredPreview && PreviewWindow(stream).nativeWindow && sensorId == outputs.physicalCameras.imageAnalysis) {
                const auto* sensor = Physical(sensorId);
                const auto previewSize = stream == CameraPreviewStream::Primary ? outputs.previewSize : outputs.secondaryPreviewSize;
                transform = detail::AnalysisSensorToView(sensor ? sensor->activeArray : info.activeArray, previewSize,
                    viewfinderSize, viewfinderRotation, PreviewMirrored(stream),
                    stream == CameraPreviewStream::Primary ? viewPortPreviewCrop.Value() : viewPortSecondaryCrop.Value());
            }
            std::lock_guard lock(analysis->viewMutex);
            analysis->sensorToView = transform;
        }
        int targetRotation = 0;
        std::optional<int> sensorRotation;
        ui::SensorSubscription rotationSensor;

        void UpdateAnalysisRotation() {
            analysis->rotation = Rotation(outputs.physicalCameras.imageAnalysis, sensorRotation.value_or(targetRotation));
        }
        void StartAutoRotation() {
            if (!options.autoRotationEnabled || rotationSensor ||
                (!options.imageCapture && !options.imageAnalysis && !options.videoCapture)) return;
            rotationSensor = ui::ListenToSensor(ui::SensorType::Accelerometer, ui::kSensorDelayNormal,
                [weak = weak_from_this()](const ui::SensorEvent& e) {
                    auto camera = weak.lock();
                    if (!camera || !camera->open || e.valueCount < 3) return;
                    const auto rotation = detail::CameraAutoRotation(e.values[0], e.values[1], e.values[2], camera->sensorRotation);
                    if (rotation == camera->sensorRotation) return;
                    camera->sensorRotation = rotation;
                    camera->UpdateAnalysisRotation();
                });
        }

        // VideoCapture: the recorder's size, and the recording in progress.
        ui::IntSize videoSize, sharedSize;
        std::vector<ui::IntSize> recordingSizes; // QualitySelector order for ordinary recording.
        std::vector<std::pair<Quality, ui::IntSize>> videoQualities;
        std::optional<HighSpeedVideoProfile> highSpeedProfile;
        std::optional<HdrVideoSelection> hdrVideo;
        std::optional<ui::IntSize> preferredPreview, preferredSecondaryPreview;
        std::vector<ui::IntSize> previewCandidates, stillCandidates, analysisCandidates;
        ui::IntRect viewPortStillCrop, viewPortVideoCrop, viewPortRawCrop;
        ui::IntSize viewPortPlannedPreview, viewPortPlannedSecondary;
        rt::MutableStateFlow<ui::IntRect> viewPortPreviewCrop{ui::IntRect{}}, viewPortSecondaryCrop{ui::IntRect{}};
        rt::MutableStateFlow<MirrorMode> previewMirrorMode{MirrorMode::OnFrontOnly};
        bool hlgPreview = false;
        ui::IntSize hlgPreviewSize;
        rt::MutableStateFlow<std::uint64_t> hlgDisplayOwner{0};
        std::uint64_t hlgPreviewProfile = 1;
        bool hlgShared = false;
        std::shared_ptr<detail::SharedHlgEffect> hlgSharedStage;
        std::vector<std::weak_ptr<void>> processorRetirements;

        bool ProcessorRetiring() {
            std::erase_if(processorRetirements, [](const auto& marker) { return marker.expired(); });
            return !processorRetirements.empty();
        }

        std::shared_ptr<void> NewProcessorRetirement() {
            ProcessorRetiring();
            auto marker = std::make_shared<bool>();
            processorRetirements.emplace_back(marker);
            return marker;
        }

        struct HlgDisplay {
            ui::PlatformSurface surface;
            ui::IntSize size;
            int rotation;
            std::shared_ptr<void> owner;
        };
        struct StockHlgDisplayLease {
            std::shared_ptr<void> retirement;
            std::shared_ptr<void> output;
            // Destroy the stage before releasing the display's BufferQueue or the retirement marker.
            std::shared_ptr<detail::CameraCompositor> stage;
        };
        std::optional<HlgDisplay> pendingHlgDisplay;
        bool UsesProcessedHlgDisplay() const { return hlgPreview && (previewEffect || options.viewPort); }
        rt::Job previewSetupTimer;
        int previewSetupLeases = 0;
        bool deviceReadyForPreview = false, previewSetupTimedOut = false;
        ui::PlatformSurface sharedPreview;
        // The effect for each output, and the stage that applies the preview's when the shared stream
        // also goes to recordings it isn't for.
        std::shared_ptr<CameraEffect> previewEffect, videoEffect, stillEffect;
        std::shared_ptr<detail::CameraCompositor> previewStage;
        std::weak_ptr<Recording::State> recording;
        // Only the secondary camera's recorder drives a composed pair. The other device stays
        // a producer and never acquires an encoder of its own.
        std::array<std::pair<LensFacing, int>, 2> compositionSensors;

        CameraState Base() const { return state.Value(); }
        void SetState(const std::function<void(CameraState&)>& f) {
            CameraState s = state.Value();
            f(s);
            state.SetValue(std::move(s));
        }

        ZoomState Zoom(float ratio) const {
            return { ratio, info.minZoomRatio, info.maxZoomRatio, LinearZoomFromZoomRatio(ratio, info.minZoomRatio, info.maxZoomRatio),
                activeIntrinsicZoomRatio };
        }
        // ZoomCompat.getCropSensorRegion: the active array (the zoom ratio's regions are relative
        // to the zoomed field of view), or the crop region zooming.
        ui::IntRect CropRegion() const {
            const ui::IntRect a = info.activeArray;
            if (info.zoomRatioControl || zoomRatio <= 1) return a;
            const int w = int(float(a.Width()) / zoomRatio), h = int(float(a.Height()) / zoomRatio);
            const int l = a.left + (a.Width() - w) / 2, t = a.top + (a.Height() - h) / 2;
            return { l, t, l + w, t + h };
        }
        int SupportedAeMode(int preferred) const {
            // FocusMeteringControl.getSupportedAeMode / State3AControl.getSupportedAeMode.
            if (info.aeModes.empty()) return kAeModeOn;
            if (Has(info.aeModes, preferred)) return preferred;
            return Has(info.aeModes, kAeModeOn) ? kAeModeOn : kAeModeOff;
        }
        int SupportedAfMode(int preferred) const {
            if (info.afModes.empty()) return kAfModeOff;
            if (Has(info.afModes, preferred)) return preferred;
            if (Has(info.afModes, kAfModeContinuousPicture)) return kAfModeContinuousPicture;
            return Has(info.afModes, kAfModeAuto) ? kAfModeAuto : kAfModeOff;
        }
        bool Extended() const { return options.extensionMode != ExtensionMode::None; }
        bool SupportsScreenFlash() const {
            return info.facing == LensFacing::Front && !Extended() && outputs.physicalCameras.Empty() && !group;
        }
        // The still's request: in the maximum resolution mode, its areas are in that mode's pixels
        // (rescaleRegionsForMaximumResolution).
        CameraRequest StillRequest() {
            CameraRequest r = Request();
            if (!options.imageCapture || !options.imageCapture->ultraHighResolutionSensorEnabled) return r;
            r.maximumResolution = true;
            const ui::IntRect from = info.activeArray, to = info.maximumResolutionActiveArray;
            if (from.Empty() || to.Empty() || from == to) return r;
            const auto scaled = [&](ui::IntRect v) {
                const double x = double(to.Width()) / from.Width(), y = double(to.Height()) / from.Height();
                const auto at = [](int value, int origin, double scale, int out, int low, int high) {
                    return std::clamp(out + int(std::lround((value - origin) * scale)), low, high);
                };
                ui::IntRect o;
                o.left = at(v.left, from.left, x, to.left, to.left, to.right);
                o.top = at(v.top, from.top, y, to.top, to.top, to.bottom);
                o.right = at(v.right, from.left, x, to.left, o.left, to.right);
                o.bottom = at(v.bottom, from.top, y, to.top, o.top, to.bottom);
                return o;
            };
            if (r.cropRegion) r.cropRegion = scaled(*r.cropRegion);
            for (auto* regions : { &r.afRegions, &r.aeRegions, &r.awbRegions })
                if (*regions) for (MeteringRectangle& m : **regions) if (m.weight > 0) m.rect = scaled(m.rect);
            return r;
        }
        bool HasPreview() const { return outputs.preview.nativeWindow || outputs.secondaryPreview.nativeWindow; }
        bool HasSessionPreview() const { return HasPreview() || outputs.extensionPreviewFallbackSize.width > 0; }
        bool HasExtensionRequestOutput() const { return HasSessionPreview() || outputs.jpegSize.width > 0; }
        bool HasTorchRequestOutput() const {
            const auto activeRecording = recording.lock();
            return HasPreview() || outputs.analysisSize.width > 0 || meteringConfigured || (activeRecording && !activeRecording->finished);
        }
        bool HasRepeatingMetadataOutput() const {
            return HasTorchRequestOutput() || (Extended() && HasSessionPreview());
        }
        std::string activePhysicalCameraId;
        float activeIntrinsicZoomRatio = 1;
        void ResetRepeatingMetadata() {
            activePhysicalCameraId.clear();
            activeIntrinsicZoomRatio = 1;
            if (state.Value().nightModeIndicator != NightModeIndicator::Unknown || state.Value().zoom.activeIntrinsicZoomRatio != 1)
                SetState([](CameraState& s) {
                    s.nightModeIndicator = NightModeIndicator::Unknown;
                    s.zoom.activeIntrinsicZoomRatio = 1;
                });
        }
        void UpdateRepeatingMetadata(const CameraFrameResult& result) {
            if (!HasRepeatingMetadataOutput()) return;
            if (!result.activePhysicalCameraId.empty() && activePhysicalCameraId != result.activePhysicalCameraId) {
                activePhysicalCameraId = result.activePhysicalCameraId;
                activeIntrinsicZoomRatio = media::IntrinsicZoomRatio(activePhysicalCameraId);
            }
            auto indicator = state.Value().nightModeIndicator;
            if (const auto value = result.nightModeIndicator; value && info.nightModeIndicatorAvailable) {
                switch (*value) {
                    case int(NightModeIndicator::Recommended): indicator = NightModeIndicator::Recommended; break;
                    case int(NightModeIndicator::NotRecommended): indicator = NightModeIndicator::NotRecommended; break;
                    default: indicator = NightModeIndicator::Unknown; break;
                }
            }
            if (indicator != state.Value().nightModeIndicator || activeIntrinsicZoomRatio != state.Value().zoom.activeIntrinsicZoomRatio)
                SetState([&](CameraState& s) {
                    s.nightModeIndicator = indicator;
                    s.zoom.activeIntrinsicZoomRatio = activeIntrinsicZoomRatio;
                });
        }
        bool HasExtensionZoom() const { return info.zoomRatioControl || extensionControls.cropRegion; }
        bool HasExtensionMetering() const { return info.maxAfRegions > 0 || info.maxAeRegions > 0 || info.maxAwbRegions > 0; }

        bool UsesTorchForScreenFlash() const {
            return inflight && inflight->screenLighting && info.torchForScreenFlash3a && !Has(info.aeModes, kAeModeOnExternalFlash);
        }

        CameraRequest Request() const {
            CameraRequest r;
            if (info.zoomRatioControl) r.zoomRatio = zoomRatio;
            else if (zoomRatio != 1) r.cropRegion = CropRegion();
            const bool lit = inflight && inflight->screenLighting;
            const bool external = lit && Has(info.aeModes, kAeModeOnExternalFlash);
            const bool flashTorch = UsesTorchForScreenFlash();
            r.torch = torch || flashTorch;
            r.allowZeroShutterLag = outputs.zeroShutterLag && flashMode == FlashMode::Off;
            r.aeCompensation = evIndex;
            r.afMode = SupportedAfMode(preferredAfMode.value_or(kAfModeContinuousPicture));
            // The external-light override lasts for this exposure only.
            const int ae = external ? kAeModeOnExternalFlash
                         : lit || torch ? kAeModeOn
                         : lowLightBoost && !(inflight && inflight->flashOverridesBoost) ? kAeModeLowLightBoost
                         : flashMode == FlashMode::On ? kAeModeOnAlwaysFlash
                         : flashMode == FlashMode::Auto ? kAeModeOnAutoFlash : kAeModeOn;
            r.aeMode = SupportedAeMode(ae);
            if (r.torch && r.aeMode == kAeModeOn && info.SupportsTorchStrength())
                r.torchStrengthLevel = torch && !flashTorch ? state.Value().torchStrengthLevel : info.defaultTorchStrengthLevel;
            r.afRegions = afRegions;
            r.aeRegions = aeRegions;
            r.awbRegions = awbRegions;
            r.aeLock = aeLock;
            r.awbLock = awbLock;
            r.revision = requestRevision;
            r.stabilization = stabilization;
            r.targetFrameRate = options.targetFrameRate;
            return r;
        }
        void Apply() {
            if (!open) return;
            CameraRequest r = Request();
            if (r == applied) return;
            if (Extended() || torchAck.done || focusCancelAck.done || torchStrengthDone || lowLightBoost || lowLightBoostDone)
                r.revision = ++requestRevision;
            applied = r;
            if (Host().setRequest) Host().setRequest(handle, r);
        }
        void AwaitControlFrame(FrameAck Impl::*slot, CameraDone done) {
            if (!done) return;
            auto& ack = this->*slot;
            ack.done = std::move(done);
            ++requestRevision;  // a result from before this control was issued cannot acknowledge it
            ack.deadline = After(kControlFrameTimeoutMs, [weak = weak_from_this(), slot] {
                // CameraX completes the public torch/reset operation even on a 3A time limit.
                if (auto camera = weak.lock()) if (auto stop = (camera.get()->*slot).Take()) stop(std::nullopt);
            });
        }
        // Completes `done` with the next frame (the request has reached the camera by then).
        void OnNextFrame(kiln::Function<void()> f) {
            waiters.push_back([f = std::move(f)](const CameraFrameResult&) mutable {
                f();
                return true;
            });
        }

        std::vector<ui::IntSize> Resolutions(const ResolutionSelector& selector, std::span<const ui::IntSize> sizes,
                CameraHost::ResolutionOutput output, const std::string& route = {}, ui::IntSize maximum = {}, bool allowHigh = true) const {
            const auto* physical = Physical(route);
            auto sensor = physical ? physical->activeArray : info.activeArray;
            ui::IntSize sensorSize{sensor.right - sensor.left, sensor.bottom - sensor.top};
            if (sensorSize.width <= 0 || sensorSize.height <= 0) {
                const auto& jpeg = physical ? physical->jpegSizes : info.jpegSizes;
                if (!jpeg.empty()) sensorSize = *std::ranges::max_element(jpeg, {}, [](auto s) { return std::int64_t(s.width) * s.height; });
            }
            const auto reported = allowHigh && Host().resolutionSizes
                ? Host().resolutionSizes(route.empty() ? info.id : route, output) : std::nullopt;
            return detail::OrderCameraResolutions(selector, reported ? std::span<const ui::IntSize>(reported->normal) : sizes,
                reported ? std::span<const ui::IntSize>(reported->high) : std::span<const ui::IntSize>{}, sensorSize, maximum,
                Rotation(route, options.resolutionTargetRotationDegrees));
        }

        std::optional<ui::IntSize> NegotiateAnalysisSize() const {
            // Keep mounted previews and higher-priority stills as they were requested. Analysis
            // has a target size, not a fixed allocation. Don't alter an explicit route or a
            // recorder-owned session whose actual encoder surface is outside this graph.
            if (options.featureGroup || !options.imageAnalysis || outputs.analysisSize.width <= 0 || options.videoCapture ||
                group || Extended() || outputs.rawSize.width > 0 || !outputs.physicalCameras.Empty() ||
                (!HasPreview() && outputs.jpegSize.width <= 0) ||
                (outputs.preview.nativeWindow && !outputs.embeddedPreview)) return std::nullopt;
            using Kind = CameraSessionStreamKind;
            using Support = CameraSessionSupport;
            std::vector<CameraSessionStream> streams;
            if (outputs.preview.nativeWindow) streams.push_back({ Kind::EmbeddedPreview, outputs.previewSize });
            if (outputs.jpegSize.width > 0)
                streams.push_back({ outputs.stillBufferFormat == StillBufferFormat::JpegR ? Kind::JpegUltraHdr : Kind::Jpeg, outputs.jpegSize });
            streams.push_back({ outputs.privateAnalysis ? Kind::PrivateAnalysis : Kind::Yuv, outputs.analysisSize });
            const CameraSessionParameters parameters{ .stabilization = stabilization, .targetFps = options.targetFrameRate };
            if (QueryCameraSessionSupport(info.id, streams, parameters) != Support::Unsupported) return std::nullopt;

            if (options.imageAnalysis->resolutionSelector) {
                for (const auto size : analysisCandidates) {
                    if (size == outputs.analysisSize) continue;
                    streams.back().size = size;
                    if (QueryCameraSessionSupport(info.id, streams, parameters) == Support::Supported) return size;
                }
                return std::nullopt; // Do not undo a caller's filter or its fallback bound.
            }
            auto sizes = outputs.privateAnalysis ? info.previewSizes : info.yuvSizes;
            std::erase(sizes, outputs.analysisSize);
            const auto target = options.imageAnalysis->targetResolution;
            while (!sizes.empty()) {
                const auto next = ChooseAnalysisSize(sizes, target);
                if (next.width <= 0 || next.height <= 0) break;
                streams.back().size = next;
                if (QueryCameraSessionSupport(info.id, streams, parameters) == Support::Supported) return next;
                std::erase(sizes, next);
            }
            // An unavailable or inconclusive query never silently drops a use case. Let the
            // normal platform configure path validate the requested set and publish its error.
            return std::nullopt;
        }

        bool ResolveOrdinaryResolutionGraph(ui::IntSize plannedPreview) {
            const bool videoViewPort = options.viewPort && options.videoCapture && !hdrVideo && !highSpeedProfile;
            const bool shared = videoViewPort && RecordsSharedStream();
            if (options.featureGroup || (options.videoCapture && !videoViewPort) || Extended() || group || highSpeedProfile ||
                (options.imageCapture && options.imageCapture->ultraHighResolutionSensorEnabled) || outputs.rawSize.width > 0 ||
                !outputs.physicalCameras.Empty() || (sharedSize.width > 0 && !videoViewPort) ||
                (!videoViewPort && previewCandidates.empty() && stillCandidates.empty() && analysisCandidates.empty())) return true;
            // Keep the higher-priority still choice as long as a compatible preview/analysis can
            // be found. Unknown doesn't justify dropping a requested size; Camera2 can still try it.
            using Kind = CameraSessionStreamKind;
            using Support = CameraSessionSupport;
            const std::vector<ui::IntSize> defaultPreview{videoViewPort && !shared ? plannedPreview : ui::IntSize{}},
                stillDefault{outputs.jpegSize}, analysisDefault{outputs.analysisSize}, noVideo{{}};
            const auto& previews = shared || previewCandidates.empty() ? defaultPreview : previewCandidates;
            const auto& videos = videoViewPort ? recordingSizes : noVideo;
            const auto& stills = TakesSnapshots() || stillCandidates.empty() ? stillDefault : stillCandidates;
            const auto& analyses = analysisCandidates.empty() ? analysisDefault : analysisCandidates;
            const CameraSessionParameters parameters{ .stabilization = stabilization, .targetFps = options.targetFrameRate };
            bool queried = false;
            for (const auto still : stills) for (const auto video : videos)
            for (const auto preview : previews) for (const auto analysis : analyses) {
                std::vector<CameraSessionStream> graph;
                if (still.width > 0) graph.push_back({outputs.stillBufferFormat == StillBufferFormat::JpegR ? Kind::JpegUltraHdr : Kind::Jpeg, still});
                if (preview.width > 0) graph.push_back({previewEffect ? Kind::ProcessedPreview : Kind::EmbeddedPreview, preview});
                if (analysis.width > 0) graph.push_back({outputs.privateAnalysis ? Kind::PrivateAnalysis : Kind::Yuv, analysis});
                if (video.width > 0) graph.push_back({Kind::ProcessedVideo, video});
                if (graph.size() < 2) return true;
                const auto support = QueryCameraSessionSupport(info.id, graph, parameters);
                if (support == Support::Unsupported) { queried = true; continue; }
                if (preview.width > 0) {
                    preferredPreview = preview;
                    if (previewEffect) sharedSize = preview;
                }
                if (video.width > 0) {
                    videoSize = video;
                    if (shared) sharedSize = video;
                }
                outputs.jpegSize = still;
                outputs.analysisSize = analysis;
                return true;
            }
            return !queried;
        }

        bool CanUseRegularOwner(StillBufferFormat format) const {
            return Host().openRegularPreview && !group && !videoEffect && sharedSize.width <= 0 && !outputs.privateAnalysis && options.physicalCameras.Empty() &&
                (!options.videoCapture || !options.imageAnalysis) &&
                (!options.imageCapture || (format == StillBufferFormat::Jpeg && options.imageCapture->flashMode != FlashMode::Screen));
        }

        // What the camera can record in the format asked for.
        std::vector<Quality> RecordingQualities(const CameraInfo& camera) const {
            const auto& type = options.videoCapture->videoMimeType;
            return type.empty() ? SupportedQualities(camera) : SupportedQualities(camera, type);
        }
        std::vector<HdrVideoProfile> HdrProfiles(int fps) const {
            auto out = detail::HdrVideoProfilesAtRate(info.id, fps, options.videoCapture->hdrProfileSource);
            const auto& type = options.videoCapture->videoMimeType;
            std::erase_if(out, [&](const auto& profile) {
                return (!type.empty() && profile.mimeType != type) ||
                    (videoEffect && (!videoEffect->inputIsSurfaceTexture ||
                        !videoEffect->surfaceProcessor->SupportsDynamicRange(profile.range)));
            });
            return out;
        }

        std::optional<Quality> QualityForInput(ui::IntSize size) const {
            if (hdrVideo) return hdrVideo->encoder.quality;
            if (highSpeedProfile) return highSpeedProfile->quality;
            auto closest = videoQualities.end();
            auto distance = std::numeric_limits<std::int64_t>::max();
            const auto area = [](ui::IntSize s) { return std::int64_t(s.width) * s.height; };
            for (auto i = videoQualities.begin(); i != videoQualities.end(); ++i) {
                if (i->second == size) return i->first;
                const auto areaDiff = std::abs(area(size) - area(i->second));
                if (areaDiff < distance) { distance = areaDiff; closest = i; }
            }
            return closest != videoQualities.end() ? std::optional(closest->first) : std::nullopt;
        }

        ui::IntSize ChooseRecordingSize(bool persistent) const {
            // Binding another camera to a persistent encoder requires its preferred size. A
            // custom preview window has an unknown consumer, and dedicated sessions negotiate
            // their own profiles. Only describe the ordinary graph when its inputs are known.
            if (options.featureGroup || options.viewPort || persistent || recordingSizes.size() < 2 || group || Extended() || highSpeedProfile || hdrVideo ||
                outputs.rawSize.width > 0 || !outputs.physicalCameras.Empty() || outputs.secondaryPreview.nativeWindow ||
                (outputs.preview.nativeWindow && !outputs.embeddedPreview)) return videoSize;
            using Kind = CameraSessionStreamKind;
            using Support = CameraSessionSupport;
            std::vector<CameraSessionStream> streams;
            if (outputs.preview.nativeWindow) streams.push_back({ Kind::EmbeddedPreview, outputs.previewSize });
            if (outputs.jpegSize.width > 0)
                streams.push_back({ outputs.stillBufferFormat == StillBufferFormat::JpegR ? Kind::JpegUltraHdr : Kind::Jpeg, outputs.jpegSize });
            if (outputs.analysisSize.width > 0)
                streams.push_back({ outputs.privateAnalysis ? Kind::PrivateAnalysis : Kind::Yuv, outputs.analysisSize });
            streams.push_back({ CanUseRegularOwner(outputs.stillBufferFormat) ? Kind::Recorder : Kind::Encoder, videoSize });
            const CameraSessionParameters parameters{ .stabilization = stabilization, .targetFps = options.targetFrameRate };
            if (QueryCameraSessionSupport(info.id, streams, parameters) != Support::Unsupported) return videoSize;
            for (std::size_t i = 1; i < recordingSizes.size(); ++i) {
                streams.back().size = recordingSizes[i];
                if (QueryCameraSessionSupport(info.id, streams, parameters) == Support::Supported) return recordingSizes[i];
            }
            // Keep the requested size if no alternative is positively supported. The Android
            // host still checks the exact encoder surface before replacing the live session.
            return videoSize;
        }

        bool ResolveOrdinaryFeatureGroup(ui::IntSize preview) {
            const auto& features = *options.featureGroup;
            struct Choice {
                std::optional<StabilizationMode> stab;
                std::optional<std::pair<int, int>> fps;
                std::optional<Quality> quality;
                std::optional<ImageCaptureFormat> still;
                bool hlg = false;
            };
            struct Resolved {
                Choice features;
                ui::IntSize stillSize, encoderSize;
                StillBufferFormat stillFormat;
                std::optional<HdrVideoSelection> hdr;
                ui::IntSize hlgPreviewSize, previewSize, analysisSize;
                std::uint64_t hlgPreviewProfile = 1;
            };
            if (features.required.empty() && features.preferred.empty()) return false;
            if (features.videoOnly) {
                if (!options.videoCapture || options.imageCapture || options.imageAnalysis) return false;
            } else if (preview.width <= 0 || preview.height <= 0) return false;
            const bool sharedEffect = previewEffect && videoEffect == previewEffect && options.videoCapture;
            const bool snapshots = TakesSnapshots();

            // SessionConfig treats required features as a set and preferred features as a
            // priority list. Validate before filtering choices with missing use cases.
            std::set<OrdinaryCameraFeature> seen(features.required.begin(), features.required.end());
            std::vector<OrdinaryCameraFeature> accepted(seen.begin(), seen.end());
            for (const auto& feature : features.preferred) if (!seen.insert(feature).second) return false;
            if (options.imageCapture && options.imageCapture->outputFormat != ImageCaptureFormat::Jpeg) return false;
            if (options.videoCapture) {
                const auto& selector = options.videoCapture->qualitySelector;
                const QualitySelector defaults;
                if (selector.qualities != defaults.qualities || selector.fallbackRule != defaults.fallbackRule ||
                    selector.fallbackQuality != defaults.fallbackQuality) return false;
            }

            auto add = [&](Choice& choice, const OrdinaryCameraFeature& feature) {
                auto set = [](auto& slot, auto value) {
                    if (slot && *slot != value) return false;
                    slot = value;
                    return true;
                };
                return std::visit([&](auto value) {
                    using T = decltype(value);
                    if constexpr (std::is_same_v<T, StabilizationMode>) {
                        const bool allowed = value == StabilizationMode::Off ||
                            (value == StabilizationMode::Preview && info.previewStabilizationAvailable) ||
                            (value == StabilizationMode::Video && info.videoStabilizationAvailable && options.videoCapture);
                        return allowed && set(choice.stab, value);
                    } else if constexpr (std::is_same_v<T, std::pair<int, int>>) {
                        return std::ranges::find(info.targetFrameRateRanges, value) != info.targetFrameRateRanges.end() && set(choice.fps, value);
                    } else if constexpr (std::is_same_v<T, Quality>) {
                        return options.videoCapture && std::ranges::contains(RecordingQualities(info), value) && set(choice.quality, value);
                    } else if constexpr (std::is_same_v<T, CameraGroupDynamicRange>) {
                        // GroupableFeature.HDR_HLG10 applies to *all* bound preview/video
                        // streams. An SDR companion cannot satisfy a grouped HDR preview.
                        if (value != CameraGroupDynamicRange::Hlg10 || options.imageAnalysis || options.imageCapture ||
                            (options.viewPort && ((!features.videoOnly && !previewEffect && !Host().createHdrPreviewCompositor) ||
                                (options.videoCapture && !Host().selectNamedRecordingCrop))) ||
                            !Host().configure || !Host().close) return false;
                        if (previewEffect && (!previewEffect->inputIsSurfaceTexture ||
                            !previewEffect->surfaceProcessor->SupportsDynamicRange({DynamicRangeEncoding::Hlg, 10}))) return false;
                        if (sharedEffect && !dynamic_cast<SharedSurfaceProcessor*>(previewEffect->surfaceProcessor.get())) return false;
                        if (features.videoOnly ? !Host().openHdrVideo :
                            (!Host().openHlgPreview || !Host().supportsHlgDisplay || !Host().supportsHlgDisplay())) return false;
                        choice.hlg = true;
                        return true;
                    } else {
                        return options.imageCapture && (value == ImageCaptureFormat::Jpeg || (!snapshots && value == ImageCaptureFormat::JpegUltraHdr)) &&
                            (!stillEffect || value == ImageCaptureFormat::Jpeg) && set(choice.still, value);
                    }
                }, feature);
            };
            std::map<int, std::vector<HdrVideoProfile>> hdrProfiles;
            auto query = [&](const Choice& choice) -> std::optional<Resolved> {
                using Kind = CameraSessionStreamKind;
                using Support = CameraSessionSupport;
                Resolved resolved{ .features = choice, .stillSize = outputs.jpegSize, .stillFormat = outputs.stillBufferFormat, .analysisSize = outputs.analysisSize };
                // Standalone video and HLG groups require Camera2 feature-combination queries.
                // Use the pin's fixed 30 fps default for the query and the actual encoder.
                if ((features.videoOnly || choice.hlg) && !choice.fps) {
                    constexpr auto defaultRate = std::pair{30, 30};
                    if (std::ranges::find(info.targetFrameRateRanges, defaultRate) == info.targetFrameRateRanges.end()) return {};
                    resolved.features.fps = defaultRate;
                }
                const CameraSessionParameters parameters{ .stabilization = choice.stab, .targetFps = resolved.features.fps };
                if (choice.hlg) {
                    const int fps = resolved.features.fps->second;
                    const DynamicRange hlg{DynamicRangeEncoding::Hlg, 10};
                    const auto camera = AvailableCameraDynamicRanges(info.id);
                    const auto ranges = ResolveCameraDynamicRanges(camera, std::span(&hlg, 1));
                    if (!ranges) return {};
                    std::vector<CameraSessionStream> targets;
                    if (!features.videoOnly && !sharedEffect) {
                        resolved.hlgPreviewSize = options.videoCapture && !options.previewResolutionSelector
                            ? ChoosePreviewSize(info.previewSizes, PreviewAspect(true)) : preview;
                        resolved.hlgPreviewProfile = ranges->front().id;
                        targets.push_back({ .kind = previewEffect || options.viewPort ? Kind::ProcessedPreview : Kind::Preview, .size = resolved.hlgPreviewSize,
                            .dynamicRangeProfile = std::int64_t(resolved.hlgPreviewProfile) });
                    }
                    auto supportedWithPreview = [&] {
                        if (!targets.empty() && !sharedEffect && !features.videoOnly && !previewCandidates.empty()) {
                            for (const auto size : previewCandidates) {
                                targets.front().size = size;
                                if (QueryCameraSessionSupport(info.id, targets, parameters) == Support::Supported) {
                                    resolved.hlgPreviewSize = size;
                                    return true;
                                }
                            }
                            return false;
                        }
                        return QueryCameraSessionSupport(info.id, targets, parameters) == Support::Supported;
                    };
                    if (!options.videoCapture) return supportedWithPreview() ? std::optional(resolved) : std::nullopt;
                    auto [profiles, inserted] = hdrProfiles.try_emplace(fps);
                    if (inserted) profiles->second = HdrProfiles(fps);
                    targets.push_back({videoEffect || options.viewPort ? Kind::ProcessedVideo : Kind::Recorder});
                    const QualitySelector selector = choice.quality ? QualitySelector{{*choice.quality}, FallbackRule::None}
                                                                   : options.videoCapture->qualitySelector;
                    auto remaining = profiles->second;
                    while (auto selection = SelectHdrVideoProfile(camera, remaining, selector, hlg)) {
                        const auto& encoder = selection->encoder;
                        targets.back().size = encoder.size;
                        targets.back().dynamicRangeProfile = std::int64_t(selection->camera.id);
                        if (supportedWithPreview()) {
                            resolved.encoderSize = encoder.size;
                            if (sharedEffect) {
                                resolved.hlgPreviewSize = encoder.size;
                                resolved.hlgPreviewProfile = selection->camera.id;
                            }
                            resolved.hdr = std::move(selection);
                            return resolved;
                        }
                        // Retry other geometry, never a different codec on a rejected graph.
                        std::erase_if(remaining, [&](const auto& profile) { return profile.size == encoder.size; });
                    }
                    return {};
                }
                std::vector<ui::IntSize> stills = stillCandidates;
                if (options.imageCapture && !snapshots) {
                    if (choice.still) {
                        const bool ultraHdr = *choice.still == ImageCaptureFormat::JpegUltraHdr;
                        resolved.stillFormat = ultraHdr ? StillBufferFormat::JpegR : StillBufferFormat::Jpeg;
                        const auto& sizes = ultraHdr ? info.jpegRSizes : info.jpegSizes;
                        if (const auto& selector = options.imageCapture->resolutionSelector) {
                            if (*choice.still != options.imageCapture->outputFormat) {
                                stills = Resolutions(*selector, sizes, ultraHdr ? CameraHost::ResolutionOutput::JpegR : CameraHost::ResolutionOutput::Jpeg);
                                if (stills.empty()) return {};
                            }
                        } else {
                            const auto aspect = options.imageCapture->targetAspectRatio;
                            resolved.stillSize = ChooseCaptureSize(sizes, aspect > 0 ? aspect : 4.0f / 3.0f);
                        }
                    }
                    if (stills.empty() && resolved.stillSize.width <= 0) return {};
                } else stills.clear();
                const std::vector<ui::IntSize> defaultPreview{features.videoOnly || sharedEffect ? ui::IntSize{} : preview};
                const std::vector<ui::IntSize> defaultStill{resolved.stillSize}, defaultAnalysis{outputs.analysisSize};
                const auto& previewSizes = features.videoOnly || sharedEffect || previewCandidates.empty() ? defaultPreview : previewCandidates;
                const auto& stillSizes = stills.empty() ? defaultStill : stills;
                const auto& analysisSizes = analysisCandidates.empty() ? defaultAnalysis : analysisCandidates;
                const std::vector<ui::IntSize> oneVideo{!options.videoCapture ? ui::IntSize{}
                    : choice.quality ? QualitySize(info, *choice.quality) : ui::IntSize{}};
                const auto& videoSizes = !options.videoCapture || choice.quality ? oneVideo : recordingSizes;
                for (const auto still : stillSizes) for (const auto video : videoSizes) {
                    if (options.videoCapture && video.width <= 0) continue;
                    for (const auto candidate : previewSizes) for (const auto analysis : analysisSizes) {
                        std::vector<CameraSessionStream> streams;
                        if (candidate.width > 0)
                            streams.push_back({previewEffect ? Kind::ProcessedPreview : Kind::EmbeddedPreview, candidate});
                        if (still.width > 0 && !snapshots)
                            streams.push_back({resolved.stillFormat == StillBufferFormat::JpegR ? Kind::JpegUltraHdr : Kind::Jpeg, still});
                        if (analysis.width > 0)
                            streams.push_back({outputs.privateAnalysis ? Kind::PrivateAnalysis : Kind::Yuv, analysis});
                        if (options.videoCapture)
                            streams.push_back({videoEffect || options.viewPort ? Kind::ProcessedVideo
                                : CanUseRegularOwner(resolved.stillFormat) ? Kind::Recorder : Kind::Encoder, video});
                        if (QueryCameraSessionSupport(info.id, streams, parameters) != Support::Supported) continue;
                        resolved.previewSize = candidate;
                        resolved.stillSize = still;
                        resolved.analysisSize = analysis;
                        resolved.encoderSize = video;
                        return resolved;
                    }
                }
                return {};
            };
            Choice required;
            for (const auto& feature : features.required) if (!add(required, feature)) return false;
            // Include first, then skip. A different value of an already fixed type conflicts.
            auto resolve = [&](auto&& self, std::size_t start, const Choice& choice) -> std::optional<Resolved> {
                for (; start < features.preferred.size(); ++start) {
                    auto next = choice;
                    if (!add(next, features.preferred[start])) continue;
                    accepted.push_back(features.preferred[start]);
                    if (auto result = self(self, start + 1, next)) return result;
                    accepted.pop_back();
                }
                return query(choice);
            };
            accepted.reserve(seen.size());
            auto resolved = resolve(resolve, 0, required);
            if (!resolved) return false;
            selectedFeatures = std::move(accepted);
            stabilization = resolved->features.stab;
            options.targetFrameRate = resolved->features.fps;
            if (options.targetFrameRate && options.targetFrameRate->second > 30) info.lowLightBoostAvailable = false;
            outputs.jpegSize = resolved->stillSize;
            outputs.analysisSize = resolved->analysisSize;
            if (preferredPreview && resolved->previewSize.width > 0) preferredPreview = resolved->previewSize;
            if (previewEffect && !sharedEffect && sharedSize.width > 0 && resolved->previewSize.width > 0)
                sharedSize = resolved->previewSize;
            outputs.stillBufferFormat = resolved->stillFormat;
            if (options.imageCapture && resolved->features.still) options.imageCapture->outputFormat = *resolved->features.still;
            if (options.videoCapture) videoSize = resolved->encoderSize;
            if (sharedEffect) sharedSize = videoSize;
            hlgPreview = resolved->features.hlg && !features.videoOnly;
            if (hlgPreview) {
                hlgPreviewSize = resolved->hlgPreviewSize;
                hlgPreviewProfile = resolved->hlgPreviewProfile;
                hlgShared = sharedEffect;
                sharedSize = {}; // The HLG processor never uses the SDR compositor.
            }
            if (resolved->hdr) {
                hdrVideo = std::move(resolved->hdr);
                options.hdrVideo = HdrVideoOptions{ .range = hdrVideo->encoder.range };
                if (hdrVideo->encoder.frameRate > 30) info.lowLightBoostAvailable = false;
            }
            return true;
        }

        detail::RecordingFormat RecordingFormatFor(ui::IntSize size) const {
            auto profile = Host().recordingProfile ? Host().recordingProfile(info.id, size) : std::nullopt;
            const auto& wanted = *options.videoCapture;
            const auto encoders = Host().recordingEncoders ? Host().recordingEncoders() : detail::RecordingEncoders{};
            // The HDR encoder is already selected with the camera; use the normal audio negotiation.
            if (profile && hdrVideo) profile->video.clear();
            return detail::ResolveRecordingFormat(profile ? &*profile : nullptr,
                hdrVideo ? hdrVideo->encoder.mimeType : wanted.videoMimeType, wanted.audioMimeType, encoders);
        }

        void AlignHighSpeedViewPort() {
            // This is metadata only. Constrained high-speed video has no processing node:
            // the original BufferQueue and resolution still lead directly into the encoder.
            if (!highSpeedProfile || viewPortVideoCrop.Empty() || !Host().selectRecordingCrop) return;
            const auto format = RecordingFormatFor(videoSize);
            const auto selected = Host().selectRecordingCrop(format.videoMimeType, viewPortVideoCrop.GetSize(),
                videoSize, highSpeedProfile->framesPerSecond.maximum);
            if (!selected) return;
            const auto aligned = ResizeRecordingCrop(viewPortVideoCrop, videoSize, selected->size);
            if (!aligned.Empty()) viewPortVideoCrop = aligned;
        }

        void UpdateViewPort(ui::IntSize previewSize, ui::IntSize analysisSize, ui::IntSize secondarySize) {
            if (!options.viewPort) return;
            const auto& viewport = *options.viewPort;
            // CameraX projects use cases through one logical active array. With a physical
            // primary selector its adapter takes orientation and facing from that selector.
            const auto& primary = outputs.physicalCameras.preview;
            const auto* anchor = Physical(primary);
            const auto rotation = Rotation(primary, (viewport.targetRotationDegrees % 360 + 360) % 360);
            // A bound recorder's aperture must not change once its encoder starts. Its
            // preview remains a bound use case even if its UI surface temporarily goes away.
            const bool hasVideo = options.videoCapture && videoSize.width > 0;
            const auto stillRaster = TakesSnapshots() ? sharedSize : outputs.jpegSize;
            const auto attachedPreview = previewSize.width > 0 ? previewSize : outputs.extensionPreviewFallbackSize;
            const std::array sizes{hasVideo || hlgPreview || sharedSize.width > 0 ? viewPortPlannedPreview : attachedPreview, stillRaster, analysisSize,
                hasVideo ? videoSize : ui::IntSize{}, outputs.rawSize, hasVideo ? viewPortPlannedSecondary : secondarySize};
            std::vector<ui::IntSize> active;
            for (auto size : sizes) if (size.width > 0 && size.height > 0) active.push_back(size);
            const auto crops = detail::CameraViewPortCrops(info.activeArray,
                (anchor ? anchor->facing : info.facing) == LensFacing::Front, rotation, viewport, active);
            std::array<ui::IntRect, sizes.size()> mapped{};
            for (std::size_t i = 0, index = 0; i < sizes.size(); ++i)
                if (sizes[i].width > 0 && sizes[i].height > 0) mapped[i] = crops[index++];
            viewPortStillCrop = mapped[1];
            // A high-speed binding aligns this once; preview remounts cannot change it.
            if (!highSpeedProfile || viewPortVideoCrop.Empty()) {
                viewPortVideoCrop = mapped[3];
                AlignHighSpeedViewPort();
            }
            viewPortRawCrop = mapped[4];
            {
                std::lock_guard lock(analysis->viewMutex);
                analysis->cropBasis = analysisSize;
                analysis->viewPortCrop = mapped[2];
            }
            viewPortPreviewCrop.SetValue(mapped[0]);
            viewPortSecondaryCrop.SetValue(mapped[5]);
        }

        ui::IntSize ResolveMeteringSize(const CameraOutputs& graph) const {
            if (!forceRepeatingStream || !Host().meteringSizes || HasPreview() || graph.analysisSize.width > 0 ||
                Extended() || hlgPreview || highSpeedProfile || group) return {};
            if (graph.jpegSize.width <= 0 && graph.rawSize.width <= 0 && !options.videoCapture) return {};
            using Type = CameraSessionStreamKind;
            using Support = CameraSessionSupport;
            std::vector<CameraSessionStream> streams;
            if (graph.jpegSize.width > 0)
                streams.push_back({graph.stillBufferFormat == StillBufferFormat::JpegR ? Type::JpegUltraHdr : Type::Jpeg,
                                   graph.jpegSize, graph.physicalCameras.imageCapture});
            if (graph.rawSize.width > 0) streams.push_back({Type::Raw, graph.rawSize});
            auto rate = options.targetFrameRate;
            if (hdrVideo && !rate) rate = std::pair{hdrVideo->encoder.frameRate, hdrVideo->encoder.frameRate};
            if (options.videoCapture && videoSize.width > 0) {
                const auto type = hdrVideo ? (videoEffect || options.viewPort ? Type::ProcessedVideo : Type::Recorder)
                                          : CanUseRegularOwner(graph.stillBufferFormat) ? Type::Recorder : Type::Encoder;
                streams.push_back({type, videoSize, graph.physicalCameras.videoCapture, std::int64_t(graph.meteringProfile)});
            }
            // The descriptor uses the same PRIVATE allocation as analysis, but has no app consumer.
            streams.push_back({.kind=Type::PrivateAnalysis, .dynamicRangeProfile=std::int64_t(graph.meteringProfile)});
            const CameraSessionParameters parameters{.stabilization=stabilization, .targetFps=rate};
            for (auto candidate : Host().meteringSizes(info.id, rate ? rate->second : 0)) {
                if (candidate.width <= 0 || candidate.height <= 0) continue;
                streams.back().size = candidate;
                const auto support = QueryCameraSessionSupport(info.id, streams, parameters);
                if (support == Support::Supported || (support == Support::Unknown && !options.videoCapture)) return candidate;
            }
            return {};
        }

        bool ConfigureOutputs() {
            if (!open || !Host().configure) return true;
            if (Extended() || torchAck.done || focusCancelAck.done || torchStrengthDone || lowLightBoost || lowLightBoostDone)
                ++requestRevision;
            applied = Request();
            configuredPreview = false;
            UpdateAnalysisView();
            const auto analysisSize = NegotiateAnalysisSize();
            auto negotiated = outputs;
            negotiated.analysisSize = analysisSize.value_or(outputs.analysisSize);
            if (hdrVideo) negotiated.meteringProfile = hdrVideo->camera.id;
            negotiated.meteringSize = ResolveMeteringSize(negotiated);
            const bool configured = Host().configure(handle, negotiated, applied);
            meteringConfigured = configured && negotiated.meteringSize.width > 0;
            configuredPreview = configured;
            configuredAnalysisSize = configured ? analysisSize.value_or(outputs.analysisSize) : ui::IntSize{};
            if (configured) UpdateViewPort(outputs.previewSize, configuredAnalysisSize, outputs.secondaryPreviewSize);
            UpdateAnalysisView();
            return configured;
        }

        bool RequiresExplicitOutputs() const {
            return Extended() || highSpeedProfile || hdrVideo || hlgPreview || outputs.rawSize.width > 0 ||
                outputs.privateAnalysis || !outputs.physicalCameras.Empty();
        }

        void Configure() {
            auto screenShot = inflight && inflight->screenLighting ? std::exchange(inflight, {}) : nullptr;
            const bool configured = ConfigureOutputs();
            if (configured && open) PublishFeatureSelection();
            const bool missing = !configured || !HasTorchRequestOutput();
            if (!configured || !HasRepeatingMetadataOutput()) ResetRepeatingMetadata();
            auto strengthOp = missing ? std::exchange(torchStrengthDone, {}) : CameraDone{};
            auto boostOp = missing ? std::exchange(lowLightBoostDone, {}) : CameraDone{};
            if (missing && lowLightBoost)
                SetState([](CameraState& s) { s.lowLightBoost = LowLightBoostState::Inactive; });
            if (stabilization && state.Value().stabilization)
                SetState([](CameraState& s) { s.stabilization.reset(); });
            if (!configured && open) {
                if (group || RequiresExplicitOutputs())
                    OnError(CameraState::Error::StreamConfig, "The camera could not configure the requested outputs.");
                else SetState([](CameraState& s) {
                    s.error = CameraState::Error::StreamConfig;
                    s.errorMessage = "the camera cannot stream to these outputs";
                });
            }
            if (screenShot) {
                screenShot->ClearScreenFlash();
                if (auto done = std::exchange(screenShot->callbacks.onFinished, {}))
                    done({ .error = open ? ImageCaptureResult::Error::CaptureFailed : ImageCaptureResult::Error::CameraClosed,
                           .message = "The screen flash capture session was replaced." });
                capturing = false;
                if (open) RunNextPicture(shared_from_this());
            }
            if (strengthOp) strengthOp(Canceled("The camera has no active torch request."));
            if (boostOp) boostOp(Canceled("The camera has no active low-light boost request."));
        }

        // HdrVideoAspectRatioWorkaround.getDefaultPreviewAspectRatio.
        float PreviewAspect(bool hdrVideo) const { return hdrVideo && info.hdrVideoNeedsMatchingPreview ? 16.0f / 9 : 4.0f / 3; }

        float DefaultPreviewAspect() const { return PreviewAspect(hdrVideo && hdrVideo->encoder.range.bitDepth == 10); }

        // A vendor extension's only video is its preview, and an effect for both draws them once.
        bool RecordsSharedStream() const {
            return hlgShared || (options.videoCapture && sharedSize.width > 0 && (Extended() || (previewEffect && previewEffect == videoEffect)));
        }
        // Pictures come from the preview's effect too (CameraEffect: PREVIEW | IMAGE_CAPTURE).
        bool TakesSnapshots() const { return options.imageCapture && stillEffect && stillEffect->surfaceProcessor; }

        // Draws a stream of `size` into others: changed by the effect, if any.
        std::shared_ptr<detail::CameraCompositor> CreateStage(ui::IntSize size, std::shared_ptr<CameraEffect> effect, const std::string& physicalId,
                                                              kiln::Function<void()> failed, bool retainProcessor = false) {
            if (!Host().createCompositor) return {};
            auto stage = Host().createCompositor(std::span(&size, 1), std::move(failed));
            const std::array layers{ CameraCompositionSettings{} };
            if (!stage || !stage->Input(0).nativeWindow || !stage->SetComposition(layers)) return {};
            if (!effect) return stage;
            const auto* sensor = Physical(physicalId);
            const auto targets = effect->targets;
            return detail::ApplySurfaceEffect(std::move(stage), std::move(effect), {
                .size = size, .targets = targets, .sensorOrientation = sensor ? sensor->sensorOrientation : info.sensorOrientation,
                .frontFacing = (sensor ? sensor->facing : info.facing) == LensFacing::Front,
                .sensorToBuffer = detail::AnalysisSensorToBuffer(sensor ? sensor->activeArray : info.activeArray, size, 0) },
                retainProcessor ? NewProcessorRetirement() : nullptr);
        }

        bool PrepareSharedStream() {
            if (hlgShared) {
                auto stage = detail::StartSharedHlgEffect(previewEffect, HlgPreviewStream(previewEffect->targets),
                                                          NewProcessorRetirement());
                if (!stage || !open || !handle) return false;
                outputs.preview = stage->Input(0);
                outputs.previewSize = hlgPreviewSize;
                outputs.previewLease = stage;
                outputs.streamSharing = hlgSharedStage = std::move(stage);
                return true;
            }
            if (sharedSize.width <= 0 || outputs.streamSharing) return true;
            const auto epoch = openEpoch.load();
            const auto failed = [weak = weak_from_this(), epoch] {
                if (auto camera = weak.lock(); camera && camera->open && camera->openEpoch == epoch)
                    camera->OnError(CameraState::Error::StreamConfig, "The camera's video processor failed.");
            };
            const auto& route = outputs.physicalCameras.preview;
            const bool apart = previewEffect && RecordsSharedStream() && previewEffect != videoEffect;
            const bool retainProcessor = previewEffect && !Extended();
            auto compositor = CreateStage(sharedSize, apart ? nullptr : previewEffect, route, failed, retainProcessor);
            if (!compositor || !open || openEpoch != epoch) return false;
            if (apart) {
                previewStage = CreateStage(sharedSize, previewEffect, route, failed);
                if (!previewStage || !compositor->SetPreview(previewStage->Input(0), {})) return false;
            }
            if (sharedPreview.nativeWindow && !(previewStage ? previewStage : compositor)->SetPreview(sharedPreview, {})) return false;
            if (!open || openEpoch != epoch) return false;
            outputs.preview = compositor->Input(0);
            outputs.previewSize = sharedSize;
            if (retainProcessor) outputs.previewLease = compositor;
            outputs.streamSharing = std::move(compositor);
            return true;
        }

        SurfaceProcessor::Stream HlgPreviewStream(CameraEffectTargets target) const {
            return { .size = hlgPreviewSize, .targets = target,
                .sensorOrientation = info.sensorOrientation, .frontFacing = info.facing == LensFacing::Front,
                .sensorToBuffer = detail::AnalysisSensorToBuffer(info.activeArray, hlgPreviewSize, 0),
                .dynamicRange = {DynamicRangeEncoding::Hlg, 10}, .cameraProfile = hlgPreviewProfile };
        }

        bool InitialPreviewSurfaceReady() const {
            if (hlgShared) return pendingHlgDisplay && pendingHlgDisplay->surface.nativeWindow;
            return sharedSize.width > 0 ? sharedPreview.nativeWindow : outputs.preview.nativeWindow;
        }

        void ArmPreviewSetupTimer() {
            if (!previewSetupTimer.Active()) {
                previewSetupTimer = rt::Launch(rt::Dispatcher::Main(), [](std::weak_ptr<Impl> pending) -> rt::Task<> {
                    co_await rt::Delay(5000);
                    if (auto camera = pending.lock(); camera && camera->handle && camera->previewSetupLeases > 0 &&
                        !camera->InitialPreviewSurfaceReady() && camera->state.Value().type == CameraState::Type::Opening) {
                        camera->previewSetupTimedOut = true;
                        camera->featureObservers.clear();
                        camera->deviceReadyForPreview = false;
                        const auto handle = std::exchange(camera->handle, 0);
                        if (Host().close) Host().close(handle);
                        if (camera->hlgPreview) camera->hlgDisplayOwner.SetValue(0);
                        // Remain OPENING with a sticky stream-config error until this binding is
                        // closed or replaced. The timed-out graph cannot accept a late surface.
                        camera->SetState([](CameraState& s) {
                            s.error = CameraState::Error::StreamConfig;
                            s.errorMessage = "The preview surface was not ready within 5000 ms.";
                        });
                    }
                }(weak_from_this()));
            }
        }

        // UseCaseSurfaceManager: only a bound Preview waits. A camera used exclusively for an
        // analyzer, still capture or recording does not have an unfulfilled preview request.
        std::shared_ptr<void> BeginPreviewSurfaceSetup() {
            if (group || disposed || cameraRemoved || (!handle && !retryJob.Active()) || previewSetupTimedOut || InitialPreviewSurfaceReady() ||
                    (state.Value().type != CameraState::Type::Opening && state.Value().type != CameraState::Type::PendingOpen)) return {};
            ++previewSetupLeases;
            if (handle) ArmPreviewSetupTimer();
            struct Lease {
                explicit Lease(std::weak_ptr<Impl> camera) : owner(std::move(camera)) {}
                std::weak_ptr<Impl> owner;
                ~Lease() {
                    if (auto camera = owner.lock(); camera && --camera->previewSetupLeases == 0) {
                        camera->previewSetupTimer.Cancel();
                        rt::Dispatcher::Main().Post([pending = owner] {
                            if (auto current = pending.lock()) current->TryOpenAfterPreviewSetup();
                        });
                    }
                }
            };
            return std::make_shared<Lease>(weak_from_this());
        }

        bool TryOpenAfterPreviewSetup() {
            if (!deviceReadyForPreview || previewSetupTimedOut || (previewSetupLeases && !InitialPreviewSurfaceReady())) return false;
            OnOpened();
            return true;
        }

        void OnOpened() {
            if (disposed || cameraRemoved) return;
            retrySince.reset();
            if (group) { group->Opened(groupSlot); return; }
            if (previewSetupTimedOut) return;
            if (previewSetupLeases && !InitialPreviewSurfaceReady()) {
                ArmPreviewSetupTimer();
                deviceReadyForPreview = true;
                return;
            }
            deviceReadyForPreview = false;
            previewSetupTimer.Cancel();
            const bool explicitOutputs = RequiresExplicitOutputs();
            if (explicitOutputs && !handle) return;
            open = true;
            if (!PrepareSharedStream()) {
                if (open) OnError(CameraState::Error::StreamConfig, "The camera's video processor could not be configured.");
                return;
            }
            // StateFlow collectors resume synchronously and may immediately queue a still.
            const bool configured = ConfigureOutputs();
            if (!configured && explicitOutputs) {
                OnError(CameraState::Error::StreamConfig, Extended() ? "The camera could not configure its extension outputs."
                    : highSpeedProfile ? "The camera could not configure its constrained high-speed outputs."
                    : hdrVideo ? "The camera could not configure its HDR outputs."
                    : outputs.rawSize.width > 0 ? "The camera could not configure its RAW outputs."
                    : outputs.privateAnalysis ? "The camera could not configure its PRIVATE analysis output."
                                                : "The camera could not configure the requested physical outputs.");
                return;
            }
            if (auto display = std::exchange(pendingHlgDisplay, {}); open && display && !SetSharedHlgDisplay(std::move(*display))) {
                if (open) OnError(CameraState::Error::StreamConfig, "The shared HLG effect refused the display surface.");
                return;
            }
            if (open) PublishOpen(configured);
        }

        bool SetSharedHlgDisplay(HlgDisplay display) {
            const auto stage = hlgSharedStage;
            if (!stage) {
                pendingHlgDisplay = display.surface.nativeWindow ? std::optional(std::move(display)) : std::nullopt;
                TryOpenAfterPreviewSetup();
                return true;
            }
            return stage->SetDisplay(display.surface, display.size, display.rotation, PreviewMirrored(), std::move(display.owner),
                                     viewPortPreviewCrop.Value());
        }

        void PostFeatureSelection(FeatureSelectionObserver observer) {
            rt::Dispatcher::Main().Post([weak = weak_from_this(), observer = std::move(observer)] {
                if (auto camera = weak.lock(); camera && !camera->disposed && camera->selectionPublished)
                    observer(*camera->selectedFeatures);
            });
        }
        void PublishFeatureSelection() {
            if (selectionPublished || !selectedFeatures || disposed) return;
            selectionPublished = true;
            for (auto& observer : std::exchange(featureObservers, {})) PostFeatureSelection(std::move(observer));
        }
        void PublishOpen(bool configured) {
            if (configured) PublishFeatureSelection();
            StartAutoRotation();
            SetState([&](CameraState& s) {
                s.type = CameraState::Type::Open;
                s.error = configured ? CameraState::Error::None : CameraState::Error::StreamConfig;
                s.errorMessage = configured ? "" : "the camera cannot stream to these outputs";
            });
        }
        void OpenDevice() {
            if (disposed || cameraRemoved || previewSetupTimedOut || (group && group->stopped)) return;
            const auto previousEpoch = openEpoch.load();
            SetState([](CameraState& s) { s.type = CameraState::Type::Opening; });
            if (disposed || cameraRemoved || previewSetupTimedOut || openEpoch != previousEpoch) return;
            const auto epoch = ++openEpoch;
            if (group) {
                auto lease = std::make_shared<detail::ConcurrentOpen::ProducerLease>(group->compositionLifetime);
                group->producers[groupSlot] = lease;
                outputs.concurrentLease = std::move(lease);
            }
            auto current = [weak = weak_from_this(), epoch] {
                auto camera = weak.lock();
                return camera && camera->openEpoch == epoch ? camera : nullptr;
            };
            CameraHost::Callbacks callbacks{
                .onOpened = [current] { if (auto i = current()) i->OnOpened(); },
                .onError = [current](CameraState::Error e, std::string message) { if (auto i = current()) i->OnError(e, std::move(message)); },
                .onResult = [current](const CameraFrameResult& r) { if (auto i = current()) i->OnResult(r); },
                .onAnalysisFrame = [current](const ImageFrame& f) { if (auto i = current()) i->analysis->Deliver(f); },
                .onExtensionResult = [current](std::optional<int> strength, std::optional<ExtensionMode> mode) {
                    if (auto i = current(); i && i->open) i->SetState([&](CameraState& s) {
                        if (s.extensionStrength && strength && *strength >= 0 && *strength <= 100) s.extensionStrength = strength;
                        if (s.currentExtensionMode && mode && int(*mode) >= 0) s.currentExtensionMode = mode;
                    });
                },
                .onExtensionRequestError = [current](std::uint64_t revision, std::string message) {
                    if (auto i = current()) i->OnExtensionRequestError(revision, message);
                },
                .onRepeatingRequestError = [current](std::uint64_t revision, std::string message) {
                    if (auto i = current()) i->OnRepeatingRequestError(revision, message);
                },
                .onDisplayPreview = [current](ui::PlatformSurface surface, ui::IntSize size) {
                    if (auto i = current(); i && i->hlgPreview && !i->UsesProcessedHlgDisplay() && i->handle)
                        i->SetPreviewSurface(surface, size, CameraPreviewStream::Primary, true);
                },
                .onProcessedDisplayPreview = [current](ui::PlatformSurface surface, ui::IntSize size, int rotation, std::shared_ptr<void> owner) {
                    auto i = current();
                    if (!i || !i->UsesProcessedHlgDisplay() || !i->handle) return;
                    auto previous = i->outputs.previewLease;
                    if (!surface.nativeWindow) {
                        if (i->hlgShared) { i->SetSharedHlgDisplay({}); return; }
                        i->outputs.previewLease.reset();
                        i->SetPreviewSurface({}, {}, CameraPreviewStream::Primary);
                        return;
                    }
                    const auto inputSize = i->hlgPreviewSize;
                    const auto crop = i->viewPortPreviewCrop.Value();
                    const auto aperture = crop.Empty() ? inputSize : crop.GetSize();
                    const auto expected = rotation % 180 == 0 ? aperture : ui::IntSize{aperture.height, aperture.width};
                    if (expected != size) {
                        i->OnError(CameraState::Error::StreamConfig, "The HLG display buffer does not match the processed preview geometry.");
                        return;
                    }
                    const auto handle = i->handle;
                    if (i->hlgShared) {
                        if (!i->SetSharedHlgDisplay({surface, size, rotation, std::move(owner)}) && i->handle == handle)
                            i->OnError(CameraState::Error::StreamConfig, "The shared HLG effect refused the display surface.");
                        return;
                    }
                    if (!i->previewEffect) {
                        auto lease = std::make_shared<StockHlgDisplayLease>();
                        lease->retirement = i->NewProcessorRetirement();
                        lease->output = std::move(owner);
                        lease->stage = Host().createHdrPreviewCompositor(inputSize, i->hlgPreviewProfile,
                            [current, source = std::weak_ptr(lease)] {
                                if (const auto i = current(); i) {
                                    const auto failed = source.lock();
                                    if (failed && i->outputs.previewLease == failed)
                                        i->OnError(CameraState::Error::StreamConfig, "The HLG preview compositor failed.");
                                }
                            });
                        const auto input = lease->stage ? lease->stage->Input(0) : ui::PlatformSurface{};
                        const std::array layers{CameraCompositionSettings{}};
                        if (!input.nativeWindow || input == surface || !lease->stage->SetComposition(layers) ||
                            !lease->stage->SetPreview(surface, {{ {rotation, i->PreviewMirrored(), crop} }})) {
                            if (i->handle == handle) i->OnError(CameraState::Error::StreamConfig, "The HLG preview compositor refused the display.");
                            return;
                        }
                        if (i->handle != handle) return;
                        i->outputs.previewLease = std::move(lease);
                        i->SetPreviewSurface(input, inputSize, CameraPreviewStream::Primary, true);
                        return;
                    }
                    auto stream = i->HlgPreviewStream(CameraEffectTargets::Preview);
                    stream.output = surface;
                    stream.outputSize = size;
                    stream.outputRotationDegrees = rotation;
                    stream.outputMirrored = i->PreviewMirrored();
                    stream.outputCrop = crop;
                    auto stage = detail::StartHlgDisplayEffect(i->previewEffect, std::move(stream), std::move(owner),
                                                               i->NewProcessorRetirement());
                    if (i->handle != handle) return;
                    if (!stage.input.nativeWindow) {
                        i->OnError(CameraState::Error::StreamConfig, "The HLG preview effect refused the display surface.");
                        return;
                    }
                    i->outputs.previewLease = std::move(stage.lease);
                    i->SetPreviewSurface(stage.input, inputSize, CameraPreviewStream::Primary, true);
                },
                .onDeviceFailure = [current](std::string message) {
                    if (auto i = current()) i->OnError(CameraState::Error::CameraFatal, std::move(message), true);
                },
            };
            if (highSpeedProfile) handle = Host().openHighSpeed(info.id, *highSpeedProfile, options.highSpeed->withPreview, std::move(callbacks));
            else if (hlgPreview) {
                handle = Host().openHlgPreview(info.id, openPreviewSize, hdrVideo ? &*hdrVideo : nullptr, hlgShared, std::move(callbacks));
                hlgDisplayOwner.SetValue(handle);
            }
            else if (hdrVideo) handle = Host().openHdrVideo(info.id, *hdrVideo, options.hdrVideo->withSdrPreview, std::move(callbacks));
            else if (Extended()) handle = Host().openExtension(info.id, options.extensionMode, std::move(callbacks));
            else if (outputs.rawSize.width > 0) handle = Host().openRaw(info.id, std::move(callbacks));
            else {
                if (CanUseRegularOwner(outputs.stillBufferFormat) && (!options.videoCapture || videoSize.width > 0))
                    handle = Host().openRegularPreview(info.id, openPreviewSize, outputs, videoSize, callbacks);
                if (!handle) handle = Host().open(info.id, std::move(callbacks));
            }
        }

        bool RetryDevice(CameraState::Error e, const std::string& message, bool deviceFailure) {
            using Error = CameraState::Error;
            // Preserve the mounted UI surface and negotiated profile. An extension opens a
            // fresh graph; a retained app processor waits for the previous producers to retire.
            const bool contention = e == Error::CameraInUse || e == Error::MaxCamerasInUse;
            const bool unsupportedEffect = Extended() && (previewEffect || videoEffect || stillEffect);
            if (disposed || group || unsupportedEffect || !handle || (!contention && !deviceFailure)) return false;
            const auto now = rt::Dispatcher::Main().Now();
            if (!retrySince) retrySince = now;
            const auto elapsed = now - *retrySince;
            const bool activeResume = contention && Host().activeCameraResume && Host().activeCameraResume();
            const auto limit = CameraRetryLimit(activeResume, openRetryCeilingMs);
            if (elapsed >= limit) return false;
            const auto delay = CameraRetryDelay(activeResume, elapsed);
            // Invalidate before closing: a queued result from the old device cannot
            // open the replacement or complete its controls.
            const auto epoch = ++openEpoch;
            open = false;
            const auto old = std::exchange(handle, 0);
            if (Host().close) Host().close(old);
            lastResult.reset();
            preferredAfMode.reset();
            afRegions.reset(); aeRegions.reset(); awbRegions.reset();
            aeLock = awbLock = false;
            Lost(/*keepSharedPreview=*/true);
            if (disposed || cameraRemoved || openEpoch != epoch) return true;
            retryJob = rt::Launch(rt::Dispatcher::Main(), [](std::weak_ptr<Impl> weak, std::uint64_t epoch,
                    std::int64_t delay, decltype(now) deadline, Error failure) -> rt::Task<> {
                for (;;) {
                    auto i = weak.lock();
                    if (!i || i->openEpoch != epoch || i->disposed) co_return;
                    const auto now = rt::Dispatcher::Main().Now();
                    if (now >= deadline) {
                        const bool retiring = i->ProcessorRetiring();
                        i->OnError(retiring ? Error::CameraFatal : failure,
                            retiring ? "The retiring camera processor did not release its input."
                                     : "The camera could not reopen within its retry budget.");
                        co_return;
                    }
                    i.reset(); // The wait never owns the camera or an input lease.
                    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
                    co_await rt::Delay(std::min<std::int64_t>(delay, remaining));
                    i = weak.lock();
                    if (!i || i->openEpoch != epoch || i->disposed) co_return;
                    if (rt::Dispatcher::Main().Now() >= deadline || i->ProcessorRetiring()) continue;
                    i->OpenDevice();
                    if (!i->handle && !i->disposed) i->OnError(Error::CameraFatal, "the camera cannot be reopened");
                    co_return;
                }
            }(weak_from_this(), epoch, delay, *retrySince + limit, e));
            // Closing the previous owner can consume the budget. Launch then fails
            // synchronously, and its terminal state must win over PendingOpen.
            if (disposed || openEpoch != epoch) return true;
            SetState([&](CameraState& s) {
                s.type = CameraState::Type::PendingOpen;
                s.error = deviceFailure ? Error::OtherRecoverable : e;
                s.errorMessage = message;
                s.lowLightBoost = LowLightBoostState::Off;
                s.stabilization.reset();
            });
            return true;
        }

        void OnError(CameraState::Error e, std::string message, bool deviceFailure = false) {
            if (disposed || cameraRemoved || (previewSetupTimedOut && e != CameraState::Error::CameraRemoved)) return;
            if (group ? group->Retry(e, message, deviceFailure) : RetryDevice(e, message, deviceFailure)) return;
            cameraRemoved = e == CameraState::Error::CameraRemoved;
            const bool fatal = e != CameraState::Error::OtherRecoverable;
            if (group && fatal) { group->Stop(e, message); return; }
            if (group && group->stopped) return;
            if (fatal) {
                selectionPublished = false;
                featureObservers.clear();
                retryJob.Cancel();
                ++openEpoch;
            }
            if (fatal && handle) {
                open = false;
                const auto closedHandle = std::exchange(handle, 0);
                if (Host().close) Host().close(closedHandle);
            }
            if (fatal) Lost();
            SetState([&](CameraState& s) {
                s.error = e;
                s.errorMessage = std::move(message);
                if (fatal) {
                    s.type = CameraState::Type::Closed;
                    s.lowLightBoost = LowLightBoostState::Off;
                    s.stabilization.reset();
                }
            });
        }
        // The camera is gone: pending operations fail as CameraX's do when it closes.
        void Lost(bool keepSharedPreview = false) {
            open = false;
            configuredPreview = false;
            configuredAnalysisSize = {};
            meteringConfigured = false;
            deviceReadyForPreview = false;
            previewSetupTimer.Cancel();
            ResetRepeatingMetadata();
            UpdateAnalysisView();
            rotationSensor.Reset();
            sensorRotation.reset();
            UpdateAnalysisRotation();
            waiters.clear();
            if (zoomDone) std::exchange(zoomDone, {})(Canceled("Camera is not active."));
            if (auto done = torchAck.Take()) done(Canceled("Camera is not active."));
            if (torchStrengthDone) std::exchange(torchStrengthDone, {})(Canceled("Camera is not active."));
            if (lowLightBoostDone) std::exchange(lowLightBoostDone, {})(Canceled("Camera is not active."));
            if (evDone) std::exchange(evDone, {})(Canceled("Camera is not active."));
            if (auto done = focusCancelAck.Take()) done(Canceled("Camera is not active."));
            if (focus) {
                auto f = std::exchange(focus, {});
                f->timeout.Cancel();
                f->autoCancel.Cancel();
                if (f->done) f->done(std::nullopt, Canceled("Camera is not active."));
            }
            auto pending = std::move(pictures);
            pictures.clear();
            capturing = false;
            if (auto shot = std::exchange(inflight, {})) {
                shot->canceled.store(true, std::memory_order_relaxed);
                shot->ClearScreenFlash();
                if (auto done = std::exchange(shot->callbacks.onFinished, {}))
                    done({ .error = ImageCaptureResult::Error::CameraClosed, .message = "Camera is closed." });
            }
            // Finalize only after the host closes the muxer and publishes the output.
            if (auto r = recording.lock(); r && !r->finished) {
                r->source.reset();
                if (r->persistent && !r->stopping && Host().bindRecordingSource && Host().bindRecordingSource(r->handle, 0)) {
                    // Closing a camera removes only the video source of a persistent recorder.
                    recording.reset();
                } else {
                    if (!r->stopping) r->stopReason = VideoRecordEvent::Error::SourceInactive;
                    r->RequestStop();
                }
            }
            pendingHlgDisplay.reset();
            if (hlgPreview) {
                outputs.preview = {};
                outputs.previewSize = {};
                hlgDisplayOwner.SetValue(0);
            }
            const auto retiredPreview = std::exchange(outputs.previewLease, {});
            if (retiredPreview) outputs.preview = {};
            if (auto stream = std::exchange(outputs.streamSharing, {})) {
                outputs.preview = {};
                // The producer retains its own preview lease. Disconnect the UI output now,
                // but leave the app's input alone until the last Camera2/encoder owner releases it.
                if (auto shared = std::exchange(hlgSharedStage, {})) shared->SetDisplay({}, {}, 0, false, {});
                else if (retiredPreview) stream->SetPreview({}, {});
                else if (!Extended() && !hlgShared) stream->Close();
                if (auto stage = std::exchange(previewStage, {})) stage->Close();
                if (!keepSharedPreview) sharedPreview = {};
            }
            for (auto& p : pending)
                if (p.callbacks.onFinished) p.callbacks.onFinished({ .error = ImageCaptureResult::Error::CameraClosed, .message = "Camera is closed." });
        }

        void OnExtensionRequestError(std::uint64_t revision, const std::string& message) {
            if (!open || !Extended() || revision != requestRevision) return;
            applied.revision = 0; // Do not deduplicate a retry of a rejected request.
            const auto error = Canceled(message);
            auto zoom = std::exchange(zoomDone, {}), torchOp = torchAck.Take();
            auto ev = std::exchange(evDone, {}), cancel = focusCancelAck.Take();
            auto f = std::exchange(focus, {});
            if (f) { f->timeout.Cancel(); f->autoCancel.Cancel(); }
            waiters.clear();
            if (zoom) zoom(error);
            if (torchOp) torchOp(error);
            if (ev) ev(error);
            if (cancel) cancel(error);
            if (f && f->done) f->done(std::nullopt, error);
        }

        bool IsPendingTorchStrengthFrame(std::uint64_t revision) const {
            return open && torch && torchStrengthDone && !UsesTorchForScreenFlash() && revision == requestRevision &&
                applied.revision == revision && applied.torchStrengthLevel > 0 && applied.torchStrengthLevel == state.Value().torchStrengthLevel;
        }
        void OnRepeatingRequestError(std::uint64_t revision, const std::string& message) {
            if (!open || revision != requestRevision || applied.revision != revision) return;
            auto strength = IsPendingTorchStrengthFrame(revision) ? std::exchange(torchStrengthDone, {}) : CameraDone{};
            auto boost = !lowLightBoost || applied.aeMode == kAeModeLowLightBoost ? std::exchange(lowLightBoostDone, {}) : CameraDone{};
            auto torchOp = torchAck.Take(), cancel = focusCancelAck.Take();
            if (!strength && !boost && !torchOp && !cancel) return;
            applied.revision = 0; // Don't deduplicate a rejected request.
            if (boost && lowLightBoost) SetState([](CameraState& s) { s.lowLightBoost = LowLightBoostState::Off; });
            if (strength) strength(Canceled(message));
            if (boost) boost(Canceled(message));
            if (torchOp) torchOp(Canceled(message));
            if (cancel) cancel(Canceled(message));
        }

        void OnResult(const CameraFrameResult& r) {
            if (!open || (group && group->stopped)) return;
            auto strength = IsPendingTorchStrengthFrame(r.requestRevision) && r.requestTorchStrength == applied.torchStrengthLevel
                ? std::exchange(torchStrengthDone, {}) : CameraDone{};
            if (Extended() && r.requestRevision != requestRevision) return;
            if (r.requestRevision == requestRevision && r.requestRevision == applied.revision) {
                auto torchOp = torchAck.Take(), cancel = focusCancelAck.Take();
                if (Extended()) {
                    const bool aeReady = r.aeState < 0 || r.aeState == kAeStateConverged || r.aeState == kAeStateFlashRequired || r.aeState == kAeStateLocked;
                    auto zoom = std::exchange(zoomDone, {});
                    auto ev = aeReady && r.exposureCompensation == evIndex ? std::exchange(evDone, {}) : CameraDone{};
                    if (zoom) zoom(std::nullopt);
                    if (ev) ev(std::nullopt);
                }
                if (torchOp) torchOp(std::nullopt);
                if (cancel) cancel(std::nullopt);
                if (!open || r.requestRevision != requestRevision) return;
            }
            UpdateRepeatingMetadata(r);
            if (stabilization && r.stabilization && state.Value().stabilization != r.stabilization)
                SetState([&](CameraState& s) { s.stabilization = r.stabilization; });
            CameraDone boost;
            bool boostRefused = false;
            if (r.requestRevision == requestRevision && applied.revision == requestRevision && r.requestAeMode == applied.aeMode) {
                if (!lowLightBoost) boost = std::exchange(lowLightBoostDone, {});
                else if (r.requestAeMode == kAeModeLowLightBoost && !(inflight && inflight->flashOverridesBoost)) {
                    boost = std::exchange(lowLightBoostDone, {});
                    boostRefused = r.resultAeMode >= 0 && r.resultAeMode != kAeModeLowLightBoost;
                    std::optional<LowLightBoostState> status;
                    if (boostRefused) status = LowLightBoostState::Off;
                    else if (r.lowLightBoost == 0 || r.lowLightBoost == 1) status = LowLightBoostState(r.lowLightBoost);
                    if (status && *status != state.Value().lowLightBoost)
                        SetState([&](CameraState& s) { s.lowLightBoost = *status; });
                }
            }
            if (!open) {
                if (strength) strength(Canceled("Camera is not active."));
                if (boost) boost(Canceled("Camera is not active."));
                return;
            }
            lastResult = r;
            // A waiter may add waiters: run a snapshot, keep those not done.
            auto run = std::move(waiters);
            waiters.clear();
            std::vector<kiln::Function<bool(const CameraFrameResult&)>> keep;
            for (auto& w : run)
                if (!w(r)) keep.push_back(std::move(w));
            for (auto& w : waiters) keep.push_back(std::move(w));
            waiters = std::move(keep);
            if (strength) strength(std::nullopt);
            if (boost) boost(boostRefused ? std::optional(CameraError{ CameraError::Kind::IllegalState,
                "The camera did not apply low-light boost to these outputs." }) : std::nullopt);
        }

        // --- focus and metering (FocusMeteringControl) -------------------------------------------

        float DefaultAspectRatio() const {
            auto size = outputs.preview.nativeWindow ? outputs.previewSize : outputs.secondaryPreviewSize;
            if (size.width <= 0 || size.height <= 0) size = outputs.extensionPreviewFallbackSize;
            if (size.width > 0 && size.height > 0) return float(size.width) / float(size.height);
            const ui::IntRect c = CropRegion();
            return c.Height() > 0 ? float(c.Width()) / float(c.Height()) : 1.0f;
        }
        bool SupportsAfTrigger() const { return Has(info.afModes, kAfModeAuto) || Has(info.afModes, 2 /* MACRO */); }

        static std::vector<MeteringRectangle> DefaultRegions() { return { MeteringRectangle{ {}, 0 } }; }

        void CancelFocusNow(bool resetRegions = true) {
            if (focus) {
                focus->timeout.Cancel();
                focus->autoCancel.Cancel();
            }
            // cancel3ALocksAndResetMode: AF cancelled, regions back to the default, AE / AWB unlocked.
            preferredAfMode.reset();
            if (resetRegions) {
                afRegions = info.maxAfRegions > 0 ? std::optional(DefaultRegions()) : std::nullopt;
                aeRegions = info.maxAeRegions > 0 ? std::optional(DefaultRegions()) : std::nullopt;
                awbRegions = info.maxAwbRegions > 0 ? std::optional(DefaultRegions()) : std::nullopt;
            }
            aeLock = awbLock = false;
            if (open && Host().trigger && (!Extended() || (HasSessionPreview() && extensionControls.autofocus)))
                Host().trigger(handle, Request(), CameraTrigger::AfCancel);
            Apply();
        }
    };

    void detail::ConcurrentOpen::Opened(std::size_t slot) {
        if (stopped || started) return;
        ready[slot] = true;
        if (!ready[0] || !ready[1]) return;
        const auto cameras = LiveMembers();
        if (!cameras[0] || !cameras[1]) {
            Stop(CameraState::Error::CameraFatal, "A concurrent camera was released during open.");
            return;
        }
        started = true;
        const auto currentGeneration = generation;
        // Camera2 needs all devices open before creating the first capture session. NDK
        // CreateCaptureSession reports configuration synchronously; serialize the two calls.
        for (const auto& camera : cameras) {
            camera->open = true;
            const bool configured = camera->ConfigureOutputs();
            if (stopped || generation != currentGeneration) return;
            if (!configured) {
                Stop(CameraState::Error::StreamConfig, "A concurrent camera could not configure its outputs.");
                return;
            }
        }
        retrySince.reset();
        for (const auto& camera : cameras) {
            if (stopped || generation != currentGeneration) return;
            camera->PublishOpen(true);
        }
    }

    void detail::ConcurrentOpen::Retire(const Members& cameras) {
        // Invalidate both generations and clear both handles before either host closes.
        std::array<std::uint64_t, 2> handles{};
        for (std::size_t i = 0; i < cameras.size(); ++i) if (const auto& camera = cameras[i]) {
            ++camera->openEpoch;
            camera->open = false;
            camera->outputs.concurrentLease.reset();
            handles[i] = std::exchange(camera->handle, 0);
        }
        for (auto handle : handles) if (handle && Host().close) Host().close(handle);
    }

    bool detail::ConcurrentOpen::Retry(CameraState::Error error, const std::string& message, bool deviceFailure) {
        using Error = CameraState::Error;
        const bool contention = error == Error::CameraInUse || error == Error::MaxCamerasInUse;
        if (stopped || (!contention && !deviceFailure)) return false;
        const auto cameras = LiveMembers();
        if (!cameras[0] || !cameras[1] || cameras[0]->disposed || cameras[1]->disposed) return false;
        const auto now = rt::Dispatcher::Main().Now();
        if (!retrySince) retrySince = now;
        const auto elapsed = now - *retrySince;
        const bool activeResume = contention && Host().activeCameraResume && Host().activeCameraResume();
        const auto limit = std::min(CameraRetryLimit(activeResume, cameras[0]->openRetryCeilingMs),
                                    CameraRetryLimit(activeResume, cameras[1]->openRetryCeilingMs));
        if (elapsed >= limit) return false;
        const auto delay = CameraRetryDelay(activeResume, elapsed);
        auto keep = shared_from_this();
        const auto attempt = ++generation;
        ready = {};
        started = false;
        Retire(cameras);
        for (const auto& camera : cameras) {
            if (stopped || generation != attempt) return true;
            camera->Lost(/*keepSharedPreview=*/true);
            camera->lastResult.reset();
            camera->preferredAfMode.reset();
            camera->afRegions.reset(); camera->aeRegions.reset(); camera->awbRegions.reset();
            camera->aeLock = camera->awbLock = false;
        }
        if (stopped || generation != attempt) return true;
        retryJob = rt::Launch(rt::Dispatcher::Main(), [](std::weak_ptr<ConcurrentOpen> pending, std::uint64_t attempt,
                std::int64_t delay, decltype(now) deadline) -> rt::Task<> {
            for (;;) {
                auto group = pending.lock();
                if (!group || group->stopped || group->generation != attempt) co_return;
                const auto now = rt::Dispatcher::Main().Now();
                if (now >= deadline) {
                    group->Stop(Error::CameraFatal, "The concurrent camera could not reopen within its retry budget.");
                    co_return;
                }
                const auto wait = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
                group.reset();
                co_await rt::Delay(std::min<std::int64_t>(delay, wait));
                group = pending.lock();
                if (!group || group->stopped || group->generation != attempt) co_return;
                if (group->Retiring() || rt::Dispatcher::Main().Now() >= deadline) continue;
                const auto cameras = group->LiveMembers();
                if (!cameras[0] || !cameras[1]) {
                    group->Stop(Error::CameraFatal, "A concurrent camera was released during recovery.");
                    co_return;
                }
                for (const auto& camera : cameras) {
                    camera->OpenDevice();
                    if (group->stopped || group->generation != attempt) co_return;
                    if (!camera->handle) {
                        group->Stop(Error::CameraFatal, "A concurrent camera cannot be reopened.");
                        co_return;
                    }
                }
                co_return;
            }
        }(weak_from_this(), attempt, delay, *retrySince + limit));
        for (const auto& camera : cameras) {
            if (stopped || generation != attempt) break;
            camera->SetState([&](CameraState& s) {
                s.type = CameraState::Type::PendingOpen;
                s.error = deviceFailure ? Error::OtherRecoverable : error;
                s.errorMessage = message;
                s.lowLightBoost = LowLightBoostState::Off;
                s.stabilization.reset();
            });
        }
        return true;
    }

    void detail::ConcurrentOpen::Stop(CameraState::Error error, const std::string& message) {
        if (std::exchange(stopped, true)) return;
        ++generation;
        retryJob.Cancel();
        const auto cameras = LiveMembers();
        Retire(cameras);
        auto lifetime = std::exchange(compositionLifetime, {});
        if (compositor) {
            if (lifetime) compositor->SetPreview({}, {});
            else compositor->Close(); // Setup failed before a producer took ownership.
        }
        for (const auto& camera : cameras) if (camera) {
            camera->Lost();
            camera->SetState([&](CameraState& state) {
                state.type = CameraState::Type::Closed;
                state.lowLightBoost = LowLightBoostState::Off;
                state.stabilization.reset();
                state.error = error;
                state.errorMessage = message;
            });
        }
    }

    Recording& Recording::operator=(Recording&& o) noexcept {
        if (this != &o) {
            Stop();
            m_State = std::move(o.m_State);
        }
        return *this;
    }
    Recording::~Recording() { Stop(); }
    bool Recording::Active() const { return m_State && !m_State->finished; }
    bool Recording::IsPersistent() const { return m_State && m_State->persistent; }
    std::optional<CameraError> Recording::BindSource(Camera& camera) {
        if (!IsPersistent() || !Active() || m_State->stopping || !m_State->handle || !Host().bindRecordingSource)
            return CameraError{ CameraError::Kind::IllegalState, "The recording cannot accept a source." };
        auto& target = *camera.m_Impl;
        if (auto current = m_State->source.lock()) {
            if (current.get() == &target) return {};
            return CameraError{ CameraError::Kind::IllegalState, "Detach the previous recording source first." };
        }
        if (!target.open || !target.options.videoCapture || target.videoSize.width <= 0)
            return CameraError{ CameraError::Kind::IllegalState, "The camera has no active video source." };
        if (target.options.featureGroup || target.highSpeedProfile || target.hdrVideo || target.outputs.streamSharing ||
            (target.group && target.group->compositor))
            return CameraError{ CameraError::Kind::IllegalState, "This camera cannot accept a persistent recording." };
        if (auto existing = target.recording.lock(); existing && !existing->finished)
            return CameraError{ CameraError::Kind::IllegalState, "The camera already has a recording." };
        const bool transform = m_State->croppedSource || target.options.viewPort;
        bool attached = false;
        if (transform) {
            if (!Host().bindRecordingSourceWithGeometry || m_State->appEffect || target.videoEffect || !target.outputs.physicalCameras.Empty())
                return CameraError{ CameraError::Kind::IllegalState, "This recording source cannot change its viewport geometry." };
            if ((!target.options.videoCapture->videoMimeType.empty() && target.options.videoCapture->videoMimeType != m_State->videoMimeType) ||
                (target.options.targetFrameRate && target.options.targetFrameRate->second != m_State->frameRate))
                return Argument("The camera requests a different codec format or frame rate.");
            const auto raster = target.videoSize;
            const auto aperture = target.options.viewPort ? target.viewPortVideoCrop : ui::IntRect{0,0,raster.width,raster.height};
            const auto rotation = target.Rotation(target.outputs.physicalCameras.videoCapture,
                target.sensorRotation.value_or(m_State->displayRotation));
            if (aperture.Empty()) return Argument("The camera does not supply a video aperture.");
            const RecordingSourceGeometry source{raster, aperture, (rotation - m_State->orientationHint + 360) % 360,
                target.VideoMirrored(target.options.videoCapture->mirrorMode)};
            attached = Host().bindRecordingSourceWithGeometry(m_State->handle, target.handle, source);
        } else {
            if (m_State->size != target.videoSize) {
                m_State->stopReason = VideoRecordEvent::Error::SourceInactive;
                m_State->RequestStop();
                return Argument("The recording resolution changed.");
            }
            attached = Host().bindRecordingSource(m_State->handle, target.handle);
        }
        if (!attached) return CameraError{ CameraError::Kind::IllegalState, "The camera cannot bind the recording stream." };
        m_State->croppedSource = transform;
        const auto raster = target.videoSize;
        m_State->videoInput = CameraResolutionInfo{raster,
            target.options.viewPort ? target.viewPortVideoCrop : ui::IntRect{0,0,raster.width,raster.height},
            target.Rotation(target.outputs.physicalCameras.videoCapture, target.sensorRotation.value_or(m_State->displayRotation))};
        m_State->videoQuality = target.QualityForInput(raster);
        m_State->source = camera.m_Impl;
        target.recording = m_State;
        return {};
    }
    std::optional<CameraError> Recording::DetachSource() {
        if (!IsPersistent() || !Active() || m_State->stopping || !m_State->handle || !Host().bindRecordingSource)
            return CameraError{ CameraError::Kind::IllegalState, "The recording cannot detach its source." };
        if (auto source = m_State->source.lock()) {
            if (!Host().bindRecordingSource(m_State->handle, 0))
                return CameraError{ CameraError::Kind::IllegalState, "The camera cannot detach the recording stream." };
            source->recording.reset();
            if (!source->HasRepeatingMetadataOutput()) source->ResetRepeatingMetadata();
            m_State->source.reset();
        }
        return {};
    }
    void Recording::Pause() {
        if (!Active() || m_State->stopping || m_State->paused) return;
        m_State->paused = true;
        if (m_State->handle && Host().pauseRecording) Host().pauseRecording(m_State->handle, true);
        m_State->Emit(VideoRecordEvent::Type::Pause);
    }
    void Recording::Resume() {
        if (!Active() || m_State->stopping || !m_State->paused) return;
        m_State->paused = false;
        if (m_State->handle && Host().pauseRecording) Host().pauseRecording(m_State->handle, false);
        m_State->Emit(VideoRecordEvent::Type::Resume);
    }
    void Recording::Mute(bool muted) {
        if (!Active() || m_State->stopping || !m_State->audio || m_State->muted == muted) return;
        m_State->muted = muted;
        m_State->stats.audioState = muted ? RecordingStats::AudioState::Muted : RecordingStats::AudioState::Active;
        if (m_State->handle && Host().muteRecording) Host().muteRecording(m_State->handle, muted);
    }
    void Recording::Stop() {
        if (!Active()) return;
        // The host finishes it (Finalize) once the file is complete.
        m_State->RequestStop();
    }

    Camera::Camera(std::string cameraId, CameraOptions options)
        : Camera(std::move(cameraId), std::move(options), {}, 0) {}

    Camera::Camera(std::string cameraId, CameraOptions options, std::shared_ptr<detail::ConcurrentOpen> group, std::size_t slot)
        : m_Impl(std::make_shared<Impl>()) {
        Impl& m = *m_Impl;
        m.group = std::move(group);
        m.groupSlot = slot;
        if (m.group) m.group->members[slot] = m_Impl;
        else if (auto active = g_ConcurrentOpen.lock(); active && !active->stopped) {
            m.OnError(CameraState::Error::CameraInUse, "Concurrent cameras are active; release the group first.");
            return;
        }
        m.options = options;
        m.forceRepeatingStream = options.forceRepeatingStream.value_or(g_ForceRepeatingStream.load(std::memory_order_relaxed));
        m.openRetryCeilingMs = options.openRetryCeilingMs.value_or(g_DefaultRetryCeiling.load(std::memory_order_relaxed));
        if (m.openRetryCeilingMs < -1) {
            m.OnError(CameraState::Error::StreamConfig, "The camera reopen ceiling must not be negative.");
            return;
        }
        if (!IsMirrorMode(m.options.previewMirrorMode) || !Host().supportsPreviewMirrorMode || !Host().supportsPreviewMirrorMode())
            m.options.previewMirrorMode = MirrorMode::OnFrontOnly;
        m.previewMirrorMode.SetValue(m.options.previewMirrorMode);
        if (options.imageCapture) m.flashMode = options.imageCapture->flashMode;
        for (auto& c : Cameras())
            if (c.id == cameraId) m.info = c;
        if (m.info.id.empty()) m.info.id = cameraId;
        const bool extended = options.extensionMode != ExtensionMode::None;
        if (options.imageCapture && options.imageCapture->flashMode == FlashMode::Screen &&
            (!m.SupportsScreenFlash() || !options.physicalCameras.Empty() || !options.imageCapture->screenFlash)) {
            m.OnError(CameraState::Error::StreamConfig, "Screen flash needs an ordinary front camera and a UI light callback.");
            return;
        }
        if (const auto* video = options.videoCapture ? &*options.videoCapture : nullptr) {
            if (!IsMirrorMode(video->mirrorMode)) {
                m.OnError(CameraState::Error::StreamConfig, "Unknown video mirror mode.");
                return;
            }
            // Recorder.Builder.build refuses formats the device doesn't encode.
            if ((!video->videoMimeType.empty() && !std::ranges::contains(SupportedRecordingVideoMimeTypes(), video->videoMimeType)) ||
                (!video->audioMimeType.empty() && !std::ranges::contains(SupportedRecordingAudioMimeTypes(), video->audioMimeType)) ||
                std::ranges::contains(video->audioProcessors, nullptr)) {
                m.OnError(CameraState::Error::StreamConfig, "This device does not encode the requested recording format.");
                return;
            }
        }
        bool surfaceEffects = false;
        if (const char* problem = detail::CameraEffectsProblem(options.effects)) {
            m.OnError(CameraState::Error::StreamConfig, problem);
            return;
        }
        for (const auto& effect : options.effects) {
            using enum CameraEffectTargets;
            surfaceEffects |= effect->surfaceProcessor != nullptr;
            if (effect->Has(Preview)) m.previewEffect = effect;
            if (effect->Has(VideoCapture)) m.videoEffect = effect;
            if (effect->Has(ImageCapture)) m.stillEffect = effect;
        }
        if (surfaceEffects) {
            const bool previewOnly = m.previewEffect && !m.videoEffect && !m.stillEffect;
            // Constrained video keeps its direct codec target. An HDR video may have a separate
            // SDR preview. A feature group may query that preview's real processor input instead
            // of an embedded consumer, but never substitute SDR for an HLG display requirement.
            if (m.group || (!Host().createCompositor && !options.featureGroup && (m.previewEffect || !options.hdrVideo)) ||
                (options.highSpeed && (!previewOnly || !options.highSpeed->withPreview)) ||
                (options.hdrVideo && ((m.previewEffect && (!options.hdrVideo->withSdrPreview || m.previewEffect == m.videoEffect)) || m.stillEffect)) ||
                (options.featureGroup && ((m.previewEffect && !m.previewEffect->inputIsSurfaceTexture) ||
                    (m.videoEffect && !m.videoEffect->inputIsSurfaceTexture) ||
                    (m.previewEffect && options.featureGroup->videoOnly) || (m.videoEffect && !options.videoCapture)))) {
                m.OnError(CameraState::Error::StreamConfig, "These camera outputs do not support the requested surface effects.");
                return;
            }
        }
        if (m.stillEffect && options.imageCapture && (options.imageCapture->outputFormat != ImageCaptureFormat::Jpeg ||
                options.imageCapture->ultraHighResolutionSensorEnabled || !Host().encodeJpeg)) {
            m.OnError(CameraState::Error::StreamConfig, "Effects on pictures need ordinary JPEG capture.");
            return;
        }
        if (options.highSpeed) {
            if (!Host().openHighSpeed || !Host().configure || !Host().close || !options.videoCapture || options.imageCapture || options.imageAnalysis ||
                extended || options.hdrVideo || m.group || !options.physicalCameras.Empty()) {
                m.OnError(CameraState::Error::StreamConfig, "High-speed video requires a constrained camera with only video and optional preview.");
                return;
            }
            m.highSpeedProfile = SelectHighSpeedVideoProfile(AvailableHighSpeedVideoProfiles(cameraId), options.videoCapture->qualitySelector,
                                                              options.highSpeed->frameRate, options.highSpeed->withPreview);
            if (!m.highSpeedProfile) {
                m.OnError(CameraState::Error::StreamConfig, "The requested constrained high-speed profile is not supported.");
                return;
            }
            m.videoSize = m.highSpeedProfile->size;
        }
        if (options.hdrVideo) {
            if (!Host().openHdrVideo || !Host().configure || !Host().close || !options.videoCapture || options.imageCapture ||
                options.imageAnalysis || extended || m.group || !options.physicalCameras.Empty()) {
                m.OnError(CameraState::Error::StreamConfig, "HDR video requires a camera with only video and optional SDR preview.");
                return;
            }
            constexpr std::array<std::uint64_t, 1> standard{ 1 }; // camera2 DynamicRangeProfiles.STANDARD
            const auto companions = options.hdrVideo->withSdrPreview ? std::span<const std::uint64_t>(standard) : std::span<const std::uint64_t>{};
            const int fps = options.targetFrameRate ? options.targetFrameRate->second : 0;
            m.hdrVideo = SelectHdrVideoProfile(AvailableCameraDynamicRanges(cameraId), m.HdrProfiles(fps),
                                               options.videoCapture->qualitySelector, options.hdrVideo->range, companions);
            if (!m.hdrVideo) {
                m.OnError(CameraState::Error::StreamConfig, "The requested HDR camera and encoder combination is not supported.");
                return;
            }
            m.videoSize = m.hdrVideo->encoder.size;
        }
        const auto regularPreviewSizes = extended && options.videoCapture ? m.info.previewSizes : std::vector<ui::IntSize>{};
        const auto& routes = options.physicalCameras;
        const auto* ic = options.imageCapture ? &*options.imageCapture : nullptr;
        const bool ultraHdr = ic && ic->outputFormat == ImageCaptureFormat::JpegUltraHdr;
        const bool rawJpeg = ic && ic->outputFormat == ImageCaptureFormat::RawJpeg;
        const bool raw = rawJpeg || (ic && ic->outputFormat == ImageCaptureFormat::Raw);
        const bool privateAnalysis = options.imageAnalysis && options.imageAnalysis->format == AnalysisFormat::Private;
        if (raw && (extended || m.group || options.imageAnalysis || options.videoCapture || !routes.Empty() ||
                    !Host().openRaw || !Host().captureRaw || !Host().configure || !Host().close)) {
            m.OnError(CameraState::Error::StreamConfig, "RAW still capture requires an ordinary camera with optional preview.");
            return;
        }
        const bool maximumResolution = ic && ic->ultraHighResolutionSensorEnabled;
        if (maximumResolution) {
            // checkUltraHighResolutionConstraintsAndThrow.
            const char* why = !m.info.UltraHighResolutionSensorSupported() ? "on this camera"
                : extended ? "with camera extensions"
                : !routes.Empty() ? "with physical camera outputs"
                : m.group ? "with concurrent cameras"
                : options.featureGroup ? "with feature groups"
                : options.videoCapture ? "with video capture"
                : ic->outputFormat != ImageCaptureFormat::Jpeg ? "with this still format"
                : options.previewStabilizationEnabled == true ? "with preview stabilization" : nullptr;
            if (why) {
                m.OnError(CameraState::Error::StreamConfig, std::string("The ultra high resolution sensor mode is not supported ") + why + ".");
                return;
            }
        }
        if (!routes.Empty()) {
            if (extended) {
                m.OnError(CameraState::Error::StreamConfig, "Vendor extensions cannot select individual physical outputs.");
                return;
            }
            m.physicalInfos = PhysicalCameraInfos(cameraId);
            const auto canRoute = [&](const std::string& id, bool enabled, std::vector<ui::IntSize> PhysicalCameraInfo::*sizes) {
                if (id.empty()) return true;
                const auto* sensor = m.Physical(id);
                return enabled && sensor && ChooseCaptureSize(sensor->*sizes).width > 0;
            };
            if (!routes.secondaryPreview.empty() && (routes.preview.empty() || routes.preview == routes.secondaryPreview)) {
                m.OnError(CameraState::Error::StreamConfig, "Dual physical preview requires two distinct sensor IDs.");
                return;
            }
            if (!canRoute(routes.preview, true, &PhysicalCameraInfo::previewSizes) ||
                !canRoute(routes.secondaryPreview, true, &PhysicalCameraInfo::previewSizes) ||
                !canRoute(routes.imageCapture, ic != nullptr, ultraHdr ? &PhysicalCameraInfo::jpegRSizes : &PhysicalCameraInfo::jpegSizes) ||
                !canRoute(routes.imageAnalysis, options.imageAnalysis.has_value(),
                          privateAnalysis ? &PhysicalCameraInfo::previewSizes : &PhysicalCameraInfo::yuvSizes) ||
                !canRoute(routes.videoCapture, options.videoCapture.has_value(), &PhysicalCameraInfo::previewSizes)) {
                m.OnError(CameraState::Error::StreamConfig, "The logical camera does not expose the requested physical outputs.");
                return;
            }
            m.outputs.physicalCameras = routes;
        }
        std::optional<CameraExtensionCapabilities> caps;
        if (extended) {
            caps = ExtensionCapabilities(cameraId, options.extensionMode);
            if (!caps || !Host().openExtension || options.imageAnalysis ||
                (options.videoCapture && !Host().createCompositor)) {
                m.OnError(CameraState::Error::StreamConfig, "The camera extension does not support these outputs.");
                return;
            }
            m.info.previewSizes = caps->previewSizes;
            m.info.jpegSizes = caps->jpegSizes;
            if (!options.videoCapture) {
                // As in CameraX's extra Preview, a detached target holds the paired stream
                // when the app binds only ImageCapture or its visible surface is not mounted.
                auto& fallback = m.outputs.extensionPreviewFallbackSize;
                fallback = ChoosePreviewSize(m.info.previewSizes, 4.0f / 3);
                if (fallback.width <= 0) fallback = ChooseCaptureSize(m.info.previewSizes, 4.0f / 3);
                if (fallback.width <= 0) {
                    m.OnError(CameraState::Error::StreamConfig, "The extension does not expose the required preview output.");
                    return;
                }
            }
            if (options.imageCapture) {
                const auto format = options.imageCapture->outputFormat;
                if (format == ImageCaptureFormat::JpegUltraHdr) {
                    m.info.jpegSizes = caps->jpegRSizes;
                    m.outputs.stillBufferFormat = StillBufferFormat::JpegR;
                } else if (format == ImageCaptureFormat::Jpeg && caps->jpegSizes.empty()) {
                    m.info.jpegSizes = caps->yuvSizes;
                    m.outputs.stillBufferFormat = StillBufferFormat::Yuv420;
                }
                if ((format != ImageCaptureFormat::Jpeg && format != ImageCaptureFormat::JpegUltraHdr) || m.info.jpegSizes.empty()) {
                    m.OnError(CameraState::Error::StreamConfig, "The camera extension does not report the requested still format.");
                    return;
                }
            }
            m.extensionControls = caps->controls;
            m.physicalFlash = m.info.hasFlashUnit;
            m.info.hasFlashUnit &= caps->controls.flash;
            if (!m.info.hasFlashUnit) m.flashMode = FlashMode::Off;
            m.info.zoomRatioControl &= caps->controls.zoomRatio;
            if (!m.info.zoomRatioControl) m.info.minZoomRatio = 1;
            if (!m.HasExtensionZoom()) m.info.maxZoomRatio = 1;
            if (!caps->controls.autofocus || !caps->controls.afRegions) m.info.maxAfRegions = 0;
            if (!caps->controls.aeRegions) m.info.maxAeRegions = 0;
            if (!caps->controls.awbRegions) m.info.maxAwbRegions = 0;
            m.info.aeLockAvailable &= caps->controls.aeLock;
            m.info.awbLockAvailable &= caps->controls.awbLock;
            if (!caps->controls.exposureCompensation) {
                m.info.exposureCompensationMin = m.info.exposureCompensationMax = 0;
                m.info.exposureCompensationStepNumerator = 0;
                m.info.exposureCompensationStepDenominator = 1;
            }
            m.captureProgressAvailable = caps->captureProcessProgressAvailable;
            m.outputs.postviewEnabled = caps->postviewAvailable && options.imageCapture && options.imageCapture->postviewEnabled;
            m.SetState([&](CameraState& s) {
                if (caps->strengthAvailable) s.extensionStrength = 100;
                if (caps->currentModeAvailable) s.currentExtensionMode = options.extensionMode;
            });
        } else if (ic) {
            if (!raw && !ultraHdr && ic->outputFormat != ImageCaptureFormat::Jpeg) {
                m.OnError(CameraState::Error::StreamConfig, "Invalid still capture format.");
                return;
            }
            if (ultraHdr) m.outputs.stillBufferFormat = StillBufferFormat::JpegR;
        }
        // CameraGraphConfigProvider: explicit OFF wins; then Preview ON; then VideoCapture ON.
        const auto previewStabilization = options.previewStabilizationEnabled;
        const auto videoStabilization = options.videoCapture ? options.videoCapture->stabilizationEnabled : std::nullopt;
        if (previewStabilization == false || videoStabilization == false) m.stabilization = StabilizationMode::Off;
        else if (previewStabilization == true) m.stabilization = StabilizationMode::Preview;
        else if (videoStabilization == true) m.stabilization = StabilizationMode::Video;
        if (extended || m.highSpeedProfile)
            m.info.previewStabilizationAvailable = m.info.videoStabilizationAvailable = false;
        if ((m.stabilization == StabilizationMode::Preview && !m.info.previewStabilizationAvailable) ||
            (m.stabilization == StabilizationMode::Video && !m.info.videoStabilizationAvailable) ||
            (m.stabilization && (extended || m.highSpeedProfile))) {
            m.OnError(CameraState::Error::StreamConfig, "The camera session does not support the requested stabilization mode.");
            return;
        }
        if (options.targetFrameRate) {
            const auto [minimum, maximum] = *options.targetFrameRate;
            if (extended || m.highSpeedProfile || raw || m.group || minimum <= 0 || maximum < minimum ||
                std::ranges::find(m.info.targetFrameRateRanges, *options.targetFrameRate) == m.info.targetFrameRateRanges.end()) {
                m.OnError(CameraState::Error::StreamConfig, "The camera does not support this target frame-rate range.");
                return;
            }
        }
        // Boost is a regular Camera2 AE mode with a maximum frame rate of 30 fps.
        if (extended || m.highSpeedProfile || (m.hdrVideo && m.hdrVideo->encoder.frameRate > 30) ||
            (options.targetFrameRate && options.targetFrameRate->second > 30)) m.info.lowLightBoostAvailable = false;
        // Vendor extension keys and constrained bursts do not promise this ordinary Camera2 control.
        if (extended || m.highSpeedProfile || !m.info.SupportsTorchStrength())
            m.info.defaultTorchStrengthLevel = m.info.maxTorchStrengthLevel = 1;
        else m.info.defaultTorchStrengthLevel = std::clamp(m.info.defaultTorchStrengthLevel, 1, m.info.maxTorchStrengthLevel);
        m.SetState([&](CameraState& s) {
            s.torchStrengthLevel = m.info.defaultTorchStrengthLevel;
            s.zoom = m.Zoom(1);
            s.exposure = { 0, m.info.exposureCompensationMin, m.info.exposureCompensationMax, m.info.exposureCompensationStepNumerator,
                           m.info.exposureCompensationStepDenominator,
                           m.info.exposureCompensationMin != 0 || m.info.exposureCompensationMax != 0 };
        });
        if (!extended && !m.highSpeedProfile && !m.hdrVideo && !raw && !Host().open) {
            m.SetState([](CameraState& s) {
                s.type = CameraState::Type::Closed;
                s.error = CameraState::Error::CameraFatal;
                s.errorMessage = "no camera on this platform";
            });
            return;
        }
        using ResolutionOutput = CameraHost::ResolutionOutput;
        const auto preferred = [](const std::vector<ui::IntSize>& candidates) -> ui::IntSize {
            return candidates.empty() ? ui::IntSize{} : candidates.front();
        };
        if (options.previewResolutionSelector && !m.highSpeedProfile && (!m.hdrVideo || options.hdrVideo->withSdrPreview) &&
                (!options.featureGroup || !options.featureGroup->videoOnly)) {
            const auto& selector = *options.previewResolutionSelector;
            const auto* sensor = m.Physical(routes.preview);
            const auto limit = selector.strategy ? ui::IntSize{} : ui::IntSize{1920, 1080};
            m.previewCandidates = m.Resolutions(selector, sensor ? sensor->previewSizes : m.info.previewSizes,
                ResolutionOutput::Private, routes.preview, limit, !extended);
            m.preferredPreview = preferred(m.previewCandidates);
            if (const auto* secondary = m.Physical(routes.secondaryPreview))
                m.preferredSecondaryPreview = preferred(m.Resolutions(selector, secondary->previewSizes, ResolutionOutput::Private,
                    routes.secondaryPreview, limit, !extended));
            if (m.preferredPreview->width <= 0 || (m.preferredSecondaryPreview && m.preferredSecondaryPreview->width <= 0)) {
                m.OnError(CameraState::Error::StreamConfig, "The preview resolution selector did not leave a supported size.");
                return;
            }
        }
        if (raw) {
            const auto aspect = ic->targetAspectRatio > 0 ? ic->targetAspectRatio : 4.0f / 3.0f;
            m.outputs.rawSize = ic->resolutionSelector ? preferred(m.Resolutions(*ic->resolutionSelector, m.info.rawSizes, ResolutionOutput::Raw))
                                                       : ChooseCaptureSize(m.info.rawSizes, aspect);
            if (rawJpeg && m.info.rawJpegAvailable)
                m.outputs.jpegSize = ic->resolutionSelector ? preferred(m.Resolutions(*ic->resolutionSelector, m.info.jpegSizes, ResolutionOutput::Jpeg))
                                                            : ChooseCaptureSize(m.info.jpegSizes, aspect);
            if (m.outputs.rawSize.width <= 0 || (rawJpeg && m.outputs.jpegSize.width <= 0)) {
                m.OnError(CameraState::Error::StreamConfig, "The camera does not report the requested RAW still outputs.");
                return;
            }
        } else if (ic) {
            const auto* sensor = m.Physical(routes.imageCapture);
            const auto& sizes = maximumResolution ? m.info.maximumResolutionJpegSizes : extended ? m.info.jpegSizes
                : sensor ? (ultraHdr ? sensor->jpegRSizes : sensor->jpegSizes)
                         : (ultraHdr ? m.info.jpegRSizes : m.info.jpegSizes);
            if (ic->resolutionSelector) {
                m.stillCandidates = m.Resolutions(*ic->resolutionSelector, sizes,
                    ultraHdr ? ResolutionOutput::JpegR : ResolutionOutput::Jpeg, routes.imageCapture, {}, !extended && !maximumResolution);
                m.outputs.jpegSize = preferred(m.stillCandidates);
            } else m.outputs.jpegSize = ChooseCaptureSize(sizes, ic->targetAspectRatio > 0 ? ic->targetAspectRatio : 4.0f / 3.0f);
            if ((ultraHdr || ic->resolutionSelector) && m.outputs.jpegSize.width <= 0) {
                m.OnError(CameraState::Error::StreamConfig, ic->resolutionSelector ? "The still resolution selector did not leave a supported size."
                    : "The camera does not report an Ultra HDR still output.");
                return;
            }
        } else if (extended) {
            // CameraX pairs Preview (including StreamSharing) with an internal still use case.
            // This reader is not accessible to the app without imageCapture in CameraOptions.
            if (caps->jpegSizes.empty()) {
                m.outputs.stillBufferFormat = StillBufferFormat::Yuv420;
                m.info.jpegSizes = caps->yuvSizes;
            }
            m.outputs.jpegSize = ChooseCaptureSize(m.info.jpegSizes, 4.0f / 3);
        }
        if (m.TakesSnapshots() && !extended) m.outputs.jpegSize = {};   // no stream of their own
        if (extended && m.outputs.jpegSize.width <= 0) {
            m.OnError(CameraState::Error::StreamConfig, "The extension does not expose the required still output.");
            return;
        }
        if (m.outputs.postviewEnabled && ic && ic->postviewResolutionSelector) {
            const auto view = Host().queryPostviewSizes ? Host().queryPostviewSizes(cameraId, options.extensionMode,
                m.outputs.jpegSize, m.outputs.stillBufferFormat) : std::nullopt;
            if (!view || view->sizes.empty()) m.outputs.postviewEnabled = false;
            else {
                const auto format = view->format == StillBufferFormat::JpegR ? ResolutionOutput::JpegR
                                  : view->format == StillBufferFormat::Yuv420 ? ResolutionOutput::Yuv : ResolutionOutput::Jpeg;
                const auto selected = m.Resolutions(*ic->postviewResolutionSelector, view->sizes, format, {}, {}, false);
                if (selected.empty()) {
                    m.OnError(CameraState::Error::StreamConfig, "The postview resolution selector left no supported size.");
                    return;
                }
                m.outputs.selectedPostview = CameraPostviewOutput{selected.front(), view->format};
            }
        }
        if (options.videoCapture && !m.highSpeedProfile && !m.hdrVideo) {
            CameraInfo videoInfo;
            const auto* sensor = m.Physical(routes.videoCapture);
            videoInfo.previewSizes = extended ? regularPreviewSizes : sensor ? sensor->previewSizes : m.info.previewSizes;
            const auto supported = m.RecordingQualities(videoInfo);
            for (const auto quality : supported) m.videoQualities.emplace_back(quality, QualitySize(videoInfo, quality));
            const auto prioritized = options.videoCapture->qualitySelector.PrioritizedQualities(supported);
            for (const auto quality : prioritized) m.recordingSizes.push_back(QualitySize(videoInfo, quality));
            if (!m.recordingSizes.empty()) m.videoSize = m.recordingSizes.front();
            else if (sensor || extended || !options.videoCapture->videoMimeType.empty()) {
                m.OnError(CameraState::Error::StreamConfig, !options.videoCapture->videoMimeType.empty() ? "The camera cannot record in this video format."
                                                          : sensor ? "The physical camera does not expose a matching recording size."
                                                                  : "The camera does not expose a matching recording size.");
                return;
            }
            if (extended) {
                const auto aspect = float(m.videoSize.width) / float(m.videoSize.height);
                m.sharedSize = ChoosePreviewSize(m.info.previewSizes, aspect);
                if (m.sharedSize.width <= 0) m.sharedSize = ChooseCaptureSize(m.info.previewSizes, aspect);
                if (m.sharedSize.width <= 0) {
                    m.OnError(CameraState::Error::StreamConfig, "The extension does not expose a usable processed preview.");
                    return;
                }
            }
        }
        if (m.previewEffect && m.sharedSize.width <= 0) {
            m.sharedSize = options.videoCapture && m.previewEffect == m.videoEffect ? m.videoSize : PreviewSize();
            if (m.sharedSize.width <= 0) {
                m.OnError(CameraState::Error::StreamConfig, "The camera has no stream for the effect.");
                return;
            }
        }
        if (options.imageAnalysis) {
            const auto& analysis = *options.imageAnalysis;
            if (privateAnalysis && (!m.info.privateAnalysisAvailable || analysis.outputImageRotationEnabled)) {
                m.OnError(CameraState::Error::StreamConfig, "PRIVATE analysis needs a supported camera and does not rotate buffers.");
                return;
            }
            m.outputs.privateAnalysis = privateAnalysis;
            switch (analysis.backpressure) {
                case AnalysisBackpressure::KeepOnlyLatest: break;
                case AnalysisBackpressure::BlockProducer:
                    if (analysis.queueDepth > 0) {
                        m.outputs.analysisFifoDepth = analysis.queueDepth;
                        break;
                    }
                    [[fallthrough]];
                default:
                    m.OnError(CameraState::Error::StreamConfig, "Invalid image analysis backpressure or queue depth.");
                    return;
            }
            const auto* sensor = m.Physical(routes.imageAnalysis);
            const auto& sizes = privateAnalysis ? (sensor ? sensor->previewSizes : m.info.previewSizes)
                                                : (sensor ? sensor->yuvSizes : m.info.yuvSizes);
            if (analysis.resolutionSelector) {
                auto selector = *analysis.resolutionSelector;
                if (!selector.strategy && analysis.targetResolution.width > 0 && analysis.targetResolution.height > 0)
                    selector.strategy = ResolutionStrategy{analysis.targetResolution, ResolutionFallback::ClosestHigherThenLower};
                m.analysisCandidates = m.Resolutions(selector, sizes, privateAnalysis ? ResolutionOutput::Private : ResolutionOutput::Yuv, routes.imageAnalysis);
                m.outputs.analysisSize = preferred(m.analysisCandidates);
            } else m.outputs.analysisSize = ChooseAnalysisSize(sizes, analysis.targetResolution);
            if (m.outputs.analysisSize.width <= 0) {
                m.OnError(CameraState::Error::StreamConfig, "The camera does not declare the requested analysis output.");
                return;
            }
            m.analysis->format = analysis.format;
            m.analysis->rotateOutput = analysis.outputImageRotationEnabled;
            m.analysis->shiftPixels = !privateAnalysis && analysis.onePixelShiftEnabled.value_or(m.info.analysisNeedsPixelShift);
            m.analysis->coordinates = analysis.coordinates;
            m.analysis->sensorActiveArray = sensor ? sensor->activeArray : m.info.activeArray;
            m.analysis->rotation = m.Rotation(routes.imageAnalysis, 0);
        }
        if (options.featureGroup && (extended || m.highSpeedProfile || m.hdrVideo || raw || m.group || !routes.Empty() ||
                options.previewStabilizationEnabled || (options.videoCapture && options.videoCapture->stabilizationEnabled) ||
                options.targetFrameRate || !m.ResolveOrdinaryFeatureGroup(PreviewSize()))) {
            m.OnError(CameraState::Error::StreamConfig, "No supported ordinary Camera2 feature group for these outputs.");
            return;
        }
        if (surfaceEffects && !m.hlgPreview && !Host().createCompositor && (m.previewEffect || !m.hdrVideo)) {
            m.OnError(CameraState::Error::StreamConfig, "The camera effect requires a platform compositor.");
            return;
        }
        if (!m.ResolveOrdinaryResolutionGraph(PreviewSize())) {
            m.OnError(CameraState::Error::StreamConfig, "Camera2 rejected all combinations allowed by the resolution selectors.");
            return;
        }
        if (options.viewPort) {
            const auto& viewport = *options.viewPort;
            const bool canCropJpeg = m.TakesSnapshots() ? bool(Host().encodeJpeg)
                : m.outputs.jpegSize.width <= 0 || (m.outputs.stillBufferFormat == StillBufferFormat::JpegR
                    ? bool(Host().cropUltraHdrJpeg) : bool(Host().encodeJpeg));
            const bool canCropVideo = !options.videoCapture || m.highSpeedProfile || (m.hdrVideo
                ? bool(Host().selectNamedRecordingCrop) : bool(Host().selectRecordingCrop && Host().createCompositor));
            const auto canCropEffect = [](const auto& effect) {
                return !effect || effect->surfaceProcessor->SupportsOutputCrop();
            };
            // Ordinary processors still see their full input. The display samples its aperture
            // and the downstream stock recorder/snapshot paths do their own crop.
            const bool sdrEffects = !m.hdrVideo && !m.hlgPreview;
            const bool canCropEffects = !surfaceEffects || sdrEffects || (!m.stillEffect &&
                (!m.previewEffect || (m.hlgPreview && canCropEffect(m.previewEffect))) && canCropEffect(m.videoEffect));
            if (!canCropJpeg || !canCropVideo || !canCropEffects || (m.group && m.group->compositor) ||
                viewport.aspectRatio.width <= 0 || viewport.aspectRatio.height <= 0 ||
                viewport.targetRotationDegrees % 90 != 0 || m.info.activeArray.right <= m.info.activeArray.left ||
                m.info.activeArray.bottom <= m.info.activeArray.top) {
                m.OnError(CameraState::Error::StreamConfig, "The viewport requires compatible outputs from one sensor.");
                return;
            }
            // Before layout, give the viewfinder its prospective aspect. A recording keeps
            // that same aperture even when the UI viewfinder is unmounted.
            m.viewPortPlannedPreview = m.options.featureGroup && m.options.featureGroup->videoOnly ? ui::IntSize{} : PreviewSize();
            m.viewPortPlannedSecondary = PreviewSize(CameraPreviewStream::Secondary);
            m.UpdateViewPort(m.viewPortPlannedPreview, m.outputs.analysisSize, m.viewPortPlannedSecondary);
        }
        m.outputs.zeroShutterLag = m.info.zeroShutterLagAvailable && options.imageCapture &&
            options.imageCapture->captureMode == CaptureMode::ZeroShutterLag && !extended && !raw && !m.TakesSnapshots() &&
            !options.videoCapture && !options.featureGroup && !maximumResolution && m.CanUseRegularOwner(m.outputs.stillBufferFormat);
        m.openPreviewSize = PreviewSize();
        m.OpenDevice();
        const auto weak = std::weak_ptr(m_Impl);
        if (!m.handle) m.OnError(CameraState::Error::CameraFatal, "the camera cannot be opened");
        else {
            m.presence = detail::WatchCameraRemoval(m.info.id, [weak] {
                if (auto i = weak.lock(); i && !i->disposed)
                    i->OnError(CameraState::Error::CameraRemoved, "The camera was removed.");
            });
            if (!m.group && m.handle) {
                std::erase_if(g_SingleCameras, [](const auto& camera) { return camera.expired(); });
                g_SingleCameras.push_back(m_Impl);
            }
        }
    }

    Camera::~Camera() {
        Impl& m = *m_Impl;
        m.disposed = true;
        m.featureObservers.clear();
        ++m.openEpoch;
        m.retryJob.Cancel();
        m.presence.reset();
        SetAnalyzer({});   // waits for a frame being analyzed
        if (m.group) m.group->Stop(CameraState::Error::None, {});
        else {
            if (auto handle = std::exchange(m.handle, 0); handle && Host().close) Host().close(handle);
            m.Lost();
        }
    }

    bool detail::CamerasHeld(bool forTwo) {
        if (auto active = g_ConcurrentOpen.lock(); active && !active->stopped) return true;
        return forTwo && std::ranges::any_of(g_SingleCameras, [](const auto& weak) {
            auto single = weak.lock();
            return single && !single->disposed && single->state.Value().type != CameraState::Type::Closed;
        });
    }

    std::unique_ptr<ConcurrentCamera> ConcurrentCamera::Open(std::array<ConcurrentCameraConfig, 2> configs, CameraError* error) {
        auto fail = [&](CameraError::Kind kind, std::string message) -> std::unique_ptr<ConcurrentCamera> {
            if (error) *error = { kind, std::move(message) };
            return {};
        };
        const auto groups = AvailableConcurrentCameraInfos();
        auto matches = [&](const ConcurrentCameraInfo& group) {
            return (group[0].id == configs[0].cameraId && group[1].id == configs[1].cameraId) ||
                   (group[1].id == configs[0].cameraId && group[0].id == configs[1].cameraId);
        };
        const auto pair = std::ranges::find_if(groups, matches);
        if (pair == groups.end()) return fail(CameraError::Kind::IllegalArgument, "These IDs don't form a declared concurrent camera pair.");
        if (!detail::ConcurrentCameraFeatureAvailable() || !Host().open || !Host().configure || !Host().close)
            return fail(CameraError::Kind::IllegalState, "Concurrent cameras are not supported on this platform.");
        if (detail::CamerasHeld(false))
            return fail(CameraError::Kind::IllegalState, "Release the active concurrent camera group first.");
        if (detail::CamerasHeld(true)) return fail(CameraError::Kind::IllegalState, "Release the active single cameras first.");
        for (const auto& config : configs) {
            const auto& info = (*pair)[(*pair)[0].id == config.cameraId ? 0 : 1];
            const auto& opts = config.options;
            if (opts.highSpeed || opts.hdrVideo || opts.extensionMode != ExtensionMode::None ||
                (opts.imageCapture && (opts.imageCapture->outputFormat != ImageCaptureFormat::Jpeg || info.jpegSizes.empty())) ||
                (opts.imageAnalysis && (opts.imageAnalysis->format == AnalysisFormat::Private
                    ? !info.privateAnalysisAvailable : info.yuvSizes.empty())) ||
                (opts.videoCapture && (opts.videoCapture->videoMimeType.empty() ? SupportedQualities(info)
                                                                                : SupportedQualities(info, opts.videoCapture->videoMimeType)).empty()))
                return fail(CameraError::Kind::IllegalArgument, "A concurrent camera cannot supply the requested use cases.");
        }
        auto owner = std::unique_ptr<ConcurrentCamera>(new ConcurrentCamera);
        auto group = std::make_shared<detail::ConcurrentOpen>();
        g_ConcurrentOpen = group;
        for (std::size_t i = 0; i < configs.size(); ++i) {
            owner->m_Cameras[i].reset(new Camera(std::move(configs[i].cameraId), std::move(configs[i].options), group, i));
            if (group->stopped) return fail(CameraError::Kind::OperationCanceled, owner->m_Cameras[i]->State().errorMessage);
        }
        return owner;
    }

    ConcurrentCamera::~ConcurrentCamera() {
        if (m_Cameras[0]) m_Cameras[0]->m_Impl->group->Stop(CameraState::Error::None, {});
    }

    namespace {
        bool ValidComposition(const std::array<CameraCompositionSettings, 2>& settings) {
            return std::ranges::all_of(settings, [](const CameraCompositionSettings& s) {
                return s.alpha >= 0 && s.alpha <= 1 && std::abs(s.offsetX) <= 1 && std::abs(s.offsetY) <= 1 &&
                       std::isfinite(s.scaleX) && std::isfinite(s.scaleY) && s.roundedCornerRatio >= 0 && s.roundedCornerRatio <= 1 &&
                       s.borderWidthRatio >= 0 && s.borderWidthRatio <= 1 && s.zOrder >= 0;
            });
        }
        ui::IntSize RotatedSize(ui::IntSize size, int rotation) {
            if (rotation % 180 != 0) std::swap(size.width, size.height);
            return size;
        }
    }

    std::unique_ptr<ConcurrentCameraComposition> ConcurrentCameraComposition::Open(std::array<std::string, 2> cameraIds,
                                                                                    ConcurrentCompositionOptions options,
                                                                                    CameraError* error) {
        const auto fail = [&](CameraError::Kind kind, const char* message) -> std::unique_ptr<ConcurrentCameraComposition> {
            if (error) *error = { kind, message };
            return {};
        };
        if (!ValidComposition(options.layers)) return fail(CameraError::Kind::IllegalArgument, "Invalid camera composition settings.");
        if (const char* problem = detail::CameraEffectsProblem(options.effects)) return fail(CameraError::Kind::IllegalArgument, problem);
        std::array<std::shared_ptr<CameraEffect>, 2> effects;
        for (auto& effect : options.effects) {
            using enum CameraEffectTargets;
            if (effect->Has(ImageCapture))
                return fail(CameraError::Kind::IllegalArgument, "A concurrent composition has no still capture output.");
            if (effect->Has(Preview)) effects[0] = effect;
            if (effect->Has(VideoCapture)) effects[1] = effect;
        }
        if (!Host().createCompositor) return fail(CameraError::Kind::IllegalState, "Camera composition is unavailable on this platform.");
        auto owner = std::unique_ptr<ConcurrentCameraComposition>(new ConcurrentCameraComposition);
        owner->m_Pair = ConcurrentCamera::Open({{
            { std::move(cameraIds[0]), {} },
            { std::move(cameraIds[1]), { .videoCapture = std::move(options.videoCapture), .autoRotationEnabled = options.autoRotationEnabled } },
        }}, error);
        if (!owner->m_Pair) return {};
        const auto& pair = *owner->m_Pair;
        const auto group = pair.At(1).m_Impl->group;
        const std::array sizes{ pair.At(0).PreviewSize(), pair.At(1).PreviewSize() };
        if (pair.At(1).VideoSize().width <= 0 || std::ranges::any_of(sizes, [](ui::IntSize s) { return s.width <= 0 || s.height <= 0; }))
            return fail(CameraError::Kind::IllegalArgument, "The pair cannot supply the requested preview and recording sizes.");
        if (options.viewPort) {
            const auto& viewport = *options.viewPort;
            const auto& first = pair.At(0);
            if (viewport.aspectRatio.width <= 0 || viewport.aspectRatio.height <= 0 || viewport.targetRotationDegrees % 90 != 0 ||
                first.Info().activeArray.Empty() || !Host().selectRecordingCrop)
                return fail(CameraError::Kind::IllegalArgument, "The composed viewport requires a sensor aperture and codec alignment.");
            const std::array streams{sizes[0],sizes[1],pair.At(1).VideoSize()};
            const auto crops = detail::CameraViewPortCrops(first.Info().activeArray, first.PreviewLensFacing() == LensFacing::Front,
                first.PreviewRotationDegrees((viewport.targetRotationDegrees % 360 + 360) % 360), viewport, streams);
            group->compositionCrops = {crops[0],crops[1]};
            group->compositionRasters = sizes;
            group->compositionVideoCrop = crops[2];
        }
        owner->m_Compositor = Host().createCompositor(sizes, [weak = std::weak_ptr(group)] {
            if (auto active = weak.lock()) active->Stop(CameraState::Error::StreamConfig, "The camera compositor failed.");
        });
        group->compositor = owner->m_Compositor;
        if (!owner->m_Compositor || !owner->m_Compositor->SetComposition(options.layers))
            return fail(CameraError::Kind::IllegalState, "The camera compositor could not be configured.");
        if (effects[0] || effects[1]) {
            owner->m_Compositor = detail::ApplyCameraOutputEffects(owner->m_Compositor, {sizes[1], pair.At(1).VideoSize()}, std::move(effects),
                [weak = std::weak_ptr(group)](ui::IntSize size, const std::shared_ptr<CameraEffect>& effect) {
                    auto stage = Host().createCompositor(std::span(&size, 1), [weak] {
                        if (auto active = weak.lock()) active->Stop(CameraState::Error::StreamConfig, "A camera output effect failed.");
                    });
                    const std::array layers{ CameraCompositionSettings{} };
                    if (!stage || !stage->Input(0).nativeWindow || !stage->SetComposition(layers)) return std::shared_ptr<detail::CameraCompositor>{};
                    return detail::ApplySurfaceEffect(std::move(stage), effect, { .size = size, .targets = effect->targets });
                });
            group->compositor = owner->m_Compositor;
        }
        // Hold the composition until both NDK generations release their producer surfaces.
        group->compositionLifetime = std::make_shared<detail::ConcurrentOpen::CompositionLifetime>();
        group->compositionLifetime->compositor = owner->m_Compositor;
        for (const auto& producer : group->producers)
            if (auto lease = producer.lock()) lease->composition = group->compositionLifetime;
        for (int i = 0; i < 2; ++i) {
            auto& camera = pair.At(i);
            const auto input = owner->m_Compositor->Input(i);
            if (!input.nativeWindow) return fail(CameraError::Kind::IllegalState, "The camera compositor has no input surface.");
            pair.At(1).m_Impl->compositionSensors[i] = { camera.Info().facing, camera.Info().sensorOrientation };
            camera.SetPreviewSurface(input, sizes[i]);
        }
        return owner;
    }

    ConcurrentCameraComposition::~ConcurrentCameraComposition() = default;
    const CameraState& ConcurrentCameraComposition::State() const { return m_Pair->At(1).State(); }
    rt::MutableStateFlow<CameraState>& ConcurrentCameraComposition::StateFlow() { return m_Pair->At(1).StateFlow(); }
    ui::IntSize ConcurrentCameraComposition::PreviewSize(int displayRotation) const {
        const auto& pacing = m_Pair->At(1);
        const auto crop = pacing.m_Impl->group->compositionCrops[1];
        return RotatedSize(crop.Empty() ? pacing.PreviewSize() : crop.GetSize(), pacing.PreviewRotationDegrees(displayRotation));
    }
    bool ConcurrentCameraComposition::SetPreviewSurface(ui::PlatformSurface surface, int displayRotation) {
        detail::CameraLayerTransforms transforms;
        const auto& crops = m_Pair->At(0).m_Impl->group->compositionCrops;
        for (int i = 0; i < 2; ++i) {
            const auto& camera = m_Pair->At(i);
            transforms[i] = { camera.PreviewRotationDegrees(displayRotation), camera.PreviewLensFacing() == LensFacing::Front, crops[i] };
        }
        if (!crops[1].Empty()) transforms[0].outputRaster = PreviewSize(displayRotation);
        return m_Compositor->SetPreview(surface, transforms);
    }
    bool ConcurrentCameraComposition::SetCompositionSettings(const std::array<CameraCompositionSettings, 2>& settings) {
        return ValidComposition(settings) && m_Compositor->SetComposition(settings);
    }
    Recording ConcurrentCameraComposition::StartRecording(RecordingDestination output, RecordingStartOptions options,
                                                           kiln::Function<void(const VideoRecordEvent&)> listener) {
        return m_Pair->At(1).StartRecordingWithOptions(std::move(output), options, std::move(listener));
    }

    const CameraInfo& Camera::Info() const { return m_Impl->info; }
    const CameraState& Camera::State() const { return m_Impl->state.Value(); }
    rt::MutableStateFlow<CameraState>& Camera::StateFlow() { return m_Impl->state; }
    rt::MutableStateFlow<ui::IntRect>& Camera::PreviewCropFlow() { return PreviewCropFlow(CameraPreviewStream::Primary); }
    rt::MutableStateFlow<ui::IntRect>& Camera::PreviewCropFlow(CameraPreviewStream stream) {
        return stream == CameraPreviewStream::Primary ? m_Impl->viewPortPreviewCrop : m_Impl->viewPortSecondaryCrop;
    }
    const rt::MutableStateFlow<MirrorMode>& Camera::PreviewMirrorModeFlow() const { return m_Impl->previewMirrorMode; }
    bool Camera::SetPreviewMirrorMode(MirrorMode mode) {
        if (!IsMirrorMode(mode)) return false;
        auto m = m_Impl;
        if (m->disposed || !Host().supportsPreviewMirrorMode || !Host().supportsPreviewMirrorMode()) return false;
        if (mode == m->options.previewMirrorMode) return true;
        m->options.previewMirrorMode = mode;
        const bool current = m->PreviewMirrored();
        m->UpdateAnalysisView();
        m->previewMirrorMode.SetValue(mode);
        if (m->disposed || m->options.previewMirrorMode != mode) return true;
        if (m->hlgPreview && !m->UsesProcessedHlgDisplay() && m->outputs.preview.nativeWindow && m->outputs.hlgDisplayMirrored != current) {
            m->outputs.hlgDisplayMirrored = current;
            m->Configure();
        }
        return true;
    }
    MirrorMode Camera::VideoMirrorMode() const {
        return m_Impl->options.videoCapture ? m_Impl->options.videoCapture->mirrorMode : MirrorMode::Off;
    }
    bool Camera::SetVideoMirrorMode(MirrorMode mode) {
        auto m = m_Impl;
        auto& options = m->options.videoCapture;
        if (!IsMirrorMode(mode) || m->disposed || !options || (m->group && m->group->compositor)) return false;
        if (mode == options->mirrorMode) return true;
        const bool desired = m->VideoMirrored(mode);
        if (auto active = m->recording.lock(); active && !active->finished && !active->stopping &&
                desired != m->VideoMirrored(options->mirrorMode)) {
            if (!Host().setRecordingMirror || !Host().setRecordingMirror(active->handle, desired)) return false;
        }
        if (!m->disposed) options->mirrorMode = mode;
        return true;
    }
    bool Camera::SetExtensionStrength(int strength) {
        const Impl& m = *m_Impl;
        return strength >= 0 && strength <= 100 && m.open && m.state.Value().extensionStrength &&
               Host().setExtensionStrength && Host().setExtensionStrength(m.handle, strength);
    }

    // ZoomControl.setZoomRatio / setLinearZoom: the state changes at once; the operation completes
    // when the camera has the value, or is cancelled by the next one.
    void Camera::SetZoomRatio(float ratio, CameraDone done) {
        auto owner = m_Impl;
        Impl& m = *owner;
        if (m.Extended() && !m.HasExtensionZoom()) {
            if (done) done(CameraError{ CameraError::Kind::IllegalState, "Zoom is not exposed by the extension session." });
            return;
        }
        if (m.Extended() && (!m.open || !m.HasExtensionRequestOutput() || !Host().setRequest)) {
            if (done) done(Canceled("The extension has no active capture request."));
            return;
        }
        if (!std::isfinite(ratio) || ratio > m.info.maxZoomRatio || ratio < m.info.minZoomRatio) {
            if (done) done(Argument(Format("Requested zoomRatio %g is not within valid range [%g, %g]", ratio, m.info.minZoomRatio, m.info.maxZoomRatio)));
            return;
        }
        if (m.zoomDone) std::exchange(m.zoomDone, {})(Canceled("Cancelled due to another zoom value being set."));
        m.zoomRatio = ratio;
        if (m.open) m.zoomDone = std::move(done);
        m.SetState([&](CameraState& s) { s.zoom = m.Zoom(ratio); });
        if (!m.open) {
            if (done) done(Canceled("Camera is not active."));
            return;
        }
        m.Apply();
        if (m.Extended()) return;
        std::weak_ptr<Impl> weak = owner;
        m.OnNextFrame([weak] {
            if (auto i = weak.lock(); i && i->zoomDone) std::exchange(i->zoomDone, {})(std::nullopt);
        });
    }
    void Camera::SetLinearZoom(float linearZoom, CameraDone done) {
        auto owner = m_Impl;
        Impl& m = *owner;
        if (!std::isfinite(linearZoom) || linearZoom > 1 || linearZoom < 0) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "Requested linearZoom %g is not within valid range [0, 1]", double(linearZoom));
            if (done) done(Argument(buf));
            return;
        }
        const float ratio = ZoomRatioFromLinearZoom(linearZoom, m.info.minZoomRatio, m.info.maxZoomRatio);
        SetZoomRatio(std::clamp(ratio, m.info.minZoomRatio, m.info.maxZoomRatio), std::move(done));
        // The linear value asked for, not the one recomputed from the ratio (ZoomValue.LinearZoom).
        if ((!m.Extended() || (m.HasExtensionZoom() && m.open && m.HasExtensionRequestOutput() && Host().setRequest)) && m.state.Value().zoom.zoomRatio == ratio)
            m.SetState([&](CameraState& s) { s.zoom.linearZoom = linearZoom; });
    }

    // TorchControl.setTorchAsync.
    void Camera::EnableTorch(bool on, CameraDone done) {
        auto owner = m_Impl;
        Impl& m = *owner;
        if (!(m.Extended() ? m.physicalFlash && m.extensionControls.torch : m.info.hasFlashUnit)) {
            if (done) done(CameraError{ CameraError::Kind::IllegalState,
                m.Extended() ? "Torch is not exposed by the extension session." : "No flash unit" });
            return;
        }
        if (!m.open || (m.Extended() && (!m.HasExtensionRequestOutput() || !Host().setRequest))) {
            if (done) done(Canceled("Camera is not active."));
            return;
        }
        auto oldTorch = m.torchAck.Take();
        m.AwaitControlFrame(&Impl::torchAck, std::move(done));
        auto oldStrength = on ? CameraDone{} : std::exchange(m.torchStrengthDone, {});
        auto oldBoost = on ? std::exchange(m.lowLightBoostDone, {}) : CameraDone{};
        if (on) m.lowLightBoost = false;
        m.torch = on;
        m.SetState([&](CameraState& s) {
            s.torch = on ? TorchState::On : TorchState::Off;
            if (on) s.lowLightBoost = LowLightBoostState::Off;
        });
        if (m.open) m.Apply();
        if (oldTorch) oldTorch(Canceled("There is a new enableTorch being set"));
        if (oldStrength) oldStrength(Canceled("The torch was turned off."));
        if (oldBoost) oldBoost(Canceled("Torch replaced low-light boost."));
    }

    void Camera::EnableLowLightBoost(bool on, CameraDone done) {
        const auto owner = m_Impl;
        auto& m = *owner;
        if (!m.info.lowLightBoostAvailable) {
            if (done) done(CameraError{ CameraError::Kind::IllegalState, "Low-light boost is not supported by this camera session." });
            return;
        }
        if (!m.open || !Host().setRequest || !m.HasTorchRequestOutput()) {
            if (done) done(Canceled("The camera has no active low-light boost request."));
            return;
        }
        auto oldBoost = std::exchange(m.lowLightBoostDone, std::move(done));
        auto oldTorch = on ? m.torchAck.Take() : CameraDone{};
        auto oldStrength = on ? std::exchange(m.torchStrengthDone, {}) : CameraDone{};
        if (on) m.torch = false;
        m.lowLightBoost = on;
        ++m.requestRevision;
        m.SetState([&](CameraState& s) {
            if (on) s.torch = TorchState::Off;
            s.lowLightBoost = on ? LowLightBoostState::Inactive : LowLightBoostState::Off;
        });
        m.Apply();
        if (oldBoost) oldBoost(Canceled("There is a new low-light boost setting."));
        if (oldTorch) oldTorch(Canceled("Low-light boost replaced the torch."));
        if (oldStrength) oldStrength(Canceled("Low-light boost turned off the torch."));
    }

    void Camera::SetTorchStrengthLevel(int level, CameraDone done) {
        auto owner = m_Impl;
        Impl& m = *owner;
        if (!m.info.SupportsTorchStrength()) {
            if (done) done(CameraError{ CameraError::Kind::IllegalState, "Adjustable torch strength is not supported." });
            return;
        }
        if (level < 1 || level > m.info.maxTorchStrengthLevel) {
            if (done) done(Argument("Torch strength must be between 1 and " + std::to_string(m.info.maxTorchStrengthLevel) + "."));
            return;
        }
        const bool lit = m.torch;
        auto old = std::exchange(m.torchStrengthDone, {});
        const bool canApply = lit && m.open && Host().setRequest && m.HasTorchRequestOutput() && m.SupportedAeMode(kAeModeOn) == kAeModeOn;
        if (canApply) {
            m.torchStrengthDone = std::move(done);
            ++m.requestRevision; // Invalidate old frames before notifying synchronous state collectors.
        }
        m.SetState([&](CameraState& s) { s.torchStrengthLevel = level; });
        if (canApply && m.torch) m.Apply();
        if (old) old(Canceled("There is a new torch strength being set."));
        if (done) done(lit ? std::optional(Canceled("The camera has no active torch request.")) : std::nullopt);
    }

    // EvCompControl.updateAsync.
    void Camera::SetExposureCompensationIndex(int index, CameraDone done) {
        auto owner = m_Impl;
        Impl& m = *owner;
        const ExposureState& e = m.state.Value().exposure;
        if (!e.isExposureCompensationSupported) {
            if (done) done(Argument("ExposureCompensation is not supported"));
            return;
        }
        if (index < e.rangeLower || index > e.rangeUpper) {
            if (done)
                done(Argument("Requested ExposureCompensation " + std::to_string(index) + " is not within valid range [" +
                              std::to_string(e.rangeUpper) + " .. " + std::to_string(e.rangeLower) + "]"));
            return;
        }
        if (!m.open || (m.Extended() && (!m.HasExtensionRequestOutput() || !Host().setRequest))) {
            if (done) done(Canceled("Camera is not active."));
            return;
        }
        if (m.evDone) std::exchange(m.evDone, {})(Canceled("Cancelled by another setExposureCompensationIndex()"));
        m.evIndex = index;
        m.evDone = std::move(done);
        m.SetState([&](CameraState& s) { s.exposure.exposureCompensationIndex = index; });
        if (!m.open) return;
        m.Apply();
        if (m.Extended()) return;
        std::weak_ptr<Impl> weak = owner;
        m.OnNextFrame([weak] {
            if (auto i = weak.lock(); i && i->evDone) std::exchange(i->evDone, {})(std::nullopt);
        });
    }

    bool Camera::IsFocusMeteringSupported(const FocusMeteringAction& a) const {
        const Impl& m = *m_Impl;
        const ui::IntRect crop = m.CropRegion();
        const float aspect = m.DefaultAspectRatio();
        return !MeteringRegionsFromMeteringPoints(a.afPoints, m.info.maxAfRegions, crop, aspect).empty()
            || !MeteringRegionsFromMeteringPoints(a.aePoints, m.info.maxAeRegions, crop, aspect).empty()
            || !MeteringRegionsFromMeteringPoints(a.awbPoints, m.info.maxAwbRegions, crop, aspect).empty();
    }

    // FocusMeteringControl.startFocusAndMetering.
    void Camera::StartFocusAndMetering(FocusMeteringAction action,
                                       kiln::Function<void(std::optional<FocusMeteringResult>, std::optional<CameraError>)> done) {
        const auto owner = m_Impl;
        Impl& m = *owner;
        if (!m.open || (m.Extended() && (!m.HasSessionPreview() || !Host().setRequest))) {
            if (done) done(std::nullopt, Canceled("Camera is not active."));
            return;
        }
        if (!m.Extended() && (Host().meteringSizes || m.options.forceRepeatingStream == false) &&
            !m.HasRepeatingMetadataOutput() && !m.outputs.zeroShutterLag) {
            if (done) done(std::nullopt, {CameraError{CameraError::Kind::IllegalState, "Focus needs a repeating camera stream."}});
            return;
        }
        const ui::IntRect crop = m.CropRegion();
        const float aspect = m.DefaultAspectRatio();
        auto ae = MeteringRegionsFromMeteringPoints(action.aePoints, m.info.maxAeRegions, crop, aspect);
        auto af = MeteringRegionsFromMeteringPoints(action.afPoints, m.info.maxAfRegions, crop, aspect);
        auto awb = MeteringRegionsFromMeteringPoints(action.awbPoints, m.info.maxAwbRegions, crop, aspect);
        if (ae.empty() && af.empty() && awb.empty()) {
            if (done) done(std::nullopt, Argument("None of the specified AF/AE/AWB MeteringPoints is supported on this camera."));
            return;
        }
        auto f = std::make_shared<Impl::Focus>();
        f->done = std::move(done);
        f->triggerAf = !af.empty();
        f->lockAe = m.info.maxAeRegions > 0 && m.info.aeLockAvailable && !ae.empty() && (action.lockingMode & kMeteringAe);
        f->lockAwb = m.info.maxAwbRegions > 0 && m.info.awbLockAvailable && !awb.empty() && (action.lockingMode & kMeteringAwb);
        const bool lockAf = m.info.maxAfRegions > 0 && m.SupportsAfTrigger() && !af.empty() && (action.lockingMode & kMeteringAf);
        auto old = std::exchange(m.focus, f);
        if (old) {
            old->timeout.Cancel();
            old->autoCancel.Cancel();
        }
        if (lockAf) m.preferredAfMode = kAfModeAuto;
        m.aeRegions = m.info.maxAeRegions > 0 ? std::optional(ae.empty() ? Impl::DefaultRegions() : ae) : std::nullopt;
        m.afRegions = m.info.maxAfRegions > 0 ? std::optional(af.empty() ? Impl::DefaultRegions() : af) : std::nullopt;
        m.awbRegions = m.info.maxAwbRegions > 0 ? std::optional(awb.empty() ? Impl::DefaultRegions() : awb) : std::nullopt;
        m.aeLock = m.awbLock = false;
        m.Apply();

        std::weak_ptr<Impl> weak = owner;
        std::weak_ptr<Impl::Focus> weakFocus = f;
        auto finish = [weak, weakFocus](std::optional<FocusMeteringResult> r) {
            auto i = weak.lock();
            auto fo = weakFocus.lock();
            if (!i || !fo || i->focus != fo) return;
            fo->timeout.Cancel();
            auto d = std::exchange(fo->done, {});
            if (d) d(r, std::nullopt);
        };
        // toFocusMeteringResult: focused when AF was triggered and locked in focus (or the camera
        // has no AF to trigger).
        const bool afAuto = Has(m.info.afModes, kAfModeAuto);
        auto result = [triggerAf = f->triggerAf, afAuto, extended = m.Extended()](const CameraFrameResult& r) {
            if (!triggerAf) return FocusMeteringResult{ false };
            if (!afAuto) return FocusMeteringResult{ !extended || r.afState == kAfStatePassiveFocused || r.afState == kAfStateFocusedLocked };
            return FocusMeteringResult{ r.afState == kAfStateFocusedLocked };
        };
        const bool lockSomething = lockAf || f->lockAe || f->lockAwb;
        if (!lockSomething) {
            // Only the regions change: the result is the next frame's.
            m.waiters.push_back([finish, result](const CameraFrameResult& r) {
                finish(result(r));
                return true;
            });
            f->timeout = After(kControlFrameTimeoutMs, [finish] { finish(FocusMeteringResult{ false }); });
        } else {
            const std::int64_t focusTimeout = action.autoCancelDurationMs > 0 && action.autoCancelDurationMs < kAutoFocusTimeoutMs
                                                  ? action.autoCancelDurationMs : kAutoFocusTimeoutMs;
            // lock3A: AE / AWB converge (then lock), AF triggered and locked.
            if (lockAf && Host().trigger) Host().trigger(m.handle, m.Request(), CameraTrigger::AfStart);
            const bool lockAe = f->lockAe, lockAwb = f->lockAwb;
            m.waiters.push_back([weak, weakFocus, finish, result, lockAf, lockAe, lockAwb](const CameraFrameResult& r) {
                auto i = weak.lock();
                auto fo = weakFocus.lock();
                if (!i || !fo || i->focus != fo) return true;
                if ((lockAe || lockAwb) && !fo->aeAwbLocked) {
                    const bool aeOk = !lockAe || r.aeState == kAeStateConverged || r.aeState == kAeStateFlashRequired || r.aeState == kAeStateLocked;
                    const bool awbOk = !lockAwb || r.awbState == kAwbStateConverged || r.awbState == kAwbStateLocked;
                    if (!aeOk || !awbOk) return false;
                    fo->aeAwbLocked = true;
                    i->aeLock = lockAe;
                    i->awbLock = lockAwb;
                    i->Apply();
                    if (i->Extended()) return false; // Wait for a result of the lock request.
                    if (!lockAf) {
                        finish(result(r));
                        return true;
                    }
                }
                if (lockAf && r.afState != kAfStateFocusedLocked && r.afState != kAfStateNotFocusedLocked) return false;
                if ((lockAe || lockAwb) && !fo->aeAwbLocked) return false;
                if (i->Extended() && ((lockAe && r.aeState != kAeStateLocked) || (lockAwb && r.awbState != kAwbStateLocked))) return false;
                finish(result(r));
                return true;
            });
            // TIME_LIMIT_REACHED: not focused.
            f->timeout = After(focusTimeout, [finish] { finish(FocusMeteringResult{ false }); });
        }
        if (action.autoCancelDurationMs > 0) {
            f->autoCancel = After(action.autoCancelDurationMs, [weak, weakFocus] {
                auto i = weak.lock();
                auto fo = weakFocus.lock();
                if (!i || !fo || i->focus != fo) return;
                i->focus.reset();
                if (fo->done) std::exchange(fo->done, {})(std::nullopt, Canceled("Cancelled by cancelFocusAndMetering()"));
                i->CancelFocusNow();
            });
        }
        // Notify after the replacement is installed, in case the callback starts another one.
        if (old && old->done) old->done(std::nullopt, Canceled("Cancelled by another startFocusAndMetering()"));
    }

    void Camera::CancelFocusAndMetering(CameraDone done) {
        const auto owner = m_Impl;
        Impl& m = *owner;
        if (m.Extended() && !m.HasExtensionMetering()) {
            if (done) done(CameraError{ CameraError::Kind::IllegalState, "Metering is not exposed by the extension session." });
            return;
        }
        if (!m.open || (m.Extended() && (!m.HasSessionPreview() || !Host().setRequest))) {
            if (done) done(Canceled("Camera is not active."));
            return;
        }
        auto previous = m.focusCancelAck.Take();
        m.AwaitControlFrame(&Impl::focusCancelAck, std::move(done));
        auto focus = std::exchange(m.focus, {});
        if (focus) {
            focus->timeout.Cancel();
            focus->autoCancel.Cancel();
        }
        m.CancelFocusNow();
        if (focus && focus->done) focus->done(std::nullopt, Canceled("Cancelled by cancelFocusAndMetering()"));
        if (previous) previous(Canceled("Cancelled by another cancelFocusAndMetering()"));
    }

    // --- ImageCapture -----------------------------------------------------------------------------

    void Camera::SetFlashMode(FlashMode mode) {
        auto& m = *m_Impl;
        if (mode == FlashMode::Screen && (!m.options.imageCapture || !m.options.imageCapture->screenFlash || !m.SupportsScreenFlash()))
            throw std::invalid_argument("Screen flash needs an ordinary front camera and a UI light callback.");
        if (mode < FlashMode::Auto || mode > FlashMode::Screen) throw std::invalid_argument("Invalid flash mode.");
        if (m.Extended() && !m.info.hasFlashUnit) return;
        m.flashMode = mode;
        m.Apply();
    }
    void Camera::SetScreenFlash(ScreenFlash flash) {
        if (m_Impl->options.imageCapture) m_Impl->options.imageCapture->screenFlash = std::move(flash);
    }
    FlashMode Camera::GetFlashMode() const { return m_Impl->flashMode; }
    bool Camera::SetStillCropAspectRatio(int width, int height, int referenceDisplayRotation) {
        auto& m = *m_Impl;
        if (!m.options.imageCapture || !((width > 0 && height > 0) || (width == 0 && height == 0))) return false;
        const int reference = detail::AnalysisQuarterTurn(referenceDisplayRotation);
        if (reference < 0) return false;
        m.stillCropAspect = { width, height };
        m.stillCropReference = reference;
        return true;
    }

    namespace {

        void SaveStill(const std::string& file, const std::vector<std::uint8_t>& bytes, std::string& uri, ImageCaptureResult& result) {
            // Reserve an exclusive path in the same directory. A JPEG and DNG may be
            // saved side by side, including to a name that looks like a temporary file.
            static std::atomic<std::uint64_t> next{ 0 };
            std::string temp;
            std::FILE* stream;
            do {
                temp = file + ".kiln-tmp-" + std::to_string(next.fetch_add(1, std::memory_order_relaxed));
                stream = std::fopen(temp.c_str(), "wbx");
            } while (!stream && errno == EEXIST);
            const bool staged = stream != nullptr;
            const bool wrote = staged && std::fwrite(bytes.data(), 1, bytes.size(), stream) == bytes.size();
            const bool closed = staged && std::fclose(stream) == 0;
            if (wrote && closed && std::rename(temp.c_str(), file.c_str()) == 0) uri = file;
            else {
                if (staged) std::remove(temp.c_str());
                result.error = ImageCaptureResult::Error::FileIo;
                result.message = "Failed to write to the file: " + file;
            }
        }

        bool HasStillTarget(const StillSaveTarget& target) { return !std::holds_alternative<std::monostate>(target); }

        void CompleteStill(const std::shared_ptr<Camera::Impl>& camera, const std::shared_ptr<Camera::Impl::InFlightPicture>& shot,
                           ImageCaptureResult result) {
            if (!camera || camera->inflight != shot) return;
            camera->capturing = false;
            camera->inflight.reset();
            if (shot->callbacks.onFinished) std::exchange(shot->callbacks.onFinished, {})(std::move(result));
            RunNextPicture(camera);
        }

        void SaveStillTarget(const StillSaveTarget& target, std::span<const std::uint8_t> bytes, bool raw,
                             const decltype(CameraHost::saveStillMediaStore)& mediaStore, std::string& uri, ImageCaptureResult& result) {
            if (bytes.empty() || !HasStillTarget(target)) return;
            bool success = false;
            const char* message = "The still output stream did not accept the picture.";
            try {
                if (const auto* output = std::get_if<MediaStoreStillOutput>(&target)) {
                    message = "The picture could not be saved to MediaStore.";
                    if (mediaStore) uri = mediaStore(*output, bytes, raw);
                    success = !uri.empty();
                } else if (const auto* output = std::get_if<StillOutputStream>(&target)) {
                    success = output->write && output->write(bytes);
                }
            } catch (...) {} // A failed stream/provider write is not a camera-device failure.
            if (!success && result.error == ImageCaptureResult::Error::None) {
                result.error = ImageCaptureResult::Error::FileIo;
                result.message = message;
            }
        }

        // Makes a picture on a background thread; `done` gets it, or why there is none, on the main thread.
        void OffMainThread(kiln::Function<std::vector<std::uint8_t>()> make, kiln::Function<void(std::vector<std::uint8_t>, std::string)> done) {
            rt::TaskDispatchers::Platform().IO().Execute([make = std::move(make), done = std::move(done), main = &rt::Dispatcher::Main()]() mutable {
                std::vector<std::uint8_t> jpeg;
                std::string error;
                try { jpeg = make(); }
                catch (const std::exception& e) { error = e.what(); }
                main->PostFromAnyThread([done = std::move(done), jpeg = std::move(jpeg), error = std::move(error)]() mutable {
                    done(std::move(jpeg), std::move(error));
                });
            });
        }

        // CapturePipeline: 3A for the capture (AE precapture, AF for maximum quality) within its
        // time limit, the capture, then 3A unlocked.
        void Capture(const std::shared_ptr<Camera::Impl>& self, Camera::Impl::Picture picture) {
            Camera::Impl& m = *self;
            const ImageCaptureOptions ic = *m.options.imageCapture;
            const bool screen = m.flashMode == FlashMode::Screen;
            if (screen && !ic.screenFlash) {
                m.capturing = false;
                if (picture.callbacks.onFinished) picture.callbacks.onFinished({ .error = ImageCaptureResult::Error::CaptureFailed,
                    .message = "Screen flash has no UI light callback." });
                if (m.open) RunNextPicture(self);
                return;
            }
            const bool maxQuality = ic.captureMode == CaptureMode::MaximizeQuality;
            // isPhysicalFlashRequired: on, or auto with AE asking for it.
            const bool flash = m.info.hasFlashUnit && !m.torch
                            && (m.flashMode == FlashMode::On
                                || (m.flashMode == FlashMode::Auto && m.lastResult && m.lastResult->aeState == kAeStateFlashRequired));
            // Extension capture owns its vendor 3A sequence inside CameraExtensionSession.
            const bool usesRegularPipeline = m.options.extensionMode == ExtensionMode::None;
            const bool precapture = usesRegularPipeline && (screen || (m.info.hasFlashUnit && (flash || maxQuality)));
            const bool afTrigger = usesRegularPipeline && maxQuality && m.SupportsAfTrigger();
            const std::int64_t limit = screen ? kScreenFlash3aMs : flash ? kCheck3aWithFlashTimeoutMs : kCheck3aTimeoutMs;
            const int jpegQuality = ic.jpegQuality > 0 ? ic.jpegQuality : maxQuality ? 100 : 95;
            const int orientation = picture.orientation;
            std::weak_ptr<Camera::Impl> weak = self;

            auto shot = std::make_shared<Camera::Impl::InFlightPicture>();
            shot->callbacks = std::move(picture.callbacks);
            shot->flashOverridesBoost = screen || flash;
            m.inflight = shot;
            auto progress = [weak, shot](int value) {
                if (value < 0 || value > 100 || value <= shot->progress) return;
                auto i = weak.lock();
                if (!i || i->inflight != shot) return;
                shot->progress = value;
                if (shot->callbacks.onCaptureProcessProgressed) shot->callbacks.onCaptureProcessProgressed(value);
            };
            auto shoot = std::make_shared<kiln::Function<void()>>();
            *shoot = [weak, picture = std::move(picture), shot, progress, precapture, afTrigger, jpegQuality, maxQuality, orientation]() mutable {
                auto i = weak.lock();
                if (!i || !i->open || i->inflight != shot) return;
                const auto crop = picture.jpegCrop;
                const auto jpegSize = picture.jpegSize;
                const auto rawCrop = picture.rawCrop;
                const auto snapshotAspect = picture.snapshotAspect;
                const bool gainMap = picture.gainMap;
                const bool hasSnapshotCrop = snapshotAspect.width > 0;
                const bool saveJpeg = i->options.imageCapture->outputFormat != ImageCaptureFormat::Raw &&
                    (!picture.output.file.empty() || HasStillTarget(picture.output.target));
                const bool cropSavedJpeg = saveJpeg && (hasSnapshotCrop ||
                    (!crop.Empty() && crop != ui::IntRect{0, 0, jpegSize.width, jpegSize.height}));
                const auto metadata = saveJpeg ? std::exchange(picture.output.jpegMetadata, {}) : std::nullopt;
                const bool uprightSnapshot = i->TakesSnapshots();
                // A second encoding uses the app's quality. The sensor's first encode
                // uses the capture mode default when the saved file needs a real crop.
                const int cameraJpegQuality = cropSavedJpeg ? (maxQuality ? 100 : 95) : jpegQuality;
                auto deliver = [weak, output = std::move(picture.output), shot, progress, precapture, afTrigger,
                                orientation = uprightSnapshot ? 0 : orientation, crop, jpegSize, rawCrop,
                                snapshotAspect, postProcessing = cropSavedJpeg || bool(metadata)]
                    (std::vector<std::uint8_t> dng, std::vector<std::uint8_t> jpeg, std::string error,
                     ImageCaptureResult::Error failure = ImageCaptureResult::Error::CaptureFailed) mutable {
                    auto i = weak.lock();
                    if (!i || i->inflight != shot) return;
                    // CameraX emits the final progress before the image if processing was seen.
                    if (!jpeg.empty() && shot->progress >= 0) progress(100);
                    if (i->inflight != shot) return; // A progress listener can close the camera.
                    const bool restoreBoost = std::exchange(shot->flashOverridesBoost, false) && i->lowLightBoost;
                    if (shot->screenLighting) {
                        shot->screenLighting = false;
                        if (i->torchStrengthDone) ++i->requestRevision;
                        i->Apply();
                        shot->ClearScreenFlash();
                        if (i->inflight != shot) return;
                    }
                    if (restoreBoost) i->Apply();
                    // unlock3APostCapture.
                    if (i->open && Host().trigger) {
                        if (precapture) Host().trigger(i->handle, i->Request(), CameraTrigger::AePrecaptureCancel);
                        if (afTrigger) Host().trigger(i->handle, i->Request(), CameraTrigger::AfCancel);
                    }
                    ImageCaptureResult r;
                    r.rotationDegrees = i->TakesSnapshots() ? 0 : orientation;   // a snapshot is upright itself
                    r.format = i->options.imageCapture->outputFormat;
                    const bool rawOnly = r.format == ImageCaptureFormat::Raw;
                    const bool rawJpeg = r.format == ImageCaptureFormat::RawJpeg;
                    const bool jpegFailed = !rawOnly && jpeg.empty();
                    const bool rawFailed = (rawOnly || rawJpeg) && dng.empty();
                    if (jpegFailed || rawFailed) {
                        r.error = failure;
                        r.message = error.empty() ? "Capture failed." : error;
                    }
                    // Preserve the independently captured Bayer file even if preparing the
                    // paired JPEG fails. The result still reports the JPEG error.
                    if (r.error == ImageCaptureResult::Error::None || (postProcessing && rawJpeg && !rawFailed)) {
                        r.flashState = shot->flashState;
                        if (!rawOnly && !jpegFailed) {
                            if (output.file.empty() && !HasStillTarget(output.target)) {
                                if (snapshotAspect.width > 0) {
                                    if (const auto raster = detail::CameraJpegRasterSize(jpeg)) r.cropRect = detail::CenteredStillCrop(*raster, snapshotAspect);
                                    else {
                                        r.error = ImageCaptureResult::Error::CaptureFailed;
                                        r.message = "The processed JPEG geometry could not be read.";
                                    }
                                } else if (!crop.Empty()) {
                                    if (auto mapped = detail::MapCameraJpegViewPort(jpeg, crop, jpegSize, orientation)) {
                                        r.cropRect = mapped->crop;
                                        r.rotationDegrees = mapped->rotationDegrees;
                                    } else {
                                        r.error = ImageCaptureResult::Error::CaptureFailed;
                                        r.message = "The JPEG geometry did not match the viewport's captured buffer.";
                                    }
                                }
                                if (r.error == ImageCaptureResult::Error::None) r.jpeg = std::move(jpeg);
                            }
                            else if (!output.file.empty()) SaveStill(output.file, jpeg, r.savedUri, r);
                        }
                        if (rawOnly || rawJpeg) {
                            const auto& file = rawOnly ? output.file : output.rawFile;
                            const auto& target = rawOnly ? output.target : output.rawTarget;
                            if (file.empty() && !HasStillTarget(target)) { r.dng = std::move(dng); r.rawCropRect = rawCrop; }
                            else if (!file.empty()) SaveStill(file, dng, rawOnly ? r.savedUri : r.savedRawUri, r);
                        }
                        const bool writeJpeg = !rawOnly && !jpegFailed && HasStillTarget(output.target);
                        const bool writeRaw = (rawOnly || rawJpeg) && !rawFailed && HasStillTarget(rawOnly ? output.target : output.rawTarget);
                        if (writeJpeg || writeRaw) {
                            rt::TaskDispatchers::Platform().IO().Execute([weak, shot, writeJpeg, writeRaw, rawOnly, output = std::move(output),
                                jpeg = std::move(jpeg), dng = std::move(dng), result = std::move(r), mediaStore = Host().saveStillMediaStore,
                                main = &rt::Dispatcher::Main()]() mutable {
                                if (writeJpeg && !shot->canceled.load(std::memory_order_relaxed))
                                    SaveStillTarget(output.target, jpeg, false, mediaStore, result.savedUri, result);
                                if (writeRaw && !shot->canceled.load(std::memory_order_relaxed))
                                    SaveStillTarget(rawOnly ? output.target : output.rawTarget, dng, true, mediaStore,
                                        rawOnly ? result.savedUri : result.savedRawUri, result);
                                main->PostFromAnyThread([weak, shot, result = std::move(result), output = std::move(output)]() mutable {
                                    CompleteStill(weak.lock(), shot, std::move(result));
                                });
                            });
                            return;
                        }
                    }
                    CompleteStill(i, shot, std::move(r));
                };
                kiln::Function<void()> start;
                if (shot->callbacks.onCaptureStarted) start = [weak, shot] {
                    auto active = weak.lock();
                    if (!active || active->inflight != shot || std::exchange(shot->started, true)) return;
                    shot->callbacks.onCaptureStarted();
                };
                auto flash = [shot = std::weak_ptr(shot)](FlashState value) {
                    if (auto active = shot.lock()) active->flashState = value;
                };
                kiln::Function<void(std::vector<std::uint8_t>, std::vector<std::uint8_t>, std::string)> finish;
                if (cropSavedJpeg || metadata) {
                    finish = [crop, jpegSize, orientation, jpegQuality, gainMap, snapshotAspect, uprightSnapshot, cropSavedJpeg, metadata,
                              done = std::make_shared<decltype(deliver)>(std::move(deliver))](auto dng, auto bytes, auto error) {
                        if (bytes.empty()) { (*done)(std::move(dng), {}, std::move(error)); return; }
                        auto failure = std::make_shared<ImageCaptureResult::Error>(ImageCaptureResult::Error::CaptureFailed);
                        OffMainThread([crop, jpegSize, orientation, jpegQuality, gainMap, snapshotAspect, uprightSnapshot, cropSavedJpeg, metadata,
                                       bytes = std::move(bytes), failure, encode = Host().encodeJpeg, cropHdr = Host().cropUltraHdrJpeg,
                                       rewriteExif = Host().writeStillExif]() mutable {
                            ui::IntSize source = jpegSize;
                            ui::IntRect region = crop;
                            int rotation = orientation;
                            if (uprightSnapshot) {
                                const auto raster = detail::CameraJpegRasterSize(bytes);
                                if (!raster) throw std::runtime_error("The processed JPEG geometry could not be read.");
                                if (!region.Empty() && jpegSize != *raster)
                                    throw std::runtime_error("The processed JPEG geometry did not match the viewport.");
                                source = *raster;
                                rotation = 0;
                                if (snapshotAspect.width > 0) region = detail::CenteredStillCrop(*raster, snapshotAspect);
                            }
                            const auto tag = metadata ? detail::CameraSavedJpegOrientation(bytes, source, rotation,
                                metadata->reversedHorizontal, metadata->reversedVertical) : std::nullopt;
                            if (cropSavedJpeg && !region.Empty() && region.GetSize() != source) {
                                if (gainMap) {
                                    if (!cropHdr) throw std::runtime_error("Ultra HDR JPEG cropping is unavailable.");
                                    const auto mapped = detail::MapCameraJpegViewPort(bytes, region, source, rotation);
                                    if (!mapped) throw std::runtime_error("The JPEG geometry did not match the captured buffer.");
                                    bytes = detail::FinishCroppedCameraJpeg(bytes, cropHdr(bytes, mapped->crop, jpegQuality), mapped->crop.GetSize(), true);
                                } else {
                                    bytes = detail::CropCameraJpeg(bytes, region, source, rotation, [&](const gfx::ImageBitmap& picture) {
                                        return encode ? encode(picture, jpegQuality) : std::vector<std::uint8_t>{};
                                    });
                                }
                            }
                            if (metadata) {
                                *failure = ImageCaptureResult::Error::FileIo;
                                if (!rewriteExif || !tag) throw std::runtime_error("The JPEG save metadata could not be written.");
                                auto rewritten = rewriteExif(bytes, *tag, metadata->location);
                                return detail::ReplaceCameraJpegExif(std::move(bytes), rewritten, gainMap);
                            }
                            return std::move(bytes);
                        }, [done, dng = std::move(dng), failure](auto bytes, auto message) mutable {
                            (*done)(std::move(dng), std::move(bytes), std::move(message), *failure);
                        });
                    };
                } else finish = std::move(deliver);
                if (i->outputs.rawSize.width > 0) {
                    Host().captureRaw(i->handle, i->Request(), cameraJpegQuality, orientation,
                        { std::move(start), std::move(finish), std::move(flash) });
                    return;
                }
                kiln::Function<void(std::vector<std::uint8_t>, std::string)> onJpeg =
                    [finish = std::move(finish)](std::vector<std::uint8_t> jpeg, std::string error) mutable {
                        finish({}, std::move(jpeg), std::move(error));
                    };
                if (i->TakesSnapshots()) {
                    if (start) start();
                    const auto& stage = i->previewStage ? i->previewStage : i->outputs.streamSharing;
                    detail::CameraLayerTransforms transforms{};
                    transforms[0] = { orientation, false };
                    const auto taken = std::make_shared<decltype(onJpeg)>(std::move(onJpeg));
                    if (!stage || !stage->Snapshot(transforms, [taken, jpegQuality](gfx::ImageBitmap picture) {
                            OffMainThread([picture, jpegQuality, encode = Host().encodeJpeg] {
                                return picture ? encode(picture, jpegQuality) : std::vector<std::uint8_t>{};
                            }, *taken);
                        })) (*taken)({}, "The camera has no processed stream.");
                    return;
                }
                if (i->stillEffect) {
                    onJpeg = [effect = i->stillEffect, done = std::make_shared<decltype(onJpeg)>(std::move(onJpeg)), jpegQuality, orientation]
                        (std::vector<std::uint8_t> jpeg, std::string error) {
                            if (jpeg.empty()) { (*done)({}, std::move(error)); return; }
                            OffMainThread([effect, jpeg = std::move(jpeg), jpegQuality, orientation, encode = Host().encodeJpeg] {
                                return detail::ProcessJpeg(jpeg, *effect->imageProcessor, orientation, [&](const gfx::ImageBitmap& b) {
                                    return encode(b, jpegQuality);
                                });
                            }, [effect, done](std::vector<std::uint8_t> out, std::string problem) {
                                if (out.empty() && effect->onError) effect->onError(problem);
                                (*done)(std::move(out), std::move(problem));
                            });
                        };
                }
                const bool extension = i->options.extensionMode != ExtensionMode::None;
                const auto& captureWithEvents = extension ? Host().captureExtension : Host().captureWithEvents;
                if (captureWithEvents) {
                    CameraHost::StillCallbacks callbacks;
                    callbacks.onStarted = std::move(start);
                    if (i->captureProgressAvailable && shot->callbacks.onCaptureProcessProgressed) callbacks.onProgress = progress;
                    if (i->outputs.postviewEnabled && shot->callbacks.onPostviewBitmapAvailable)
                        callbacks.onPostview = [weak, shot](const gfx::ImageBitmap& bitmap) {
                            auto i = weak.lock();
                            if (!i || i->inflight != shot || !bitmap || std::exchange(shot->postviewDelivered, true)) return;
                            shot->callbacks.onPostviewBitmapAvailable(bitmap);
                        };
                    callbacks.onJpeg = std::move(onJpeg);
                    callbacks.onFlashState = std::move(flash);
                    captureWithEvents(i->handle, i->Request(), cameraJpegQuality, orientation, std::move(callbacks));
                } else if (Host().capture) {
                    Host().capture(i->handle, i->StillRequest(), cameraJpegQuality, orientation, std::move(onJpeg));
                } else onJpeg({}, "The camera has no capture stream.");
            };

            if (!precapture && !afTrigger) {
                (*shoot)();
                return;
            }
            auto begin3a = std::make_shared<kiln::Function<void()>>([weak, shot, shoot, precapture, afTrigger, screen, maxQuality, limit] {
                auto owner = weak.lock();
                if (!owner || owner->inflight != shot || !owner->open || std::exchange(shot->capture3aStarted, true)) return;
                shot->screenApplyDeadline.Cancel();
                const auto revision = screen ? ++owner->requestRevision : 0;
                if (screen) owner->Apply();
                // lock3AForCapture: trigger, then wait for AE, optional AF, and screen-flash AWB.
                if (Host().trigger) {
                    if (precapture) Host().trigger(owner->handle, owner->Request(), CameraTrigger::AePrecaptureStart);
                    if (afTrigger) Host().trigger(owner->handle, owner->Request(), CameraTrigger::AfStart);
                }
                if (!owner->open || owner->inflight != shot) return;
                auto fired = std::make_shared<bool>(false);
                auto go = [shoot, fired] {
                    if (!std::exchange(*fired, true)) (*shoot)();
                };
                auto timeout = std::make_shared<rt::Job>(After(limit + (afTrigger && !precapture ? kCheck3aTimeoutMs : 0), go));
                owner->waiters.push_back([go, fired, timeout, weak, identity = std::weak_ptr(shot), precapture, afTrigger, revision,
                                          waitAwb = screen || maxQuality](const CameraFrameResult& r) {
                    auto camera = weak.lock();
                    if (*fired || !camera || camera->inflight != identity.lock()) return true;
                    // Newer controls may be submitted during this shot; its identity excludes rebinds.
                    if (revision && r.requestRevision < revision) return false;
                    const bool aeOk = !precapture || r.aeState == kAeStateConverged || r.aeState == kAeStateFlashRequired || r.aeState == kAeStateLocked;
                    const bool afOk = !afTrigger || r.afState == kAfStateFocusedLocked || r.afState == kAfStateNotFocusedLocked;
                    const bool awbOk = !waitAwb || !precapture || r.awbState == kAwbStateConverged || r.awbState == kAwbStateLocked;
                    if (!aeOk || !afOk || !awbOk) return false;
                    timeout->Cancel();
                    go();
                    return true;
                });
            });
            if (!screen) {
                if (shot->flashOverridesBoost && m.lowLightBoost) m.Apply();
                (*begin3a)();
                return;
            }
            shot->screenLighting = true;
            shot->clearScreenFlash = ic.screenFlash.clear;
            shot->screenApplyDeadline = After(kScreenFlashApplyMs, [begin3a] { (*begin3a)(); });
            auto* main = &rt::Dispatcher::Main();
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            // Only the UI thread may acquire ownership of the shot and its callbacks.
            try {
                ic.screenFlash.apply(now + kScreenFlashApplyMs, [main, ready = std::weak_ptr(begin3a)] {
                    if (!ready.expired()) main->PostFromAnyThread([ready] {
                        if (auto work = ready.lock()) (*work)();
                    });
                });
            } catch (const std::exception&) { log::Warn("kiln", "camera: screen flash apply callback failed"); }
            if (m.open && m.inflight == shot) m.Apply();
        }

        void RunNextPicture(const std::shared_ptr<Camera::Impl>& m) {
            if (m->capturing || m->pictures.empty()) return;
            m->capturing = true;
            Camera::Impl::Picture p = std::move(m->pictures.front());
            m->pictures.pop_front();
            Capture(m, std::move(p));
        }
    }

    std::optional<std::int64_t> ImageCaptureLatencyEstimate::TotalMs() const {
        if (!captureMs || !processingMs || *captureMs < 0 || *processingMs < 0 ||
            *processingMs > std::numeric_limits<std::int64_t>::max() - *captureMs) return std::nullopt;
        return *captureMs + *processingMs;
    }

    ImageCaptureLatencyEstimate Camera::GetRealtimeCaptureLatencyEstimate() const {
        const auto& m = *m_Impl;
        if (!m.open || m.options.extensionMode == ExtensionMode::None || !m.options.imageCapture ||
            m.outputs.jpegSize.width <= 0 || !Host().realtimeCaptureLatency) return {};
        auto estimate = Host().realtimeCaptureLatency(m.handle);
        if (estimate.captureMs && *estimate.captureMs < 0) estimate.captureMs.reset();
        if (estimate.processingMs && *estimate.processingMs < 0) estimate.processingMs.reset();
        return estimate;
    }

    void Camera::TakePicture(OutputFileOptions output, kiln::Function<void(ImageCaptureResult)> done, int displayRotation) {
        TakePictureWithCallbacks(std::move(output), { .onFinished = std::move(done) }, displayRotation);
    }

    void Camera::TakePictureWithCallbacks(OutputFileOptions output, ImageCaptureCallbacks callbacks, int displayRotation) {
        auto owner = m_Impl; // A synchronous capture callback can destroy the Camera.
        Impl& m = *owner;
        if (!m.options.imageCapture || !m.open || (m.outputs.jpegSize.width <= 0 && m.outputs.rawSize.width <= 0 && !m.TakesSnapshots())) {
            if (callbacks.onFinished) callbacks.onFinished({ .error = ImageCaptureResult::Error::InvalidCamera, .message = "Not bound to a valid Camera" });
            return;
        }
        if (m.options.imageCapture->outputFormat == ImageCaptureFormat::RawJpeg && !output.file.empty() && output.file == output.rawFile) {
            if (callbacks.onFinished) callbacks.onFinished({ .error = ImageCaptureResult::Error::FileIo, .message = "JPEG and DNG need separate output files." });
            return;
        }
        const auto validate = [](const std::string& path, const StillSaveTarget& target) {
            if (!HasStillTarget(target)) return true;
            if (!path.empty()) return false;
            if (const auto* media = std::get_if<MediaStoreStillOutput>(&target)) return !media->collectionUri.empty();
            return bool(std::get<StillOutputStream>(target).write);
        };
        if (!validate(output.file, output.target) || !validate(output.rawFile, output.rawTarget) ||
            (HasStillTarget(output.rawTarget) && m.options.imageCapture->outputFormat != ImageCaptureFormat::RawJpeg)) {
            if (callbacks.onFinished) callbacks.onFinished({ .error = ImageCaptureResult::Error::FileIo, .message = "Invalid still save destination." });
            return;
        }
        if (output.jpegMetadata && output.jpegMetadata->location) {
            const auto& l = *output.jpegMetadata->location;
            if (!std::isfinite(l.latitude) || std::abs(l.latitude) > 90 || !std::isfinite(l.longitude) || std::abs(l.longitude) > 180 ||
                (l.altitudeMeters && !std::isfinite(*l.altitudeMeters)) ||
                (l.speedMetersPerSecond && (!std::isfinite(*l.speedMetersPerSecond) || *l.speedMetersPerSecond < 0 ||
                    *l.speedMetersPerSecond > std::numeric_limits<float>::max())) || (l.timeMillis && *l.timeMillis < 0)) {
                if (callbacks.onFinished) callbacks.onFinished({ .error = ImageCaptureResult::Error::FileIo, .message = "Invalid still location." });
                return;
            }
        }
        // Snapshot orientation and crop at enqueue, not after another shot or 3A converges.
        // Explicit ViewPort geometry always wins over a still-only aspect.
        const int target = m.sensorRotation.value_or(displayRotation);
        const int orientation = m.Rotation(m.outputs.physicalCameras.imageCapture, target);
        Impl::Picture picture{ .output = std::move(output), .callbacks = std::move(callbacks), .orientation = orientation,
            .jpegSize = m.outputs.jpegSize, .jpegCrop = m.viewPortStillCrop, .rawCrop = m.viewPortRawCrop,
            .gainMap = m.outputs.stillBufferFormat == StillBufferFormat::JpegR };
        if (m.options.viewPort && m.TakesSnapshots()) {
            // Snapshots encode the whole upright effect raster. In-memory JPEG retains
            // those pixels; report its crop in those already-rotated coordinates.
            picture.jpegSize = orientation % 180 == 0 ? m.sharedSize : ui::IntSize{m.sharedSize.height, m.sharedSize.width};
            picture.jpegCrop = detail::RotateAnalysisCrop(m.viewPortStillCrop, m.sharedSize, orientation);
        }
        if (!m.options.viewPort && m.stillCropAspect.width > 0) {
            const auto upright = detail::RotateStillCropAspect(m.stillCropAspect, detail::AnalysisQuarterTurn(target) - m.stillCropReference);
            if (m.TakesSnapshots()) picture.snapshotAspect = upright;
            else {
                const auto sensor = detail::RotateStillCropAspect(upright, orientation);
                picture.jpegCrop = detail::CenteredStillCrop(picture.jpegSize, sensor);
                const int rawRotation = m.Rotation({}, target); // RAW owners use the logical sensor.
                picture.rawCrop = detail::CenteredStillCrop(m.outputs.rawSize, detail::RotateStillCropAspect(upright, rawRotation));
            }
        }
        m.pictures.push_back(std::move(picture));
        RunNextPicture(owner);
    }

    void Camera::SetAnalyzer(kiln::Function<void(const ImageFrame&)> analyzer) {
        auto& analysis = *m_Impl->analysis;
        // Let the active frame return, but do not start another expensive callback ahead of the UI.
        analysis.replacing = true;
        std::lock_guard lock(analysis.mutex);
        analysis.analyzer = std::move(analyzer);
        analysis.replacing = false;
    }
    void Camera::SetTargetRotation(int displayRotation) {
        m_Impl->targetRotation = displayRotation;
        m_Impl->UpdateAnalysisRotation();
    }

    ui::IntSize Camera::VideoSize() const {
        if (!m_Impl->group || !m_Impl->group->compositor) {
            if (const auto recording = m_Impl->recording.lock(); recording && !recording->finished) return recording->size;
        }
        return m_Impl->videoSize;
    }

    std::optional<CameraVideoViewPortInfo> Camera::VideoViewPortInfo() const {
        const auto& m = *m_Impl;
        if (!m.open || m.viewPortVideoCrop.Empty()) return std::nullopt;
        return CameraVideoViewPortInfo{m.videoSize, m.viewPortVideoCrop,
            m.Rotation(m.outputs.physicalCameras.videoCapture, m.sensorRotation.value_or(m.targetRotation))};
    }

    std::optional<CameraResolutionInfo> Camera::ResolutionInfo(CameraResolutionOutput output, int displayRotation) const {
        const auto& m = *m_Impl;
        if (!m.open || (Host().configure && !m.configuredPreview)) return std::nullopt;
        ui::IntSize size{};
        ui::IntRect crop{};
        const int captureTarget = m.sensorRotation.value_or(displayRotation);
        int rotation = 0;
        switch (output) {
            case CameraResolutionOutput::Preview:
                if (!m.outputs.preview.nativeWindow && !m.hlgPreview) return std::nullopt;
                size = PreviewSize();
                if (m.outputs.previewSize.width > 0) size = m.outputs.previewSize;
                crop = m.viewPortPreviewCrop.Value();
                rotation = PreviewRotationDegrees(displayRotation);
                break;
            case CameraResolutionOutput::SecondaryPreview:
                if (!m.outputs.secondaryPreview.nativeWindow) return std::nullopt;
                size = m.outputs.secondaryPreviewSize.width > 0 ? m.outputs.secondaryPreviewSize : PreviewSize(CameraPreviewStream::Secondary);
                crop = m.viewPortSecondaryCrop.Value();
                rotation = PreviewRotationDegrees(displayRotation, CameraPreviewStream::Secondary);
                break;
            case CameraResolutionOutput::Analysis:
                if (!m.options.imageAnalysis) return std::nullopt;
                size = m.configuredPreview ? m.configuredAnalysisSize : m.outputs.analysisSize;
                {
                    std::lock_guard lock(m.analysis->viewMutex);
                    if (size == m.analysis->cropBasis) crop = m.analysis->viewPortCrop;
                }
                rotation = m.analysis->rotation.load();
                break;
            case CameraResolutionOutput::Jpeg:
            case CameraResolutionOutput::Raw: {
                if (!m.options.imageCapture) return std::nullopt;
                const bool jpeg = output == CameraResolutionOutput::Jpeg;
                size = jpeg ? (m.TakesSnapshots() ? m.sharedSize : m.outputs.jpegSize) : m.outputs.rawSize;
                crop = jpeg ? m.viewPortStillCrop : m.viewPortRawCrop;
                rotation = m.Rotation(jpeg ? m.outputs.physicalCameras.imageCapture : std::string{}, captureTarget);
                if (!m.options.viewPort && m.stillCropAspect.width > 0) {
                    const auto upright = detail::RotateStillCropAspect(m.stillCropAspect,
                        detail::AnalysisQuarterTurn(captureTarget) - m.stillCropReference);
                    crop = detail::CenteredStillCrop(size, detail::RotateStillCropAspect(upright, rotation));
                }
                break;
            }
            case CameraResolutionOutput::Video:
                if (!m.options.videoCapture) return std::nullopt;
                if (const auto recording = m.recording.lock(); recording && !recording->finished && recording->videoInput)
                    return recording->videoInput;
                size = m.videoSize;
                crop = m.group && m.group->compositor ? m.group->compositionVideoCrop : m.viewPortVideoCrop;
                if (m.Extended() && m.RecordsSharedStream()) {
                    size = m.sharedSize;
                    crop = m.viewPortPreviewCrop.Value();
                }
                rotation = m.Rotation(m.outputs.physicalCameras.videoCapture, captureTarget);
                break;
            default: return std::nullopt;
        }
        if (size.width <= 0 || size.height <= 0) return std::nullopt;
        if (crop.Empty()) crop = {0,0,size.width,size.height};
        return CameraResolutionInfo{size, crop, rotation};
    }

    std::optional<Quality> Camera::SelectedVideoQuality() const {
        const auto& camera = *m_Impl;
        if (!camera.open || (Host().configure && !camera.configuredPreview) || !camera.options.videoCapture ||
            camera.videoSize.width <= 0) return std::nullopt;
        if (const auto recording = camera.recording.lock(); recording && !recording->finished) return recording->videoQuality;
        return camera.QualityForInput(camera.videoSize);
    }

    std::optional<std::vector<OrdinaryCameraFeature>> Camera::SelectedFeatures() const {
        return m_Impl->selectionPublished && !m_Impl->disposed ? m_Impl->selectedFeatures : std::nullopt;
    }

    bool Camera::ObserveSelectedFeatures(FeatureSelectionObserver observer) const {
        auto& camera = *m_Impl;
        if (!observer || camera.disposed || !camera.selectedFeatures) return false;
        if (camera.selectionPublished) camera.PostFeatureSelection(std::move(observer));
        else {
            const auto state = camera.state.Value().type;
            if (camera.previewSetupTimedOut || (state != CameraState::Type::Opening && state != CameraState::Type::PendingOpen &&
                state != CameraState::Type::Open)) return false;
            camera.featureObservers.push_back(std::move(observer));
        }
        return true;
    }

    Recording Camera::StartRecording(FileOutputOptions output, bool withAudio, kiln::Function<void(const VideoRecordEvent&)> listener,
                                     int displayRotation, bool initialMuted) {
        return StartRecordingWithOptions(std::move(output), { withAudio, displayRotation, initialMuted }, std::move(listener));
    }

    Recording Camera::StartMediaStoreRecording(MediaStoreOutputOptions output, bool withAudio,
                                                kiln::Function<void(const VideoRecordEvent&)> listener,
                                                int displayRotation, bool initialMuted) {
        return StartRecordingWithOptions(std::move(output), { withAudio, displayRotation, initialMuted }, std::move(listener));
    }

    Recording Camera::StartFileDescriptorRecording(FileDescriptorOutputOptions output, bool withAudio,
                                                     kiln::Function<void(const VideoRecordEvent&)> listener,
                                                     int displayRotation, bool initialMuted) {
        return StartRecordingWithOptions(std::move(output), { withAudio, displayRotation, initialMuted }, std::move(listener));
    }

    Recording Camera::StartRecordingWithOptions(RecordingDestination output, RecordingStartOptions options,
                                                kiln::Function<void(const VideoRecordEvent&)> listener) {
        auto camera = m_Impl; // A processor callback can close the camera during attachment.
        Impl& m = *camera;
        auto state = std::make_shared<Recording::State>();
        state->listener = std::move(listener);
        state->persistent = options.persistent;
        state->audio = options.withAudio;
        state->muted = options.withAudio && options.initialMuted;
        state->stats.audioState = !state->audio ? RecordingStats::AudioState::Disabled
                                : state->muted ? RecordingStats::AudioState::Muted : RecordingStats::AudioState::Active;
        // Failures before it starts are reported as CameraX does, after start returns.
        auto fail = [&](VideoRecordEvent::Error e, std::string message) {
            rt::Dispatcher::Main().Post([state, e, message] { state->Finish(e, message, {}); });
            return Recording(state);
        };
        RecordingConfig config;
        const bool validDestination = std::visit([&](auto& dest) {
            config.fileSizeLimitBytes = dest.fileSizeLimitBytes;
            config.durationLimitMs = dest.durationLimitMs;
            config.location = dest.location;
            if constexpr (requires { dest.file; }) {
                config.file = std::move(dest.file);
                return !config.file.empty();
            } else if constexpr (requires { dest.fileDescriptor; }) {
                config.fileDescriptor = dest.fileDescriptor;
                return *config.fileDescriptor >= 0;
            } else {
                config.mediaStore = std::move(dest);
                return config.mediaStore->collectionUri.starts_with("content://media/");
            }
        }, output);
        if (!validDestination)
            return fail(VideoRecordEvent::Error::InvalidOutputOptions, "Invalid recording destination.");
        if (config.fileSizeLimitBytes < 0 || config.durationLimitMs < 0)
            return fail(VideoRecordEvent::Error::InvalidOutputOptions, "Recording limits must not be negative.");
        if (const auto& loc = config.location; loc &&
            !(loc->latitude >= -90 && loc->latitude <= 90 && loc->longitude >= -180 && loc->longitude <= 180))
            return fail(VideoRecordEvent::Error::InvalidOutputOptions, "Recording coordinates are out of range.");
        if (!m.options.videoCapture || m.videoSize.width <= 0 || !m.open || !Host().startRecording)
            return fail(VideoRecordEvent::Error::SourceInactive, "The camera is not active.");
        if (auto active = m.recording.lock(); active && !active->finished)
            return fail(VideoRecordEvent::Error::RecorderError, "A recording is already in progress.");
        if (options.persistent && (m.options.featureGroup || m.highSpeedProfile || m.hdrVideo || m.RecordsSharedStream() ||
            (m.group && m.group->compositor) || (m.options.viewPort && (m.videoEffect || !m.outputs.physicalCameras.Empty() ||
                !Host().bindRecordingSourceWithGeometry))))
            return fail(VideoRecordEvent::Error::InvalidOutputOptions, "This recording cannot detach its source.");
        if (options.persistent && !Host().bindRecordingSource)
            return fail(VideoRecordEvent::Error::RecorderError, "The host cannot retain a detached recording.");

        const auto epoch = m.openEpoch.load();
        const auto configuredVideo = m.ChooseRecordingSize(options.persistent);
        config.size = configuredVideo;
        config.persistent = options.persistent;
        config.frameRate = m.highSpeedProfile ? m.highSpeedProfile->framesPerSecond.maximum
                         : m.options.targetFrameRate ? m.options.targetFrameRate->second : 30;
        if (m.highSpeedProfile && m.options.highSpeed->slowMotion) {
            config.captureFrameRate = config.frameRate;
            config.frameRate = 30;
        }
        const auto& wanted = *m.options.videoCapture;
        config.displayMirrored = m.VideoMirrored(wanted.mirrorMode) && !(m.group && m.group->compositor);
        config.format = m.RecordingFormatFor(config.size);
        const auto& format = config.format;
        const auto rotation = m.sensorRotation.value_or(options.displayRotation);
        config.orientationHint = m.Rotation(m.outputs.physicalCameras.videoCapture, rotation);
        const bool composing = m.group && m.group->compositor;
        const auto viewport = composing ? m.group->compositionVideoCrop : m.viewPortVideoCrop;
        if ((m.options.viewPort || !viewport.Empty()) && !m.highSpeedProfile) {
            const auto crop = viewport;
            const bool sideways = (composing || format.container == RecordingContainer::WebM) && config.orientationHint % 180 != 0;
            const auto toCodec = [sideways](ui::IntSize size) { return sideways ? ui::IntSize{size.height, size.width} : size; };
            const auto maximum = toCodec(config.size);
            const auto desired = toCodec(crop.GetSize());
            const auto selected = m.hdrVideo
                ? Host().selectNamedRecordingCrop(m.hdrVideo->encoder.mimeType, m.hdrVideo->encoder.codecName,
                    desired, maximum, m.hdrVideo->encoder.frameRate)
                : Host().selectRecordingCrop(format.videoMimeType, desired, maximum, config.frameRate);
            const auto actual = selected ? toCodec(selected->size) : ui::IntSize{};
            const auto aligned = ResizeRecordingCrop(crop, config.size, actual);
            if (aligned.Empty() || !selected || selected->name.empty() || (m.hdrVideo && selected->name != m.hdrVideo->encoder.codecName))
                return fail(VideoRecordEvent::Error::RecorderError, "No encoder can record the camera viewport at this size and frame rate.");
            config.sensorInputSize = config.size;
            config.sensorCrop = aligned;
            if (m.Extended() && m.RecordsSharedStream()) {
                config.sensorInputSize = m.sharedSize;
                config.sensorCrop = MoveCropBetweenApertures(aligned, crop, m.viewPortPreviewCrop.Value(), m.sharedSize);
                if (config.sensorCrop.Empty())
                    return fail(VideoRecordEvent::Error::RecorderError, "The extension cannot project the recording viewport.");
            }
            config.viewportEncoder = selected->name;
            config.size = actual;
        }
        const int requestedBitrate = wanted.targetVideoEncodingBitRate;
        if (requestedBitrate > 0) config.videoBitrate = requestedBitrate;
        else if (const auto& highSpeed = m.highSpeedProfile) {
            const auto bitrate = std::int64_t(highSpeed->profileBitRate) * config.frameRate / highSpeed->profileFps;
            config.videoBitrate = int(std::clamp<std::int64_t>(bitrate, 1, std::numeric_limits<int>::max()));
        } else {
            const double areaScale = config.sensorInputSize.width > 0
                ? double(config.size.width) * config.size.height / (double(m.videoSize.width) * m.videoSize.height) : 1.0;
            const auto scaled = [&](double bitrate, int frameRate) {
                return int(std::clamp(bitrate * areaScale * config.frameRate / frameRate, 1.0, double(std::numeric_limits<int>::max())));
            };
            const auto& own = format.videoProfile;
            config.videoBitrate = DefaultVideoBitrate(config.size, config.frameRate) * (format.videoMimeType == "video/av01" ? 2 : 1);
            if (own && own->bitrate > 0 && own->frameRate > 0) config.videoBitrate = scaled(own->bitrate, own->frameRate);
            else if (const auto& other = format.referenceVideo)   // an estimate: not used below the default
                config.videoBitrate = std::max(config.videoBitrate, scaled(std::round(other->bitrate * detail::BitrateRelativeToAvc(format.videoMimeType) /
                    detail::BitrateRelativeToAvc(other->mimeType)) * 8 / other->bitDepth, other->frameRate));
        }
        if (m.hdrVideo) {
            const auto& profile = m.hdrVideo->encoder;
            if (requestedBitrate > 0 && (requestedBitrate < profile.minimumBitRate || requestedBitrate > profile.maximumBitRate))
                return fail(VideoRecordEvent::Error::InvalidOutputOptions, "Bitrate is outside the selected HDR encoder's range.");
            config.frameRate = profile.frameRate;
            config.videoBitrate = requestedBitrate > 0 ? requestedBitrate : profile.bitRate;
            config.hdrEncoder = RecordingConfig::HdrEncoder{ profile.codecName, profile.mimeType, profile.range, profile.codecProfile };
        }
        config.audio = options.withAudio;
        config.muted = state->muted;
        if (format.audioMimeType.empty() && config.audio) {
            config.audio = state->audio = false;   // nothing here encodes sound this container holds
            state->stats.audioState = RecordingStats::AudioState::Disabled;
        }
        config.audioProcessors = wanted.audioProcessors;
        const auto* sound = format.audioProfile && format.audioProfile->sampleRate > 0 && format.audioProfile->channels > 0 &&
            format.audioProfile->bitrate > 0 ? &*format.audioProfile : nullptr;
        config.sampleRate = wanted.targetAudioSampleRate > 0 ? wanted.targetAudioSampleRate
            : sound ? sound->sampleRate : detail::DefaultRecordingSampleRate(format.audioMimeType);
        config.channels = wanted.targetAudioChannelCount > 0 ? wanted.targetAudioChannelCount : sound ? sound->channels : 1;
        config.fallbackChannels = sound ? sound->channels : 1;
        const bool amr = format.audioMimeType == "audio/3gpp" || format.audioMimeType == "audio/amr-wb";
        config.audioBitrateChosen = wanted.targetAudioEncodingBitRate > 0 || (amr && !sound);   // AMR's doesn't scale
        config.audioBitrate = wanted.targetAudioEncodingBitRate > 0 ? wanted.targetAudioEncodingBitRate
            : sound ? int(double(sound->bitrate) * config.channels / sound->channels * config.sampleRate / sound->sampleRate)
            : amr ? (format.audioMimeType == "audio/3gpp" ? 12'200 : 23'850)
                  : DefaultAudioBitrate(config.channels, config.sampleRate);
        if (m.RecordsSharedStream()) config.compositor = m.outputs.streamSharing; // Single input stays in sensor coordinates.
        if (config.compositor) config.encoderTransforms[0].sensorCrop = config.sensorCrop;
        if (m.group && m.group->compositor) {
            config.compositor = m.group->compositor;
            // The compositor rotates pixels for the encoder. Applying an MP4 hint as well
            // would rotate both the image and the placement of its layers a second time.
            config.size = RotatedSize(config.size, config.orientationHint);
            config.orientationHint = 0;
            for (int i = 0; i < 2; ++i) {
                const auto [facing, sensor] = m.compositionSensors[i];
                config.encoderTransforms[i] = { RotateFromSensor(facing, sensor, rotation), false };
                if (!viewport.Empty()) {
                    config.encoderTransforms[i].sensorCrop = MoveCropBetweenApertures(config.sensorCrop, viewport,
                        m.group->compositionCrops[i], m.group->compositionRasters[i]);
                }
            }
            if (!viewport.Empty()) config.encoderTransforms[0].outputRaster = config.size;
        }
        const bool ownEffect = m.videoEffect && m.videoEffect->surfaceProcessor && m.videoEffect != m.previewEffect;
        if (format.container == RecordingContainer::WebM && config.orientationHint) {
            const int hint = std::exchange(config.orientationHint, 0);
            // WebM cannot carry the rotation. Only regular sessions can rotate the
            // pixels; high speed must keep its direct codec input in sensor orientation.
            if (!m.highSpeedProfile) {
                if (config.compositor && !ownEffect) {
                    config.encoderTransforms[0].rotation = hint;
                    config.size = RotatedSize(config.size, hint);
                } else config.pixelRotation = hint;
            }
        }
        if (ownEffect && m.hdrVideo) {
            const auto& selection = *m.hdrVideo;
            const auto inputSize = config.sensorInputSize.width > 0 ? config.sensorInputSize : config.size;
            config.processor = detail::DirectVideoEffect(m.videoEffect, {
                .size = inputSize, .targets = CameraEffectTargets::VideoCapture,
                .sensorOrientation = m.info.sensorOrientation, .frontFacing = m.info.facing == LensFacing::Front,
                .sensorToBuffer = detail::AnalysisSensorToBuffer(m.info.activeArray, inputSize, 0),
                .dynamicRange = selection.encoder.range,
                .cameraProfile = selection.camera.id }, m.NewProcessorRetirement());
        } else if (ownEffect || (!config.compositor && !m.hdrVideo && (config.pixelRotation || !config.sensorCrop.Empty()))) {
            const auto inputSize = config.sensorInputSize.width > 0 ? config.sensorInputSize : config.size;
            config.processor = m.CreateStage(inputSize, ownEffect ? m.videoEffect : nullptr, m.outputs.physicalCameras.videoCapture,
                [weak = std::weak_ptr(state)] {
                    if (auto recording = weak.lock(); recording && !recording->finished) {
                        recording->stopReason = VideoRecordEvent::Error::RecorderError;
                        recording->RequestStop();
                    }
                }, ownEffect);
            if (!config.processor) return fail(VideoRecordEvent::Error::RecorderError, "The recording's video processor cannot start.");
        }

        // The host owns the state until it has finished (Finalize reaches the listener even after
        // the Recording handle is gone).
        if (!m.open || m.openEpoch != epoch) return fail(VideoRecordEvent::Error::SourceInactive, "The camera closed during recording setup.");
        std::shared_ptr<Recording::State> owner = state;
        state->handle = Host().startRecording(m.handle, config, {
            .onStarted = [owner] { owner->Emit(VideoRecordEvent::Type::Start); },
            .onStatus = [owner](const RecordingStats& stats) {
                auto s = owner;
                if (s->finished) return;
                s->UpdateStats(stats);
                s->Emit(VideoRecordEvent::Type::Status);
            },
            .onFinished = [owner](VideoRecordEvent::Error e, std::string message, std::string uri) {
                if (auto camera = owner->source.lock(); camera && camera->recording.lock() == owner) {
                    camera->recording.reset();
                    if (!camera->HasRepeatingMetadataOutput()) camera->ResetRepeatingMetadata();
                }
                owner->Finish(e, std::move(message), std::move(uri));
            },
            .onFinalStats = [owner](const RecordingStats& stats) { if (!owner->finished) owner->UpdateStats(stats); },
        });
        if (state->finished) return Recording(state);
        const bool sameSource = m.open && m.openEpoch == epoch;
        if (!state->handle) return sameSource ? fail(VideoRecordEvent::Error::RecorderError, "The recorder cannot start.")
                                              : fail(VideoRecordEvent::Error::SourceInactive, "The camera closed during recording setup.");
        state->size = config.size;
        if (!config.sensorCrop.Empty()) state->videoInput = CameraResolutionInfo{config.sensorInputSize, config.sensorCrop,
            m.Rotation(m.outputs.physicalCameras.videoCapture, rotation)};
        else if (auto input = ResolutionInfo(CameraResolutionOutput::Video, rotation)) {
            if (configuredVideo != m.videoSize) {
                // A session-combination fallback can change the recorder raster when it starts.
                input->size = configuredVideo;
                input->crop = {0,0,configuredVideo.width,configuredVideo.height};
            }
            state->videoInput = input;
        }
        state->videoQuality = m.QualityForInput(configuredVideo);
        state->videoMimeType = format.videoMimeType;
        state->frameRate = config.frameRate;
        state->orientationHint = config.orientationHint;
        state->displayRotation = rotation;
        state->croppedSource = !config.sensorCrop.Empty();
        state->appEffect = bool(m.videoEffect);
        if (sameSource) {
            state->source = camera;
            m.recording = state;
        } else {
            state->stopReason = VideoRecordEvent::Error::SourceInactive;
            state->RequestStop();
        }
        return Recording(state);
    }

    void Camera::SetPreviewSurface(ui::PlatformSurface surface, ui::IntSize size) { SetPreviewSurface(surface, size, CameraPreviewStream::Primary); }
    void Camera::SetPreviewSurface(ui::PlatformSurface surface, ui::IntSize size, CameraPreviewStream stream) {
        auto owner = m_Impl;
        owner->SetPreviewSurface(surface, size, stream);
    }
    detail::CameraPreviewBinding Camera::PreviewBinding(CameraPreviewStream stream) const {
        // The weak reference keeps the make_shared allocation (the key) from being reused
        // while a forgotten composition still holds a callback for this camera.
        const auto key = reinterpret_cast<std::uintptr_t>(m_Impl.get()) | std::uintptr_t(stream == CameraPreviewStream::Secondary);
        detail::CameraPreviewBinding binding{ key, [weak = std::weak_ptr(m_Impl), stream](ui::PlatformSurface window, ui::IntSize size, bool attach) {
            if (auto camera = weak.lock()) {
                if (attach) camera->SetPreviewSurface(window, size, stream, true);
                else if (camera->PreviewWindow(stream) == window) camera->SetPreviewSurface({}, {}, stream);
            }
        } };
        if (m_Impl->hlgPreview && stream == CameraPreviewStream::Primary) {
            binding.hlgDisplayHandle = m_Impl->hlgDisplayOwner.Value();
            binding.hlgDisplayOwner = &m_Impl->hlgDisplayOwner;
            binding.hlgDisplayProcessed = m_Impl->UsesProcessedHlgDisplay();
            binding.update = {};
        }
        if (m_Impl->IsAnalysisViewfinder(stream))
            binding.geometry = [weak = std::weak_ptr(m_Impl), stream](ui::PlatformSurface window, ui::IntSize size, int rotation) {
                if (auto camera = weak.lock(); camera && window.nativeWindow && camera->PreviewWindow(stream) == window) {
                    camera->viewfinderSize = size;
                    camera->viewfinderRotation = rotation;
                    camera->UpdateAnalysisView();
                }
            };
        if (stream == CameraPreviewStream::Primary)
            binding.beginSurfaceSetup = [weak = std::weak_ptr(m_Impl)]() -> std::shared_ptr<void> {
                if (auto camera = weak.lock()) return camera->BeginPreviewSurfaceSetup();
                return {};
            };
        return binding;
    }
    void Camera::Impl::SetPreviewSurface(ui::PlatformSurface surface, ui::IntSize size, CameraPreviewStream stream, bool embedded) {
        auto& m = *this;
        if (m.previewSetupTimedOut) return;
        if (m.hlgShared) {
            if (surface.nativeWindow) m.OnError(CameraState::Error::StreamConfig, "The HLG group needs its display view.");
            return;
        }
        const bool secondary = stream == CameraPreviewStream::Secondary;
        if (secondary && m.outputs.physicalCameras.secondaryPreview.empty()) return;
        if (surface.nativeWindow && m.options.featureGroup && (m.options.featureGroup->videoOnly || !embedded ||
                size != (m.hlgPreview ? m.hlgPreviewSize : m.sharedSize.width > 0 ? m.sharedSize :
                    m.preferredPreview.value_or(ChoosePreviewSize(m.info.previewSizes, m.DefaultPreviewAspect()))))) {
            m.OnError(CameraState::Error::StreamConfig, m.options.featureGroup->videoOnly
                ? "A video-only feature group cannot attach a preview."
                : "The resolved Camera2 feature group needs its embedded preview size.");
            return;
        }
        if (surface.nativeWindow && m.options.viewPort && m.options.videoCapture &&
                size != (secondary ? m.viewPortPlannedSecondary : m.viewPortPlannedPreview)) {
            m.OnError(CameraState::Error::StreamConfig, "The recording viewport needs the negotiated preview size.");
            return;
        }
        if (surface.nativeWindow && m.highSpeedProfile && (!m.options.highSpeed->withPreview || size != m.highSpeedProfile->size)) {
            m.OnError(CameraState::Error::StreamConfig, "High-speed preview must be enabled and match the recording size.");
            return;
        }
        if (surface.nativeWindow && m.hdrVideo && !m.hlgPreview && !m.options.hdrVideo->withSdrPreview) {
            m.OnError(CameraState::Error::StreamConfig, "An SDR companion was not enabled for this HDR recording.");
            return;
        }
        if (!secondary && m.sharedSize.width > 0) {
            if (m.sharedPreview == surface) return;
            if (m.outputs.streamSharing && !(m.previewStage ? m.previewStage : m.outputs.streamSharing)->SetPreview(surface, {})) {
                m.OnError(CameraState::Error::StreamConfig, "The camera's video processor could not attach its preview.");
                return;
            }
            m.sharedPreview = surface;
            m.TryOpenAfterPreviewSetup();
            return;
        }
        auto& window = secondary ? m.outputs.secondaryPreview : m.outputs.preview;
        auto& dimensions = secondary ? m.outputs.secondaryPreviewSize : m.outputs.previewSize;
        const auto other = secondary ? m.outputs.preview : m.outputs.secondaryPreview;
        if (!surface.nativeWindow) size = {};
        embedded = embedded && surface.nativeWindow && !m.hlgPreview;
        if (window == surface && dimensions == size && (secondary || m.outputs.embeddedPreview == embedded)) return;
        if (surface.nativeWindow && surface == other) {
            m.OnError(CameraState::Error::StreamConfig, "Two camera previews cannot share the same surface.");
            return;
        }
        if (const auto* sensor = m.Physical(m.PreviewPhysicalId(stream)); surface.nativeWindow && sensor &&
            std::ranges::find(sensor->previewSizes, size) == sensor->previewSizes.end() &&
            size != (secondary ? m.preferredSecondaryPreview : m.preferredPreview)) {
            m.OnError(CameraState::Error::StreamConfig, "The physical camera does not expose that preview size.");
            return;
        }
        const bool detach = m.Extended() && m.HasPreview() && !surface.nativeWindow;
        if (m.IsAnalysisViewfinder(stream)) {
            m.viewfinderSize = {};
            m.UpdateAnalysisView();
        }
        window = surface;
        dimensions = size;
        if (!secondary) {
            m.outputs.embeddedPreview = embedded;
            if (m.hlgPreview && !m.UsesProcessedHlgDisplay()) m.outputs.hlgDisplayMirrored = m.PreviewMirrored();
        }
        if (!m.TryOpenAfterPreviewSetup()) m.Configure();
        if (detach && !m.HasPreview()) {
            m.OnExtensionRequestError(m.requestRevision, "The extension preview was detached.");
            if (!m.HasPreview()) m.CancelFocusNow();
        }
    }
    ui::IntSize Camera::PreviewSize() const { return PreviewSize(CameraPreviewStream::Primary); }
    ui::IntSize Camera::PreviewSize(CameraPreviewStream stream) const {
        // Use the negotiated default aspect within 1080p. Keep physical streams on their own sizes.
        const auto& m = *m_Impl;
        if (stream == CameraPreviewStream::Primary) {
            if (m.highSpeedProfile) return m.options.highSpeed->withPreview ? m.highSpeedProfile->size : ui::IntSize{};
            if (m.options.featureGroup && m.options.featureGroup->videoOnly) return {};
            if (m.hdrVideo && !m.hlgPreview && !m.options.hdrVideo->withSdrPreview) return {};
            if (m.hlgPreview) return m.hlgPreviewSize;
            if (m.sharedSize.width > 0) return m.sharedSize;
            if (m.preferredPreview) return *m.preferredPreview;
            if (m.outputs.extensionPreviewFallbackSize.width > 0) return m.outputs.extensionPreviewFallbackSize;
        } else if (m.preferredSecondaryPreview) return *m.preferredSecondaryPreview;
        const auto* sensor = m.Physical(m.PreviewPhysicalId(stream));
        if (!sensor && stream == CameraPreviewStream::Secondary) return {};
        const float aspect = m.DefaultPreviewAspect();
        const auto size = ChoosePreviewSize(sensor ? sensor->previewSizes : m.info.previewSizes, aspect);
        return size.width > 0 || !sensor ? size : ChooseCaptureSize(sensor->previewSizes, aspect);
    }
    LensFacing Camera::PreviewLensFacing() const { return PreviewLensFacing(CameraPreviewStream::Primary); }
    LensFacing Camera::PreviewLensFacing(CameraPreviewStream stream) const {
        if (const auto* sensor = m_Impl->Physical(m_Impl->PreviewPhysicalId(stream))) return sensor->facing;
        return m_Impl->info.facing;
    }
    int Camera::PreviewRotationDegrees(int displayRotation) const { return PreviewRotationDegrees(displayRotation, CameraPreviewStream::Primary); }
    int Camera::PreviewRotationDegrees(int displayRotation, CameraPreviewStream stream) const {
        return m_Impl->Rotation(m_Impl->PreviewPhysicalId(stream), displayRotation);
    }

}
