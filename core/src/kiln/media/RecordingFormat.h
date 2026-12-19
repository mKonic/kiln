#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kiln::media {
    struct CameraInfo;
    enum class Quality;

    // The formats a camera recording can be made in here: what VideoCaptureOptions::videoMimeType and
    // audioMimeType accept (Recorder.getSupportedVideoMimeTypes: hardware encoders, and H.264).
    std::vector<std::string> SupportedRecordingVideoMimeTypes();
    std::vector<std::string> SupportedRecordingAudioMimeTypes();
    // The qualities a camera can record in a video format (MimeMatchedVideoCapabilities), largest first.
    std::vector<Quality> SupportedQualities(const CameraInfo& camera, std::string_view videoMimeType);

    enum class RecordingContainer { Mpeg4, WebM };

    // The device's own recording settings for a camera and size (EncoderProfiles).
    struct RecordingProfile {
        struct Video {
            std::string mimeType;
            int bitrate = 0, frameRate = 0, bitDepth = 8;
            int codecProfile = -1;            // -1: not declared
            bool hdr = false;
            bool operator==(const Video&) const = default;
        };
        struct Audio {
            std::string mimeType;
            int bitrate = 0, sampleRate = 0, channels = 0;
            int codecProfile = -1;
            bool operator==(const Audio&) const = default;
        };
        std::optional<RecordingContainer> container;
        std::vector<Video> video;
        std::vector<Audio> audio;
        bool operator==(const RecordingProfile&) const = default;
    };

    namespace detail {
        struct RecordingEncoders {
            std::vector<std::string> video, hardwareVideo, audio;   // MIME types
            int apiLevel = 0;   // Android's, which decides what MediaMuxer can hold
        };

        struct RecordingFormat {
            RecordingContainer container = RecordingContainer::Mpeg4;
            std::string videoMimeType = "video/avc";
            std::string audioMimeType = "audio/mp4a-latm";          // empty: the container has no sound this device encodes
            std::optional<RecordingProfile::Video> videoProfile;    // the device's settings for this very format
            std::optional<RecordingProfile::Video> referenceVideo;  // or for another, to estimate from
            std::optional<RecordingProfile::Audio> audioProfile;
            bool operator==(const RecordingFormat&) const = default;
        };
        // MediaConfigUtil.resolveMediaInfo for an SDR recording: the device's profile when it agrees with
        // the formats asked for (empty: any), else a combination a container holds and this device
        // encodes, else the defaults.
        RecordingFormat ResolveRecordingFormat(const RecordingProfile* profile, std::string_view videoMimeType, std::string_view audioMimeType,
                                               const RecordingEncoders& encoders);

        // RELATIVE_BITRATE_TO_AVC: a codec's bitrate for the quality of H.264's; 0: not known.
        double BitrateRelativeToAvc(std::string_view videoMimeType);
        int DefaultRecordingSampleRate(std::string_view audioMimeType);
    }
}
