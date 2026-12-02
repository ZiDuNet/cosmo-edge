// HTTP client interface — abstracts HTTP request capability
// so that device modules don't depend on network/cosmo::network::http::HttpRequest.

#pragma once
#include <string>
#include <utility>
#include <vector>

namespace cosmo::service {

struct HttpResponse {
    long statusCode{0};
    std::string body;
};

/// Optional transport controls for a single request. The default fallback
/// implementations ignore these fields so lightweight test clients remain
/// source-compatible; production HttpClientImpl applies all of them.
struct HttpRequestOptions {
    std::string proxy;
    bool tls_verify{true};
    std::string ca_bundle_path;
};

class IHttpClient {
public:
    virtual ~IHttpClient() = default;

    /// Send HTTP GET request, return status code and response body.
    virtual HttpResponse Get(const std::string& url, long connectTimeoutSec = 2, long timeoutSec = 3,
                             const std::vector<std::pair<std::string, std::string>>& headers = {}) = 0;

    /// Send HTTP POST request (JSON body), return status code and response body
    virtual HttpResponse Post(const std::string& url, const std::string& data,
                              const std::string& contentType = "application/json", long connectTimeoutSec = 2,
                              long timeoutSec                                                 = 3,
                              const std::vector<std::pair<std::string, std::string>>& headers = {}) = 0;

    virtual HttpResponse GetWithOptions(
        const std::string& url, long connectTimeoutSec, long timeoutSec,
        const std::vector<std::pair<std::string, std::string>>& headers, const HttpRequestOptions& /*options*/) {
        return Get(url, connectTimeoutSec, timeoutSec, headers);
    }

    virtual HttpResponse PostWithOptions(
        const std::string& url, const std::string& data, const std::string& contentType, long connectTimeoutSec,
        long timeoutSec, const std::vector<std::pair<std::string, std::string>>& headers,
        const HttpRequestOptions& /*options*/) {
        return Post(url, data, contentType, connectTimeoutSec, timeoutSec, headers);
    }
};

}  // namespace cosmo::service
