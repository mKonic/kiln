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
import java.util.List;

/** Finds MP4-compatible encoders for actual Camera2 HDR output profiles. */
final class KilnCameraHdrVideoProfiles {
    private KilnCameraHdrVideoProfiles() {}

    static Object[][] query(String id, int requestedFps, boolean explore) {
        if (Build.VERSION.SDK_INT < 33) return new Object[0][];
        final Context context = KilnContent.context();
        final CameraManager manager = context == null ? null : context.getSystemService(CameraManager.class);
        if (manager == null) return new Object[0][];
        try { return Api33.query(manager.getCameraCharacteristics(id), id, requestedFps, explore); }
        catch (CameraAccessException | RuntimeException unavailable) { return new Object[0][]; }
    }

    @TargetApi(33)
    private static final class Api33 {
        private static final int[] QUALITIES = { CamcorderProfile.QUALITY_480P, CamcorderProfile.QUALITY_720P,
            CamcorderProfile.QUALITY_1080P, CamcorderProfile.QUALITY_QHD, CamcorderProfile.QUALITY_2160P };

        static Object[][] query(CameraCharacteristics camera, String id, int requestedFps, boolean explore) {
            final var profiles = camera.get(CameraCharacteristics.REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES);
            final var streamMap = camera.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (profiles == null || streamMap == null) return new Object[0][];
            final Size[] privateSizes = streamMap.getOutputSizes(ImageFormat.PRIVATE);
            if (privateSizes == null) return new Object[0][];
            final var sizes = Arrays.asList(privateSizes);
            final var supported = profiles.getSupportedProfiles();
            final var codecs = new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos();
            final var out = new ArrayList<Object[]>();
            final var declarations = new ArrayList<List<EncoderProfiles.VideoProfile>>(QUALITIES.length);
            final long[] found = new long[QUALITIES.length];
            for (int quality = 0; quality < QUALITIES.length; ++quality) {
                final var validSizes = new ArrayList<EncoderProfiles.VideoProfile>();
                declarations.add(validSizes);
                final EncoderProfiles encoders;
                try { encoders = CamcorderProfile.getAll(id, QUALITIES[quality]); }
                catch (RuntimeException unavailable) { continue; }
                if (encoders == null) continue;
                EncoderProfiles.VideoProfile base = null;
                for (var video : encoders.getVideoProfiles()) {
                    if (!sizes.contains(new Size(video.getWidth(), video.getHeight()))) continue;
                    validSizes.add(video);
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
                    final int before = out.size();
                    append(out, codecs, quality, cameraProfile, mime, codecProfile, depth, hdr,
                        video.getWidth(), video.getHeight(), video.getFrameRate(), video.getBitrate(), requestedFps);
                    if (out.size() > before) found[quality] |= cameraProfile;
                }
                // Pinned CameraX derives this fallback from a same-quality SDR profile,
                // but only when the camera supplies genuine HLG and the codec can encode it.
                if (!explore && base != null && supported.contains(DynamicRangeProfiles.HLG10)) {
                    final int rate = (int)Math.min(Integer.MAX_VALUE, base.getBitrate() * 10L / 8L);
                    append(out, codecs, quality, DynamicRangeProfiles.HLG10, MediaFormat.MIMETYPE_VIDEO_HEVC,
                        CodecProfileLevel.HEVCProfileMain10, 10, EncoderProfiles.VideoProfile.HDR_HLG,
                        base.getWidth(), base.getHeight(), base.getFrameRate(), rate, requestedFps);
                }
            }
            if (explore) exploreMissingProfiles(out, profiles, codecs, declarations, sizes, found, requestedFps);
            return out.toArray(new Object[0][]);
        }

        private static final int[] EXPLORED_FORMATS = { EncoderProfiles.VideoProfile.HDR_HLG,
            EncoderProfiles.VideoProfile.HDR_HDR10, EncoderProfiles.VideoProfile.HDR_HDR10PLUS,
            EncoderProfiles.VideoProfile.HDR_DOLBY_VISION };
        private static final Size[][] TYPICAL_SIZES = { {new Size(720,480), new Size(640,480)}, {new Size(1280,720)},
            {new Size(1920,1080)}, {new Size(2560,1440)}, {new Size(3840,2160)} };

