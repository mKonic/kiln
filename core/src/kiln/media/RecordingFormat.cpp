#include "kiln/media/RecordingFormat.h"

#include "kiln/media/Camera.h"

#include <algorithm>
#include <array>

namespace kiln::media {
    namespace {
        constexpr std::string_view kAvc = "video/avc", kHevc = "video/hevc", kMpeg4 = "video/mp4v-es", kH263 = "video/3gpp",
                                   kVp8 = "video/x-vnd.on2.vp8", kVp9 = "video/x-vnd.on2.vp9", kAv1 = "video/av01",
                                   kApv = "video/apv", kDolbyVision = "video/dolby-vision";
        constexpr std::string_view kAac = "audio/mp4a-latm", kAmrNb = "audio/3gpp", kAmrWb = "audio/amr-wb", kOpus = "audio/opus", kVorbis = "audio/vorbis";
        constexpr int kAacLc = 2;

        // Recorder.SUPPORTED_VIDEO_MIME_TYPES, SUPPORTED_AUDIO_MIME_TYPES.
        constexpr std::array kVideoTypes{ kAv1, kMpeg4, kH263, kAvc, kHevc, kVp8, kVp9, kApv, kDolbyVision };
        constexpr std::array kAudioTypes{ kAac, kAmrNb, kAmrWb, kOpus, kVorbis };

        bool Has(const std::vector<std::string>& types, std::string_view type) { return std::ranges::find(types, type) != types.end(); }

        struct Combination {
            RecordingContainer container;
            std::string_view video, audio;   // no audio: empty
        };
        // DynamicRangeFormatComboRegistry's SDR formats, in order.
        std::vector<Combination> Combinations(int version) {
            std::vector<std::string_view> mp4{ kAvc, kMpeg4, kH263, kHevc }, webm{ kVorbis };
            if (version >= 34) mp4.push_back(kAv1);
            if (version >= 29) webm.push_back(kOpus);
            std::vector<Combination> out;
            for (const auto video : mp4) {
                for (const auto audio : { kAac, kAmrNb, kAmrWb }) out.push_back({ RecordingContainer::Mpeg4, video, audio });
                out.push_back({ RecordingContainer::Mpeg4, video, {} });
            }
            for (const auto video : { kVp8, kVp9 }) {
                for (const auto audio : webm) out.push_back({ RecordingContainer::WebM, video, audio });
                out.push_back({ RecordingContainer::WebM, video, {} });
            }
            return out;
        }

        void AddProfiles(detail::RecordingFormat& format, const RecordingProfile* profile, bool reference) {
            if (!profile) return;
            const auto video = std::ranges::find_if(profile->video, [&](const auto& v) { return !v.hdr && v.bitDepth == 8 && v.mimeType == format.videoMimeType; });
            if (video != profile->video.end()) format.videoProfile = *video;
            else if (reference && detail::BitrateRelativeToAvc(format.videoMimeType) > 0) {
                const auto other = std::ranges::find_if(profile->video, [](const auto& v) { return detail::BitrateRelativeToAvc(v.mimeType) > 0; });
                if (other != profile->video.end() && other->bitrate > 0 && other->frameRate > 0 && other->bitDepth > 0) format.referenceVideo = *other;
            }
            const int codecProfile = format.audioMimeType == kAac ? kAacLc : -1;
            const auto audio = std::ranges::find_if(profile->audio, [&](const auto& a) { return a.mimeType == format.audioMimeType && a.codecProfile == codecProfile; });
            if (audio != profile->audio.end()) format.audioProfile = *audio;
        }
    }

    double detail::BitrateRelativeToAvc(std::string_view type) {
        if (type == kAvc || type == kVp8) return 1;
        if (type == kHevc || type == kVp9) return 0.7;
        if (type == kAv1) return 0.6;
        if (type == kH263 || type == kMpeg4) return 1.5;
        return 0;
    }

    int detail::DefaultRecordingSampleRate(std::string_view type) {
        return type == kOpus ? 48000 : type == kAmrNb ? 8000 : type == kAmrWb ? 16000 : 44100;
    }

    detail::RecordingFormat detail::ResolveRecordingFormat(const RecordingProfile* profile, std::string_view video, std::string_view audio,
                                                           const RecordingEncoders& encoders) {
        RecordingFormat out;
        if (profile) {
            // resolveByEncoderProfiles. A profile naming an encoder this device lacks isn't usable.
            const auto v = std::ranges::find_if(profile->video, [&](const auto& p) {
                return !p.hdr && p.bitDepth == 8 && (video.empty() || p.mimeType == video) && Has(encoders.video, p.mimeType);
            });
            const auto a = std::ranges::find_if(profile->audio, [&](const auto& p) {
                return Has(encoders.audio, p.mimeType) && (audio.empty() || (p.mimeType == audio && p.codecProfile == (audio == kAac ? kAacLc : -1)));
            });
            if (v != profile->video.end() && a != profile->audio.end()) {
                out.container = profile->container.value_or(RecordingContainer::Mpeg4);
                out.videoMimeType = v->mimeType;
                out.audioMimeType = a->mimeType;
                out.videoProfile = *v;
                out.audioProfile = *a;
                return out;
            }
        }
        // resolveByFormatCombo: both encoders, else the video one without sound, else the first.
        auto combinations = Combinations(encoders.apiLevel);
        std::erase_if(combinations, [&](const auto& c) { return (!video.empty() && c.video != video) || (!audio.empty() && c.audio != audio); });
        auto found = std::ranges::find_if(combinations, [&](const auto& c) { return Has(encoders.video, c.video) && Has(encoders.audio, c.audio); });
        if (found == combinations.end())
            found = std::ranges::find_if(combinations, [&](const auto& c) { return Has(encoders.video, c.video) && c.audio.empty(); });
        if (found == combinations.end()) found = combinations.begin();
        if (found != combinations.end()) {
            out.container = found->container;
            out.videoMimeType = found->video;
            out.audioMimeType = found->audio;
        } else {
            // resolveByDefault: formats no container is known to hold together.
            if (!video.empty()) out.videoMimeType = video;
            if (!audio.empty()) out.audioMimeType = audio;
        }
        AddProfiles(out, profile, !video.empty());
        return out;
    }

    std::vector<std::string> SupportedRecordingVideoMimeTypes() {
        if (!GetCameraHost().recordingEncoders) return {};
        const auto encoders = GetCameraHost().recordingEncoders();
        auto out = encoders.hardwareVideo;
        if (!Has(out, kAvc) && Has(encoders.video, kAvc)) out.emplace_back(kAvc);
        std::erase_if(out, [](const auto& type) { return std::ranges::find(kVideoTypes, type) == kVideoTypes.end(); });
        return out;
    }

    std::vector<std::string> SupportedRecordingAudioMimeTypes() {
        if (!GetCameraHost().recordingEncoders) return {};
        auto out = GetCameraHost().recordingEncoders().audio;
        std::erase_if(out, [](const auto& type) { return std::ranges::find(kAudioTypes, type) == kAudioTypes.end(); });
        return out;
    }

    std::vector<Quality> SupportedQualities(const CameraInfo& camera, std::string_view type) {
        auto out = SupportedQualities(camera);
        const auto types = SupportedRecordingVideoMimeTypes();
        if (!Has(types, type) || !GetCameraHost().encodesVideoSize) return {};
        std::erase_if(out, [&](Quality q) { return !GetCameraHost().encodesVideoSize(std::string(type), QualitySize(camera, q)); });
        return out;
    }
}
