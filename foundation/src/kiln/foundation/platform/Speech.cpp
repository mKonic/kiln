#include "kiln/foundation/platform/Speech.h"

#include <utility>

namespace kiln::foundation::platform {

    namespace {
        speech::UtteranceOptions ToUtterance(const SpeechOptions& o) {
            return { .queue = o.flush ? speech::QueueMode::Flush : speech::QueueMode::Add, .id = o.id, .volume = o.volume, .pan = o.pan };
        }
        kiln::Function<void(const speech::RecognitionResult&)> ToHeard(kiln::Function<void(Heard&)> f) {
            if (!f) return {};
            return [f = std::move(f)](const speech::RecognitionResult& r) {
                Heard heard(r);
                f(heard);
            };
        }
    }

    bool Say(speech::TextToSpeech& speaker, const std::string& text, const SpeechOptions& options) { return speaker.Speak(text, ToUtterance(options)); }
    bool SayNothing(speech::TextToSpeech& speaker, std::int64_t ms, const SpeechOptions& options) { return speaker.Silence(ms, ToUtterance(options)); }
    SpeechVoices SpeechVoicesOf(speech::TextToSpeech& speaker) { return SpeechVoices(speaker.Voices()); }
    bool SetSpeechVoice(speech::TextToSpeech& speaker, const std::string& name) { return speaker.SetVoice(name); }
    speech::LanguageAvailability SpeechLanguageAvailability(speech::TextToSpeech& speaker, const std::string& language) { return speaker.IsLanguageAvailable(language); }
    std::vector<std::string> SpeechLanguages(speech::TextToSpeech& speaker) { return speaker.AvailableLanguages(); }
    std::string DefaultSpeechLanguage(speech::TextToSpeech& speaker) { return speaker.DefaultLanguage(); }
    std::string SpeechEngine(speech::TextToSpeech& speaker) { return speaker.CurrentEngine(); }
    void SetSpeechUse(speech::TextToSpeech& speaker, SpeechUse use) {
        using media::AudioUsage;
        AudioUsage to = AudioUsage::Media;
        switch (use) {
            case SpeechUse::Media: break;
            case SpeechUse::Call: to = AudioUsage::VoiceCommunication; break;
            case SpeechUse::Alarm: to = AudioUsage::Alarm; break;
            case SpeechUse::Notification: to = AudioUsage::Notification; break;
            case SpeechUse::Accessibility: to = AudioUsage::AssistanceAccessibility; break;
            case SpeechUse::Navigation: to = AudioUsage::AssistanceNavigationGuidance; break;
            case SpeechUse::Game: to = AudioUsage::Game; break;
            case SpeechUse::Assistant: to = AudioUsage::Assistant; break;
        }
        speaker.SetAudioAttributes({ .usage = to, .contentType = media::AudioContentType::Speech });
    }

    void Listen(speech::SpeechRecognizer& recognizer, const ListenOptions& o, const ListenEvents& e) {
        recognizer.SetListener({ .onReadyForSpeech = e.onReady, .onBeginningOfSpeech = e.onSpeechStart, .onRmsChanged = e.onLevel, .onEndOfSpeech = e.onSpeechEnd,
                                 .onPartialResults = ToHeard(e.onPartial), .onResults = ToHeard(e.onHeard), .onError = e.onError });
        recognizer.Start({ .language = o.language, .partialResults = o.partialResults, .maxResults = o.maxResults, .preferOffline = o.preferOffline, .webSearch = o.webSearch,
                           .completeSilenceMillis = o.completeSilenceMs });
    }
    speech::RecognizerState ListeningState(speech::SpeechRecognizer& recognizer) { return recognizer.State(); }

}
