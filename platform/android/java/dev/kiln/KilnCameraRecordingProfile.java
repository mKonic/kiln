package dev.kiln;

import android.annotation.TargetApi;
import android.media.CamcorderProfile;
import android.media.EncoderProfiles;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaRecorder;
import android.os.Build;

/** The device's own recording settings for a camera and size, which CameraX's resolvers start from. */
final class KilnCameraRecordingProfile {
    private KilnCameraRecordingProfile() {}

    // video bitrate, fps, bitrate relative to AVC's in percent, audio bitrate, sample rate, channels;
    // zeros for what the device doesn't declare. Null without a profile of this size.
    static int[] query(String cameraId, int width, int height) {
        final int[] qualities = { CamcorderProfile.QUALITY_2160P, CamcorderProfile.QUALITY_QHD, CamcorderProfile.QUALITY_1080P,
            CamcorderProfile.QUALITY_720P, CamcorderProfile.QUALITY_480P };
        for (int quality : qualities) {
            try {
                final int[] found = Build.VERSION.SDK_INT >= 31 ? Api31.query(cameraId, quality, width, height)
                                                                : legacy(cameraId, quality, width, height);
                if (found != null) return found;
            } catch (RuntimeException undeclared) { /* No such quality, or not a numeric ID. */ }
        }
        return null;
    }

    @SuppressWarnings("deprecation")
    private static int[] legacy(String cameraId, int quality, int width, int height) {
        final int id = Integer.parseInt(cameraId);
        if (!CamcorderProfile.hasProfile(id, quality)) return null;
        final CamcorderProfile p = CamcorderProfile.get(id, quality);
        if (p.videoFrameWidth != width || p.videoFrameHeight != height) return null;
        final int[] out = new int[6];
        out[0] = p.videoBitRate;
        out[1] = p.videoFrameRate;
        out[2] = p.videoCodec == MediaRecorder.VideoEncoder.H264 || p.videoCodec == MediaRecorder.VideoEncoder.VP8 ? 100
            : p.videoCodec == MediaRecorder.VideoEncoder.HEVC ? 70
            : p.videoCodec == MediaRecorder.VideoEncoder.H263 || p.videoCodec == MediaRecorder.VideoEncoder.MPEG_4_SP ? 150 : 0;
        if (p.audioCodec == MediaRecorder.AudioEncoder.AAC) {
            out[3] = p.audioBitRate;
            out[4] = p.audioSampleRate;
            out[5] = p.audioChannels;
        }
        return out;
    }

    @TargetApi(31)
    private static final class Api31 {
        static int[] query(String cameraId, int quality, int width, int height) {
            final EncoderProfiles all = CamcorderProfile.getAll(cameraId, quality);
            if (all == null) return null;
            final int[] out = new int[6];
            boolean size = false;
            for (EncoderProfiles.VideoProfile p : all.getVideoProfiles()) {
                if (p == null || p.getWidth() != width || p.getHeight() != height) continue;
                size = true;
                // resolveCompatibleVideoProfile: an SDR AVC one; else resolveReferenceVideoProfile, the
                // first whose bitrate can be converted.
                final String mime = p.getMediaType();
                final boolean avc = MediaFormat.MIMETYPE_VIDEO_AVC.equals(mime) && sdr(p);
                final int relative = relativeToAvc(mime);
                if (relative == 0 || (out[2] != 0 && !avc)) continue;
                out[0] = Build.VERSION.SDK_INT >= 33 && !avc ? (int) (p.getBitrate() * 8L / Math.max(8, p.getBitDepth())) : p.getBitrate();
                out[1] = p.getFrameRate();
                out[2] = relative;
                if (avc) break;
            }
            if (!size) return null;
            for (EncoderProfiles.AudioProfile p : all.getAudioProfiles()) {
                if (p == null || !MediaFormat.MIMETYPE_AUDIO_AAC.equals(p.getMediaType()) ||
                    p.getProfile() != MediaCodecInfo.CodecProfileLevel.AACObjectLC) continue;
                out[3] = p.getBitrate();
                out[4] = p.getSampleRate();
                out[5] = p.getChannels();
                break;
            }
            return out;
        }

        private static boolean sdr(EncoderProfiles.VideoProfile p) {
            return Build.VERSION.SDK_INT < 33 || (p.getBitDepth() == 8 && p.getHdrFormat() == EncoderProfiles.VideoProfile.HDR_NONE);
        }

        // RELATIVE_BITRATE_TO_AVC.
        private static int relativeToAvc(String mime) {
            switch (mime) {
                case MediaFormat.MIMETYPE_VIDEO_AVC: case MediaFormat.MIMETYPE_VIDEO_VP8: return 100;
                case MediaFormat.MIMETYPE_VIDEO_HEVC: case MediaFormat.MIMETYPE_VIDEO_VP9: return 70;
                case MediaFormat.MIMETYPE_VIDEO_AV1: return 60;
                case MediaFormat.MIMETYPE_VIDEO_H263: case MediaFormat.MIMETYPE_VIDEO_MPEG4: return 150;
                default: return 0;
            }
        }
    }
}
