package dev.kiln;

import android.annotation.TargetApi;
import android.media.CamcorderProfile;
import android.media.EncoderProfiles;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.media.MediaRecorder;
import android.os.Build;

import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/** The device's own recording settings for a camera and size, and its encoders, which CameraX's resolvers start from. */
final class KilnCameraRecordingProfile {
    private KilnCameraRecordingProfile() {}

    // "f,container" (1 MP4, 2 WebM, 0 another), "v,mime,bitrate,fps,bit depth,codec profile,hdr" and
    // "a,mime,bitrate,sample rate,channels,codec profile" lines. Null without a profile of this size.
    static String[] query(String cameraId, int width, int height) {
        final int[] qualities = { CamcorderProfile.QUALITY_2160P, CamcorderProfile.QUALITY_QHD, CamcorderProfile.QUALITY_1080P,
            CamcorderProfile.QUALITY_720P, CamcorderProfile.QUALITY_480P };
        for (int quality : qualities) {
            try {
                final String[] found = Build.VERSION.SDK_INT >= 31 ? Api31.query(cameraId, quality, width, height)
                                                                   : legacy(cameraId, quality, width, height);
                if (found != null) return found;
            } catch (RuntimeException undeclared) { /* No such quality, or not a numeric ID. */ }
        }
        return null;
    }

    private static int container(int fileFormat) {
        return fileFormat == MediaRecorder.OutputFormat.MPEG_4 || fileFormat == MediaRecorder.OutputFormat.THREE_GPP ? 1 : fileFormat == MediaRecorder.OutputFormat.WEBM ? 2 : 0;
    }

    private static String line(Object... fields) {
        final StringBuilder out = new StringBuilder();
        for (Object field : fields) out.append(out.length() > 0 ? "," : "").append(field);
        return out.toString();
    }

    @SuppressWarnings("deprecation")
    private static String[] legacy(String cameraId, int quality, int width, int height) {
        final int id = Integer.parseInt(cameraId);
        if (!CamcorderProfile.hasProfile(id, quality)) return null;
        final CamcorderProfile p = CamcorderProfile.get(id, quality);
        if (p.videoFrameWidth != width || p.videoFrameHeight != height) return null;
        final List<String> out = new ArrayList<>();
        out.add(line("f", container(p.fileFormat)));
        final String video = videoMime(p.videoCodec), audio = audioMime(p.audioCodec);
        if (video != null) out.add(line("v", video, p.videoBitRate, p.videoFrameRate, 8, -1, 0));
        if (audio != null) out.add(line("a", audio, p.audioBitRate, p.audioSampleRate, p.audioChannels, audioProfile(p.audioCodec)));
        return out.toArray(new String[0]);
    }

    private static String videoMime(int codec) {
        switch (codec) {
            case MediaRecorder.VideoEncoder.H263: return MediaFormat.MIMETYPE_VIDEO_H263;
            case MediaRecorder.VideoEncoder.H264: return MediaFormat.MIMETYPE_VIDEO_AVC;
            case MediaRecorder.VideoEncoder.HEVC: return MediaFormat.MIMETYPE_VIDEO_HEVC;
            case MediaRecorder.VideoEncoder.VP8: return MediaFormat.MIMETYPE_VIDEO_VP8;
            case MediaRecorder.VideoEncoder.MPEG_4_SP: return MediaFormat.MIMETYPE_VIDEO_MPEG4;
            default: return null;
        }
    }

    private static String audioMime(int codec) {
        switch (codec) {
            case MediaRecorder.AudioEncoder.AAC: case MediaRecorder.AudioEncoder.HE_AAC:
            case MediaRecorder.AudioEncoder.AAC_ELD: return MediaFormat.MIMETYPE_AUDIO_AAC;
            case MediaRecorder.AudioEncoder.AMR_NB: return MediaFormat.MIMETYPE_AUDIO_AMR_NB;
            case MediaRecorder.AudioEncoder.AMR_WB: return MediaFormat.MIMETYPE_AUDIO_AMR_WB;
            case MediaRecorder.AudioEncoder.OPUS: return MediaFormat.MIMETYPE_AUDIO_OPUS;
            case MediaRecorder.AudioEncoder.VORBIS: return MediaFormat.MIMETYPE_AUDIO_VORBIS;
            default: return null;
        }
    }

    private static int audioProfile(int codec) {
        switch (codec) {
            case MediaRecorder.AudioEncoder.AAC: return MediaCodecInfo.CodecProfileLevel.AACObjectLC;
            case MediaRecorder.AudioEncoder.HE_AAC: return MediaCodecInfo.CodecProfileLevel.AACObjectHE;
            case MediaRecorder.AudioEncoder.AAC_ELD: return MediaCodecInfo.CodecProfileLevel.AACObjectELD;
            default: return -1;
        }
    }

    @TargetApi(31)
    private static final class Api31 {
        static String[] query(String cameraId, int quality, int width, int height) {
            final EncoderProfiles all = CamcorderProfile.getAll(cameraId, quality);
            if (all == null) return null;
            final List<String> out = new ArrayList<>();
            out.add(line("f", container(all.getRecommendedFileFormat())));
            for (EncoderProfiles.VideoProfile p : all.getVideoProfiles()) {
                if (p == null || p.getWidth() != width || p.getHeight() != height) continue;
                final boolean known = Build.VERSION.SDK_INT >= 33;
                out.add(line("v", p.getMediaType(), p.getBitrate(), p.getFrameRate(), known ? p.getBitDepth() : 8, p.getProfile(),
                    known && p.getHdrFormat() != EncoderProfiles.VideoProfile.HDR_NONE ? 1 : 0));
            }
            if (out.size() == 1) return null;
            for (EncoderProfiles.AudioProfile p : all.getAudioProfiles())
                if (p != null) out.add(line("a", p.getMediaType(), p.getBitrate(), p.getSampleRate(), p.getChannels(), p.getProfile()));
            return out.toArray(new String[0]);
        }
    }

    // Every MIME type an encoder here makes: "v" video, "h" hardware video, "a" audio, before the type.
    static String[] encoders() {
        final Set<String> out = new LinkedHashSet<>();
        for (MediaCodecInfo codec : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!codec.isEncoder()) continue;
            for (String type : codec.getSupportedTypes()) {
                final String mime = type.toLowerCase(Locale.ROOT);
                if (mime.startsWith("audio/")) out.add("a" + mime);
                else if (mime.startsWith("video/")) {
                    out.add("v" + mime);
                    if (hardware(codec)) out.add("h" + mime);
                }
            }
        }
        return out.toArray(new String[0]);
    }

    private static boolean hardware(MediaCodecInfo codec) {
        if (Build.VERSION.SDK_INT >= 29) return codec.isHardwareAccelerated();
        final String name = codec.getName().toLowerCase(Locale.ROOT);
        return !name.startsWith("omx.google.") && !name.startsWith("c2.android.") && !name.startsWith("c2.google.") &&
            (name.startsWith("omx.") || name.startsWith("c2.")) && !name.contains(".sw.");
    }

    // Whether an encoder of this type takes the size, or the size turned on its side.
    static boolean encodesSize(String mime, int width, int height) {
        for (MediaCodecInfo codec : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!codec.isEncoder()) continue;
            for (String type : codec.getSupportedTypes()) {
                if (!type.equalsIgnoreCase(mime)) continue;
                final MediaCodecInfo.VideoCapabilities video = codec.getCapabilitiesForType(type).getVideoCapabilities();
                if (video != null && (video.isSizeSupported(width, height) || video.isSizeSupported(height, width))) return true;
            }
        }
        return false;
    }
}
