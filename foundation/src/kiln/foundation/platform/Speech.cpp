#include "kiln/foundation/platform/Speech.h"

#include "kiln/runtime/Composition.h"

#include <memory>
#include <utility>

namespace kiln::foundation::platform {

    namespace {
        speech::UtteranceOptions ToUtterance(const SpeechOptions& o) {
            return { .queue = o.flush ? speech::QueueMode::Flush : speech::QueueMode::Add, .id = o.id, .volume = o.volume, .pan = o.pan };
        }
        // Remembers a T whose events are always those of the last run.
        template<typename T, typename Events, typename Made>
        T& WithEvents(const Events& events, Made made, rt::Key key) {
            auto& c = *rt::Composition::Current();
            T* out = nullptr;
            c.Section([&] {
                out = &c.RememberNew<T>({}, {}, made);
                out->Listen(events);
            }, key);
            return *out;
        }
    }

    bool TextToSpeech::Speak(const std::string& text, const SpeechOptions& options) { return m_T.Speak(text, ToUtterance(options)); }
    bool TextToSpeech::Silence(std::int64_t ms, const SpeechOptions& options) { return m_T.Silence(ms, ToUtterance(options)); }
    void TextToSpeech::SetUse(SpeechUse use) {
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
        m_T.SetAudioAttributes({ .usage = to, .contentType = media::AudioContentType::Speech });
    }
    void TextToSpeech::Listen(const TextToSpeechEvents& e) {
        m_T.SetOnStatusChanged(e.onReady ? [f = e.onReady](speech::TtsStatus s) { f(s == speech::TtsStatus::Ready); } : kiln::Function<void(speech::TtsStatus)>());
        m_T.SetListener({ .onStart = e.onStart, .onDone = e.onDone, .onError = e.onError, .onStop = e.onStop, .onRangeStart = e.onRange });
    }
    TextToSpeech& RememberTextToSpeech(const TextToSpeechEvents& events, const std::string& engine, rt::Key key) {
        return WithEvents<TextToSpeech>(events, engine, key);
    }

    void SpeechRecognizer::Start(const SpeechRecognizerOptions& o) {
        m_R.Start({ .language = o.language, .partialResults = o.partialResults, .maxResults = o.maxResults, .preferOffline = o.preferOffline, .webSearch = o.webSearch,
                    .completeSilenceMillis = o.completeSilenceMs });
    }
    void SpeechRecognizer::Listen(const SpeechRecognizerEvents& e) {
        const auto heard = [](kiln::Function<void(RecognizedSpeech&)> f) -> kiln::Function<void(const speech::RecognitionResult&)> {
            if (!f) return {};
            return [f = std::move(f)](const speech::RecognitionResult& r) {
                RecognizedSpeech speech(r);
                f(speech);
            };
        };
        m_R.SetListener({ .onReadyForSpeech = e.onReady, .onBeginningOfSpeech = e.onSpeechStart, .onRmsChanged = e.onLevel, .onEndOfSpeech = e.onSpeechEnd,
                          .onPartialResults = heard(e.onPartialResult), .onResults = heard(e.onResult), .onError = e.onError });
    }
    SpeechRecognizer& RememberSpeechRecognizer(const SpeechRecognizerEvents& events, bool onDevice, rt::Key key) {
        return WithEvents<SpeechRecognizer>(events, onDevice, key);
    }
    bool HasSpeechRecognizer(bool onDevice) { return onDevice ? speech::SpeechRecognizer::IsOnDeviceAvailable() : speech::SpeechRecognizer::IsAvailable(); }

}
