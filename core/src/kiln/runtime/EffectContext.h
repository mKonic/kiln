#pragma once

#include <memory>
#include <typeindex>
#include <unordered_map>
#include <utility>

namespace kiln::rt {
    // Type-keyed elements inherited by a composition's effects, subcompositions
    // and launched jobs. Only callers supplying elements need to allocate a map.
    class EffectContext {
    public:
        template<class T> void Set(std::shared_ptr<T> value) {
            if (value) m_Elements[typeid(T)] = std::move(value);
            else m_Elements.erase(typeid(T));
        }
        template<class T> std::shared_ptr<const T> Get() const {
            auto it = m_Elements.find(typeid(T));
            return it == m_Elements.end() ? nullptr : std::static_pointer_cast<const T>(it->second);
        }
        static const std::shared_ptr<const EffectContext>& Current() { return s_Current; }

        class Scope {
        public:
            explicit Scope(std::shared_ptr<const EffectContext> context) : m_Old(std::exchange(s_Current, std::move(context))) {}
            ~Scope() { s_Current = std::move(m_Old); }
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;
        private:
            std::shared_ptr<const EffectContext> m_Old;
        };
    private:
        inline static thread_local std::shared_ptr<const EffectContext> s_Current;
        std::unordered_map<std::type_index, std::shared_ptr<const void>> m_Elements;
    };
}
