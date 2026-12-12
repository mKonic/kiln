#pragma once

// animate*AsState (animation-core AnimateAsState.kt): remember an Animatable for this call site
// and animate it to the latest target whenever the target changes. Default spec spring().
// finishedListener hears the value when an animation runs to its end (not when a new target
// interrupts it). An InterruptionAware spec uses its interruption spec for a retarget mid-flight.

#include "kiln/animation/Animatable.h"
#include <kiln/Function.h>
#include "kiln/runtime/Composition.h"
#include "kiln/ui/ColorSpace.h"

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace kiln::foundation {

    // TwoWayConverter: a value to up to four animated components and back.
    template<typename T>
    struct VectorConverter {
        int dims = 1;
        kiln::Function<anim::Vec(const T&)> toVector;
        kiln::Function<T(const anim::Vec&)> fromVector;
        // Copies represent the same TwoWayConverter. Each built-in type has a single
        // converter (null identity); two separately constructed custom ones are distinct.
        std::shared_ptr<const char> identity = std::make_shared<const char>(0);
    };

    // Float, Dp and px types convert as is; Int truncates; IntOffset and IntSize round (sizes
    // not below 0); Color animates in Oklab (VectorConverters.kt, ColorVectorConverter).
    namespace converters {
        VectorConverter<float> Float();
        VectorConverter<int> Int();
        VectorConverter<ui::Dp> Dp();
        VectorConverter<ui::Offset> Offset();
        VectorConverter<ui::Size> Size();
        VectorConverter<ui::Rect> Rect();
        VectorConverter<ui::IntOffset> IntOffset();
        VectorConverter<ui::IntSize> IntSize();
        VectorConverter<ui::Color> Color();
    }

    // A stable State<T> for a draw, layout or child scope to read. A change of label or
    // converter replaces the Animatable, not this holder or its readers' subscriptions.
    template<typename T>
    class AnimatedState {
    public:
        AnimatedState(const T& initial, const VectorConverter<T>& converter, std::string_view label)
            : m_Converter(converter), m_Label(label), m_Animation(std::make_shared<anim::Animatable>(converter.toVector(initial), converter.dims)) {}

        T Value() const { return m_Converter.fromVector(m_Animation.Get()->Value()); }

        void Update(rt::Dispatcher& dispatcher, const T& target, VectorConverter<T> converter, std::string label,
                    anim::SpecPtr spec, kiln::Function<void(T)> listener) {
            m_Listener = std::move(listener);
            const bool interrupted = m_Animation.Peek()->IsRunning();
            if (m_Converter.identity != converter.identity || m_Label != label) {
                const T current = Value();
                m_Job.Cancel();
                m_Converter = std::move(converter);
                m_Label = std::move(label);
                m_Animation.Set(std::make_shared<anim::Animatable>(m_Converter.toVector(current), m_Converter.dims));
            }
            const auto next = m_Converter.toVector(target);
            if (m_Animation.Peek()->Target() == next) return;
            if (const auto* aware = dynamic_cast<const anim::InterruptionAwareSpec*>(spec.get()))
                spec = interrupted ? aware->interruptionSpec : aware->animationSpec;
            // Launch before dropping the old job: AnimateTo inherits its velocity and
            // frame time on a plain retarget, but starts fresh on a replacement.
            m_Job = rt::Launch(dispatcher, Run(next, std::move(spec)));
        }

    private:
        rt::Task<> Run(anim::Vec target, anim::SpecPtr spec) {
            const auto result = co_await m_Animation.Peek()->AnimateTo(target, std::move(spec));
            if (result.reason == anim::EndReason::Finished && m_Listener) {
                auto listener = m_Listener;
                listener(Value());
            }
        }
        VectorConverter<T> m_Converter;
        std::string m_Label;
        rt::State<std::shared_ptr<anim::Animatable>> m_Animation;
        kiln::Function<void(T)> m_Listener;
        rt::Job m_Job;
    };

    template<typename T>
    const AnimatedState<T>& AnimateValueAsStateRef(const T& target, const VectorConverter<T>& converter, anim::SpecPtr spec = anim::Spring(),
                                                   kiln::Function<void(T)> finishedListener = {}, rt::Key key = {}, std::string_view label = "ValueAnimation") {
        auto& c = *rt::Composition::Current();
        auto& state = c.Remember<std::shared_ptr<AnimatedState<T>>>([&] { return std::make_shared<AnimatedState<T>>(target, converter, label); }, {}, key);
        c.SideEffect([weak = std::weak_ptr(state), dispatcher = &c.GetDispatcher(), target, converter, label = std::string(label),
                      spec = std::move(spec), listener = std::move(finishedListener)]() mutable {
            if (auto s = weak.lock()) s->Update(*dispatcher, target, std::move(converter), std::move(label), std::move(spec), std::move(listener));
        });
        return *state;
    }

    template<typename T>
    T AnimateValueAsState(const T& target, const VectorConverter<T>& converter, anim::SpecPtr spec = anim::Spring(),
                          kiln::Function<void(T)> finishedListener = {}, rt::Key key = {}, std::string_view label = "ValueAnimation") {
        return AnimateValueAsStateRef(target, converter, std::move(spec), std::move(finishedListener), key, label).Value();
    }

    float AnimateFloatAsState(float target, anim::SpecPtr spec = anim::Spring(), kiln::Function<void(float)> finishedListener = {}, rt::Key key = {}, std::string_view label = "FloatAnimation");
    // Visibility thresholds per type (VisibilityThresholds.kt): Dp 0.4, px values 1, Int 1.
    ui::Dp AnimateDpAsState(ui::Dp target, anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMedium, 0.4f),
                            kiln::Function<void(ui::Dp)> finishedListener = {}, rt::Key key = {}, std::string_view label = "DpAnimation");
    ui::Offset AnimateOffsetAsState(ui::Offset target, anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMedium, 1.0f),
                                    kiln::Function<void(ui::Offset)> finishedListener = {}, rt::Key key = {}, std::string_view label = "OffsetAnimation");
    ui::Size AnimateSizeAsState(ui::Size target, anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMedium, 1.0f),
                                kiln::Function<void(ui::Size)> finishedListener = {}, rt::Key key = {}, std::string_view label = "SizeAnimation");
    ui::Rect AnimateRectAsState(ui::Rect target, anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMedium, 1.0f),
                                kiln::Function<void(ui::Rect)> finishedListener = {}, rt::Key key = {}, std::string_view label = "RectAnimation");
    int AnimateIntAsState(int target, anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMedium, 1.0f),
                          kiln::Function<void(int)> finishedListener = {}, rt::Key key = {}, std::string_view label = "IntAnimation");
    ui::IntOffset AnimateIntOffsetAsState(ui::IntOffset target, anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMedium, 1.0f),
                                          kiln::Function<void(ui::IntOffset)> finishedListener = {}, rt::Key key = {}, std::string_view label = "IntOffsetAnimation");
    ui::IntSize AnimateIntSizeAsState(ui::IntSize target, anim::SpecPtr spec = anim::Spring(1.0f, anim::spring::StiffnessMedium, 1.0f),
                                      kiln::Function<void(ui::IntSize)> finishedListener = {}, rt::Key key = {}, std::string_view label = "IntSizeAnimation");
    ui::Color AnimateColorAsState(ui::Color target, anim::SpecPtr spec = anim::Spring(),
                                  kiln::Function<void(ui::Color)> finishedListener = {}, rt::Key key = {}, std::string_view label = "ColorAnimation");

}
