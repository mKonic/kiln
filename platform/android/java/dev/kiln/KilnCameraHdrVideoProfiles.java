package dev.kiln;

import android.annotation.TargetApi;
import android.content.Context;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.params.DynamicRangeProfiles;
import android.media.CamcorderProfile;
import android.media.EncoderProfiles;
import android.media.MediaCodecInfo;
import android.media.MediaCodecInfo.CodecProfileLevel;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.Build;
import android.util.Size;

import java.util.ArrayList;
import java.util.Arrays;

/** Finds MP4-compatible encoders for actual Camera2 HDR output profiles. */
final class KilnCameraHdrVideoProfiles {
    private KilnCameraHdrVideoProfiles() {}

    static Object[][] query(String id, int requestedFps) {
        if (Build.VERSION.SDK_INT < 33) return new Object[0][];
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return new Object[0][];
        try { return Api33.query(manager.getCameraCharacteristics(id), id, requestedFps); }
        catch (CameraAccessException | RuntimeException unavailable) { return new Object[0][]; }
    }

    @TargetApi(33)
    private static final class Api33 {
        private static final int[] QUALITIES = { CamcorderProfile.QUALITY_480P, CamcorderProfile.QUALITY_720P,
            CamcorderProfile.QUALITY_1080P, CamcorderProfile.QUALITY_QHD, CamcorderProfile.QUALITY_2160P };

        static Object[][] query(CameraCharacteristics camera, String id, int requestedFps) {
            final var profiles = camera.get(CameraCharacteristics.REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES);
            final var streamMap = camera.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (profiles == null || streamMap == null) return new Object[0][];
            final Size[] privateSizes = streamMap.getOutputSizes(ImageFormat.PRIVATE);
            if (privateSizes == null) return new Object[0][];
            final var sizes = Arrays.asList(privateSizes);
            final var supported = profiles.getSupportedProfiles();
            final var codecs = new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos();
            final var out = new ArrayList<Object[]>();
            for (int quality = 0; quality < QUALITIES.length; ++quality) {
                final EncoderProfiles encoders;
                try { encoders = CamcorderProfile.getAll(id, QUALITIES[quality]); }
                catch (RuntimeException unavailable) { continue; }
                if (encoders == null) continue;
                EncoderProfiles.VideoProfile base = null;
                for (var video : encoders.getVideoProfiles()) {
                    if (!sizes.contains(new Size(video.getWidth(), video.getHeight()))) continue;
                    final int hdr = video.getHdrFormat(), depth = video.getBitDepth();
                    if (hdr == EncoderProfiles.VideoProfile.HDR_NONE) {
                        if (depth == 8 && base == null) base = video;
                        continue;
                    }
                    final long cameraProfile = cameraProfile(profiles, hdr, depth);
                    if (cameraProfile == 0) continue;
                    final String mime = video.getMediaType();
                    final int codecProfile = codecProfile(mime, hdr, depth);
                    if (codecProfile == 0 || (video.getProfile() > 0 && video.getProfile() != codecProfile)) continue;
                    append(out, codecs, quality, cameraProfile, mime, codecProfile, depth, hdr,
                        video.getWidth(), video.getHeight(), video.getFrameRate(), video.getBitrate(), requestedFps);
                }
                // Pinned CameraX derives this fallback from a same-quality SDR profile,
                // but only when the camera supplies genuine HLG and the codec can encode it.
                if (base != null && supported.contains(DynamicRangeProfiles.HLG10)) {
                    final int rate = (int)Math.min(Integer.MAX_VALUE, base.getBitrate() * 10L / 8L);
                    append(out, codecs, quality, DynamicRangeProfiles.HLG10, MediaFormat.MIMETYPE_VIDEO_HEVC,
                        CodecProfileLevel.HEVCProfileMain10, 10, EncoderProfiles.VideoProfile.HDR_HLG,
                        base.getWidth(), base.getHeight(), base.getFrameRate(), rate, requestedFps);
                }
            }
            return out.toArray(new Object[0][]);
        }

        private static long cameraProfile(DynamicRangeProfiles profiles, int hdr, int depth) {
            final var candidates = profiles.getSupportedProfiles();
            switch (hdr) {
                case EncoderProfiles.VideoProfile.HDR_HLG:
                    return depth == 10 && candidates.contains(DynamicRangeProfiles.HLG10) ? DynamicRangeProfiles.HLG10 : 0;
                case EncoderProfiles.VideoProfile.HDR_HDR10:
                    return depth == 10 && candidates.contains(DynamicRangeProfiles.HDR10) ? DynamicRangeProfiles.HDR10 : 0;
                case EncoderProfiles.VideoProfile.HDR_HDR10PLUS:
                    return depth == 10 && candidates.contains(DynamicRangeProfiles.HDR10_PLUS) ? DynamicRangeProfiles.HDR10_PLUS : 0;
                case EncoderProfiles.VideoProfile.HDR_DOLBY_VISION:
                    final long[] versions;
                    if (depth == 10) versions = new long[]{ DynamicRangeProfiles.DOLBY_VISION_10B_HDR_OEM,
                        DynamicRangeProfiles.DOLBY_VISION_10B_HDR_OEM_PO, DynamicRangeProfiles.DOLBY_VISION_10B_HDR_REF,
                        DynamicRangeProfiles.DOLBY_VISION_10B_HDR_REF_PO };
                    else if (depth == 8) versions = new long[]{ DynamicRangeProfiles.DOLBY_VISION_8B_HDR_OEM,
                        DynamicRangeProfiles.DOLBY_VISION_8B_HDR_OEM_PO, DynamicRangeProfiles.DOLBY_VISION_8B_HDR_REF,
                        DynamicRangeProfiles.DOLBY_VISION_8B_HDR_REF_PO };
                    else return 0;
                    for (long v : versions) if (candidates.contains(v)) return v;
                    return 0;
                default: return 0;
            }
        }

