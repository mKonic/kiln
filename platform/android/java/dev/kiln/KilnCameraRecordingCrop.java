package dev.kiln;

import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.util.Range;

/** Selects an encoder and a minimally adjusted crop in its actual input orientation. */
final class KilnCameraRecordingCrop {
    private KilnCameraRecordingCrop() { }

    private static int[] nearby(int wanted, int alignment, Range<Integer> allowed) {
        int down = wanted / alignment * alignment;
        return new int[]{allowed.clamp(down), allowed.clamp(wanted == down ? down : down + alignment)};
    }

    static String[] select(String mime, String requiredCodec, int wantedWidth, int wantedHeight,
                           int limitWidth, int limitHeight, int fps) {
        String best = null;
        int bestWidth = 0, bestHeight = 0, bestCost = Integer.MAX_VALUE;
        for (MediaCodecInfo codec : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            if (!codec.isEncoder() || (!requiredCodec.isEmpty() && !codec.getName().equals(requiredCodec))) continue;
            MediaCodecInfo.CodecCapabilities capabilities;
            try { capabilities = codec.getCapabilitiesForType(mime); }
            catch (IllegalArgumentException unsupported) { continue; }
            MediaCodecInfo.VideoCapabilities video = capabilities.getVideoCapabilities();
            if (video == null) continue;
            boolean surface = false;
            for (int color : capabilities.colorFormats)
                surface |= color == MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface;
            if (!surface) continue;
            for (int width : nearby(wantedWidth, video.getWidthAlignment(), video.getSupportedWidths())) {
                if (width > limitWidth) continue;
                Range<Integer> allowedHeights;
                try { allowedHeights = video.getSupportedHeightsFor(width); }
                catch (IllegalArgumentException unsupported) { continue; }
                for (int height : nearby(wantedHeight, video.getHeightAlignment(), allowedHeights)) {
                    if (height > limitHeight || !video.areSizeAndRateSupported(width, height, fps)) continue;
                    int cost = Math.abs(width - wantedWidth) + Math.abs(height - wantedHeight);
                    if (cost >= bestCost) continue;
                    best = codec.getName();
                    bestWidth = width;
                    bestHeight = height;
                    bestCost = cost;
                    if (cost == 0) break;
                }
            }
            if (bestCost == 0) break;
        }
        return best == null ? null : new String[]{best, Integer.toString(bestWidth), Integer.toString(bestHeight)};
    }
}
