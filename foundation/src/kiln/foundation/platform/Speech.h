#pragma once

// Speaking and listening, as values and callbacks, for languages other than C++ (kiln_platform.h). C++
// apps use speech/TextToSpeech.h and speech/SpeechRecognizer.h.

#include "kiln/Internal.h"
#include "kiln/LongLived.h"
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
        std::string id;             // the events get it
        float volume = 1;           // 0..1
        float pan = 0;              // -1 left .. 1 right
    };
    class SpeechVoice {
    public:
        explicit SpeechVoice(speech::Voice v) : m_V(std::move(v)) {}
        std::string Name() const { return m_V.name; }
        std::string Language() const { return m_V.locale; }     // en-GB
        int Quality() const { return m_V.quality; }             // 100 very low .. 500 very high
        int Latency() const { return m_V.latency; }             // the same
        bool RequiresNetwork() const { return m_V.requiresNetwork; }
        bool IsInstalled() const { return !m_V.notInstalled; }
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
    // What the speech is for, which decides its volume and what else goes quiet. Media until it is set.
    enum class SpeechUse { Media, Call, Alarm, Notification, Accessibility, Navigation, Game, Assistant };
    struct TextToSpeechEvents {
        kiln::Function<void(bool ready)> onReady;       // the engine can speak; false: there is none
        kiln::Function<void(const std::string& id)> onStart, onDone;
        kiln::Function<void(const std::string& id, speech::TtsError error)> onError;
        kiln::Function<void(const std::string& id, bool interrupted)> onStop;       // before its end; false: it had not begun
        kiln::Function<void(const std::string& id, int start, int end)> onRange;    // the part of the text it says now
    };
    class TextToSpeech : public LongLived {
    public:
        explicit TextToSpeech(const std::string& engine) : m_T(engine) {}
        speech::TtsStatus Status() const { return m_T.Status(); }
        // false: the engine cannot.
        bool Speak(const std::string& text, const SpeechOptions& options = {});
        bool Silence(std::int64_t durationMs, const SpeechOptions& options = {});     // a pause
        // What is said and what waits.
        void Stop() { m_T.Stop(); }
        bool IsSpeaking() const { return m_T.IsSpeaking(); }
        void SetSpeed(float speed) { m_T.SetSpeechRate(speed); }        // 1: as usual
        void SetPitch(float pitch) { m_T.SetPitch(pitch); }
        // None until the engine is ready.
        SpeechVoices Voices() const { return SpeechVoices(m_T.Voices()); }
        bool SetVoice(const std::string& name) { return m_T.SetVoice(name); }
        // "en-GB".
        speech::LanguageAvailability SetLanguage(const std::string& language) { return m_T.SetLanguage(language); }
        speech::LanguageAvailability LanguageAvailability(const std::string& language) const { return m_T.IsLanguageAvailable(language); }
        std::vector<std::string> Languages() const { return m_T.AvailableLanguages(); }
        std::string DefaultLanguage() const { return m_T.DefaultLanguage(); }
        std::string Engine() const { return m_T.CurrentEngine(); }
        void SetUse(SpeechUse use);
        KILN_INTERNAL void Listen(const TextToSpeechEvents& events);
    private:
        speech::TextToSpeech m_T;
    };
    // `engine`: the package of one; empty: the user's.
    TextToSpeech& RememberTextToSpeech(const TextToSpeechEvents& events = {}, const std::string& engine = {}, rt::Key key = {});

    // --- Speech to text ---------------------------------------------------------------------------

    struct SpeechRecognizerOptions {
        std::string language;           // en-GB; empty: the device's
        bool partialResults = true;     // while the user speaks
        int maxResults = 5;
        bool preferOffline = false;
        bool webSearch = false;         // short search words, not sentences
        std::int64_t completeSilenceMs = 0;     // the silence that ends it; 0: the service's own
    };
    // What was heard, the likeliest first.
    class RecognizedSpeech {
    public:
        explicit RecognizedSpeech(const speech::RecognitionResult& r) : m_R(r) {}
        std::string Text() const { return m_R.Best(); }
        std::vector<std::string> Candidates() const { return m_R.candidates; }
        std::vector<float> Confidences() const { return m_R.confidences; }      // 0..1 for each; empty: not said
    private:
        speech::RecognitionResult m_R;
    };
    struct SpeechRecognizerEvents {
        kiln::Function<void()> onReady, onSpeechStart, onSpeechEnd;
        kiln::Function<void(float level)> onLevel;          // how loud it is, dB
        kiln::Function<void(RecognizedSpeech& speech)> onPartialResult, onResult;
        kiln::Function<void(speech::RecognitionError error)> onError;
    };
    // The app needs android.permission.RECORD_AUDIO.
    class SpeechRecognizer : public LongLived {
    public:
        explicit SpeechRecognizer(bool onDevice) : m_R(onDevice) {}
        speech::RecognizerState Status() const { return m_R.State(); }
        void Start(const SpeechRecognizerOptions& options = {});
        void Stop() { m_R.Stop(); }             // and tells what it heard
        void Cancel() { m_R.Cancel(); }         // and forgets it
        KILN_INTERNAL void Listen(const SpeechRecognizerEvents& events);
    private:
        speech::SpeechRecognizer m_R;
    };
    // onDevice: what is said does not leave it.
    SpeechRecognizer& RememberSpeechRecognizer(const SpeechRecognizerEvents& events, bool onDevice = false, rt::Key key = {});
    bool HasSpeechRecognizer(bool onDevice = false);

}
