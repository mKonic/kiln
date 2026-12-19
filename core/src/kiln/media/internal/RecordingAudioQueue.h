#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace kiln::media::detail {
    // BufferedAudioStream: the microphone must keep reading while the codec or muxer stalls.
    // One producer, one consumer. Drop the oldest packet on overflow, never its timestamp
    // alone. Storage is per recording and the inactive buffer pool doesn't grow with a stall.
    class RecordingAudioQueue {
    public:
        struct Packet {
            std::vector<std::int16_t> pcm;
            std::int64_t timeUs = 0;
        };

        Packet Acquire(std::size_t samples) {
            Packet packet;
            {
                std::lock_guard lock(mutex);
                if (!pool.empty()) {
                    packet = std::move(pool.back());
                    pool.pop_back();
                }
            }
            packet.pcm.resize(samples);
            return packet;
        }
        void Recycle(Packet packet) {
            std::lock_guard lock(mutex);
            if (pool.size() < 16) pool.push_back(std::move(packet));
        }
        void Push(Packet packet) {
            {
                std::lock_guard lock(mutex);
                if (closed) return;
                if (queue.size() == 500) queue.pop_front();
                queue.push_back(std::move(packet));
            }
            ready.notify_one();
        }
        std::optional<Packet> Take() {
            std::unique_lock lock(mutex);
            ready.wait(lock, [&] { return closed || !queue.empty(); });
            if (queue.empty()) return {};
            auto packet = std::move(queue.front());
            queue.pop_front();
            return packet;
        }
        void Close() {
            {
                std::lock_guard lock(mutex);
                closed = true;
            }
            ready.notify_one();
        }

    private:
        std::mutex mutex;
        std::condition_variable ready;
        std::deque<Packet> queue;
        std::vector<Packet> pool;
        bool closed = false;
    };
}
