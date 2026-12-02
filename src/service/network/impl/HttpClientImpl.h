// Concrete IHttpClient implementation that delegates to cosmo::network::http::HttpRequest.

#pragma once

#include "service/network/IHttpClient.h"

namespace cosmo::service {

class HttpClientImpl final : public IHttpClient {
public:
    HttpResponse Get(const std::string& url, long connectTimeoutSec = 2, long timeoutSec = 3,
                     const std::vector<std::pair<std::string, std::string>>& headers = {}) override;

    HttpResponse Post(const std::string& url, const std::string& data,
                      const std::string& contentType = "application/json", long connectTimeoutSec = 2,
                      long timeoutSec                                                 = 3,
                      const std::vector<std::pair<std::string, std::string>>& headers = {}) override;

    HttpResponse GetWithOptions(const std::string& url, long connectTimeoutSec, long timeoutSec,
                                const std::vector<std::pair<std::string, std::string>>& headers,
                                const HttpRequestOptions& options) override;

    HttpResponse PostWithOptions(const std::string& url, const std::string& data,
                                 const std::string& contentType, long connectTimeoutSec, long timeoutSec,
                                 const std::vector<std::pair<std::string, std::string>>& headers,
                                 const HttpRequestOptions& options) override;
};

}  // namespace cosmo::service
