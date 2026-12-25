#pragma once

// Short sounds that start at once and may overlap (android.media.SoundPool): a game's effects, a
// timer's tick. They are decoded into memory, up to 1 MB each; longer ones are for media::Player.
//
//   const int pop = ui::LoadSound("asset:///pop.ogg");   // ahead: it takes a moment
//   ui::StartSound(pop, 0.8f, 1.2f);

#include <kiln/Function.h>

#include <string>

namespace kiln::ui {

    // Of an asset:///, file:///, content:// or path. 0: not there, or off Android.
    int LoadSound(const std::string& uri);
    // volume: 0-1. rate: 0.5-2, which changes the pitch too. A sound that is still loading starts when it
    // has loaded, unless that takes longer than anyone would connect with what caused it. Eight play at
    // once; one more ends the oldest.
    bool StartSound(int sound, float volume = 1, float rate = 1);
    void UnloadSound(int sound);

    struct SoundHost {
        kiln::Function<int(const std::string& uri)> load;
        kiln::Function<bool(int sound, float volume, float rate)> start;
        kiln::Function<void(int sound)> unload;
    };
    void SetSoundHost(SoundHost host);

}