        private static void exploreMissingProfiles(ArrayList<Object[]> out, DynamicRangeProfiles profiles, MediaCodecInfo[] codecs,
                List<List<EncoderProfiles.VideoProfile>> declarations, List<Size> cameraSizes, long[] found, int fps) {
            for (int quality = 0; quality < declarations.size(); ++quality) {
                final var declared = declarations.get(quality);
                // A declared quality's geometry stays fixed. For a quality without profiles, try
                // typical sizes only if the camera actually advertises them as PRIVATE outputs.
                final Size[] sizes = declared.isEmpty() ? TYPICAL_SIZES[quality] :
                    new Size[]{new Size(declared.get(0).getWidth(), declared.get(0).getHeight())};
                for (Size size : sizes) {
                    if (!cameraSizes.contains(size)) continue;
                    final int before = out.size();
                    for (int hdr : EXPLORED_FORMATS) {
                        final long profile = cameraProfile(profiles, hdr, 10);
                        if (profile == 0 || (found[quality] & profile) != 0) continue;
                        exploreProfile(out, codecs, declarations, declared, quality, profile, hdr, size, fps);
                    }
                    if (out.size() > before) break; // one consistent geometry per quality
                }
            }
        }

        private static void exploreProfile(ArrayList<Object[]> out, MediaCodecInfo[] codecs,
                List<List<EncoderProfiles.VideoProfile>> declarations, List<EncoderProfiles.VideoProfile> declared,
                int quality, long profile, int hdr, Size size, int fps) {
            final int before = out.size();
            final int width = size.getWidth(), height = size.getHeight();
            final long area = (long) width * height;
            final var reference = nearestHdrReference(declarations, hdr, area);
            if (reference != null) {
                final String mime = reference.getMediaType();
                final double refArea = (double) reference.getWidth() * reference.getHeight();
                append(out, codecs, quality, profile, mime, codecProfile(mime, hdr, 10), 10, hdr, width, height,
                    reference.getFrameRate(), roundedBitrate(reference.getBitrate() * (area / refArea)), fps);
                if (out.size() > before) return;
            }
            final String mime = hdr == EncoderProfiles.VideoProfile.HDR_DOLBY_VISION
                ? MediaFormat.MIMETYPE_VIDEO_DOLBY_VISION : MediaFormat.MIMETYPE_VIDEO_HEVC;
            final int level = codecProfile(mime, hdr, 10);
            for (var sdr : declared) if (sdr.getHdrFormat() == EncoderProfiles.VideoProfile.HDR_NONE && sdr.getBitDepth() == 8 &&
                    sdr.getWidth() == width && sdr.getHeight() == height) {
                append(out, codecs, quality, profile, mime, level, 10, hdr, width, height,
                    sdr.getFrameRate(), roundedBitrate(sdr.getBitrate() * 1.25), fps);
                if (out.size() > before) return;
            }
            // Default at 720p30: 4 Mbps for eight bits, 5 Mbps for ten bits. append()
            // scales to the requested frame rate and clamps to the actual encoder's range.
            append(out, codecs, quality, profile, mime, level, 10, hdr, width, height,
                30, roundedBitrate(5_000_000.0 * area / (1280 * 720)), fps);
        }

        private static int roundedBitrate(double value) { return (int) Math.min(Integer.MAX_VALUE, Math.round(value)); }

        private static EncoderProfiles.VideoProfile nearestHdrReference(
                List<List<EncoderProfiles.VideoProfile>> declarations, int hdr, long area) {
            EncoderProfiles.VideoProfile best = null;
            long bestArea = 0;
            for (var profiles : declarations) for (var video : profiles) {
                if (video.getHdrFormat() != hdr || video.getBitDepth() != 10 || video.getFrameRate() <= 0 || video.getBitrate() <= 0)
                    continue;
                int level = codecProfile(video.getMediaType(), hdr, 10);
                if (level == 0 || (video.getProfile() > 0 && video.getProfile() != level)) continue;
                final long candidate = (long) video.getWidth() * video.getHeight();
                if (best == null || (candidate >= area && (bestArea < area || candidate < bestArea)) ||
                    (candidate < area && bestArea < area && candidate > bestArea)) {
                    best = video;
                    bestArea = candidate;
                }
            }
            return best;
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
