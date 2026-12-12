#pragma once

#include "kiln/media/Camera.h"

namespace kiln::android {
    std::string InsertRecordingVideo(const media::MediaStoreOutputOptions& options);
    bool FinishRecordingVideo(std::string_view uri, bool keep);
}
