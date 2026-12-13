#pragma once

#include "kiln/net/Http.h"
#include <condition_variable>
#include <mutex>
#include <utility>

namespace kiln::media::detail {
    // Shared by the player command loop and weak DRM event/HTTP callbacks. The command loop
    // waits on this same mutex, so a key request can wake an otherwise idle, paused player.
    class DrmRenewalInbox {
    public:
        struct Reply {
            std::shared_ptr<net::HttpCall> call;
            std::optional<std::string> body;
        };

        std::mutex mutex;
        std::condition_variable changed;

        // The *Locked methods are confined to the command loop's lock.
        std::uint64_t ArmLocked() { return m_Epoch = m_NextEpoch++; }
        bool PendingLocked() const { return m_Requested || m_Reply.has_value(); }
        std::uint64_t TakeRequestLocked() {
            if (!std::exchange(m_Requested, false)) return 0;
            m_Busy = true;
            return m_Epoch;
        }
        bool RequestActiveLocked(std::uint64_t epoch) const { return epoch && epoch == m_Epoch && m_Busy; }
        std::optional<Reply> TakeReplyLocked() { return std::exchange(m_Reply, {}); }
        const std::shared_ptr<net::HttpCall>& CallLocked() const { return m_Call; }
        void SetCallLocked(std::shared_ptr<net::HttpCall> call) { m_Call = std::move(call); }
        std::shared_ptr<net::HttpCall> ResetLocked(bool disarm) {
            if (disarm) m_Epoch = 0;
            m_Requested = m_Busy = false;
            m_Reply.reset();
            return std::exchange(m_Call, {});
        }

        void KeyRequired(std::uint64_t epoch) {
            {
                std::lock_guard lock(mutex);
                if (!epoch || epoch != m_Epoch || m_Busy || m_Requested) return;
                m_Requested = true;
            }
            changed.notify_all();
        }

        void PostReply(Reply reply) {
            {
                std::lock_guard lock(mutex);
                if (!m_Busy || !reply.call || m_Call != reply.call || reply.call->Cancelled() || m_Reply) return;
                m_Reply = std::move(reply);
            }
            changed.notify_all();
        }

    private:
        std::uint64_t m_Epoch = 0, m_NextEpoch = 1;
        bool m_Requested = false, m_Busy = false;
        std::optional<Reply> m_Reply;
        std::shared_ptr<net::HttpCall> m_Call;
    };
}