        private static int codecProfile(String mime, int hdr, int depth) {
            if (MediaFormat.MIMETYPE_VIDEO_DOLBY_VISION.equals(mime) && hdr == EncoderProfiles.VideoProfile.HDR_DOLBY_VISION)
                return depth == 8 ? CodecProfileLevel.DolbyVisionProfileDvavSe : CodecProfileLevel.DolbyVisionProfileDvheSt;
            if (MediaFormat.MIMETYPE_VIDEO_HEVC.equals(mime)) {
                switch (hdr) {
                    case EncoderProfiles.VideoProfile.HDR_HLG: return CodecProfileLevel.HEVCProfileMain10;
                    case EncoderProfiles.VideoProfile.HDR_HDR10: return CodecProfileLevel.HEVCProfileMain10HDR10;
                    case EncoderProfiles.VideoProfile.HDR_HDR10PLUS: return CodecProfileLevel.HEVCProfileMain10HDR10Plus;
                }
            }
            if (MediaFormat.MIMETYPE_VIDEO_AV1.equals(mime)) {
                switch (hdr) {
                    case EncoderProfiles.VideoProfile.HDR_HLG: return CodecProfileLevel.AV1ProfileMain10;
                    case EncoderProfiles.VideoProfile.HDR_HDR10: return CodecProfileLevel.AV1ProfileMain10HDR10;
                    case EncoderProfiles.VideoProfile.HDR_HDR10PLUS: return CodecProfileLevel.AV1ProfileMain10HDR10Plus;
                }
            }
            return 0;
        }

        private static void append(ArrayList<Object[]> out, MediaCodecInfo[] encoders, int quality,
                long cameraProfile, String mime, int profile, int depth, int hdr, int width, int height, int profileFps, int bitrate, int requestedFps) {
            if (profileFps <= 0 || bitrate <= 0 || requestedFps < 0) return;
            // CameraX VideoConfigUtil: capture and encode at the expected upper rate.
            // Size and bit depth already match this profile, so only the FPS ratio remains.
            final int fps = requestedFps == 0 ? profileFps : requestedFps;
            final int scaled = (int) Math.min(Integer.MAX_VALUE, (long) bitrate * fps / profileFps);
            for (var codec : encoders) {
                if (!codec.isEncoder() || (depth == 10 && !codec.isHardwareAccelerated())) continue;
                try {
                    final var caps = codec.getCapabilitiesForType(mime);
                    final var video = caps.getVideoCapabilities();
                    if (video == null || !video.areSizeAndRateSupported(width, height, fps) ||
                        Arrays.stream(caps.colorFormats).noneMatch(c -> c == MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface) ||
                        Arrays.stream(caps.profileLevels).noneMatch(p -> p.profile == profile)) continue;
                    final var format = MediaFormat.createVideoFormat(mime, width, height);
                    final var bitrates = video.getBitrateRange();
                    final int rate = bitrates.clamp(scaled);
                    format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
                    format.setInteger(MediaFormat.KEY_PROFILE, profile);
                    format.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
                    format.setInteger(MediaFormat.KEY_BIT_RATE, rate);
                    final boolean sdrBase = depth == 8;
                    final boolean pq = hdr == EncoderProfiles.VideoProfile.HDR_HDR10 || hdr == EncoderProfiles.VideoProfile.HDR_HDR10PLUS;
                    format.setInteger(MediaFormat.KEY_COLOR_STANDARD, sdrBase ? MediaFormat.COLOR_STANDARD_BT709 : MediaFormat.COLOR_STANDARD_BT2020);
                    format.setInteger(MediaFormat.KEY_COLOR_TRANSFER, sdrBase ? MediaFormat.COLOR_TRANSFER_SDR_VIDEO :
                        pq ? MediaFormat.COLOR_TRANSFER_ST2084 : MediaFormat.COLOR_TRANSFER_HLG);
                    format.setInteger(MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED);
                    if (caps.isFormatSupported(format)) out.add(new Object[]{ codec.getName(), mime, new int[]{ quality, (int)cameraProfile,
                        width, height, profile, fps, rate, bitrates.getLower(), bitrates.getUpper() } });
                } catch (IllegalArgumentException unsupported) { /* This encoder cannot accept the requested format. */ }
            }
        }
    }
}
