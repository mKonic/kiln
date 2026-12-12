#pragma once

#include "kiln/net/Http.h"

#include <span>

namespace kiln::media::stream {

    // Seekable HTTP reads for container metadata/sample tables. A worker owns the read
    // cursor and cache; another thread may cancel it to interrupt an in-progress request.
    class HttpRangeSource {
    public:
        HttpRangeSource(std::shared_ptr<net::HttpEngine> engine, std::string uri);
        // Tries the first range and returns the resource size, or 0 for a non-seekable
        // response. This never falls back to downloading an entire large resource.
        std::uint64_t Open();
        std::size_t ReadAt(std::uint64_t position, std::span<std::uint8_t> bytes);
        void Cancel();

    private:
        bool Load(std::uint64_t first);
        std::shared_ptr<net::HttpEngine> m_Engine;
        std::string m_Uri;
        std::string m_ValidatorName, m_Validator;
        std::uint64_t m_Length = 0, m_PageStart = 0;
        std::string m_Page;
        bool m_Failed = false;
        std::mutex m_Mutex;
        std::shared_ptr<net::HttpCall> m_Call;
        bool m_Cancelled = false;
    };

}
