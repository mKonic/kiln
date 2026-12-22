#pragma once

// The rest of speaking and listening (kiln.h has the usual part): voices, languages and options of
// text to speech, and everything a recogniser says.

#include "kiln/foundation/Compose.h"
#include "kiln/speech/SpeechRecognizer.h"
#include "kiln/speech/TextToSpeech.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // --- Text to speech ---------------------------------------------------------------------------

    struct SpeechOptions {
        bool flush = false;         // stops what is said and drops what waits
        std::string id;             // the listener gets it
        float volume = 1;           // 0..1
        float pan = 0;              // -1 left .. 1 right
    };
    // false: the engine cannot.
    bool Say(speech::TextToSpeech& speaker, const std::string& text, const SpeechOptions& options = {});
    bool SayNothing(speech::TextToSpeech& speaker, std::int64_t durationMs, const SpeechOptions& options = {});     // a pause
    class SpeechVoice {
    public:
        explicit SpeechVoice(speech::Voice v) : m_V(std::move(v)) {}
        std::string Name() const { return m_V.name; }
        std::string Language() const { return m_V.locale; }     // en-GB
        int Quality() const { return m_V.quality; }             // 100 very low .. 500 very high
        int Latency() const { return m_V.latency; }             // the same
        bool RequiresNetwork() const { return m_V.requiresNetwork; }
        bool NotInstalled() const { return m_V.notInstalled; }
    private:
        speech::Voice m_V;
    };
    class SpeechVoices {
    public:
        explicit SpeechVoices(std::vector<speech::Voice> all) : m_All(std::move(all)) {}
        int Count() const { return int(m_All.size()); }
        SpeechVoice At(int index) const { return SpeechVoice(m_All.at(std::size_t(index))); }
    private:
        std::vector<speech::Voice> m_All;
    };
    // None until the engine is ready.
    SpeechVoices SpeechVoicesOf(speech::TextToSpeech& speaker);
    bool SetSpeechVoice(speech::TextToSpeech& speaker, const std::string& name);
    speech::LanguageAvailability SpeechLanguageAvailability(speech::TextToSpeech& speaker, const std::string& language);
    std::vector<std::string> SpeechLanguages(speech::TextToSpeech& speaker);
    std::string DefaultSpeechLanguage(speech::TextToSpeech& speaker);
    std::string SpeechEngine(speech::TextToSpeech& speaker);
    // What the speech is for, which decides its volume and what else goes quiet. Media until it is set.
    enum class SpeechUse { Media, Call, Alarm, Notification, Accessibility, Navigation, Game, Assistant };
    void SetSpeechUse(speech::TextToSpeech& speaker, SpeechUse use);

    // --- Speech to text ---------------------------------------------------------------------------

    struct ListenOptions {
        std::string language;           // en-GB; empty: the device's
        bool partialResults = true;     // while the user speaks
        int maxResults = 5;
        bool preferOffline = false;
        bool webSearch = false;         // short search words, not sentences
        std::int64_t completeSilenceMs = 0;     // the silence that ends it; 0: the service's own
    };
    // What was heard, the likeliest first.
    class Heard {
    public:
        explicit Heard(const speech::RecognitionResult& r) : m_R(r) {}
        std::string Best() const { return m_R.Best(); }
        std::vector<std::string> Candidates() const { return m_R.candidates; }
        std::vector<float> Confidences() const { return m_R.confidences; }      // 0..1 for each; empty: not said
    private:
        speech::RecognitionResult m_R;
    };
    struct ListenEvents {
        kiln::Function<void()> onReady, onSpeechStart, onSpeechEnd;
        kiln::Function<void(float level)> onLevel;          // how loud it is, dB
        kiln::Function<void(Heard& heard)> onPartial, onHeard;
        kiln::Function<void(speech::RecognitionError error)> onError;
    };
    // The app needs android.permission.RECORD_AUDIO.
    void Listen(speech::SpeechRecognizer& recognizer, const ListenOptions& options, const ListenEvents& events);
    speech::RecognizerState ListeningState(speech::SpeechRecognizer& recognizer);

}
