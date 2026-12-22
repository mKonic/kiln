#pragma once

// The network, for languages other than C++ (kiln_platform.h, kpp::platform, kiln::platform), beside
// kiln_http_fetch. C++ apps use net/Http.h.

#include <kiln/Function.h>

#include "kiln/net/Http.h"

#include <cstdint>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // The network the phone uses now; content that asks runs again when it is another. Needs
    // android.permission.ACCESS_NETWORK_STATE: without it, there seems to be one.
    net::NetworkState CurrentNetwork();

    // A name and its value: of a form, or of a header.
    struct Field {
        std::string name, value;
    };
    struct Transfer {
        std::string url;
        std::string method = "GET";
        std::vector<Field> headers;
        std::string body;               // text to send, or
        std::string bodyFile;           // a file to send
        std::string file;               // where the answer goes; into `body` of the answer when empty
        int connectTimeoutMillis = 10000, readTimeoutMillis = 10000;       // 0: no limit
        bool followRedirects = true;
    };
    class TransferAnswer {
    public:
        explicit TransferAnswer(net::HttpResponse r, std::string error) : m_R(std::move(r)), m_Error(std::move(error)) {}
        // An answer from 200 to 299.
        bool Ok() const { return m_Error.empty() && m_R.Ok(); }
        int Status() const { return m_R.status; }          // 0 without an answer
        std::string Error() const { return m_Error; }      // why there is none
        std::string Url() const { return m_R.url; }        // after redirects
        std::string Body() const { return m_R.body; }
        // Every value of the header.
        std::vector<std::string> Header(const std::string& name) const { return m_R.headers.All(name); }
    private:
        net::HttpResponse m_R;
        std::string m_Error;
    };
    // Goes on when the content goes. `progress` gets the bytes so far and all there will be, -1 when that is
    // not known. Gives a number for StopTransfer, after which neither is called.
    std::int64_t StartTransfer(const Transfer& transfer, kiln::Function<void(const TransferAnswer& answer)> done,
                               kiln::Function<void(std::int64_t received, std::int64_t total)> progress = {});
    void StopTransfer(std::int64_t transfer);

    // As a value after the ? of a link: "a b" is "a+b".
    std::string UrlEncode(const std::string& value);
    // As a form sends them: "name=Ada&age=36".
    std::string FormBody(const std::vector<Field>& fields);

}
