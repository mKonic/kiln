#pragma once

#include "kiln/media/Captioning.h"
#include "kiln/media/Cue.h"

namespace kiln::foundation::detail {

    // Media3's WebViewSubtitleOutput, generated without forwarding any raw
    // HTML or CSS from the media. Bitmap cues are painted by the caller.
    std::string SubtitleHtml(std::span<const media::Cue> cues, const media::CaptionStyle& style,
                             float textSize, float bottomPadding, float density);

}
