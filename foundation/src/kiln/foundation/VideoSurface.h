#pragma once

// A media::Player's video and a camera's live preview, each in an AndroidExternalSurface sized to
// the picture's aspect ratio (media3 PlayerSurface, CameraX PreviewView's SurfaceView mode).
//
//   auto& player = c.RememberNew<media::Player>({}, {});
//   VideoSurface(FillMax(Modifier{}, Axis::Horizontal), player);
//
//   if (auto back = media::FindCamera(media::LensFacing::Back)) CameraPreview(FillMax(Modifier{}, Axis::Both), back->id);
//
// The player must outlive its VideoSurface (remember it above it). Off Android neither shows
// anything.

#include "kiln/foundation/Compose.h"
#include "kiln/foundation/Subtitles.h"
#include "kiln/media/Camera.h"
#include "kiln/media/ConcurrentCamera.h"
#include "kiln/media/Player.h"

#include <string>

namespace kiln::foundation {

    // keepAspectRatio: the element takes the video's aspect ratio (turned by its rotation); else
    // the video is stretched to the element. showSubtitles: the player's subtitles over it
    // (Subtitles, as PlayerView shows them).
    void VideoSurface(const Modifier& modifier, media::Player& player, bool keepAspectRatio = true, bool showSubtitles = true);

    struct VideoSurfaceOptions {
        bool keepAspectRatio = true;
        bool showSubtitles = true;
        SubtitleViewOptions subtitles;
        // Use a dedicated secure SurfaceView. Required for tracks whose DRM plugin requires a
        // secure video decoder; ordinary display surfaces are never promoted to this route.
        bool protectedPlayback = false;
    };
    void VideoSurface(const Modifier& modifier, media::Player& player, VideoSurfaceOptions options);

    // CameraController's gestures over the preview: a tap focuses and meters there
    // (onTapToFocus: whether it focused; cancelled taps are not reported), a pinch zooms.
    struct CameraPreviewOptions {
        bool tapToFocus = true, pinchToZoom = true;
        kiln::Function<void(bool focused)> onTapToFocus;
        media::CameraPreviewStream stream = media::CameraPreviewStream::Primary;
    };
    // A camera's preview (PreviewView), upright on the display, using the camera's preview size.
    void CameraPreview(const Modifier& modifier, media::Camera& camera, CameraPreviewOptions options = {});
    // The shared preview of a concurrent pair. The compositor already orients and mirrors it.
    void CameraPreview(const Modifier& modifier, media::ConcurrentCameraComposition& camera);
    // A camera opened for the preview alone. onError: the camera failed or
    // android.permission.CAMERA is not granted.
    void CameraPreview(const Modifier& modifier, const std::string& cameraId, kiln::Function<void(std::string)> onError = {});

}
