package dev.kiln;

import android.content.Context;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.CamcorderProfile;
import android.media.EncoderProfiles;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.os.Build;
import android.util.Range;
import android.util.Size;
import java.util.ArrayList;
import java.util.Arrays;

/** Negotiates only declared constrained modes for the stock camera and Kiln's AVC recorder. */
final class KilnCameraHighSpeedProfiles {
    private static final String AVC = "video/avc";
    private static final int[] QUALITIES = {
        CamcorderProfile.QUALITY_HIGH_SPEED_480P, CamcorderProfile.QUALITY_HIGH_SPEED_720P,
        CamcorderProfile.QUALITY_HIGH_SPEED_1080P, CamcorderProfile.QUALITY_HIGH_SPEED_2160P
    };

    private KilnCameraHighSpeedProfiles() {}

    // quality index, width, height, minimum fps, maximum fps, profile fps, bitrate
    static int[][] query(String cameraId) {
        final Context context = KilnContent.context();
        final CameraManager cameraManager = context == null ? null : context.getSystemService(CameraManager.class);
        if (cameraManager == null) return new int[0][];
        final ArrayList<int[]> output = new ArrayList<>();
        try {
            final CameraCharacteristics camera = cameraManager.getCameraCharacteristics(cameraId);
            final int[] capabilities = camera.get(CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES);
            if (capabilities == null || Arrays.stream(capabilities).noneMatch(
                    c -> c == CameraCharacteristics.REQUEST_AVAILABLE_CAPABILITIES_CONSTRAINED_HIGH_SPEED_VIDEO)) return new int[0][];
            final StreamConfigurationMap streams = camera.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (streams == null) return new int[0][];
            final var cameraSizes = Arrays.asList(streams.getHighSpeedVideoSizes());
            final var encoders = avcEncoders();
            for (int quality = 0; quality < QUALITIES.length; quality++) {
                final EncoderProfiles profiles;
                try { profiles = CamcorderProfile.getAll(cameraId, QUALITIES[quality]); }
                catch (RuntimeException unsupported) { continue; }
                if (profiles == null) continue;
                for (EncoderProfiles.VideoProfile profile : profiles.getVideoProfiles()) {
                    if (!AVC.equals(profile.getMediaType()) || (Build.VERSION.SDK_INT >= 33 &&
                            (profile.getBitDepth() != 8 || profile.getHdrFormat() != EncoderProfiles.VideoProfile.HDR_NONE))) continue;
                    final Size size = new Size(profile.getWidth(), profile.getHeight());
                    if (!cameraSizes.contains(size)) continue;
                    for (Range<Integer> fps : streams.getHighSpeedVideoFpsRangesFor(size)) {
                        if (encoders.stream().noneMatch(v -> supports(v, size, fps.getUpper()))) continue;
                        output.add(new int[]{quality, size.getWidth(), size.getHeight(), fps.getLower(), fps.getUpper(),
                                             profile.getFrameRate(), profile.getBitrate()});
                    }
                }
            }
        } catch (CameraAccessException | RuntimeException unavailable) { return new int[0][]; }
        return output.toArray(new int[0][]);
    }

    private static ArrayList<MediaCodecInfo.VideoCapabilities> avcEncoders() {
        var output = new ArrayList<MediaCodecInfo.VideoCapabilities>();
        for (MediaCodecInfo codec : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!codec.isEncoder()) continue;
            try {
                var caps = codec.getCapabilitiesForType(AVC);
                if (caps.getVideoCapabilities() != null && Arrays.stream(caps.colorFormats).anyMatch(
                        color -> color == MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)) output.add(caps.getVideoCapabilities());
            } catch (IllegalArgumentException unsupported) { /* Not an AVC encoder. */ }
        }
        return output;
    }

    private static boolean supports(MediaCodecInfo.VideoCapabilities codec, Size size, int fps) {
        try { return codec.areSizeAndRateSupported(size.getWidth(), size.getHeight(), fps); }
        catch (IllegalArgumentException unsupported) { return false; }
    }
}
