#include "kiln/ui/Sounds.h"
#include "kiln/PlatformPart.h"

#include <algorithm>
#include <cmath>

namespace kiln::ui {

    namespace {
        SoundHost& Host() {
            KILN_PLATFORM_PART(sounds);
            static auto* h = new SoundHost;
            return *h;
        }
    }
    int LoadSound(const std::string& uri) { return !uri.empty() && Host().load ? Host().load(uri) : 0; }
    bool StartSound(int sound, float volume, float rate) {
        if (sound <= 0 || !std::isfinite(volume) || !std::isfinite(rate) || !Host().start) return false;
        return Host().start(sound, std::clamp(volume, 0.0f, 1.0f), std::clamp(rate, 0.5f, 2.0f));
    }
    void UnloadSound(int sound) { if (sound > 0 && Host().unload) Host().unload(sound); }
    void SetSoundHost(SoundHost host) { Host() = std::move(host); }

}
