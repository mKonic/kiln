#include "kiln/ui/Back.h"

#include <algorithm>
#include <utility>

namespace kiln::ui {

    BackDispatcher& BackDispatcher::Main() {
        thread_local BackDispatcher d;
        return d;
    }

    void BackDispatcher::Add(BackCallback* cb) {
        m_Callbacks.push_back(cb);
        EnabledChanged();
    }

    void BackDispatcher::Remove(BackCallback* cb) {
        if (m_InProgress == cb) { m_InProgress = nullptr; cb->OnBackCancelled(); }
        std::erase(m_Callbacks, cb);
        EnabledChanged();
    }

    bool BackDispatcher::HasEnabledCallbacks() const {
        return std::any_of(m_Callbacks.begin(), m_Callbacks.end(), [](const BackCallback* c) { return c->enabled; });
    }

    // ComponentActivityInput.onHistoryChanged: no active handler, or one without a title, leaves
    // the title as it is.
    void BackDispatcher::TitleChanged() {
        if (m_Callbacks.empty()) m_Title.reset();   // the next host starts over
        const BackCallback* active = m_InProgress;
        for (auto it = m_Callbacks.rbegin(); !active && it != m_Callbacks.rend(); ++it)
            if ((*it)->enabled || (*it)->forwardEnabled) active = *it;
        if (!active || !active->title || active->title == m_Title) return;
        m_Title = active->title;
        if (onTitleChanged) onTitleChanged(*m_Title);
    }

    void BackDispatcher::EnabledChanged() {
        TitleChanged();
        const bool has = HasEnabledCallbacks();
        if (has == m_LastReported) return;
        m_LastReported = has;
        if (onHasEnabledChanged) onHasEnabledChanged(has);
    }

    BackCallback* BackDispatcher::Top() const {
        for (auto it = m_Callbacks.rbegin(); it != m_Callbacks.rend(); ++it)
            if ((*it)->enabled) return *it;
        return nullptr;
    }

    bool BackDispatcher::Started(const BackEvent& e) {
        if (m_InProgress) Cancelled();
        m_InProgress = Top();
        if (!m_InProgress) return false;
        m_InProgress->OnBackStarted(e);
        return true;
    }

    void BackDispatcher::Progressed(const BackEvent& e) {
        if (m_InProgress) m_InProgress->OnBackProgressed(e);
    }

    void BackDispatcher::Cancelled() {
        if (auto* cb = std::exchange(m_InProgress, nullptr)) cb->OnBackCancelled();
    }

    bool BackDispatcher::Completed() {
        BackCallback* cb = std::exchange(m_InProgress, nullptr);
        if (!cb) cb = Top();
        if (!cb) return false;
        cb->OnBack();
        return true;
    }

}
