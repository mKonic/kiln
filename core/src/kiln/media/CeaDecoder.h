#pragma once

#include "kiln/media/Cue.h"

namespace kiln::media {

    // CEA captions replace the preceding group. An empty group clears the display;
    // endOfStream instead signals that no further groups will be decoded.
    struct CeaDecoderOutput {
        CuesWithTiming cues;
        bool endOfStream = false;
    };

}
