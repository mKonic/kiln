#pragma once

#include "kiln/net/Http.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <utility>

namespace kiln::media::detail {
    // One worker serializes MediaDrm calls; several live sessions can independently wake it.
    // At most one licensed HTTP exchange is active, with duplicates coalesced per epoch.
    class DrmRenewalInbox {
    public:
        struct Reply {
            std::shared_ptr<net::HttpCall> call;
            std::optional<std::string> body;
        };

        std::mutex mutex;
        std::condition_variable changed;

        std::uint64_t ArmLocked() {
            const auto epoch = m_NextEpoch++;
            m_Armed.insert(epoch);
            return epoch;
        }
        bool PendingLocked() const { return (!m_Busy && !m_Requested.empty()) || m_Reply.has_value(); }
        std::uint64_t TakeRequestLocked() {
            if (m_Busy || m_Requested.empty()) return 0;
            m_Busy = m_Requested.front();
            m_Requested.pop_front();
            return m_Busy;
        }
        bool RequestActiveLocked(std::uint64_t epoch) const { return epoch && epoch == m_Busy; }
        std::optional<Reply> TakeReplyLocked() { return std::exchange(m_Reply, {}); }
        const std::shared_ptr<net::HttpCall>& CallLocked() const { return m_Call; }
        void SetCallLocked(std::shared_ptr<net::HttpCall> call) { m_Call = std::move(call); }
        std::shared_ptr<net::HttpCall> ResetLocked(bool disarm) {
            if (disarm) m_Armed.clear();
            m_Requested.clear();
            return ResetBusyLocked();
        }
        std::shared_ptr<net::HttpCall> ResetSessionLocked(std::uint64_t epoch, bool disarm) {
            if (disarm) m_Armed.erase(epoch);
            std::erase(m_Requested, epoch);
            return RequestActiveLocked(epoch) ? ResetBusyLocked() : nullptr;
        }

        void KeyRequired(std::uint64_t epoch) {
            {
                std::lock_guard lock(mutex);
                if (epoch == m_Busy || !m_Armed.contains(epoch) || std::ranges::find(m_Requested, epoch) != m_Requested.end()) return;
                m_Requested.push_back(epoch);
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
        std::shared_ptr<net::HttpCall> ResetBusyLocked() {
            m_Busy = 0;
            m_Reply.reset();
            return std::exchange(m_Call, {});
        }
        std::uint64_t m_NextEpoch = 1, m_Busy = 0;
        std::set<std::uint64_t> m_Armed;
        std::deque<std::uint64_t> m_Requested;
        std::optional<Reply> m_Reply;
        std::shared_ptr<net::HttpCall> m_Call;
    };
}
