#pragma once

#include "kiln/runtime/EffectContext.h"

namespace kiln::ui {
    class ModifierNode;

    // TestMode.kt. A test supplies a mode and optional independent elements keyed
    // by their C++ type. Disabled hides the marker and every keyed element.
    struct TestMode {
        struct Element {};
        static const std::shared_ptr<TestMode> Default;
        static const std::shared_ptr<TestMode> Disabled;

        static std::shared_ptr<const TestMode> Current() { return Enabled(rt::EffectContext::Current()); }
        static std::shared_ptr<const TestMode> Current(const ModifierNode& node) { return Enabled(ContextOf(node)); }
        static bool IsInTestMode() { return bool(Current()); }
        static bool IsInTestMode(const ModifierNode& node) { return bool(Current(node)); }

        template<class T> static std::shared_ptr<const T> Current() {
            return Lookup<T>(rt::EffectContext::Current());
        }
        template<class T> static std::shared_ptr<const T> Current(const ModifierNode& node) {
            return Lookup<T>(ContextOf(node));
        }

    private:
        static std::shared_ptr<const rt::EffectContext> ContextOf(const ModifierNode& node);
        static std::shared_ptr<const TestMode> Enabled(const std::shared_ptr<const rt::EffectContext>& context) {
            auto mode = context ? context->Get<TestMode>() : nullptr;
            return mode == Disabled ? nullptr : mode;
        }
        template<class T> static std::shared_ptr<const T> Lookup(const std::shared_ptr<const rt::EffectContext>& context) {
            static_assert(std::is_base_of_v<Element, T>);
            return Enabled(context) ? context->Get<T>() : nullptr;
        }
    };
}
