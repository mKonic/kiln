#pragma once

#include "kiln/media/Camera.h"

namespace kiln::android {
    // A provider may explicitly report a full volume even when StatFs hasn't caught up.
    std::string InsertRecordingVideo(const media::MediaStoreOutputOptions& options, bool& storageFull);
    int OpenRecordingVideo(std::string_view uri, bool& storageFull);
    std::optional<std::int64_t> RecordingVideoAvailableBytes(std::string_view collection);
    bool FinishRecordingVideo(std::string_view uri, bool keep);
    std::string StoreCameraStill(const media::MediaStoreStillOutput&, std::span<const std::uint8_t>, bool raw);
}
